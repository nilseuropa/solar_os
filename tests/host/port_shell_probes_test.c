#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "solar_os_shell_io.h"

#define PORT_SHELL_IDENTITY_PROBE_TIMEOUT_MS 200U
#define PORT_SHELL_IDENTITY_PROBE_READ_MS 25U
#define PORT_SHELL_SIZE_PROBE_TIMEOUT_MS 200U
#define PORT_SHELL_SIZE_PROBE_READ_MS 25U
#define PORT_SHELL_SIZE_PROBE_MIN_COLS 20U
#define PORT_SHELL_SIZE_PROBE_MIN_ROWS 8U
#define PORT_SHELL_SIZE_PROBE_MAX_COLS 300U
#define PORT_SHELL_SIZE_PROBE_MAX_ROWS 120U
#define TAG "port_shell_probes_test"
#define SOLAR_OS_LOGI(...) ((void)0)

struct solar_os_shell_session {
    int unused;
};

typedef struct {
    solar_os_shell_session_t *session;
    solar_os_port_handle_t port;
    const char *port_name;
} port_shell_state_t;

typedef bool (*port_shell_probe_match_fn)(const uint8_t *data,
                                          size_t len,
                                          void *user);
typedef struct {
    uint16_t rows;
    uint16_t cols;
} port_shell_size_match_t;

static uint32_t now_ms;
static uint32_t port_shell_now_ms(void)
{
    return now_ms;
}

static solar_os_shell_io_t io;
static solar_os_shell_session_t session;
static port_shell_state_t state;

static uint8_t tx[128];
static size_t tx_len;
static uint8_t wire[256];
static size_t wire_len;
static bool flushed;
static bool has_flush = true;
static bool write_fail;
static esp_err_t flush_status = ESP_OK;
static uint32_t write_delay_ms;
static uint32_t flush_delay_ms;
static uint32_t last_flush_timeout;
static unsigned write_calls;
static unsigned flush_calls;
static unsigned read_calls;
static bool read_before_flush;
static uint32_t last_read_timeout;
static const uint8_t *response;
static size_t response_len;
static size_t response_pos;
static size_t response_chunk = 1;
static uint16_t dimensions_cols;
static uint16_t dimensions_rows;
static unsigned dimensions_calls;

static void reset_fixture(void)
{
    now_ms = 0;
    memset(&io, 0, sizeof(io));
    memset(&session, 0, sizeof(session));
    io.kind = SOLAR_OS_SHELL_IO_KIND_PORT;
    state.session = &session;
    state.port = (solar_os_port_handle_t){.index = 0, .token = 1};
    state.port_name = "test0";
    tx_len = 0;
    wire_len = 0;
    flushed = false;
    has_flush = true;
    write_fail = false;
    flush_status = ESP_OK;
    write_delay_ms = 0;
    flush_delay_ms = 0;
    last_flush_timeout = 0;
    write_calls = 0;
    flush_calls = 0;
    read_calls = 0;
    read_before_flush = false;
    last_read_timeout = 0;
    response = NULL;
    response_len = 0;
    response_pos = 0;
    response_chunk = 1;
    dimensions_cols = 0;
    dimensions_rows = 0;
    dimensions_calls = 0;
}

static void set_response(const char *text)
{
    response = (const uint8_t *)text;
    response_len = strlen(text);
    response_pos = 0;
}

solar_os_shell_io_t *solar_os_shell_session_io(solar_os_shell_session_t *session_arg)
{
    assert(session_arg == &session);
    return &io;
}

solar_os_shell_io_kind_t solar_os_shell_io_kind(const solar_os_shell_io_t *io_arg)
{
    return io_arg != NULL ? io_arg->kind : SOLAR_OS_SHELL_IO_KIND_NONE;
}

esp_err_t solar_os_shell_io_write_raw(solar_os_shell_io_t *io_arg,
                                      const char *data,
                                      size_t len)
{
    assert(io_arg == &io && data != NULL);
    ++write_calls;
    now_ms += write_delay_ms;
    if (write_fail) {
        return ESP_FAIL;
    }
    assert(tx_len + len <= sizeof(tx));
    memcpy(tx + tx_len, data, len);
    tx_len += len;
    if (!has_flush) {
        assert(wire_len + len <= sizeof(wire));
        memcpy(wire + wire_len, data, len);
        wire_len += len;
    }
    return ESP_OK;
}

