#include "solar_os_tui_widgets.h"
#include "solar_os_native_client_ui.h"

#include <stdio.h>
#include <string.h>

#include "solar_os_keys.h"
#include "solar_os_gfx.h"
#include "solar_os_terminal.h"
#include "solar_os_tui_cells.h"
#include "solar_os_utf8.h"

#define SOLAR_OS_TUI_AUTO_FULLSCREEN_MAX_ROWS 10U

typedef struct {
    uint32_t first;
    uint32_t last;
} tui_unicode_range_t;

#include "solar_os_tui_cell_width.inc"

static bool tui_codepoint_in_ranges(uint32_t codepoint, const tui_unicode_range_t *ranges, size_t count)
{
    size_t low = 0;
    while (low < count) {
        const size_t middle = low + (count - low) / 2U;
        if (codepoint < ranges[middle].first) count = middle;
        else if (codepoint > ranges[middle].last) low = middle + 1U;
        else return true;
    }
    return false;
}

unsigned solar_os_tui_unicode_cell_width(uint32_t codepoint)
{
    if (codepoint < 0x300U) return 1;
    if (tui_codepoint_in_ranges(codepoint, tui_nonspacing_ranges,
            sizeof(tui_nonspacing_ranges) / sizeof(tui_nonspacing_ranges[0]))) return 0;
    return codepoint >= 0x1100U &&
        tui_codepoint_in_ranges(codepoint, tui_wide_ranges,
            sizeof(tui_wide_ranges) / sizeof(tui_wide_ranges[0])) ? 2 : 1;
}

static size_t tui_text_cells(const char *text, bool unicode_cells, size_t limit)
{
    size_t cells = 0;
    while (*text) {
        uint32_t codepoint;
        text += solar_os_ui_utf8_decode(text, &codepoint);
        const unsigned width = unicode_cells ? solar_os_tui_unicode_cell_width(codepoint) : 1;
        if (width > limit - cells) break;
        cells += width;
    }
    return cells;
}

bool solar_os_tui_prefer_text(solar_os_context_t *ctx)
{
    const solar_os_gfx_t *gfx = solar_os_context_gfx(ctx);
    return gfx != NULL && (solar_os_gfx_width(gfx) <= 128U || solar_os_gfx_height(gfx) <= 48U);
}

static esp_err_t tui_screen_set_fullscreen(solar_os_tui_t *tui, bool fullscreen)
{
    if (tui == NULL || !tui->screen_active) return ESP_ERR_INVALID_STATE;
    if (tui->fullscreen == fullscreen) return ESP_OK;

    if (tui->terminal != NULL) {
        const esp_err_t err = solar_os_terminal_set_status_bar_visible_transient(
            tui->terminal, fullscreen ? false : tui->saved_status_bar_visible);
        if (err != ESP_OK) return err;
        tui->status_bar_overridden = fullscreen;
    }
    tui->fullscreen = fullscreen;

    if (tui->diff_enabled) {
        (void)solar_os_tui_enable_diff(tui, false);
        (void)solar_os_tui_enable_diff(tui, true);
    }
    return ESP_OK;
}

esp_err_t solar_os_tui_screen_begin(solar_os_tui_t *tui, solar_os_context_t *ctx)
{
    return solar_os_tui_screen_begin_minimum(tui, ctx, 32U, 9U);
}

esp_err_t solar_os_tui_screen_begin_minimum(solar_os_tui_t *tui, solar_os_context_t *ctx,
                                           uint16_t cols, uint16_t rows)
{
    esp_err_t err = solar_os_tui_begin(tui, ctx);
    if (err != ESP_OK) return err;
    tui->screen_active = true;
    tui->saved_status_bar_visible = tui->terminal != NULL &&
        solar_os_terminal_status_bar_visible(tui->terminal);
    const bool compact = solar_os_tui_screen_should_fullscreen(
        solar_os_tui_rows(tui));
    if (compact) {
        err = tui_screen_set_fullscreen(tui, true);
    }
    if (err == ESP_OK && tui->terminal != NULL) {
        tui->minimum_cols = cols;
        tui->minimum_rows = rows;
    }
    if (err == ESP_OK) {
        err = solar_os_tui_enable_diff(tui, true);
    }
    if (err == ESP_OK) {
        solar_os_tui_attach_session(tui);
    } else {
        solar_os_tui_end(tui);
    }
    return err;
}

