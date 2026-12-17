/* Drives the production shutdown stages through the production Port Shell
 * lifecycle and port service. Each scenario runs in its own process because
 * shutdown is a one-way, process-wide state. */
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "freertos/semphr.h"
#include "solar_os_memory.h"
#include "solar_os_port.h"
#include "solar_os_shutdown.h"

#ifndef ESP_ERR_NOT_ALLOWED
#define ESP_ERR_NOT_ALLOWED 0x10D
#endif
#define PORT_SHELL_MAX 4
#define PORT_APP_SESSION_MAX 4
#define PORT_APP_OPERATION_QUEUE_LEN 2
#define PORT_SHELL_DEFAULT_COLS 80
#define PORT_SHELL_DEFAULT_ROWS 24
#define PORT_SHELL_CLOSE_RETRY_MS 25
#define PORT_SHELL_SHUTDOWN_CLOSE_ATTEMPTS 8U
#define PORT_SHELL_SHUTDOWN_RETRY_MS 250U
#define PORT_SHELL_TASK_STACK 24576
#define PORT_SHELL_TASK_PRIORITY 2
#define SOLAR_OS_TASK_STOP_POLL_MS 10
#define SOLAR_OS_TASK_ROLE_FOREGROUND 1
#define SOLAR_OS_PORT_SHELL_SESSION_ID_BASE 16
#define pdPASS 1
#define tskNO_AFFINITY (-1)
#define SOLAR_OS_LOGW(...) ((void)0)
#define RUNTIME_POLL_MS 20U   /* main.c sleeps 20 ms between shutdown polls. */
#define STAGE_TIMEOUT_MS 10000U
#define WORKER_CLOSE_ATTEMPTS 2U

typedef void *TaskHandle_t;
typedef void *QueueHandle_t;
typedef int solar_os_context_t;
typedef int solar_os_app_t;
typedef int solar_os_app_class_t;
typedef int solar_os_tick_stats_t;
typedef int solar_os_vt100_input_t;
typedef int solar_os_shell_terminal_profile_t;
typedef int solar_os_shell_charset_t;
enum { SOLAR_OS_SHELL_TERMINAL_PROFILE_AUTO, SOLAR_OS_SHELL_TERMINAL_PROFILE_VT100 };
enum { SOLAR_OS_SHELL_CHARSET_UTF8, SOLAR_OS_SHELL_IO_KIND_NONE = 0 };
typedef struct {
    solar_os_shell_terminal_profile_t terminal_profile;
    solar_os_shell_charset_t charset;
    uint16_t cols, rows;
} solar_os_port_shell_options_t;
typedef struct { solar_os_port_handle_t port; } solar_os_shell_io_t;
typedef struct { bool used; solar_os_shell_io_t io; } solar_os_shell_session_t;

/* The runtime clock. vTaskDelay and the runtime loop advance it; a blocking
 * driver callback may advance it as well. */
static atomic_uint now_ms;
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
#define xTaskGetTickCount() ((TickType_t)atomic_load(&now_ms))
static _Thread_local bool delays_are_free;

/* These globals must follow the production state definition. */
#include "port_shell_lifecycle_types.inc"
static port_shell_state_t port_shells[PORT_SHELL_MAX];
static portMUX_TYPE port_shells_lock = portMUX_INITIALIZER_UNLOCKED;
static pthread_mutex_t port_shells_mutex = PTHREAD_MUTEX_INITIALIZER;
static _Thread_local unsigned shell_lock_depth;
#undef portENTER_CRITICAL
#undef portEXIT_CRITICAL
#define portENTER_CRITICAL(lock) do { \
    assert((lock) == &port_shells_lock && shell_lock_depth == 0); \
    pthread_mutex_lock(&port_shells_mutex); ++shell_lock_depth; } while (0)
#define portEXIT_CRITICAL(lock) do { \
    assert((lock) == &port_shells_lock && shell_lock_depth == 1); \
    --shell_lock_depth; pthread_mutex_unlock(&port_shells_mutex); } while (0)
