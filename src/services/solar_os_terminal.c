#include "solar_os_native_client_ui_utf8.h"
#include "solar_os_terminal_internal.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "esp_timer.h"

#include "solar_os_board.h"
#include "solar_os_display.h"
#include "solar_os_font_packs.h"
#include "solar_os_fonts.h"
#include "solar_os_log.h"
#include "solar_os_memory.h"
#include "solar_os_terminal_cells.h"
#include "solar_os_terminal_geometry.h"
#include "solar_os_terminal_preferences.h"
#include "solar_os_terminal_text_sizes.h"

#define TERM_MARGIN_X 4
#define TERM_CURSOR_BLINK_MS 500U
#define TERM_STATUS_BAR_HEIGHT 16
#define TERM_STATUS_BAR_COMPACT_MAX_WIDTH 160
#define TERM_STATUS_BAR_ICON_GAP 4
#define TERM_DEFAULT_FONT SOLAR_OS_TERMINAL_FONT_COMPACT
/* A board may pick a different factory default text size for its panel via
 * SOLAR_OS_BOARD_TERMINAL_DEFAULT_TEXT_SIZE (a solar_os_terminal_text_size_t
 * value); it only applies until the user saves their own preference. */
#ifdef SOLAR_OS_BOARD_TERMINAL_DEFAULT_TEXT_SIZE
#define TERM_DEFAULT_TEXT_SIZE SOLAR_OS_BOARD_TERMINAL_DEFAULT_TEXT_SIZE
#else
#define TERM_DEFAULT_TEXT_SIZE SOLAR_OS_TERMINAL_TEXT_SIZE_16
#endif

#ifndef SOLAR_OS_BOARD_DISPLAY_DEFAULT_ORIENTATION
#define SOLAR_OS_BOARD_DISPLAY_DEFAULT_ORIENTATION 0
#endif

static const char *TAG = "solar_os_terminal";

typedef struct {
    const char *name;
} terminal_font_family_t;

typedef struct {
    const char *name;
    const uint8_t *regular_font[SOLAR_OS_TERMINAL_FONT_COMPACT + 1];
    const uint8_t *bold_font[SOLAR_OS_TERMINAL_FONT_COMPACT + 1];
    const uint8_t *italic_font[SOLAR_OS_TERMINAL_FONT_COMPACT + 1];
    const uint8_t *bold_italic_font[SOLAR_OS_TERMINAL_FONT_COMPACT + 1];
    uint8_t cell_width[SOLAR_OS_TERMINAL_FONT_COMPACT + 1];
} terminal_text_size_profile_t;

static const terminal_font_family_t terminal_font_families[] = {
    [SOLAR_OS_TERMINAL_FONT_MONO] = {
        .name = "mono",
    },
    [SOLAR_OS_TERMINAL_FONT_COMPACT] = {
        .name = "compact",
    },
};

extern const uint8_t u8g2_font_solar_os_cg_pixel_3x5_tr[];

static const terminal_text_size_profile_t terminal_text_sizes[] = {
    [SOLAR_OS_TERMINAL_TEXT_SIZE_5] = {
        .name = "5",
        .regular_font = {u8g2_font_solar_os_cg_pixel_3x5_tr, u8g2_font_solar_os_cg_pixel_3x5_tr},
        .cell_width = {4, 4},
    },
    [SOLAR_OS_TERMINAL_TEXT_SIZE_7] = {
        .name = "7",
        .regular_font = {u8g2_font_5x7_tf, u8g2_font_5x7_tf},
        .cell_width = {5, 5},
    },
    [SOLAR_OS_TERMINAL_TEXT_SIZE_8] = {
        .name = "8",
        .regular_font = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = u8g2_font_5x8_tf,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = u8g2_font_5x8_tf,
        },
        .cell_width = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = 6,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = 6,
        },
    },
    [SOLAR_OS_TERMINAL_TEXT_SIZE_10] = {
        .name = "10",
        .regular_font = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = u8g2_font_solar_os_default_r_10_tf,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = u8g2_font_solar_os_default_r_10_tf,
        },
        .bold_font = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = u8g2_font_solar_os_default_b_10_tf,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = u8g2_font_solar_os_default_b_10_tf,
        },
        .italic_font = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = u8g2_font_solar_os_default_i_10_tf,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = u8g2_font_solar_os_default_i_10_tf,
        },
        .bold_italic_font = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = u8g2_font_solar_os_default_bi_10_tf,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = u8g2_font_solar_os_default_bi_10_tf,
        },
        .cell_width = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = 5,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = 5,
        },
    },
    [SOLAR_OS_TERMINAL_TEXT_SIZE_12] = {
        .name = "12",
        .regular_font = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = u8g2_font_solar_os_default_r_12_tf,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = u8g2_font_solar_os_default_r_12_tf,
        },
        .bold_font = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = u8g2_font_solar_os_default_b_12_tf,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = u8g2_font_solar_os_default_b_12_tf,
        },
        .italic_font = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = u8g2_font_solar_os_default_i_12_tf,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = u8g2_font_solar_os_default_i_12_tf,
        },
        .bold_italic_font = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = u8g2_font_solar_os_default_bi_12_tf,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = u8g2_font_solar_os_default_bi_12_tf,
        },
        .cell_width = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = 6,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = 5,
        },
    },
    [SOLAR_OS_TERMINAL_TEXT_SIZE_14] = {
        .name = "14",
        .regular_font = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = u8g2_font_solar_os_default_r_14_tf,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = u8g2_font_solar_os_default_r_12_tf,
        },
        .bold_font = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = u8g2_font_solar_os_default_b_14_tf,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = u8g2_font_solar_os_default_b_12_tf,
        },
        .italic_font = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = u8g2_font_solar_os_default_i_14_tf,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = u8g2_font_solar_os_default_i_12_tf,
        },
        .bold_italic_font = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = u8g2_font_solar_os_default_bi_14_tf,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = u8g2_font_solar_os_default_bi_12_tf,
        },
        .cell_width = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = 7,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = 6,
        },
    },
    [SOLAR_OS_TERMINAL_TEXT_SIZE_16] = {
        .name = "16",
        .regular_font = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = u8g2_font_solar_os_default_r_16_tf,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = u8g2_font_solar_os_default_r_14_tf,
        },
        .bold_font = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = u8g2_font_solar_os_default_b_16_tf,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = u8g2_font_solar_os_default_b_14_tf,
        },
        .italic_font = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = u8g2_font_solar_os_default_i_16_tf,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = u8g2_font_solar_os_default_i_14_tf,
        },
        .bold_italic_font = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = u8g2_font_solar_os_default_bi_16_tf,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = u8g2_font_solar_os_default_bi_14_tf,
        },
        .cell_width = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = 8,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = 6,
        },
    },
    [SOLAR_OS_TERMINAL_TEXT_SIZE_18] = {
        .name = "18",
        .regular_font = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = u8g2_font_solar_os_default_r_18_tf,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = u8g2_font_solar_os_default_r_16_tf,
        },
        .bold_font = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = u8g2_font_solar_os_default_b_18_tf,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = u8g2_font_solar_os_default_b_16_tf,
        },
        .italic_font = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = u8g2_font_solar_os_default_i_18_tf,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = u8g2_font_solar_os_default_i_16_tf,
        },
        .bold_italic_font = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = u8g2_font_solar_os_default_bi_18_tf,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = u8g2_font_solar_os_default_bi_16_tf,
        },
        .cell_width = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = 9,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = 7,
        },
    },
    [SOLAR_OS_TERMINAL_TEXT_SIZE_20] = {
        .name = "20",
        .regular_font = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = u8g2_font_solar_os_default_r_20_tf,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = u8g2_font_solar_os_default_r_18_tf,
        },
        .bold_font = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = u8g2_font_solar_os_default_b_20_tf,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = u8g2_font_solar_os_default_b_18_tf,
        },
        .italic_font = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = u8g2_font_solar_os_default_i_20_tf,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = u8g2_font_solar_os_default_i_18_tf,
        },
        .bold_italic_font = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = u8g2_font_solar_os_default_bi_20_tf,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = u8g2_font_solar_os_default_bi_18_tf,
        },
        .cell_width = {
            [SOLAR_OS_TERMINAL_FONT_MONO] = 10,
            [SOLAR_OS_TERMINAL_FONT_COMPACT] = 8,
        },
    },
};

static void solar_os_terminal_mark_dirty(solar_os_terminal_t *terminal);
static void terminal_return_to_live(solar_os_terminal_t *terminal);

static size_t terminal_rows(const solar_os_terminal_t *terminal)
{
    return terminal != NULL && terminal->rows > 0 ? terminal->rows : 1;
}

static size_t terminal_cols(const solar_os_terminal_t *terminal)
{
    return terminal != NULL && terminal->cols > 0 ? terminal->cols : 1;
}

static bool terminal_attr_get(const uint32_t words[SOLAR_OS_TERMINAL_ATTR_WORDS], size_t col)
{
    if (col >= SOLAR_OS_TERMINAL_MAX_COLS) {
        return false;
    }

    return (words[col / 32] & (1UL << (col % 32))) != 0;
}

static void terminal_attr_set(uint32_t words[SOLAR_OS_TERMINAL_ATTR_WORDS],
                              size_t col,
                              bool enabled)
{
    if (col >= SOLAR_OS_TERMINAL_MAX_COLS) {
        return;
    }

    const uint32_t mask = 1UL << (col % 32);
    if (enabled) {
        words[col / 32] |= mask;
    } else {
        words[col / 32] &= ~mask;
    }
}

static void terminal_attr_clear_from(uint32_t words[SOLAR_OS_TERMINAL_ATTR_WORDS], size_t col)
{
    for (size_t i = col; i < SOLAR_OS_TERMINAL_MAX_COLS; i++) {
        terminal_attr_set(words, i, false);
    }
}

static bool terminal_bold_get(const uint32_t words[SOLAR_OS_TERMINAL_ATTR_WORDS], size_t col)
{
    return terminal_attr_get(words, col);
}

static void terminal_bold_set(uint32_t words[SOLAR_OS_TERMINAL_ATTR_WORDS], size_t col, bool bold)
{
    terminal_attr_set(words, col, bold);
}

static void terminal_bold_clear_from(uint32_t words[SOLAR_OS_TERMINAL_ATTR_WORDS], size_t col)
{
    terminal_attr_clear_from(words, col);
}

static bool terminal_italic_get(const uint32_t words[SOLAR_OS_TERMINAL_ATTR_WORDS], size_t col)
{
    return terminal_attr_get(words, col);
}

static void terminal_italic_set(uint32_t words[SOLAR_OS_TERMINAL_ATTR_WORDS],
                                size_t col,
                                bool italic)
{
    terminal_attr_set(words, col, italic);
}

static void terminal_italic_clear_from(uint32_t words[SOLAR_OS_TERMINAL_ATTR_WORDS], size_t col)
{
    terminal_attr_clear_from(words, col);
}

static bool terminal_underline_get(const uint32_t words[SOLAR_OS_TERMINAL_ATTR_WORDS], size_t col)
{
    return terminal_attr_get(words, col);
}

static void terminal_underline_set(uint32_t words[SOLAR_OS_TERMINAL_ATTR_WORDS],
                                   size_t col,
                                   bool underline)
{
    terminal_attr_set(words, col, underline);
}

static void terminal_underline_clear_from(uint32_t words[SOLAR_OS_TERMINAL_ATTR_WORDS], size_t col)
{
    terminal_attr_clear_from(words, col);
}

static bool terminal_inverse_get(const uint32_t words[SOLAR_OS_TERMINAL_ATTR_WORDS], size_t col)
{
    return terminal_attr_get(words, col);
}

static void terminal_inverse_set(uint32_t words[SOLAR_OS_TERMINAL_ATTR_WORDS],
                                 size_t col,
                                 bool inverse)
{
    terminal_attr_set(words, col, inverse);
}

static void terminal_inverse_clear_from(uint32_t words[SOLAR_OS_TERMINAL_ATTR_WORDS], size_t col)
{
    terminal_attr_clear_from(words, col);
}

static const uint8_t *terminal_selected_font(const solar_os_terminal_t *terminal,
                                             bool bold,
                                             bool italic)
{
    solar_os_terminal_font_t font = TERM_DEFAULT_FONT;
    solar_os_terminal_text_size_t text_size = TERM_DEFAULT_TEXT_SIZE;

    if (terminal != NULL) {
        font = terminal->font;
        text_size = terminal->text_size;
    }

    if ((size_t)font >= sizeof(terminal_font_families) / sizeof(terminal_font_families[0])) {
        font = TERM_DEFAULT_FONT;
    }
    if (!solar_os_terminal_text_size_is_valid(text_size)) {
        text_size = TERM_DEFAULT_TEXT_SIZE;
    }

    const terminal_text_size_profile_t *profile = &terminal_text_sizes[text_size];
    if (bold && italic && profile->bold_italic_font[font] != NULL) {
        return profile->bold_italic_font[font];
    }
    if (italic && profile->italic_font[font] != NULL) {
        return profile->italic_font[font];
    }
    if (bold && profile->bold_font[font] != NULL) {
        return profile->bold_font[font];
    }
    if (profile->regular_font[font] != NULL) {
        return profile->regular_font[font];
    }
    return u8g2_font_solar_os_default_r_14_tf;
}

static uint8_t terminal_text_scale(const solar_os_terminal_t *terminal)
{
    (void)terminal;
    return 1;
}

static bool terminal_is_printable(char ch)
{
    const unsigned char value = (unsigned char)ch;

    return isprint(value) || value >= 0xa0;
}

static bool terminal_is_printable_codepoint(uint32_t codepoint)
{
    return (codepoint >= 0x20 && codepoint <= 0x7e) ||
        (codepoint >= 0xa0 && codepoint <= 0xd7ff) ||
        (codepoint >= 0xe000 && codepoint <= 0xffff);
}

static solar_os_terminal_cell_t terminal_cell_for_codepoint(uint32_t codepoint)
{
    if (solar_os_terminal_ignores_combining_codepoint(codepoint)) {
        return 0;
    }
    if (codepoint > 0xffff) {
        return '?';
    }
    if (!terminal_is_printable_codepoint(codepoint)) {
        return 0;
    }
    return (solar_os_terminal_cell_t)codepoint;
}

static size_t terminal_line_len(const solar_os_terminal_t *terminal,
                                const solar_os_terminal_cell_t *line)
{
    const size_t cols = terminal_cols(terminal);

    if (line == NULL) {
        return 0;
    }

    size_t len = 0;
    while (len < cols && line[len] != 0) {
        len++;
    }
    return len;
}

static uint8_t terminal_rotation_quarters(const u8g2_cb_t *rotation)
{
    if (rotation == U8G2_R1) {
        return 1;
    }
    if (rotation == U8G2_R2) {
        return 2;
    }
    if (rotation == U8G2_R3) {
        return 3;
    }
    return 0;
}

static const u8g2_cb_t *terminal_rotation_cb(const solar_os_terminal_t *terminal,
                                             uint16_t degrees)
{
    static const u8g2_cb_t * const rotations[] = {
        U8G2_R0, U8G2_R1, U8G2_R2, U8G2_R3,
    };
    const uint8_t base = terminal != NULL ?
        terminal_rotation_quarters(terminal->base_rotation) : 0;
    return rotations[(base + (degrees / 90U)) % 4U];
}