bool solar_os_tui_screen_should_fullscreen(size_t rows)
{
    return rows > 0U && rows <= SOLAR_OS_TUI_AUTO_FULLSCREEN_MAX_ROWS;
}

bool solar_os_tui_screen_fullscreen(const solar_os_tui_t *tui)
{
    return tui != NULL && tui->screen_active && tui->fullscreen;
}

size_t solar_os_tui_screen_bottom_rows(const solar_os_tui_t *tui,
                                       size_t normal_rows)
{
    return solar_os_tui_screen_fullscreen(tui) ? 0U : normal_rows;
}

size_t solar_os_tui_screen_content_rows(const solar_os_tui_t *tui,
                                        size_t top_rows,
                                        size_t normal_bottom_rows)
{
    const size_t rows = solar_os_tui_rows(tui);
    const size_t bottom_rows = solar_os_tui_screen_bottom_rows(
        tui, normal_bottom_rows);
    const size_t reserved = top_rows + bottom_rows;
    return rows > reserved ? rows - reserved : 0U;
}

size_t solar_os_tui_screen_content_end(const solar_os_tui_t *tui,
                                       size_t normal_bottom_rows)
{
    const size_t rows = solar_os_tui_rows(tui);
    const size_t bottom_rows = solar_os_tui_screen_bottom_rows(
        tui, normal_bottom_rows);
    return rows > bottom_rows ? rows - bottom_rows : 0U;
}

solar_os_tui_screen_key_action_t solar_os_tui_screen_key(solar_os_tui_t *tui,
                                                         uint8_t key)
{
    if (tui == NULL || !tui->screen_active) return SOLAR_OS_TUI_SCREEN_KEY_NONE;
    if (key == SOLAR_OS_KEY_ALT_PREFIX) {
        tui->alt_prefix_pending = true;
        return SOLAR_OS_TUI_SCREEN_KEY_CONSUMED;
    }
    if (solar_os_tui_has_viewport(tui)) {
        if (tui->alt_prefix_pending && (key == 'v' || key == 'V')) {
            tui->alt_prefix_pending = false;
            tui->view_navigation = !tui->view_navigation;
            solar_os_tui_pan(tui, 0, 0);
            return SOLAR_OS_TUI_SCREEN_KEY_CONSUMED;
        }
        if (tui->view_navigation && key != SOLAR_OS_KEY_APP_EXIT) {
            tui->alt_prefix_pending = false;
            const int rows = (key == SOLAR_OS_KEY_DOWN) - (key == SOLAR_OS_KEY_UP);
            const int cols = (key == SOLAR_OS_KEY_RIGHT) - (key == SOLAR_OS_KEY_LEFT);
            if (key == SOLAR_OS_KEY_ESCAPE) tui->view_navigation = false;
            solar_os_tui_pan(tui, rows, cols);
            return SOLAR_OS_TUI_SCREEN_KEY_CONSUMED;
        }
    }
    if (!tui->alt_prefix_pending) return SOLAR_OS_TUI_SCREEN_KEY_NONE;

    tui->alt_prefix_pending = false;
    if (key != SOLAR_OS_KEY_ENTER && key != '\r') {
        return SOLAR_OS_TUI_SCREEN_KEY_PASSTHROUGH;
    }
    return tui_screen_set_fullscreen(tui, !tui->fullscreen) == ESP_OK ?
        SOLAR_OS_TUI_SCREEN_KEY_TOGGLED : SOLAR_OS_TUI_SCREEN_KEY_CONSUMED;
}

bool solar_os_tui_screen_layout(const solar_os_tui_t *tui,
                                size_t tab_rows,
                                size_t status_rows,
                                size_t input_rows,
                                solar_os_tui_screen_layout_t *layout)
{
    if (tui == NULL || layout == NULL) return false;
    if (solar_os_tui_screen_fullscreen(tui)) {
        return solar_os_tui_layout_compute_fullscreen(solar_os_tui_rows(tui),
                                                      solar_os_tui_cols(tui),
                                                      tab_rows, input_rows, layout);
    }
    return solar_os_tui_layout_compute(solar_os_tui_rows(tui),
                                       solar_os_tui_cols(tui),
                                       tab_rows, status_rows, input_rows, layout);
}