static TaskHandle_t port_shell_reserved_task;
static port_shell_state_t *port_shell_reserved_state;

static void port_shell_cleanup(port_shell_state_t *state);
esp_err_t solar_os_port_shell_prepare_shutdown(void);

static void vTaskDelay(TickType_t ticks)
{
    if (!delays_are_free) {
        atomic_fetch_add(&now_ms, ticks);
    }
}

static bool fail_task_creation;
static atomic_uint live_sessions, live_queues;
static solar_os_shell_session_t sessions[PORT_SHELL_MAX];
static int queues[PORT_SHELL_MAX], tasks[PORT_SHELL_MAX];

static solar_os_shell_session_t *solar_os_shell_session_create(void)
{
    for (size_t i = 0; i < PORT_SHELL_MAX; i++) {
        if (!sessions[i].used) {
            sessions[i].used = true;
            atomic_fetch_add(&live_sessions, 1);
            return &sessions[i];
        }
    }
    abort();
}

static void solar_os_shell_session_destroy(solar_os_shell_session_t *created)
{
    assert(created->used);
    created->used = false;
    atomic_fetch_sub(&live_sessions, 1);
}

static QueueHandle_t solar_os_queue_create(unsigned length, size_t item_size)
{
    assert(length == PORT_APP_OPERATION_QUEUE_LEN && item_size == sizeof(void *));
    for (size_t i = 0; i < PORT_SHELL_MAX; i++) {
        if (!queues[i]) {
            queues[i] = 1;
            atomic_fetch_add(&live_queues, 1);
            return &queues[i];
        }
    }
    abort();
}

static void solar_os_queue_delete(QueueHandle_t handle)
{
    int *queue = handle;
    assert(*queue == 1);
    *queue = 0;
    atomic_fetch_sub(&live_queues, 1);
}

static void port_shell_task(void *arg) { (void)arg; }
static int solar_os_task_create_pinned_internal(void (*entry)(void *), const char *name,
    unsigned stack, void *arg, unsigned priority, TaskHandle_t *out, int core, int role)
{
    assert(entry == port_shell_task && strcmp(name, "port_shell") == 0);
    assert(stack == PORT_SHELL_TASK_STACK && priority == PORT_SHELL_TASK_PRIORITY);
    assert(core == tskNO_AFFINITY && role == SOLAR_OS_TASK_ROLE_FOREGROUND);
    if (fail_task_creation) return 0;
    *out = &tasks[(port_shell_state_t *)arg - port_shells];
    return pdPASS;
}

#define solar_os_app_stop_checked(app, context) ((void)(context), (app) != NULL)
#define port_app_release(app) assert((app)->used)
#define solar_os_shell_session_io(created) (&(created)->io)
#define solar_os_shell_io_kind(io) ((void)(io), 1)
#define solar_os_shell_io_set_cursor_visible(io, visible) assert((io) && (visible))
#define solar_os_shell_io_newline(io) assert(io)
#define solar_os_shell_io_writeln(io, text) assert((io) && strcmp((text), "shell stopped") == 0)
#define solar_os_shell_io_flush(io) assert(io)
#define solar_os_shell_session_set_foreground_app(created, app) assert((created) && !(app))
#define solar_os_context_detach_shell_session(context, created) do { (void)(context); assert(created); } while (0)
#define solar_os_context_init(context, term, gfx) do { (void)(context); (void)(term); (void)(gfx); } while (0)
#define solar_os_context_terminal(context) (context)
#define solar_os_context_gfx(context) (context)
#define solar_os_context_copy_session_handlers(context, caller) do { (void)(context); (void)(caller); } while (0)
#define port_shell_terminal_profile_is_valid(profile) ((void)(profile), true)
#define port_shell_charset_is_valid(charset) ((void)(charset), true)
#define port_shell_dimensions_valid(cols, rows) ((cols) > 0 && (rows) > 0)
#define solar_os_shell_io_set_terminal_profile(io, profile) do { (void)(io); (void)(profile); } while (0)
#define solar_os_shell_io_set_charset(io, charset) do { (void)(io); (void)(charset); } while (0)
#define xQueueReceive(handle, item, ticks) ((void)(handle), (void)(item), (void)(ticks), 0)
#define xTaskNotifyGive(handle) assert(handle)
#define xTaskGetCurrentTaskHandle() NULL

