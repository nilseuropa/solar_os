#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "solar_os.h"

#include "solar_os_terminal_types_v1.h"

void solar_os_terminal_clear(solar_os_terminal_t *terminal);
void solar_os_terminal_newline(solar_os_terminal_t *terminal);
/* Zero-based, inclusive scroll margins. Index moves vertically without a CR. */
bool solar_os_terminal_set_scroll_region(solar_os_terminal_t *terminal, size_t top, size_t bottom);
void solar_os_terminal_index(solar_os_terminal_t *terminal, bool reverse);
/* Positive counts scroll up, negative counts scroll down. When from_cursor
 * is true, only the rows from the cursor through the bottom margin move. */
void solar_os_terminal_scroll_lines(solar_os_terminal_t *terminal, int count, bool from_cursor);
void solar_os_terminal_backspace(solar_os_terminal_t *terminal);
void solar_os_terminal_put_printable(solar_os_terminal_t *terminal, char ch);
void solar_os_terminal_put_codepoint(solar_os_terminal_t *terminal, uint32_t codepoint);
void solar_os_terminal_put_char(solar_os_terminal_t *terminal, char ch);
void solar_os_terminal_put_utf8_byte(solar_os_terminal_t *terminal, uint8_t byte);
void solar_os_terminal_write_utf8(solar_os_terminal_t *terminal, const char *text);
void solar_os_terminal_utf8_reset(solar_os_terminal_t *terminal);
void solar_os_terminal_write(solar_os_terminal_t *terminal, const char *text);
void solar_os_terminal_writeln(solar_os_terminal_t *terminal, const char *text);
void solar_os_terminal_printf(solar_os_terminal_t *terminal, const char *fmt, ...);
void solar_os_terminal_set_bold(solar_os_terminal_t *terminal, bool enabled);
bool solar_os_terminal_bold(const solar_os_terminal_t *terminal);
void solar_os_terminal_set_italic(solar_os_terminal_t *terminal, bool enabled);
bool solar_os_terminal_italic(const solar_os_terminal_t *terminal);
void solar_os_terminal_set_underline(solar_os_terminal_t *terminal, bool enabled);
bool solar_os_terminal_underline(const solar_os_terminal_t *terminal);
void solar_os_terminal_set_inverse(solar_os_terminal_t *terminal, bool enabled);
bool solar_os_terminal_inverse(const solar_os_terminal_t *terminal);
void solar_os_terminal_write_bold(solar_os_terminal_t *terminal, const char *text);
void solar_os_terminal_writeln_bold(solar_os_terminal_t *terminal, const char *text);
void solar_os_terminal_printf_bold(solar_os_terminal_t *terminal, const char *fmt, ...);
void solar_os_terminal_set_status_bar(solar_os_terminal_t *terminal,
                                      const solar_os_status_bar_t *status);
void solar_os_terminal_get_status_bar(const solar_os_terminal_t *terminal,
                                      solar_os_status_bar_t *status);
bool solar_os_terminal_status_bar_preference_visible(void);
esp_err_t solar_os_terminal_set_status_bar_preference(bool visible);
bool solar_os_terminal_status_bar_visible(const solar_os_terminal_t *terminal);
esp_err_t solar_os_terminal_set_status_bar_visible(solar_os_terminal_t *terminal, bool visible);
esp_err_t solar_os_terminal_set_status_bar_visible_transient(solar_os_terminal_t *terminal,
                                                              bool visible);
void solar_os_terminal_set_footer(solar_os_terminal_t *terminal,
                                  const char *text);
void solar_os_terminal_set_black_is_one(solar_os_terminal_t *terminal, bool black_is_one);
bool solar_os_terminal_palette_preference_inverted(void);
esp_err_t solar_os_terminal_set_palette_preference(bool inverted);
bool solar_os_terminal_palette_inverted(const solar_os_terminal_t *terminal);
esp_err_t solar_os_terminal_set_palette_inverted(solar_os_terminal_t *terminal, bool inverted);
esp_err_t solar_os_terminal_set_palette_inverted_transient(solar_os_terminal_t *terminal,
                                                           bool inverted);
