#pragma once

#include "solar_os_terminal.h"
#include "u8g2.h"

/* The saved global choice overrides the display's factory default. */
void solar_os_terminal_get_cursor_preference_for_display(const u8g2_t *u8g2,
    solar_os_terminal_cursor_shape_t *shape, bool *blink);
void solar_os_terminal_get_cursor_preference_for_panel(bool epaper,
    solar_os_terminal_cursor_shape_t *shape, bool *blink);

bool solar_os_terminal_profile_is_valid(const solar_os_terminal_profile_t *profile);
enum {
    SOLAR_OS_TERMINAL_SAVED_TEXT_SIZE = 1U << 0,
    SOLAR_OS_TERMINAL_SAVED_STATUS_BAR = 1U << 1,
};
unsigned solar_os_terminal_profile_load_preferences(solar_os_terminal_profile_t *profile);
void solar_os_terminal_profile_apply_canvas_defaults(solar_os_terminal_profile_t *profile,
    unsigned saved, unsigned width, unsigned height);
uint8_t solar_os_terminal_profile_load_scale(const char *display);
esp_err_t solar_os_terminal_profile_save_scale(const char *display, uint8_t scale);
esp_err_t solar_os_terminal_profile_save_orientation(uint16_t degrees);
uint16_t solar_os_terminal_profile_load_display_orientation(const char *display, uint16_t fallback);
esp_err_t solar_os_terminal_profile_save_display_orientation(const char *display, uint16_t degrees);
esp_err_t solar_os_terminal_profile_save_font(solar_os_terminal_font_t font);
esp_err_t solar_os_terminal_profile_save_text_size(
    solar_os_terminal_text_size_t text_size);
esp_err_t solar_os_terminal_profile_save_palette(bool inverted);
esp_err_t solar_os_terminal_profile_save_status_bar(bool visible);