static void solar_os_shell_io_init_port(solar_os_shell_io_t *io,
    const solar_os_port_handle_t *port, unsigned cols, unsigned rows)
{
    assert(solar_os_port_handle_valid(port));
    assert(cols == PORT_SHELL_DEFAULT_COLS && rows == PORT_SHELL_DEFAULT_ROWS);
    io->port = *port;
}

#include "port_shell_lifecycle.inc"

size_t strlcpy(char *out, const char *in, size_t capacity)
{
    const size_t length = strlen(in);
    if (capacity > 0) {
        const size_t copied = length < capacity ? length : capacity - 1;
        memcpy(out, in, copied);
        out[copied] = '\0';
    }
    return length;
}

uint64_t solar_os_time_uptime_ms(void) { return 0; }
esp_err_t solar_os_time_get_utc_epoch_ms(uint64_t *out) { *out = 0; return ESP_OK; }
void *solar_os_memory_calloc(size_t count, size_t size, solar_os_memory_class_t kind, const char *tag)
{
    (void)kind;
    (void)tag;
    return calloc(count, size);
}
void solar_os_memory_free(void *memory) { free(memory); }

#define FOREVER UINT32_MAX
#define MAX_ATTEMPTS 64

typedef struct {
    char name[8];
    uint32_t failures;          /* Closes still to refuse; FOREVER never recovers. */
    uint32_t block_ms;          /* Runtime time spent inside each callback. */
    unsigned block_us;          /* Real time, to widen races in threaded runs. */
    bool probe_reentry;
    atomic_uint closes, successes;
    atomic_int in_close;
    uint32_t at[MAX_ATTEMPTS];
    uint8_t id;
    bool stuck_worker;
} fake_port_t;

static fake_port_t ports[PORT_SHELL_MAX];

static esp_err_t driver_close(void *user)
{
    fake_port_t *port = user;
    /* Never inside port_shells_lock, and never twice at once for one claim. */
    assert(shell_lock_depth == 0);
    assert(atomic_fetch_add(&port->in_close, 1) == 0);
    const unsigned attempt = atomic_fetch_add(&port->closes, 1);
    assert(attempt < MAX_ATTEMPTS);
    port->at[attempt] = atomic_load(&now_ms);
    if (port->probe_reentry) {
        /* A session close or a later shutdown poll while this close runs must
         * not start a second release of the same claim. */
        assert(solar_os_port_shell_stop(port->id, false) == ESP_ERR_NOT_FINISHED);
        assert(solar_os_port_shell_prepare_shutdown() == ESP_ERR_NOT_FINISHED);
        assert(atomic_load(&port->closes) == attempt + 1);
    }
    if (port->block_us) usleep(port->block_us);
    atomic_fetch_add(&now_ms, port->block_ms);
    esp_err_t result = ESP_OK;
    if (port->failures > 0) {
        if (port->failures != FOREVER) --port->failures;
        result = ESP_FAIL;
    } else {
        atomic_fetch_add(&port->successes, 1);
    }
    assert(atomic_fetch_sub(&port->in_close, 1) == 1);
    return result;
}

static void add_port(size_t index)
{
    fake_port_t *port = &ports[index];
    snprintf(port->name, sizeof(port->name), "p%u", (unsigned)index);
    const solar_os_port_driver_t driver = {
        .name = port->name,
        .capabilities = SOLAR_OS_PORT_CAP_READ | SOLAR_OS_PORT_CAP_WRITE,
        .close = driver_close,
        .user = port,
    };
    assert(solar_os_port_register(&driver) == ESP_OK);
}

