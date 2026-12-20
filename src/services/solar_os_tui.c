#include "solar_os_tui.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "solar_os_memory.h"
#include "solar_os_sessions.h"
#include "solar_os_shell_io.h"
#include "solar_os_terminal.h"
#include "solar_os_tui_cells.h"

#define TUI_BOX_H 0x2500U
#define TUI_BOX_V 0x2502U
#define TUI_BOX_TL 0x250cU
#define TUI_BOX_TR 0x2510U
#define TUI_BOX_BL 0x2514U
#define TUI_BOX_BR 0x2518U
#define TUI_SHADOW_INVALID 0xffffffffU
#define TUI_CELL_CODEPOINT 0x1fffffU
#define TUI_CELL_WIDE 0x200000U
#define TUI_CELL_MARKED 0x400000U
#define TUI_CELL_TRAIL 0x800000U

static bool tui_valid(const solar_os_tui_t *tui)
{
    return tui != NULL && tui->io != NULL &&
        solar_os_shell_io_kind(tui->io) != SOLAR_OS_SHELL_IO_KIND_NONE;
}

static bool tui_diff_active(const solar_os_tui_t *tui)
{
    return tui_valid(tui) &&
        tui->diff_enabled &&
        tui->diff_ready &&
        solar_os_shell_io_is_cursor_addressable(tui->io);
}

static uint8_t tui_attr_from_io(const solar_os_shell_io_t *io)
{
    uint8_t attr = SOLAR_OS_TUI_ATTR_NORMAL;
    if (io != NULL && io->bold) {
        attr |= SOLAR_OS_TUI_ATTR_BOLD;
    }
    if (io != NULL && io->italic) {
        attr |= SOLAR_OS_TUI_ATTR_ITALIC;
    }
    if (io != NULL && io->underline) {
        attr |= SOLAR_OS_TUI_ATTR_UNDERLINE;
    }
    if (io != NULL && io->inverse) {
        attr |= SOLAR_OS_TUI_ATTR_INVERSE;
    }
    return attr;
}

static void tui_set_attr(solar_os_tui_t *tui, uint8_t attr)
{
    if (!tui_valid(tui)) {
        return;
    }
    if (tui_diff_active(tui)) {
        tui->draw_attr = attr;
        return;
    }

    (void)solar_os_shell_io_set_bold(tui->io, (attr & SOLAR_OS_TUI_ATTR_BOLD) != 0);
    (void)solar_os_shell_io_set_italic(tui->io, (attr & SOLAR_OS_TUI_ATTR_ITALIC) != 0);
    (void)solar_os_shell_io_set_underline(tui->io, (attr & SOLAR_OS_TUI_ATTR_UNDERLINE) != 0);
    (void)solar_os_shell_io_set_inverse(tui->io, (attr & SOLAR_OS_TUI_ATTR_INVERSE) != 0);
}

static void tui_restore_attr(solar_os_tui_t *tui,
                             bool bold,
                             bool italic,
                             bool underline,
                             bool inverse)
{
    if (!tui_valid(tui)) {
        return;
    }
    if (tui_diff_active(tui)) {
        tui->draw_attr = SOLAR_OS_TUI_ATTR_NORMAL |
            (bold ? SOLAR_OS_TUI_ATTR_BOLD : 0) |
            (italic ? SOLAR_OS_TUI_ATTR_ITALIC : 0) |
            (underline ? SOLAR_OS_TUI_ATTR_UNDERLINE : 0) |
            (inverse ? SOLAR_OS_TUI_ATTR_INVERSE : 0);
        return;
    }

    (void)solar_os_shell_io_set_bold(tui->io, bold);
    (void)solar_os_shell_io_set_italic(tui->io, italic);
    (void)solar_os_shell_io_set_underline(tui->io, underline);
    (void)solar_os_shell_io_set_inverse(tui->io, inverse);
}

static void tui_save_attr(const solar_os_tui_t *tui,
                          bool *bold,
                          bool *italic,
                          bool *underline,
                          bool *inverse)
{
    if (bold != NULL) {
        *bold = tui_diff_active(tui) ?
            (tui->draw_attr & SOLAR_OS_TUI_ATTR_BOLD) != 0 :
            (tui != NULL && tui->io != NULL && tui->io->bold);
    }
    if (italic != NULL) {
        *italic = tui_diff_active(tui) ?
            (tui->draw_attr & SOLAR_OS_TUI_ATTR_ITALIC) != 0 :
            (tui != NULL && tui->io != NULL && tui->io->italic);
    }
    if (underline != NULL) {
        *underline = tui_diff_active(tui) ?
            (tui->draw_attr & SOLAR_OS_TUI_ATTR_UNDERLINE) != 0 :
            (tui != NULL && tui->io != NULL && tui->io->underline);
    }
    if (inverse != NULL) {
        *inverse = tui_diff_active(tui) ?
            (tui->draw_attr & SOLAR_OS_TUI_ATTR_INVERSE) != 0 :
            (tui != NULL && tui->io != NULL && tui->io->inverse);
    }
}

static size_t tui_rows(const solar_os_tui_t *tui)
{
    if (!tui_valid(tui)) return 0;
    const size_t physical = solar_os_shell_io_rows(tui->io);
    return physical > tui->minimum_rows ? physical : tui->minimum_rows;
}

static size_t tui_cols(const solar_os_tui_t *tui)
{
    if (!tui_valid(tui)) return 0;
    const size_t physical = solar_os_shell_io_cols(tui->io);
    return physical > tui->minimum_cols ? physical : tui->minimum_cols;
}

bool solar_os_tui_has_viewport(const solar_os_tui_t *tui)
{
    return tui_valid(tui) && (tui->minimum_rows > solar_os_shell_io_rows(tui->io) ||
        tui->minimum_cols > solar_os_shell_io_cols(tui->io));
}

static esp_err_t tui_validate_origin(const solar_os_tui_t *tui, size_t row, size_t col)
{
    if (!tui_valid(tui)) {
        return ESP_ERR_INVALID_STATE;
    }
    if (row >= tui_rows(tui) || col >= tui_cols(tui)) {
        return ESP_ERR_INVALID_ARG;
    }
    return ESP_OK;
}

static size_t tui_encode_utf8(uint32_t codepoint, char out[4])
{
    if (out == NULL) {
        return 0;
    }

    if (codepoint <= 0x7fU) {
        out[0] = (char)codepoint;
        return 1;
    }
    if (codepoint <= 0x7ffU) {
        out[0] = (char)(0xc0U | (codepoint >> 6));
        out[1] = (char)(0x80U | (codepoint & 0x3fU));
        return 2;
    }
    if (codepoint <= 0xffffU) {
        out[0] = (char)(0xe0U | (codepoint >> 12));
        out[1] = (char)(0x80U | ((codepoint >> 6) & 0x3fU));
        out[2] = (char)(0x80U | (codepoint & 0x3fU));
        return 3;
    }
    if (codepoint <= 0x10ffffU) {
        out[0] = (char)(0xf0U | (codepoint >> 18));
        out[1] = (char)(0x80U | ((codepoint >> 12) & 0x3fU));
        out[2] = (char)(0x80U | ((codepoint >> 6) & 0x3fU));
        out[3] = (char)(0x80U | (codepoint & 0x3fU));
        return 4;
    }
    out[0] = '?';
    return 1;
}

