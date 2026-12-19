#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "driver/spi_master.h"
#include "esp_err.h"
#include "solar_os_config.h"
#include "solar_os_display_surface.h"
#include "u8g2.h"

#if SOLAR_OS_PACKAGE_DRIVER_DISPLAY_ST7789_I80
#include "esp_lcd_io_i80.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *spi_bus;
    int cs_pin;
    int dc_pin;
    int reset_pin;
    int backlight_pin;
    uint32_t spi_clock_hz;
    uint32_t backlight_pwm_hz;
    uint16_t width;
    uint16_t height;
    uint16_t col_offset;
    uint16_t row_offset;
    uint8_t madctl;
    bool st7796;
    bool st7789;
    bool gc9a01;
    bool ili9488;
    bool invert_color;
    int power_pin;
    bool power_active_high;
    bool backlight_active_high;
    bool backlight_pwm;
    /* >0 selects a single-wire pulse dimmer (AW9364 class) with this many
     * brightness steps instead of plain on/off or PWM on backlight_pin. */
    uint8_t backlight_pulse_steps;
    /* >0 snaps requested brightness to multiples of this percentage before
     * it is applied (e.g. 20 gives five user-facing levels). 0 = no snapping. */
    uint8_t backlight_step_percent;
    const u8g2_cb_t *rotation;
#if SOLAR_OS_PACKAGE_DRIVER_DISPLAY_ST7789_I80
    int i80_wr_pin;
    int i80_data_pins[8];
    uint32_t i80_clock_hz;
#endif
} tft_ili9341_config_t;

struct ili9488_color_cache;

typedef struct {
    spi_device_handle_t spi;
#if SOLAR_OS_PACKAGE_DRIVER_DISPLAY_ST7789_I80
    esp_lcd_i80_bus_handle_t i80_bus;
    esp_lcd_panel_io_handle_t i80_io;
    SemaphoreHandle_t i80_transfers_done;
#endif
    u8g2_t u8g2;
    uint8_t *buffer;
    uint8_t *shadow;
    uint8_t *line_buffer;
    uint8_t *line_buffer_alt;
    uint8_t *frame_scratch;
    struct ili9488_color_cache *color_cache;
    size_t buffer_size;
    size_t shadow_size;
    size_t line_buffer_size;
    size_t frame_scratch_size;
    const uint8_t *indexed_surface_data;
    uint64_t shadow_valid_rows;
    uint16_t foreground_rgb565;
    uint16_t background_rgb565;
    esp_err_t last_error;
    uint8_t backlight_percent;
    bool indexed_surface_valid;
    bool backlight_power;
    tft_ili9341_config_t config;
    u8x8_display_info_t display_info;
    uint16_t tile_width;
    uint16_t tile_height;
    size_t buffer_row_bytes;
} tft_ili9341_t;

esp_err_t tft_ili9341_init(tft_ili9341_t *display,
                           const tft_ili9341_config_t *config);
esp_err_t tft_ili9341_resume(tft_ili9341_t *display);
esp_err_t tft_ili9341_shutdown(tft_ili9341_t *display);
void tft_ili9341_deinit(tft_ili9341_t *display);
u8g2_t *tft_ili9341_get_u8g2(tft_ili9341_t *display);
bool tft_ili9341_backlight_supported(void);
esp_err_t tft_ili9341_get_backlight(const tft_ili9341_t *display, uint8_t *percent);
esp_err_t tft_ili9341_set_backlight(tft_ili9341_t *display, uint8_t percent);
esp_err_t tft_ili9341_set_colors(tft_ili9341_t *display,
                                 uint32_t foreground_rgb888,
                                 uint32_t background_rgb888);
esp_err_t tft_ili9341_present_surface(
    tft_ili9341_t *display,
    const solar_os_display_surface_t *surface);
esp_err_t tft_ili9341_present_frame(
    tft_ili9341_t *display,
    const solar_os_display_raster_t *frame);

#ifdef __cplusplus
}
#endif
