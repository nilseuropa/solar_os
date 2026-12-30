#include <assert.h>
#include <setjmp.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "esp_err.h"
#include "solar_os_native_app_abi.h"
#include "../../src/services/solar_os_memory.h"
#include "solar_os_arguments.h"
#define FOREGROUND_STOP_WAIT_US 5000000ULL
#define FOREGROUND_CONSOLE_QUEUE_LENGTH 8U
#define SOLAR_OS_TASK_STOP_POLL_MS 20U
#define SOLAR_OS_TASK_REAP_WAIT_MS 100U
#define SOLAR_OS_PACKAGE_SERVICE_AUDIO 1
#define pdMS_TO_TICKS(ms) ((ms) / 10U)
typedef void *TaskHandle_t;
typedef unsigned TickType_t;
typedef solar_os_native_foreground_pointer_v1_t solar_os_input_pointer_event_t;
typedef solar_os_native_foreground_axis_v1_t solar_os_input_axis_event_t;
typedef struct { uint8_t source, source_class; bool ready; } solar_os_input_source_info_t;
#define SOLAR_OS_INPUT_SOURCE_JOYSTICK 4U
static solar_os_input_source_info_t sources[3];
static size_t solar_os_input_source_count(void) { return 3; }
static bool solar_os_input_source_get(size_t i, solar_os_input_source_info_t *out)
{ *out = sources[i]; return true; }
#define pdTRUE 1
static struct { solar_os_native_foreground_pointer_v1_t events[32]; unsigned count; } pointer_queue;
static struct { solar_os_native_foreground_axis_v1_t events[32]; unsigned count; } axis_queue;
typedef struct { size_t length; char text[128]; } foreground_console_output_t;
static foreground_console_output_t console_chunk;
typedef struct { char text[128]; } solar_os_shell_io_t;
typedef struct { void **state_slot; } solar_os_app_t;
typedef struct {
    solar_os_app_t *app;
    void *gfx, *terminal;
    solar_os_shell_io_t *shell_io;
    bool streaming;
} solar_os_context_t;
static void solar_os_shell_io_init_terminal(solar_os_shell_io_t *io, void *terminal)
{
    assert(terminal);
    io->text[0] = '\0';
}
static esp_err_t solar_os_shell_io_write_len(solar_os_shell_io_t *io, const char *text, size_t length)
{
    assert(strlen(io->text) + length < sizeof(io->text));
    strncat(io->text, text, length);
    return ESP_OK;
}
typedef struct { int unused; } solar_os_app_registry_entry_t;
typedef struct { solar_os_native_app_manifest_v2_t manifest; atomic_bool active;
    solar_os_app_registry_entry_t registry; char owner[32]; bool command; } foreground_slot_t;