static uint32_t tui_ascii_fallback(uint32_t codepoint)
{
    if (codepoint <= 0x7fU) {
        return codepoint;
    }

    switch (codepoint) {
    case 0x2190U:
        return '<';
    case 0x2191U:
        return '^';
    case 0x2192U:
        return '>';
    case 0x2193U:
        return 'v';
    case 0x2013U:
    case 0x2014U:
        return '-';
    case 0x2022U:
        return '*';
    case 0x2026U:
        return '.';
    default:
        break;
    }

    if (codepoint == 0x2500U || codepoint == 0x2501U ||
        (codepoint >= 0x2504U && codepoint <= 0x2505U) ||
        (codepoint >= 0x2508U && codepoint <= 0x2509U) ||
        (codepoint >= 0x254cU && codepoint <= 0x254fU) ||
        codepoint == 0x2550U) {
        return '-';
    }
    if (codepoint == 0x2502U || codepoint == 0x2503U ||
        (codepoint >= 0x2506U && codepoint <= 0x2507U) ||
        (codepoint >= 0x250aU && codepoint <= 0x250bU) ||
        codepoint == 0x2551U) {
        return '|';
    }
    if (codepoint >= 0x2500U && codepoint <= 0x257fU) {
        return '+';
    }
    if (codepoint >= 0x2580U && codepoint <= 0x259fU) {
        return '#';
    }
    return '?';
}

static uint32_t tui_output_codepoint(const solar_os_tui_t *tui, uint32_t codepoint)
{
    if (tui_valid(tui) &&
        solar_os_shell_io_kind(tui->io) == SOLAR_OS_SHELL_IO_KIND_PORT &&
        solar_os_shell_io_charset(tui->io) == SOLAR_OS_SHELL_CHARSET_ASCII) {
        return tui_ascii_fallback(codepoint);
    }
    return codepoint;
}

static void tui_free_diff_buffers(solar_os_tui_t *tui)
{
    if (tui == NULL) {
        return;
    }
    if (tui->front_codepoints != NULL) {
        solar_os_memory_free(tui->front_codepoints);
        tui->front_codepoints = NULL;
    }
    if (tui->back_codepoints != NULL) {
        solar_os_memory_free(tui->back_codepoints);
        tui->back_codepoints = NULL;
    }
    if (tui->front_attrs != NULL) {
        solar_os_memory_free(tui->front_attrs);
        tui->front_attrs = NULL;
    }
    if (tui->back_attrs != NULL) {
        solar_os_memory_free(tui->back_attrs);
        tui->back_attrs = NULL;
    }
    solar_os_memory_free(tui->marks);
    tui->marks = NULL;
    tui->mark_count = 0;
    tui->mark_capacity = 0;
    tui->diff_ready = false;
    tui->diff_cols = 0;
    tui->diff_rows = 0;
    tui->presented_rows = 0;
    tui->presented_cols = 0;
}

static esp_err_t tui_prepare_diff_buffers(solar_os_tui_t *tui)
{
    if (!tui_valid(tui)) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!solar_os_shell_io_is_cursor_addressable(tui->io)) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    const uint16_t cols = tui_cols(tui);
    const uint16_t rows = tui_rows(tui);
    if (cols == 0 || rows == 0) {
        return ESP_ERR_INVALID_STATE;
    }
    if (tui->diff_ready && tui->diff_cols == cols && tui->diff_rows == rows) {
        return ESP_OK;
    }

    tui_free_diff_buffers(tui);

    const size_t cells = (size_t)cols * (size_t)rows;
    tui->front_codepoints = solar_os_memory_alloc(cells * sizeof(tui->front_codepoints[0]),
                                                  SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
                                                  "tui.front.cp");
    tui->back_codepoints = solar_os_memory_alloc(cells * sizeof(tui->back_codepoints[0]),
                                                 SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
                                                 "tui.back.cp");
    tui->front_attrs = solar_os_memory_alloc(cells * sizeof(tui->front_attrs[0]),
                                             SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
                                             "tui.front.attr");
    tui->back_attrs = solar_os_memory_alloc(cells * sizeof(tui->back_attrs[0]),
                                            SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
                                            "tui.back.attr");
    if (tui->front_codepoints == NULL ||
        tui->back_codepoints == NULL ||
        tui->front_attrs == NULL ||
        tui->back_attrs == NULL) {
        tui_free_diff_buffers(tui);
        return ESP_ERR_NO_MEM;
    }

    for (size_t i = 0; i < cells; i++) {
        tui->front_codepoints[i] = ' ';
        tui->front_attrs[i] = SOLAR_OS_TUI_ATTR_NORMAL;
        tui->back_codepoints[i] = TUI_SHADOW_INVALID;
        tui->back_attrs[i] = 0xffU;
    }
    tui->diff_cols = cols;
    tui->diff_rows = rows;
    tui->diff_ready = true;
    tui->draw_row = 0;
    tui->draw_col = 0;
    tui->cursor_row = 0;
    tui->cursor_col = 0;
    tui->cursor_visible = solar_os_shell_io_cursor_visible(tui->io);
    return ESP_OK;
}

static void tui_buffer_clear(solar_os_tui_t *tui)
{
    if (!tui_diff_active(tui)) {
        return;
    }

    const size_t cells = (size_t)tui->diff_cols * (size_t)tui->diff_rows;
    for (size_t i = 0; i < cells; i++) {
        tui->front_codepoints[i] = ' ';
        tui->front_attrs[i] = SOLAR_OS_TUI_ATTR_NORMAL;
    }
    tui->mark_count = 0;
    tui->draw_row = 0;
    tui->draw_col = 0;
    tui->cursor_row = 0;
    tui->cursor_col = 0;
}

static void tui_buffer_track_cell(solar_os_tui_t *tui)
{
    if (!tui_diff_active(tui)) {
        return;
    }

    tui->draw_col++;
    if (tui->draw_col >= tui->diff_cols) {
        tui->draw_col = 0;
        if (tui->draw_row + 1U < tui->diff_rows) {
            tui->draw_row++;
        }
    }
    tui->cursor_row = tui->draw_row;
    tui->cursor_col = tui->draw_col;
}

static void tui_buffer_clear_glyph(solar_os_tui_t *tui, size_t index)
{
    if (tui->front_codepoints[index] == TUI_CELL_TRAIL) index--;
    const uint32_t cell = tui->front_codepoints[index];
    if (cell & TUI_CELL_MARKED) {
        size_t count = 0;
        for (size_t i = 0; i < tui->mark_count; i++) {
            if (tui->marks[i].cell != index) tui->marks[count++] = tui->marks[i];
        }
        tui->mark_count = count;
    }
    if (cell & TUI_CELL_WIDE) {
        tui->front_codepoints[index] = ' ';
        tui->front_codepoints[index + 1U] = ' ';
    }
}

