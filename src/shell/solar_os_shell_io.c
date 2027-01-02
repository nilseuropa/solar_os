#include "solar_os_shell_io.h"

#include <stdio.h>
#include <string.h>

#include "solar_os_input.h"
#include "solar_os_shell_parse.h"
#include "solar_os_terminal.h"

#define SHELL_IO_DEFAULT_COLS 80
#define SHELL_IO_DEFAULT_ROWS 24
#define SHELL_IO_FOOTER_MAX 160
#define SHELL_IO_REDRAW_TEXT_MAX SOLAR_OS_SHELL_COMMAND_LINE_MAX

esp_err_t solar_os_shell_io_poll_input(const solar_os_shell_io_t *io,
                                        uint8_t *buffer, size_t capacity, size_t *count)
{
    if (count == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *count = 0;
    if (capacity == 0) {
        return ESP_OK;
    }
    if (buffer == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (solar_os_shell_io_kind(io) == SOLAR_OS_SHELL_IO_KIND_PORT) {
        if (!solar_os_port_handle_valid(&io->port)) {
            return ESP_ERR_INVALID_STATE;
        }
        return solar_os_port_read(&io->port, buffer, capacity, 0U, count);
    }
    *count = solar_os_input_read_chars((char *)buffer, capacity);
    return ESP_OK;
}

static uint16_t shell_io_nonzero_or_default(uint16_t value, uint16_t fallback)
{
    return value != 0 ? value : fallback;
}

static esp_err_t shell_io_mirror(solar_os_shell_io_t *io,
                                 const char *text,
                                 size_t len)
{
    if (io == NULL || len == 0U || io->output_mirror_fn == NULL) {
        return ESP_OK;
    }
    return io->output_mirror_fn(text, len, io->output_mirror_user);
}

static bool shell_io_terminal_profile_is_valid(solar_os_shell_terminal_profile_t profile)
{
    switch (profile) {
    case SOLAR_OS_SHELL_TERMINAL_PROFILE_AUTO:
    case SOLAR_OS_SHELL_TERMINAL_PROFILE_DUMB:
    case SOLAR_OS_SHELL_TERMINAL_PROFILE_ANSI:
    case SOLAR_OS_SHELL_TERMINAL_PROFILE_VT100:
        return true;
    default:
        return false;
    }
}

static bool shell_io_port_supports_ansi_controls(const solar_os_shell_io_t *io)
{
    return io != NULL &&
        io->kind == SOLAR_OS_SHELL_IO_KIND_PORT &&
        (io->terminal_profile == SOLAR_OS_SHELL_TERMINAL_PROFILE_ANSI ||
         io->terminal_profile == SOLAR_OS_SHELL_TERMINAL_PROFILE_VT100);
}

static void shell_io_track_newline(solar_os_shell_io_t *io)
{
    if (io == NULL) {
        return;
    }

    io->cursor_col = 0;
    if (io->rows == 0 || io->cursor_row + 1 < io->rows) {
        io->cursor_row++;
    }
}

static void shell_io_track_char(solar_os_shell_io_t *io, char ch)
{
    if (io == NULL) {
        return;
    }

    switch (ch) {
    case '\r':
        io->cursor_col = 0;
        break;
    case '\n':
        shell_io_track_newline(io);
        break;
    case '\b':
        if (io->cursor_col > 0) {
            io->cursor_col--;
        }
        break;
    case '\t': {
        const size_t next_col = (io->cursor_col + 4U) & ~(size_t)3U;
        io->cursor_col = next_col;
        break;
    }
    default:
        if ((unsigned char)ch >= 0x20) {
            io->cursor_col++;
        }
        break;
    }

    if (io->cols != 0 && io->cursor_col >= io->cols) {
        io->cursor_col = 0;
        if (io->rows == 0 || io->cursor_row + 1 < io->rows) {
            io->cursor_row++;
        }
    }
}

static esp_err_t shell_io_port_write_bytes(solar_os_shell_io_t *io, const char *data, size_t len)
{
    if (io == NULL || io->kind != SOLAR_OS_SHELL_IO_KIND_PORT ||
        !solar_os_port_handle_valid(&io->port)) {
        return ESP_ERR_INVALID_STATE;
    }

    size_t written = 0;
    const esp_err_t err =
        solar_os_port_write(&io->port, (const uint8_t *)data, len, &written);
    if (err != ESP_OK) {
        return err;
    }
    return written == len ? ESP_OK : ESP_FAIL;
}

static esp_err_t shell_io_port_write_text(solar_os_shell_io_t *io, const char *text, size_t len)
{
    size_t start = 0;

    if (io == NULL || text == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    for (size_t i = 0; i < len; i++) {
        if (text[i] != '\n') {
            continue;
        }

        if (i > start) {
            esp_err_t err = shell_io_port_write_bytes(io, &text[start], i - start);
            if (err != ESP_OK) {
                return err;
            }
            for (size_t j = start; j < i; j++) {
                shell_io_track_char(io, text[j]);
            }
        }

        if (i == 0 || text[i - 1] != '\r') {
            esp_err_t err = shell_io_port_write_bytes(io, "\r\n", 2);
            if (err != ESP_OK) {
                return err;
            }
            shell_io_track_char(io, '\n');
        } else {
            esp_err_t err = shell_io_port_write_bytes(io, "\n", 1);
            if (err != ESP_OK) {
                return err;
            }
            shell_io_track_char(io, '\n');
        }
        start = i + 1;
    }

    if (start < len) {
        esp_err_t err = shell_io_port_write_bytes(io, &text[start], len - start);
        if (err != ESP_OK) {
            return err;
        }
        for (size_t i = start; i < len; i++) {
            shell_io_track_char(io, text[i]);
        }
    }
    return ESP_OK;
}

void solar_os_shell_io_init_terminal(solar_os_shell_io_t *io, solar_os_terminal_t *terminal)
{
    if (io == NULL) {
        return;
    }

    memset(io, 0, sizeof(*io));
    io->kind = terminal != NULL ? SOLAR_OS_SHELL_IO_KIND_TERMINAL : SOLAR_OS_SHELL_IO_KIND_NONE;
    io->terminal_profile = SOLAR_OS_SHELL_TERMINAL_PROFILE_VT100;
    io->terminal = terminal;
    io->port = (solar_os_port_handle_t)SOLAR_OS_PORT_HANDLE_INIT;
    io->cols = terminal != NULL ? (uint16_t)solar_os_terminal_cols(terminal) : 0;
    io->rows = terminal != NULL ? (uint16_t)solar_os_terminal_rows(terminal) : 0;
    io->cursor_row = terminal != NULL ? solar_os_terminal_cursor_row(terminal) : 0;
    io->cursor_col = terminal != NULL ? solar_os_terminal_cursor_col(terminal) : 0;
    io->bold = terminal != NULL ? solar_os_terminal_bold(terminal) : false;
    io->italic = terminal != NULL ? solar_os_terminal_italic(terminal) : false;
    io->underline = terminal != NULL ? solar_os_terminal_underline(terminal) : false;
    io->inverse = terminal != NULL ? solar_os_terminal_inverse(terminal) : false;
    io->cursor_visible = terminal != NULL ? solar_os_terminal_cursor_visible(terminal) : true;
}

void solar_os_shell_io_init_port(solar_os_shell_io_t *io,
                                 const solar_os_port_handle_t *port,
                                 uint16_t cols,
                                 uint16_t rows)
{
    if (io == NULL) {
        return;
    }

    memset(io, 0, sizeof(*io));
    io->kind = port != NULL && solar_os_port_handle_valid(port) ?
        SOLAR_OS_SHELL_IO_KIND_PORT :
        SOLAR_OS_SHELL_IO_KIND_NONE;
    io->terminal_profile = SOLAR_OS_SHELL_TERMINAL_PROFILE_VT100;
    io->terminal = NULL;
    io->port = port != NULL ? *port : (solar_os_port_handle_t)SOLAR_OS_PORT_HANDLE_INIT;
    io->cols = shell_io_nonzero_or_default(cols, SHELL_IO_DEFAULT_COLS);
    io->rows = shell_io_nonzero_or_default(rows, SHELL_IO_DEFAULT_ROWS);
    io->cursor_visible = true;
}

void solar_os_shell_io_capture_output(solar_os_shell_io_t *io,
                                      solar_os_context_t *ctx)
{
    if (io == NULL) {
        return;
    }
    io->output_mirror_fn = NULL;
    io->output_mirror_user = NULL;
    if (ctx == NULL ||
        solar_os_context_app_class(ctx) != SOLAR_OS_APP_CLASS_COMMAND ||
        solar_os_context_shell_session(ctx) != NULL) {
        return;
    }
    io->output_mirror_fn = solar_os_context_output_handler(
        ctx, &io->output_mirror_user);
}

void solar_os_shell_io_set_dimensions(solar_os_shell_io_t *io, uint16_t cols, uint16_t rows)
{
    if (io == NULL || io->kind != SOLAR_OS_SHELL_IO_KIND_PORT) {
        return;
    }

    io->cols = shell_io_nonzero_or_default(cols, SHELL_IO_DEFAULT_COLS);
    io->rows = shell_io_nonzero_or_default(rows, SHELL_IO_DEFAULT_ROWS);
    if (io->cols > 0 && io->cursor_col >= io->cols) {
        io->cursor_col = io->cols - 1U;
    }
    if (io->rows > 0 && io->cursor_row >= io->rows) {
        io->cursor_row = io->rows - 1U;
    }
}

solar_os_shell_io_t *solar_os_shell_io_with_fallback(solar_os_context_t *context,
    solar_os_shell_io_t *fallback, bool replace_empty)
{
    solar_os_shell_io_t *io = solar_os_context_shell_io(context);
    if (io && (!replace_empty || solar_os_shell_io_kind(io) != SOLAR_OS_SHELL_IO_KIND_NONE))
        return io;
    solar_os_shell_io_init_terminal(fallback, solar_os_context_terminal(context));
    solar_os_context_set_shell_io(context, fallback);
    return fallback;
}

solar_os_shell_io_kind_t solar_os_shell_io_kind(const solar_os_shell_io_t *io)
{
    return io != NULL ? io->kind : SOLAR_OS_SHELL_IO_KIND_NONE;
}

solar_os_terminal_t *solar_os_shell_io_terminal(solar_os_shell_io_t *io)
{
    return io != NULL && io->kind == SOLAR_OS_SHELL_IO_KIND_TERMINAL ? io->terminal : NULL;
}

const char *solar_os_shell_terminal_profile_name(solar_os_shell_terminal_profile_t profile)
{
    switch (profile) {
    case SOLAR_OS_SHELL_TERMINAL_PROFILE_AUTO:
        return "auto";
    case SOLAR_OS_SHELL_TERMINAL_PROFILE_DUMB:
        return "dumb";
    case SOLAR_OS_SHELL_TERMINAL_PROFILE_ANSI:
        return "ansi";
    case SOLAR_OS_SHELL_TERMINAL_PROFILE_VT100:
        return "vt100";
    default:
        return "unknown";
    }
}

bool solar_os_shell_parse_terminal_profile(const char *name,
                                           solar_os_shell_terminal_profile_t *profile)
{
    if (name == NULL || profile == NULL) {
        return false;
    }
    if (strcmp(name, "auto") == 0) {
        *profile = SOLAR_OS_SHELL_TERMINAL_PROFILE_AUTO;
        return true;
    }
    if (strcmp(name, "dumb") == 0) {
        *profile = SOLAR_OS_SHELL_TERMINAL_PROFILE_DUMB;
        return true;
    }
    if (strcmp(name, "ansi") == 0) {
        *profile = SOLAR_OS_SHELL_TERMINAL_PROFILE_ANSI;
        return true;
    }
    if (strcmp(name, "vt100") == 0) {
        *profile = SOLAR_OS_SHELL_TERMINAL_PROFILE_VT100;
        return true;
    }
    return false;
}

void solar_os_shell_io_set_terminal_profile(solar_os_shell_io_t *io,
                                            solar_os_shell_terminal_profile_t profile)
{
    if (io == NULL || !shell_io_terminal_profile_is_valid(profile)) {
        return;
    }
    io->terminal_profile = profile;
}

solar_os_shell_terminal_profile_t solar_os_shell_io_terminal_profile(const solar_os_shell_io_t *io)
{
    return io != NULL ? io->terminal_profile : SOLAR_OS_SHELL_TERMINAL_PROFILE_DUMB;
}

const char *solar_os_shell_charset_name(solar_os_shell_charset_t charset)
{
    switch (charset) {
    case SOLAR_OS_SHELL_CHARSET_UTF8:
        return "utf8";
    case SOLAR_OS_SHELL_CHARSET_ASCII:
        return "ascii";
    default:
        return "unknown";
    }
}

bool solar_os_shell_parse_charset(const char *name, solar_os_shell_charset_t *charset)
{
    if (name == NULL || charset == NULL) {
        return false;
    }
    if (strcmp(name, "utf8") == 0 || strcmp(name, "utf-8") == 0) {
        *charset = SOLAR_OS_SHELL_CHARSET_UTF8;
        return true;
    }
    if (strcmp(name, "ascii") == 0) {
        *charset = SOLAR_OS_SHELL_CHARSET_ASCII;
        return true;
    }
    return false;
}

void solar_os_shell_io_set_charset(solar_os_shell_io_t *io, solar_os_shell_charset_t charset)
{
    if (io == NULL ||
        (charset != SOLAR_OS_SHELL_CHARSET_UTF8 &&
         charset != SOLAR_OS_SHELL_CHARSET_ASCII)) {
        return;
    }
    io->ascii_only = charset == SOLAR_OS_SHELL_CHARSET_ASCII;
}

solar_os_shell_charset_t solar_os_shell_io_charset(const solar_os_shell_io_t *io)
{
    return io != NULL && io->ascii_only ?
        SOLAR_OS_SHELL_CHARSET_ASCII :
        SOLAR_OS_SHELL_CHARSET_UTF8;
}

bool solar_os_shell_io_is_cursor_addressable(const solar_os_shell_io_t *io)
{
    if (io == NULL) {
        return false;
    }
    if (io->kind == SOLAR_OS_SHELL_IO_KIND_TERMINAL) {
        return true;
    }
    return shell_io_port_supports_ansi_controls(io);
}

const char *solar_os_shell_io_app_exit_key(const solar_os_shell_io_t *io)
{
    return io != NULL && io->kind == SOLAR_OS_SHELL_IO_KIND_PORT ? "Ctrl+]" : "CTRL+ALT+DEL";
}

esp_err_t solar_os_shell_io_write_len(solar_os_shell_io_t *io, const char *text, size_t len)
{
    if (io == NULL || text == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (io->kind == SOLAR_OS_SHELL_IO_KIND_TERMINAL) {
        /* Text is UTF-8: a multi-byte character is one cell, not one cell
         * per byte. ASCII and controls go through put_char as before. */
        for (size_t i = 0; i < len; i++) {
            solar_os_terminal_put_utf8_byte(io->terminal, (uint8_t)text[i]);
        }
        io->cursor_row = solar_os_terminal_cursor_row(io->terminal);
        io->cursor_col = solar_os_terminal_cursor_col(io->terminal);
        return shell_io_mirror(io, text, len);
    }

    if (io->kind == SOLAR_OS_SHELL_IO_KIND_PORT) {
        const esp_err_t err = shell_io_port_write_text(io, text, len);
        return err == ESP_OK ? shell_io_mirror(io, text, len) : err;
    }

    return ESP_ERR_INVALID_STATE;
}

esp_err_t solar_os_shell_io_write(solar_os_shell_io_t *io, const char *text)
{
    return solar_os_shell_io_write_len(io, text, text != NULL ? strlen(text) : 0);
}

esp_err_t solar_os_shell_io_write_raw(solar_os_shell_io_t *io, const char *data, size_t len)
{
    if (io == NULL || (data == NULL && len > 0)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (len == 0) {
        return ESP_OK;
    }

    if (io->kind == SOLAR_OS_SHELL_IO_KIND_TERMINAL) {
        for (size_t i = 0; i < len; i++) {
            solar_os_terminal_put_char(io->terminal, data[i]);
        }
        io->cursor_row = solar_os_terminal_cursor_row(io->terminal);
        io->cursor_col = solar_os_terminal_cursor_col(io->terminal);
        return shell_io_mirror(io, data, len);
    }

    if (io->kind == SOLAR_OS_SHELL_IO_KIND_PORT) {
        const esp_err_t err = shell_io_port_write_bytes(io, data, len);
        return err == ESP_OK ? shell_io_mirror(io, data, len) : err;
    }

    return ESP_ERR_INVALID_STATE;
}

esp_err_t solar_os_shell_io_writeln(solar_os_shell_io_t *io, const char *text)
{
    esp_err_t err = solar_os_shell_io_write(io, text);
    if (err != ESP_OK) {
        return err;
    }
    return solar_os_shell_io_newline(io);
}

esp_err_t solar_os_shell_io_vprintf(solar_os_shell_io_t *io, const char *fmt, va_list args)
{
    if (io == NULL || fmt == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    char buffer[192];
    va_list copy;
    va_copy(copy, args);
    int needed = vsnprintf(buffer, sizeof(buffer), fmt, copy);
    va_end(copy);
    if (needed < 0) {
        return ESP_FAIL;
    }
    if ((size_t)needed < sizeof(buffer)) {
        return solar_os_shell_io_write(io, buffer);
    }

    buffer[sizeof(buffer) - 1] = '\0';
    return solar_os_shell_io_write(io, buffer);
}

esp_err_t solar_os_shell_io_printf(solar_os_shell_io_t *io, const char *fmt, ...)
{
    va_list args;

    va_start(args, fmt);
    const esp_err_t err = solar_os_shell_io_vprintf(io, fmt, args);
    va_end(args);
    return err;
}

esp_err_t solar_os_shell_io_table_write(solar_os_shell_io_t *io, const char *text)
{
    if (io == NULL || text == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    const size_t cols = solar_os_shell_io_cols(io);
    const size_t limit = cols > 0U ? cols - 1U : 0U;
    while (*text != '\0') {
        if (*text == '\n') {
            const esp_err_t err = solar_os_shell_io_newline(io);
            if (err != ESP_OK) return err;
            text++;
            continue;
        }
        /* Accept CRLF without allowing field contents to reset the budget. */
        if (*text == '\r' && text[1] == '\n') {
            text++;
            continue;
        }
        const size_t col = solar_os_shell_io_cursor_col(io);
        if (col >= limit) {
            text++;
            continue;
        }
        if (*text == '\t') {
            const size_t spaces = 4U - col % 4U;
            for (size_t i = 0; i < spaces && col + i < limit; i++) {
                const esp_err_t err = solar_os_shell_io_put_char(io, ' ');
                if (err != ESP_OK) return err;
            }
            text++;
            continue;
        }
        const unsigned char lead = (unsigned char)*text;
        size_t len = lead < 0x80U ? 1U :
            lead >= 0xc2U && lead <= 0xdfU ? 2U :
            lead >= 0xe0U && lead <= 0xefU ? 3U :
            lead >= 0xf0U && lead <= 0xf4U ? 4U : 0U;
        for (size_t i = 1U; i < len; i++) {
            if (((unsigned char)text[i] & 0xc0U) != 0x80U) {
                len = 0U;
                break;
            }
        }
        if (len == 0U || lead < 0x20U || lead == 0x7fU) {
            const esp_err_t err = solar_os_shell_io_put_char(io, '?');
            if (err != ESP_OK) return err;
            text++;
        } else if (len > limit - col) {
            /* Exhaust the row even when a complete UTF-8 character cannot fit.
             * Counting bytes conservatively also bounds wide terminal glyphs. */
            for (size_t i = col; i < limit; i++) {
                const esp_err_t err = solar_os_shell_io_put_char(io, ' ');
                if (err != ESP_OK) return err;
            }
            text += len;
        } else {
            /* Batch ASCII runs; multi-byte characters stay intact. */
            if (len == 1U) {
                while (len < limit - col && (unsigned char)text[len] >= 0x20U &&
                       (unsigned char)text[len] < 0x7fU) len++;
            }
            const esp_err_t err = solar_os_shell_io_write_len(io, text, len);
            if (err != ESP_OK) return err;
            text += len;
        }
    }
    return ESP_OK;
}

esp_err_t solar_os_shell_io_table_writeln(solar_os_shell_io_t *io, const char *text)
{
    const esp_err_t err = solar_os_shell_io_table_write(io, text);
    return err == ESP_OK ? solar_os_shell_io_newline(io) : err;
}

esp_err_t solar_os_shell_io_table_vprintf(solar_os_shell_io_t *io, const char *fmt,
                                        va_list args)
{
    if (io == NULL || fmt == NULL) return ESP_ERR_INVALID_ARG;
    char buffer[192];
    const int needed = vsnprintf(buffer, sizeof(buffer), fmt, args);
    if (needed < 0) return ESP_FAIL;
    /* Drop an incomplete final UTF-8 character after formatting truncation. */
    size_t len = strlen(buffer);
    if ((size_t)needed >= sizeof(buffer)) {
        while (len > 0U && ((unsigned char)buffer[len - 1U] & 0xc0U) == 0x80U) len--;
        if (len > 0U && (unsigned char)buffer[len - 1U] >= 0xc0U) len--;
        buffer[len] = '\0';
    }
    const esp_err_t err = solar_os_shell_io_table_write(io, buffer);
    /* A long final field must not swallow the row separator. */
    if (err == ESP_OK && (size_t)needed >= sizeof(buffer) &&
        fmt[0] != '\0' && fmt[strlen(fmt) - 1U] == '\n') {
        return solar_os_shell_io_newline(io);
    }
    return err;
}

esp_err_t solar_os_shell_io_table_printf(solar_os_shell_io_t *io, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    const esp_err_t err = solar_os_shell_io_table_vprintf(io, fmt, args);
    va_end(args);
    return err;
}

esp_err_t solar_os_shell_io_table_vprintf_bold(solar_os_shell_io_t *io, const char *fmt, va_list args)
{
    const bool bold = io != NULL && io->bold;
    esp_err_t err = solar_os_shell_io_set_bold(io, true);
    if (err != ESP_OK) return err;
    err = solar_os_shell_io_table_vprintf(io, fmt, args);
    const esp_err_t restore = solar_os_shell_io_set_bold(io, bold);
    return err == ESP_OK ? restore : err;
}

esp_err_t solar_os_shell_io_table_printf_bold(solar_os_shell_io_t *io, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    const esp_err_t err = solar_os_shell_io_table_vprintf_bold(io, fmt, args);
    va_end(args);
    return err;
}

esp_err_t solar_os_shell_io_table_write_bold(solar_os_shell_io_t *io, const char *text)
{
    const bool bold = io != NULL && io->bold;
    esp_err_t err = solar_os_shell_io_set_bold(io, true);
    if (err != ESP_OK) return err;
    err = solar_os_shell_io_table_write(io, text);
    const esp_err_t restore = solar_os_shell_io_set_bold(io, bold);
    return err == ESP_OK ? restore : err;
}

esp_err_t solar_os_shell_io_table_put_char(solar_os_shell_io_t *io, char ch)
{
    const char text[] = {ch, '\0'};
    return solar_os_shell_io_table_write(io, text);
}

esp_err_t solar_os_shell_io_set_bold(solar_os_shell_io_t *io, bool enabled)
{
    if (io == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (io->kind == SOLAR_OS_SHELL_IO_KIND_TERMINAL) {
        solar_os_terminal_set_bold(io->terminal, enabled);
        io->bold = enabled;
        return ESP_OK;
    }

    if (io->kind == SOLAR_OS_SHELL_IO_KIND_PORT) {
        if (!shell_io_port_supports_ansi_controls(io)) {
            io->bold = enabled;
            return ESP_OK;
        }
        const char *seq = enabled ? "\x1b[1m" : "\x1b[22m";
        const esp_err_t err = shell_io_port_write_bytes(io, seq, strlen(seq));
        if (err == ESP_OK) {
            io->bold = enabled;
        }
        return err;
    }

    return ESP_ERR_INVALID_STATE;
}

esp_err_t solar_os_shell_io_set_italic(solar_os_shell_io_t *io, bool enabled)
{
    if (io == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (io->kind == SOLAR_OS_SHELL_IO_KIND_TERMINAL) {
        solar_os_terminal_set_italic(io->terminal, enabled);
        io->italic = enabled;
        return ESP_OK;
    }

    if (io->kind == SOLAR_OS_SHELL_IO_KIND_PORT) {
        if (!shell_io_port_supports_ansi_controls(io)) {
            io->italic = enabled;
            return ESP_OK;
        }
        const char *seq = enabled ? "\x1b[3m" : "\x1b[23m";
        const esp_err_t err = shell_io_port_write_bytes(io, seq, strlen(seq));
        if (err == ESP_OK) {
            io->italic = enabled;
        }
        return err;
    }

    return ESP_ERR_INVALID_STATE;
}

esp_err_t solar_os_shell_io_set_underline(solar_os_shell_io_t *io, bool enabled)
{
    if (io == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (io->kind == SOLAR_OS_SHELL_IO_KIND_TERMINAL) {
        solar_os_terminal_set_underline(io->terminal, enabled);
        io->underline = enabled;
        return ESP_OK;
    }

    if (io->kind == SOLAR_OS_SHELL_IO_KIND_PORT) {
        if (!shell_io_port_supports_ansi_controls(io)) {
            io->underline = enabled;
            return ESP_OK;
        }
        const char *seq = enabled ? "\x1b[4m" : "\x1b[24m";
        const esp_err_t err = shell_io_port_write_bytes(io, seq, strlen(seq));
        if (err == ESP_OK) {
            io->underline = enabled;
        }
        return err;
    }

    return ESP_ERR_INVALID_STATE;
}

esp_err_t solar_os_shell_io_set_inverse(solar_os_shell_io_t *io, bool enabled)
{
    if (io == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (io->kind == SOLAR_OS_SHELL_IO_KIND_TERMINAL) {
        solar_os_terminal_set_inverse(io->terminal, enabled);
        io->inverse = enabled;
        return ESP_OK;
    }

    if (io->kind == SOLAR_OS_SHELL_IO_KIND_PORT) {
        if (!shell_io_port_supports_ansi_controls(io)) {
            io->inverse = enabled;
            return ESP_OK;
        }
        const char *seq = enabled ? "\x1b[7m" : "\x1b[27m";
        const esp_err_t err = shell_io_port_write_bytes(io, seq, strlen(seq));
        if (err == ESP_OK) {
            io->inverse = enabled;
        }
        return err;
    }

    return ESP_ERR_INVALID_STATE;
}

esp_err_t solar_os_shell_io_write_bold(solar_os_shell_io_t *io, const char *text)
{
    if (io == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (io->kind == SOLAR_OS_SHELL_IO_KIND_TERMINAL) {
        solar_os_terminal_write_bold(io->terminal, text);
        io->cursor_row = solar_os_terminal_cursor_row(io->terminal);
        io->cursor_col = solar_os_terminal_cursor_col(io->terminal);
        return shell_io_mirror(io, text, strlen(text));
    }

    const bool previous = io->bold;
    esp_err_t err = solar_os_shell_io_set_bold(io, true);
    if (err != ESP_OK) {
        return err;
    }
    err = solar_os_shell_io_write(io, text);
    const esp_err_t restore_err = solar_os_shell_io_set_bold(io, previous);
    return err != ESP_OK ? err : restore_err;
}

esp_err_t solar_os_shell_io_vprintf_bold(solar_os_shell_io_t *io, const char *fmt, va_list args)
{
    if (io == NULL || fmt == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    char buffer[192];
    const int needed = vsnprintf(buffer, sizeof(buffer), fmt, args);
    if (needed < 0) {
        return ESP_FAIL;
    }

    buffer[sizeof(buffer) - 1] = '\0';
    return solar_os_shell_io_write_bold(io, buffer);
}

esp_err_t solar_os_shell_io_printf_bold(solar_os_shell_io_t *io, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    const esp_err_t err = solar_os_shell_io_vprintf_bold(io, fmt, args);
    va_end(args);
    return err;
}

esp_err_t solar_os_shell_io_clear(solar_os_shell_io_t *io)
{
    if (io == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (io->kind == SOLAR_OS_SHELL_IO_KIND_TERMINAL) {
        io->screen_generation++;
        io->cursor_row = 0;
        io->cursor_col = 0;
        solar_os_terminal_clear(io->terminal);
        return ESP_OK;
    }
    if (io->kind == SOLAR_OS_SHELL_IO_KIND_PORT) {
        if (!shell_io_port_supports_ansi_controls(io)) {
            return ESP_OK;
        }
        io->screen_generation++;
        io->cursor_row = 0;
        io->cursor_col = 0;
        return shell_io_port_write_bytes(io, "\x1b[2J\x1b[H", strlen("\x1b[2J\x1b[H"));
    }
    return ESP_ERR_INVALID_STATE;
}

esp_err_t solar_os_shell_io_newline(solar_os_shell_io_t *io)
{
    return solar_os_shell_io_put_char(io, '\n');
}

esp_err_t solar_os_shell_io_put_char(solar_os_shell_io_t *io, char ch)
{
    if (io == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (io->kind == SOLAR_OS_SHELL_IO_KIND_TERMINAL) {
        solar_os_terminal_put_char(io->terminal, ch);
        io->cursor_row = solar_os_terminal_cursor_row(io->terminal);
        io->cursor_col = solar_os_terminal_cursor_col(io->terminal);
        return shell_io_mirror(io, &ch, 1U);
    }

    if (io->kind == SOLAR_OS_SHELL_IO_KIND_PORT) {
        if (ch == '\n') {
            const esp_err_t err = shell_io_port_write_bytes(io, "\r\n", 2);
            if (err == ESP_OK) {
                shell_io_track_char(io, ch);
            }
            return err == ESP_OK ? shell_io_mirror(io, &ch, 1U) : err;
        }

        const esp_err_t err = shell_io_port_write_bytes(io, &ch, 1);
        if (err == ESP_OK) {
            shell_io_track_char(io, ch);
        }
        return err == ESP_OK ? shell_io_mirror(io, &ch, 1U) : err;
    }

    return ESP_ERR_INVALID_STATE;
}

esp_err_t solar_os_shell_io_put_utf8_byte(solar_os_shell_io_t *io, uint8_t byte)
{
    if (io == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (io->kind == SOLAR_OS_SHELL_IO_KIND_TERMINAL) {
        solar_os_terminal_put_utf8_byte(io->terminal, byte);
        io->cursor_row = solar_os_terminal_cursor_row(io->terminal);
        io->cursor_col = solar_os_terminal_cursor_col(io->terminal);
        const char ch = (char)byte;
        return shell_io_mirror(io, &ch, 1U);
    }

    if (io->kind == SOLAR_OS_SHELL_IO_KIND_PORT) {
        /*
         * Streamed text reaches this function one byte at a time.  Keep port
         * newline handling identical to the regular character path so VT100
         * terminals receive CRLF instead of a bare LF (which preserves the
         * current column and produces staircase-shaped output).
         */
        return solar_os_shell_io_put_char(io, (char)byte);
    }

    return ESP_ERR_INVALID_STATE;
}

uint16_t solar_os_shell_io_cols(const solar_os_shell_io_t *io)
{
    if (io == NULL) {
        return 0;
    }
    if (io->kind == SOLAR_OS_SHELL_IO_KIND_TERMINAL) {
        return (uint16_t)solar_os_terminal_cols(io->terminal);
    }
    return io->cols;
}

uint16_t solar_os_shell_io_rows(const solar_os_shell_io_t *io)
{
    if (io == NULL) {
        return 0;
    }
    if (io->kind == SOLAR_OS_SHELL_IO_KIND_TERMINAL) {
        return (uint16_t)solar_os_terminal_rows(io->terminal);
    }
    return io->rows;
}

size_t solar_os_shell_io_cursor_row(const solar_os_shell_io_t *io)
{
    if (io == NULL) {
        return 0;
    }
    if (io->kind == SOLAR_OS_SHELL_IO_KIND_TERMINAL) {
        return solar_os_terminal_cursor_row(io->terminal);
    }
    return io->cursor_row;
}

size_t solar_os_shell_io_cursor_col(const solar_os_shell_io_t *io)
{
    if (io == NULL) {
        return 0;
    }
    if (io->kind == SOLAR_OS_SHELL_IO_KIND_TERMINAL) {
        return solar_os_terminal_cursor_col(io->terminal);
    }
    return io->cursor_col;
}

esp_err_t solar_os_shell_io_set_cursor(solar_os_shell_io_t *io, size_t row, size_t col)
{
    if (io == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (io->kind == SOLAR_OS_SHELL_IO_KIND_TERMINAL) {
        solar_os_terminal_set_cursor(io->terminal, row, col);
        io->cursor_row = solar_os_terminal_cursor_row(io->terminal);
        io->cursor_col = solar_os_terminal_cursor_col(io->terminal);
        return ESP_OK;
    }

    if (io->kind == SOLAR_OS_SHELL_IO_KIND_PORT) {
        if (!shell_io_port_supports_ansi_controls(io)) {
            return ESP_ERR_NOT_SUPPORTED;
        }
        char seq[32];
        snprintf(seq, sizeof(seq), "\x1b[%u;%uH", (unsigned)(row + 1), (unsigned)(col + 1));
        const esp_err_t err = shell_io_port_write_bytes(io, seq, strlen(seq));
        if (err == ESP_OK) {
            io->cursor_row = row;
            io->cursor_col = col;
        }
        return err;
    }

    return ESP_ERR_INVALID_STATE;
}

esp_err_t solar_os_shell_io_set_cursor_visible(solar_os_shell_io_t *io, bool visible)
{
    if (io == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (io->kind == SOLAR_OS_SHELL_IO_KIND_TERMINAL) {
        solar_os_terminal_set_cursor_visible(io->terminal, visible);
        io->cursor_visible = visible;
        return ESP_OK;
    }

    if (io->kind == SOLAR_OS_SHELL_IO_KIND_PORT) {
        if (!shell_io_port_supports_ansi_controls(io)) {
            io->cursor_visible = visible;
            return ESP_OK;
        }
        const esp_err_t err =
            shell_io_port_write_bytes(io, visible ? "\x1b[?25h" : "\x1b[?25l", strlen("\x1b[?25h"));
        if (err == ESP_OK) {
            io->cursor_visible = visible;
        }
        return err;
    }

    return ESP_ERR_INVALID_STATE;
}

bool solar_os_shell_io_cursor_visible(const solar_os_shell_io_t *io)
{
    if (io == NULL) {
        return false;
    }
    if (io->kind == SOLAR_OS_SHELL_IO_KIND_TERMINAL) {
        return solar_os_terminal_cursor_visible(io->terminal);
    }
    return io->cursor_visible;
}

uint32_t solar_os_shell_io_screen_generation(const solar_os_shell_io_t *io)
{
    return io != NULL ? io->screen_generation : 0U;
}

esp_err_t solar_os_shell_io_clear_line_from(solar_os_shell_io_t *io, size_t row, size_t col)
{
    if (io == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (io->kind == SOLAR_OS_SHELL_IO_KIND_TERMINAL) {
        solar_os_terminal_clear_line_from(io->terminal, row, col);
        return ESP_OK;
    }

    if (io->kind == SOLAR_OS_SHELL_IO_KIND_PORT) {
        esp_err_t err = solar_os_shell_io_set_cursor(io, row, col);
        if (err != ESP_OK) {
            return err;
        }
        return shell_io_port_write_bytes(io, "\x1b[K", strlen("\x1b[K"));
    }

    return ESP_ERR_INVALID_STATE;
}

/* Keep the port sequence buffer out of the display task's redraw path. */
static esp_err_t __attribute__((noinline)) shell_io_port_redraw_line(
    solar_os_shell_io_t *io,
    size_t row,
    size_t col,
    const char *text,
    size_t text_len,
    size_t cursor_offset,
    bool current_row)
{
    if (!shell_io_port_supports_ansi_controls(io)) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (text_len > SHELL_IO_REDRAW_TEXT_MAX) {
        return ESP_ERR_INVALID_SIZE;
    }

    /*
     * Keep the complete redraw in one port write.  Network-backed terminals
     * otherwise render the intermediate jump to the prompt before the final
     * cursor-position sequence arrives.
     */
    char sequence[SHELL_IO_REDRAW_TEXT_MAX + 67U];
    int prefix_len;
    if (!current_row) {
        prefix_len = snprintf(sequence, sizeof(sequence), "\x1b[%u;%uH\x1b[K",
                              (unsigned)(row + 1U), (unsigned)(col + 1U));
    } else if (col > 0U) {
        prefix_len = snprintf(sequence, sizeof(sequence), "\r\x1b[%uC\x1b[K", (unsigned)col);
    } else {
        prefix_len = snprintf(sequence, sizeof(sequence), "\r\x1b[K");
    }
    if (prefix_len <= 0 || (size_t)prefix_len >= sizeof(sequence)) {
        return ESP_FAIL;
    }

    size_t length = (size_t)prefix_len;
    if (text_len > 0) {
        memcpy(sequence + length, text, text_len);
        length += text_len;
    }
    const size_t cursor_col = col + cursor_offset;
    int suffix_len;
    if (!current_row) {
        suffix_len = snprintf(sequence + length, sizeof(sequence) - length, "\x1b[%u;%uH",
                              (unsigned)(row + 1U), (unsigned)(cursor_col + 1U));
    } else if (cursor_col > 0U) {
        suffix_len = snprintf(sequence + length, sizeof(sequence) - length, "\r\x1b[%uC",
                              (unsigned)cursor_col);
    } else {
        suffix_len = snprintf(sequence + length, sizeof(sequence) - length, "\r");
    }
    if (suffix_len <= 0 || (size_t)suffix_len >= sizeof(sequence) - length) {
        return ESP_FAIL;
    }
    length += (size_t)suffix_len;

    const esp_err_t err = shell_io_port_write_bytes(io, sequence, length);
    if (err == ESP_OK) {
        if (!current_row) {
            io->cursor_row = row;
        }
        io->cursor_col = cursor_col;
    }
    return err;
}

esp_err_t solar_os_shell_io_redraw_line(solar_os_shell_io_t *io,
                                        size_t row,
                                        size_t col,
                                        const char *text,
                                        size_t text_len,
                                        size_t cursor_offset)
{
    if (io == NULL || (text == NULL && text_len > 0) || cursor_offset > text_len) {
        return ESP_ERR_INVALID_ARG;
    }

    if (io->kind == SOLAR_OS_SHELL_IO_KIND_TERMINAL) {
        esp_err_t err = solar_os_shell_io_clear_line_from(io, row, col);
        if (err == ESP_OK) {
            err = solar_os_shell_io_set_cursor(io, row, col);
        }
        if (err == ESP_OK && text_len > 0) {
            err = solar_os_shell_io_write_len(io, text, text_len);
        }
        if (err == ESP_OK) {
            err = solar_os_shell_io_set_cursor(io, row, col + cursor_offset);
        }
        return err;
    }

    if (io->kind != SOLAR_OS_SHELL_IO_KIND_PORT) {
        return ESP_ERR_INVALID_STATE;
    }
    return shell_io_port_redraw_line(io, row, col, text, text_len, cursor_offset, false);
}

esp_err_t solar_os_shell_io_redraw_input_line(solar_os_shell_io_t *io,
                                              size_t row,
                                              size_t col,
                                              const char *text,
                                              size_t text_len,
                                              size_t cursor_offset)
{
    if (io == NULL || io->kind != SOLAR_OS_SHELL_IO_KIND_PORT) {
        return solar_os_shell_io_redraw_line(io, row, col, text, text_len, cursor_offset);
    }
    if ((text == NULL && text_len > 0) || cursor_offset > text_len) {
        return ESP_ERR_INVALID_ARG;
    }
    return shell_io_port_redraw_line(io, row, col, text, text_len, cursor_offset, true);
}

esp_err_t solar_os_shell_io_clear_input_line(solar_os_shell_io_t *io)
{
    if (io == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (io->kind != SOLAR_OS_SHELL_IO_KIND_PORT) {
        const size_t row = solar_os_shell_io_cursor_row(io);
        const esp_err_t err = solar_os_shell_io_clear_line_from(io, row, 0);
        return err == ESP_OK ? solar_os_shell_io_set_cursor(io, row, 0) : err;
    }
    if (!shell_io_port_supports_ansi_controls(io)) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    const esp_err_t err = shell_io_port_write_bytes(io, "\r\x1b[K", strlen("\r\x1b[K"));
    if (err == ESP_OK) {
        io->cursor_col = 0;
    }
    return err;
}

static esp_err_t shell_io_port_draw_footer(solar_os_shell_io_t *io,
                                           const char *text)
{
    if (io == NULL || text == NULL || !io->footer_enabled ||
        io->footer_rows < 2 || !shell_io_port_supports_ansi_controls(io)) {
        return ESP_ERR_INVALID_STATE;
    }

    char sequence[40];
    const int length = snprintf(sequence,
                                sizeof(sequence),
                                "\x1b[s\x1b[%u;1H\x1b[7m",
                                (unsigned)io->footer_rows);
    if (length <= 0 || (size_t)length >= sizeof(sequence)) {
        return ESP_FAIL;
    }
    esp_err_t err =
        shell_io_port_write_bytes(io, sequence, (size_t)length);
    if (err != ESP_OK) {
        return err;
    }

    char bar[SHELL_IO_FOOTER_MAX];
    size_t width = io->cols;
    if (width >= sizeof(bar)) {
        width = sizeof(bar) - 1U;
    }
    memset(bar, ' ', width);
    const size_t text_len = strlen(text);
    const size_t copy = text_len < width ? text_len : width;
    memcpy(bar, text, copy);
    err = shell_io_port_write_bytes(io, bar, width);
    if (err != ESP_OK) {
        return err;
    }
    return shell_io_port_write_bytes(io,
                                     "\x1b[27m\x1b[u",
                                     strlen("\x1b[27m\x1b[u"));
}

esp_err_t solar_os_shell_io_set_footer(solar_os_shell_io_t *io,
                                       const char *text)
{
    if (io == NULL || text == NULL || text[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }

    if (io->kind == SOLAR_OS_SHELL_IO_KIND_TERMINAL) {
        solar_os_terminal_set_footer(io->terminal, text);
        io->rows = (uint16_t)solar_os_terminal_rows(io->terminal);
        io->cursor_row = solar_os_terminal_cursor_row(io->terminal);
        io->cursor_col = solar_os_terminal_cursor_col(io->terminal);
        io->footer_enabled = true;
        return ESP_OK;
    }
    if (io->kind != SOLAR_OS_SHELL_IO_KIND_PORT ||
        !shell_io_port_supports_ansi_controls(io)) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    if (!io->footer_enabled) {
        if (io->rows < 2) {
            return ESP_ERR_NOT_SUPPORTED;
        }
        io->footer_rows = io->rows;
        io->rows--;
        if (io->cursor_row >= io->rows) {
            io->cursor_row = io->rows - 1U;
        }
        char sequence[48];
        const int length = snprintf(sequence,
                                    sizeof(sequence),
                                    "\x1b[1;%ur\x1b[%u;%uH",
                                    (unsigned)io->rows,
                                    (unsigned)(io->cursor_row + 1U),
                                    (unsigned)(io->cursor_col + 1U));
        if (length <= 0 || (size_t)length >= sizeof(sequence)) {
            io->rows = io->footer_rows;
            io->footer_rows = 0;
            return ESP_FAIL;
        }
        const esp_err_t err =
            shell_io_port_write_bytes(io, sequence, (size_t)length);
        if (err != ESP_OK) {
            io->rows = io->footer_rows;
            io->footer_rows = 0;
            return err;
        }
        io->footer_enabled = true;
    }
    return shell_io_port_draw_footer(io, text);
}

esp_err_t solar_os_shell_io_clear_footer(solar_os_shell_io_t *io)
{
    if (io == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!io->footer_enabled) {
        return ESP_OK;
    }

    if (io->kind == SOLAR_OS_SHELL_IO_KIND_TERMINAL) {
        solar_os_terminal_set_footer(io->terminal, NULL);
        io->rows = (uint16_t)solar_os_terminal_rows(io->terminal);
        io->cursor_row = solar_os_terminal_cursor_row(io->terminal);
        io->cursor_col = solar_os_terminal_cursor_col(io->terminal);
        io->footer_enabled = false;
        return ESP_OK;
    }
    if (io->kind != SOLAR_OS_SHELL_IO_KIND_PORT ||
        !shell_io_port_supports_ansi_controls(io) ||
        io->footer_rows < 2) {
        return ESP_ERR_INVALID_STATE;
    }

    const uint16_t full_rows = io->footer_rows;
    const size_t cursor_row = io->cursor_row;
    const size_t cursor_col = io->cursor_col;
    char sequence[96];
    const int length = snprintf(
        sequence,
        sizeof(sequence),
        "\x1b[s\x1b[%u;1H\x1b[27m\x1b[2K\x1b[u"
        "\x1b[r\x1b[%u;%uH",
        (unsigned)full_rows,
        (unsigned)(cursor_row + 1U),
        (unsigned)(cursor_col + 1U));
    if (length <= 0 || (size_t)length >= sizeof(sequence)) {
        return ESP_FAIL;
    }
    const esp_err_t err =
        shell_io_port_write_bytes(io, sequence, (size_t)length);
    if (err == ESP_OK) {
        io->rows = full_rows;
        io->footer_rows = 0;
        io->footer_enabled = false;
    }
    return err;
}

esp_err_t solar_os_shell_io_flush(solar_os_shell_io_t *io)
{
    if (io == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (io->kind == SOLAR_OS_SHELL_IO_KIND_TERMINAL) {
        solar_os_terminal_draw(io->terminal);
        return ESP_OK;
    }
    if (io->kind == SOLAR_OS_SHELL_IO_KIND_PORT) {
        /* Non-blocking frame boundary: drain what the transport accepts now.
         * On ESP_ERR_TIMEOUT the driver retains the pending bytes and owns
         * the later transmission; the port service does not retry for it. */
        const esp_err_t err = solar_os_port_flush(&io->port, 0);
        return err == ESP_ERR_TIMEOUT ? ESP_OK : err;
    }
    return ESP_ERR_INVALID_STATE;
}