bool solar_os_tui_layout_compute_fullscreen(size_t rows,
                                            size_t cols,
                                            size_t tab_rows,
                                            size_t input_rows,
                                            solar_os_tui_screen_layout_t *layout)
{
    if (layout == NULL) return false;
    const size_t fixed = 1U + tab_rows + input_rows;
    memset(layout, 0, sizeof(*layout));
    if (cols == 0U || rows <= fixed) return false;

    layout->title = (solar_os_tui_rect_t){.row = 0, .col = 0, .height = 1, .width = cols};
    layout->tabs = (solar_os_tui_rect_t){.row = 1, .col = 0, .height = tab_rows, .width = cols};
    layout->help = (solar_os_tui_rect_t){.row = rows, .col = 0, .height = 0, .width = cols};
    layout->input = (solar_os_tui_rect_t){.row = rows - input_rows,
                                         .col = 0, .height = input_rows, .width = cols};
    layout->status = (solar_os_tui_rect_t){.row = layout->input.row,
                                          .col = 0, .height = 0, .width = cols};
    const size_t body_row = 1U + tab_rows;
    layout->body = (solar_os_tui_rect_t){.row = body_row, .col = 0,
                                        .height = layout->input.row - body_row,
                                        .width = cols};
    return layout->body.height > 0U;
}

bool solar_os_tui_layout_compute(size_t rows,
                                 size_t cols,
                                 size_t tab_rows,
                                 size_t status_rows,
                                 size_t input_rows,
                                 solar_os_tui_screen_layout_t *layout)
{
    if (layout == NULL) return false;
    const size_t fixed = 2U + tab_rows + status_rows + input_rows;
    memset(layout, 0, sizeof(*layout));
    if (cols == 0 || rows <= fixed) return false;

    layout->title = (solar_os_tui_rect_t){.row = 0, .col = 0, .height = 1, .width = cols};
    layout->tabs = (solar_os_tui_rect_t){.row = 1, .col = 0, .height = tab_rows, .width = cols};
    layout->help = (solar_os_tui_rect_t){.row = rows - 1U, .col = 0, .height = 1, .width = cols};
    layout->input = (solar_os_tui_rect_t){.row = layout->help.row - input_rows,
                                         .col = 0, .height = input_rows, .width = cols};
    layout->status = (solar_os_tui_rect_t){.row = layout->input.row - status_rows,
                                          .col = 0, .height = status_rows, .width = cols};
    const size_t body_row = 1U + tab_rows;
    layout->body = (solar_os_tui_rect_t){.row = body_row, .col = 0,
                                        .height = layout->status.row - body_row,
                                        .width = cols};
    return layout->body.height > 0;
}

esp_err_t solar_os_tui_write_cell(solar_os_tui_t *tui,
                                  size_t row,
                                  size_t col,
                                  size_t width,
                                  const char *text,
                                  uint8_t attr)
{
    return solar_os_tui_write_cell_span(tui, row, col, width, text, text ? strlen(text) : 0, attr);
}

esp_err_t solar_os_tui_write_cell_span(solar_os_tui_t *tui, size_t row, size_t col,
                                      size_t width, const char *text, size_t length, uint8_t attr)
{
    if (tui == NULL || text == NULL || width == 0 ||
        row >= solar_os_tui_rows(tui) || col >= solar_os_tui_cols(tui)) {
        return ESP_ERR_INVALID_ARG;
    }
    const size_t available = solar_os_tui_cols(tui) - col;
    if (width > available) width = available;
    esp_err_t err = solar_os_tui_fill(tui, row, col, 1, width, ' ', attr);
    if (err != ESP_OK) return err;

    const bool unicode_cells = solar_os_tui_uses_unicode_cells(tui);
    size_t cell = 0;
    size_t offset = 0;
    while (offset < length && text[offset]) {
        uint32_t codepoint = 0;
        offset += solar_os_ui_utf8_decode_n(text + offset, length - offset, &codepoint);
        const unsigned span = unicode_cells ? solar_os_tui_unicode_cell_width(codepoint) : 1;
        if (span > width - cell) break;
        /* A leading mark must not attach to text outside this field. */
        if (span == 0 && cell == 0) continue;
        err = solar_os_tui_putch(tui, row, col + cell, codepoint, attr);
        if (err != ESP_OK) return err;
        cell += span;
    }
    return ESP_OK;
}