static void open_shell(size_t index)
{
    static solar_os_context_t ctx;
    add_port(index);
    uint8_t id = 0;
    assert(solar_os_port_shell_start_with_options(&ctx, ports[index].name, NULL, false, &id) == ESP_OK);
    assert(id == SOLAR_OS_PORT_SHELL_SESSION_ID_BASE + index);
    ports[index].id = id;
}

/* The worker task notices stop_requested and runs the production cleanup. */
static void run_workers(void)
{
    for (size_t i = 0; i < PORT_SHELL_MAX; i++) {
        portENTER_CRITICAL(&port_shells_lock);
        const bool stop = port_shells[i].used && port_shells[i].task != NULL &&
            port_shells[i].stop_requested && !ports[i].stuck_worker;
        portEXIT_CRITICAL(&port_shells_lock);
        if (stop) port_shell_cleanup(&port_shells[i]);
    }
}

static unsigned later_stages;
static esp_err_t step(solar_os_shutdown_stage_t stage, void *user)
{
    (void)user;
    if (stage == SOLAR_OS_SHUTDOWN_WAKE) return ESP_OK;
    if (stage == SOLAR_OS_SHUTDOWN_PORTS) return solar_os_port_shell_prepare_shutdown();
    ++later_stages;
    return ESP_OK;
}

static uint32_t shutdown_started, shutdown_ended;

/* The runtime loop in main.c: poll, let workers run, sleep 20 ms. */
static esp_err_t run_shutdown(uint32_t budget_ms)
{
    assert(solar_os_shutdown_request() == ESP_OK);
    shutdown_started = atomic_load(&now_ms);
    while (atomic_load(&now_ms) - shutdown_started < budget_ms) {
        solar_os_shutdown_poll(step, NULL, atomic_load(&now_ms));
        if (solar_os_shutdown_error() != ESP_OK ||
            solar_os_shutdown_stage() == SOLAR_OS_SHUTDOWN_COMPLETE) {
            break;
        }
        run_workers();
        atomic_fetch_add(&now_ms, RUNTIME_POLL_MS);
    }
    shutdown_ended = atomic_load(&now_ms);
    return solar_os_shutdown_error();
}

/* Continue a shutdown that a scenario started by hand. */
static void finish_shutdown(void)
{
    while (solar_os_shutdown_error() == ESP_OK &&
           solar_os_shutdown_stage() != SOLAR_OS_SHUTDOWN_COMPLETE) {
        solar_os_shutdown_poll(step, NULL, atomic_load(&now_ms));
        atomic_fetch_add(&now_ms, RUNTIME_POLL_MS);
        assert(atomic_load(&now_ms) < STAGE_TIMEOUT_MS);
    }
}

/* Keep polling a latched shutdown, as main.c does, and prove nothing retries. */
static void poll_latched(uint32_t duration_ms)
{
    unsigned before[PORT_SHELL_MAX];
    for (size_t i = 0; i < PORT_SHELL_MAX; i++) before[i] = atomic_load(&ports[i].closes);
    const uint32_t start = atomic_load(&now_ms);
    while (atomic_load(&now_ms) - start < duration_ms) {
        solar_os_shutdown_poll(step, NULL, atomic_load(&now_ms));
        atomic_fetch_add(&now_ms, RUNTIME_POLL_MS);
    }
    for (size_t i = 0; i < PORT_SHELL_MAX; i++) assert(atomic_load(&ports[i].closes) == before[i]);
}