static bool terminal_orientation_is_valid(uint16_t degrees)
{
    return degrees == 0 || degrees == 90 || degrees == 180 || degrees == 270;
}

bool solar_os_terminal_palette_preference_inverted(void)
{
    solar_os_terminal_profile_t profile;
    solar_os_terminal_profile_load_preferences(&profile);
    return profile.palette_inverted;
}

esp_err_t solar_os_terminal_set_palette_preference(bool inverted)
{
    return solar_os_terminal_profile_save_palette(inverted);
}

bool solar_os_terminal_status_bar_preference_visible(void)
{
    solar_os_terminal_profile_t profile;
    solar_os_terminal_profile_load_preferences(&profile);
    return profile.status_bar_visible;
}

esp_err_t solar_os_terminal_set_status_bar_preference(bool visible)
{
    return solar_os_terminal_profile_save_status_bar(visible);
}

static void terminal_load_settings(solar_os_terminal_t *terminal)
{
    if (terminal == NULL) {
        return;
    }

    solar_os_terminal_profile_t profile;
    solar_os_terminal_profile_load_preferences(&profile);
    terminal->orientation_degrees = profile.orientation_degrees;
    terminal->scale = profile.scale;
    terminal->font = profile.font;
    terminal->text_size = profile.text_size;
    terminal->palette_inverted = profile.palette_inverted;
    terminal->status_bar_visible = profile.status_bar_visible;
}

static void terminal_apply_settings(solar_os_terminal_t *terminal, bool clear_screen)
{
    if (terminal == NULL || terminal->u8g2 == NULL) {
        return;
    }

    u8g2_t *u8g2 = terminal->u8g2;
    const u8g2_cb_t *rotation = terminal_rotation_cb(
        terminal, terminal->orientation_degrees);
    if (rotation != NULL) {
        u8g2_SetDisplayRotation(u8g2, rotation);
        solar_os_display_geometry_sync_rotation(u8g2);
    }

    u8g2_SetFont(u8g2, terminal_selected_font(terminal, false, false));
    u8g2_SetFontMode(u8g2, 1);
    u8g2_SetFontPosBaseline(u8g2);

    const uint8_t text_scale = terminal_text_scale(terminal);
    int regular_width = u8g2_GetStrWidth(u8g2, "M");
    if (regular_width <= 0) {
        regular_width = u8g2_GetMaxCharWidth(u8g2);
    }
    u8g2_SetFont(u8g2, terminal_selected_font(terminal, true, false));
    int bold_width = u8g2_GetStrWidth(u8g2, "M");
    if (bold_width <= 0) {
        bold_width = u8g2_GetMaxCharWidth(u8g2);
    }
    u8g2_SetFont(u8g2, terminal_selected_font(terminal, false, false));

    int char_width = regular_width > bold_width ? regular_width : bold_width;
    const terminal_text_size_profile_t *profile =
        solar_os_terminal_text_size_is_valid(terminal->text_size) ?
        &terminal_text_sizes[terminal->text_size] :
        &terminal_text_sizes[TERM_DEFAULT_TEXT_SIZE];
    if ((size_t)terminal->font < sizeof(profile->cell_width) / sizeof(profile->cell_width[0]) &&
        profile->cell_width[terminal->font] > 0) {
        char_width = profile->cell_width[terminal->font];
    }
    if (char_width <= 0) {
        char_width = 6;
    }
    char_width *= text_scale;

    int cell_ascent = 0;
    int cell_descent = 0;
    for (unsigned style = 0; style < 4U; style++) {
        u8g2_SetFont(u8g2,
                     terminal_selected_font(terminal,
                                            (style & 1U) != 0,
                                            (style & 2U) != 0));
        int height = u8g2_GetMaxCharHeight(u8g2);
        int descent = -(int)u8g2->font_info.y_offset;
        if (height <= 0) {
            const int reference_descent = u8g2_GetDescent(u8g2);
            descent = reference_descent < 0 ? -reference_descent : reference_descent;
            height = u8g2_GetAscent(u8g2) + descent;
        }
        if (descent < 0) descent = 0;
        if (descent > height) descent = height;
        const int ascent = height - descent;
        if (ascent > cell_ascent) cell_ascent = ascent;
        if (descent > cell_descent) cell_descent = descent;
    }
    u8g2_SetFont(u8g2, terminal_selected_font(terminal, false, false));
    if (cell_ascent <= 0) cell_ascent = 12;
    if (cell_descent < 0) cell_descent = 0;
    int line_height = (cell_ascent + cell_descent) * text_scale;
    cell_ascent *= text_scale;
    if (line_height <= 1) {
        line_height = 14;
        cell_ascent = 12;
    }

    const solar_os_display_rect_t canvas = solar_os_display_canvas_rect(u8g2);
    const int display_width = canvas.width;
    const int display_height = canvas.height;
    int status_bar_height = terminal->status_bar_visible ? TERM_STATUS_BAR_HEIGHT : 0;
    if (status_bar_height > display_height / 3) {
        status_bar_height = display_height / 3;
    }

    const int footer_height = terminal->footer_enabled ? line_height : 0;

    size_t cols = solar_os_terminal_columns_compute(display_width,
                                                    TERM_MARGIN_X,
                                                    char_width,
                                                    SOLAR_OS_TERMINAL_MAX_COLS);
    if (cols == 0U) {
        cols = 1;
    }

    solar_os_terminal_geometry_t geometry;
    if (!solar_os_terminal_geometry_compute(display_height,
                                             status_bar_height,
                                             footer_height,
                                             line_height,
                                             cell_ascent,
                                             SOLAR_OS_TERMINAL_MAX_ROWS,
                                             &geometry)) {
        geometry.rows = 1;
        geometry.baseline_offset = status_bar_height + cell_ascent;
    }
    const size_t rows = geometry.rows;
    const int baseline_offset = geometry.baseline_offset;

    if (terminal->rows != rows) {
        terminal->scroll_top = 0;
        terminal->scroll_end = 0;
    }
    terminal->cols = cols;
    terminal->rows = rows;
    terminal->char_width = (uint8_t)char_width;
    terminal->line_height = (uint8_t)line_height;
    terminal->cell_ascent = (uint8_t)cell_ascent;
    terminal->baseline_offset = (uint8_t)baseline_offset;
    terminal->status_bar_height = (uint8_t)status_bar_height;

    if (clear_screen) {
        solar_os_terminal_clear(terminal);
    } else {
        if (terminal->scrollback_offset > terminal->scrollback_count) {
            terminal->scrollback_offset = terminal->scrollback_count;
        }
        if (terminal->cursor_row >= rows) {
            terminal->cursor_row = rows - 1;
        }
        if (terminal->cursor_col > cols) {
            terminal->cursor_col = cols;
        }
        solar_os_terminal_mark_dirty(terminal);
    }
}

static void solar_os_terminal_mark_dirty(solar_os_terminal_t *terminal)
{
    if (terminal != NULL) {
        terminal->dirty = true;
    }
}

static void terminal_wake_cursor(solar_os_terminal_t *terminal)
{
    terminal->cursor_activity_ms = (uint32_t)(esp_timer_get_time() / 1000);
    solar_os_terminal_mark_dirty(terminal);
}

static bool terminal_cursor_is_drawn(const solar_os_terminal_t *terminal, bool blink)
{
    if (!terminal->cursor_visible || terminal->scrollback_offset != 0U ||
        terminal->cursor_row >= terminal_rows(terminal)) return false;
    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    return !blink || ((now_ms - terminal->cursor_activity_ms) / TERM_CURSOR_BLINK_MS) % 2U == 0;
}

static void terminal_return_to_live(solar_os_terminal_t *terminal)
{
    if (terminal != NULL && terminal->scrollback_offset != 0) {
        terminal->scrollback_offset = 0;
        solar_os_terminal_mark_dirty(terminal);
    }
}

static const solar_os_terminal_cell_t *scrollback_line(const solar_os_terminal_t *terminal,
                                                       size_t index)
{
    if (terminal == NULL || terminal->scrollback == NULL || terminal->scrollback_capacity == 0 ||
        index >= terminal->scrollback_count) {
        return NULL;
    }

    const size_t slot = (terminal->scrollback_start + index) % terminal->scrollback_capacity;
    return terminal->scrollback[slot];
}

static const uint32_t *scrollback_bold_line(const solar_os_terminal_t *terminal, size_t index)
{
    static const uint32_t no_bold[SOLAR_OS_TERMINAL_ATTR_WORDS];

    if (terminal == NULL || terminal->scrollback_bold == NULL ||
        terminal->scrollback_capacity == 0 || index >= terminal->scrollback_count) {
        return no_bold;
    }

    const size_t slot = (terminal->scrollback_start + index) % terminal->scrollback_capacity;
    return terminal->scrollback_bold[slot];
}

static const uint32_t *scrollback_italic_line(const solar_os_terminal_t *terminal, size_t index)
{
    static const uint32_t no_italic[SOLAR_OS_TERMINAL_ATTR_WORDS];

    if (terminal == NULL || terminal->scrollback_italic == NULL ||
        terminal->scrollback_capacity == 0 || index >= terminal->scrollback_count) {
        return no_italic;
    }

    const size_t slot = (terminal->scrollback_start + index) % terminal->scrollback_capacity;
    return terminal->scrollback_italic[slot];
}

static const uint32_t *scrollback_underline_line(const solar_os_terminal_t *terminal, size_t index)
{
    static const uint32_t no_underline[SOLAR_OS_TERMINAL_ATTR_WORDS];

    if (terminal == NULL || terminal->scrollback_underline == NULL ||
        terminal->scrollback_capacity == 0 || index >= terminal->scrollback_count) {
        return no_underline;
    }

    const size_t slot = (terminal->scrollback_start + index) % terminal->scrollback_capacity;
    return terminal->scrollback_underline[slot];
}

static const uint32_t *scrollback_inverse_line(const solar_os_terminal_t *terminal, size_t index)
{
    static const uint32_t no_inverse[SOLAR_OS_TERMINAL_ATTR_WORDS];

    if (terminal == NULL || terminal->scrollback_inverse == NULL ||
        terminal->scrollback_capacity == 0 || index >= terminal->scrollback_count) {
        return no_inverse;
    }

    const size_t slot = (terminal->scrollback_start + index) % terminal->scrollback_capacity;
    return terminal->scrollback_inverse[slot];
}

static void scrollback_push(solar_os_terminal_t *terminal,
                            const solar_os_terminal_cell_t *line,
                            const uint32_t bold[SOLAR_OS_TERMINAL_ATTR_WORDS],
                            const uint32_t italic[SOLAR_OS_TERMINAL_ATTR_WORDS],
                            const uint32_t underline[SOLAR_OS_TERMINAL_ATTR_WORDS],
                            const uint32_t inverse[SOLAR_OS_TERMINAL_ATTR_WORDS])
{
    if (terminal == NULL ||
        terminal->scrollback == NULL ||
        terminal->scrollback_bold == NULL ||
        terminal->scrollback_italic == NULL ||
        terminal->scrollback_underline == NULL ||
        terminal->scrollback_inverse == NULL ||
        terminal->scrollback_capacity == 0) {
        return;
    }

    const size_t capacity = terminal->scrollback_capacity;
    size_t slot = 0;
    if (terminal->scrollback_count < capacity) {
        slot = (terminal->scrollback_start + terminal->scrollback_count) % capacity;
        terminal->scrollback_count++;
    } else {
        slot = terminal->scrollback_start;
        terminal->scrollback_start = (terminal->scrollback_start + 1) % capacity;
    }

    if (line != NULL) {
        memcpy(terminal->scrollback[slot],
               line,
               sizeof(terminal->scrollback[slot]));
    } else {
        memset(terminal->scrollback[slot], 0, sizeof(terminal->scrollback[slot]));
    }
    terminal->scrollback[slot][SOLAR_OS_TERMINAL_MAX_COLS] = 0;
    if (bold != NULL) {
        memcpy(terminal->scrollback_bold[slot],
               bold,
               sizeof(terminal->scrollback_bold[slot]));
    } else {
        memset(terminal->scrollback_bold[slot], 0, sizeof(terminal->scrollback_bold[slot]));
    }
    if (italic != NULL) {
        memcpy(terminal->scrollback_italic[slot],
               italic,
               sizeof(terminal->scrollback_italic[slot]));
    } else {
        memset(terminal->scrollback_italic[slot], 0, sizeof(terminal->scrollback_italic[slot]));
    }
    if (underline != NULL) {
        memcpy(terminal->scrollback_underline[slot],
               underline,
               sizeof(terminal->scrollback_underline[slot]));
    } else {
        memset(terminal->scrollback_underline[slot],
               0,
               sizeof(terminal->scrollback_underline[slot]));
    }
    if (inverse != NULL) {
        memcpy(terminal->scrollback_inverse[slot],
               inverse,
               sizeof(terminal->scrollback_inverse[slot]));
    } else {
        memset(terminal->scrollback_inverse[slot], 0, sizeof(terminal->scrollback_inverse[slot]));
    }
}

static void terminal_shift_rows(solar_os_terminal_t *terminal,
                                size_t top, size_t end, int count)
{
    const size_t height = end - top;
    size_t shift = (size_t)(count < 0 ? -(int64_t)count : count);
    if (shift > height) {
        shift = height;
    }
    const size_t src = count > 0 ? top + shift : top;
    const size_t dst = count > 0 ? top : top + shift;
    const size_t blank = count > 0 ? end - shift : top;
    const size_t remaining = height - shift;

    if (remaining > 0) {
        memmove(terminal->lines[dst], terminal->lines[src], remaining * sizeof(terminal->lines[0]));
        memmove(terminal->bold[dst], terminal->bold[src], remaining * sizeof(terminal->bold[0]));
        memmove(terminal->italic[dst], terminal->italic[src], remaining * sizeof(terminal->italic[0]));
        memmove(terminal->underline[dst], terminal->underline[src], remaining * sizeof(terminal->underline[0]));
        memmove(terminal->inverse[dst], terminal->inverse[src], remaining * sizeof(terminal->inverse[0]));
    }
    memset(terminal->lines[blank], 0, shift * sizeof(terminal->lines[0]));
    memset(terminal->bold[blank], 0, shift * sizeof(terminal->bold[0]));
    memset(terminal->italic[blank], 0, shift * sizeof(terminal->italic[0]));
    memset(terminal->underline[blank], 0, shift * sizeof(terminal->underline[0]));
    memset(terminal->inverse[blank], 0, shift * sizeof(terminal->inverse[0]));
    solar_os_terminal_mark_dirty(terminal);
}

static void scroll_up(solar_os_terminal_t *terminal)
{
    const size_t rows = terminal_rows(terminal);

    scrollback_push(terminal,
                    terminal->lines[0],
                    terminal->bold[0],
                    terminal->italic[0],
                    terminal->underline[0],
                    terminal->inverse[0]);
    terminal_shift_rows(terminal, 0, rows, 1);
    terminal->cursor_row = rows - 1;
    terminal->cursor_col = 0;
}

