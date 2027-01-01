#pragma once

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "solar_os.h"
#include "solar_os_port.h"

#include "solar_os_shell_io_types_v1.h"

struct solar_os_shell_io {
    solar_os_shell_io_kind_t kind;
    solar_os_shell_terminal_profile_t terminal_profile;
    solar_os_terminal_t *terminal;
    solar_os_port_handle_t port;
    uint16_t cols;
    uint16_t rows;
    uint16_t footer_rows;
    size_t cursor_row;
    size_t cursor_col;
    bool bold;
    bool italic;
    bool underline;
    bool inverse;
    bool cursor_visible;
    bool footer_enabled;
    bool ascii_only;
    uint32_t screen_generation;
    const char *diagnostic_source;
    size_t diagnostic_line;
    solar_os_context_output_fn output_mirror_fn;
    void *output_mirror_user;
};

void solar_os_shell_io_init_terminal(solar_os_shell_io_t *io, solar_os_terminal_t *terminal);
void solar_os_shell_io_init_port(solar_os_shell_io_t *io,
                                 const solar_os_port_handle_t *port,
                                 uint16_t cols,
                                 uint16_t rows);
void solar_os_shell_io_capture_output(solar_os_shell_io_t *io,
                                      solar_os_context_t *ctx);
void solar_os_shell_io_set_dimensions(solar_os_shell_io_t *io, uint16_t cols, uint16_t rows);
/* Borrow the existing channel, or bind caller-owned storage to the terminal.
 * The fallback must live until the application releases its context. */
solar_os_shell_io_t *solar_os_shell_io_with_fallback(solar_os_context_t *context,
    solar_os_shell_io_t *fallback, bool replace_empty);
solar_os_shell_io_kind_t solar_os_shell_io_kind(const solar_os_shell_io_t *io);
solar_os_terminal_t *solar_os_shell_io_terminal(solar_os_shell_io_t *io);
const char *solar_os_shell_terminal_profile_name(solar_os_shell_terminal_profile_t profile);
bool solar_os_shell_parse_terminal_profile(const char *name,
                                           solar_os_shell_terminal_profile_t *profile);
void solar_os_shell_io_set_terminal_profile(solar_os_shell_io_t *io,
                                            solar_os_shell_terminal_profile_t profile);
solar_os_shell_terminal_profile_t solar_os_shell_io_terminal_profile(const solar_os_shell_io_t *io);
const char *solar_os_shell_charset_name(solar_os_shell_charset_t charset);
bool solar_os_shell_parse_charset(const char *name, solar_os_shell_charset_t *charset);
void solar_os_shell_io_set_charset(solar_os_shell_io_t *io, solar_os_shell_charset_t charset);
solar_os_shell_charset_t solar_os_shell_io_charset(const solar_os_shell_io_t *io);
bool solar_os_shell_io_is_cursor_addressable(const solar_os_shell_io_t *io);
const char *solar_os_shell_io_app_exit_key(const solar_os_shell_io_t *io);
/* Poll the explicit channel. A NULL channel selects local keyboard input. */
esp_err_t solar_os_shell_io_poll_input(const solar_os_shell_io_t *io,
                                        uint8_t *buffer, size_t capacity, size_t *count);
esp_err_t solar_os_shell_io_write(solar_os_shell_io_t *io, const char *text);
esp_err_t solar_os_shell_io_write_len(solar_os_shell_io_t *io, const char *text, size_t len);
esp_err_t solar_os_shell_io_write_raw(solar_os_shell_io_t *io, const char *data, size_t len);
esp_err_t solar_os_shell_io_writeln(solar_os_shell_io_t *io, const char *text);
esp_err_t solar_os_shell_io_printf(solar_os_shell_io_t *io, const char *fmt, ...);
esp_err_t solar_os_shell_io_vprintf(solar_os_shell_io_t *io, const char *fmt, va_list args);
/* Table fragments share the current row's width budget. Newlines start a new
 * row; the final cell is reserved to avoid terminal auto-wrap. UTF-8 characters
 * are never split. Ordinary text and raw streams retain their wrapping policy. */