static void assert_complete(void)
{
    assert(solar_os_shutdown_error() == ESP_OK);
    assert(solar_os_shutdown_stage() == SOLAR_OS_SHUTDOWN_COMPLETE);
    assert(later_stages == SOLAR_OS_SHUTDOWN_COMPLETE - SOLAR_OS_SHUTDOWN_APPS);
    assert(atomic_load(&live_sessions) == 0 && atomic_load(&live_queues) == 0);
    assert(solar_os_port_shell_prepare_shutdown() == ESP_OK);
}

/* A released port is free for a new owner; its driver stays registered. */
static void assert_released(size_t index)
{
    fake_port_t *port = &ports[index];
    assert(!solar_os_port_shell_is_session_id(port->id));
    assert(atomic_load(&port->successes) == 1);
    solar_os_port_handle_t probe = SOLAR_OS_PORT_HANDLE_INIT;
    const uint32_t failures = port->failures;
    port->failures = 0;
    port->probe_reentry = false;
    assert(solar_os_port_claim(port->name, "other", &probe) == ESP_OK);
    assert(solar_os_port_release(&probe) == ESP_OK);
    port->failures = failures;
    atomic_fetch_sub(&port->closes, 1);
    atomic_fetch_sub(&port->successes, 1);
    assert(solar_os_port_unregister(port->name) == ESP_OK);
}

/* A retained claim keeps its slot, generation, handle and owner. */
static void assert_retained(size_t index, const solar_os_port_handle_t *handle, uint32_t generation)
{
    const port_shell_state_t *state = &port_shells[index];
    assert(solar_os_port_shell_is_session_id(ports[index].id));
    assert(state->used && state->task == NULL && !state->close_retrying);
    assert(state->close_error == ESP_FAIL && state->generation == generation);
    assert(solar_os_port_handle_valid(&state->port));
    assert(state->port.index == handle->index && state->port.token == handle->token);
    solar_os_port_handle_t probe = SOLAR_OS_PORT_HANDLE_INIT;
    assert(solar_os_port_claim(ports[index].name, "other", &probe) == ESP_ERR_INVALID_STATE);
    assert(solar_os_port_unregister(ports[index].name) == ESP_ERR_INVALID_STATE);
}

static void assert_spaced(const fake_port_t *port, unsigned first, unsigned last)
{
    for (unsigned i = first + 1; i <= last; i++) {
        assert(port->at[i] - port->at[i - 1] >= PORT_SHELL_SHUTDOWN_RETRY_MS);
    }
}

static void normal(void)
{
    open_shell(0);
    open_shell(1);
    assert(run_shutdown(STAGE_TIMEOUT_MS) == ESP_OK);
    assert_complete();
    assert(ports[0].closes == 1 && ports[1].closes == 1);
    assert_released(0);
    assert_released(1);
}

/* Issue #114 E-01: both worker attempts fail, then the driver recovers. */
static void transient(void)
{
    open_shell(0);
    ports[0].failures = WORKER_CLOSE_ATTEMPTS;
    assert(run_shutdown(STAGE_TIMEOUT_MS) == ESP_OK);
    assert_complete();
    assert(ports[0].closes == WORKER_CLOSE_ATTEMPTS + 1);
    assert_released(0);
}

static void repeated(void)
{
    open_shell(0);
    const unsigned shutdown_failures = PORT_SHELL_SHUTDOWN_CLOSE_ATTEMPTS - 1;
    ports[0].failures = WORKER_CLOSE_ATTEMPTS + shutdown_failures;
    assert(run_shutdown(STAGE_TIMEOUT_MS) == ESP_OK);
    assert_complete();
    assert(ports[0].closes == WORKER_CLOSE_ATTEMPTS + PORT_SHELL_SHUTDOWN_CLOSE_ATTEMPTS);
    assert_spaced(&ports[0], WORKER_CLOSE_ATTEMPTS, ports[0].closes - 1);
    assert(shutdown_ended - shutdown_started < STAGE_TIMEOUT_MS);
    assert_released(0);
}