void solar_os_shell_io_set_dimensions(solar_os_shell_io_t *io_arg,
                                      uint16_t cols,
                                      uint16_t rows)
{
    assert(io_arg == &io);
    dimensions_cols = cols;
    dimensions_rows = rows;
    ++dimensions_calls;
}

bool solar_os_port_handle_valid(const solar_os_port_handle_t *handle)
{
    return handle != NULL && handle->index == 0 && handle->token == 1;
}

esp_err_t solar_os_port_flush(const solar_os_port_handle_t *handle,
                              uint32_t timeout_ms)
{
    assert(solar_os_port_handle_valid(handle));
    ++flush_calls;
    last_flush_timeout = timeout_ms;
    now_ms += flush_delay_ms;
    if (flush_status != ESP_OK) {
        return flush_status;
    }
    if (has_flush) {
        assert(wire_len + tx_len <= sizeof(wire));
        memcpy(wire + wire_len, tx, tx_len);
        wire_len += tx_len;
        tx_len = 0;
        flushed = true;
    }
    return ESP_OK;
}

esp_err_t solar_os_port_read(const solar_os_port_handle_t *handle,
                             uint8_t *data,
                             size_t len,
                             uint32_t timeout_ms,
                             size_t *read_len)
{
    assert(solar_os_port_handle_valid(handle) && data != NULL && read_len != NULL);
    ++read_calls;
    last_read_timeout = timeout_ms;
    if (has_flush && !flushed && flush_status != ESP_ERR_TIMEOUT) {
        read_before_flush = true;
        now_ms += timeout_ms;
        return ESP_ERR_TIMEOUT;
    }
    if (response_pos < response_len) {
        size_t chunk = response_len - response_pos;
        if (chunk > response_chunk) {
            chunk = response_chunk;
        }
        if (chunk > len) {
            chunk = len;
        }
        memcpy(data, response + response_pos, chunk);
        response_pos += chunk;
        *read_len = chunk;
        now_ms += 1;
        return ESP_OK;
    }
    now_ms += timeout_ms;
    return ESP_ERR_TIMEOUT;
}

#include "probes.inc"

static void test_identity_fragmented_after_flush(void)
{
    reset_fixture();
    set_response("\x1b[?1;2c");
    response_chunk = 2;
    assert(port_shell_probe_terminal_identity(&state));
    assert(write_calls == 1 && flush_calls == 1);
    assert(read_calls >= 2 && !read_before_flush);
    assert(wire_len == 3 && memcmp(wire, "\x1b[c", 3) == 0);
}

static void test_identity_write_failure(void)
{
    reset_fixture();
    write_fail = true;
    assert(!port_shell_probe_terminal_identity(&state));
    assert(write_calls == 1 && flush_calls == 0 && read_calls == 0);
}

static void test_identity_flush_timeout_then_response(void)
{
    reset_fixture();
    set_response("\x1b[?1;2c");
    flush_status = ESP_ERR_TIMEOUT;
    flush_delay_ms = 10;
    assert(port_shell_probe_terminal_identity(&state));
    assert(flush_calls == 1 && read_calls > 0);
    assert(last_read_timeout > 0 && last_read_timeout <= 25);
}

static void test_identity_flush_timeout_consumes_deadline(void)
{
    reset_fixture();
    set_response("\x1b[?1;2c");
    flush_status = ESP_ERR_TIMEOUT;
    flush_delay_ms = 200;
    assert(!port_shell_probe_terminal_identity(&state));
    assert(flush_calls == 1 && read_calls == 0);
}

static void test_identity_permanent_flush_failure(void)
{
    reset_fixture();
    set_response("\x1b[?1;2c");
    flush_status = ESP_FAIL;
    assert(!port_shell_probe_terminal_identity(&state));
    assert(flush_calls == 1 && read_calls == 0);
}

static void test_identity_write_does_not_reduce_flush_budget(void)
{
    reset_fixture();
    set_response("\x1b[?1;2c");
    write_delay_ms = 50;
    assert(port_shell_probe_terminal_identity(&state));
    assert(flush_calls == 1 && last_flush_timeout == 200);
}