static size_t tui_span_columns(const char *text, size_t start, size_t end, bool unicode_cells)
{
    size_t columns = 0;
    while (start < end && text[start]) {
        uint32_t codepoint;
        start += solar_os_ui_utf8_decode_n(text + start, end - start, &codepoint);
        columns += unicode_cells ? solar_os_tui_unicode_cell_width(codepoint) : 1U;
    }
    return columns;
}

size_t solar_os_tui_text_columns(const solar_os_tui_t *tui, const char *text,
                                size_t start, size_t end)
{
    return tui_span_columns(text, start, end, solar_os_tui_uses_unicode_cells(tui));
}

size_t solar_os_tui_text_line(const solar_os_tui_t *tui, const char *text, size_t length,
                             size_t start, size_t width, size_t *end)
{
    const bool unicode_cells = solar_os_tui_uses_unicode_cells(tui);
    size_t offset = start;
    size_t columns = 0;
    while (offset < length) {
        if (text[offset] == '\n' || text[offset] == '\r') {
            *end = offset;
            const bool crlf = text[offset] == '\r' && offset + 1U < length && text[offset + 1U] == '\n';
            return offset + (crlf ? 2U : 1U);
        }
        const size_t next = solar_os_utf8_grapheme_next(text, length, offset);
        const size_t span = tui_span_columns(text, offset, next, unicode_cells);
        if (span > width - columns) {
            /* A cluster wider than the viewport must still advance a row. */
            if (offset == start) offset = next;
            break;
        }
        columns += span;
        offset = next;
    }
    *end = offset;
    return offset;
}

size_t solar_os_tui_text_offset_at_column(const solar_os_tui_t *tui, const char *text,
                                        size_t start, size_t end, size_t column)
{
    const bool unicode_cells = solar_os_tui_uses_unicode_cells(tui);
    while (start < end) {
        const size_t next = solar_os_utf8_grapheme_next(text, end, start);
        const size_t span = tui_span_columns(text, start, next, unicode_cells);
        if (span > column) break;
        column -= span;
        start = next;
    }
    return start;
}

esp_err_t solar_os_tui_draw_title(solar_os_tui_t *tui,
                                  const char *title,
                                  const char *detail)
{
    if (tui == NULL || title == NULL) return ESP_ERR_INVALID_ARG;
    const size_t cols = solar_os_tui_cols(tui);
    esp_err_t err = solar_os_tui_write_cell(tui, 0, 0, cols, title,
        SOLAR_OS_TUI_ATTR_INVERSE | SOLAR_OS_TUI_ATTR_BOLD);
    if (err != ESP_OK || detail == NULL || detail[0] == '\0') return err;
    const size_t detail_width = tui_text_cells(detail, solar_os_tui_uses_unicode_cells(tui), cols);
    if (detail_width == 0) return ESP_OK;
    return solar_os_tui_write_cell(tui, 0, cols - detail_width, detail_width, detail,
                                   SOLAR_OS_TUI_ATTR_INVERSE);
}