static void permanent(void)
{
    open_shell(0);
    const solar_os_port_handle_t handle = port_shells[0].port;
    const uint32_t generation = port_shells[0].generation;
    ports[0].failures = FOREVER;
    /* The driver's own error stops shutdown before power-down, within the
     * stage timeout, after a fixed number of spaced attempts. */
    assert(run_shutdown(2 * STAGE_TIMEOUT_MS) == ESP_FAIL);
    assert(solar_os_shutdown_stage() == SOLAR_OS_SHUTDOWN_PORTS && later_stages == 0);
    assert(shutdown_ended - shutdown_started < STAGE_TIMEOUT_MS);
    assert(ports[0].closes == WORKER_CLOSE_ATTEMPTS + PORT_SHELL_SHUTDOWN_CLOSE_ATTEMPTS);
    assert_spaced(&ports[0], WORKER_CLOSE_ATTEMPTS, ports[0].closes - 1);
    assert_retained(0, &handle, generation);
    poll_latched(STAGE_TIMEOUT_MS);
    assert(solar_os_shutdown_error() == ESP_FAIL && later_stages == 0);
    /* An exhausted claim is reported, never retried again by shutdown. */
    assert(solar_os_port_shell_prepare_shutdown() == ESP_FAIL);
    assert(ports[0].closes == WORKER_CLOSE_ATTEMPTS + PORT_SHELL_SHUTDOWN_CLOSE_ATTEMPTS);
    assert_retained(0, &handle, generation);
    /* An explicit session close still retries once the driver recovers. */
    ports[0].failures = 0;
    assert(solar_os_port_shell_stop(ports[0].id, false) == ESP_OK);
    assert_released(0);
    assert(solar_os_port_shell_prepare_shutdown() == ESP_OK);
}

static void multiple(void)
{
    for (size_t i = 0; i < PORT_SHELL_MAX; i++) open_shell(i);
    ports[1].failures = WORKER_CLOSE_ATTEMPTS + 3;
    ports[2].failures = WORKER_CLOSE_ATTEMPTS;
    ports[3].failures = 1;   /* Recovers on the worker's own retry. */
    assert(run_shutdown(STAGE_TIMEOUT_MS) == ESP_OK);
    assert_complete();
    assert(ports[0].closes == 1 && ports[1].closes == WORKER_CLOSE_ATTEMPTS + 4);
    assert(ports[2].closes == WORKER_CLOSE_ATTEMPTS + 1 && ports[3].closes == 2);
    for (size_t i = 0; i < PORT_SHELL_MAX; i++) assert_released(i);
}

/* A permanent failure is reported only after the other claims finished, and
 * does not prevent them from being released. */
static void mixed(void)
{
    open_shell(0);
    open_shell(1);
    const solar_os_port_handle_t handle = port_shells[0].port;
    const uint32_t generation = port_shells[0].generation;
    ports[0].failures = FOREVER;
    ports[1].failures = WORKER_CLOSE_ATTEMPTS + 2;
    assert(run_shutdown(2 * STAGE_TIMEOUT_MS) == ESP_FAIL);
    assert(later_stages == 0);
    assert(ports[0].closes == WORKER_CLOSE_ATTEMPTS + PORT_SHELL_SHUTDOWN_CLOSE_ATTEMPTS);
    assert(ports[1].closes == WORKER_CLOSE_ATTEMPTS + 3);
    assert_released(1);
    assert_retained(0, &handle, generation);
}

/* A session close between shutdown polls releases a retained claim, and
 * shutdown never closes that claim again. */
