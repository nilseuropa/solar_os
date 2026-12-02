#include "solar_os_terminal_preferences.h"
#include "solar_os_terminal_text_sizes.h"
#include <string.h>
#include <stdatomic.h>

#include "nvs.h"
#include "solar_os_board.h"
#include "solar_os_display.h"

#define TERM_NVS_NAMESPACE "terminal"
#define TERM_NVS_ORIENTATION_KEY "orientation"
#define TERM_NVS_FONT_KEY "font"
#define TERM_NVS_TEXT_SIZE_KEY "textsize"
#define TERM_NVS_PALETTE_KEY "palette"
#define TERM_NVS_STATUS_BAR_KEY "statusbar"
#define TERM_NVS_CURSOR_KEY "cursor"

/* Bits: 1 = underscore, 0 = steady. All four saved values, including zero
 * (block/blink), are explicit overrides. Keep an absent preference distinct
 * so defaults can follow each display, even when it registers after a query. */
#define TERM_CURSOR_UNSET 4U
#define TERM_CURSOR_UNLOADED 5U
static atomic_uint cursor_preference = ATOMIC_VAR_INIT(TERM_CURSOR_UNLOADED);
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

#ifndef SOLAR_OS_BOARD_DISPLAY_DEFAULT_SCALE
#define SOLAR_OS_BOARD_DISPLAY_DEFAULT_SCALE 1
#endif

static bool orientation_is_valid(uint16_t degrees)
{
    return degrees == 0 || degrees == 90 || degrees == 180 || degrees == 270;
}

bool solar_os_terminal_profile_is_valid(const solar_os_terminal_profile_t *profile)
{
    return profile != NULL &&
        orientation_is_valid(profile->orientation_degrees) &&
        profile->font >= SOLAR_OS_TERMINAL_FONT_MONO &&
        profile->font <= SOLAR_OS_TERMINAL_FONT_COMPACT &&
        solar_os_terminal_text_size_is_valid(profile->text_size) &&
        profile->scale <= 4;
}

unsigned solar_os_terminal_profile_load_preferences(solar_os_terminal_profile_t *profile)
{
    if (profile == NULL) {
        return 0;
    }

    *profile = (solar_os_terminal_profile_t) {
        .orientation_degrees = SOLAR_OS_BOARD_DISPLAY_DEFAULT_ORIENTATION,
        .font = TERM_DEFAULT_FONT,
        .text_size = TERM_DEFAULT_TEXT_SIZE,
        .palette_inverted = false,
        .status_bar_visible = true,
        .scale = 1,
    };

    nvs_handle_t nvs;
    if (nvs_open(TERM_NVS_NAMESPACE, NVS_READONLY, &nvs) != ESP_OK) {
        return 0;
    }

    unsigned saved = 0;
    uint16_t value = 0;
    if (nvs_get_u16(nvs, TERM_NVS_ORIENTATION_KEY, &value) == ESP_OK &&
        orientation_is_valid(value)) {
        profile->orientation_degrees = value;
    }
    if (nvs_get_u16(nvs, TERM_NVS_FONT_KEY, &value) == ESP_OK &&
        value <= SOLAR_OS_TERMINAL_FONT_COMPACT) {
        profile->font = (solar_os_terminal_font_t)value;
    }
    if (nvs_get_u16(nvs, TERM_NVS_TEXT_SIZE_KEY, &value) == ESP_OK &&
        solar_os_terminal_text_size_is_valid(value)) {
        profile->text_size = (solar_os_terminal_text_size_t)value;
        saved |= SOLAR_OS_TERMINAL_SAVED_TEXT_SIZE;
    }
    if (nvs_get_u16(nvs, TERM_NVS_PALETTE_KEY, &value) == ESP_OK && value <= 1) {
        profile->palette_inverted = value != 0;
    }
    if (nvs_get_u16(nvs, TERM_NVS_STATUS_BAR_KEY, &value) == ESP_OK && value <= 1) {
        profile->status_bar_visible = value != 0;
        saved |= SOLAR_OS_TERMINAL_SAVED_STATUS_BAR;
    }

    nvs_close(nvs);
    return saved;
}