static esp_err_t tui_buffer_append_mark(solar_os_tui_t *tui, size_t index, uint32_t codepoint)
{
    if (tui->front_codepoints[index] == TUI_CELL_TRAIL) index--;
    if (tui->mark_count == tui->mark_capacity) {
        if (tui->mark_capacity > SIZE_MAX / 2U / sizeof(*tui->marks)) return ESP_ERR_NO_MEM;
        const size_t capacity = tui->mark_capacity ? tui->mark_capacity * 2U : 8U;
        struct solar_os_tui_mark *marks = solar_os_memory_realloc(tui->marks,
            capacity * sizeof(*marks), SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "tui.marks");
        if (!marks) return ESP_ERR_NO_MEM;
        tui->marks = marks;
        tui->mark_capacity = capacity;
    }
    tui->marks[tui->mark_count++] = (struct solar_os_tui_mark){.cell = index, .codepoint = codepoint};
    tui->front_codepoints[index] |= TUI_CELL_MARKED;
    return ESP_OK;
}

static esp_err_t tui_buffer_put_codepoint(solar_os_tui_t *tui, uint32_t codepoint)
{
    if (!tui_diff_active(tui)) {
        return ESP_ERR_INVALID_STATE;
    }

    if (codepoint == '\r') {
        tui->draw_col = 0;
        tui->cursor_row = tui->draw_row;
        tui->cursor_col = tui->draw_col;
        return ESP_OK;
    }
    if (codepoint == '\n') {
        tui->draw_col = 0;
        if (tui->draw_row + 1U < tui->diff_rows) {
            tui->draw_row++;
        }
        tui->cursor_row = tui->draw_row;
        tui->cursor_col = tui->draw_col;
        return ESP_OK;
    }
    if (codepoint == '\b') {
        if (tui->draw_col > 0) {
            tui->draw_col--;
        }
        tui->cursor_row = tui->draw_row;
        tui->cursor_col = tui->draw_col;
        return ESP_OK;
    }
    if (codepoint == '\t') {
        do {
            esp_err_t err = tui_buffer_put_codepoint(tui, ' ');
            if (err != ESP_OK) {
                return err;
            }
        } while ((tui->draw_col % 4U) != 0U);
        return ESP_OK;
    }

    if (tui->draw_row >= tui->diff_rows || tui->draw_col >= tui->diff_cols) {
        return ESP_OK;
    }

    const size_t index = (size_t)tui->draw_row * tui->diff_cols + tui->draw_col;
    if (tui->front_codepoints[index] > TUI_CELL_CODEPOINT) tui_buffer_clear_glyph(tui, index);
    if (codepoint > 0x10ffffU) codepoint = '?';
    tui->front_codepoints[index] = codepoint >= 0x20U ? codepoint : ' ';
    tui->front_attrs[index] = tui->draw_attr;
    tui_buffer_track_cell(tui);
    return ESP_OK;
}

static size_t tui_decode_utf8_char(const char *text, uint32_t *codepoint)
{
    const unsigned char *p = (const unsigned char *)text;
    if (p == NULL || codepoint == NULL || p[0] == '\0') {
        return 0;
    }
    if (p[0] < 0x80U) {
        *codepoint = p[0];
        return 1;
    }
    if ((p[0] & 0xe0U) == 0xc0U &&
        (p[1] & 0xc0U) == 0x80U) {
        *codepoint = ((uint32_t)(p[0] & 0x1fU) << 6) |
            (uint32_t)(p[1] & 0x3fU);
        return 2;
    }
    if ((p[0] & 0xf0U) == 0xe0U &&
        (p[1] & 0xc0U) == 0x80U &&
        (p[2] & 0xc0U) == 0x80U) {
        *codepoint = ((uint32_t)(p[0] & 0x0fU) << 12) |
            ((uint32_t)(p[1] & 0x3fU) << 6) |
            (uint32_t)(p[2] & 0x3fU);
        return 3;
    }
    if ((p[0] & 0xf8U) == 0xf0U &&
        (p[1] & 0xc0U) == 0x80U &&
        (p[2] & 0xc0U) == 0x80U &&
        (p[3] & 0xc0U) == 0x80U) {
        *codepoint = ((uint32_t)(p[0] & 0x07U) << 18) |
            ((uint32_t)(p[1] & 0x3fU) << 12) |
            ((uint32_t)(p[2] & 0x3fU) << 6) |
            (uint32_t)(p[3] & 0x3fU);
        return 4;
    }
    *codepoint = '?';
    return 1;
}

