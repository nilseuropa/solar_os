#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "solar_os_shell_line.h"
#include "solar_os_native_client_ui_utf8.h"
#include "solar_os_vt100.h"
#include "solar_os_keys.h"
#include "solar_os_utf8.h"

typedef int esp_err_t;
#define ESP_OK 0

typedef struct {
    char input[64];
    size_t input_len;
    size_t input_cursor;
    size_t input_view_offset;
    size_t input_row;
    size_t input_col;
    bool history_browsing;
    int history_index;
    bool previous_key_was_tab;
} solar_os_shell_session_t;

typedef struct {
    bool cursor_addressable;
    uint16_t cols;
    char buffer[1024];
    size_t buffer_len;
} solar_os_shell_io_t;

typedef struct {
    solar_os_shell_session_t *session;
    solar_os_shell_io_t *io;
} solar_os_context_t;

#define shell_session(ctx) ((ctx)->session)
#define shell_io(ctx) ((ctx)->io)

static char wire[2048];
static size_t wire_len;
static unsigned flush_calls;
static const char *clipboard_text = "paste";
static size_t clipboard_len = 5;

static void append(char *buffer, size_t *length, const char *text, size_t len)
{
    assert(*length + len < 1024);
    memcpy(buffer + *length, text, len);
    *length += len;
}

esp_err_t solar_os_shell_io_put_char(solar_os_shell_io_t *io, char ch)
{
    append(io->buffer, &io->buffer_len, &ch, 1);
    return ESP_OK;
}

esp_err_t solar_os_shell_io_write_len(solar_os_shell_io_t *io, const char *text, size_t len);

esp_err_t solar_os_shell_io_write(solar_os_shell_io_t *io, const char *text)
{
    return solar_os_shell_io_write_len(io, text, strlen(text));
}

esp_err_t solar_os_shell_io_write_len(solar_os_shell_io_t *io,
                                      const char *text,
                                      size_t len)
{
    append(io->buffer, &io->buffer_len, text, len);
    return ESP_OK;
}

esp_err_t solar_os_shell_io_redraw_input_line(solar_os_shell_io_t *io,
                                        size_t row,
                                        size_t col,
                                        const char *text,
                                        size_t text_len,
                                        size_t cursor_offset)
{
    (void)row; (void)col; (void)cursor_offset;
    append(io->buffer, &io->buffer_len, "\x1b[R", 3);
    append(io->buffer, &io->buffer_len, text, text_len);
    return ESP_OK;
}

uint16_t solar_os_shell_io_cols(const solar_os_shell_io_t *io)
{
    return io->cols;
}

bool solar_os_shell_io_is_cursor_addressable(const solar_os_shell_io_t *io)
{
    return io->cursor_addressable;
}

esp_err_t solar_os_shell_io_flush(solar_os_shell_io_t *io)
{
    if (io->buffer_len > 0) {
        assert(wire_len + io->buffer_len < sizeof(wire));
        memcpy(wire + wire_len, io->buffer, io->buffer_len);
        wire_len += io->buffer_len;
        io->buffer_len = 0;
        ++flush_calls;
    }
    return ESP_OK;
}

const char *solar_os_clipboard_data(size_t *length)
{
    *length = clipboard_len;
    return clipboard_text;
}

static bool solar_os_tui_io_uses_unicode_cells(const solar_os_shell_io_t *io)
{
    return io->cursor_addressable;
}

static unsigned solar_os_tui_unicode_cell_width(uint32_t codepoint)
{
    if (codepoint == 0x4e2dU) return 2U;
    return codepoint == 0x301U ? 0U : 1U;
}

#include "shell_echo.inc"

static void reset(solar_os_context_t *ctx, bool addressable)
{
    memset(ctx->session, 0, sizeof(*ctx->session));
    memset(ctx->io, 0, sizeof(*ctx->io));
    ctx->io->cursor_addressable = addressable;
    ctx->io->cols = 40;
    wire_len = 0;
    flush_calls = 0;
}

static void explicit_fixture_flush(solar_os_context_t *ctx)
{
    (void)solar_os_shell_io_flush(ctx->io);
}

static char emitted_keys[16];
static size_t emitted_count;

static bool record_key(char ch, void *user)
{
    (void)user;
    assert(emitted_count < sizeof(emitted_keys));
    emitted_keys[emitted_count++] = ch;
    return true;
}