static void test_identity_slow_write_200ms(void)
{
    reset_fixture();
    set_response("\x1b[?1;2c");
    write_delay_ms = 200;
    assert(port_shell_probe_terminal_identity(&state));
    assert(flush_calls == 1 && read_calls > 0);
    assert(last_flush_timeout == 200 && last_read_timeout > 0);
}

static void test_identity_write_longer_than_budget(void)
{
    reset_fixture();
    set_response("\x1b[?1;2c");
    write_delay_ms = 500;
    assert(port_shell_probe_terminal_identity(&state));
    assert(flush_calls == 1 && read_calls > 0);
    assert(last_flush_timeout == 200);
}

static void test_identity_shared_deadline(void)
{
    reset_fixture();
    set_response("\x1b[0c");
    flush_delay_ms = 190;
    assert(port_shell_probe_terminal_identity(&state));
    assert(flush_calls == 1);
    assert(last_flush_timeout == 200);
    assert(last_read_timeout > 0 && last_read_timeout <= 10);
}

static void test_size_fragmented_sets_dimensions(void)
{
    reset_fixture();
    set_response("\x1b[24;80R");
    response_chunk = 2;
    port_shell_probe_terminal_size(&state);
    assert(dimensions_calls == 1);
    assert(dimensions_cols == 80 && dimensions_rows == 24);
    assert(flush_calls == 1 && !read_before_flush);
}

static void test_size_slow_write_200ms(void)
{
    reset_fixture();
    set_response("\x1b[24;80R");
    write_delay_ms = 200;
    port_shell_probe_terminal_size(&state);
    assert(dimensions_calls == 1);
    assert(dimensions_cols == 80 && dimensions_rows == 24);
    assert(flush_calls == 1 && last_flush_timeout == 200);
}

static void test_size_write_longer_than_budget(void)
{
    reset_fixture();
    set_response("\x1b[24;80R");
    write_delay_ms = 500;
    port_shell_probe_terminal_size(&state);
    assert(dimensions_calls == 1);
    assert(dimensions_cols == 80 && dimensions_rows == 24);
    assert(flush_calls == 1 && last_flush_timeout == 200);
}

static void test_size_write_failure_keeps_fallback(void)
{
    reset_fixture();
    write_fail = true;
    port_shell_probe_terminal_size(&state);
    assert(dimensions_calls == 0);
    assert(flush_calls == 0 && read_calls == 0);
}

static void test_size_flush_failure_keeps_fallback(void)
{
    reset_fixture();
    set_response("\x1b[24;80R");
    flush_status = ESP_FAIL;
    port_shell_probe_terminal_size(&state);
    assert(dimensions_calls == 0);
    assert(read_calls == 0);
}

static void test_unflushed_driver_is_still_supported(void)
{
    reset_fixture();
    has_flush = false;
    set_response("\x1b[?1;2c");
    assert(port_shell_probe_terminal_identity(&state));
    assert(flush_calls == 1 && !read_before_flush);
}

static void test_non_port_io_does_nothing(void)
{
    reset_fixture();
    io.kind = SOLAR_OS_SHELL_IO_KIND_TERMINAL;
    set_response("\x1b[?1;2c");
    assert(!port_shell_probe_terminal_identity(&state));
    port_shell_probe_terminal_size(&state);
    assert(write_calls == 0 && flush_calls == 0 && read_calls == 0);
    assert(dimensions_calls == 0);
}

int main(void)
{
    test_identity_fragmented_after_flush();
    test_identity_write_failure();
    test_identity_flush_timeout_then_response();
    test_identity_flush_timeout_consumes_deadline();
    test_identity_permanent_flush_failure();
    test_identity_write_does_not_reduce_flush_budget();
    test_identity_slow_write_200ms();
    test_identity_write_longer_than_budget();
    test_identity_shared_deadline();
    test_size_fragmented_sets_dimensions();
    test_size_slow_write_200ms();
    test_size_write_longer_than_budget();
    test_size_write_failure_keeps_fallback();
    test_size_flush_failure_keeps_fallback();
    test_unflushed_driver_is_still_supported();
    test_non_port_io_does_nothing();
    return 0;
}
