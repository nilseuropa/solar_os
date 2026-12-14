#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "solar_os_vt100.h"

typedef int esp_err_t;
#define ESP_OK 0
#define SOLAR_OS_SHELL_TERMINAL_PROFILE_AUTO 0
#define SOLAR_OS_SHELL_TERMINAL_PROFILE_VT100 3
#define SOLAR_OS_SHELL_TERMINAL_PROFILE_DUMB 1
#define ESP_ERR_TIMEOUT 2

#define PORT_SHELL_READ_BUF 64
#define PORT_SHELL_READ_TIMEOUT_MS 50U
#define PORT_SHELL_ESC_FLUSH_MS 40U
#define PORT_SHELL_TICK_MS 100U
#define PORT_SHELL_MAX 1
#define TAG "cycle-test"
#define SOLAR_OS_LOGI(...) ((void)0)
#define SOLAR_OS_LOGW(...) ((void)0)

typedef struct { int unused; } solar_os_context_t;
typedef struct { int unused; } solar_os_shell_session_t;
typedef struct { int unused; } solar_os_app_t;
typedef struct { const solar_os_app_t *app; } port_app_session_t;
typedef struct { int unused; } solar_os_tick_stats_t;

typedef struct {
    char buffer[256];
    size_t buffer_len;
} solar_os_shell_io_t;

typedef struct {
    bool used;
    uint32_t generation;
    void *task;
    bool running;
    uint8_t requested_terminal_profile;
    bool configured_size;
    uint16_t configured_cols;
    uint16_t configured_rows;
    uint8_t terminal_profile;
    bool run_startup;
    int last_error;
    solar_os_shell_session_t *session;
    solar_os_context_t ctx;
    solar_os_vt100_input_t input;
    const solar_os_app_t *tick_app;
    solar_os_tick_stats_t tick_stats;
    port_app_session_t *active_app_session;
    int port;
} port_shell_state_t;

static int port_shells_lock;
#define portENTER_CRITICAL(lock) do { (void)(lock); } while (0)
#define portEXIT_CRITICAL(lock) do { (void)(lock); } while (0)

static solar_os_shell_session_t session;
static solar_os_shell_io_t io;
static port_app_session_t app_session;
static solar_os_app_t app;
static port_shell_state_t state;
static const uint8_t *read_batch;
static size_t read_batch_len;
static bool first_read = true;
static bool inject_esc_on_second_read;
static bool stop;
static bool tick_activity;
static bool tick_is_async;
static unsigned flush_calls;
static char wire[1024];
static size_t wire_len;
static uint32_t now_ms;

static bool port_shell_emit_char(char ch, void *user);

static void *xTaskGetCurrentTaskHandle(void) { return (void *)1; }

static bool port_shell_should_stop(const port_shell_state_t *s)
{
    (void)s;
    return stop;
}

static uint32_t port_shell_now_ms(void) { return now_ms += 10; }
static uint32_t port_shell_read_timeout_ms(port_shell_state_t *s)
{
    (void)s;
    return PORT_SHELL_READ_TIMEOUT_MS;
}

static esp_err_t solar_os_port_read(const int *port,
                                   uint8_t *data,
                                   size_t len,
                                   uint32_t timeout,
                                   size_t *read_len)
{
    (void)port; (void)len; (void)timeout;
    if (first_read) {
        first_read = false;
        assert(read_batch_len <= PORT_SHELL_READ_BUF);
        memcpy(data, read_batch, read_batch_len);
        *read_len = read_batch_len;
        return read_batch_len ? 0 : 1;
    }
    if (inject_esc_on_second_read) {
        inject_esc_on_second_read = false;
        assert(solar_os_vt100_input_feed_byte(&state.input, 0x1b,
                                                port_shell_emit_char, &state));
        now_ms += 50;
    }
    stop = true;
    *read_len = 0;
    return 1;
}

static solar_os_shell_io_t *solar_os_shell_session_io(solar_os_shell_session_t *s)
{
    (void)s;
    return &io;
}