static void session_close(void)
{
    open_shell(0);
    open_shell(1);
    ports[0].failures = WORKER_CLOSE_ATTEMPTS + 2;
    ports[1].failures = WORKER_CLOSE_ATTEMPTS + 1;
    assert(solar_os_shutdown_request() == ESP_OK);
    solar_os_shutdown_poll(step, NULL, atomic_load(&now_ms));  /* Wake stage. */
    solar_os_shutdown_poll(step, NULL, atomic_load(&now_ms));  /* Ports: stop workers. */
    run_workers();
    atomic_fetch_add(&now_ms, RUNTIME_POLL_MS);
    solar_os_shutdown_poll(step, NULL, atomic_load(&now_ms));  /* First shutdown retry. */
    atomic_fetch_add(&now_ms, RUNTIME_POLL_MS);
    assert(solar_os_shutdown_error() == ESP_OK);
    assert(ports[0].closes == WORKER_CLOSE_ATTEMPTS + 1);
    assert(ports[1].closes == WORKER_CLOSE_ATTEMPTS + 1);
    assert(solar_os_port_shell_stop(ports[1].id, false) == ESP_OK);
    assert(ports[1].closes == WORKER_CLOSE_ATTEMPTS + 2);
    assert(solar_os_port_shell_stop(ports[1].id, false) == ESP_ERR_NOT_FOUND);
    finish_shutdown();
    assert_complete();
    assert(ports[0].closes == WORKER_CLOSE_ATTEMPTS + 3);
    assert(ports[1].closes == WORKER_CLOSE_ATTEMPTS + 2);
    assert_released(0);
    assert_released(1);
}

/* While shutdown retries a claim, neither a session close nor another
 * shutdown poll may start a second release of it. */
static void reentry(void)
{
    open_shell(0);
    ports[0].failures = WORKER_CLOSE_ATTEMPTS + 2;
    assert(solar_os_shutdown_request() == ESP_OK);
    solar_os_shutdown_poll(step, NULL, atomic_load(&now_ms));
    solar_os_shutdown_poll(step, NULL, atomic_load(&now_ms));
    run_workers();
    assert(ports[0].closes == WORKER_CLOSE_ATTEMPTS);
    ports[0].probe_reentry = true;
    finish_shutdown();
    assert_complete();
    assert(ports[0].closes == WORKER_CLOSE_ATTEMPTS + 3);
    assert_released(0);
}

static atomic_bool closer_done;
static atomic_uint closer_calls, closer_unexpected;

static void *session_closer(void *arg)
{
    const uint8_t id = *(const uint8_t *)arg;
    delays_are_free = true;
    while (!atomic_load(&closer_done)) {
        const esp_err_t err = solar_os_port_shell_stop(id, false);
        atomic_fetch_add(&closer_calls, 1);
        if (err != ESP_OK && err != ESP_FAIL && err != ESP_ERR_NOT_FINISHED &&
            err != ESP_ERR_NOT_ALLOWED && err != ESP_ERR_NOT_FOUND) {
            atomic_fetch_add(&closer_unexpected, 1);
        }
        usleep(50);
    }
    return NULL;
}

/* Real threads: a session close loop races the runtime's shutdown polls. */
static void concurrent(void)
{
    for (size_t i = 0; i < PORT_SHELL_MAX; i++) open_shell(i);
    for (size_t i = 0; i < PORT_SHELL_MAX; i++) {
        ports[i].failures = WORKER_CLOSE_ATTEMPTS + 4 + i;
        ports[i].block_us = 200;
    }
    pthread_t closers[PORT_SHELL_MAX];
    for (size_t i = 0; i < PORT_SHELL_MAX; i++) {
        assert(pthread_create(&closers[i], NULL, session_closer, &ports[i].id) == 0);
    }
    assert(solar_os_shutdown_request() == ESP_OK);
    while (solar_os_shutdown_error() == ESP_OK &&
           solar_os_shutdown_stage() != SOLAR_OS_SHUTDOWN_COMPLETE) {
        solar_os_shutdown_poll(step, NULL, atomic_load(&now_ms));
        run_workers();
        atomic_fetch_add(&now_ms, RUNTIME_POLL_MS);
        usleep(100);
        assert(atomic_load(&now_ms) < STAGE_TIMEOUT_MS);
    }
    atomic_store(&closer_done, true);
    for (size_t i = 0; i < PORT_SHELL_MAX; i++) assert(pthread_join(closers[i], NULL) == 0);
    assert(atomic_load(&closer_unexpected) == 0 && atomic_load(&closer_calls) > 0);
    assert_complete();
    for (size_t i = 0; i < PORT_SHELL_MAX; i++) {
        assert(ports[i].closes == WORKER_CLOSE_ATTEMPTS + 5 + i);
        assert_released(i);
    }
}

