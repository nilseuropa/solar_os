#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "esp_err.h"
#include "solar_os_keys.h"
#include "solar_os_tui.h"

/* A scrollable form with an optional in-place editor on the selected row.
 * Draw surrounding titles/help/status first, then the form and refresh. The
 * widget draws the active editor last and owns cursor placement/visibility.
 * A NULL edit_state selects browse mode. Row callbacks must not draw. */

esp_err_t solar_os_tui_draw_form(solar_os_tui_t *tui, const solar_os_tui_form_t *form);

esp_err_t solar_os_tui_screen_begin(solar_os_tui_t *tui, solar_os_context_t *ctx);
esp_err_t solar_os_tui_screen_begin_minimum(solar_os_tui_t *tui, solar_os_context_t *ctx,
                                           uint16_t cols, uint16_t rows);
bool solar_os_tui_prefer_text(solar_os_context_t *ctx);
bool solar_os_tui_screen_should_fullscreen(size_t rows);
bool solar_os_tui_screen_fullscreen(const solar_os_tui_t *tui);
size_t solar_os_tui_screen_bottom_rows(const solar_os_tui_t *tui,
                                       size_t normal_rows);
size_t solar_os_tui_screen_content_rows(const solar_os_tui_t *tui,
                                        size_t top_rows,
                                        size_t normal_bottom_rows);
size_t solar_os_tui_screen_content_end(const solar_os_tui_t *tui,
                                       size_t normal_bottom_rows);
solar_os_tui_screen_key_action_t solar_os_tui_screen_key(solar_os_tui_t *tui,
                                                         uint8_t key);
bool solar_os_tui_screen_layout(const solar_os_tui_t *tui,
                                size_t tab_rows,
                                size_t status_rows,
                                size_t input_rows,
                                solar_os_tui_screen_layout_t *layout);
bool solar_os_tui_layout_compute(size_t rows,
                                 size_t cols,
                                 size_t tab_rows,
                                 size_t status_rows,
                                 size_t input_rows,
                                 solar_os_tui_screen_layout_t *layout);
bool solar_os_tui_layout_compute_fullscreen(size_t rows,
                                            size_t cols,
                                            size_t tab_rows,
                                            size_t input_rows,
                                            solar_os_tui_screen_layout_t *layout);
esp_err_t solar_os_tui_write_cell(solar_os_tui_t *tui,
                                  size_t row,
                                  size_t col,
                                  size_t width,
                                  const char *text,
                                  uint8_t attr);
esp_err_t solar_os_tui_write_cell_span(solar_os_tui_t *tui, size_t row, size_t col,
                                      size_t width, const char *text, size_t length, uint8_t attr);

/* A visual line excludes the hard newline, if any. next starts the next row. */
size_t solar_os_tui_text_line(const solar_os_tui_t *tui, const char *text, size_t length,
                             size_t start, size_t width, size_t *end);
size_t solar_os_tui_text_columns(const solar_os_tui_t *tui, const char *text,
                                size_t start, size_t end);
size_t solar_os_tui_text_offset_at_column(const solar_os_tui_t *tui, const char *text,
                                        size_t start, size_t end, size_t column);
esp_err_t solar_os_tui_draw_title(solar_os_tui_t *tui,
                                  const char *title,
                                  const char *detail);
esp_err_t solar_os_tui_draw_help(solar_os_tui_t *tui, const char *text);
esp_err_t solar_os_tui_draw_footer(solar_os_tui_t *tui,
                                   const char *status,
                                   const char *help);
esp_err_t solar_os_tui_draw_progress_popup(solar_os_tui_t *tui,
                                           const char *stage,
                                           const char *item,
                                           const char *hint,
                                           uint64_t value,
                                           uint64_t total,
                                           bool total_known);
esp_err_t solar_os_tui_draw_tab(solar_os_tui_t *tui,
                                size_t row,
                                size_t col,
                                size_t width,
                                const char *text,
                                bool selected);
esp_err_t solar_os_tui_draw_too_small(solar_os_tui_t *tui, const char *name);

void solar_os_tui_viewport_reconcile(solar_os_tui_viewport_t *viewport,
                                     size_t item_count,
                                     size_t visible_rows);
bool solar_os_tui_viewport_key(solar_os_tui_viewport_t *viewport,
                               uint8_t key,
                               size_t item_count,
                               size_t visible_rows,
                               bool wrap);