void solar_os_terminal_profile_apply_canvas_defaults(solar_os_terminal_profile_t *profile,
    unsigned saved, unsigned width, unsigned height)
{
    if (!(saved & SOLAR_OS_TERMINAL_SAVED_TEXT_SIZE) && (width <= 128U || height <= 48U)) {
        profile->text_size = SOLAR_OS_TERMINAL_TEXT_SIZE_7;
    }
    if (!(saved & SOLAR_OS_TERMINAL_SAVED_STATUS_BAR) && (height <= 32U || width < 80U)) {
        profile->status_bar_visible = false;
    }
}

static esp_err_t save_u16(const char *key, uint16_t value)
{
    nvs_handle_t nvs;
    esp_err_t ret = nvs_open(TERM_NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (ret != ESP_OK) {
        return ret;
    }

    ret = nvs_set_u16(nvs, key, value);
    if (ret == ESP_OK) {
        ret = nvs_commit(nvs);
    }
    nvs_close(nvs);
    return ret;
}

void solar_os_terminal_get_cursor_preference(solar_os_terminal_cursor_shape_t *shape,
                                              bool *blink)
{
    solar_os_terminal_get_cursor_preference_for_display(NULL, shape, blink);
}

static unsigned load_cursor_preference(void)
{
    unsigned value = atomic_load(&cursor_preference);
    if (value == TERM_CURSOR_UNLOADED) {
        uint16_t saved = TERM_CURSOR_UNSET;
        nvs_handle_t nvs;
        if (nvs_open(TERM_NVS_NAMESPACE, NVS_READONLY, &nvs) == ESP_OK) {
            if (nvs_get_u16(nvs, TERM_NVS_CURSOR_KEY, &saved) != ESP_OK || saved > 3U)
                saved = TERM_CURSOR_UNSET;
            nvs_close(nvs);
        }
        unsigned expected = TERM_CURSOR_UNLOADED;
        atomic_compare_exchange_strong(&cursor_preference, &expected, saved);
        value = atomic_load(&cursor_preference);
    }
    return value;
}

static void cursor_preference_values(unsigned value, bool epaper,
    solar_os_terminal_cursor_shape_t *shape, bool *blink)
{
    if (value == TERM_CURSOR_UNSET) value = epaper ? 1U : 0U;
    if (shape != NULL) *shape = (solar_os_terminal_cursor_shape_t)(value >> 1U);
    if (blink != NULL) *blink = (value & 1U) == 0;
}

void solar_os_terminal_get_cursor_preference_for_display(const u8g2_t *u8g2,
    solar_os_terminal_cursor_shape_t *shape, bool *blink)
{
    unsigned value = load_cursor_preference();
    cursor_preference_values(value, value == TERM_CURSOR_UNSET && solar_os_display_is_epaper(u8g2), shape, blink);
}

void solar_os_terminal_get_cursor_preference_for_panel(bool epaper,
    solar_os_terminal_cursor_shape_t *shape, bool *blink)
{
    cursor_preference_values(load_cursor_preference(), epaper, shape, blink);
}

esp_err_t solar_os_terminal_set_cursor_preference(solar_os_terminal_cursor_shape_t shape,
                                                  bool blink)
{
    if (shape != SOLAR_OS_TERMINAL_CURSOR_BLOCK &&
        shape != SOLAR_OS_TERMINAL_CURSOR_UNDERSCORE) return ESP_ERR_INVALID_ARG;
    const uint16_t value = ((unsigned)shape << 1U) | (blink ? 0U : 1U);
    const esp_err_t err = save_u16(TERM_NVS_CURSOR_KEY, value);
    if (err == ESP_OK) atomic_store(&cursor_preference, value);
    return err;
}

const char *solar_os_terminal_cursor_shape_name(solar_os_terminal_cursor_shape_t shape)
{
    return shape == SOLAR_OS_TERMINAL_CURSOR_UNDERSCORE ? "underscore" : "block";
}

bool solar_os_terminal_parse_cursor_shape(const char *name,
                                          solar_os_terminal_cursor_shape_t *shape)
{
    if (name == NULL || shape == NULL) return false;
    if (strcmp(name, "block") == 0) *shape = SOLAR_OS_TERMINAL_CURSOR_BLOCK;
    else if (strcmp(name, "underscore") == 0) *shape = SOLAR_OS_TERMINAL_CURSOR_UNDERSCORE;
    else return false;
    return true;
}

uint8_t solar_os_terminal_profile_load_scale(const char *display)
{
    if (display == NULL || display[0] == '\0' || strlen(display) > 15U) return 1;
    const uint8_t fallback = !strcmp(display,"display0") ? SOLAR_OS_BOARD_DISPLAY_DEFAULT_SCALE : 1;
    nvs_handle_t nvs;
    uint8_t scale = fallback;
    if (nvs_open("display_scale", NVS_READONLY, &nvs) == ESP_OK) {
        if (nvs_get_u8(nvs, display, &scale) != ESP_OK || scale < 1U || scale > 4U) scale = fallback;
        nvs_close(nvs);
    }
    return scale;
}

esp_err_t solar_os_terminal_profile_save_scale(const char *display, uint8_t scale)
{
    if (display == NULL || display[0] == '\0' || strlen(display) > 15U || scale < 1U || scale > 4U)
        return ESP_ERR_INVALID_ARG;
    if (solar_os_terminal_profile_load_scale(display) == scale) return ESP_OK;
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("display_scale", NVS_READWRITE, &nvs);
    if (err != ESP_OK) return err;
    err = nvs_set_u8(nvs, display, scale);
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    return err;
}

esp_err_t solar_os_terminal_profile_save_orientation(uint16_t degrees)
{
    return solar_os_terminal_profile_save_display_orientation("display0", degrees);
}

uint16_t solar_os_terminal_profile_load_display_orientation(const char *display, uint16_t fallback)
{
    if (!display || !display[0] || strlen(display) > 15U) return fallback;
    const bool primary = strcmp(display, "display0") == 0;
    nvs_handle_t nvs;
    uint16_t value = fallback;
    if (nvs_open(primary ? TERM_NVS_NAMESPACE : "display_orient", NVS_READONLY, &nvs) == ESP_OK) {
        if (nvs_get_u16(nvs, primary ? TERM_NVS_ORIENTATION_KEY : display, &value) != ESP_OK ||
            !orientation_is_valid(value)) value = fallback;
        nvs_close(nvs);
    }
    return value;
}

esp_err_t solar_os_terminal_profile_save_display_orientation(const char *display, uint16_t degrees)
{
    if (!display || !display[0] || strlen(display) > 15U || !orientation_is_valid(degrees))
        return ESP_ERR_INVALID_ARG;
    const bool primary = strcmp(display, "display0") == 0;
    const char *key = primary ? TERM_NVS_ORIENTATION_KEY : display;
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(primary ? TERM_NVS_NAMESPACE : "display_orient", NVS_READWRITE, &nvs);
    if (err != ESP_OK) return err;
    uint16_t previous;
    if (nvs_get_u16(nvs, key, &previous) == ESP_OK && previous == degrees) {
        nvs_close(nvs);
        return ESP_OK;
    }
    err = nvs_set_u16(nvs, key, degrees);
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    return err;
}

esp_err_t solar_os_terminal_profile_save_font(solar_os_terminal_font_t font)
{
    return font >= SOLAR_OS_TERMINAL_FONT_MONO &&
        font <= SOLAR_OS_TERMINAL_FONT_COMPACT ?
        save_u16(TERM_NVS_FONT_KEY, (uint16_t)font) : ESP_ERR_INVALID_ARG;
}

esp_err_t solar_os_terminal_profile_save_text_size(
    solar_os_terminal_text_size_t text_size)
{
    return solar_os_terminal_text_size_is_valid(text_size) ?
        save_u16(TERM_NVS_TEXT_SIZE_KEY, (uint16_t)text_size) : ESP_ERR_INVALID_ARG;
}

esp_err_t solar_os_terminal_profile_save_palette(bool inverted)
{
    return save_u16(TERM_NVS_PALETTE_KEY, inverted ? 1 : 0);
}

esp_err_t solar_os_terminal_profile_save_status_bar(bool visible)
{
    return save_u16(TERM_NVS_STATUS_BAR_KEY, visible ? 1 : 0);
}