static void terminal_alloc_scrollback(solar_os_terminal_t *terminal)
{
    if (terminal == NULL) {
        return;
    }

    terminal->scrollback = solar_os_memory_calloc(SOLAR_OS_TERMINAL_SCROLLBACK_ROWS,
                                                  sizeof(terminal->scrollback[0]),
                                                  SOLAR_OS_MEMORY_EXTERNAL_RESIDENT,
                                                  "terminal.text");
    terminal->scrollback_bold = solar_os_memory_calloc(SOLAR_OS_TERMINAL_SCROLLBACK_ROWS,
                                                       sizeof(terminal->scrollback_bold[0]),
                                                       SOLAR_OS_MEMORY_EXTERNAL_REQUIRED,
                                                       "terminal.bold");
    terminal->scrollback_italic = solar_os_memory_calloc(SOLAR_OS_TERMINAL_SCROLLBACK_ROWS,
                                                         sizeof(terminal->scrollback_italic[0]),
                                                         SOLAR_OS_MEMORY_EXTERNAL_REQUIRED,
                                                         "terminal.italic");
    terminal->scrollback_underline =
        solar_os_memory_calloc(SOLAR_OS_TERMINAL_SCROLLBACK_ROWS,
                               sizeof(terminal->scrollback_underline[0]),
                               SOLAR_OS_MEMORY_EXTERNAL_REQUIRED,
                               "terminal.underline");
    terminal->scrollback_inverse = solar_os_memory_calloc(SOLAR_OS_TERMINAL_SCROLLBACK_ROWS,
                                                          sizeof(terminal->scrollback_inverse[0]),
                                                          SOLAR_OS_MEMORY_EXTERNAL_REQUIRED,
                                                          "terminal.inverse");
    if (terminal->scrollback == NULL ||
        terminal->scrollback_bold == NULL ||
        terminal->scrollback_italic == NULL ||
        terminal->scrollback_underline == NULL ||
        terminal->scrollback_inverse == NULL) {
        solar_os_memory_free(terminal->scrollback);
        solar_os_memory_free(terminal->scrollback_bold);
        solar_os_memory_free(terminal->scrollback_italic);
        solar_os_memory_free(terminal->scrollback_underline);
        solar_os_memory_free(terminal->scrollback_inverse);
        terminal->scrollback = NULL;
        terminal->scrollback_bold = NULL;
        terminal->scrollback_italic = NULL;
        terminal->scrollback_underline = NULL;
        terminal->scrollback_inverse = NULL;
        terminal->scrollback_capacity = 0;
        SOLAR_OS_LOGW(TAG, "scrollback disabled: PSRAM allocation failed");
        return;
    }

    terminal->scrollback_capacity = SOLAR_OS_TERMINAL_SCROLLBACK_ROWS;
    SOLAR_OS_LOGI(TAG, "scrollback ready: %u lines in PSRAM", (unsigned)terminal->scrollback_capacity);
}

void solar_os_terminal_init(solar_os_terminal_t *terminal, u8g2_t *u8g2)
{
    solar_os_terminal_init_with_rotation(
        terminal, u8g2, u8g2 != NULL ? u8g2->cb : U8G2_R0);
}

void solar_os_terminal_init_with_rotation(solar_os_terminal_t *terminal,
                                          u8g2_t *u8g2,
                                          const u8g2_cb_t *base_rotation)
{
    if (terminal == NULL) {
        return;
    }

    memset(terminal, 0, sizeof(*terminal));
    terminal_alloc_scrollback(terminal);
    terminal->u8g2 = u8g2;
    terminal->base_rotation = base_rotation;
    terminal->orientation_degrees = SOLAR_OS_BOARD_DISPLAY_DEFAULT_ORIENTATION;
    terminal->font = TERM_DEFAULT_FONT;
    terminal->text_size = TERM_DEFAULT_TEXT_SIZE;
    terminal->cols = 65;
    terminal->rows = 20;
    terminal->char_width = 7;
    terminal->line_height = 14;
    terminal->cell_ascent = 12;
    terminal->baseline_offset = 13;
    terminal->status_bar_height = TERM_STATUS_BAR_HEIGHT;
    terminal->status_bar_visible = true;
    terminal->cursor_visible = true;
    terminal_load_settings(terminal);
    terminal_apply_settings(terminal, false);
    terminal_wake_cursor(terminal);
}

void solar_os_terminal_rebind_display(solar_os_terminal_t *terminal,
                                      u8g2_t *u8g2,
                                      const u8g2_cb_t *base_rotation)
{
    if (terminal == NULL || u8g2 == NULL || base_rotation == NULL) {
        return;
    }

    terminal->u8g2 = u8g2;
    terminal->base_rotation = base_rotation;
    terminal->scrollback_offset = 0U;
    terminal->render_valid = false;
    terminal_apply_settings(terminal, false);
}

void solar_os_terminal_deinit(solar_os_terminal_t *terminal)
{
    if (terminal == NULL) {
        return;
    }

    solar_os_memory_free(terminal->scrollback);
    solar_os_memory_free(terminal->scrollback_bold);
    solar_os_memory_free(terminal->scrollback_italic);
    solar_os_memory_free(terminal->scrollback_underline);
    solar_os_memory_free(terminal->scrollback_inverse);
    terminal->scrollback = NULL;
    terminal->scrollback_bold = NULL;
    terminal->scrollback_italic = NULL;
    terminal->scrollback_underline = NULL;
    terminal->scrollback_inverse = NULL;
    terminal->scrollback_capacity = 0;
    terminal->scrollback_start = 0;
    terminal->scrollback_count = 0;
    terminal->scrollback_offset = 0;
    terminal->u8g2 = NULL;
}

void solar_os_terminal_inherit_text_profile(solar_os_terminal_t *terminal,
                                            const solar_os_terminal_t *source)
{
    if (terminal == NULL || source == NULL || terminal == source) {
        return;
    }
    if ((size_t)source->font >= sizeof(terminal_font_families) / sizeof(terminal_font_families[0]) ||
        !solar_os_terminal_text_size_is_valid(source->text_size)) {
        return;
    }

    terminal->font = source->font;
    terminal->text_size = source->text_size;
    terminal_apply_settings(terminal, false);
    terminal->dirty = true;
}

void solar_os_terminal_set_black_is_one(solar_os_terminal_t *terminal, bool black_is_one)
{
    if (terminal == NULL) {
        return;
    }

    terminal->black_is_one = black_is_one;
    terminal->dirty = true;
}

bool solar_os_terminal_palette_inverted(const solar_os_terminal_t *terminal)
{
    return terminal != NULL && terminal->palette_inverted;
}

esp_err_t solar_os_terminal_set_palette_inverted(solar_os_terminal_t *terminal, bool inverted)
{
    if (terminal == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (terminal->palette_inverted != inverted) {
        terminal->palette_inverted = inverted;
        terminal->dirty = true;
    }

    return solar_os_terminal_set_palette_preference(inverted);
}

esp_err_t solar_os_terminal_set_palette_inverted_transient(solar_os_terminal_t *terminal,
                                                           bool inverted)
{
    if (terminal == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    terminal->palette_inverted = inverted;
    terminal->dirty = true;
    return ESP_OK;
}

void solar_os_terminal_clear(solar_os_terminal_t *terminal)
{
    if (terminal == NULL) {
        return;
    }

    memset(terminal->lines, 0, sizeof(terminal->lines));
    memset(terminal->bold, 0, sizeof(terminal->bold));
    memset(terminal->italic, 0, sizeof(terminal->italic));
    memset(terminal->underline, 0, sizeof(terminal->underline));
    memset(terminal->inverse, 0, sizeof(terminal->inverse));
    if (terminal->scrollback != NULL && terminal->scrollback_capacity > 0) {
        memset(terminal->scrollback,
               0,
               terminal->scrollback_capacity * sizeof(terminal->scrollback[0]));
    }
    if (terminal->scrollback_bold != NULL && terminal->scrollback_capacity > 0) {
        memset(terminal->scrollback_bold,
               0,
               terminal->scrollback_capacity * sizeof(terminal->scrollback_bold[0]));
    }
    if (terminal->scrollback_italic != NULL && terminal->scrollback_capacity > 0) {
        memset(terminal->scrollback_italic,
               0,
               terminal->scrollback_capacity * sizeof(terminal->scrollback_italic[0]));
    }
    if (terminal->scrollback_underline != NULL && terminal->scrollback_capacity > 0) {
        memset(terminal->scrollback_underline,
               0,
               terminal->scrollback_capacity * sizeof(terminal->scrollback_underline[0]));
    }
    if (terminal->scrollback_inverse != NULL && terminal->scrollback_capacity > 0) {
        memset(terminal->scrollback_inverse,
               0,
               terminal->scrollback_capacity * sizeof(terminal->scrollback_inverse[0]));
    }
    terminal->scrollback_start = 0;
    terminal->scrollback_count = 0;
    terminal->scrollback_offset = 0;
    terminal->cursor_row = 0;
    terminal->cursor_col = 0;
    terminal->cursor_visible = true;
    terminal->vrule_count = 0;
    solar_os_terminal_utf8_reset(terminal);
    terminal_wake_cursor(terminal);
}

void solar_os_terminal_newline(solar_os_terminal_t *terminal)
{
    if (terminal == NULL) {
        return;
    }

    terminal->cursor_col = 0;
    solar_os_terminal_index(terminal, false);
}

bool solar_os_terminal_set_scroll_region(solar_os_terminal_t *terminal, size_t top, size_t bottom)
{
    if (terminal == NULL || bottom >= terminal_rows(terminal) || top > bottom ||
        (top == bottom && terminal_rows(terminal) > 1)) {
        return false;
    }
    terminal->scroll_top = top;
    terminal->scroll_end = bottom + 1 == terminal_rows(terminal) ? 0 : bottom + 1;
    return true;
}

void solar_os_terminal_scroll_lines(solar_os_terminal_t *terminal, int count, bool from_cursor)
{
    if (terminal == NULL || count == 0) {
        return;
    }
    const size_t end = terminal->scroll_end ? terminal->scroll_end : terminal_rows(terminal);
    const size_t top = from_cursor ? terminal->cursor_row : terminal->scroll_top;
    if (top < terminal->scroll_top || top >= end) {
        return;
    }
    terminal_return_to_live(terminal);
    terminal_shift_rows(terminal, top, end, count);
}

void solar_os_terminal_index(solar_os_terminal_t *terminal, bool reverse)
{
    if (terminal == NULL) {
        return;
    }
    terminal_return_to_live(terminal);
    const size_t rows = terminal_rows(terminal);
    const size_t cols = terminal_cols(terminal);
    const size_t end = terminal->scroll_end ? terminal->scroll_end : rows;
    if (terminal->cursor_col >= cols) {
        terminal->cursor_col = cols - 1;
    }

    if (reverse) {
        if (terminal->cursor_row == terminal->scroll_top) {
            solar_os_terminal_scroll_lines(terminal, -1, false);
        } else if (terminal->cursor_row > 0) {
            terminal->cursor_row--;
        }
    } else if (terminal->cursor_row + 1 == end) {
        if (terminal->scroll_top == 0 && end == rows) {
            const size_t col = terminal->cursor_col;
            scroll_up(terminal);
            terminal->cursor_col = col;
        } else {
            solar_os_terminal_scroll_lines(terminal, 1, false);
        }
    } else if (terminal->cursor_row + 1 < rows) {
        terminal->cursor_row++;
    }

    terminal_wake_cursor(terminal);
}

void solar_os_terminal_backspace(solar_os_terminal_t *terminal)
{
    if (terminal == NULL) {
        return;
    }

    terminal_return_to_live(terminal);
    if (terminal->cursor_col > 0) {
        terminal->cursor_col--;
        terminal->lines[terminal->cursor_row][terminal->cursor_col] = 0;
        terminal_bold_set(terminal->bold[terminal->cursor_row], terminal->cursor_col, false);
        terminal_italic_set(terminal->italic[terminal->cursor_row], terminal->cursor_col, false);
        terminal_underline_set(terminal->underline[terminal->cursor_row],
                               terminal->cursor_col,
                               false);
        terminal_inverse_set(terminal->inverse[terminal->cursor_row], terminal->cursor_col, false);
        terminal_wake_cursor(terminal);
        return;
    }

    if (terminal->cursor_row == 0) {
        return;
    }

    terminal->cursor_row--;
    terminal->cursor_col = terminal_line_len(terminal, terminal->lines[terminal->cursor_row]);
    if (terminal->cursor_col > 0) {
        terminal->cursor_col--;
        terminal->lines[terminal->cursor_row][terminal->cursor_col] = 0;
        terminal_bold_set(terminal->bold[terminal->cursor_row], terminal->cursor_col, false);
        terminal_italic_set(terminal->italic[terminal->cursor_row], terminal->cursor_col, false);
        terminal_underline_set(terminal->underline[terminal->cursor_row],
                               terminal->cursor_col,
                               false);
        terminal_inverse_set(terminal->inverse[terminal->cursor_row], terminal->cursor_col, false);
        terminal_wake_cursor(terminal);
    }
}

void solar_os_terminal_put_codepoint(solar_os_terminal_t *terminal, uint32_t codepoint)
{
    if (terminal == NULL) {
        return;
    }
    const solar_os_terminal_cell_t cell = terminal_cell_for_codepoint(codepoint);
    if (cell == 0) {
        return;
    }

    terminal_return_to_live(terminal);
    if (terminal->cursor_col >= terminal_cols(terminal)) {
        solar_os_terminal_newline(terminal);
    }

    solar_os_terminal_cell_t *line = terminal->lines[terminal->cursor_row];
    const size_t line_len = terminal_line_len(terminal, line);
    for (size_t col = line_len; col < terminal->cursor_col; col++) {
        line[col] = ' ';
        terminal_bold_set(terminal->bold[terminal->cursor_row], col, false);
        terminal_italic_set(terminal->italic[terminal->cursor_row], col, false);
        terminal_underline_set(terminal->underline[terminal->cursor_row], col, false);
        terminal_inverse_set(terminal->inverse[terminal->cursor_row], col, false);
    }

    terminal->lines[terminal->cursor_row][terminal->cursor_col] = cell;
    terminal_bold_set(terminal->bold[terminal->cursor_row],
                      terminal->cursor_col,
                      terminal->bold_enabled);
    terminal_italic_set(terminal->italic[terminal->cursor_row],
                        terminal->cursor_col,
                        terminal->italic_enabled);
    terminal_underline_set(terminal->underline[terminal->cursor_row],
                           terminal->cursor_col,
                           terminal->underline_enabled);
    terminal_inverse_set(terminal->inverse[terminal->cursor_row],
                         terminal->cursor_col,
                         terminal->inverse_enabled);
    terminal->cursor_col++;
    if (terminal->cursor_col > line_len) {
        terminal->lines[terminal->cursor_row][terminal->cursor_col] = 0;
    }
    terminal_wake_cursor(terminal);
}

void solar_os_terminal_put_printable(solar_os_terminal_t *terminal, char ch)
{
    solar_os_terminal_put_codepoint(terminal, (unsigned char)ch);
}

void solar_os_terminal_put_char(solar_os_terminal_t *terminal, char ch)
{
    if (terminal == NULL) {
        return;
    }

    switch (ch) {
    case '\r':
        terminal_return_to_live(terminal);
        terminal->cursor_col = 0;
        terminal_wake_cursor(terminal);
        break;
    case '\n':
        solar_os_terminal_newline(terminal);
        break;
    case '\b':
        solar_os_terminal_backspace(terminal);
        break;
    case '\t':
        do {
            solar_os_terminal_put_printable(terminal, ' ');
        } while ((terminal->cursor_col % 4) != 0);
        break;
    default:
        if (terminal_is_printable(ch)) {
            solar_os_terminal_put_printable(terminal, ch);
        }
        break;
    }
}

void solar_os_terminal_utf8_reset(solar_os_terminal_t *terminal)
{
    if (terminal) terminal->utf8_length = 0;
}

void solar_os_terminal_put_utf8_byte(solar_os_terminal_t *terminal, uint8_t byte)
{
    if (!terminal) return;

    if (terminal->utf8_length && (byte & 0xc0U) != 0x80U) {
        terminal->utf8_length = 0;
        solar_os_terminal_put_codepoint(terminal, '?');
    }
    if (!terminal->utf8_length) {
        if (byte < 0x80U) {
            solar_os_terminal_put_char(terminal, (char)byte);
            return;
        }
        terminal->utf8_expected = solar_os_ui_utf8_sequence_length(byte);
        if (!terminal->utf8_expected) {
            solar_os_terminal_put_codepoint(terminal, '?');
            return;
        }
    }

    terminal->utf8_bytes[terminal->utf8_length++] = (char)byte;
    if (terminal->utf8_length == terminal->utf8_expected) {
        uint32_t codepoint;
        const size_t decoded = solar_os_ui_utf8_decode_checked(
            terminal->utf8_bytes, terminal->utf8_length, &codepoint);
        terminal->utf8_length = 0;
        solar_os_terminal_put_codepoint(terminal, decoded ? codepoint : '?');
    }
}

void solar_os_terminal_write_utf8(solar_os_terminal_t *terminal, const char *text)
{
    for (const unsigned char *p = (const unsigned char *)text; p != NULL && *p != '\0'; p++) {
        solar_os_terminal_put_utf8_byte(terminal, *p);
    }
}

void solar_os_terminal_write(solar_os_terminal_t *terminal, const char *text)
{
    for (const char *p = text; p != NULL && *p != '\0'; p++) {
        solar_os_terminal_put_char(terminal, *p);
    }
}

void solar_os_terminal_writeln(solar_os_terminal_t *terminal, const char *text)
{
    solar_os_terminal_write(terminal, text);
    solar_os_terminal_put_char(terminal, '\n');
}

void solar_os_terminal_printf(solar_os_terminal_t *terminal, const char *fmt, ...)
{
    char buffer[160];
    va_list args;

    va_start(args, fmt);
    vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);

    solar_os_terminal_write(terminal, buffer);
}

void solar_os_terminal_set_bold(solar_os_terminal_t *terminal, bool enabled)
{
    if (terminal == NULL) {
        return;
    }

    terminal->bold_enabled = enabled;
}

bool solar_os_terminal_bold(const solar_os_terminal_t *terminal)
{
    return terminal != NULL && terminal->bold_enabled;
}

void solar_os_terminal_set_italic(solar_os_terminal_t *terminal, bool enabled)
{
    if (terminal == NULL) {
        return;
    }

    terminal->italic_enabled = enabled;
}

bool solar_os_terminal_italic(const solar_os_terminal_t *terminal)
{
    return terminal != NULL && terminal->italic_enabled;
}

void solar_os_terminal_set_underline(solar_os_terminal_t *terminal, bool enabled)
{
    if (terminal == NULL) {
        return;
    }

    terminal->underline_enabled = enabled;
}

bool solar_os_terminal_underline(const solar_os_terminal_t *terminal)
{
    return terminal != NULL && terminal->underline_enabled;
}

void solar_os_terminal_set_inverse(solar_os_terminal_t *terminal, bool enabled)
{
    if (terminal == NULL) {
        return;
    }

    terminal->inverse_enabled = enabled;
}

bool solar_os_terminal_inverse(const solar_os_terminal_t *terminal)
{
    return terminal != NULL && terminal->inverse_enabled;
}

void solar_os_terminal_write_bold(solar_os_terminal_t *terminal, const char *text)
{
    if (terminal == NULL) {
        return;
    }

    const bool previous = terminal->bold_enabled;
    terminal->bold_enabled = true;
    solar_os_terminal_write(terminal, text);
    terminal->bold_enabled = previous;
}

void solar_os_terminal_writeln_bold(solar_os_terminal_t *terminal, const char *text)
{
    solar_os_terminal_write_bold(terminal, text);
    solar_os_terminal_put_char(terminal, '\n');
}

void solar_os_terminal_printf_bold(solar_os_terminal_t *terminal, const char *fmt, ...)
{
    char buffer[160];
    va_list args;

    va_start(args, fmt);
    vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);

    solar_os_terminal_write_bold(terminal, buffer);
}

