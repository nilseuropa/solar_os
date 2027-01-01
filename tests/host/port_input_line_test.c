#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_INVALID_SIZE 0x104
#define ESP_ERR_NOT_SUPPORTED 0x106
#define SHELL_IO_REDRAW_TEXT_MAX 128U

typedef enum { SOLAR_OS_SHELL_IO_KIND_TERMINAL = 1, SOLAR_OS_SHELL_IO_KIND_PORT = 2 } solar_os_shell_io_kind_t;
typedef struct {
    solar_os_shell_io_kind_t kind;
    bool ansi;
    size_t cursor_row, cursor_col;
} solar_os_shell_io_t;

static char wire[512];
static size_t wire_len;
static unsigned absolute_redraws, absolute_clears, absolute_moves;

static bool shell_io_port_supports_ansi_controls(const solar_os_shell_io_t *io) { return io->ansi; }
static esp_err_t shell_io_port_write_bytes(solar_os_shell_io_t *io, const char *data, size_t len)
{
    (void)io;
    assert(wire_len + len < sizeof(wire));
    memcpy(wire + wire_len, data, len);
    wire_len += len;
    wire[wire_len] = '\0';
    return ESP_OK;
}
static size_t solar_os_shell_io_cursor_row(const solar_os_shell_io_t *io) { return io->cursor_row; }
static esp_err_t solar_os_shell_io_clear_line_from(solar_os_shell_io_t *io, size_t row, size_t col)
{ (void)io; (void)row; (void)col; ++absolute_clears; return ESP_OK; }
static esp_err_t solar_os_shell_io_set_cursor(solar_os_shell_io_t *io, size_t row, size_t col)
{ io->cursor_row = row; io->cursor_col = col; ++absolute_moves; return ESP_OK; }
static esp_err_t solar_os_shell_io_write_len(solar_os_shell_io_t *io, const char *text, size_t len)
{ (void)io; (void)text; (void)len; return ESP_OK; }
esp_err_t solar_os_shell_io_redraw_line(solar_os_shell_io_t *io, size_t row, size_t col,
                                        const char *text, size_t text_len, size_t cursor_offset);

#include "input_line.inc"

static void expect(const char *bytes)
{
    assert(strcmp(wire, bytes) == 0);
    wire_len = 0;
    wire[0] = '\0';
}

int main(void)
{
    /* The terminal pulled scrollback in: the prompt was on row 2 and is now
     * further down. Nothing the input line sends may name a row. */
    solar_os_shell_io_t io = {.kind = SOLAR_OS_SHELL_IO_KIND_PORT, .ansi = true, .cursor_row = 2, .cursor_col = 20};
    assert(solar_os_shell_io_redraw_input_line(&io, 2, 11, "lua ./level.", 12, 12) == ESP_OK);
    expect("\r\x1b[11C\x1b[Klua ./level.\r\x1b[23C");
    assert(io.cursor_row == 2 && io.cursor_col == 23);

    /* Cursor in the middle of the line, and a line that starts in column 0. */
    assert(solar_os_shell_io_redraw_input_line(&io, 2, 11, "abc", 3, 1) == ESP_OK);
    expect("\r\x1b[11C\x1b[Kabc\r\x1b[12C");
    assert(solar_os_shell_io_redraw_input_line(&io, 2, 0, "abc", 3, 0) == ESP_OK);
    expect("\r\x1b[Kabc\r");
    assert(io.cursor_col == 0);

    /* Clearing the line before the prompt is written again. */
    io.cursor_col = 9;
    assert(solar_os_shell_io_clear_input_line(&io) == ESP_OK);
    expect("\r\x1b[K");
    assert(io.cursor_row == 2 && io.cursor_col == 0);

    /* Callers that place a line on a given row keep the absolute form. */
    assert(solar_os_shell_io_redraw_line(&io, 5, 3, "x", 1, 1) == ESP_OK);
    expect("\x1b[6;4H\x1b[Kx\x1b[6;5H");
    assert(io.cursor_row == 5 && io.cursor_col == 4);

    /* A terminal without cursor controls is left alone, as before. */
    io.ansi = false;
    assert(solar_os_shell_io_redraw_input_line(&io, 5, 0, "x", 1, 1) == ESP_ERR_NOT_SUPPORTED);
    assert(solar_os_shell_io_clear_input_line(&io) == ESP_ERR_NOT_SUPPORTED);
    assert(wire_len == 0);

    /* The display terminal keeps its own path. */
    solar_os_shell_io_t display = {.kind = SOLAR_OS_SHELL_IO_KIND_TERMINAL, .cursor_row = 4};
    assert(solar_os_shell_io_redraw_input_line(&display, 4, 2, "x", 1, 1) == ESP_OK);
    assert(solar_os_shell_io_clear_input_line(&display) == ESP_OK);
    assert(absolute_clears == 2 && absolute_moves == 3 && wire_len == 0);
    (void)absolute_redraws;
    return 0;
}