static void test_fragmented_escape_sequences(void)
{
    solar_os_vt100_input_t input;
    solar_os_vt100_input_init(&input);
    emitted_count = 0;
    const uint8_t csi_left[] = {0x1b, '['};
    assert(solar_os_vt100_input_feed(&input, csi_left, sizeof(csi_left),
                                     record_key, NULL) == sizeof(csi_left));
    assert(emitted_count == 0);
    const uint8_t finish_left[] = {'D'};
    assert(solar_os_vt100_input_feed(&input, finish_left, sizeof(finish_left),
                                     record_key, NULL) == 1);
    assert(emitted_count == 1 && (uint8_t)emitted_keys[0] == (uint8_t)SOLAR_OS_KEY_LEFT);

    emitted_count = 0;
    const uint8_t two_sequences[] = {
        0x1b, '[', 'C', 0x1b, '[', 'D',
    };
    assert(solar_os_vt100_input_feed(&input, two_sequences,
                                     sizeof(two_sequences),
                                     record_key, NULL) == sizeof(two_sequences));
    assert(emitted_count == 2);
    assert((uint8_t)emitted_keys[0] == (uint8_t)SOLAR_OS_KEY_RIGHT);
    assert((uint8_t)emitted_keys[1] == (uint8_t)SOLAR_OS_KEY_LEFT);

    solar_os_vt100_input_init(&input);
    emitted_count = 0;
    const uint8_t lone_escape[] = {0x1b};
    assert(solar_os_vt100_input_feed(&input, lone_escape, 1, record_key, NULL) == 1);
    assert(solar_os_vt100_input_flush(&input, record_key, NULL));
    assert(emitted_count == 1 && (uint8_t)emitted_keys[0] == (uint8_t)SOLAR_OS_KEY_ESCAPE);
}

int main(void)
{
    solar_os_shell_session_t session;
    solar_os_shell_io_t io;
    solar_os_context_t ctx = { &session, &io };
    solar_os_shell_session_t *s = &session;

    reset(&ctx, false);
    shell_insert_text(&ctx, "a", 1);
    assert(io.buffer_len == 1 && wire_len == 0);
    explicit_fixture_flush(&ctx);
    assert(wire_len == 1 && wire[0] == 'a' && flush_calls == 1);

    reset(&ctx, false);
    shell_insert_text(&ctx, "a", 1);
    shell_insert_text(&ctx, "b", 1);
    shell_insert_text(&ctx, "c", 1);
    assert(io.buffer_len == 3 && wire_len == 0);
    explicit_fixture_flush(&ctx);
    assert(wire_len == 3 && memcmp(wire, "abc", 3) == 0 && flush_calls == 1);

    reset(&ctx, false);
    strcpy(s->input, "ab");
    s->input_len = 2;
    s->input_cursor = 2;
    shell_backspace(&ctx);
    assert(io.buffer_len == 3 && memcmp(io.buffer, "\b \b", 3) == 0);
    explicit_fixture_flush(&ctx);
    assert(wire_len == 3 && memcmp(wire, "\b \b", 3) == 0);

    reset(&ctx, true);
    strcpy(s->input, "ab");
    s->input_len = 2;
    s->input_cursor = 2;
    shell_backspace(&ctx);
    assert(io.buffer_len > 0 && wire_len == 0);
    explicit_fixture_flush(&ctx);
    assert(wire_len > 0 && memcmp(wire, "\x1b[R", 3) == 0);

    reset(&ctx, true);
    strcpy(s->input, "abc");
    s->input_len = 3;
    s->input_cursor = 3;
    shell_move_cursor_left(&ctx);
    assert(s->input_cursor == 2 && io.buffer_len > 0);
    explicit_fixture_flush(&ctx);
    assert(wire_len > 0 && memcmp(wire, "\x1b[R", 3) == 0);
    shell_move_cursor_right(&ctx);
    explicit_fixture_flush(&ctx);
    assert(wire_len > 0);
    shell_move_cursor_home(&ctx);
    assert(s->input_cursor == 0 && io.buffer_len > 0);
    explicit_fixture_flush(&ctx);
    shell_move_cursor_end(&ctx);
    assert(s->input_cursor == 3 && io.buffer_len > 0);
    explicit_fixture_flush(&ctx);

    reset(&ctx, true);
    shell_insert_text(&ctx, "\xC3\xA9", 2);
    assert(s->input_len == 2 && s->input_cursor == 2);
    shell_move_cursor_left(&ctx);
    assert(s->input_cursor == 0);
    shell_move_cursor_right(&ctx);
    assert(s->input_cursor == 2);
    shell_backspace(&ctx);
    assert(s->input_cursor == 0 && s->input_len == 0 && io.buffer_len > 0);
    explicit_fixture_flush(&ctx);
    assert(wire_len > 0);

    reset(&ctx, true);
    shell_replace_input(&ctx, "help");
    assert(!strcmp(s->input, "help") && s->input_len == 4 && io.buffer_len > 0);
    explicit_fixture_flush(&ctx);
    assert(wire_len > 0);

    test_fragmented_escape_sequences();

    reset(&ctx, true);
    shell_paste_clipboard(&ctx);
    assert(!strcmp(s->input, "paste") && s->input_len == 5 && io.buffer_len > 0);
    explicit_fixture_flush(&ctx);
    assert(wire_len > 0);

    reset(&ctx, true);
    strcpy(s->input, "abc");
    s->input_len = 3;
    s->input_cursor = 1;
    shell_delete_char(&ctx);
    assert(!strcmp(s->input, "ac") && s->input_len == 2 && io.buffer_len > 0);
    explicit_fixture_flush(&ctx);
    assert(wire_len > 0);

    return 0;
}