static bool terminal_status_bar_equal(const solar_os_status_bar_t *a,
                                      const solar_os_status_bar_t *b)
{
    return a->inbox_unread == b->inbox_unread &&
        a->battery_valid == b->battery_valid &&
        a->battery_percent == b->battery_percent &&
        a->battery_external_power == b->battery_external_power &&
        a->keyboard_count == b->keyboard_count &&
        strcmp(a->keyboard_layout, b->keyboard_layout) == 0 &&
        a->bluetooth_supported == b->bluetooth_supported &&
        a->bluetooth_enabled == b->bluetooth_enabled &&
        a->bluetooth_scanning == b->bluetooth_scanning &&
        a->wifi_started == b->wifi_started &&
        a->wifi_connected == b->wifi_connected &&
        a->wifi_has_ip == b->wifi_has_ip &&
        a->wifi_level == b->wifi_level &&
        a->audio_enabled == b->audio_enabled &&
        a->audio_volume == b->audio_volume &&
        a->time_valid == b->time_valid &&
        a->hour == b->hour &&
        a->minute == b->minute &&
        a->sd_mounted == b->sd_mounted &&
        a->radio_attached == b->radio_attached &&
        a->link_running == b->link_running;
}

void solar_os_terminal_set_status_bar(solar_os_terminal_t *terminal,
                                      const solar_os_status_bar_t *status)
{
    if (terminal == NULL || status == NULL ||
        terminal_status_bar_equal(&terminal->status_bar, status)) {
        return;
    }

    terminal->status_bar = *status;
    solar_os_terminal_mark_dirty(terminal);
}

void solar_os_terminal_get_status_bar(const solar_os_terminal_t *terminal,
                                      solar_os_status_bar_t *status)
{
    if (terminal == NULL || status == NULL) {
        return;
    }

    *status = terminal->status_bar;
}

static void terminal_apply_status_bar_visibility(solar_os_terminal_t *terminal, bool visible)
{
    if (terminal->status_bar_visible == visible) {
        return;
    }

    const size_t previous_rows = terminal_rows(terminal);
    terminal->status_bar_visible = visible;
    terminal_apply_settings(terminal, false);
    const size_t current_rows = terminal_rows(terminal);
    for (size_t row = previous_rows; row < current_rows; row++) {
        solar_os_terminal_clear_line_from(terminal, row, 0);
    }
    solar_os_terminal_mark_dirty(terminal);
}

bool solar_os_terminal_status_bar_visible(const solar_os_terminal_t *terminal)
{
    return terminal != NULL ? terminal->status_bar_visible : true;
}

