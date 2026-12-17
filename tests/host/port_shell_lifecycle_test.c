#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/semphr.h"
#include "solar_os_memory.h"
#include "solar_os_port.h"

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
#define xTaskGetTickCount() ((TickType_t)0)
#define PORT_SHELL_TASK_STACK 24576
#define PORT_SHELL_TASK_PRIORITY 2
#define SOLAR_OS_TASK_STOP_POLL_MS 10
#define SOLAR_OS_TASK_ROLE_FOREGROUND 1
#define SOLAR_OS_PORT_SHELL_SESSION_ID_BASE 16
#define pdPASS 1
#define tskNO_AFFINITY (-1)
#define SOLAR_OS_LOGW(...) ((void)0)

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
typedef struct { solar_os_shell_io_t io; } solar_os_shell_session_t;

enum startup_result { START_OK, FAIL_SESSION, FAIL_QUEUE, CANCEL_START, FAIL_TASK };
static enum startup_result startup_result;
static unsigned close_attempts, refusals, session_count, queue_count;
static bool complete_stop_on_delay, check_concurrent_close;
static solar_os_shell_session_t session;
static int queue, task;

/* These globals must follow the production state definition. */
#include "port_shell_lifecycle_types.inc"
static port_shell_state_t port_shells[PORT_SHELL_MAX];
static portMUX_TYPE port_shells_lock = portMUX_INITIALIZER_UNLOCKED;
static unsigned shell_lock_depth;
#undef portENTER_CRITICAL
#undef portEXIT_CRITICAL
#define portENTER_CRITICAL(lock) do { assert((lock) == &port_shells_lock && shell_lock_depth == 0); ++shell_lock_depth; } while (0)
#define portEXIT_CRITICAL(lock) do { assert((lock) == &port_shells_lock && shell_lock_depth == 1); --shell_lock_depth; } while (0)
static TaskHandle_t port_shell_reserved_task;
static port_shell_state_t *port_shell_reserved_state;

static void port_shell_cleanup(port_shell_state_t *state);
esp_err_t solar_os_port_shell_prepare_shutdown(void);
static void vTaskDelay(unsigned ticks)
{
    assert(ticks == PORT_SHELL_CLOSE_RETRY_MS);
    if (complete_stop_on_delay) {
        complete_stop_on_delay = false;
        port_shell_cleanup(&port_shells[0]);
    }
}

static bool solar_os_shutdown_requested(void) { return false; }
static solar_os_shell_session_t *solar_os_shell_session_create(void)
{
    if (startup_result == FAIL_SESSION) return NULL;
    assert(session_count++ == 0);
    return &session;
}

static QueueHandle_t solar_os_queue_create(unsigned length, size_t item_size)
{
    assert(length == PORT_APP_OPERATION_QUEUE_LEN && item_size == sizeof(void *));
    if (startup_result == FAIL_QUEUE) return NULL;
    if (startup_result == CANCEL_START) {
        assert(solar_os_port_shell_prepare_shutdown() == ESP_ERR_NOT_FINISHED);
    }
    assert(queue_count++ == 0);
    return &queue;
}

static void solar_os_queue_delete(QueueHandle_t handle)
{
    assert(handle == &queue && queue_count == 1);
    --queue_count;
}

static void solar_os_shell_session_destroy(solar_os_shell_session_t *created)
{
    assert(created == &session && session_count == 1);
    --session_count;
}