#define portENTER_CRITICAL(lock) ((void)(lock))
#define portEXIT_CRITICAL(lock) ((void)(lock))
static int foreground_slots_lock;
#if !defined(__APPLE__)
static size_t strlcpy(char *out, const char *in, size_t size) {
    size_t n=strlen(in); if(size) {size_t k=n<size-1?n:size-1; memcpy(out,in,k);out[k]=0;} return n;
}
#endif
typedef struct {
    const foreground_slot_t *slot;
    _Atomic(TaskHandle_t) worker;
    atomic_bool done, resumable, stop_requested, suspend_requested, suspended, input_reset, pointer_reset, axis_reset, redraw_requested;
    atomic_bool cache_ready, cache_reclaiming;
    atomic_bool console_gfx_requested, console_gfx_applied;
    solar_os_memory_reclaimer_t cache_reclaimer;
    size_t (*cache_release)(void *user);
    void *cache_user;
    uint64_t stop_deadline_us;
    bool worker_started, keyboard_captured, themed_index2;
    int result, exit_code;
    char detail[160];
    int command_storage;
    solar_os_arguments_t arguments;
    void *gfx, *keys, *pointers, *axes, *presenter, *audio, *console;
} foreground_state_t;
void solar_os_arguments_clear(solar_os_arguments_t *arguments)
{
    assert(!arguments->heap);
    memset(arguments, 0, sizeof(*arguments));
}
static foreground_state_t first, second;
static unsigned cache_calls;
static size_t release_cache(void *user) { assert(user == &first); cache_calls++; return 4096; }
bool solar_os_memory_register_reclaimer(solar_os_memory_reclaimer_t *entry)
{ return entry->owner && entry->reclaim; }
bool solar_os_memory_unregister_reclaimer(solar_os_memory_reclaimer_t *entry)
{ assert(!entry->references); return true; }
static foreground_slot_t slots[2];
static void *states[2];
static solar_os_app_t apps[2];
static solar_os_context_t contexts[2];
static foreground_state_t *scope, *wait_state;
static TaskHandle_t current;
static int token[3], mode;
static size_t solar_os_gfx_width(const void *gfx) { return gfx == &token[0] ? 480 : 400; }
static size_t solar_os_gfx_height(const void *gfx) { return gfx == &token[0] ? 304 : 288; }
static uint64_t clock_us;
static unsigned sequence, audio_order, presenter_order, release_order, deletions;
static bool presenter_fail;
static jmp_buf reboot;
static const solar_os_native_foreground_api_v1_t foreground_api = {0};
static const void *solar_os_native_storage_get_service(const char *name, uint32_t abi,
    uint32_t size, void *storage)
{
    return !strcmp(name, "storage") && abi == 1 && size <= sizeof(int) ? storage : NULL;
}
static void *solar_os_native_run_service_user(void) { return scope; }
static TaskHandle_t xTaskGetCurrentTaskHandle(void) { return current; }
static uint64_t foreground_time_us(void) { return clock_us; }
static void foreground_refresh_index2_palette(foreground_state_t *s) { (void)s; }
static void foreground_audio_close(void) { scope->audio = NULL; audio_order = ++sequence; }
static void solar_os_stream_close(void *audio) { assert(audio); audio_order = ++sequence; }
static int solar_os_frame_presenter_deinit(void *presenter) {
    assert(presenter); presenter_order = ++sequence; return presenter_fail ? ESP_FAIL : ESP_OK;
}
static int solar_os_frame_presenter_suspend_checked(void *presenter) {
    assert(presenter); presenter_order = ++sequence; return presenter_fail ? ESP_FAIL : ESP_OK;
}
static int solar_os_frame_presenter_resume(void *presenter) {
    assert(presenter && contexts[0].streaming); return ESP_OK;
}
static void esp_restart(void) { longjmp(reboot, 1); }
static void vTaskDelay(TickType_t ticks) {
    assert(ticks); clock_us += ticks * 10000U;
    if (mode == 1) atomic_store(&wait_state->suspended, true);
    if (mode == 2) atomic_store(&wait_state->suspended, false);
    if (mode == 3) atomic_store(&wait_state->done, true);
    if (mode == 4) atomic_store(&wait_state->suspend_requested, false);
    if (mode == 5) atomic_store(&wait_state->stop_requested, true);
    if (mode == 6)
        atomic_store(&wait_state->console_gfx_applied,
                     atomic_load(&wait_state->console_gfx_requested));
}
static void foreground_sleep_ms(uint32_t ms)
{
    const TickType_t ticks = pdMS_TO_TICKS(ms);
    vTaskDelay(ticks ? ticks : 1U);
}
static void solar_os_input_release_keyboard(void *owner) {
    foreground_state_t *s = owner;
    assert(atomic_load(&s->done) || atomic_load(&s->suspended)); release_order = ++sequence;
}
static void solar_os_context_set_streaming_graphics_active(solar_os_context_t *ctx, bool active) {
    ctx->streaming = active;
}
static void xQueueReset(void *queue) {
    assert(queue);
    if (queue == &pointer_queue) pointer_queue.count = 0;
    if (queue == &axis_queue) axis_queue.count = 0;
}
static int xQueueSend(void *queue, const void *event, unsigned timeout) {
    if (queue == &axis_queue) {
        assert(!timeout);
        if (axis_queue.count == 32) return 0;
        axis_queue.events[axis_queue.count++] = *(const solar_os_native_foreground_axis_v1_t *)event;
        return pdTRUE;
    }
    assert(queue == &pointer_queue && !timeout);
    if (pointer_queue.count == 32) return 0;
    pointer_queue.events[pointer_queue.count++] = *(const solar_os_native_foreground_pointer_v1_t *)event;
    return pdTRUE;
}
static int xQueueReceive(void *queue, void *event, unsigned timeout) {
    if (queue == &console_chunk) {
        assert(!timeout);
        if (!console_chunk.length) return 0;
        *(foreground_console_output_t *)event = console_chunk;
        console_chunk.length = 0;
        return pdTRUE;
    }
    if (queue == &axis_queue) {
        assert(!timeout);
        if (!axis_queue.count) return 0;
        *(solar_os_native_foreground_axis_v1_t *)event = axis_queue.events[0];
        --axis_queue.count;
        memmove(axis_queue.events, axis_queue.events + 1, axis_queue.count * sizeof(axis_queue.events[0]));
        return pdTRUE;
    }
    assert(queue == &pointer_queue && !timeout);
    if (!pointer_queue.count) return 0;
    *(solar_os_native_foreground_pointer_v1_t *)event = pointer_queue.events[0];
    --pointer_queue.count;
    memmove(pointer_queue.events, pointer_queue.events + 1, pointer_queue.count * sizeof(pointer_queue.events[0]));
    return pdTRUE;
}
static void vQueueDelete(void *queue) { assert(queue); deletions++; }
static void solar_os_queue_delete(void *queue) { vQueueDelete(queue); }
static foreground_slot_t *foreground_find_slot(const solar_os_app_t *app) {
    return app == &apps[0] ? &slots[0] : app == &apps[1] ? &slots[1] : NULL;
}
static solar_os_memory_status_t memory_status;
static bool task_admitted;
static unsigned reclaim_calls;
static size_t reclaim_external_bytes;
size_t solar_os_memory_reclaim(void) {
    ++reclaim_calls;
    memory_status.external.free += reclaim_external_bytes;
    return reclaim_external_bytes ? 1 : 0;
}
#define SOLAR_OS_TASK_ROLE_FOREGROUND 1
void solar_os_memory_get_status(solar_os_memory_status_t *out) {*out=memory_status;}
static bool solar_os_task_admit(const char *id, size_t stack, int role, bool external) {
    assert(id && stack==8192 && role==1 && !external);return task_admitted;
}
static bool disk_close_failed;
static const void *disk_closed_owner;
static int solar_os_disk_image_close_owner(const void *owner) {
    disk_closed_owner = owner; return disk_close_failed ? ESP_FAIL : ESP_OK;
}
#include "foreground.inc"
static void setup(void) {
    memset(&first, 0, sizeof(first)); memset(&second, 0, sizeof(second));
    memset(slots, 0, sizeof(slots));
    foreground_state_t *s[2] = {&first, &second};
    for (unsigned i = 0; i < 2; ++i) {
        states[i] = s[i]; apps[i].state_slot = &states[i];
        contexts[i] = (solar_os_context_t){.app=&apps[i], .gfx=&token[i], .streaming=true};
        s[i]->slot=&slots[i]; s[i]->gfx=&token[i]; s[i]->keys=&token[i]; s[i]->presenter=&token[i]; s[i]->audio=&token[i];
        slots[i].manifest.flags=SOLAR_OS_NATIVE_APP_RESUMABLE;
        atomic_store(&slots[i].active, true); atomic_store(&s[i]->resumable, true);
        atomic_store(&s[i]->worker, &token[i]); s[i]->worker_started=true;
    }
    scope=&first; current=&token[0]; wait_state=&first;
    clock_us=0; mode=0; presenter_fail=false;
    disk_close_failed = false; disk_closed_owner = NULL;
    sequence=audio_order=presenter_order=release_order=deletions=0;
}
int main(void) {
    setup(); char busy[32];
    slots[0].command = true;
    solar_os_shell_io_t io = {0};
    contexts[0].shell_io = &io;
    console_chunk = (foreground_console_output_t){.length = 12U, .text = "last message"};
    first.console = &console_chunk;
    mode = 3;
    foreground_stop(&contexts[0]);
    assert(!first.console && !console_chunk.length && deletions == 2);
    assert(strcmp(io.text, "last message") == 0);

    setup();
    assert(!foreground_get_service("storage", 1, sizeof(int), &first));
    slots[0].command = true;
    assert(foreground_get_service("storage", 1, sizeof(int), &first) == &first.command_storage);
    assert(!foreground_get_service("storage", 1, sizeof(int), &second));
    slots[0].command = false;
    assert(foreground_set_memory_reclaimer(release_cache, &first) == SOLAR_OS_NATIVE_OK);
    assert(foreground_set_memory_reclaimer(release_cache, &first) == SOLAR_OS_NATIVE_ERROR_INVALID_STATE);
    assert(foreground_cache_reclaim(NULL, &first) == 0 && cache_calls == 0);
    atomic_store(&first.cache_ready, true);
    assert(foreground_cache_reclaim(NULL, &first) == 4096 && cache_calls == 1);
    atomic_store(&first.cache_reclaiming, true);
    assert(foreground_cache_reclaim(NULL, &first) == 0 && cache_calls == 1);
    atomic_store(&first.cache_reclaiming, false);
    foreground_cache_close(&first);
    assert(foreground_cache_reclaim(NULL, &first) == 0 && cache_calls == 1);
    foreground_worker_cleanup(&first);
    assert(!first.cache_release);
    setup();
    foreground_resume(&contexts[0]);
    assert(atomic_load(&first.redraw_requested) && !atomic_load(&first.suspended));
    bool available = true;
    solar_os_native_foreground_pointer_v1_t pointer;
    assert(foreground_read_pointer(&pointer, &available) == SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED && !available);
    first.pointers = &pointer_queue;
    assert(foreground_read_pointer(NULL, &available) == SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT);
    solar_os_input_pointer_event_t event = {.x=123, .y=45, .delta_x=-7, .delta_y=2, .source=3, .pointer_id=2, .buttons=3, .mode=1, .action=1};
    foreground_queue_pointer(&first, &event);
    assert(foreground_read_pointer(&pointer, &available) == 0 && available && !pointer.reset);
    assert(pointer.x == 123 && pointer.delta_x == -7 && pointer.source == 3 && pointer.pointer_id == 2 && pointer.buttons == 3);
    for (unsigned i = 0; i < 33; ++i) foreground_queue_pointer(&first, &event);
    assert(!pointer_queue.count && foreground_read_pointer(&pointer, &available) == 0 && available && pointer.reset);
    foreground_queue_pointer(&first, &event);
    atomic_store(&first.suspend_requested, true); foreground_queue_pointer(&first, &event);
    assert(pointer_queue.count == 1);
    current=&token[1]; assert(foreground_read_pointer(&pointer, &available) == SOLAR_OS_NATIVE_ERROR_INVALID_STATE);
    current=&token[0]; atomic_store(&first.suspend_requested, false); mode=1;
    foreground_suspend(&contexts[0]); assert(!pointer_queue.count && atomic_load(&first.pointer_reset));
    mode=2; foreground_resume(&contexts[0]);
    assert(foreground_read_pointer(&pointer, &available) == 0 && available && pointer.reset);
    mode=3; foreground_stop(&contexts[0]); assert(!first.pointers && deletions == 2);
    setup();
    solar_os_native_foreground_axis_v1_t axis;
    assert(foreground_read_axis(&axis, &available) == SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED && !available);
    first.axes = &axis_queue;
    axis_queue.count = 0;
    assert(foreground_read_axis(NULL, &available) == SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT);
    solar_os_input_axis_event_t stick = {.source=7, .axis=SOLAR_OS_NATIVE_AXIS_Y, .value=-32767, .delta=-32767};
    foreground_queue_axis(&first, &stick);
    assert(foreground_read_axis(&axis, &available) == 0 && available && !axis.reset);
    assert(axis.source == 7 && axis.axis == SOLAR_OS_NATIVE_AXIS_Y && axis.value == -32767 && axis.delta == -32767);
    for (unsigned i = 0; i < 33; ++i) foreground_queue_axis(&first, &stick);
    assert(!axis_queue.count && foreground_read_axis(&axis, &available) == 0 && available && axis.reset);
    foreground_queue_axis(&first, &stick);
    atomic_store(&first.suspend_requested, true); foreground_queue_axis(&first, &stick);
    assert(axis_queue.count == 1);
    sources[0] = (solar_os_input_source_info_t){.source=1, .source_class=1, .ready=true};
    sources[1] = (solar_os_input_source_info_t){.source=7, .source_class=4, .ready=false};
    sources[2] = (solar_os_input_source_info_t){.source=8, .source_class=4, .ready=true};
    assert(foreground_joystick_source() == 8);
    sources[1].ready = true;
    assert(foreground_joystick_source() == 7);
    current=&token[1];
    assert(foreground_joystick_source() == 0);
    assert(foreground_read_axis(&axis, &available) == SOLAR_OS_NATIVE_ERROR_INVALID_STATE);
    current=&token[0]; atomic_store(&first.suspend_requested, false); mode=1;
    foreground_suspend(&contexts[0]); assert(!axis_queue.count && atomic_load(&first.axis_reset));
    mode=2; foreground_resume(&contexts[0]);
    assert(foreground_read_axis(&axis, &available) == 0 && available && axis.reset);
    mode=3; foreground_stop(&contexts[0]); assert(!first.axes && deletions == 2);
    setup();
    uint16_t width = 0, height = 0;
    first.presenter = NULL;
    assert(foreground_video_dimensions(&width, &height) == SOLAR_OS_NATIVE_OK);
    assert(width == 480 && height == 304);
    assert(foreground_video_dimensions(NULL, &height) == SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT);
    scope = &second; current = &token[1];
    assert(foreground_video_dimensions(&width, &height) == SOLAR_OS_NATIVE_OK);
    assert(width == 400 && height == 288);
    current = &token[0];
    assert(foreground_video_dimensions(&width, &height) == SOLAR_OS_NATIVE_ERROR_INVALID_STATE);
    setup();
    slots[0].manifest.worker_stack_bytes=8192;
    slots[0].manifest.minimum_internal_bytes=16384;
    slots[0].manifest.minimum_psram_bytes=262144;
    memory_status=(solar_os_memory_status_t){.internal={.free=65536},.external={.free=1048576},.internal_reserve=32768};
    task_admitted=true;assert(foreground_admit(&slots[0])==ESP_OK);
    assert(reclaim_calls == 0);
    memory_status.internal.free=32768+16384+8192-1;
    assert(foreground_admit(&slots[0])==ESP_ERR_NO_MEM);
    memory_status.internal.free=65536;memory_status.external.free=262143;
    assert(foreground_admit(&slots[0])==ESP_ERR_NO_MEM);
    memory_status.external.free=1048576;task_admitted=false;
    assert(foreground_admit(&slots[0])==ESP_ERR_NO_MEM);
    memory_status.external.free=262143;task_admitted=true;
    reclaim_external_bytes=1;
    unsigned calls_before = reclaim_calls;
    assert(foreground_admit(&slots[0])==ESP_OK);
    assert(reclaim_calls == calls_before + 1);
    /* Released memory is not sufficient merely because a provider unloaded. */
    memory_status.external.free=0;
    calls_before = reclaim_calls;
    assert(foreground_admit(&slots[0])==ESP_ERR_NO_MEM);
    assert(reclaim_calls == calls_before + 1);
    reclaim_external_bytes=0;
    assert(solar_os_native_foreground_entry(&apps[0]) == &slots[0].registry);
    assert(solar_os_native_foreground_claim(&apps[0], "session1", busy, sizeof(busy)) == ESP_OK);
    assert(solar_os_native_foreground_claim(&apps[1], "session2", busy, sizeof(busy)) == ESP_OK);
    assert(solar_os_native_foreground_claim(&apps[0], "other", busy, sizeof(busy)) == ESP_ERR_INVALID_STATE);
    assert(!strcmp(busy, "session1"));
    solar_os_native_foreground_release(&apps[0], "other");
    assert(solar_os_native_foreground_owner(&apps[0], busy, sizeof(busy)));
    solar_os_native_foreground_release(&apps[0], "session1");
    assert(!solar_os_native_foreground_owner(&apps[0], busy, sizeof(busy)));
    assert(solar_os_native_foreground_owner(&apps[1], busy, sizeof(busy)));
    assert(foreground_context_state(&contexts[0])==&first);
    assert(foreground_context_state(&contexts[1])==&second);
    assert(foreground_caller());
    assert(foreground_get_service("foreground", 1, sizeof(foreground_api), &first)==&foreground_api);
    assert(!foreground_get_service("foreground", 1, sizeof(foreground_api), &second));
    current=&token[1]; assert(!foreground_caller()); assert(!foreground_suspend_requested());
    assert(foreground_enable_suspend()==SOLAR_OS_NATIVE_ERROR_INVALID_STATE);
    scope=&second; assert(foreground_caller());
    assert(foreground_get_service("foreground", 1, sizeof(foreground_api), &second)==&foreground_api);
    assert(!foreground_get_service("foreground", 2, sizeof(foreground_api), &second));
    assert(!foreground_get_service("foreground", 1, sizeof(foreground_api)+1, &second));
    assert(!foreground_get_service("bogus", 1, 0, &second));
    assert(!foreground_get_service("vm", 1, 0, &second));
    slots[1].manifest.flags=0; assert(foreground_enable_suspend()==SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED);
    setup();
    solar_os_gfx_t *surface;
    assert(foreground_console_gfx_acquire(&surface) == SOLAR_OS_NATIVE_ERROR_INVALID_STATE);
    assert(!surface);
    first.console = &token[2];
    first.presenter = NULL;
    mode = 6;
    assert(foreground_console_gfx_acquire(&surface) == SOLAR_OS_NATIVE_OK);
    assert(surface == first.gfx && atomic_load(&first.console_gfx_applied));
    assert(!foreground_console_gfx_take_redraw());
    atomic_store(&first.redraw_requested, true);
    current = &token[1];
    assert(!foreground_console_gfx_take_redraw());
    current = &token[0];
    assert(foreground_console_gfx_take_redraw());
    assert(!foreground_console_gfx_take_redraw());
    assert(foreground_console_gfx_release() == SOLAR_OS_NATIVE_OK);
    assert(!atomic_load(&first.console_gfx_applied));
    atomic_store(&first.redraw_requested, true);
    assert(!foreground_console_gfx_take_redraw());
    first.gfx = NULL;
    assert(foreground_console_gfx_acquire(&surface) == SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED);
    assert(!surface);
    setup(); current=&token[2]; mode=1;
    foreground_suspend(&contexts[0]);
    assert(atomic_load(&first.suspended) && !contexts[0].streaming);
    assert(!atomic_load(&first.done) && atomic_load(&first.worker)==&token[0]);
    assert(!atomic_load(&second.suspend_requested) && contexts[1].streaming);
    assert(!deletions && atomic_load(&slots[0].active));
    mode=2; foreground_resume(&contexts[0]);
    assert(contexts[0].streaming && !atomic_load(&first.suspended));
    assert(atomic_load(&first.input_reset) && !atomic_load(&second.input_reset));
    mode=3; foreground_stop(&contexts[0]);
    assert(!atomic_load(&slots[0].active) && atomic_load(&slots[1].active));
    assert(!contexts[0].streaming && contexts[1].streaming && deletions==1);
    assert(!first.keys && second.keys);
    setup(); atomic_store(&first.suspend_requested, true); mode=4;
    assert(foreground_guest_suspend()==SOLAR_OS_NATIVE_OK);
    assert(audio_order < presenter_order && !atomic_load(&first.suspended));
    setup(); atomic_store(&first.suspend_requested, true); mode=5;
    assert(foreground_guest_suspend()==SOLAR_OS_NATIVE_OK);
    assert(atomic_load(&first.stop_requested) && !atomic_load(&first.suspended));
    setup(); foreground_worker_cleanup(&first);
    assert(disk_closed_owner == &first);
    assert(audio_order < presenter_order && !first.audio && !first.presenter);
    assert(second.audio && second.presenter);
    setup(); disk_close_failed = true; foreground_worker_cleanup(&first);
    assert(first.exit_code == 1 && !strcmp(first.detail, "disk image close failed"));
    assert(!first.audio && !first.presenter && second.audio && second.presenter);
    setup(); presenter_fail=true;
    if (!setjmp(reboot)) { foreground_worker_cleanup(&first); assert(0); }
    setup(); mode=0;
    if (!setjmp(reboot)) { foreground_stop(&contexts[0]); assert(0); }
    assert(clock_us >= FOREGROUND_STOP_WAIT_US && !deletions);
    puts("native foreground lifecycle: OK");
    return 0;
}