esp_err_t solar_os_tui_draw_help(solar_os_tui_t *tui, const char *text)
{
    if (tui == NULL || text == NULL || solar_os_tui_rows(tui) == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (solar_os_tui_screen_fullscreen(tui)) return ESP_OK;
    return solar_os_tui_write_cell(tui, solar_os_tui_rows(tui) - 1U, 0,
                                   solar_os_tui_cols(tui), text,
                                   SOLAR_OS_TUI_ATTR_INVERSE);
}

esp_err_t solar_os_tui_draw_footer(solar_os_tui_t *tui,
                                   const char *status,
                                   const char *help)
{
    if (tui == NULL || solar_os_tui_rows(tui) == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    if (solar_os_tui_screen_fullscreen(tui)) {
        if (status == NULL || status[0] == '\0') return ESP_OK;
        return solar_os_tui_write_cell(tui, solar_os_tui_rows(tui) - 1U, 0U,
                                       solar_os_tui_cols(tui), status,
                                       SOLAR_OS_TUI_ATTR_INVERSE);
    }
    const char *text = status != NULL && status[0] != '\0' ? status : help;
    return text != NULL ? solar_os_tui_draw_help(tui, text) : ESP_OK;
}

esp_err_t solar_os_tui_draw_progress_popup(solar_os_tui_t *tui,
                                           const char *stage,
                                           const char *item,
                                           const char *hint,
                                           uint64_t value,
                                           uint64_t total,
                                           bool total_known)
{
    if (tui == NULL || stage == NULL) return ESP_ERR_INVALID_ARG;
    const solar_os_tui_rect_t bounds = {
        .row = 1U,
        .height = solar_os_tui_screen_content_rows(tui, 1U, 1U),
        .width = solar_os_tui_cols(tui),
    };
    if (bounds.height < 3U || bounds.width < 6U) {
        return solar_os_tui_draw_title(tui, stage, NULL);
    }
    char message[128];
    const bool show_hint = hint != NULL && bounds.height > 4U;
    snprintf(message, sizeof(message), "%s%s%s%s%s\n ", stage,
             item ? ": " : "", item ? item : "",
             show_hint ? "\n" : "", show_hint ? hint : "");
    solar_os_tui_rect_t popup;
    const esp_err_t err = solar_os_tui_text_popup(tui, &bounds, "Working", message, &popup);
    if (err != ESP_OK || popup.height <= 3U || popup.width <= 4U) {
        return err;
    }
    return solar_os_tui_progress_bar(tui, popup.row + popup.height - 2U,
                                     popup.col + 2U, popup.width - 4U,
                                     stage, value, total, total_known);
}

esp_err_t solar_os_tui_draw_tab(solar_os_tui_t *tui,
                                size_t row,
                                size_t col,
                                size_t width,
                                const char *text,
                                bool selected)
{
    return solar_os_tui_write_cell(tui, row, col, width, text,
        selected ? (SOLAR_OS_TUI_ATTR_INVERSE | SOLAR_OS_TUI_ATTR_BOLD)
                 : SOLAR_OS_TUI_ATTR_BOLD);
}

esp_err_t solar_os_tui_draw_too_small(solar_os_tui_t *tui, const char *name)
{
    char message[64];
    snprintf(message, sizeof(message), "%s: terminal too small",
             name != NULL && name[0] != '\0' ? name : "tui");
    solar_os_tui_clear(tui);
    return solar_os_tui_write_cell(tui, 0, 0, solar_os_tui_cols(tui), message,
                                   SOLAR_OS_TUI_ATTR_BOLD);
}

void solar_os_tui_viewport_reconcile(solar_os_tui_viewport_t *viewport,
                                     size_t item_count,
                                     size_t visible_rows)
{
    solar_os_ui_viewport_reconcile(viewport, item_count, visible_rows);
}

bool solar_os_tui_viewport_key(solar_os_tui_viewport_t *viewport,
                               uint8_t key,
                               size_t item_count,
                               size_t visible_rows,
                               bool wrap)
{
    return solar_os_ui_viewport_key(viewport, key, item_count, visible_rows, wrap);
}

solar_os_tui_input_action_t solar_os_tui_input_key(char *text, size_t capacity,
    solar_os_tui_input_state_t *state, uint32_t key, size_t visible_cells)
{
    const solar_os_tui_input_action_t action = solar_os_ui_input_key_with_boundaries(
        text, capacity, state, key, visible_cells,
        solar_os_utf8_grapheme_previous, solar_os_utf8_grapheme_next);
    if (action == SOLAR_OS_TUI_INPUT_CHANGED && state->cursor > 0) {
        const size_t previous = solar_os_utf8_grapheme_previous(text, state->cursor);
        state->cursor = solar_os_utf8_grapheme_next(text, strlen(text), previous);
        solar_os_ui_input_reconcile(text, state, visible_cells);
    }
    return action;
}

solar_os_tui_input_action_t solar_os_tui_input_text(char *text, size_t capacity,
    solar_os_tui_input_state_t *state, const char *input, size_t length, size_t visible_cells)
{
    const solar_os_tui_input_action_t action =
        solar_os_ui_input_text(text, capacity, state, input, length, visible_cells);
    if (action == SOLAR_OS_TUI_INPUT_CHANGED && state->cursor > 0) {
        const size_t previous = solar_os_utf8_grapheme_previous(text, state->cursor);
        state->cursor = solar_os_utf8_grapheme_next(text, strlen(text), previous);
        solar_os_ui_input_reconcile(text, state, visible_cells);
    }
    return action;
}

esp_err_t solar_os_tui_draw_input(solar_os_tui_t *tui,
                                  size_t row,
                                  size_t col,
                                  size_t width,
                                  const char *label,
                                  const char *text,
                                  solar_os_tui_input_state_t *state,
                                  uint8_t attr)
{
    return solar_os_tui_draw_input_ex(tui,
                                      row,
                                      col,
                                      width,
                                      label,
                                      text,
                                      state,
                                      attr,
                                      false);
}

static size_t tui_input_scroll(const char *text, solar_os_tui_input_state_t *state,
                               size_t text_cells, bool unicode_cells)
{
    const size_t length = strlen(text);
    if (state->cursor > length) state->cursor = length;
    unsigned reserve = 1;
    if (unicode_cells && state->cursor < length) {
        uint32_t codepoint = 0;
        solar_os_ui_utf8_decode(text + state->cursor, &codepoint);
        if (text_cells >= 2 && solar_os_tui_unicode_cell_width(codepoint) == 2) reserve = 2;
    }
    size_t view = state->cursor;
    size_t cells = 0;
    while (view) {
        const size_t previous = solar_os_utf8_grapheme_previous(text, view);
        const size_t span = tui_span_columns(text, previous, view, unicode_cells);
        if (span > text_cells - reserve - cells) break;
        cells += span;
        view = previous;
    }
    state->view = view;
    return cells;
}

void solar_os_tui_edit_prompt(solar_os_shell_io_t *io, size_t row, size_t col,
                              char *text, size_t capacity, solar_os_tui_input_state_t *state,
                              const solar_os_event_t *event)
{
    const bool redraw = solar_os_shell_io_is_cursor_addressable(io);
    const bool unicode_cells = solar_os_tui_io_uses_unicode_cells(io);
    const size_t length = strlen(text);
    const size_t old_cursor = state->cursor;
    size_t erase = 0;
    if (!redraw) {
        state->cursor = length;
        if (event->type == SOLAR_OS_EVENT_CHAR) {
            const uint8_t key = (uint8_t)event->data.ch;
            if (key == '\b' || key == 0x7fU) {
                const size_t previous = solar_os_utf8_grapheme_previous(text, length);
                erase = tui_span_columns(text, previous, length, unicode_cells);
            } else if (key < 0x20U || key >= 0x7fU) {
                return;
            }
        }
    }

    const solar_os_tui_input_action_t action =
        solar_os_tui_input_event(text, capacity, state, event);
    if (action != SOLAR_OS_TUI_INPUT_CHANGED && state->cursor == old_cursor) return;
    if (!redraw) {
        if (action == SOLAR_OS_TUI_INPUT_CHANGED && state->cursor < length) {
            while (erase-- > 0) solar_os_shell_io_write(io, "\b \b");
        } else if (action == SOLAR_OS_TUI_INPUT_CHANGED) {
            solar_os_shell_io_write(io, text + length);
        }
    } else {
        const size_t cols = solar_os_shell_io_cols(io);
        const size_t width = cols > col ? cols - col : 1U;
        const size_t cursor_col = tui_input_scroll(text, state, width, unicode_cells);
        const size_t new_length = strlen(text);
        size_t end = state->view;
        size_t used = 0;
        while (end < new_length) {
            const size_t next = solar_os_utf8_grapheme_next(text, new_length, end);
            const size_t cells = tui_span_columns(text, end, next, unicode_cells);
            if (cells > width - used) break;
            used += cells;
            end = next;
        }
        const char *visible = text + state->view;
        const size_t visible_length = end - state->view;
        if (solar_os_shell_io_redraw_line(io, row, col, visible, visible_length, cursor_col) ==
            ESP_ERR_INVALID_SIZE) {
            solar_os_shell_io_clear_line_from(io, row, col);
            solar_os_shell_io_write_len(io, visible, visible_length);
            solar_os_shell_io_set_cursor(io, row, col + cursor_col);
        }
    }
    solar_os_shell_io_flush(io);
}

static size_t tui_grapheme_count(const char *text)
{
    const size_t length = strlen(text);
    size_t count = 0;
    for (size_t offset = 0; offset < length; count++) {
        offset = solar_os_utf8_grapheme_next(text, length, offset);
    }
    return count;
}

void solar_os_tui_edit_password(solar_os_shell_io_t *io, char *text, size_t capacity,
                                const solar_os_event_t *event)
{
    const size_t previous = tui_grapheme_count(text);
    if (!solar_os_tui_input_tail_event(text, capacity, event)) return;
    const size_t current = tui_grapheme_count(text);
    for (size_t i = previous; i < current; i++) solar_os_shell_io_put_char(io, '*');
    for (size_t i = current; i < previous; i++) solar_os_shell_io_write(io, "\b \b");
    solar_os_shell_io_flush(io);
}

esp_err_t solar_os_tui_draw_input_ex(solar_os_tui_t *tui,
                                     size_t row,
                                     size_t col,
                                     size_t width,
                                     const char *label,
                                     const char *text,
                                     solar_os_tui_input_state_t *state,
                                     uint8_t attr,
                                     bool masked)
{
    if (tui == NULL || label == NULL || text == NULL || state == NULL || width == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    const size_t cols = solar_os_tui_cols(tui);
    if (col >= cols) return ESP_ERR_INVALID_ARG;
    if (width > cols - col) width = cols - col;
    const bool unicode_cells = solar_os_tui_uses_unicode_cells(tui);
    const size_t label_cells = tui_text_cells(label, unicode_cells, width - 1U);
    const size_t text_cells = width - label_cells;
    const size_t cursor_cells = tui_input_scroll(text, state, text_cells, unicode_cells && !masked);
    esp_err_t err = solar_os_tui_write_cell(tui, row, col, width, "", attr);
    if (err != ESP_OK) return err;
    if (label_cells > 0) {
        err = solar_os_tui_write_cell(tui, row, col, label_cells, label, attr);
        if (err != ESP_OK) return err;
    }
    const char *display_text = text + state->view;
    if (masked) {
        const size_t count = tui_text_cells(display_text, false, text_cells);
        err = solar_os_tui_fill(tui, row, col + label_cells, 1, count, '*', attr);
    } else {
        err = solar_os_tui_write_cell(tui, row, col + label_cells, text_cells,
                                      display_text, attr);
    }
    if (err != ESP_OK) return err;
    err = solar_os_tui_move(tui, row, col + label_cells + cursor_cells);
    if (err == ESP_OK) err = solar_os_tui_set_cursor_visible(tui, true);
    return err;
}

esp_err_t solar_os_tui_draw_form(solar_os_tui_t *tui, const solar_os_tui_form_t *form)
{
    if (!tui || !form || !form->viewport || (form->count && !form->row) ||
        (form->edit_state && (!form->edit_label || !form->edit_text))) return ESP_ERR_INVALID_ARG;
    const solar_os_tui_rect_t *bounds = &form->bounds;
    size_t rows = solar_os_tui_rows(tui), cols = solar_os_tui_cols(tui);
    if (!bounds->width || !bounds->height || bounds->row >= rows || bounds->col >= cols ||
        bounds->height > rows - bounds->row || bounds->width > cols - bounds->col) return ESP_ERR_INVALID_ARG;
    solar_os_tui_viewport_reconcile(form->viewport, form->count, bounds->height);
    esp_err_t error = solar_os_tui_set_cursor_visible(tui, false);
    if (error != ESP_OK) return error;
    char line[SOLAR_OS_TERMINAL_MAX_COLS * 4U + 1U];
    for (size_t row = 0; row < bounds->height; row++) {
        size_t index = form->viewport->top + row;
        line[0] = 0;
        if (index < form->count) {
            form->row(index, line, sizeof(line), form->user);
            line[sizeof(line) - 1U] = 0;
        } else if (!form->count && !row && form->empty_text) snprintf(line, sizeof(line), "%s", form->empty_text);
        error = solar_os_tui_write_cell(tui, bounds->row + row, bounds->col, bounds->width,
            line, index < form->count && index == form->viewport->cursor ?
                SOLAR_OS_TUI_ATTR_INVERSE : SOLAR_OS_TUI_ATTR_NORMAL);
        if (error != ESP_OK) return error;
    }
    if (form->edit_state && form->count) {
        return solar_os_tui_draw_input_ex(tui,
            bounds->row + form->viewport->cursor - form->viewport->top,
            bounds->col, bounds->width, form->edit_label, form->edit_text,
            form->edit_state, SOLAR_OS_TUI_ATTR_INVERSE, form->masked);
    }
    return ESP_OK;
}