size_t solar_os_terminal_cursor_row(const solar_os_terminal_t *terminal);
size_t solar_os_terminal_cursor_col(const solar_os_terminal_t *terminal);
size_t solar_os_terminal_rows(const solar_os_terminal_t *terminal);
size_t solar_os_terminal_cols(const solar_os_terminal_t *terminal);
void solar_os_terminal_set_cursor(solar_os_terminal_t *terminal, size_t row, size_t col);
void solar_os_terminal_set_cursor_visible(solar_os_terminal_t *terminal, bool visible);
bool solar_os_terminal_cursor_visible(const solar_os_terminal_t *terminal);
/* Shared, persistent preference for all local terminal sessions. Visibility
 * remains app-owned; blinking never changes the requested visibility.
 * Without a saved choice, query the primary display's default: block/steady
 * on e-paper, block/blink otherwise. */
void solar_os_terminal_get_cursor_preference(solar_os_terminal_cursor_shape_t *shape,
                                              bool *blink);
esp_err_t solar_os_terminal_set_cursor_preference(solar_os_terminal_cursor_shape_t shape,
                                                  bool blink);
const char *solar_os_terminal_cursor_shape_name(solar_os_terminal_cursor_shape_t shape);
bool solar_os_terminal_parse_cursor_shape(const char *name,
                                          solar_os_terminal_cursor_shape_t *shape);
void solar_os_terminal_clear_primitives(solar_os_terminal_t *terminal);
esp_err_t solar_os_terminal_add_vrule(solar_os_terminal_t *terminal,
                                      size_t row,
                                      size_t col,
                                      size_t height,
                                      uint8_t width,
                                      bool inverse);
void solar_os_terminal_clear_line_from(solar_os_terminal_t *terminal, size_t row, size_t col);
void solar_os_terminal_page_up(solar_os_terminal_t *terminal);
void solar_os_terminal_page_down(solar_os_terminal_t *terminal);
void solar_os_terminal_scroll_to_live(solar_os_terminal_t *terminal);
bool solar_os_terminal_is_scrolled_back(const solar_os_terminal_t *terminal);
uint16_t solar_os_terminal_orientation(const solar_os_terminal_t *terminal);
esp_err_t solar_os_terminal_set_orientation(solar_os_terminal_t *terminal, uint16_t degrees);
esp_err_t solar_os_terminal_set_orientation_transient(solar_os_terminal_t *terminal,
                                                      uint16_t degrees);
solar_os_terminal_font_t solar_os_terminal_font(const solar_os_terminal_t *terminal);
esp_err_t solar_os_terminal_set_font(solar_os_terminal_t *terminal, solar_os_terminal_font_t font);
esp_err_t solar_os_terminal_set_font_transient(solar_os_terminal_t *terminal,
                                               solar_os_terminal_font_t font);
const char *solar_os_terminal_font_name(solar_os_terminal_font_t font);
bool solar_os_terminal_parse_font(const char *name, solar_os_terminal_font_t *font);
solar_os_terminal_text_size_t solar_os_terminal_text_size(const solar_os_terminal_t *terminal);
esp_err_t solar_os_terminal_set_text_size(solar_os_terminal_t *terminal,
                                          solar_os_terminal_text_size_t text_size);
esp_err_t solar_os_terminal_set_text_size_transient(solar_os_terminal_t *terminal,
                                                    solar_os_terminal_text_size_t text_size);
const char *solar_os_terminal_text_size_name(solar_os_terminal_text_size_t text_size);
bool solar_os_terminal_parse_text_size(const char *name, solar_os_terminal_text_size_t *text_size);
void solar_os_terminal_get_profile(const solar_os_terminal_t *terminal,
                                   solar_os_terminal_profile_t *profile);
esp_err_t solar_os_terminal_apply_profile_transient(
    solar_os_terminal_t *terminal,
    const solar_os_terminal_profile_t *profile);
bool solar_os_terminal_needs_draw(const solar_os_terminal_t *terminal);
void solar_os_terminal_invalidate_render(solar_os_terminal_t *terminal);
void solar_os_terminal_draw(solar_os_terminal_t *terminal);
