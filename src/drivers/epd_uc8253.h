#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "driver/spi_master.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "u8g2.h"
#include "solar_os_epd.h"
#include "epd_relax.h"

/* LilyGO T-Deck Max GDEQ031T10 3.1-inch monochrome panel. The controller RAM
 * is organized 240 sources by 320 gates; the device mounts the glass rotated
 * to a 320x240 landscape canvas. Reference protocol: LilyGO T-Deck-MAX
 * examples/Elink_paper/GDEQ031T10_Arduino (vendor EPD_W21 library). */
#define EPD_UC8253_PANEL_GDEQ031T10 1U
#define EPD_UC8253_WIDTH 240U
#define EPD_UC8253_HEIGHT 320U
#define EPD_UC8253_ROW_BYTES (EPD_UC8253_WIDTH / 8U)
#define EPD_UC8253_BUFFER_BYTES (EPD_UC8253_ROW_BYTES * EPD_UC8253_HEIGHT)

typedef struct {
    const char *spi_bus;
    int cs_pin, dc_pin, reset_pin, busy_pin, power_pin, frontlight_pin;
    int spi_clock_hz;
    const u8g2_cb_t *rotation;
    unsigned panel;
} epd_uc8253_config_t;

typedef enum {
    EPD_UC8253_REFRESH_AUTO,
    EPD_UC8253_REFRESH_PARTIAL,
    EPD_UC8253_REFRESH_FULL,
} epd_uc8253_refresh_mode_t;

typedef struct epd_uc8253 epd_uc8253_t;
struct epd_uc8253 {
    spi_device_handle_t spi;
    StaticSemaphore_t lock_storage;
    SemaphoreHandle_t lock;
    u8g2_t u8g2;
    uint8_t *buffer, *shadow, *line_buffer;
    esp_err_t last_error;
    epd_uc8253_refresh_mode_t refresh_mode;
    unsigned partial_count;
    solar_os_epd_t epd;
    epd_relax_t relax;
    int dc_pin, reset_pin, busy_pin, power_pin, frontlight_pin;
    uint8_t brightness;
    bool controller_ready, shadow_valid, powered, pins_configured;
    bool suspended, power_state_present;
    char mode_description[512];
};

esp_err_t epd_uc8253_init(epd_uc8253_t *display, const epd_uc8253_config_t *config);
esp_err_t epd_uc8253_refresh(epd_uc8253_t *display);
/* Complete a native full refresh of the live buffer before returning. */
esp_err_t epd_uc8253_present_power_state(epd_uc8253_t *display);
esp_err_t epd_uc8253_set_power_save(epd_uc8253_t *display, bool enabled);
esp_err_t epd_uc8253_set_brightness(epd_uc8253_t *display, uint8_t percent);
void epd_uc8253_deinit(epd_uc8253_t *display);
esp_err_t epd_uc8253_relax(epd_uc8253_t *display, solar_os_display_relax_phase_t phase);
/* Compose a full frame. MONO1 rows are byte-padded, LSB-first, with set bits
 * representing black; coordinates follow rotation. */
esp_err_t epd_uc8253_present_mono_xbm(epd_uc8253_t *display,
                                      const uint8_t *bitmap, size_t bitmap_size,
                                      uint16_t x, uint16_t y, uint16_t width,
                                      uint16_t height, uint16_t stride, bool inverted);
u8g2_t *epd_uc8253_get_u8g2(epd_uc8253_t *display);
const char *epd_uc8253_controller_mode(const epd_uc8253_t *display);
const char *epd_uc8253_controller_mode_values(const epd_uc8253_t *display);
esp_err_t epd_uc8253_set_controller_mode(epd_uc8253_t *display, const char *mode);