solar_os_tui_input_action_t solar_os_tui_input_key(
    char *text,
    size_t capacity,
    solar_os_tui_input_state_t *state,
    uint32_t key,
    size_t visible_cells);
solar_os_tui_input_action_t solar_os_tui_input_text(char *text, size_t capacity,
    solar_os_tui_input_state_t *state, const char *input, size_t length, size_t visible_cells);

/* Preserve single-key shortcuts on local keyboards that emit printable text. */
static inline bool solar_os_tui_event_key(const solar_os_event_t *event, uint8_t *key)
{
    if (event->type == SOLAR_OS_EVENT_CHAR) {
        *key = (uint8_t)event->data.ch;
        return true;
    }
    if (event->type == SOLAR_OS_EVENT_TEXT) {
        const uint8_t first = (uint8_t)event->data.text[0];
        if (first >= 0x20U && first < 0x7fU && event->data.text[1] == '\0') {
            *key = first;
            return true;
        }
    }
    *key = 0;
    return false;
}

/* Apps requesting both event types handle the layout's printable key as TEXT. */
static inline bool solar_os_tui_key_defers_text(const solar_os_input_key_event_t *key)
{
    const uint8_t ch = key->key;
    if (key->modifiers & SOLAR_OS_INPUT_MOD_LEFT_ALT) return false;
    if ((key->modifiers & SOLAR_OS_INPUT_MOD_CTRL) &&
        ((ch >= 'a' && ch <= 'z') || (ch >= '@' && ch <= '_') || ch == '?')) return false;
    return (ch >= 0x20U && ch < 0x7fU) || ch >= 0xc0U;
}

static inline solar_os_tui_input_action_t solar_os_tui_input_event(
    char *text, size_t capacity, solar_os_tui_input_state_t *state,
    const solar_os_event_t *event)
{
    if (event->type == SOLAR_OS_EVENT_TEXT) {
        const char *end = memchr(event->data.text, 0, sizeof(event->data.text));
        if (!end) return SOLAR_OS_TUI_INPUT_NONE;
        return solar_os_tui_input_text(text, capacity, state, event->data.text,
                                       (size_t)(end - event->data.text), SIZE_MAX);
    }
    if (event->type == SOLAR_OS_EVENT_CHAR || event->type == SOLAR_OS_EVENT_KEY) {
        uint8_t key = event->type == SOLAR_OS_EVENT_CHAR ?
            (uint8_t)event->data.ch : event->data.key.key;
        if (key == SOLAR_OS_KEY_CTRL_HOME) key = SOLAR_OS_KEY_HOME;
        if (key == SOLAR_OS_KEY_CTRL_END) key = SOLAR_OS_KEY_END;
        return solar_os_tui_input_key(text, capacity, state, key, SIZE_MAX);
    }
    return SOLAR_OS_TUI_INPUT_NONE;
}

static inline bool solar_os_tui_input_tail_event(char *text, size_t capacity,
                                               const solar_os_event_t *event)
{
    const char *end = memchr(text, 0, capacity);
    if (!end) return false;
    solar_os_tui_input_state_t state = {.cursor = (size_t)(end - text)};
    return solar_os_tui_input_event(text, capacity, &state, event) == SOLAR_OS_TUI_INPUT_CHANGED;
}

/* Edit a prompt on a scrolling terminal without taking over its screen. */
void solar_os_tui_edit_prompt(solar_os_shell_io_t *io, size_t row, size_t col,
                              char *text, size_t capacity, solar_os_tui_input_state_t *state,
                              const solar_os_event_t *event);
void solar_os_tui_edit_password(solar_os_shell_io_t *io, char *text, size_t capacity,
                                const solar_os_event_t *event);
esp_err_t solar_os_tui_draw_input(solar_os_tui_t *tui,
                                  size_t row,
                                  size_t col,
                                  size_t width,
                                  const char *label,
                                  const char *text,
                                  solar_os_tui_input_state_t *state,
                                  uint8_t attr);
esp_err_t solar_os_tui_draw_input_ex(solar_os_tui_t *tui,
                                     size_t row,
                                     size_t col,
                                     size_t width,
                                     const char *label,
                                     const char *text,
                                     solar_os_tui_input_state_t *state,
                                     uint8_t attr,
                                     bool masked);