static void solar_os_shell_io_set_terminal_profile(solar_os_shell_io_t *p, int profile)
{ (void)p; (void)profile; }
static int solar_os_shell_io_terminal_profile(const solar_os_shell_io_t *p)
{ (void)p; return 3; }
static bool port_shell_probe_terminal_identity(port_shell_state_t *s)
{ (void)s; return true; }
static void port_shell_probe_terminal_size(port_shell_state_t *s)
{ (void)s; }
static void port_shell_reset_terminal_state(port_shell_state_t *s) { (void)s; }
static void solar_os_shell_io_set_dimensions(solar_os_shell_io_t *io, uint16_t cols, uint16_t rows)
{ (void)io; (void)cols; (void)rows; }
static void vTaskDelay(uint32_t ticks) { (void)ticks; }
static void port_shell_apply_dimensions(port_shell_state_t *s) { (void)s; }
static esp_err_t solar_os_shell_session_start(void *ctx, void *s, void *p,
                                               bool preserve, bool startup)
{ (void)ctx; (void)s; (void)p; (void)preserve; (void)startup; return 0; }
static void port_shell_process_requests(port_shell_state_t *s)
{ (void)s; }
static void port_shell_process_app_operations(port_shell_state_t *s)
{ (void)s; }
static bool port_shell_send_tick(port_shell_state_t *s, uint32_t now)
{
    (void)s; (void)now;
    if (!tick_activity) return false;
    tick_activity = false;
    return tick_is_async;
}
static const solar_os_app_t *port_shell_foreground_app(port_shell_state_t *s)
{
    return s != NULL && s->active_app_session != NULL ?
        s->active_app_session->app : NULL;
}
static void port_shell_cleanup(port_shell_state_t *s, uint32_t generation)
{ (void)generation; if (s) s->used = false; stop = true; }
static bool port_shell_feed_byte(port_shell_state_t *state, uint8_t byte)
{
    return port_shell_emit_char((char)byte, state);
}

static void io_append(const char *text, size_t len)
{
    assert(io.buffer_len + len < sizeof(io.buffer));
    memcpy(io.buffer + io.buffer_len, text, len);
    io.buffer_len += len;
}

static esp_err_t solar_os_shell_io_flush(solar_os_shell_io_t *p)
{
    (void)p;
    ++flush_calls;
    assert(wire_len + io.buffer_len <= sizeof(wire));
    memcpy(wire + wire_len, io.buffer, io.buffer_len);
    wire_len += io.buffer_len;
    io.buffer_len = 0;
    return 0;
}

static bool port_shell_emit_char(char ch, void *user)
{
    port_shell_state_t *s = (port_shell_state_t *)user;
    if (s->active_app_session != NULL) {
        if (ch == 'q') {
            s->active_app_session = NULL;
            io_append("PROMPT", 6);
        } else {
            io_append("APP", 3);
        }
        return true;
    }
    if (ch == 'o') {
        app_session.app = &app;
        s->active_app_session = &app_session;
        io_append("START", 5);
        return true;
    }
    if (ch == '\x1b') {
        io_append("ESCREDRAW", 9);
        return true;
    }
    io_append(&ch, 1);
    return true;
}

#ifndef CYCLE_INC
#define CYCLE_INC "cycle.inc"
#endif
#include CYCLE_INC

static void reset_case(const char *batch, bool app_start)
{
    memset(&io, 0, sizeof(io));
    memset(&state, 0, sizeof(state));
    memset(&app_session, 0, sizeof(app_session));
    memset(wire, 0, sizeof(wire));
    state.used = true;
    state.session = &session;
    state.active_app_session = app_start ? &app_session : NULL;
    app_session.app = &app;
    read_batch = (const uint8_t *)batch;
    read_batch_len = strlen(batch);
    first_read = true;
    stop = false;
    flush_calls = 0;
    wire_len = 0;
    now_ms = 0;
    inject_esc_on_second_read = false;
    tick_activity = false;
    tick_is_async = false;
}

int main(void)
{
    reset_case("abc", false);
    port_shell_run(&state);
    assert(flush_calls == 1 && wire_len == 3 && memcmp(wire, "abc", 3) == 0);

    reset_case("qabc", true);
    port_shell_run(&state);
    assert(flush_calls == 1);
    assert(wire_len == 9 && memcmp(wire, "PROMPTabc", 9) == 0);

    reset_case("o", false);
    port_shell_run(&state);
    assert(flush_calls == 0 && wire_len == 0);

    reset_case("xy", true);
    port_shell_run(&state);
    assert(flush_calls == 0 && wire_len == 0);

    reset_case("", false);
    tick_activity = true;
    tick_is_async = false;
    port_shell_run(&state);
    assert(flush_calls == 0);

    reset_case("", false);
    tick_activity = true;
    tick_is_async = true;
    port_shell_run(&state);
    assert(flush_calls == 1 && wire_len == 0);

    reset_case("", false);
    inject_esc_on_second_read = true;
    port_shell_run(&state);
    assert(flush_calls == 1 && wire_len == 9 && memcmp(wire, "ESCREDRAW", 9) == 0);

    return 0;
}