static void port_shell_task(void *arg) { (void)arg; }
static int solar_os_task_create_pinned_internal(void (*entry)(void *), const char *name,
    unsigned stack, void *arg, unsigned priority, TaskHandle_t *out, int core, int role)
{
    assert(entry == port_shell_task && strcmp(name, "port_shell") == 0);
    assert(stack == PORT_SHELL_TASK_STACK && arg == &port_shells[0]);
    assert(priority == PORT_SHELL_TASK_PRIORITY && core == tskNO_AFFINITY);
    assert(role == SOLAR_OS_TASK_ROLE_FOREGROUND);
    if (startup_result == FAIL_TASK) return 0;
    *out = &task;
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
#define solar_os_context_copy_session_handlers(context, caller) do { assert(context); assert(caller); } while (0)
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

static esp_err_t driver_close(void *user)
{
    (void)user;
    assert(shell_lock_depth == 0);
    assert(session_count == 0 && queue_count == 0);
    ++close_attempts;
    if (check_concurrent_close) {
        const uint8_t id = SOLAR_OS_PORT_SHELL_SESSION_ID_BASE;
        assert(solar_os_port_shell_stop(id, true) == ESP_ERR_NOT_FINISHED);
        assert(solar_os_port_shell_prepare_shutdown() == ESP_ERR_NOT_FINISHED);
    }
    if (refusals > 0) {
        --refusals;
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

static void assert_claim_pending(uint8_t id)
{
    assert(solar_os_port_shell_is_session_id(id));
    assert(solar_os_port_shell_session_count() == 0);
    assert(port_shells[0].task == NULL);
    assert(solar_os_port_handle_valid(&port_shells[0].port));
    /* Shutdown retries this claim; port_shell_shutdown_test.c covers it. */
    assert(port_shells[0].close_error == ESP_ERR_TIMEOUT && !port_shells[0].close_retrying);
    solar_os_port_handle_t probe = SOLAR_OS_PORT_HANDLE_INIT;
    assert(solar_os_port_claim("probe", "other", &probe) == ESP_ERR_INVALID_STATE);
    assert(solar_os_port_unregister("probe") == ESP_ERR_INVALID_STATE);
}

int main(void)
{
    const solar_os_port_driver_t driver = {
        .name = "probe", .capabilities = SOLAR_OS_PORT_CAP_READ | SOLAR_OS_PORT_CAP_WRITE,
        .close = driver_close,
    };
    assert(solar_os_port_register(&driver) == ESP_OK);
    solar_os_context_t ctx = 0;
    const uint8_t id = SOLAR_OS_PORT_SHELL_SESSION_ID_BASE;

    for (unsigned failures = 0; failures <= 2; ++failures) {
        uint8_t new_id = 0;
        assert(solar_os_port_shell_start_with_options(&ctx, "probe", NULL, false, &new_id) == ESP_OK);
        assert(new_id == id && solar_os_port_shell_session_count() == 1);
        assert(solar_os_port_shell_stop(id, false) == ESP_ERR_NOT_ALLOWED);
        refusals = failures;
        close_attempts = 0;
        complete_stop_on_delay = true;
        assert(solar_os_port_shell_stop(id, true) == (failures < 2 ? ESP_OK : ESP_ERR_TIMEOUT));
        assert(close_attempts == (failures == 0 ? 1U : 2U));
        if (failures == 2) {
            assert_claim_pending(id);
            refusals = 1;
            check_concurrent_close = true;
            assert(solar_os_port_shell_stop(id, false) == ESP_ERR_TIMEOUT);
            assert_claim_pending(id);
            assert(solar_os_port_shell_stop(id, false) == ESP_OK);
            check_concurrent_close = false;
            assert(close_attempts == 4);
        }
        assert(!solar_os_port_shell_is_session_id(id));
    }

    for (startup_result = FAIL_SESSION; startup_result <= FAIL_TASK; ++startup_result) {
        uint8_t new_id = 0;
        close_attempts = 0;
        refusals = 2;
        const esp_err_t expected = startup_result == CANCEL_START ? ESP_ERR_INVALID_STATE : ESP_ERR_NO_MEM;
        assert(solar_os_port_shell_start_with_options(&ctx, "probe", NULL, false, &new_id) == expected);
        assert(new_id == 0 && close_attempts == 2);
        assert_claim_pending(id);
        assert(solar_os_port_shell_stop(id, false) == ESP_OK);
        assert(!solar_os_port_shell_is_session_id(id));
    }

    assert(solar_os_port_shell_prepare_shutdown() == ESP_OK);
    assert(solar_os_port_unregister("probe") == ESP_OK);
    puts("Port Shell cleanup and startup rollback preserve failed closes for retry");
}