/* Startup rollback retains a claim whose close failed; shutdown recovers it. */
static void rollback(void)
{
    static solar_os_context_t ctx;
    add_port(0);
    ports[0].failures = WORKER_CLOSE_ATTEMPTS;
    fail_task_creation = true;
    uint8_t id = 0;
    assert(solar_os_port_shell_start_with_options(&ctx, "p0", NULL, false, &id) == ESP_ERR_NO_MEM);
    fail_task_creation = false;
    ports[0].id = SOLAR_OS_PORT_SHELL_SESSION_ID_BASE;
    assert(id == 0 && ports[0].closes == WORKER_CLOSE_ATTEMPTS);
    assert(solar_os_port_shell_is_session_id(ports[0].id) && port_shells[0].task == NULL);
    assert(atomic_load(&live_sessions) == 0 && atomic_load(&live_queues) == 0);
    assert(run_shutdown(STAGE_TIMEOUT_MS) == ESP_OK);
    assert_complete();
    assert(ports[0].closes == WORKER_CLOSE_ATTEMPTS + 1);
    assert_released(0);
}

/* A worker that never stops still ends at the existing stage timeout. */
static void timeout_worker(void)
{
    open_shell(0);
    ports[0].stuck_worker = true;
    assert(run_shutdown(2 * STAGE_TIMEOUT_MS) == ESP_ERR_TIMEOUT);
    assert(shutdown_ended - shutdown_started >= STAGE_TIMEOUT_MS);
    assert(solar_os_shutdown_stage() == SOLAR_OS_SHUTDOWN_PORTS && later_stages == 0);
    assert(ports[0].closes == 0 && port_shells[0].used);
}

/* A close that blocks the runtime for seconds cannot extend the stage past
 * its timeout, and no attempt starts once shutdown has failed. */
static void timeout_blocking(void)
{
    open_shell(0);
    ports[0].failures = FOREVER;
    ports[0].block_ms = 3000;
    assert(run_shutdown(4 * STAGE_TIMEOUT_MS) == ESP_ERR_TIMEOUT);
    assert(solar_os_shutdown_stage() == SOLAR_OS_SHUTDOWN_PORTS && later_stages == 0);
    assert(ports[0].closes > WORKER_CLOSE_ATTEMPTS);
    assert(ports[0].closes < WORKER_CLOSE_ATTEMPTS + PORT_SHELL_SHUTDOWN_CLOSE_ATTEMPTS);
    assert(solar_os_port_handle_valid(&port_shells[0].port));
    poll_latched(STAGE_TIMEOUT_MS);
}

int main(int argc, char **argv)
{
    static const struct { const char *name; void (*run)(void); } scenarios[] = {
        {"normal", normal}, {"transient", transient}, {"repeated", repeated},
        {"permanent", permanent}, {"multiple", multiple}, {"mixed", mixed},
        {"session-close", session_close}, {"reentry", reentry},
        {"concurrent", concurrent},
        {"rollback", rollback}, {"timeout-worker", timeout_worker},
        {"timeout-blocking", timeout_blocking},
    };
    if (argc == 2 && strcmp(argv[1], "--list") == 0) {
        for (size_t i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) puts(scenarios[i].name);
        return 0;
    }
    assert(argc == 2);
    for (size_t i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
        if (strcmp(argv[1], scenarios[i].name) == 0) {
            scenarios[i].run();
            printf("port shell shutdown %s: ok\n", argv[1]);
            return 0;
        }
    }
    return 2;
}