esp_err_t solar_os_terminal_set_status_bar_visible(solar_os_terminal_t *terminal, bool visible)
{
    if (terminal == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    terminal_apply_status_bar_visibility(terminal, visible);
    return solar_os_terminal_set_status_bar_preference(visible);
}

esp_err_t solar_os_terminal_set_status_bar_visible_transient(solar_os_terminal_t *terminal,
                                                              bool visible)
{
    if (terminal == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    terminal_apply_status_bar_visibility(terminal, visible);
    return ESP_OK;
}

void solar_os_terminal_set_footer(solar_os_terminal_t *terminal,
                                  const char *text)
{
    if (terminal == NULL) {
        return;
    }

    const bool enabled = text != NULL && text[0] != '\0';
    char footer[SOLAR_OS_TERMINAL_MAX_COLS + 1] = {0};
    if (enabled) {
        size_t i = 0;
        while (text[i] != '\0' && i < SOLAR_OS_TERMINAL_MAX_COLS) {
            const unsigned char ch = (unsigned char)text[i];
            footer[i] = ch >= 0x20U && ch <= 0x7eU ? ch : '?';
            i++;
        }
    }
    if (terminal->footer_enabled == enabled &&
        memcmp(terminal->footer, footer, sizeof(footer)) == 0) {
        return;
    }

    const bool geometry_changed = terminal->footer_enabled != enabled;
    const size_t previous_rows = terminal_rows(terminal);
    terminal->footer_enabled = enabled;
    memcpy(terminal->footer, footer, sizeof(terminal->footer));
    if (geometry_changed) {
        terminal_apply_settings(terminal, false);
        const size_t current_rows = terminal_rows(terminal);
        for (size_t row = previous_rows; row < current_rows; row++) {
            solar_os_terminal_clear_line_from(terminal, row, 0);
        }
    }
    solar_os_terminal_mark_dirty(terminal);
}

size_t solar_os_terminal_cursor_col(const solar_os_terminal_t *terminal)
{
    if (terminal == NULL) {
        return 0;
    }

    return terminal->cursor_col;
}

size_t solar_os_terminal_cols(const solar_os_terminal_t *terminal)
{
    return terminal_cols(terminal);
}

size_t solar_os_terminal_cursor_row(const solar_os_terminal_t *terminal)
{
    if (terminal == NULL) {
        return 0;
    }

    return terminal->cursor_row;
}

size_t solar_os_terminal_rows(const solar_os_terminal_t *terminal)
{
    return terminal_rows(terminal);
}

void solar_os_terminal_set_cursor(solar_os_terminal_t *terminal, size_t row, size_t col)
{
    if (terminal == NULL) {
        return;
    }

    const size_t rows = terminal_rows(terminal);
    const size_t cols = terminal_cols(terminal);

    terminal_return_to_live(terminal);
    if (row >= rows) {
        row = rows - 1;
    }
    if (col > cols) {
        col = cols;
    }

    terminal->cursor_row = row;
    terminal->cursor_col = col;
    terminal_wake_cursor(terminal);
}

void solar_os_terminal_set_cursor_visible(solar_os_terminal_t *terminal, bool visible)
{
    if (terminal == NULL || terminal->cursor_visible == visible) {
        return;
    }

    terminal->cursor_visible = visible;
    terminal_wake_cursor(terminal);
}

bool solar_os_terminal_cursor_visible(const solar_os_terminal_t *terminal)
{
    return terminal != NULL && terminal->cursor_visible;
}

void solar_os_terminal_clear_primitives(solar_os_terminal_t *terminal)
{
    if (terminal == NULL || terminal->vrule_count == 0) {
        return;
    }

    terminal->vrule_count = 0;
    solar_os_terminal_mark_dirty(terminal);
}

esp_err_t solar_os_terminal_add_vrule(solar_os_terminal_t *terminal,
                                      size_t row,
                                      size_t col,
                                      size_t height,
                                      uint8_t width,
                                      bool inverse)
{
    if (terminal == NULL || height == 0 || row >= terminal_rows(terminal) ||
        col >= terminal_cols(terminal)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (terminal->vrule_count >= SOLAR_OS_TERMINAL_MAX_VRULES) {
        return ESP_ERR_NO_MEM;
    }

    solar_os_terminal_vrule_t *rule = &terminal->vrules[terminal->vrule_count++];
    rule->row = row;
    rule->col = col;
    rule->height = height;
    rule->width = width == 0 ? 1 : width;
    rule->inverse = inverse;
    solar_os_terminal_mark_dirty(terminal);
    return ESP_OK;
}

void solar_os_terminal_clear_line_from(solar_os_terminal_t *terminal, size_t row, size_t col)
{
    if (terminal == NULL || row >= terminal_rows(terminal) || col > terminal_cols(terminal)) {
        return;
    }

    terminal_return_to_live(terminal);
    if (terminal->bold_enabled ||
        terminal->italic_enabled ||
        terminal->underline_enabled ||
        terminal->inverse_enabled) {
        const size_t cols = terminal_cols(terminal);
        for (size_t i = col; i < cols; i++) {
            terminal->lines[row][i] = ' ';
            terminal_bold_set(terminal->bold[row], i, terminal->bold_enabled);
            terminal_italic_set(terminal->italic[row], i, terminal->italic_enabled);
            terminal_underline_set(terminal->underline[row], i, terminal->underline_enabled);
            terminal_inverse_set(terminal->inverse[row], i, terminal->inverse_enabled);
        }
        terminal->lines[row][cols] = 0;
    } else {
        memset(&terminal->lines[row][col],
               0,
               sizeof(terminal->lines[row][0]) * (SOLAR_OS_TERMINAL_MAX_COLS + 1 - col));
        terminal_bold_clear_from(terminal->bold[row], col);
        terminal_italic_clear_from(terminal->italic[row], col);
        terminal_underline_clear_from(terminal->underline[row], col);
        terminal_inverse_clear_from(terminal->inverse[row], col);
    }
    solar_os_terminal_mark_dirty(terminal);
}

void solar_os_terminal_page_up(solar_os_terminal_t *terminal)
{
    if (terminal == NULL || terminal->scrollback_count == 0) {
        return;
    }

    const size_t rows = terminal_rows(terminal);
    if (terminal->scrollback_count - terminal->scrollback_offset <= rows) {
        terminal->scrollback_offset = terminal->scrollback_count;
    } else {
        terminal->scrollback_offset += rows;
    }
    solar_os_terminal_mark_dirty(terminal);
}

void solar_os_terminal_page_down(solar_os_terminal_t *terminal)
{
    if (terminal == NULL || terminal->scrollback_offset == 0) {
        return;
    }

    const size_t rows = terminal_rows(terminal);
    if (terminal->scrollback_offset <= rows) {
        terminal->scrollback_offset = 0;
    } else {
        terminal->scrollback_offset -= rows;
    }
    solar_os_terminal_mark_dirty(terminal);
}

void solar_os_terminal_scroll_to_live(solar_os_terminal_t *terminal)
{
    terminal_return_to_live(terminal);
}

bool solar_os_terminal_is_scrolled_back(const solar_os_terminal_t *terminal)
{
    return terminal != NULL && terminal->scrollback_offset != 0;
}

uint16_t solar_os_terminal_orientation(const solar_os_terminal_t *terminal)
{
    return terminal != NULL ? terminal->orientation_degrees : 0;
}

static void terminal_apply_geometry(solar_os_terminal_t *terminal);

esp_err_t solar_os_terminal_set_orientation(solar_os_terminal_t *terminal, uint16_t degrees)
{
    if (terminal == NULL || !terminal_orientation_is_valid(degrees)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (terminal->orientation_degrees == degrees) {
        return ESP_OK;
    }

    terminal->orientation_degrees = degrees;
    terminal_apply_geometry(terminal);
    return solar_os_terminal_profile_save_orientation(degrees);
}

esp_err_t solar_os_terminal_set_orientation_transient(solar_os_terminal_t *terminal,
                                                      uint16_t degrees)
{
    if (terminal == NULL || !terminal_orientation_is_valid(degrees)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (terminal->orientation_degrees == degrees) {
        return ESP_OK;
    }

    terminal->orientation_degrees = degrees;
    terminal_apply_geometry(terminal);
    return ESP_OK;
}

solar_os_terminal_font_t solar_os_terminal_font(const solar_os_terminal_t *terminal)
{
    return terminal != NULL ? terminal->font : TERM_DEFAULT_FONT;
}

esp_err_t solar_os_terminal_set_font(solar_os_terminal_t *terminal, solar_os_terminal_font_t font)
{
    if (terminal == NULL ||
        (size_t)font >= sizeof(terminal_font_families) / sizeof(terminal_font_families[0])) {
        return ESP_ERR_INVALID_ARG;
    }
    if (terminal->font == font) {
        return ESP_OK;
    }

    terminal->font = font;
    terminal_apply_settings(terminal, true);
    return solar_os_terminal_profile_save_font(font);
}

esp_err_t solar_os_terminal_set_font_transient(solar_os_terminal_t *terminal,
                                               solar_os_terminal_font_t font)
{
    if (terminal == NULL ||
        (size_t)font >= sizeof(terminal_font_families) / sizeof(terminal_font_families[0])) {
        return ESP_ERR_INVALID_ARG;
    }
    if (terminal->font == font) {
        return ESP_OK;
    }

    terminal->font = font;
    terminal_apply_settings(terminal, true);
    return ESP_OK;
}

const char *solar_os_terminal_font_name(solar_os_terminal_font_t font)
{
    if ((size_t)font >= sizeof(terminal_font_families) / sizeof(terminal_font_families[0])) {
        return "unknown";
    }

    return terminal_font_families[font].name;
}

bool solar_os_terminal_parse_font(const char *name, solar_os_terminal_font_t *font)
{
    if (name == NULL || font == NULL) {
        return false;
    }

    for (size_t i = 0; i < sizeof(terminal_font_families) / sizeof(terminal_font_families[0]); i++) {
        if (strcmp(name, terminal_font_families[i].name) == 0) {
            *font = (solar_os_terminal_font_t)i;
            return true;
        }
    }

    return false;
}

solar_os_terminal_text_size_t solar_os_terminal_text_size(const solar_os_terminal_t *terminal)
{
    return terminal != NULL ? terminal->text_size : TERM_DEFAULT_TEXT_SIZE;
}

esp_err_t solar_os_terminal_set_text_size(solar_os_terminal_t *terminal,
                                          solar_os_terminal_text_size_t text_size)
{
    if (terminal == NULL || !solar_os_terminal_text_size_is_valid(text_size)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (terminal->text_size == text_size) {
        return solar_os_terminal_profile_save_text_size(text_size);
    }

    terminal->text_size = text_size;
    terminal_apply_settings(terminal, true);
    return solar_os_terminal_profile_save_text_size(text_size);
}

esp_err_t solar_os_terminal_set_text_size_transient(solar_os_terminal_t *terminal,
                                                    solar_os_terminal_text_size_t text_size)
{
    if (terminal == NULL || !solar_os_terminal_text_size_is_valid(text_size)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (terminal->text_size == text_size) {
        return ESP_OK;
    }

    terminal->text_size = text_size;
    terminal_apply_settings(terminal, true);
    return ESP_OK;
}

const char *solar_os_terminal_text_size_name(solar_os_terminal_text_size_t text_size)
{
    if (!solar_os_terminal_text_size_is_valid(text_size)) {
        return "unknown";
    }

    return terminal_text_sizes[text_size].name;
}

bool solar_os_terminal_parse_text_size(const char *name, solar_os_terminal_text_size_t *text_size)
{
    if (name == NULL || text_size == NULL) {
        return false;
    }

    if (strcmp(name, "normal") == 0) {
        *text_size = SOLAR_OS_TERMINAL_TEXT_SIZE_14;
        return true;
    }
    if (strcmp(name, "large") == 0) {
        *text_size = SOLAR_OS_TERMINAL_TEXT_SIZE_20;
        return true;
    }

    if (strcmp(name, "5x3") == 0) {
        name = "5";
    } else if (strcmp(name, "7x5") == 0) {
        name = "7";
    }
    for (size_t i = 0; i < sizeof(terminal_text_sizes) / sizeof(terminal_text_sizes[0]); i++) {
        if (terminal_text_sizes[i].name != NULL && strcmp(name, terminal_text_sizes[i].name) == 0) {
            *text_size = (solar_os_terminal_text_size_t)i;
            return true;
        }
    }

    return false;
}

void solar_os_terminal_get_profile(const solar_os_terminal_t *terminal,
                                   solar_os_terminal_profile_t *profile)
{
    if (profile == NULL) {
        return;
    }
    if (terminal == NULL) {
        solar_os_terminal_profile_load_preferences(profile);
        return;
    }

    *profile = (solar_os_terminal_profile_t) {
        .orientation_degrees = terminal->orientation_degrees,
        .scale = terminal->scale ? terminal->scale : 1,
        .font = terminal->font,
        .text_size = terminal->text_size,
        .palette_inverted = terminal->palette_inverted,
        .status_bar_visible = terminal->status_bar_visible,
    };
}

static void terminal_apply_geometry(solar_os_terminal_t *terminal)
{
    const size_t old_rows = terminal->rows;
    const size_t cursor_row = terminal->cursor_row;
    terminal_apply_settings(terminal, false);
    const size_t new_rows = terminal->rows;
    const size_t cursor_col = terminal->cursor_col;
    if (cursor_row >= new_rows) {
        terminal->rows = old_rows;
        for (size_t i = 0; i < cursor_row - new_rows + 1U; i++) scroll_up(terminal);
        terminal->rows = new_rows;
        terminal->cursor_row = new_rows - 1U;
        terminal->cursor_col = cursor_col;
    }
    for (size_t row = old_rows; row < new_rows; row++)
        solar_os_terminal_clear_line_from(terminal, row, 0);
}

esp_err_t solar_os_terminal_apply_profile_transient(
    solar_os_terminal_t *terminal,
    const solar_os_terminal_profile_t *profile)
{
    if (terminal == NULL || !solar_os_terminal_profile_is_valid(profile)) {
        return ESP_ERR_INVALID_ARG;
    }

    terminal->scale = profile->scale ? profile->scale : 1;
    esp_err_t err = solar_os_terminal_set_orientation_transient(
        terminal, profile->orientation_degrees);
    if (err == ESP_OK) {
        err = solar_os_terminal_set_font_transient(terminal, profile->font);
    }
    if (err == ESP_OK) {
        err = solar_os_terminal_set_text_size_transient(terminal, profile->text_size);
    }
    if (err == ESP_OK) {
        err = solar_os_terminal_set_palette_inverted_transient(
            terminal, profile->palette_inverted);
    }
    if (err == ESP_OK) {
        err = solar_os_terminal_set_status_bar_visible_transient(
            terminal, profile->status_bar_visible);
    }
    if (err == ESP_OK) terminal_apply_geometry(terminal);
    return err;
}

bool solar_os_terminal_needs_draw(const solar_os_terminal_t *terminal)
{
    uint32_t epoch;
    solar_os_terminal_cursor_shape_t shape;
    bool blink;
    solar_os_terminal_get_cursor_preference_for_display(terminal != NULL ? terminal->u8g2 : NULL,
                                                       &shape, &blink);
    return terminal != NULL &&
        solar_os_display_terminal_draw_state(terminal->u8g2, &epoch) &&
        (terminal->dirty || terminal->rendered_display_epoch != epoch ||
         terminal->rendered_font_pack_generation != solar_os_font_pack_generation() ||
         terminal->rendered_cursor_shape != shape || terminal->rendered_cursor_blink != blink ||
         terminal->rendered_cursor_on != terminal_cursor_is_drawn(terminal, blink));
}

void solar_os_terminal_invalidate_render(solar_os_terminal_t *terminal)
{
    if (terminal == NULL) {
        return;
    }
    terminal->render_valid = false;
    terminal->dirty = true;
}

static bool terminal_box_segments(uint16_t cell, bool *left, bool *right, bool *up, bool *down)
{
    *left = false;
    *right = false;
    *up = false;
    *down = false;

    switch (cell) {
    case 0x2500:
    case 0x2501:
    case 0x2550:
        *left = true;
        *right = true;
        return true;
    case 0x2502:
    case 0x2503:
    case 0x2551:
        *up = true;
        *down = true;
        return true;
    case 0x250c:
    case 0x250f:
    case 0x2554:
        *right = true;
        *down = true;
        return true;
    case 0x2510:
    case 0x2513:
    case 0x2557:
        *left = true;
        *down = true;
        return true;
    case 0x2514:
    case 0x2517:
    case 0x255a:
        *right = true;
        *up = true;
        return true;
    case 0x2518:
    case 0x251b:
    case 0x255d:
        *left = true;
        *up = true;
        return true;
    case 0x251c:
    case 0x2523:
    case 0x2560:
        *up = true;
        *right = true;
        *down = true;
        return true;
    case 0x2524:
    case 0x252b:
    case 0x2563:
        *left = true;
        *up = true;
        *down = true;
        return true;
    case 0x252c:
    case 0x2533:
    case 0x2566:
        *left = true;
        *right = true;
        *down = true;
        return true;
    case 0x2534:
    case 0x253b:
    case 0x2569:
        *left = true;
        *right = true;
        *up = true;
        return true;
    case 0x253c:
    case 0x254b:
    case 0x256c:
        *left = true;
        *right = true;
        *up = true;
        *down = true;
        return true;
    default:
        return false;
    }
}

static bool terminal_draw_box_cell(u8g2_t *u8g2,
                                   int x,
                                   int y,
                                   int cell_width,
                                   int cell_height,
                                   uint16_t cell)
{
    bool left = false;
    bool right = false;
    bool up = false;
    bool down = false;
    if (!terminal_box_segments(cell, &left, &right, &up, &down)) {
        return false;
    }

    const int mid_x = x + (cell_width / 2);
    const int mid_y = y - (cell_height / 2);
    const int top_y = y - cell_height + 2;
    const int bottom_y = y + 1;
    if (left) {
        solar_os_canvas_hline(u8g2, (u8g2_uint_t)x, (u8g2_uint_t)mid_y, cell_width / 2 + 1);
    }
    if (right) {
        solar_os_canvas_hline(u8g2,
                       (u8g2_uint_t)mid_x,
                       (u8g2_uint_t)mid_y,
                       cell_width - (cell_width / 2));
    }
    if (up && mid_y > top_y) {
        solar_os_canvas_vline(u8g2, (u8g2_uint_t)mid_x, (u8g2_uint_t)top_y, mid_y - top_y + 1);
    }
    if (down && bottom_y > mid_y) {
        solar_os_canvas_vline(u8g2, (u8g2_uint_t)mid_x, (u8g2_uint_t)mid_y, bottom_y - mid_y + 1);
    }
    return true;
}

static bool terminal_draw_block_cell(u8g2_t *u8g2,
                                     int x,
                                     int y,
                                     int cell_width,
                                     int cell_height,
                                     uint16_t cell)
{
    const int top_y = y - cell_height + 2;
    const int half_height = cell_height / 2;

    if (cell >= 0x2581 && cell <= 0x2587) {
        const int fill_height = ((cell_height * (int)(cell - 0x2580)) + 7) / 8;
        solar_os_canvas_box(u8g2,
                     (u8g2_uint_t)x,
                     (u8g2_uint_t)(top_y + cell_height - fill_height),
                     cell_width,
                     fill_height);
        return true;
    }
    if (cell >= 0x2589 && cell <= 0x258f) {
        const int fill_width = ((cell_width * (int)(0x2590 - cell)) + 7) / 8;
        solar_os_canvas_box(u8g2, (u8g2_uint_t)x, (u8g2_uint_t)top_y, fill_width, cell_height);
        return true;
    }

    switch (cell) {
    case 0x2580:
        solar_os_canvas_box(u8g2, (u8g2_uint_t)x, (u8g2_uint_t)top_y, cell_width, half_height);
        return true;
    case 0x2584:
        solar_os_canvas_box(u8g2,
                     (u8g2_uint_t)x,
                     (u8g2_uint_t)(top_y + half_height),
                     cell_width,
                     cell_height - half_height);
        return true;
    case 0x2588:
        solar_os_canvas_box(u8g2, (u8g2_uint_t)x, (u8g2_uint_t)top_y, cell_width, cell_height);
        return true;
    case 0x2590:
        solar_os_canvas_box(u8g2,
                     (u8g2_uint_t)(x + (cell_width / 2)),
                     (u8g2_uint_t)top_y,
                     cell_width - (cell_width / 2),
                     cell_height);
        return true;
    case 0x2594:
        solar_os_canvas_hline(u8g2, (u8g2_uint_t)x, (u8g2_uint_t)top_y, cell_width);
        return true;
    case 0x2595:
        solar_os_canvas_vline(u8g2,
                       (u8g2_uint_t)(x + cell_width - 1),
                       (u8g2_uint_t)top_y,
                       cell_height);
        return true;
    case 0x2591:
    case 0x2592:
    case 0x2593:
        for (int yy = top_y; yy < top_y + cell_height; yy += 2) {
            for (int xx = x + ((yy + cell) & 1); xx < x + cell_width; xx += 2) {
                solar_os_canvas_pixel(u8g2, (u8g2_uint_t)xx, (u8g2_uint_t)yy);
            }
        }
        return true;
    default:
        return false;
    }
}

static uint8_t terminal_apply_polarity(const solar_os_terminal_t *terminal, uint8_t white_bit)
{
    return terminal != NULL ? solar_os_display_canvas_mono_bit(terminal->u8g2,
        terminal->black_is_one, terminal->palette_inverted, white_bit) : white_bit;
}

static void terminal_set_draw_color(const solar_os_terminal_t *terminal,
                                    u8g2_t *u8g2,
                                    uint8_t white_bit)
{
    u8g2_SetDrawColor(u8g2, terminal_apply_polarity(terminal, white_bit));
}

static void terminal_draw_cell(solar_os_terminal_t *terminal,
                               u8g2_t *u8g2,
                               uint8_t text_scale,
                               int x,
                               int y,
                               uint16_t cell,
                               bool bold,
                               bool italic,
                               bool underline,
                               bool inverse)
{
    if (inverse) {
        int top_y = y - terminal->cell_ascent;
        int height = terminal->line_height;
        if (top_y < 0) {
            height += top_y;
            top_y = 0;
        }
        terminal_set_draw_color(terminal, u8g2, 0);
        if (height > 0) {
            solar_os_canvas_box(u8g2,
                         (u8g2_uint_t)x,
                         (u8g2_uint_t)top_y,
                         terminal->char_width,
                         height);
        }
        terminal_set_draw_color(terminal, u8g2, 1);
    } else {
        terminal_set_draw_color(terminal, u8g2, 0);
    }

    if (cell == 0) {
        terminal_set_draw_color(terminal, u8g2, 0);
        return;
    }
    if (terminal_draw_box_cell(u8g2, x, y, terminal->char_width, terminal->line_height, cell) ||
        terminal_draw_block_cell(u8g2, x, y, terminal->char_width, terminal->line_height, cell)) {
        terminal_set_draw_color(terminal, u8g2, 0);
        return;
    }

    const uint8_t *cell_font = terminal_selected_font(terminal, bold, italic);
    u8g2_SetFont(u8g2, cell_font);
    solar_os_font_face_ref_t ref = {0};
    if (cell > 0xffU && !u8g2_IsGlyph(u8g2, cell) &&
        solar_os_font_fallback(cell_font, cell, &ref)) u8g2_SetFont(u8g2, ref.face);
    if (text_scale == 2) {
        (void)solar_os_canvas_glyph_x2(u8g2, (u8g2_uint_t)x, (u8g2_uint_t)y, cell);
    } else {
        (void)solar_os_canvas_glyph(u8g2, (u8g2_uint_t)x, (u8g2_uint_t)y, cell);
    }
    if (ref.face) {
        u8g2_SetFont(u8g2, cell_font);
        solar_os_font_face_release(&ref);
    }
    if (underline) {
        int underline_y = y + 1;
        const int cell_bottom = y - terminal->cell_ascent + terminal->line_height - 1;
        if (underline_y > cell_bottom) underline_y = cell_bottom;
        solar_os_canvas_hline(u8g2,
                       (u8g2_uint_t)x,
                       (u8g2_uint_t)underline_y,
                       terminal->char_width);
    }
    terminal_set_draw_color(terminal, u8g2, 0);
}

static void terminal_draw_line(solar_os_terminal_t *terminal,
                               u8g2_t *u8g2,
                               uint8_t text_scale,
                               u8g2_uint_t y,
                               const solar_os_terminal_cell_t *line,
                               const uint32_t bold[SOLAR_OS_TERMINAL_ATTR_WORDS],
                               const uint32_t italic[SOLAR_OS_TERMINAL_ATTR_WORDS],
                               const uint32_t underline[SOLAR_OS_TERMINAL_ATTR_WORDS],
                               const uint32_t inverse[SOLAR_OS_TERMINAL_ATTR_WORDS])
{
    const size_t line_len = terminal_line_len(terminal, line);

    for (size_t pos = 0; pos < line_len; pos++) {
        const int x = TERM_MARGIN_X + (int)(pos * terminal->char_width);
        terminal_draw_cell(terminal,
                           u8g2,
                           text_scale,
                           x,
                           (int)y,
                           line[pos],
                           bold != NULL && terminal_bold_get(bold, pos),
                           italic != NULL && terminal_italic_get(italic, pos),
                           underline != NULL && terminal_underline_get(underline, pos),
                           inverse != NULL && terminal_inverse_get(inverse, pos));
    }
}

static int terminal_cell_top_y(const solar_os_terminal_t *terminal, size_t row)
{
    return (int)terminal->baseline_offset + (int)(row * terminal->line_height) -
        (int)terminal->cell_ascent;
}

static void terminal_draw_vrules(solar_os_terminal_t *terminal, u8g2_t *u8g2, size_t row)
{
    const size_t rows = terminal_rows(terminal);
    const size_t cols = terminal_cols(terminal);
    const int display_width = solar_os_display_canvas_rect(u8g2).width;
    const int display_height = solar_os_display_canvas_rect(u8g2).height;

    for (size_t i = 0; i < terminal->vrule_count; i++) {
        const solar_os_terminal_vrule_t *rule = &terminal->vrules[i];
        if (rule->row >= rows || rule->col >= cols || rule->height == 0 ||
            row < rule->row || row - rule->row >= rule->height) {
            continue;
        }

        const int width = rule->width == 0 ? 1 : rule->width;
        int x = TERM_MARGIN_X + (int)(rule->col * terminal->char_width) +
            (terminal->char_width / 2) - (width / 2);
        int y = terminal_cell_top_y(terminal, row);
        int height = terminal->line_height;
        if (y < 0) {
            height += y;
            y = 0;
        }
        if (y + height > display_height) {
            height = display_height - y;
        }
        if (height <= 0) {
            continue;
        }
        if (x < 0) {
            x = 0;
        }
        if (x >= display_width) {
            continue;
        }

        int draw_width = width;
        if (x + draw_width > display_width) {
            draw_width = display_width - x;
        }
        if (draw_width <= 0) {
            continue;
        }

        terminal_set_draw_color(terminal, u8g2, rule->inverse ? 1 : 0);
        solar_os_canvas_box(u8g2,
                     (u8g2_uint_t)x,
                     (u8g2_uint_t)y,
                     (u8g2_uint_t)draw_width,
                     (u8g2_uint_t)height);
    }
    terminal_set_draw_color(terminal, u8g2, 0);
}

static int cursor_x_position(solar_os_terminal_t *terminal)
{
    if (terminal == NULL || terminal->cursor_row >= terminal_rows(terminal)) {
        return TERM_MARGIN_X;
    }

    size_t cursor_col = terminal->cursor_col;
    if (cursor_col >= terminal_cols(terminal)) {
        cursor_col = terminal_cols(terminal) - 1U;
    }

    return TERM_MARGIN_X + (int)(cursor_col * terminal->char_width);
}

static const solar_os_terminal_cell_t *terminal_display_line(const solar_os_terminal_t *terminal,
                                                             size_t row,
                                                             const uint32_t **bold,
                                                             const uint32_t **italic,
                                                             const uint32_t **underline,
                                                             const uint32_t **inverse)
{
    static const uint32_t no_attrs[SOLAR_OS_TERMINAL_ATTR_WORDS];
    static const solar_os_terminal_cell_t empty_line[SOLAR_OS_TERMINAL_MAX_COLS + 1];

    if (bold != NULL) {
        *bold = no_attrs;
    }
    if (italic != NULL) {
        *italic = no_attrs;
    }
    if (underline != NULL) {
        *underline = no_attrs;
    }
    if (inverse != NULL) {
        *inverse = no_attrs;
    }
    if (terminal == NULL) {
        return empty_line;
    }

    const size_t history_count = terminal->scrollback_count;
    const size_t offset = terminal->scrollback_offset <= history_count ?
        terminal->scrollback_offset :
        history_count;
    const size_t start = history_count - offset;
    const size_t virtual_index = start + row;

    if (virtual_index < history_count) {
        if (bold != NULL) {
            *bold = scrollback_bold_line(terminal, virtual_index);
        }
        if (italic != NULL) {
            *italic = scrollback_italic_line(terminal, virtual_index);
        }
        if (underline != NULL) {
            *underline = scrollback_underline_line(terminal, virtual_index);
        }
        if (inverse != NULL) {
            *inverse = scrollback_inverse_line(terminal, virtual_index);
        }
        const solar_os_terminal_cell_t *line = scrollback_line(terminal, virtual_index);
        return line != NULL ? line : empty_line;
    }

    const size_t live_row = virtual_index - history_count;
    if (live_row < terminal_rows(terminal)) {
        if (bold != NULL) {
            *bold = terminal->bold[live_row];
        }
        if (italic != NULL) {
            *italic = terminal->italic[live_row];
        }
        if (underline != NULL) {
            *underline = terminal->underline[live_row];
        }
        if (inverse != NULL) {
            *inverse = terminal->inverse[live_row];
        }
        return terminal->lines[live_row];
    }

    return empty_line;
}

static void terminal_draw_status_slash(u8g2_t *u8g2, int x, int y, int width, int height)
{
    if (width <= 0 || height <= 0) {
        return;
    }

    const int denom = width > 1 ? width - 1 : 1;
    for (int px = 0; px < width; px++) {
        const int py = y + ((px * (height - 1)) / denom);
        solar_os_canvas_pixel(u8g2, (u8g2_uint_t)(x + px), (u8g2_uint_t)py);
        if (py + 1 < y + height) {
            solar_os_canvas_pixel(u8g2, (u8g2_uint_t)(x + px), (u8g2_uint_t)(py + 1));
        }
    }
}

static void terminal_draw_diag_down(u8g2_t *u8g2, int x, int y, int width, int height)
{
    if (width <= 0 || height <= 0) {
        return;
    }

    const int denom = width > 1 ? width - 1 : 1;
    for (int px = 0; px < width; px++) {
        const int py = y + ((px * (height - 1)) / denom);
        solar_os_canvas_pixel(u8g2, (u8g2_uint_t)(x + px), (u8g2_uint_t)py);
    }
}

static void terminal_draw_diag_up(u8g2_t *u8g2, int x, int y, int width, int height)
{
    if (width <= 0 || height <= 0) {
        return;
    }

    const int denom = width > 1 ? width - 1 : 1;
    for (int px = 0; px < width; px++) {
        const int py = y + height - 1 - ((px * (height - 1)) / denom);
        solar_os_canvas_pixel(u8g2, (u8g2_uint_t)(x + px), (u8g2_uint_t)py);
    }
}

static void terminal_draw_battery_icon(u8g2_t *u8g2,
                                       int x,
                                       int y,
                                       bool valid,
                                       uint8_t percent)
{
    if (percent > 100) {
        percent = 100;
    }

    solar_os_canvas_frame(u8g2, (u8g2_uint_t)x, (u8g2_uint_t)y, 18, 10);
    solar_os_canvas_box(u8g2, (u8g2_uint_t)(x + 18), (u8g2_uint_t)(y + 3), 2, 4);

    if (!valid) {
        terminal_draw_status_slash(u8g2, x + 2, y + 1, 15, 8);
        return;
    }

    int fill_width = ((int)percent * 14 + 99) / 100;
    if (percent == 0) {
        fill_width = 0;
    }
    if (fill_width > 0) {
        solar_os_canvas_box(u8g2,
                     (u8g2_uint_t)(x + 2),
                     (u8g2_uint_t)(y + 2),
                     (u8g2_uint_t)fill_width,
                     6);
    }
}

static int terminal_inbox_icon_width(u8g2_t *u8g2, uint16_t unread, char count_text[4])
{
    if (unread > 99) {
        strlcpy(count_text, "99+", 4);
    } else {
        snprintf(count_text, 4, "%u", (unsigned)unread);
    }
    return 16 + (int)u8g2_GetStrWidth(u8g2, count_text);
}

static void terminal_draw_inbox_icon(u8g2_t *u8g2,
                                     int x,
                                     int y,
                                     int baseline,
                                     const char *count_text)
{
    solar_os_canvas_frame(u8g2, (u8g2_uint_t)x, (u8g2_uint_t)(y + 1), 14, 10);
    terminal_draw_diag_down(u8g2, x + 1, y + 2, 6, 4);
    terminal_draw_diag_up(u8g2, x + 7, y + 2, 6, 4);
    solar_os_canvas_str(u8g2,
                 (u8g2_uint_t)(x + 16),
                 (u8g2_uint_t)baseline,
                 count_text);
}

static void terminal_draw_plug_icon(u8g2_t *u8g2, int x, int y)
{
    solar_os_canvas_vline(u8g2, (u8g2_uint_t)(x + 5), (u8g2_uint_t)y, 4);
    solar_os_canvas_vline(u8g2, (u8g2_uint_t)(x + 10), (u8g2_uint_t)y, 4);
    solar_os_canvas_hline(u8g2, (u8g2_uint_t)(x + 4), (u8g2_uint_t)(y + 4), 8);
    solar_os_canvas_frame(u8g2, (u8g2_uint_t)(x + 3), (u8g2_uint_t)(y + 4), 10, 7);
    solar_os_canvas_box(u8g2, (u8g2_uint_t)(x + 5), (u8g2_uint_t)(y + 6), 6, 4);
    solar_os_canvas_hline(u8g2, (u8g2_uint_t)(x + 13), (u8g2_uint_t)(y + 7), 4);
    solar_os_canvas_pixel(u8g2, (u8g2_uint_t)(x + 17), (u8g2_uint_t)(y + 8));
    solar_os_canvas_vline(u8g2, (u8g2_uint_t)(x + 18), (u8g2_uint_t)(y + 8), 3);
    solar_os_canvas_hline(u8g2, (u8g2_uint_t)(x + 15), (u8g2_uint_t)(y + 11), 4);
}

static void terminal_draw_keyboard_icon(u8g2_t *u8g2,
                                        int x,
                                        int y,
                                        bool available)
{
    solar_os_canvas_frame(u8g2, (u8g2_uint_t)x, (u8g2_uint_t)(y + 1), 18, 10);
    solar_os_canvas_hline(u8g2, (u8g2_uint_t)(x + 2), (u8g2_uint_t)(y + 4), 14);
    solar_os_canvas_hline(u8g2, (u8g2_uint_t)(x + 2), (u8g2_uint_t)(y + 7), 14);
    for (int key = 0; key < 4; key++) {
        solar_os_canvas_pixel(u8g2, (u8g2_uint_t)(x + 3 + key * 4), (u8g2_uint_t)(y + 3));
        solar_os_canvas_pixel(u8g2, (u8g2_uint_t)(x + 4 + key * 3), (u8g2_uint_t)(y + 6));
    }
    solar_os_canvas_box(u8g2, (u8g2_uint_t)(x + 5), (u8g2_uint_t)(y + 9), 8, 1);

    if (!available) {
        terminal_draw_status_slash(u8g2, x + 1, y + 2, 16, 8);
    }
}

static void terminal_draw_bluetooth_icon(u8g2_t *u8g2, int x, int y,
                                         bool enabled, bool scanning)
{
    solar_os_canvas_vline(u8g2, (u8g2_uint_t)(x + 4), (u8g2_uint_t)y, 11);
    terminal_draw_diag_down(u8g2, x + 4, y, 5, 3);
    terminal_draw_diag_up(u8g2, x, y + 2, 9, 7);
    terminal_draw_diag_down(u8g2, x, y + 2, 9, 7);
    terminal_draw_diag_up(u8g2, x + 4, y + 8, 5, 3);
    if (!enabled) {
        terminal_draw_status_slash(u8g2, x, y + 1, 9, 9);
    } else if (scanning) {
        solar_os_canvas_frame(u8g2, (u8g2_uint_t)(x + 9), (u8g2_uint_t)y, 3, 3);
        terminal_draw_diag_down(u8g2, x + 11, y + 2, 3, 3);
    }
}

static void terminal_draw_wifi_icon(u8g2_t *u8g2,
                                    int x,
                                    int y,
                                    bool started,
                                    bool connected,
                                    bool has_ip,
                                    uint8_t level)
{
    if (level > 3) {
        level = 3;
    }

    const int base_y = y + 11;
    for (int bar = 0; bar < 3; bar++) {
        const int height = 3 + (bar * 3);
        const int bar_x = x + (bar * 5);
        const int bar_y = base_y - height + 1;
        if (connected && has_ip && level > (uint8_t)bar) {
            solar_os_canvas_box(u8g2,
                         (u8g2_uint_t)bar_x,
                         (u8g2_uint_t)bar_y,
                         3,
                         (u8g2_uint_t)height);
        } else {
            solar_os_canvas_frame(u8g2,
                           (u8g2_uint_t)bar_x,
                           (u8g2_uint_t)bar_y,
                           3,
                           (u8g2_uint_t)height);
        }
    }

    if (!started) {
        terminal_draw_status_slash(u8g2, x, y + 2, 13, 9);
    }
}

static void terminal_draw_sd_icon(u8g2_t *u8g2, int x, int y, bool mounted)
{
    solar_os_canvas_hline(u8g2, (u8g2_uint_t)x, (u8g2_uint_t)y, 8);
    terminal_draw_diag_down(u8g2, x + 8, y, 5, 5);
    solar_os_canvas_vline(u8g2, (u8g2_uint_t)(x + 12), (u8g2_uint_t)(y + 4), 7);
    solar_os_canvas_hline(u8g2, (u8g2_uint_t)x, (u8g2_uint_t)(y + 10), 13);
    solar_os_canvas_vline(u8g2, (u8g2_uint_t)x, (u8g2_uint_t)y, 11);

    if (mounted) {
        solar_os_canvas_box(u8g2, (u8g2_uint_t)(x + 3), (u8g2_uint_t)(y + 3), 5, 2);
        solar_os_canvas_hline(u8g2, (u8g2_uint_t)(x + 3), (u8g2_uint_t)(y + 7), 7);
    } else {
        terminal_draw_status_slash(u8g2, x + 1, y + 2, 11, 8);
    }
}

static void terminal_draw_speaker_icon(u8g2_t *u8g2, int x, int y, bool enabled, uint8_t volume)
{
    const bool audible = enabled && volume > 0;
    const uint8_t bars = audible ? (volume > 80 ? 2 : 1) : 0;

    solar_os_canvas_box(u8g2, (u8g2_uint_t)x, (u8g2_uint_t)(y + 5), 3, 4);
    terminal_draw_diag_up(u8g2, x + 3, y + 2, 6, 4);
    terminal_draw_diag_down(u8g2, x + 3, y + 8, 6, 4);
    solar_os_canvas_vline(u8g2, (u8g2_uint_t)(x + 8), (u8g2_uint_t)(y + 2), 10);

    if (bars >= 1) {
        solar_os_canvas_pixel(u8g2, (u8g2_uint_t)(x + 11), (u8g2_uint_t)(y + 4));
        solar_os_canvas_vline(u8g2, (u8g2_uint_t)(x + 12), (u8g2_uint_t)(y + 5), 4);
        solar_os_canvas_pixel(u8g2, (u8g2_uint_t)(x + 11), (u8g2_uint_t)(y + 9));
    }

    if (bars >= 2) {
        solar_os_canvas_pixel(u8g2, (u8g2_uint_t)(x + 15), (u8g2_uint_t)(y + 2));
        solar_os_canvas_vline(u8g2, (u8g2_uint_t)(x + 16), (u8g2_uint_t)(y + 3), 8);
        solar_os_canvas_pixel(u8g2, (u8g2_uint_t)(x + 15), (u8g2_uint_t)(y + 11));
    }

    if (!audible) {
        terminal_draw_status_slash(u8g2, x, y + 2, 17, 9);
    }
}

static void terminal_draw_radio_icon(u8g2_t *u8g2, int x, int y)
{
    solar_os_canvas_pixel(u8g2, (u8g2_uint_t)(x + 2), (u8g2_uint_t)y);
    solar_os_canvas_pixel(u8g2, (u8g2_uint_t)(x + 1), (u8g2_uint_t)(y + 1));
    solar_os_canvas_vline(u8g2, (u8g2_uint_t)x, (u8g2_uint_t)(y + 2), 5);
    solar_os_canvas_pixel(u8g2, (u8g2_uint_t)(x + 1), (u8g2_uint_t)(y + 7));
    solar_os_canvas_pixel(u8g2, (u8g2_uint_t)(x + 2), (u8g2_uint_t)(y + 8));
    solar_os_canvas_pixel(u8g2, (u8g2_uint_t)(x + 12), (u8g2_uint_t)y);
    solar_os_canvas_pixel(u8g2, (u8g2_uint_t)(x + 13), (u8g2_uint_t)(y + 1));
    solar_os_canvas_vline(u8g2, (u8g2_uint_t)(x + 14), (u8g2_uint_t)(y + 2), 5);
    solar_os_canvas_pixel(u8g2, (u8g2_uint_t)(x + 13), (u8g2_uint_t)(y + 7));
    solar_os_canvas_pixel(u8g2, (u8g2_uint_t)(x + 12), (u8g2_uint_t)(y + 8));

    solar_os_canvas_pixel(u8g2, (u8g2_uint_t)(x + 5), (u8g2_uint_t)(y + 1));
    solar_os_canvas_pixel(u8g2, (u8g2_uint_t)(x + 4), (u8g2_uint_t)(y + 2));
    solar_os_canvas_vline(u8g2, (u8g2_uint_t)(x + 3), (u8g2_uint_t)(y + 3), 3);
    solar_os_canvas_pixel(u8g2, (u8g2_uint_t)(x + 4), (u8g2_uint_t)(y + 6));
    solar_os_canvas_pixel(u8g2, (u8g2_uint_t)(x + 5), (u8g2_uint_t)(y + 7));
    solar_os_canvas_pixel(u8g2, (u8g2_uint_t)(x + 9), (u8g2_uint_t)(y + 1));
    solar_os_canvas_pixel(u8g2, (u8g2_uint_t)(x + 10), (u8g2_uint_t)(y + 2));
    solar_os_canvas_vline(u8g2, (u8g2_uint_t)(x + 11), (u8g2_uint_t)(y + 3), 3);
    solar_os_canvas_pixel(u8g2, (u8g2_uint_t)(x + 10), (u8g2_uint_t)(y + 6));
    solar_os_canvas_pixel(u8g2, (u8g2_uint_t)(x + 9), (u8g2_uint_t)(y + 7));

    solar_os_canvas_pixel(u8g2, (u8g2_uint_t)(x + 7), (u8g2_uint_t)(y + 2));
    solar_os_canvas_box(u8g2, (u8g2_uint_t)(x + 6), (u8g2_uint_t)(y + 3), 3, 2);
    solar_os_canvas_vline(u8g2, (u8g2_uint_t)(x + 7), (u8g2_uint_t)(y + 5), 7);
}

static void terminal_draw_link_icon(u8g2_t *u8g2, int x, int y)
{
    static const uint8_t bolt_rows[][2] = {
        {7, 3}, {6, 3}, {6, 2}, {5, 2}, {4, 2}, {2, 5},
        {4, 5}, {5, 2}, {4, 2}, {3, 2}, {2, 2}, {1, 3},
    };
    for (size_t row = 0; row < sizeof(bolt_rows) / sizeof(bolt_rows[0]); row++) {
        solar_os_canvas_hline(u8g2,
                       (u8g2_uint_t)(x + bolt_rows[row][0]),
                       (u8g2_uint_t)(y + (int)row),
                       bolt_rows[row][1]);
    }
}

static void terminal_draw_clock_icon(u8g2_t *u8g2, int x, int y, bool valid)
{
    static const int8_t face[][2] = {
        {0, -4},
        {1, -4},
        {2, -3},
        {3, -2},
        {4, -1},
        {4, 0},
        {4, 1},
        {3, 2},
        {2, 3},
        {1, 4},
        {0, 4},
        {-1, 4},
        {-2, 3},
        {-3, 2},
        {-4, 1},
        {-4, 0},
        {-4, -1},
        {-3, -2},
        {-2, -3},
        {-1, -4},
    };
    const int cx = x + 4;
    const int cy = y + 5;
    for (size_t i = 0; i < sizeof(face) / sizeof(face[0]); i++) {
        solar_os_canvas_pixel(u8g2,
                       (u8g2_uint_t)(cx + face[i][0]),
                       (u8g2_uint_t)(cy + face[i][1]));
    }
    solar_os_canvas_vline(u8g2, (u8g2_uint_t)cx, (u8g2_uint_t)(cy - 3), 4);
    solar_os_canvas_hline(u8g2, (u8g2_uint_t)cx, (u8g2_uint_t)cy, 3);
    if (!valid) {
        terminal_draw_status_slash(u8g2, x, y + 1, 9, 8);
    }
}

static bool terminal_status_icon_fits(int x, int icon_width, int right_limit)
{
    return x + icon_width <= right_limit;
}

static int terminal_draw_radio_link_icons(u8g2_t *u8g2,
                                          int x,
                                          int y,
                                          int right_limit,
                                          bool radio_attached,
                                          bool link_running)
{
    if (radio_attached && terminal_status_icon_fits(x, 15, right_limit)) {
        terminal_draw_radio_icon(u8g2, x, y);
        x += 15 + TERM_STATUS_BAR_ICON_GAP;
    }
    if (link_running && terminal_status_icon_fits(x, 11, right_limit)) {
        terminal_draw_link_icon(u8g2, x, y);
        x += 11 + TERM_STATUS_BAR_ICON_GAP;
    }
    return x;
}

static void terminal_draw_status_bar(solar_os_terminal_t *terminal, u8g2_t *u8g2)
{
    const solar_os_status_bar_t *status = &terminal->status_bar;
    const int width = solar_os_display_canvas_rect(u8g2).width;
    const int height =
        terminal->status_bar_height > 0 ? terminal->status_bar_height : TERM_STATUS_BAR_HEIGHT;

    terminal_set_draw_color(terminal, u8g2, 0);
    solar_os_canvas_box(u8g2, 0, 0, (u8g2_uint_t)width, (u8g2_uint_t)height);

    terminal_set_draw_color(terminal, u8g2, 1);
    const int icon_y = height >= 16 ? 3 : 1;

    u8g2_SetFont(u8g2, u8g2_font_solar_os_default_r_12_tf);
    u8g2_SetFontMode(u8g2, 1);
    u8g2_SetFontPosBaseline(u8g2);

    char time_text[6];
    if (status->time_valid && status->hour < 24 && status->minute < 60) {
        snprintf(time_text,
                 sizeof(time_text),
                 "%02u:%02u",
                 (unsigned)status->hour,
                 (unsigned)status->minute);
    } else {
        strlcpy(time_text, "--:--", sizeof(time_text));
    }

    const int time_width = (int)u8g2_GetStrWidth(u8g2, time_text);
    const int time_x = width - time_width - 4;
    const int clock_x = time_x - 12;
    const bool compact = width <= TERM_STATUS_BAR_COMPACT_MAX_WIDTH;
    const int layout_width = (int)u8g2_GetStrWidth(u8g2, status->keyboard_layout);
    const int layout_x = clock_x - layout_width - TERM_STATUS_BAR_ICON_GAP;
    const bool show_layout = layout_width > 0 && layout_x >= 4;
    const int status_right_limit = show_layout ? layout_x - TERM_STATUS_BAR_ICON_GAP :
        compact && !status->time_valid ? time_x : clock_x;
    char inbox_count_text[4] = {0};
    const int inbox_width = status->inbox_unread > 0
        ? terminal_inbox_icon_width(u8g2, status->inbox_unread, inbox_count_text)
        : 0;
    const int leading_icon_right_limit = compact && inbox_width > 0
        ? status_right_limit - inbox_width - TERM_STATUS_BAR_ICON_GAP
        : status_right_limit;
    int x = 4;
    const int lte_width = terminal->status_lte_connected ? (int)u8g2_GetStrWidth(u8g2, "LTE") : 0;
    const bool show_lte = lte_width > 0 && terminal_status_icon_fits(x, lte_width, leading_icon_right_limit);
    const int pre_lte_right_limit = show_lte
        ? leading_icon_right_limit - lte_width - TERM_STATUS_BAR_ICON_GAP
        : leading_icon_right_limit;

    if (!compact) {
        if (terminal_status_icon_fits(x, 24, pre_lte_right_limit)) {
            if (status->battery_external_power) {
                terminal_draw_plug_icon(u8g2, x, icon_y);
            } else {
                terminal_draw_battery_icon(
                    u8g2, x, icon_y, status->battery_valid, status->battery_percent);
            }
            x += 28;
        }
        if (terminal_status_icon_fits(x, 18, pre_lte_right_limit)) {
            terminal_draw_keyboard_icon(
                u8g2, x, icon_y, status->keyboard_count > 0);
            x += 26;
        }
        if (status->bluetooth_supported && terminal_status_icon_fits(x, 14, pre_lte_right_limit)) {
            terminal_draw_bluetooth_icon(u8g2, x, icon_y,
                                         status->bluetooth_enabled, status->bluetooth_scanning);
            x += 18;
        }
        if (terminal_status_icon_fits(x, 18, pre_lte_right_limit)) {
            terminal_draw_wifi_icon(u8g2,
                                    x,
                                    icon_y,
                                    status->wifi_started,
                                    status->wifi_connected,
                                    status->wifi_has_ip,
                                    status->wifi_level);
            x += 22;
        }
    } else {
        x = terminal_draw_radio_link_icons(
            u8g2, x, icon_y, pre_lte_right_limit,
            status->radio_attached, status->link_running);
        if ((status->battery_external_power || status->battery_valid) &&
            terminal_status_icon_fits(x, 20, pre_lte_right_limit)) {
            if (status->battery_external_power) {
                terminal_draw_plug_icon(u8g2, x, icon_y);
            } else {
                terminal_draw_battery_icon(
                    u8g2, x, icon_y, true, status->battery_percent);
            }
            x += 20 + TERM_STATUS_BAR_ICON_GAP;
        }

        if (terminal_status_icon_fits(x, 18, pre_lte_right_limit)) {
            terminal_draw_keyboard_icon(
                u8g2, x, icon_y, status->keyboard_count > 0);
            x += 18 + TERM_STATUS_BAR_ICON_GAP;
        }
        if (status->bluetooth_supported &&
            terminal_status_icon_fits(x, 14, pre_lte_right_limit)) {
            terminal_draw_bluetooth_icon(u8g2, x, icon_y,
                                         status->bluetooth_enabled, status->bluetooth_scanning);
            x += 14 + TERM_STATUS_BAR_ICON_GAP;
        }

        if (status->wifi_started &&
            terminal_status_icon_fits(x, 13, pre_lte_right_limit)) {
            terminal_draw_wifi_icon(u8g2,
                                    x,
                                    icon_y,
                                    true,
                                    status->wifi_connected,
                                    status->wifi_has_ip,
                                    status->wifi_level);
            x += 13 + TERM_STATUS_BAR_ICON_GAP;
        }

    }

    if (show_lte && terminal_status_icon_fits(x, lte_width, leading_icon_right_limit)) {
        solar_os_canvas_str(u8g2, (u8g2_uint_t)x, (u8g2_uint_t)(height - 3), "LTE");
        x += lte_width + TERM_STATUS_BAR_ICON_GAP;
    }
    const int speaker_width = compact ? 17 : 20;
    if ((!compact || (status->audio_enabled && status->audio_volume > 0)) &&
        terminal_status_icon_fits(x, speaker_width, leading_icon_right_limit)) {
        terminal_draw_speaker_icon(u8g2, x, icon_y, status->audio_enabled, status->audio_volume);
        x += speaker_width + TERM_STATUS_BAR_ICON_GAP;
    }
    if (!compact) {
        x = terminal_draw_radio_link_icons(
            u8g2, x, icon_y, leading_icon_right_limit,
            status->radio_attached, status->link_running);
    }

    if ((!compact || status->sd_mounted) && x + 15 < leading_icon_right_limit) {
        terminal_draw_sd_icon(u8g2, x, icon_y, status->sd_mounted);
        x += 20;
    }
    if (inbox_width > 0 && terminal_status_icon_fits(x, inbox_width, status_right_limit)) {
        terminal_draw_inbox_icon(u8g2, x, icon_y, height - 3, inbox_count_text);
        x += inbox_width + TERM_STATUS_BAR_ICON_GAP;
    }
    if (show_layout) {
        u8g2_DrawStr(u8g2, (u8g2_uint_t)layout_x, (u8g2_uint_t)(height - 3), status->keyboard_layout);
    }
    if ((!compact && x + 10 < clock_x) || (compact && status->time_valid)) {
        terminal_draw_clock_icon(u8g2, clock_x, icon_y, status->time_valid);
    }

    solar_os_canvas_str(u8g2,
                 (u8g2_uint_t)time_x,
                 (u8g2_uint_t)(height - 3),
                 time_text);
    terminal_set_draw_color(terminal, u8g2, 0);
}

static void terminal_draw_footer(solar_os_terminal_t *terminal,
                                 u8g2_t *u8g2,
                                 uint8_t text_scale)
{
    if (terminal == NULL || u8g2 == NULL || !terminal->footer_enabled) {
        return;
    }

    const int display_width = solar_os_display_canvas_rect(u8g2).width;
    const int display_height = solar_os_display_canvas_rect(u8g2).height;
    const int top = display_height - terminal->line_height;
    const int baseline = top + terminal->cell_ascent;
    terminal_set_draw_color(terminal, u8g2, 0);
    solar_os_canvas_box(u8g2,
                 0,
                 (u8g2_uint_t)(top > 0 ? top : 0),
                 (u8g2_uint_t)display_width,
                 terminal->line_height);

    const size_t len = strnlen(terminal->footer, SOLAR_OS_TERMINAL_MAX_COLS);
    for (size_t pos = 0; pos < len; pos++) {
        const int x = TERM_MARGIN_X + (int)(pos * terminal->char_width);
        if (x >= display_width) {
            break;
        }
        terminal_draw_cell(terminal,
                           u8g2,
                           text_scale,
                           x,
                           baseline,
                           terminal->footer[pos],
                           false,
                           false,
                           false,
                           true);
    }
    terminal_set_draw_color(terminal, u8g2, 0);
}

static uint32_t terminal_render_hash_bytes(uint32_t hash,
                                           const void *data,
                                           size_t size)
{
    const uint8_t *bytes = data;
    for (size_t i = 0; i < size; i++) {
        hash = (hash ^ bytes[i]) * UINT32_C(16777619);
    }
    return hash;
}

static uint32_t terminal_render_hash_value(uint32_t hash, uint32_t value)
{
    return terminal_render_hash_bytes(hash, &value, sizeof(value));
}

static uint32_t terminal_render_profile_hash(const solar_os_terminal_t *terminal,
                                             const u8g2_t *u8g2)
{
    uint32_t hash = UINT32_C(2166136261);
    hash = terminal_render_hash_value(hash, terminal->orientation_degrees);
    hash = terminal_render_hash_value(hash, (uint32_t)terminal->font);
    hash = terminal_render_hash_value(hash, (uint32_t)terminal->text_size);
    hash = terminal_render_hash_value(hash, terminal->palette_inverted);
    hash = terminal_render_hash_value(hash, terminal->black_is_one);
    hash = terminal_render_hash_value(hash, terminal->status_bar_visible);
    hash = terminal_render_hash_value(hash, terminal->footer_enabled);
    hash = terminal_render_hash_value(hash, terminal->rows);
    hash = terminal_render_hash_value(hash, terminal->cols);
    hash = terminal_render_hash_value(hash, terminal->char_width);
    hash = terminal_render_hash_value(hash, terminal->line_height);
    hash = terminal_render_hash_value(hash, terminal->cell_ascent);
    hash = terminal_render_hash_value(hash, terminal->baseline_offset);
    hash = terminal_render_hash_value(hash, solar_os_display_canvas_rect(u8g2).width);
    return terminal_render_hash_value(hash, solar_os_display_canvas_rect(u8g2).height);
}

static uint32_t terminal_render_row_hash(const solar_os_terminal_t *terminal,
                                         size_t row,
                                         bool cursor_on,
                                         solar_os_terminal_cursor_shape_t cursor_shape)
{
    const uint32_t *bold = NULL;
    const uint32_t *italic = NULL;
    const uint32_t *underline = NULL;
    const uint32_t *inverse = NULL;
    const solar_os_terminal_cell_t *line = terminal_display_line(
        terminal, row, &bold, &italic, &underline, &inverse);
    const size_t cols = terminal_cols(terminal);
    const size_t attr_words = (cols + 31U) / 32U;
    uint32_t hash = UINT32_C(2166136261);
    hash = terminal_render_hash_bytes(
        hash, line, cols * sizeof(solar_os_terminal_cell_t));
    hash = terminal_render_hash_bytes(hash, bold, attr_words * sizeof(uint32_t));
    hash = terminal_render_hash_bytes(hash, italic, attr_words * sizeof(uint32_t));
    hash = terminal_render_hash_bytes(hash, underline, attr_words * sizeof(uint32_t));
    hash = terminal_render_hash_bytes(hash, inverse, attr_words * sizeof(uint32_t));

    for (size_t i = 0; i < terminal->vrule_count; i++) {
        const solar_os_terminal_vrule_t *rule = &terminal->vrules[i];
        if (row >= rule->row && row < rule->row + rule->height) {
            hash = terminal_render_hash_value(hash, (uint32_t)rule->row);
            hash = terminal_render_hash_value(hash, (uint32_t)rule->col);
            hash = terminal_render_hash_value(hash, (uint32_t)rule->height);
            hash = terminal_render_hash_value(hash, rule->width);
            hash = terminal_render_hash_value(hash, rule->inverse);
        }
    }
    if (cursor_on && terminal->cursor_row == row) {
        hash = terminal_render_hash_value(hash, UINT32_C(0xc0750a));
        hash = terminal_render_hash_value(hash, (uint32_t)terminal->cursor_col);
        hash = terminal_render_hash_value(hash, (uint32_t)cursor_shape);
    }
    return hash;
}

static uint32_t terminal_render_status_hash(const solar_os_terminal_t *terminal)
{
    uint32_t hash = UINT32_C(2166136261);
    hash = terminal_render_hash_value(hash, terminal->status_bar_visible);
    hash = terminal_render_hash_value(hash, terminal->status_lte_connected);
    const solar_os_status_bar_t *status = &terminal->status_bar;
    hash = terminal_render_hash_value(hash, status->inbox_unread);
    hash = terminal_render_hash_value(hash, status->battery_valid);
    hash = terminal_render_hash_value(hash, status->battery_percent);
    hash = terminal_render_hash_value(hash, status->battery_external_power);
    hash = terminal_render_hash_value(hash, status->keyboard_count);
    hash = terminal_render_hash_bytes(hash, status->keyboard_layout, sizeof(status->keyboard_layout));
    hash = terminal_render_hash_value(hash, status->bluetooth_supported);
    hash = terminal_render_hash_value(hash, status->bluetooth_enabled);
    hash = terminal_render_hash_value(hash, status->bluetooth_scanning);
    hash = terminal_render_hash_value(hash, status->wifi_started);
    hash = terminal_render_hash_value(hash, status->wifi_connected);
    hash = terminal_render_hash_value(hash, status->wifi_has_ip);
    hash = terminal_render_hash_value(hash, status->wifi_level);
    hash = terminal_render_hash_value(hash, status->audio_enabled);
    hash = terminal_render_hash_value(hash, status->audio_volume);
    hash = terminal_render_hash_value(hash, status->time_valid);
    hash = terminal_render_hash_value(hash, status->hour);
    hash = terminal_render_hash_value(hash, status->minute);
    hash = terminal_render_hash_value(hash, status->sd_mounted);
    hash = terminal_render_hash_value(hash, status->radio_attached);
    return terminal_render_hash_value(hash, status->link_running);
}

static uint32_t terminal_render_footer_hash(const solar_os_terminal_t *terminal)
{
    uint32_t hash = UINT32_C(2166136261);
    hash = terminal_render_hash_value(hash, terminal->footer_enabled);
    return terminal_render_hash_bytes(hash, terminal->footer,
                                      sizeof(terminal->footer));
}

static void terminal_clear_text_row(solar_os_terminal_t *terminal,
                                    u8g2_t *u8g2,
                                    size_t row)
{
    int top = terminal_cell_top_y(terminal, row);
    int height = terminal->line_height;
    const int display_height = solar_os_display_canvas_rect(u8g2).height;
    if (top < 0) {
        height += top;
        top = 0;
    }
    if (top + height > display_height) {
        height = display_height - top;
    }
    if (height <= 0) {
        return;
    }
    terminal_set_draw_color(terminal, u8g2, 1);
    solar_os_canvas_box(u8g2, 0, (u8g2_uint_t)top,
                 solar_os_display_canvas_rect(u8g2).width, (u8g2_uint_t)height);
    terminal_set_draw_color(terminal, u8g2, 0);
}

void solar_os_terminal_draw(solar_os_terminal_t *terminal)
{
    if (terminal == NULL || terminal->u8g2 == NULL) {
        return;
    }

    uint32_t epoch;
    int display_slot;
    if (!solar_os_display_terminal_begin_draw(terminal->u8g2, &epoch, &display_slot)) return;
    const uint32_t font_pack_generation = solar_os_font_pack_generation();
    if (terminal->rendered_display_epoch != epoch ||
        terminal->rendered_font_pack_generation != font_pack_generation) {
        terminal->render_valid = false;
    }

    u8g2_t *u8g2 = terminal->u8g2;

    terminal_apply_settings(terminal, false);
    u8g2_SetFontMode(u8g2, 1);
    u8g2_SetFontPosBaseline(u8g2);
    const uint8_t text_scale = terminal_text_scale(terminal);
    solar_os_terminal_cursor_shape_t cursor_shape;
    bool cursor_blink;
    solar_os_terminal_get_cursor_preference_for_display(u8g2, &cursor_shape, &cursor_blink);
    if (terminal->rendered_cursor_shape != cursor_shape ||
        terminal->rendered_cursor_blink != cursor_blink) terminal_wake_cursor(terminal);
    const bool cursor_on = terminal_cursor_is_drawn(terminal, cursor_blink);
    bool cursor_row_redrawn = false;

    const uint32_t profile_hash = terminal_render_profile_hash(terminal, u8g2);
    const uint32_t status_hash = terminal_render_status_hash(terminal);
    const uint32_t footer_hash = terminal_render_footer_hash(terminal);
    const bool full = !terminal->render_valid ||
        terminal->rendered_profile_hash != profile_hash;
    bool changed = full;
    const solar_os_display_rect_t canvas = solar_os_display_canvas_rect(u8g2);
    solar_os_display_rect_t damage[3] = {
        {canvas.x,canvas.y,canvas.width,0},
        {canvas.x,canvas.y+canvas.height,canvas.width,0},
        {canvas.x,canvas.y+canvas.height-terminal->line_height,canvas.width,0},
    };

    if (full) {
        u8g2_ClearBuffer(u8g2);
        terminal_set_draw_color(terminal, u8g2, 1);
        u8g2_DrawBox(u8g2, 0, 0, u8g2_GetDisplayWidth(u8g2),
                     u8g2_GetDisplayHeight(u8g2));
    }
    if (terminal->status_bar_visible &&
        (full || terminal->rendered_status_hash != status_hash)) {
        terminal_draw_status_bar(terminal, u8g2);
        damage[0].height = terminal->status_bar_height > 0 ? terminal->status_bar_height : TERM_STATUS_BAR_HEIGHT;
        changed = true;
    }
    terminal_set_draw_color(terminal, u8g2, 0);

    for (size_t row = 0; row < terminal_rows(terminal); row++) {
        const uint32_t row_hash = terminal_render_row_hash(terminal, row, cursor_on, cursor_shape);
        if (!full && terminal->rendered_row_hash[row] == row_hash) {
            continue;
        }
        if (!full) {
            terminal_clear_text_row(terminal, u8g2, row);
            int top = terminal_cell_top_y(terminal,row);
            int bottom = top+terminal->line_height;
            if (top < 0) top = 0;
            if (bottom > canvas.height) bottom = canvas.height;
            if (bottom > top) {
                const int previous_bottom = damage[1].height ? damage[1].y+damage[1].height : canvas.y+bottom;
                if (canvas.y+top < damage[1].y) damage[1].y = canvas.y+top;
                const int end = canvas.y+bottom > previous_bottom ? canvas.y+bottom : previous_bottom;
                damage[1].height = end-damage[1].y;
            }
        }
        const int y = terminal->baseline_offset + (int)(row * terminal->line_height);
        const uint32_t *bold = NULL;
        const uint32_t *italic = NULL;
        const uint32_t *underline = NULL;
        const uint32_t *inverse = NULL;
        const solar_os_terminal_cell_t *line =
            terminal_display_line(terminal, row, &bold, &italic, &underline, &inverse);
        terminal_draw_line(terminal,
                           u8g2,
                           text_scale,
                           (u8g2_uint_t)y,
                           line,
                           bold,
                           italic,
                           underline,
                           inverse);
        terminal_draw_vrules(terminal, u8g2, row);
        terminal->rendered_row_hash[row] = row_hash;
        if (row == terminal->cursor_row) cursor_row_redrawn = true;
        changed = true;
    }

    if (terminal->footer_enabled &&
        (full || terminal->rendered_footer_hash != footer_hash)) {
        terminal_draw_footer(terminal, u8g2, text_scale);
        damage[2].height = terminal->line_height;
        changed = true;
    }

    if (cursor_on && cursor_row_redrawn) {
        const int cursor_x = cursor_x_position(terminal);
        const int cursor_top = terminal_cell_top_y(terminal, terminal->cursor_row);
        const size_t cursor_col = terminal->cursor_col < terminal_cols(terminal) ?
            terminal->cursor_col : terminal_cols(terminal) - 1U;
        const bool inverse_cursor =
            terminal->cursor_row < terminal_rows(terminal) &&
            terminal_inverse_get(terminal->inverse[terminal->cursor_row], cursor_col);
        if (cursor_shape == SOLAR_OS_TERMINAL_CURSOR_BLOCK) {
            /* Invert the existing glyph and background together. Only apply
             * after repainting this row; repeated draws must not invert twice. */
            u8g2_SetDrawColor(u8g2, 2);
            solar_os_canvas_box(u8g2, (u8g2_uint_t)cursor_x, (u8g2_uint_t)cursor_top,
                         terminal->char_width, terminal->line_height);
        } else {
            terminal_set_draw_color(terminal, u8g2, inverse_cursor ? 1 : 0);
            solar_os_canvas_hline(u8g2, (u8g2_uint_t)cursor_x,
                           (u8g2_uint_t)(cursor_top + terminal->line_height - 2),
                           terminal->char_width);
        }
        terminal_set_draw_color(terminal, u8g2, 0);
    }

    if (changed) {
        if (full) solar_os_display_present(u8g2, SOLAR_OS_DISPLAY_PRESENT_TEXT);
        else solar_os_display_present_regions(u8g2,SOLAR_OS_DISPLAY_PRESENT_TEXT,damage,3);
    }
    terminal->rendered_profile_hash = profile_hash;
    terminal->rendered_display_epoch = epoch;
    terminal->rendered_font_pack_generation = font_pack_generation;
    terminal->rendered_status_hash = status_hash;
    terminal->rendered_footer_hash = footer_hash;
    terminal->rendered_cursor_on = cursor_on;
    terminal->rendered_cursor_shape = cursor_shape;
    terminal->rendered_cursor_blink = cursor_blink;
    terminal->render_valid = true;
    terminal->dirty = false;
    solar_os_display_terminal_end_draw(display_slot);
}