static esp_err_t tui_buffer_write_text(solar_os_tui_t *tui, const char *text)
{
    if (!tui_diff_active(tui) || text == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    const char *p = text;
    while (*p != '\0') {
        uint32_t codepoint = 0;
        const size_t consumed = tui_decode_utf8_char(p, &codepoint);
        if (consumed == 0) {
            return ESP_FAIL;
        }
        esp_err_t err = tui_buffer_put_codepoint(tui, codepoint);
        if (err != ESP_OK) {
            return err;
        }
        p += consumed;
    }
    return ESP_OK;
}

static void tui_track_cell(solar_os_tui_t *tui)
{
    if (!tui_valid(tui) || tui->io->cols == 0) {
        return;
    }

    tui->io->cursor_col++;
    if (tui->io->cursor_col >= tui->io->cols) {
        tui->io->cursor_col = 0;
        if (tui->io->rows == 0 || tui->io->cursor_row + 1U < tui->io->rows) {
            tui->io->cursor_row++;
        }
    }
}

static esp_err_t tui_write_codepoint(solar_os_tui_t *tui, uint32_t codepoint)
{
    if (!tui_valid(tui)) {
        return ESP_ERR_INVALID_STATE;
    }
    if (tui_diff_active(tui)) {
        return tui_buffer_put_codepoint(tui, codepoint);
    }

    if (solar_os_shell_io_kind(tui->io) == SOLAR_OS_SHELL_IO_KIND_TERMINAL &&
        tui->terminal != NULL) {
        solar_os_terminal_put_codepoint(tui->terminal, codepoint);
        tui->io->cursor_row = solar_os_terminal_cursor_row(tui->terminal);
        tui->io->cursor_col = solar_os_terminal_cursor_col(tui->terminal);
        return ESP_OK;
    }

    codepoint = tui_output_codepoint(tui, codepoint);
    char bytes[4];
    const size_t len = tui_encode_utf8(codepoint, bytes);
    const esp_err_t err = solar_os_shell_io_write_raw(tui->io, bytes, len);
    if (err == ESP_OK) {
        tui_track_cell(tui);
    }
    return err;
}

static esp_err_t tui_write_text(solar_os_tui_t *tui, const char *text)
{
    if (!tui_valid(tui) || text == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (tui_diff_active(tui)) {
        return tui_buffer_write_text(tui, text);
    }

    if (solar_os_shell_io_kind(tui->io) == SOLAR_OS_SHELL_IO_KIND_TERMINAL &&
        tui->terminal != NULL) {
        solar_os_terminal_write_utf8(tui->terminal, text);
        tui->io->cursor_row = solar_os_terminal_cursor_row(tui->terminal);
        tui->io->cursor_col = solar_os_terminal_cursor_col(tui->terminal);
        return ESP_OK;
    }

    if (solar_os_shell_io_charset(tui->io) == SOLAR_OS_SHELL_CHARSET_UTF8) {
        return solar_os_shell_io_write(tui->io, text);
    }

    const char *p = text;
    while (*p != '\0') {
        uint32_t codepoint = 0;
        const size_t consumed = tui_decode_utf8_char(p, &codepoint);
        if (consumed == 0) {
            return ESP_FAIL;
        }
        const esp_err_t err = tui_write_codepoint(tui, codepoint);
        if (err != ESP_OK) {
            return err;
        }
        p += consumed;
    }
    return ESP_OK;
}

esp_err_t solar_os_tui_begin(solar_os_tui_t *tui, solar_os_context_t *ctx)
{
    if (tui == NULL || ctx == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(tui, 0, sizeof(*tui));
    tui->io = solar_os_context_shell_io(ctx);
    if (tui->io == NULL ||
        solar_os_shell_io_kind(tui->io) == SOLAR_OS_SHELL_IO_KIND_NONE) {
        solar_os_shell_io_init_terminal(&tui->fallback_io, solar_os_context_terminal(ctx));
        tui->io = &tui->fallback_io;
    }
    tui->terminal = solar_os_shell_io_terminal(tui->io);
    if (!solar_os_shell_io_is_cursor_addressable(tui->io)) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    tui->saved_attr = tui_attr_from_io(tui->io);
    tui->draw_attr = tui->saved_attr;
    tui->draw_row = solar_os_shell_io_cursor_row(tui->io);
    tui->draw_col = solar_os_shell_io_cursor_col(tui->io);
    tui->cursor_row = tui->draw_row;
    tui->cursor_col = tui->draw_col;
    tui->saved_cursor_visible = solar_os_shell_io_cursor_visible(tui->io);
    tui->cursor_visible = tui->saved_cursor_visible;
    tui->screen_generation =
        solar_os_shell_io_screen_generation(tui->io);
    return tui_valid(tui) ? ESP_OK : ESP_ERR_INVALID_STATE;
}

void solar_os_tui_attach_session(solar_os_tui_t *tui)
{
    if (tui != NULL && tui->screen_active) {
        solar_os_sessions_attach_tui(tui->io, tui);
    }
}

void solar_os_tui_end(solar_os_tui_t *tui)
{
    if (tui == NULL) {
        return;
    }
    if (tui->screen_active) {
        solar_os_sessions_detach_tui(tui->io, tui);
        tui->screen_active = false;
    }
    if (tui->status_bar_overridden && tui->terminal != NULL) {
        (void)solar_os_terminal_set_status_bar_visible_transient(
            tui->terminal, tui->saved_status_bar_visible);
        tui->status_bar_overridden = false;
    }
    tui->fullscreen = false;
    tui->alt_prefix_pending = false;
    tui_free_diff_buffers(tui);
    tui->diff_enabled = false;
    if (tui_valid(tui)) {
        tui_set_attr(tui, tui->saved_attr);
        tui->draw_attr = tui->saved_attr;
        tui->cursor_visible = tui->saved_cursor_visible;
        (void)solar_os_shell_io_set_cursor_visible(tui->io, tui->saved_cursor_visible);
        (void)solar_os_shell_io_flush(tui->io);
    }
}

esp_err_t solar_os_tui_enable_diff(solar_os_tui_t *tui, bool enabled)
{
    if (!tui_valid(tui)) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!enabled) {
        tui_free_diff_buffers(tui);
        tui->diff_enabled = false;
        return ESP_OK;
    }

    tui->diff_enabled = true;
    const esp_err_t err = tui_prepare_diff_buffers(tui);
    if (err != ESP_OK) {
        tui->diff_enabled = false;
        return err;
    }
    return ESP_OK;
}

size_t solar_os_tui_rows(const solar_os_tui_t *tui)
{
    return tui_rows(tui);
}

size_t solar_os_tui_cols(const solar_os_tui_t *tui)
{
    return tui_cols(tui);
}

void solar_os_tui_clear(solar_os_tui_t *tui)
{
    if (tui_valid(tui) && tui->diff_enabled) {
        (void)tui_prepare_diff_buffers(tui);
    }
    if (tui_diff_active(tui)) {
        tui_buffer_clear(tui);
        solar_os_terminal_clear_primitives(tui->terminal);
        return;
    }
    if (tui_valid(tui)) {
        (void)solar_os_shell_io_clear(tui->io);
    }
}

static esp_err_t tui_emit_attr(solar_os_tui_t *tui, uint8_t attr)
{
    if (!tui_valid(tui)) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t err = ESP_OK;
    const bool bold = (attr & SOLAR_OS_TUI_ATTR_BOLD) != 0;
    const bool italic = (attr & SOLAR_OS_TUI_ATTR_ITALIC) != 0;
    const bool underline = (attr & SOLAR_OS_TUI_ATTR_UNDERLINE) != 0;
    const bool inverse = (attr & SOLAR_OS_TUI_ATTR_INVERSE) != 0;

    if (tui->io->bold != bold) {
        err = solar_os_shell_io_set_bold(tui->io, bold);
    }
    if (err == ESP_OK && tui->io->italic != italic) {
        err = solar_os_shell_io_set_italic(tui->io, italic);
    }
    if (err == ESP_OK && tui->io->underline != underline) {
        err = solar_os_shell_io_set_underline(tui->io, underline);
    }
    if (err == ESP_OK && tui->io->inverse != inverse) {
        err = solar_os_shell_io_set_inverse(tui->io, inverse);
    }
    return err;
}

static esp_err_t tui_emit_codepoint(solar_os_tui_t *tui, uint32_t codepoint)
{
    codepoint = tui_output_codepoint(tui, codepoint);
    char bytes[4];
    const size_t len = tui_encode_utf8(codepoint, bytes);
    if (solar_os_shell_io_kind(tui->io) == SOLAR_OS_SHELL_IO_KIND_TERMINAL) {
        return solar_os_shell_io_write_len(tui->io, bytes, len);
    }
    const esp_err_t err = solar_os_shell_io_write_raw(tui->io, bytes, len);
    if (err == ESP_OK) {
        tui_track_cell(tui);
    }
    return err;
}

static esp_err_t tui_emit_cell(solar_os_tui_t *tui, size_t index, size_t remaining, size_t *span)
{
    const uint32_t cell = tui->front_codepoints[index];
    *span = 1;
    /* A viewport edge can cut through a wide glyph. Paint the exposed half as blank. */
    if (cell == TUI_CELL_TRAIL || ((cell & TUI_CELL_WIDE) && remaining == 1))
        return tui_emit_codepoint(tui, ' ');

    esp_err_t err = tui_emit_codepoint(tui, cell & TUI_CELL_CODEPOINT);
    if (err != ESP_OK) return err;
    if (cell & TUI_CELL_WIDE) {
        *span = 2;
        if (solar_os_tui_uses_unicode_cells(tui)) tui_track_cell(tui);
        else return tui_emit_codepoint(tui, ' ');
    }
    if ((cell & TUI_CELL_MARKED) && solar_os_tui_uses_unicode_cells(tui)) {
        for (size_t i = 0; i < tui->mark_count; i++) {
            if (tui->marks[i].cell != index) continue;
            char bytes[4];
            const size_t size = tui_encode_utf8(tui->marks[i].codepoint, bytes);
            err = solar_os_shell_io_write_raw(tui->io, bytes, size);
            if (err != ESP_OK) return err;
        }
    }
    return ESP_OK;
}

static void tui_mark_shadow_invalid(solar_os_tui_t *tui)
{
    if (!tui_diff_active(tui)) {
        return;
    }
    const size_t cells = (size_t)tui->diff_cols * (size_t)tui->diff_rows;
    for (size_t i = 0; i < cells; i++) {
        tui->back_codepoints[i] = TUI_SHADOW_INVALID;
        tui->back_attrs[i] = 0xffU;
    }
}

static size_t tui_reveal(size_t origin, size_t span, size_t cell)
{
    if (cell < origin) return cell;
    if (cell - origin >= span) return cell - span + 1U;
    return origin;
}

static void tui_follow_view_focus(solar_os_tui_t *tui, size_t rows, size_t cols)
{
    if (tui->view_navigation) return;
    if (tui->cursor_visible) {
        if (tui->cursor_row != tui->presented_cursor_row ||
            tui->cursor_col != tui->presented_cursor_col || tui->presented_rows == 0) {
            tui->view_row = tui_reveal(tui->view_row, rows, tui->cursor_row);
            tui->view_col = tui_reveal(tui->view_col, cols, tui->cursor_col);
        }
        return;
    }
    /* List selection usually adds inverse text at a new position. Ignore
     * existing title bars and the initial frame before there is a comparison. */
    if (tui->presented_rows == 0) return;
    const size_t cells = (size_t)tui->diff_cols * tui->diff_rows;
    for (size_t i = 0; i < cells; ++i) {
        if (tui->back_attrs[i] != 0xffU &&
            !(tui->back_attrs[i] & SOLAR_OS_TUI_ATTR_INVERSE) &&
            (tui->front_attrs[i] & SOLAR_OS_TUI_ATTR_INVERSE) &&
            tui->front_codepoints[i] != ' ') {
            tui->view_row = tui_reveal(tui->view_row, rows, i / tui->diff_cols);
            tui->view_col = tui_reveal(tui->view_col, cols, i % tui->diff_cols);
            return;
        }
    }
}

static size_t tui_pan_axis(size_t origin, size_t span, size_t extent, int direction)
{
    const size_t step = span > 1U ? span - 1U : 1U;
    if (direction < 0) return origin > step ? origin - step : 0U;
    const size_t last = extent > span ? extent - span : 0U;
    if (direction > 0) origin += step;
    return origin < last ? origin : last;
}

void solar_os_tui_pan(solar_os_tui_t *tui, int rows, int cols)
{
    if (!solar_os_tui_has_viewport(tui)) return;
    const size_t height = solar_os_shell_io_rows(tui->io);
    const size_t width = solar_os_shell_io_cols(tui->io);
    tui->view_row = tui_pan_axis(tui->view_row, height > 1U ? height - 1U : height,
                                 tui_rows(tui), rows);
    tui->view_col = tui_pan_axis(tui->view_col, width, tui_cols(tui), cols);
    solar_os_tui_refresh(tui);
}

static esp_err_t tui_refresh_diff(solar_os_tui_t *tui)
{
    esp_err_t err = tui_prepare_diff_buffers(tui);
    if (err != ESP_OK) {
        return err;
    }
    if (!tui_diff_active(tui)) {
        return ESP_ERR_INVALID_STATE;
    }
    const uint32_t screen_generation =
        solar_os_shell_io_screen_generation(tui->io);
    const bool screen_changed = tui->screen_generation != screen_generation;
    if (screen_changed) {
        tui_mark_shadow_invalid(tui);
        tui->screen_generation = screen_generation;
    }

    const bool viewport = solar_os_tui_has_viewport(tui);
    size_t rows = solar_os_shell_io_rows(tui->io);
    const size_t cols = solar_os_shell_io_cols(tui->io);
    if (rows == 0 || cols == 0) return ESP_ERR_INVALID_STATE;
    const bool hint = viewport && rows > 1U;
    if (hint) rows--;
    if (viewport) {
        tui_follow_view_focus(tui, rows, cols);
        tui->view_row = tui_pan_axis(tui->view_row, rows, tui->diff_rows, 0);
        tui->view_col = tui_pan_axis(tui->view_col, cols, tui->diff_cols, 0);
    } else {
        tui->view_row = tui->view_col = 0U;
        tui->view_navigation = false;
    }
    const bool repaint = tui->view_row != tui->presented_row || tui->view_col != tui->presented_col ||
        rows != tui->presented_rows || cols != tui->presented_cols;

    const size_t cells = (size_t)tui->diff_cols * (size_t)tui->diff_rows;
    for (size_t row = 0; row < rows; row++) {
        const size_t base = (row + tui->view_row) * tui->diff_cols + tui->view_col;
        size_t col = 0;
        while (col < cols) {
            const size_t index = base + col;
            if (!repaint && tui->front_codepoints[index] == tui->back_codepoints[index] &&
                tui->front_attrs[index] == tui->back_attrs[index]) {
                col++;
                continue;
            }

            err = solar_os_shell_io_set_cursor(tui->io, row, col);
            if (err != ESP_OK) {
                return err;
            }
            err = tui_emit_attr(tui, tui->front_attrs[index]);
            if (err != ESP_OK) {
                return err;
            }

            const uint8_t attr = tui->front_attrs[index];
            while (col < cols) {
                const size_t run_index = base + col;
                if (tui->front_attrs[run_index] != attr ||
                    (!repaint && tui->front_codepoints[run_index] == tui->back_codepoints[run_index] &&
                     tui->front_attrs[run_index] == tui->back_attrs[run_index])) {
                    break;
                }
                size_t span;
                err = tui_emit_cell(tui, run_index, cols - col, &span);
                if (err != ESP_OK) {
                    return err;
                }
                col += span;
            }
        }
    }
    if (hint && (repaint || screen_changed ||
                 tui->presented_navigation != tui->view_navigation)) {
        const char *label = tui->view_navigation ? "Arrows Esc" : "Alt+V view";
        err = solar_os_shell_io_set_cursor(tui->io, rows, 0);
        if (err != ESP_OK) return err;
        err = tui_emit_attr(tui, SOLAR_OS_TUI_ATTR_INVERSE);
        if (err != ESP_OK) return err;
        const size_t length = strlen(label);
        for (size_t col = 0; col < cols; ++col) {
            err = tui_emit_codepoint(tui, col < length ? (uint8_t)label[col] : ' ');
            if (err != ESP_OK) return err;
        }
    }
    memcpy(tui->back_codepoints, tui->front_codepoints, cells * sizeof(tui->front_codepoints[0]));
    memcpy(tui->back_attrs, tui->front_attrs, cells * sizeof(tui->front_attrs[0]));
    /* Repaint marked glyphs as a unit, including when a later frame removes a mark. */
    for (size_t i = 0; i < tui->mark_count; i++) {
        tui->back_codepoints[tui->marks[i].cell] = TUI_SHADOW_INVALID;
    }
    tui->presented_row = tui->view_row;
    tui->presented_col = tui->view_col;
    tui->presented_rows = rows;
    tui->presented_cols = cols;
    tui->presented_navigation = tui->view_navigation;
    tui->presented_cursor_row = tui->cursor_row;
    tui->presented_cursor_col = tui->cursor_col;

    const size_t cursor_row = tui->cursor_row < tui->diff_rows ?
        tui->cursor_row : tui->diff_rows - 1U;
    const size_t cursor_col = tui->cursor_col < tui->diff_cols ?
        tui->cursor_col : tui->diff_cols - 1U;
    const bool cursor_in_view = cursor_row >= tui->view_row && cursor_row - tui->view_row < rows &&
        cursor_col >= tui->view_col && cursor_col - tui->view_col < cols;
    err = solar_os_shell_io_set_cursor(tui->io, cursor_in_view ? cursor_row - tui->view_row : 0U,
                                      cursor_in_view ? cursor_col - tui->view_col : 0U);
    const bool cursor_visible = cursor_in_view && tui->cursor_visible && !tui->view_navigation;
    if (err == ESP_OK && solar_os_shell_io_cursor_visible(tui->io) != cursor_visible) {
        err = solar_os_shell_io_set_cursor_visible(tui->io, cursor_visible);
    }
    if (err == ESP_OK) {
        err = solar_os_shell_io_flush(tui->io);
    }
    return err;
}

void solar_os_tui_refresh(solar_os_tui_t *tui)
{
    if (tui != NULL && tui->diff_enabled &&
        solar_os_shell_io_is_cursor_addressable(tui->io)) {
        if (tui_prepare_diff_buffers(tui) == ESP_OK) {
            (void)tui_refresh_diff(tui);
            return;
        }
    }
    if (tui_valid(tui)) {
        (void)solar_os_shell_io_flush(tui->io);
    }
}

esp_err_t solar_os_tui_move(solar_os_tui_t *tui, size_t row, size_t col)
{
    esp_err_t err = tui_validate_origin(tui, row, col);
    if (err != ESP_OK) {
        return err;
    }
    if (tui_diff_active(tui)) {
        tui->draw_row = row;
        tui->draw_col = col;
        tui->cursor_row = row;
        tui->cursor_col = col;
        return ESP_OK;
    }

    return solar_os_shell_io_set_cursor(tui->io, row, col);
}

esp_err_t solar_os_tui_set_cursor_visible(solar_os_tui_t *tui, bool visible)
{
    if (!tui_valid(tui)) {
        return ESP_ERR_INVALID_STATE;
    }
    if (tui_diff_active(tui)) {
        tui->cursor_visible = visible;
        return ESP_OK;
    }

    return solar_os_shell_io_set_cursor_visible(tui->io, visible);
}

esp_err_t solar_os_tui_write(solar_os_tui_t *tui, const char *text, uint8_t attr)
{
    if (!tui_valid(tui) || text == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    bool bold = false;
    bool italic = false;
    bool underline = false;
    bool inverse = false;
    tui_save_attr(tui, &bold, &italic, &underline, &inverse);
    tui_set_attr(tui, attr);
    const esp_err_t err = tui_write_text(tui, text);
    tui_restore_attr(tui, bold, italic, underline, inverse);
    return err;
}

esp_err_t solar_os_tui_addstr(solar_os_tui_t *tui,
                              size_t row,
                              size_t col,
                              const char *text,
                              uint8_t attr)
{
    esp_err_t err = solar_os_tui_move(tui, row, col);
    if (err != ESP_OK) {
        return err;
    }
    return solar_os_tui_write(tui, text, attr);
}

static esp_err_t tui_append_mark(solar_os_tui_t *tui, size_t row, size_t col, uint32_t codepoint)
{
    if (row >= tui_rows(tui) || col > tui_cols(tui)) return ESP_ERR_INVALID_ARG;
    if (col == 0) return ESP_OK;
    if (tui_diff_active(tui)) {
        return tui_buffer_append_mark(tui, row * tui->diff_cols + col - 1U, codepoint);
    }
    /* The direct writer appends a mark immediately after its base glyph. */
    const size_t next_col = col == tui->io->cols ? 0 : col;
    const size_t next_row = col == tui->io->cols && row + 1U < tui->io->rows ? row + 1U : row;
    if (tui->io->cursor_row != next_row || tui->io->cursor_col != next_col) return ESP_ERR_INVALID_STATE;
    char bytes[4];
    const size_t size = tui_encode_utf8(codepoint, bytes);
    return solar_os_shell_io_write_raw(tui->io, bytes, size);
}

esp_err_t solar_os_tui_putch(solar_os_tui_t *tui,
                             size_t row,
                             size_t col,
                             uint32_t codepoint,
                             uint8_t attr)
{
    const unsigned span = tui && solar_os_tui_uses_unicode_cells(tui) ?
        solar_os_tui_unicode_cell_width(codepoint) : 1;
    if (span == 0) return tui_append_mark(tui, row, col, codepoint);
    esp_err_t err = solar_os_tui_move(tui, row, col);
    if (err != ESP_OK) {
        return err;
    }

    bool bold = false;
    bool italic = false;
    bool underline = false;
    bool inverse = false;
    tui_save_attr(tui, &bold, &italic, &underline, &inverse);
    tui_set_attr(tui, attr);
    const bool wide = span == 2 && tui_cols(tui) - col >= 2;
    err = tui_write_codepoint(tui, span == 2 && !wide ? ' ' : codepoint);
    if (err == ESP_OK && wide) {
        if (tui_diff_active(tui)) {
            err = tui_buffer_put_codepoint(tui, ' ');
            if (err == ESP_OK) {
                const size_t index = row * tui->diff_cols + col;
                tui->front_codepoints[index] |= TUI_CELL_WIDE;
                tui->front_codepoints[index + 1U] = TUI_CELL_TRAIL;
            }
        } else {
            tui_track_cell(tui);
        }
    }
    tui_restore_attr(tui, bold, italic, underline, inverse);
    return err;
}

esp_err_t solar_os_tui_hline(solar_os_tui_t *tui,
                             size_t row,
                             size_t col,
                             size_t width,
                             uint32_t codepoint,
                             uint8_t attr)
{
    if (width == 0) {
        return ESP_OK;
    }
    esp_err_t err = tui_validate_origin(tui, row, col);
    if (err != ESP_OK) {
        return err;
    }

    const size_t cols = tui_cols(tui);
    const size_t draw_width = col + width > cols ? cols - col : width;
    const uint32_t glyph = codepoint != 0 ? codepoint : TUI_BOX_H;

    bool bold = false;
    bool italic = false;
    bool underline = false;
    bool inverse = false;
    tui_save_attr(tui, &bold, &italic, &underline, &inverse);
    tui_set_attr(tui, attr);
    err = solar_os_tui_move(tui, row, col);
    for (size_t i = 0; i < draw_width; i++) {
        if (err == ESP_OK) {
            err = tui_write_codepoint(tui, glyph);
        }
    }
    tui_restore_attr(tui, bold, italic, underline, inverse);
    return err;
}

esp_err_t solar_os_tui_vline(solar_os_tui_t *tui,
                             size_t row,
                             size_t col,
                             size_t height,
                             uint32_t codepoint,
                             uint8_t attr)
{
    if (height == 0) {
        return ESP_OK;
    }
    esp_err_t err = tui_validate_origin(tui, row, col);
    if (err != ESP_OK) {
        return err;
    }

    const size_t rows = tui_rows(tui);
    const size_t draw_height = row + height > rows ? rows - row : height;
    const uint32_t glyph = codepoint != 0 ? codepoint : TUI_BOX_V;

    bool bold = false;
    bool italic = false;
    bool underline = false;
    bool inverse = false;
    tui_save_attr(tui, &bold, &italic, &underline, &inverse);
    tui_set_attr(tui, attr);
    esp_err_t write_err = ESP_OK;
    for (size_t i = 0; i < draw_height; i++) {
        esp_err_t err = solar_os_tui_move(tui, row + i, col);
        if (err == ESP_OK) {
            err = tui_write_codepoint(tui, glyph);
        }
        if (write_err == ESP_OK) {
            write_err = err;
        }
    }
    tui_restore_attr(tui, bold, italic, underline, inverse);
    return write_err;
}

esp_err_t solar_os_tui_vrule(solar_os_tui_t *tui,
                             size_t row,
                             size_t col,
                             size_t height,
                             uint8_t width,
                             uint8_t attr)
{
    if (height == 0) {
        return ESP_OK;
    }
    esp_err_t err = tui_validate_origin(tui, row, col);
    if (err != ESP_OK) {
        return err;
    }

    if (!solar_os_tui_has_viewport(tui) &&
        solar_os_shell_io_kind(tui->io) == SOLAR_OS_SHELL_IO_KIND_TERMINAL &&
        tui->terminal != NULL) {
        return solar_os_terminal_add_vrule(tui->terminal,
                                           row,
                                           col,
                                           height,
                                           width,
                                           (attr & SOLAR_OS_TUI_ATTR_INVERSE) != 0);
    }

    esp_err_t write_err = ESP_OK;
    for (uint8_t i = 0; i < width; i++) {
        const esp_err_t err = solar_os_tui_vline(tui, row, col + i, height, TUI_BOX_V, attr);
        if (write_err == ESP_OK) {
            write_err = err;
        }
    }
    return write_err;
}

esp_err_t solar_os_tui_box(solar_os_tui_t *tui,
                           size_t row,
                           size_t col,
                           size_t height,
                           size_t width,
                           uint8_t attr)
{
    if (height == 0 || width == 0) {
        return ESP_OK;
    }
    esp_err_t err = tui_validate_origin(tui, row, col);
    if (err != ESP_OK) {
        return err;
    }

    const size_t rows = tui_rows(tui);
    const size_t cols = tui_cols(tui);
    const size_t clipped_height = row + height > rows ? rows - row : height;
    const size_t clipped_width = col + width > cols ? cols - col : width;

    if (clipped_height == 1) {
        return solar_os_tui_hline(tui, row, col, clipped_width, TUI_BOX_H, attr);
    }
    if (clipped_width == 1) {
        return solar_os_tui_vline(tui, row, col, clipped_height, TUI_BOX_V, attr);
    }

    solar_os_tui_putch(tui, row, col, TUI_BOX_TL, attr);
    solar_os_tui_putch(tui, row, col + clipped_width - 1, TUI_BOX_TR, attr);
    solar_os_tui_putch(tui, row + clipped_height - 1, col, TUI_BOX_BL, attr);
    solar_os_tui_putch(tui,
                       row + clipped_height - 1,
                       col + clipped_width - 1,
                       TUI_BOX_BR,
                       attr);
    solar_os_tui_hline(tui, row, col + 1, clipped_width - 2, TUI_BOX_H, attr);
    solar_os_tui_hline(tui,
                       row + clipped_height - 1,
                       col + 1,
                       clipped_width - 2,
                       TUI_BOX_H,
                       attr);
    solar_os_tui_vline(tui, row + 1, col, clipped_height - 2, TUI_BOX_V, attr);
    solar_os_tui_vline(tui,
                       row + 1,
                       col + clipped_width - 1,
                       clipped_height - 2,
                       TUI_BOX_V,
                       attr);
    return ESP_OK;
}

esp_err_t solar_os_tui_fill(solar_os_tui_t *tui,
                            size_t row,
                            size_t col,
                            size_t height,
                            size_t width,
                            uint32_t codepoint,
                            uint8_t attr)
{
    if (height == 0 || width == 0) {
        return ESP_OK;
    }
    esp_err_t err = tui_validate_origin(tui, row, col);
    if (err != ESP_OK) {
        return err;
    }

    const size_t rows = tui_rows(tui);
    const size_t cols = tui_cols(tui);
    const size_t draw_height = row + height > rows ? rows - row : height;
    const size_t draw_width = col + width > cols ? cols - col : width;
    const uint32_t glyph = codepoint != 0 ? codepoint : ' ';

    bool bold = false;
    bool italic = false;
    bool underline = false;
    bool inverse = false;
    tui_save_attr(tui, &bold, &italic, &underline, &inverse);
    tui_set_attr(tui, attr);
    esp_err_t write_err = ESP_OK;
    for (size_t y = 0; y < draw_height; y++) {
        esp_err_t err = solar_os_tui_move(tui, row + y, col);
        for (size_t x = 0; x < draw_width; x++) {
            if (err == ESP_OK) {
                err = tui_write_codepoint(tui, glyph);
            }
        }
        if (write_err == ESP_OK) {
            write_err = err;
        }
    }
    tui_restore_attr(tui, bold, italic, underline, inverse);
    return write_err;
}

static size_t tui_wrapped_line_count(const char *text, size_t width)
{
    if (text == NULL || text[0] == '\0' || width == 0U) {
        return 1U;
    }
    size_t lines = 1U;
    size_t col = 0U;
    const char *cursor = text;
    while (*cursor != '\0') {
        if (*cursor == '\n') {
            lines++;
            col = 0U;
            cursor++;
            continue;
        }
        while (*cursor == ' ') {
            if (col > 0U && col < width) {
                col++;
            }
            cursor++;
        }
        const char *word = cursor;
        while (*cursor != '\0' && *cursor != ' ' && *cursor != '\n') {
            cursor++;
        }
        size_t word_len = (size_t)(cursor - word);
        while (word_len > 0U) {
            if (col > 0U && col + word_len > width) {
                lines++;
                col = 0U;
            }
            const size_t available = width - col;
            const size_t take = word_len < available ? word_len : available;
            col += take;
            word += take;
            word_len -= take;
            if (word_len > 0U) {
                lines++;
                col = 0U;
            }
        }
    }
    return lines;
}

static void tui_draw_wrapped_text(solar_os_tui_t *tui,
                                  size_t row,
                                  size_t col,
                                  size_t height,
                                  size_t width,
                                  const char *text)
{
    if (tui == NULL || text == NULL || height == 0U || width == 0U) {
        return;
    }
    char line[SOLAR_OS_TERMINAL_MAX_COLS + 1U];
    const size_t line_width = width < SOLAR_OS_TERMINAL_MAX_COLS ?
        width : SOLAR_OS_TERMINAL_MAX_COLS;
    size_t line_len = 0U;
    size_t output_row = 0U;
    const char *cursor = text;
    while (output_row < height) {
        while (*cursor == ' ') {
            cursor++;
        }
        if (*cursor == '\0') {
            if (line_len > 0U || output_row == 0U) {
                line[line_len] = '\0';
                (void)solar_os_tui_addstr(tui, row + output_row, col, line,
                                          SOLAR_OS_TUI_ATTR_NORMAL);
            }
            break;
        }
        if (*cursor == '\n') {
            line[line_len] = '\0';
            (void)solar_os_tui_addstr(tui, row + output_row, col, line,
                                      SOLAR_OS_TUI_ATTR_NORMAL);
            output_row++;
            line_len = 0U;
            cursor++;
            continue;
        }

        const char *word = cursor;
        while (*cursor != '\0' && *cursor != ' ' && *cursor != '\n') {
            cursor++;
        }
        size_t word_len = (size_t)(cursor - word);
        if (line_len > 0U && line_len + 1U + word_len > line_width) {
            line[line_len] = '\0';
            (void)solar_os_tui_addstr(tui, row + output_row, col, line,
                                      SOLAR_OS_TUI_ATTR_NORMAL);
            output_row++;
            line_len = 0U;
            if (output_row >= height) {
                break;
            }
        }
        if (line_len > 0U && line_len < line_width) {
            line[line_len++] = ' ';
        }
        while (word_len > 0U && output_row < height) {
            const size_t available = line_width - line_len;
            const size_t take = word_len < available ? word_len : available;
            memcpy(line + line_len, word, take);
            line_len += take;
            word += take;
            word_len -= take;
            if (word_len > 0U) {
                line[line_len] = '\0';
                (void)solar_os_tui_addstr(tui, row + output_row, col, line,
                                          SOLAR_OS_TUI_ATTR_NORMAL);
                output_row++;
                line_len = 0U;
            }
        }
    }
}

esp_err_t solar_os_tui_text_popup(solar_os_tui_t *tui,
                                  const solar_os_tui_rect_t *bounds,
                                  const char *title,
                                  const char *text,
                                  solar_os_tui_rect_t *popup)
{
    if (!tui_valid(tui) || title == NULL || text == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    solar_os_tui_rect_t area = bounds != NULL ? *bounds :
        (solar_os_tui_rect_t) {
            .row = 0U,
            .col = 0U,
            .height = tui_rows(tui),
            .width = tui_cols(tui),
        };
    const size_t rows = tui_rows(tui);
    const size_t cols = tui_cols(tui);
    if (area.row >= rows || area.col >= cols) {
        return ESP_ERR_INVALID_ARG;
    }
    if (area.height > rows - area.row) {
        area.height = rows - area.row;
    }
    if (area.width > cols - area.col) {
        area.width = cols - area.col;
    }
    if (area.height < 3U || area.width < 6U) {
        return ESP_ERR_INVALID_ARG;
    }

    size_t width = area.width > 6U ? area.width - 4U : area.width;
    if (width > 64U) {
        width = 64U;
    }
    if (width < 24U && area.width >= 24U) {
        width = 24U;
    }
    if (width > area.width) {
        width = area.width;
    }
    const size_t inner_width = width > 4U ? width - 4U : 1U;
    size_t text_rows = tui_wrapped_line_count(text, inner_width);
    size_t height = text_rows + 2U;
    if (height > area.height) {
        height = area.height;
        text_rows = height > 2U ? height - 2U : 0U;
    }
    solar_os_tui_rect_t box = {
        .row = area.row + (area.height - height) / 2U,
        .col = area.col + (area.width - width) / 2U,
        .height = height,
        .width = width,
    };
    (void)solar_os_tui_fill(tui, box.row, box.col, box.height, box.width, ' ',
                            SOLAR_OS_TUI_ATTR_NORMAL);
    (void)solar_os_tui_box(tui, box.row, box.col, box.height, box.width,
                           SOLAR_OS_TUI_ATTR_NORMAL);
    if (box.width > 4U) {
        char heading[SOLAR_OS_TERMINAL_MAX_COLS + 1U];
        size_t heading_len = strlen(title);
        const size_t heading_width = box.width - 4U;
        if (heading_len > heading_width) {
            heading_len = heading_width;
        }
        memcpy(heading, title, heading_len);
        heading[heading_len] = '\0';
        (void)solar_os_tui_addstr(tui, box.row, box.col + 2U, heading,
                                  SOLAR_OS_TUI_ATTR_BOLD);
    }
    if (text_rows > 0U && box.width > 4U) {
        tui_draw_wrapped_text(tui, box.row + 1U, box.col + 2U, text_rows,
                              box.width - 4U, text);
    }
    if (popup != NULL) {
        *popup = box;
    }
    return ESP_OK;
}

esp_err_t solar_os_tui_progress_bar(solar_os_tui_t *tui,
                                    size_t row,
                                    size_t col,
                                    size_t width,
                                    const char *label,
                                    uint64_t value,
                                    uint64_t total,
                                    bool total_known)
{
    if (!tui_valid(tui) || label == NULL || width == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    const size_t rows = tui_rows(tui);
    const size_t cols = tui_cols(tui);
    if (row >= rows || col >= cols) {
        return ESP_ERR_INVALID_ARG;
    }
    if (col + width > cols) {
        width = cols - col;
    }
    (void)solar_os_tui_fill(tui, row, col, 1U, width, ' ',
                            SOLAR_OS_TUI_ATTR_NORMAL);
    if (width < 8U) {
        char clipped[8];
        size_t label_len = strlen(label);
        if (label_len > width) {
            label_len = width;
        }
        memcpy(clipped, label, label_len);
        clipped[label_len] = '\0';
        return solar_os_tui_addstr(tui, row, col, clipped,
                                   SOLAR_OS_TUI_ATTR_BOLD);
    }

    uint8_t percent = 0U;
    if (total_known) {
        percent = total > 0U ?
            (uint8_t)((value >= total ? 100U : (value * 100U) / total)) : 100U;
    }
    const size_t suffix_width = total_known ? 5U : 4U;
    size_t label_width = strlen(label);
    const size_t max_label = width / 3U;
    if (label_width > max_label) {
        label_width = max_label;
    }
    size_t bar_width = width - label_width - suffix_width;
    if (label_width > 0U) {
        bar_width--;
    }
    if (bar_width < 3U) {
        label_width = 0U;
        bar_width = width - suffix_width;
    }
    if (label_width > 0U) {
        char clipped[SOLAR_OS_TERMINAL_MAX_COLS + 1U];
        memcpy(clipped, label, label_width);
        clipped[label_width] = '\0';
        (void)solar_os_tui_addstr(tui, row, col, clipped,
                                  SOLAR_OS_TUI_ATTR_BOLD);
    }
    const size_t bar_col = col + label_width + (label_width > 0U ? 1U : 0U);
    (void)solar_os_tui_putch(tui, row, bar_col, '[', SOLAR_OS_TUI_ATTR_NORMAL);
    const size_t cells = bar_width > 2U ? bar_width - 2U : 0U;
    const size_t filled = total_known ? (percent * cells) / 100U : 0U;
    for (size_t i = 0U; i < cells; i++) {
        (void)solar_os_tui_putch(tui, row, bar_col + 1U + i,
                                 i < filled ? '#' : '-',
                                 i < filled ? SOLAR_OS_TUI_ATTR_INVERSE :
                                              SOLAR_OS_TUI_ATTR_NORMAL);
    }
    (void)solar_os_tui_putch(tui, row, bar_col + bar_width - 1U, ']',
                             SOLAR_OS_TUI_ATTR_NORMAL);
    char suffix[8];
    if (total_known) {
        snprintf(suffix, sizeof(suffix), " %3u%%", (unsigned)percent);
    } else {
        strlcpy(suffix, " ...", sizeof(suffix));
    }
    return solar_os_tui_addstr(tui, row, bar_col + bar_width, suffix,
                               SOLAR_OS_TUI_ATTR_NORMAL);
}