esp_err_t solar_os_shell_io_table_write(solar_os_shell_io_t *io, const char *text);
esp_err_t solar_os_shell_io_table_writeln(solar_os_shell_io_t *io, const char *text);
esp_err_t solar_os_shell_io_table_printf(solar_os_shell_io_t *io, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));
esp_err_t solar_os_shell_io_table_printf_bold(solar_os_shell_io_t *io, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));
esp_err_t solar_os_shell_io_table_write_bold(solar_os_shell_io_t *io, const char *text);
esp_err_t solar_os_shell_io_table_put_char(solar_os_shell_io_t *io, char ch);
esp_err_t solar_os_shell_io_set_bold(solar_os_shell_io_t *io, bool enabled);
esp_err_t solar_os_shell_io_set_italic(solar_os_shell_io_t *io, bool enabled);
esp_err_t solar_os_shell_io_set_underline(solar_os_shell_io_t *io, bool enabled);
esp_err_t solar_os_shell_io_set_inverse(solar_os_shell_io_t *io, bool enabled);
esp_err_t solar_os_shell_io_write_bold(solar_os_shell_io_t *io, const char *text);
esp_err_t solar_os_shell_io_printf_bold(solar_os_shell_io_t *io, const char *fmt, ...);
esp_err_t solar_os_shell_io_clear(solar_os_shell_io_t *io);
esp_err_t solar_os_shell_io_newline(solar_os_shell_io_t *io);
esp_err_t solar_os_shell_io_put_char(solar_os_shell_io_t *io, char ch);
esp_err_t solar_os_shell_io_put_utf8_byte(solar_os_shell_io_t *io, uint8_t byte);
uint16_t solar_os_shell_io_cols(const solar_os_shell_io_t *io);
uint16_t solar_os_shell_io_rows(const solar_os_shell_io_t *io);
size_t solar_os_shell_io_cursor_row(const solar_os_shell_io_t *io);
size_t solar_os_shell_io_cursor_col(const solar_os_shell_io_t *io);
esp_err_t solar_os_shell_io_set_cursor(solar_os_shell_io_t *io, size_t row, size_t col);
esp_err_t solar_os_shell_io_set_cursor_visible(solar_os_shell_io_t *io, bool visible);
bool solar_os_shell_io_cursor_visible(const solar_os_shell_io_t *io);
uint32_t solar_os_shell_io_screen_generation(const solar_os_shell_io_t *io);
esp_err_t solar_os_shell_io_clear_line_from(solar_os_shell_io_t *io, size_t row, size_t col);
esp_err_t solar_os_shell_io_redraw_line(solar_os_shell_io_t *io,
                                        size_t row,
                                        size_t col,
                                        const char *text,
                                        size_t text_len,
                                        size_t cursor_offset);
/* The shell's own input line. On a port the cursor is already on that line,
 * so it is drawn with column moves and no row: the row this side remembers
 * stops matching the terminal once its window is resized and it reflows or
 * pulls lines back from its scrollback. */
esp_err_t solar_os_shell_io_redraw_input_line(solar_os_shell_io_t *io,
                                              size_t row,
                                              size_t col,
                                              const char *text,
                                              size_t text_len,
                                              size_t cursor_offset);
esp_err_t solar_os_shell_io_clear_input_line(solar_os_shell_io_t *io);
esp_err_t solar_os_shell_io_set_footer(solar_os_shell_io_t *io,
                                       const char *text);
esp_err_t solar_os_shell_io_clear_footer(solar_os_shell_io_t *io);
esp_err_t solar_os_shell_io_flush(solar_os_shell_io_t *io);

esp_err_t solar_os_shell_io_vprintf_bold(solar_os_shell_io_t *io, const char *fmt, va_list args);

esp_err_t solar_os_shell_io_table_vprintf(solar_os_shell_io_t *io, const char *fmt, va_list args);

esp_err_t solar_os_shell_io_table_vprintf_bold(solar_os_shell_io_t *io, const char *fmt, va_list args);
