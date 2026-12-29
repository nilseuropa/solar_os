#include "tft_ili9341.h"

#include <string.h>
#include <sys/lock.h>

#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "pwm_port.h"
#include "solar_os_buses.h"
#include "solar_os_vector.h"
#include "solar_os_rgb565.h"
#include "solar_os_indexed_raster.h"
#include "solar_os_memory.h"

#if SOLAR_OS_PACKAGE_DRIVER_DISPLAY_ST7789_I80
#include "esp_lcd_panel_io.h"
#endif

#define ILI9341_RGB565_BLACK 0x0000
#define ILI9341_RGB565_WHITE 0xffff
#define ILI9341_DMA_LINES 4U
#define ILI9488_COMPARE_LINES 8

struct ili9488_color_cache {
  solar_os_display_rect_t bounds;
  uint8_t pixels[];
};

static const char *TAG = "tft_ili9341";
static tft_ili9341_t *active_display;
static _lock_t backlight_lock;
static portMUX_TYPE backlight_pulse_lock = portMUX_INITIALIZER_UNLOCKED;

static uint16_t ili9341_rgb888_to_rgb565(uint32_t rgb888) {
  return (uint16_t)(((rgb888 >> 8) & 0xf800U) | ((rgb888 >> 5) & 0x07e0U) |
                    ((rgb888 >> 3) & 0x001fU));
}

static const u8x8_display_info_t ili9341_display_info_template = {
    .chip_enable_level = 0,
    .chip_disable_level = 1,
    .post_chip_enable_wait_ns = 0,
    .pre_chip_disable_wait_ns = 0,
    .reset_pulse_width_ms = 20,
    .post_reset_wait_ms = 120,
    .sda_setup_time_ns = 0,
    .sck_pulse_width_ns = 0,
    .sck_clock_hz = 40000000,
    .spi_mode = 0,
    .i2c_bus_clock_100kHz = 4,
    .data_setup_time_ns = 0,
    .write_pulse_width_ns = 0,
    .tile_width = 0,
    .tile_height = 0,
    .default_x_offset = 0,
    .flipmode_x_offset = 0,
    .pixel_width = 0,
    .pixel_height = 0,
};

static bool gpio_valid(gpio_num_t pin) {
  return pin >= 0 && pin < GPIO_NUM_MAX;
}

static uint64_t gpio_pin_mask(gpio_num_t pin) {
  return gpio_valid(pin) ? (1ULL << (unsigned)pin) : 0ULL;
}

#if SOLAR_OS_PACKAGE_DRIVER_DISPLAY_ST7789_I80
static bool IRAM_ATTR i80_color_done(esp_lcd_panel_io_handle_t io,
                                     esp_lcd_panel_io_event_data_t *event,
                                     void *context) {
  (void)io;
  (void)event;
  BaseType_t woken = pdFALSE;
  xSemaphoreGiveFromISR((SemaphoreHandle_t)context, &woken);
  return woken == pdTRUE;
}

static esp_err_t ili9341_validate_i80_pins(const tft_ili9341_config_t *config) {
  uint64_t used = 0;
  const int pins[] = {
      config->cs_pin, config->dc_pin, config->i80_wr_pin,
      config->i80_data_pins[0], config->i80_data_pins[1],
      config->i80_data_pins[2], config->i80_data_pins[3],
      config->i80_data_pins[4], config->i80_data_pins[5],
      config->i80_data_pins[6], config->i80_data_pins[7],
      config->reset_pin, config->backlight_pin, config->power_pin,
  };
  for (size_t i = 0; i < sizeof(pins) / sizeof(pins[0]); i++) {
    if (i >= 11U && pins[i] == -1) continue;
    if (!GPIO_IS_VALID_OUTPUT_GPIO(pins[i])) return ESP_ERR_INVALID_ARG;
    const uint64_t bit = 1ULL << pins[i];
    if (used & bit) return ESP_ERR_INVALID_ARG;
    used |= bit;
  }
  return ESP_OK;
}

static esp_err_t ili9341_init_i80(tft_ili9341_t *display) {
  const tft_ili9341_config_t *config = &display->config;
  esp_lcd_i80_bus_config_t bus = {
      .dc_gpio_num = config->dc_pin,
      .wr_gpio_num = config->i80_wr_pin,
      .clk_src = LCD_CLK_SRC_DEFAULT,
      .bus_width = 8,
      .max_transfer_bytes = display->line_buffer_size,
  };
  memcpy(bus.data_gpio_nums, config->i80_data_pins, sizeof(config->i80_data_pins));
  display->i80_transfers_done = xSemaphoreCreateCounting(2, 0);
  if (display->i80_transfers_done == NULL) return ESP_ERR_NO_MEM;
  ESP_RETURN_ON_ERROR(esp_lcd_new_i80_bus(&bus, &display->i80_bus),
                      TAG, "i80 bus init failed");
  const esp_lcd_panel_io_i80_config_t io = {
      .cs_gpio_num = config->cs_pin,
      .pclk_hz = config->i80_clock_hz,
      .trans_queue_depth = 2,
      .on_color_trans_done = i80_color_done,
      .user_ctx = display->i80_transfers_done,
      .lcd_cmd_bits = 8,
      .lcd_param_bits = 8,
      .dc_levels.dc_data_level = 1,
      /* The shared renderer already writes RGB565 high byte first. */
  };
  return esp_lcd_new_panel_io_i80(display->i80_bus, &io, &display->i80_io);
}
#endif

static bool ili9341_transport_ready(const tft_ili9341_t *display) {
#if SOLAR_OS_PACKAGE_DRIVER_DISPLAY_ST7789_I80
  if (display->i80_io != NULL) return true;
#endif
  return display->spi != NULL;
}

static esp_err_t ili9341_tx_byte(tft_ili9341_t *display, uint8_t value) {
  spi_transaction_t transaction = {
      .flags = SPI_TRANS_USE_TXDATA,
      .length = 8,
      .tx_data = {value},
  };

  return spi_device_polling_transmit(display->spi, &transaction);
}

static esp_err_t ili9341_tx_bytes(tft_ili9341_t *display, const uint8_t *data,
                                  size_t length) {
#if SOLAR_OS_PACKAGE_DRIVER_DISPLAY_ST7789_I80
  if (display->i80_io != NULL) {
    ESP_RETURN_ON_ERROR(esp_lcd_panel_io_tx_color(display->i80_io, -1, data, length),
                        TAG, "i80 pixel transmit failed");
    xSemaphoreTake(display->i80_transfers_done, portMAX_DELAY);
    return ESP_OK;
  }
#endif
  while (length > 0) {
    const size_t chunk =
        length > display->line_buffer_size ? display->line_buffer_size : length;
    if (data != display->line_buffer) {
      memcpy(display->line_buffer, data, chunk);
    }

    spi_transaction_t transaction = {
        .length = chunk * 8U,
        .tx_buffer = display->line_buffer,
    };
    ESP_RETURN_ON_ERROR(spi_device_polling_transmit(display->spi, &transaction),
                        TAG, "spi transmit failed");
    data += chunk;
    length -= chunk;
  }

  return ESP_OK;
}

static esp_err_t ili9341_cmd_data(tft_ili9341_t *display, uint8_t command,
                                  const uint8_t *data, size_t length) {
#if SOLAR_OS_PACKAGE_DRIVER_DISPLAY_ST7789_I80
  if (display->i80_io != NULL)
    return esp_lcd_panel_io_tx_param(display->i80_io, command, data, length);
#endif
  ESP_RETURN_ON_ERROR(gpio_set_level(display->config.dc_pin, 0), TAG,
                      "dc command failed");
  ESP_RETURN_ON_ERROR(ili9341_tx_byte(display, command), TAG,
                      "command transmit failed");
  if (length == 0) {
    return ESP_OK;
  }

  ESP_RETURN_ON_ERROR(gpio_set_level(display->config.dc_pin, 1), TAG,
                      "dc data failed");
  return ili9341_tx_bytes(display, data, length);
}

static esp_err_t ili9341_cmd(tft_ili9341_t *display, uint8_t command) {
  return ili9341_cmd_data(display, command, NULL, 0);
}

static esp_err_t ili9341_begin_pixel_write(tft_ili9341_t *display) {
  ESP_RETURN_ON_ERROR(ili9341_cmd(display, 0x2c), TAG, "ram write failed");
#if SOLAR_OS_PACKAGE_DRIVER_DISPLAY_ST7789_I80
  if (display->i80_io != NULL) return ESP_OK;
#endif
  return gpio_set_level(display->config.dc_pin, 1);
}

static bool ili9341_checked_cmd_data(tft_ili9341_t *display, uint8_t command,
                                     const uint8_t *data, size_t length) {
  const esp_err_t err = ili9341_cmd_data(display, command, data, length);
  if (err != ESP_OK) {
    display->last_error = err;
    ESP_LOGE(TAG, "command 0x%02x failed: %s", command, esp_err_to_name(err));
    return false;
  }

  return true;
}

static bool ili9341_checked_cmd(tft_ili9341_t *display, uint8_t command) {
  const esp_err_t err = ili9341_cmd(display, command);
  if (err != ESP_OK) {
    display->last_error = err;
    ESP_LOGE(TAG, "command 0x%02x failed: %s", command, esp_err_to_name(err));
    return false;
  }

  return true;
}

static bool ili9341_backlight_supported(const tft_ili9341_t *display) {
  return display != NULL && gpio_valid(display->config.backlight_pin);
}

static uint8_t ili9341_backlight_duty(const tft_ili9341_t *display,
                                      uint8_t percent) {
  if (percent > 100) {
    percent = 100;
  }
  return display->config.backlight_active_high ? percent
                                               : (uint8_t)(100U - percent);
}

/* Single-wire pulse dimmers have no readback. Hold EN low to reset the
 * counter, then start at full brightness and step down to the target. */
static esp_err_t ili9341_apply_backlight_pulse(tft_ili9341_t *display,
                                               uint8_t percent) {
  const uint8_t steps = display->config.backlight_pulse_steps;
  const gpio_num_t pin = display->config.backlight_pin;
  const uint8_t quantum = display->config.backlight_step_percent;
  if (quantum > 0 && percent > 0) {
    /* Snap to the nearest multiple of the board's step size, never below
     * one step so a nonzero request cannot round down to "off". */
    unsigned snapped = ((unsigned)percent + quantum / 2U) / quantum * quantum;
    if (snapped == 0) snapped = quantum;
    if (snapped > 100) snapped = 100;
    percent = (uint8_t)snapped;
  }
  uint8_t target = 0;
  if (percent > 0) {
    target = (uint8_t)(((unsigned)percent * steps + 50U) / 100U);
    if (target == 0) target = 1;
    if (target > steps) target = steps;
  }
  ESP_RETURN_ON_ERROR(gpio_set_level(pin, 0), TAG, "backlight reset failed");
  /* Hold EN low past the dimmer's 2.5 ms shutdown limit, including on
   * scheduler configurations with a coarse tick. */
  vTaskDelay(pdMS_TO_TICKS(5) + 2U);
  if (target == 0) {
    return ESP_OK;
  }

  /* A task switch while EN is low could turn a dimming pulse into a reset. */
  portENTER_CRITICAL(&backlight_pulse_lock);
  esp_err_t err = gpio_set_level(pin, 1);
  if (err == ESP_OK) {
    esp_rom_delay_us(50);
  }
  for (unsigned step = steps; step > target && err == ESP_OK; step--) {
    err = gpio_set_level(pin, 0);
    if (err != ESP_OK) break;
    esp_rom_delay_us(2);
    err = gpio_set_level(pin, 1);
    esp_rom_delay_us(2);
  }
  portEXIT_CRITICAL(&backlight_pulse_lock);
  return err;
}

static esp_err_t ili9341_apply_backlight(tft_ili9341_t *display,
                                         uint8_t percent) {
  if (!ili9341_backlight_supported(display)) {
    return ESP_ERR_NOT_SUPPORTED;
  }

  if (display->config.backlight_pulse_steps > 0) {
    return ili9341_apply_backlight_pulse(display, percent);
  }
  if (display->config.backlight_pwm) {
    return pwm_port_set(display->config.backlight_pin,
                        display->config.backlight_pwm_hz,
                        ili9341_backlight_duty(display, percent));
  }
  const int active = display->config.backlight_active_high ? 1 : 0;
  return gpio_set_level(display->config.backlight_pin,
                        percent > 0 ? active : !active);
}

static void ili9341_set_backlight_power(tft_ili9341_t *display, bool on) {
  if (display == NULL) {
    return;
  }

  _lock_acquire(&backlight_lock);
  display->backlight_power = on;
  const uint8_t percent = on ? display->backlight_percent : 0;
  const esp_err_t err = ili9341_apply_backlight(display, percent);
  _lock_release(&backlight_lock);
  if (err != ESP_OK && err != ESP_ERR_NOT_SUPPORTED) {
    display->last_error = err;
    ESP_LOGW(TAG, "backlight set failed: %s", esp_err_to_name(err));
  }
}

static esp_err_t ili9341_configure_control_pins(tft_ili9341_t *display) {
  bool gpio_dc = true;
#if SOLAR_OS_PACKAGE_DRIVER_DISPLAY_ST7789_I80
  gpio_dc = display->config.i80_clock_hz == 0;
#endif
  uint64_t pin_mask = 0;
  if (gpio_dc) pin_mask |= gpio_pin_mask(display->config.dc_pin);
  pin_mask |= gpio_pin_mask(display->config.reset_pin);
  pin_mask |= gpio_pin_mask(display->config.backlight_pin);
  pin_mask |= gpio_pin_mask(display->config.power_pin);

  if (pin_mask == 0) {
    return gpio_dc ? ESP_ERR_INVALID_ARG : ESP_OK;
  }

  const gpio_config_t io_config = {
      .pin_bit_mask = pin_mask,
      .mode = GPIO_MODE_OUTPUT,
      .pull_up_en = GPIO_PULLUP_DISABLE,
      .pull_down_en = GPIO_PULLDOWN_DISABLE,
      .intr_type = GPIO_INTR_DISABLE,
  };
  ESP_RETURN_ON_ERROR(gpio_config(&io_config), TAG, "gpio config failed");
  if (display->config.backlight_pulse_steps > 0 &&
      gpio_valid(display->config.backlight_pin)) {
    /* A floating EN is pulled low by the dimmer during automatic light sleep. */
    ESP_RETURN_ON_ERROR(gpio_sleep_sel_dis(display->config.backlight_pin), TAG,
                        "backlight sleep retention failed");
  }
  if (gpio_dc) {
    ESP_RETURN_ON_ERROR(gpio_set_level(display->config.dc_pin, 1), TAG,
                        "dc high failed");
  }
  if (gpio_valid(display->config.reset_pin)) {
    ESP_RETURN_ON_ERROR(gpio_set_level(display->config.reset_pin, 1), TAG,
                        "rst high failed");
  }
  if (gpio_valid(display->config.power_pin)) {
    /* A panel rail can also supply storage and the keyboard (T-Deck). Light
     * sleep must not float it and reset those still-mounted peripherals. */
    ESP_RETURN_ON_ERROR(gpio_sleep_sel_dis(display->config.power_pin), TAG,
                        "panel power sleep retention failed");
    (void)gpio_hold_dis(display->config.power_pin);
    ESP_RETURN_ON_ERROR(
        gpio_set_level(display->config.power_pin,
                       display->config.power_active_high ? 1 : 0),
        TAG, "panel power enable failed");
    vTaskDelay(pdMS_TO_TICKS(10));
  }
  return ESP_OK;
}

static void ili9341_hardware_reset(tft_ili9341_t *display) {
  if (!gpio_valid(display->config.reset_pin)) {
    return;
  }

  gpio_set_level(display->config.reset_pin, 1);
  vTaskDelay(pdMS_TO_TICKS(20));
  gpio_set_level(display->config.reset_pin, 0);
  vTaskDelay(pdMS_TO_TICKS(20));
  gpio_set_level(display->config.reset_pin, 1);
  vTaskDelay(pdMS_TO_TICKS(120));
}

static esp_err_t ili9341_set_window(tft_ili9341_t *display, uint16_t x0,
                                    uint16_t y0, uint16_t x1, uint16_t y1) {
  /* Some glass modules expose a smaller visible area than the controller's
   * addressable GRAM and are wired with a fixed offset into it (e.g. the
   * T-LoRa-Pager's 222x480 ST7796 panel). col_offset/row_offset default to
   * 0 and are a no-op for every other board. */
  x0 = (uint16_t)(x0 + display->config.col_offset);
  x1 = (uint16_t)(x1 + display->config.col_offset);
  y0 = (uint16_t)(y0 + display->config.row_offset);
  y1 = (uint16_t)(y1 + display->config.row_offset);
  const uint8_t col[] = {
      (uint8_t)(x0 >> 8),
      (uint8_t)(x0 & 0xff),
      (uint8_t)(x1 >> 8),
      (uint8_t)(x1 & 0xff),
  };
  const uint8_t row[] = {
      (uint8_t)(y0 >> 8),
      (uint8_t)(y0 & 0xff),
      (uint8_t)(y1 >> 8),
      (uint8_t)(y1 & 0xff),
  };

  ESP_RETURN_ON_ERROR(ili9341_cmd_data(display, 0x2a, col, sizeof(col)), TAG,
                      "set col failed");
  return ili9341_cmd_data(display, 0x2b, row, sizeof(row));
}

/* Renderers retain RGB565; expand only the DMA band sent to an ILI9488.
 * Work backwards so no full RGB666 framebuffer or extra staging copy is needed. */
static void ili9488_expand_rgb565(uint8_t *data, size_t pixels) {
  while (pixels > 0U) {
    const size_t i = --pixels;
    const uint16_t color = ((uint16_t)data[2U * i] << 8U) | data[2U * i + 1U];
    const uint8_t red = (color >> 11U) & 31U;
    const uint8_t green = (color >> 5U) & 63U;
    const uint8_t blue = color & 31U;
    data[3U * i] = (uint8_t)((red << 3U) | ((red >> 2U) & 4U));
    data[3U * i + 1U] = (uint8_t)(green << 2U);
    data[3U * i + 2U] = (uint8_t)((blue << 3U) | ((blue >> 2U) & 4U));
  }
}

static size_t ili9341_wire_row_bytes(const tft_ili9341_t *display, size_t width) {
  return width * (display->config.ili9488 ? 3U : 2U);
}

static void ili9341_fill_line(tft_ili9341_t *display, uint16_t rgb565,
                              size_t pixels) {
  solar_os_vector_fill_rgb565_be(display->line_buffer, rgb565, pixels);
  if (display->config.ili9488) ili9488_expand_rgb565(display->line_buffer, pixels);
}

static esp_err_t ili9341_fill_screen(tft_ili9341_t *display, uint16_t rgb565) {
  ESP_RETURN_ON_ERROR(
      ili9341_set_window(display, 0, 0, display->config.width - 1,
                         display->config.height - 1),
      TAG, "window failed");
  ESP_RETURN_ON_ERROR(ili9341_begin_pixel_write(display), TAG, "fill ram write failed");

  ili9341_fill_line(display, rgb565, display->config.width);
  for (uint16_t row = 0; row < display->config.height; row++) {
    ESP_RETURN_ON_ERROR(ili9341_tx_bytes(display, display->line_buffer,
                                         ili9341_wire_row_bytes(display, display->config.width)),
                        TAG, "fill transmit failed");
  }

  return ESP_OK;
}

static void ili9341_invalidate_shadow(tft_ili9341_t *display) {
  if (display != NULL) {
    display->shadow_valid_rows = 0;
  }
}

static void ili9341_invalidate_color(tft_ili9341_t *display) {
  display->indexed_surface_valid = false;
  if (display->color_cache != NULL) display->color_cache->bounds.width = 0;
}

static bool ili9341_shadow_matches(tft_ili9341_t *display,
                                   const uint8_t *tile_data, uint8_t x_pos,
                                   uint8_t y_pos, uint8_t count) {
  if (display == NULL || display->shadow == NULL ||
      display->shadow_size != display->buffer_size || tile_data == NULL ||
      y_pos >= display->tile_height || x_pos >= display->tile_width ||
      count == 0 || x_pos + count > display->tile_width ||
      (display->shadow_valid_rows & (1ULL << y_pos)) == 0) {
    return false;
  }

  const size_t offset =
      ((size_t)y_pos * display->buffer_row_bytes) + ((size_t)x_pos * 8U);
  return memcmp(&display->shadow[offset], tile_data, (size_t)count * 8U) == 0;
}

static void ili9341_shadow_update(tft_ili9341_t *display,
                                  const uint8_t *tile_data, uint8_t x_pos,
                                  uint8_t y_pos, uint8_t count) {
  if (display == NULL || display->shadow == NULL ||
      display->shadow_size != display->buffer_size || tile_data == NULL ||
      y_pos >= display->tile_height || x_pos >= display->tile_width ||
      count == 0 || x_pos + count > display->tile_width) {
    return;
  }

  const size_t offset =
      ((size_t)y_pos * display->buffer_row_bytes) + ((size_t)x_pos * 8U);
  const bool row_was_valid =
      (display->shadow_valid_rows & (1ULL << y_pos)) != 0U;
  memcpy(&display->shadow[offset], tile_data, (size_t)count * 8U);
  if (row_was_valid || (x_pos == 0U && count == display->tile_width)) {
    display->shadow_valid_rows |= (1ULL << y_pos);
  }
}

static void ili9341_line_from_tile(tft_ili9341_t *display,
                                   const uint8_t *tile_data, int row,
                                   int width, uint8_t *output) {
  solar_os_vector_expand_1bpp_to_rgb565_be(
      output, tile_data, (unsigned)row,
      display->foreground_rgb565, display->background_rgb565, (size_t)width);
}

typedef void (*ili9341_line_renderer_t)(tft_ili9341_t *display,
                                        const void *context,
                                        uint16_t row,
                                        uint16_t width,
                                        uint8_t *output);

static esp_err_t ili9341_transmit_rendered_lines(
    tft_ili9341_t *display, uint16_t width, uint16_t height,
    ili9341_line_renderer_t render, const void *context) {
  spi_transaction_t transactions[2] = {0};
  uint8_t *line_buffers[2] = {
      display->line_buffer,
      display->line_buffer_alt,
  };
  const size_t row_bytes = ili9341_wire_row_bytes(display, width);
  size_t rows_per_buffer = display->line_buffer_size / row_bytes;
  if (rows_per_buffer == 0U) {
    return ESP_ERR_INVALID_SIZE;
  }
  if (rows_per_buffer > height) rows_per_buffer = height;
  size_t queued = 0U;
  size_t batch = 0U;
  esp_err_t transmit_err = ESP_OK;
  for (uint16_t row = 0U; row < height;) {
    const size_t slot = batch & 1U;
    if (queued == 2U) {
#if SOLAR_OS_PACKAGE_DRIVER_DISPLAY_ST7789_I80
      if (display->i80_io != NULL) {
        xSemaphoreTake(display->i80_transfers_done, portMAX_DELAY);
      } else
#endif
      {
        spi_transaction_t *completed = NULL;
        transmit_err = spi_device_get_trans_result(
            display->spi, &completed, portMAX_DELAY);
        if (transmit_err != ESP_OK) {
          break;
        }
      }
      queued--;
    }
    size_t rows = height - row;
    if (rows > rows_per_buffer) rows = rows_per_buffer;
    for (size_t offset = 0U; offset < rows; offset++) {
      render(display, context, (uint16_t)(row + offset), width,
             line_buffers[slot] + offset * (size_t)width * 2U);
    }
    if (display->config.ili9488)
      ili9488_expand_rgb565(line_buffers[slot], rows * width);
#if SOLAR_OS_PACKAGE_DRIVER_DISPLAY_ST7789_I80
    if (display->i80_io != NULL) {
      transmit_err = esp_lcd_panel_io_tx_color(display->i80_io, -1,
                                               line_buffers[slot], rows * row_bytes);
    } else
#endif
    {
      transactions[slot].length = rows * row_bytes * 8U;
      /* ESP-IDF derives the RX length from the TX length. Clear it before
       * reusing a descriptor for a shorter band. */
      transactions[slot].rxlength = 0U;
      transactions[slot].tx_buffer = line_buffers[slot];
      transmit_err = spi_device_queue_trans(
          display->spi, &transactions[slot], portMAX_DELAY);
    }
    if (transmit_err != ESP_OK) {
      break;
    }
    queued++;
    row = (uint16_t)(row + rows);
    batch++;
  }
  while (queued > 0U) {
#if SOLAR_OS_PACKAGE_DRIVER_DISPLAY_ST7789_I80
    if (display->i80_io != NULL) {
      xSemaphoreTake(display->i80_transfers_done, portMAX_DELAY);
    } else
#endif
    {
      spi_transaction_t *completed = NULL;
      const esp_err_t drain_err = spi_device_get_trans_result(
          display->spi, &completed, portMAX_DELAY);
      if (transmit_err == ESP_OK) transmit_err = drain_err;
    }
    queued--;
  }
  return transmit_err;
}

static esp_err_t ili9341_present_window(
    tft_ili9341_t *display, solar_os_display_rect_t area,
    ili9341_line_renderer_t render, const void *context) {
  ESP_RETURN_ON_ERROR(
      ili9341_set_window(display, area.x, area.y, area.x + area.width - 1,
                         area.y + area.height - 1), TAG, "window failed");
  ESP_RETURN_ON_ERROR(ili9341_begin_pixel_write(display), TAG, "ram write failed");
  return ili9341_transmit_rendered_lines(display, area.width, area.height,
                                         render, context);
}

typedef struct {
  uint8_t *pixels;
  size_t stride;
} ili9488_rgb565_lines_t;

static void ili9488_copy_line(tft_ili9341_t *display, const void *context,
                              uint16_t row, uint16_t width, uint8_t *output) {
  (void)display;
  const ili9488_rgb565_lines_t *lines = context;
  memcpy(output, lines->pixels + row * lines->stride, (size_t)width * 2U);
}

typedef struct {
  ili9488_rgb565_lines_t shadow;
  ili9341_line_renderer_t render;
  const void *context;
} ili9488_cached_lines_t;

static void ili9488_render_and_cache(tft_ili9341_t *display,
                                    const void *context, uint16_t row,
                                    uint16_t width, uint8_t *output) {
  const ili9488_cached_lines_t *lines = context;
  lines->render(display, lines->context, row, width, output);
  memcpy(lines->shadow.pixels + row * lines->shadow.stride, output,
         (size_t)width * 2U);
}

static bool ili9488_cache_contains(const struct ili9488_color_cache *cache,
                                   solar_os_display_rect_t area) {
  const solar_os_display_rect_t bounds = cache->bounds;
  return area.x >= bounds.x && area.y >= bounds.y &&
         area.x + area.width <= bounds.x + bounds.width &&
         area.y + area.height <= bounds.y + bounds.height;
}

static solar_os_display_rect_t ili9488_changed_pixels(
    const uint8_t *band, size_t stride, const ili9488_rgb565_lines_t *shadow,
    int x, int width, int height) {
  int left = x + width;
  int right = x;
  int top = height;
  int bottom = 0;
  for (int row = 0; row < height; row++) {
    const uint8_t *current = band + row * stride;
    const uint8_t *previous = shadow->pixels + row * shadow->stride;
    if (memcmp(current + 2 * x, previous + 2 * x, 2 * width) == 0) continue;

    int start = x;
    int end = x + width;
    while (memcmp(current + 2 * start, previous + 2 * start, 2) == 0) start++;
    while (memcmp(current + 2 * (end - 1), previous + 2 * (end - 1), 2) == 0) end--;
    if (start < left) left = start;
    if (end > right) right = end;
    if (row < top) top = row;
    bottom = row + 1;
  }
  if (bottom == 0) return (solar_os_display_rect_t){0};
  return (solar_os_display_rect_t){left, top, right - left, bottom - top};
}

static esp_err_t ili9488_present_color_region(
    tft_ili9341_t *display, solar_os_display_rect_t area, bool compare,
    ili9341_line_renderer_t render, const void *context) {
  struct ili9488_color_cache *cache = display->color_cache;
  const size_t shadow_stride = (size_t)display->config.width * 2U;
  ili9488_rgb565_lines_t shadow = {
      .pixels = cache->pixels + (size_t)area.y * shadow_stride + 2 * area.x,
      .stride = shadow_stride,
  };
  if (!compare) {
    const ili9488_cached_lines_t lines = {shadow, render, context};
    return ili9341_present_window(display, area, ili9488_render_and_cache, &lines);
  }

  uint8_t *band = cache->pixels + shadow_stride * display->config.height;
  const size_t stride = (size_t)area.width * 2U;
  for (int y = 0; y < area.height;) {
    int height = area.height - y;
    if (height > ILI9488_COMPARE_LINES) height = ILI9488_COMPARE_LINES;
    for (int row = 0; row < height; row++) {
      render(display, context, y + row, area.width, band + row * stride);
    }

    /* Join adjacent changed groups while keeping gaps between separate updates. */
    solar_os_display_rect_t run = {0};
    for (int x = 0; x < area.width;) {
      int width = area.width - x;
      if (width > 8) width = 8;
      const solar_os_display_rect_t changed =
          ili9488_changed_pixels(band, stride, &shadow, x, width, height);
      x += width;
      if (changed.width > 0) {
        if (run.width == 0) {
          run = changed;
        } else {
          const int bottom = run.y + run.height;
          const int changed_bottom = changed.y + changed.height;
          if (changed.y < run.y) run.y = changed.y;
          run.height = (bottom > changed_bottom ? bottom : changed_bottom) - run.y;
          run.width = changed.x + changed.width - run.x;
        }
        if (x < area.width) continue;
      }
      if (run.width > 0) {
        const ili9488_rgb565_lines_t lines = {
            .pixels = band + run.y * stride + 2 * run.x,
            .stride = stride,
        };
        const solar_os_display_rect_t window = {
            area.x + run.x, area.y + y + run.y, run.width, run.height,
        };
        ESP_RETURN_ON_ERROR(
            ili9341_present_window(display, window, ili9488_copy_line, &lines),
            TAG, "changed pixels transmit failed");
        uint8_t *previous = shadow.pixels + run.y * shadow.stride + 2 * run.x;
        for (int row = 0; row < run.height; row++) {
          memcpy(previous + row * shadow.stride, lines.pixels + row * stride,
                 (size_t)run.width * 2U);
        }
        run.width = 0;
      }
    }
    shadow.pixels += height * shadow.stride;
    y += height;
  }
  return ESP_OK;
}

typedef struct {
  const uint8_t *data;
} ili9341_tile_lines_t;

static void ili9341_render_tile_line(tft_ili9341_t *display,
                                     const void *context,
                                     uint16_t row,
                                     uint16_t width,
                                     uint8_t *output) {
  const ili9341_tile_lines_t *tile = context;
  ili9341_line_from_tile(display, tile->data, row, width, output);
}

static esp_err_t ili9341_draw_tile_run(tft_ili9341_t *display,
                                      const uint8_t *tile_data,
                                      uint8_t x_pos, uint8_t y_pos,
                                      uint8_t count) {
  if (display == NULL || tile_data == NULL || count == 0U) {
    return ESP_OK;
  }
  if (x_pos >= display->tile_width || y_pos >= display->tile_height) {
    return ESP_OK;
  }
  if (x_pos + count > display->tile_width) {
    count = display->tile_width - x_pos;
  }
  if (count == 0) {
    return ESP_OK;
  }
  const uint16_t x = (uint16_t)x_pos * 8U;
  const uint16_t y = (uint16_t)y_pos * 8U;
  uint16_t width = (uint16_t)count * 8U;
  uint16_t height = 8;
  if (x + width > display->config.width) {
    width = display->config.width - x;
  }
  if (y + height > display->config.height) {
    height = display->config.height - y;
  }
  if (width == 0 || height == 0) {
    return ESP_OK;
  }

  ili9341_invalidate_color(display);
  const ili9341_tile_lines_t lines = {.data = tile_data};
  const solar_os_display_rect_t area = {x, y, width, height};
  const esp_err_t err = ili9341_present_window(display, area,
      ili9341_render_tile_line, &lines);
  if (err != ESP_OK) {
    display->shadow_valid_rows &= ~(UINT64_C(1) << y_pos);
    return err;
  }

  ili9341_shadow_update(display, tile_data, x_pos, y_pos, count);
  return ESP_OK;
}

static esp_err_t ili9341_draw_tile(tft_ili9341_t *display,
                                   const u8x8_tile_t *tile) {
  if (display == NULL || tile == NULL || tile->tile_ptr == NULL ||
      tile->cnt == 0) {
    return ESP_OK;
  }
  if (tile->x_pos >= display->tile_width ||
      tile->y_pos >= display->tile_height) {
    return ESP_OK;
  }

  uint8_t count = tile->cnt;
  if (tile->x_pos + count > display->tile_width) {
    count = display->tile_width - tile->x_pos;
  }

  /* U8g2 submits a complete tile row.  Plan changed runs before opening a
   * controller window so one changed glyph does not upload the full width. */
  uint8_t offset = 0;
  while (offset < count) {
    while (offset < count &&
           ili9341_shadow_matches(display, tile->tile_ptr + (size_t)offset * 8U,
                                  (uint8_t)(tile->x_pos + offset), tile->y_pos,
                                  1U)) {
      offset++;
    }
    if (offset >= count) {
      break;
    }
    const uint8_t first = offset;
    while (offset < count &&
           !ili9341_shadow_matches(display, tile->tile_ptr + (size_t)offset * 8U,
                                   (uint8_t)(tile->x_pos + offset), tile->y_pos,
                                   1U)) {
      offset++;
    }
    ESP_RETURN_ON_ERROR(
        ili9341_draw_tile_run(display,
                              tile->tile_ptr + (size_t)first * 8U,
                              (uint8_t)(tile->x_pos + first), tile->y_pos,
                              (uint8_t)(offset - first)),
        TAG, "tile run failed");
  }
  return ESP_OK;
}

static bool ili9341_surface_tile_dirty(
    const solar_os_display_surface_t *surface,
    uint16_t tile_x,
    uint16_t tile_y) {
  const size_t offset = (size_t)tile_y * surface->dirty_stride +
                        (size_t)(tile_x >> 3U);
  return offset < surface->dirty_size &&
         (surface->dirty_tiles[offset] &
          (uint8_t)(1U << (tile_x & 7U))) != 0;
}

static void ili9341_surface_native_to_logical(
    const solar_os_display_surface_t *surface, uint16_t native_x,
    uint16_t native_y, uint16_t *x, uint16_t *y) {
  switch (surface->rotation) {
    case SOLAR_OS_DISPLAY_ROTATION_90:
      *x = native_y;
      *y = (uint16_t)(surface->native_width - 1U - native_x);
      break;
    case SOLAR_OS_DISPLAY_ROTATION_180:
      *x = (uint16_t)(surface->native_width - 1U - native_x);
      *y = (uint16_t)(surface->native_height - 1U - native_y);
      break;
    case SOLAR_OS_DISPLAY_ROTATION_270:
      *x = (uint16_t)(surface->native_height - 1U - native_y);
      *y = native_x;
      break;
    case SOLAR_OS_DISPLAY_ROTATION_0:
    default:
      *x = native_x;
      *y = native_y;
      break;
  }
}

static void ili9341_line_from_index8(
    tft_ili9341_t *display, const solar_os_display_surface_t *surface,
    uint16_t x_start, uint16_t y, uint16_t width, uint8_t *output) {
  (void)display;
  uint16_t first_x = 0U;
  uint16_t first_y = 0U;
  ili9341_surface_native_to_logical(surface, x_start, y, &first_x, &first_y);
  int logical_x = first_x;
  int logical_y = first_y;
  int step_x = 0;
  int step_y = 0;
  switch (surface->rotation) {
    case SOLAR_OS_DISPLAY_ROTATION_90:
      step_y = -1;
      break;
    case SOLAR_OS_DISPLAY_ROTATION_180:
      step_x = -1;
      break;
    case SOLAR_OS_DISPLAY_ROTATION_270:
      step_y = 1;
      break;
    case SOLAR_OS_DISPLAY_ROTATION_0:
    default:
      step_x = 1;
      break;
  }
  for (uint16_t column = 0; column < width; column++) {
    const uint8_t palette_index =
        surface->data[(size_t)logical_y * surface->stride + logical_x];
    const uint16_t rgb565 = surface->palette_rgb565[palette_index];
    output[(size_t)column * 2U] = (uint8_t)(rgb565 >> 8U);
    output[(size_t)column * 2U + 1U] = (uint8_t)rgb565;
    logical_x += step_x;
    logical_y += step_y;
  }
}

typedef struct {
  const solar_os_display_surface_t *surface;
  uint16_t x;
  uint16_t y;
} ili9341_index8_lines_t;

static void ili9341_render_index8_line(tft_ili9341_t *display,
                                       const void *context,
                                       uint16_t row,
                                       uint16_t width,
                                       uint8_t *output) {
  const ili9341_index8_lines_t *lines = context;
  ili9341_line_from_index8(display, lines->surface, lines->x,
                           (uint16_t)(lines->y + row), width, output);
}

static uint32_t ili9341_surface_tile_hash(
    const solar_os_display_surface_t *surface, uint16_t tile_x,
    uint16_t tile_y) {
  const uint16_t x_start = (uint16_t)(tile_x * 8U);
  const uint16_t y_start = (uint16_t)(tile_y * 8U);
  uint16_t x_end = (uint16_t)(x_start + 8U);
  uint16_t y_end = (uint16_t)(y_start + 8U);
  if (x_end > surface->native_width) x_end = surface->native_width;
  if (y_end > surface->native_height) y_end = surface->native_height;
  uint32_t hash = UINT32_C(2166136261);
  for (uint16_t y = y_start; y < y_end; y++) {
    for (uint16_t x = x_start; x < x_end; x++) {
      uint16_t logical_x = 0;
      uint16_t logical_y = 0;
      ili9341_surface_native_to_logical(surface, x, y, &logical_x, &logical_y);
      const uint8_t palette_index =
          surface->data[(size_t)logical_y * surface->stride + logical_x];
      const uint16_t color = surface->palette_rgb565[palette_index];
      hash = (hash ^ (uint8_t)(color >> 8U)) * UINT32_C(16777619);
      hash = (hash ^ (uint8_t)color) * UINT32_C(16777619);
    }
  }
  return hash != 0U ? hash : 1U;
}

static esp_err_t ili9488_present_index8(
    tft_ili9341_t *display, const solar_os_display_surface_t *surface,
    uint16_t tile_columns, uint16_t tile_rows) {
  const solar_os_display_rect_t full = {0, 0, surface->native_width,
                                      surface->native_height};
  struct ili9488_color_cache *cache = display->color_cache;
  const bool compare = ili9488_cache_contains(cache, full);
  const bool use_dirty_tiles = compare && display->indexed_surface_valid &&
      display->indexed_surface_data == surface->data;
  cache->bounds.width = 0;
  display->indexed_surface_valid = false;
  ili9341_invalidate_shadow(display);

  if (!use_dirty_tiles) {
    const ili9341_index8_lines_t lines = {.surface = surface};
    ESP_RETURN_ON_ERROR(
        ili9488_present_color_region(display, full, compare,
                                     ili9341_render_index8_line, &lines),
        TAG, "indexed surface transmit failed");
  } else {
    for (uint16_t tile_y = 0; tile_y < tile_rows; tile_y++) {
      uint16_t tile_x = 0;
      while (tile_x < tile_columns) {
        while (tile_x < tile_columns &&
               !ili9341_surface_tile_dirty(surface, tile_x, tile_y)) tile_x++;
        if (tile_x == tile_columns) break;
        const uint16_t first = tile_x;
        while (tile_x < tile_columns &&
               ili9341_surface_tile_dirty(surface, tile_x, tile_y)) tile_x++;
        const int x = first * 8;
        const int y = tile_y * 8;
        const int right = tile_x * 8 < full.width ? tile_x * 8 : full.width;
        const int bottom = y + 8 < full.height ? y + 8 : full.height;
        const solar_os_display_rect_t area = {x, y, right - x, bottom - y};
        const ili9341_index8_lines_t lines = {.surface = surface, .x = x, .y = y};
        ESP_RETURN_ON_ERROR(
            ili9488_present_color_region(display, area, true,
                                         ili9341_render_index8_line, &lines),
            TAG, "indexed region transmit failed");
      }
    }
  }

  cache->bounds = full;
  display->indexed_surface_data = surface->data;
  display->indexed_surface_valid = true;
  return ESP_OK;
}

esp_err_t tft_ili9341_present_surface(
    tft_ili9341_t *display, const solar_os_display_surface_t *surface) {
  if (display == NULL || !ili9341_transport_ready(display) || surface == NULL ||
      surface->format != SOLAR_OS_DISPLAY_FORMAT_INDEX8 ||
      surface->data == NULL || surface->palette_rgb565 == NULL ||
      surface->palette_size < 256U || surface->dirty_tiles == NULL ||
      surface->presented_hashes == NULL ||
      surface->tile_size != 8U ||
      surface->native_width != display->config.width ||
      surface->native_height != display->config.height ||
      surface->stride < surface->width) {
    return ESP_ERR_INVALID_ARG;
  }
  const bool rotated =
      surface->rotation == SOLAR_OS_DISPLAY_ROTATION_90 ||
      surface->rotation == SOLAR_OS_DISPLAY_ROTATION_270;
  if (surface->width !=
          (rotated ? surface->native_height : surface->native_width) ||
      surface->height !=
          (rotated ? surface->native_width : surface->native_height)) {
    return ESP_ERR_INVALID_SIZE;
  }

  const uint16_t tile_columns =
      (uint16_t)((surface->native_width + 7U) / 8U);
  const uint16_t tile_rows =
      (uint16_t)((surface->native_height + 7U) / 8U);
  if (tile_columns > 64U ||
      surface->dirty_stride < (tile_columns + 7U) / 8U ||
      surface->dirty_size < (size_t)surface->dirty_stride * tile_rows ||
      surface->hash_stride < tile_columns ||
      surface->presented_hash_count <
          (size_t)surface->hash_stride * tile_rows) {
    return ESP_ERR_INVALID_SIZE;
  }
  if (display->color_cache != NULL) {
    return ili9488_present_index8(display, surface, tile_columns, tile_rows);
  }
  if (!display->indexed_surface_valid ||
      display->indexed_surface_data != surface->data) {
    memset(surface->presented_hashes, 0,
           surface->presented_hash_count * sizeof(surface->presented_hashes[0]));
    display->indexed_surface_data = surface->data;
    display->indexed_surface_valid = true;
  }

  for (uint16_t tile_y = 0; tile_y < tile_rows; tile_y++) {
    uint64_t changed_tiles = 0U;
    uint32_t planned_hashes[64] = {0};
    for (uint16_t planned_x = 0U;
         planned_x < tile_columns;
         planned_x++) {
      if (!ili9341_surface_tile_dirty(surface, planned_x, tile_y)) {
        continue;
      }
      const size_t hash_index =
          (size_t)tile_y * surface->hash_stride + planned_x;
      const uint32_t hash =
          ili9341_surface_tile_hash(surface, planned_x, tile_y);
      planned_hashes[planned_x] = hash;
      if (hash_index < surface->presented_hash_count &&
          surface->presented_hashes[hash_index] != hash) {
        changed_tiles |= UINT64_C(1) << planned_x;
      }
    }
    uint16_t tile_x = 0;
    while (tile_x < tile_columns) {
      while (tile_x < tile_columns &&
             (changed_tiles & (UINT64_C(1) << tile_x)) == 0U) {
        tile_x++;
      }
      if (tile_x >= tile_columns) {
        break;
      }
      const uint16_t first_tile = tile_x;
      while (tile_x < tile_columns &&
             (changed_tiles & (UINT64_C(1) << tile_x)) != 0U) {
        tile_x++;
      }
      const uint16_t x_start = (uint16_t)(first_tile * 8U);
      const uint16_t y_start = (uint16_t)(tile_y * 8U);
      uint16_t x_end = (uint16_t)(tile_x * 8U - 1U);
      uint16_t y_end = (uint16_t)(y_start + 7U);
      if (x_end >= surface->native_width) x_end = surface->native_width - 1U;
      if (y_end >= surface->native_height) y_end = surface->native_height - 1U;
      const uint16_t width = (uint16_t)(x_end - x_start + 1U);

      const solar_os_display_rect_t area = {
          x_start, y_start, width, y_end - y_start + 1U,
      };
      const ili9341_index8_lines_t lines = {
          .surface = surface,
          .x = x_start,
          .y = y_start,
      };
      ESP_RETURN_ON_ERROR(
          ili9341_present_window(display, area, ili9341_render_index8_line, &lines),
          TAG, "indexed transmit failed");
      for (uint16_t updated = first_tile; updated < tile_x; updated++) {
        const size_t hash_index =
            (size_t)tile_y * surface->hash_stride + updated;
        surface->presented_hashes[hash_index] = planned_hashes[updated];
      }
    }
  }
  ili9341_invalidate_shadow(display);
  return ESP_OK;
}

static void ili9341_logical_to_native(const tft_ili9341_t *display,
                                      uint16_t logical_x,
                                      uint16_t logical_y,
                                      uint16_t *native_x,
                                      uint16_t *native_y) {
  const u8g2_cb_t *rotation = display->u8g2.cb;
  if (rotation == U8G2_R1) {
    *native_x = (uint16_t)(display->config.width - 1U - logical_y);
    *native_y = logical_x;
  } else if (rotation == U8G2_R2) {
    *native_x = (uint16_t)(display->config.width - 1U - logical_x);
    *native_y = (uint16_t)(display->config.height - 1U - logical_y);
  } else if (rotation == U8G2_R3) {
    *native_x = logical_y;
    *native_y = (uint16_t)(display->config.height - 1U - logical_x);
  } else {
    *native_x = logical_x;
    *native_y = logical_y;
  }
}

static esp_err_t ili9341_prepare_native_frame(
    tft_ili9341_t *display, const solar_os_display_raster_t *frame,
    solar_os_display_raster_t *native_frame) {
  *native_frame = *frame;
  if (display->u8g2.cb == U8G2_R0) {
    return ESP_OK;
  }

  const bool quarter_turn = display->u8g2.cb == U8G2_R1 ||
                            display->u8g2.cb == U8G2_R3;
  const bool rgb565 = frame->format == SOLAR_OS_DISPLAY_FORMAT_RGB565;
  if (rgb565 && quarter_turn && frame->source_height > UINT16_MAX / 2U) {
    return ESP_ERR_INVALID_SIZE;
  }
  const uint16_t width = quarter_turn ?
      frame->source_height : frame->source_width;
  const uint16_t height = quarter_turn ?
      frame->source_width : frame->source_height;
  const uint16_t stride = rgb565 ? (uint16_t)(width * 2U) :
      (frame->format == SOLAR_OS_DISPLAY_FORMAT_INDEX8 ? width :
       (uint16_t)((width + 3U) / 4U));
  const size_t size = (size_t)stride * height;
  if (display->frame_scratch_size < size) {
    /* Rotation is CPU-only storage. Use the managed pool: the SDK preference
     * allocator cannot see its free PSRAM and can exhaust internal memory. */
    uint8_t *scratch = solar_os_memory_alloc(size,
        rgb565 ? SOLAR_OS_MEMORY_EXTERNAL_REQUIRED :
                 SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "display.rotate");
    if (scratch == NULL) {
      return ESP_ERR_NO_MEM;
    }
    solar_os_memory_free(display->frame_scratch);
    display->frame_scratch = scratch;
    display->frame_scratch_size = size;
  }
  if (rgb565) {
    solar_os_rgb565_rotate(frame->data, frame->source_width, frame->source_height,
        frame->source_stride, display->frame_scratch, stride,
        display->u8g2.cb == U8G2_R1 ? SOLAR_OS_DISPLAY_ROTATION_90 :
        display->u8g2.cb == U8G2_R2 ? SOLAR_OS_DISPLAY_ROTATION_180 : SOLAR_OS_DISPLAY_ROTATION_270);
  } else {
    memset(display->frame_scratch, 0, size);
    solar_os_indexed_rotate(frame->data, frame->source_width, frame->source_height,
        frame->source_stride, display->frame_scratch, stride, frame->format,
        display->u8g2.cb == U8G2_R1 ? SOLAR_OS_DISPLAY_ROTATION_90 :
        display->u8g2.cb == U8G2_R2 ? SOLAR_OS_DISPLAY_ROTATION_180 : SOLAR_OS_DISPLAY_ROTATION_270);
  }
  native_frame->data = display->frame_scratch;
  native_frame->data_size = size;
  native_frame->source_width = width;
  native_frame->source_height = height;
  native_frame->source_stride = stride;
  return ESP_OK;
}

static void ili9341_frame_line(const solar_os_display_raster_t *frame,
                               uint16_t output_width,
                               uint16_t output_height,
                               uint16_t output_y,
                               const uint16_t *colors,
                               uint8_t *line_buffer) {
  const uint16_t source_y = (uint16_t)(
      (uint32_t)output_y * frame->source_height / output_height);
  const uint8_t *source = frame->data +
      (size_t)source_y * frame->source_stride;
  if (frame->format == SOLAR_OS_DISPLAY_FORMAT_RGB565) {
    solar_os_rgb565_scale_row(source, frame->source_width, line_buffer, output_width);
    return;
  }
  solar_os_indexed_scale_row(source, frame->source_width, frame->format,
      colors, line_buffer, output_width);
}

typedef struct {
  const solar_os_display_raster_t *frame;
  const uint16_t *colors;
  uint16_t frame_x;
  uint16_t frame_y;
  uint16_t frame_width;
  uint16_t native_height;
} ili9341_frame_lines_t;

static void ili9341_render_frame_line(tft_ili9341_t *display,
                                      const void *context,
                                      uint16_t row,
                                      uint16_t width,
                                      uint8_t *output) {
  (void)display;
  const ili9341_frame_lines_t *lines = context;
  if (lines->frame->clear_background) {
    uint16_t *pixels = (uint16_t *)output;
    const uint16_t background = __builtin_bswap16(
        lines->frame->format == SOLAR_OS_DISPLAY_FORMAT_RGB565 ? lines->frame->background_rgb565 :
        lines->colors[lines->frame->background_index]);
    for (uint16_t x = 0U; x < width; x++) {
      pixels[x] = background;
    }
    if (row < lines->frame_y ||
        row >= (uint16_t)(lines->frame_y + lines->native_height)) {
      return;
    }
    ili9341_frame_line(lines->frame, lines->frame_width,
                       lines->native_height,
                       (uint16_t)(row - lines->frame_y), lines->colors,
                       output + (size_t)lines->frame_x * sizeof(uint16_t));
    return;
  }
  ili9341_frame_line(lines->frame, width, lines->native_height, row,
                     lines->colors, output);
}

esp_err_t tft_ili9341_present_frame(
    tft_ili9341_t *display, const solar_os_display_raster_t *frame) {
  if (display == NULL || !ili9341_transport_ready(display) || frame == NULL ||
      (frame->format != SOLAR_OS_DISPLAY_FORMAT_INDEX2 &&
       frame->format != SOLAR_OS_DISPLAY_FORMAT_INDEX8 &&
       frame->format != SOLAR_OS_DISPLAY_FORMAT_RGB565) || frame->data == NULL ||
      (frame->format != SOLAR_OS_DISPLAY_FORMAT_RGB565 &&
       (frame->palette_rgb565 == NULL || frame->palette_size <
        (frame->format == SOLAR_OS_DISPLAY_FORMAT_INDEX8 ? 256U : 4U))) ||
      frame->source_width == 0 || frame->source_height == 0 ||
      frame->width == 0 || frame->height == 0 ||
      frame->source_stride < (frame->format == SOLAR_OS_DISPLAY_FORMAT_RGB565 ?
          (size_t)frame->source_width * 2U :
          (frame->format == SOLAR_OS_DISPLAY_FORMAT_INDEX8 ? frame->source_width :
           (frame->source_width + 3U) / 4U)) ||
      frame->source_height > SIZE_MAX / frame->source_stride ||
      frame->data_size < (size_t)frame->source_height * frame->source_stride ||
      (frame->format == SOLAR_OS_DISPLAY_FORMAT_RGB565 && frame->palette_inverted) ||
      (frame->clear_background && frame->format == SOLAR_OS_DISPLAY_FORMAT_INDEX2 && frame->background_index >= 4U)) {
    return ESP_ERR_INVALID_ARG;
  }

  const bool quarter_turn = display->u8g2.cb == U8G2_R1 ||
                            display->u8g2.cb == U8G2_R3;
  const uint16_t logical_width =
      quarter_turn ? display->config.height : display->config.width;
  const uint16_t logical_height =
      quarter_turn ? display->config.width : display->config.height;
  if ((uint32_t)frame->x + frame->width > logical_width ||
      (uint32_t)frame->y + frame->height > logical_height) {
    return ESP_ERR_INVALID_SIZE;
  }

  uint16_t corner_x[4];
  uint16_t corner_y[4];
  const uint16_t logical_x1 =
      (uint16_t)(frame->x + frame->width - 1U);
  const uint16_t logical_y1 =
      (uint16_t)(frame->y + frame->height - 1U);
  ili9341_logical_to_native(display, frame->x, frame->y, &corner_x[0],
                            &corner_y[0]);
  ili9341_logical_to_native(display, logical_x1, frame->y,
                            &corner_x[1], &corner_y[1]);
  ili9341_logical_to_native(display, frame->x, logical_y1,
                            &corner_x[2], &corner_y[2]);
  ili9341_logical_to_native(display, logical_x1, logical_y1, &corner_x[3],
                            &corner_y[3]);
  uint16_t native_x0 = corner_x[0];
  uint16_t native_y0 = corner_y[0];
  uint16_t native_x1 = corner_x[0];
  uint16_t native_y1 = corner_y[0];
  for (size_t corner = 1; corner < 4U; corner++) {
    if (corner_x[corner] < native_x0) native_x0 = corner_x[corner];
    if (corner_y[corner] < native_y0) native_y0 = corner_y[corner];
    if (corner_x[corner] > native_x1) native_x1 = corner_x[corner];
    if (corner_y[corner] > native_y1) native_y1 = corner_y[corner];
  }

  const uint16_t native_line_width = (uint16_t)(native_x1 - native_x0 + 1U);
  const uint16_t native_height = (uint16_t)(native_y1 - native_y0 + 1U);
  solar_os_display_raster_t native_frame;
  ESP_RETURN_ON_ERROR(
      ili9341_prepare_native_frame(display, frame, &native_frame), TAG,
      "frame rotation failed");
  uint16_t colors[256];
  if (frame->format != SOLAR_OS_DISPLAY_FORMAT_RGB565)
    solar_os_indexed_palette(frame->palette_rgb565, frame->format,
        frame->palette_inverted, colors);
  const ili9341_frame_lines_t lines = {
      .frame = &native_frame,
      .colors = colors,
      .frame_x = native_x0,
      .frame_y = native_y0,
      .frame_width = native_line_width,
      .native_height = native_height,
  };
  const uint16_t present_x0 = frame->clear_background ? 0U : native_x0;
  const uint16_t present_y0 = frame->clear_background ? 0U : native_y0;
  const uint16_t present_x1 = frame->clear_background ?
      (uint16_t)(display->config.width - 1U) : native_x1;
  const uint16_t present_y1 = frame->clear_background ?
      (uint16_t)(display->config.height - 1U) : native_y1;
  const uint16_t present_width =
      (uint16_t)(present_x1 - present_x0 + 1U);
  const uint16_t present_height =
      (uint16_t)(present_y1 - present_y0 + 1U);
  const solar_os_display_rect_t area = {
      present_x0, present_y0, present_width, present_height,
  };
  ili9341_invalidate_shadow(display);
  display->indexed_surface_valid = false;
  struct ili9488_color_cache *cache = display->color_cache;
  if (cache == NULL) {
    return ili9341_present_window(display, area, ili9341_render_frame_line, &lines);
  }
  const bool compare = ili9488_cache_contains(cache, area);
  const solar_os_display_rect_t bounds = compare ? cache->bounds : area;
  cache->bounds.width = 0;
  ESP_RETURN_ON_ERROR(
      ili9488_present_color_region(display, area, compare,
                                   ili9341_render_frame_line, &lines),
      TAG, "frame transmit failed");
  cache->bounds = bounds;
  return ESP_OK;
}

static esp_err_t solar_os_gc9a01_init_registers(tft_ili9341_t *display) {
  /* Register values for the 240x240 round glass from Waveshare's LCD_1in28
   * reference (LCD_1IN28_InitReg):
   * https://www.waveshare.net/w/upload/f/fc/LCD_Module_code.zip
   * Transport, rotation, inversion and display power use the shared TFT path. */
  static const struct {
    uint8_t command;
    uint8_t length;
    uint8_t data[12];
  } registers[] = {
      {0xef, 0, {0}},
      {0xeb, 1, {0x14}},
      {0xfe, 0, {0}},
      {0xef, 0, {0}},
      {0xeb, 1, {0x14}},
      {0x84, 1, {0x40}},
      {0x85, 1, {0xff}},
      {0x86, 1, {0xff}},
      {0x87, 1, {0xff}},
      {0x88, 1, {0x0a}},
      {0x89, 1, {0x21}},
      {0x8a, 1, {0x00}},
      {0x8b, 1, {0x80}},
      {0x8c, 1, {0x01}},
      {0x8d, 1, {0x01}},
      {0x8e, 1, {0xff}},
      {0x8f, 1, {0xff}},
      {0xb6, 2, {0x00, 0x20}},
      {0x90, 4, {0x08, 0x08, 0x08, 0x08}},
      {0xbd, 1, {0x06}},
      {0xbc, 1, {0x00}},
      {0xff, 3, {0x60, 0x01, 0x04}},
      {0xc3, 1, {0x13}},
      {0xc4, 1, {0x13}},
      {0xc9, 1, {0x22}},
      {0xbe, 1, {0x11}},
      {0xe1, 2, {0x10, 0x0e}},
      {0xdf, 3, {0x21, 0x0c, 0x02}},
      {0xf0, 6, {0x45, 0x09, 0x08, 0x08, 0x26, 0x2a}},
      {0xf1, 6, {0x43, 0x70, 0x72, 0x36, 0x37, 0x6f}},
      {0xf2, 6, {0x45, 0x09, 0x08, 0x08, 0x26, 0x2a}},
      {0xf3, 6, {0x43, 0x70, 0x72, 0x36, 0x37, 0x6f}},
      {0xed, 2, {0x1b, 0x0b}},
      {0xae, 1, {0x77}},
      {0xcd, 1, {0x63}},
      {0x70, 9, {0x07, 0x07, 0x04, 0x0e, 0x0f, 0x09, 0x07, 0x08, 0x03}},
      {0xe8, 1, {0x34}},
      {0x62, 12, {0x18, 0x0d, 0x71, 0xed, 0x70, 0x70,
                  0x18, 0x0f, 0x71, 0xef, 0x70, 0x70}},
      {0x63, 12, {0x18, 0x11, 0x71, 0xf1, 0x70, 0x70,
                  0x18, 0x13, 0x71, 0xf3, 0x70, 0x70}},
      {0x64, 7, {0x28, 0x29, 0xf1, 0x01, 0xf1, 0x00, 0x07}},
      {0x66, 10, {0x3c, 0x00, 0xcd, 0x67, 0x45, 0x45, 0x10, 0x00, 0x00, 0x00}},
      {0x67, 10, {0x00, 0x3c, 0x00, 0x00, 0x00, 0x01, 0x54, 0x10, 0x32, 0x98}},
      {0x74, 7, {0x10, 0x85, 0x80, 0x00, 0x00, 0x4e, 0x00}},
      {0x98, 2, {0x3e, 0x07}},
  };
  for (size_t i = 0; i < sizeof(registers) / sizeof(registers[0]); i++) {
    if (!ili9341_checked_cmd_data(display, registers[i].command,
                                  registers[i].data, registers[i].length)) {
      return display->last_error;
    }
  }
  const uint8_t madctl[] = {display->config.madctl};
  const uint8_t colmod[] = {0x05}; /* GC9A01 DBI: 16-bit RGB565. */
  if (!ili9341_checked_cmd_data(display, 0x36, madctl, sizeof(madctl)) ||
      !ili9341_checked_cmd_data(display, 0x3a, colmod, sizeof(colmod)) ||
      !ili9341_checked_cmd(display, display->config.invert_color ? 0x21 : 0x20) ||
      !ili9341_checked_cmd(display, 0x11)) {
    return display->last_error;
  }
  vTaskDelay(pdMS_TO_TICKS(120));
  return ESP_OK;
}

static esp_err_t solar_os_ili9488_init_registers(tft_ili9341_t *display) {
  /* LCDWIKI MSP3520 / ILI9488 power and gamma settings. SPI pixels use
   * RGB666 (COLMOD 0x66), irrespective of the host's RGB565 framebuffer.
   * https://github.com/lcdwiki/LCDWIKI_spi/blob/master/LCDWIKI_SPI.cpp */
  static const struct { uint8_t command, length, data[15]; } registers[] = {
      {0xf7, 4, {0xa9, 0x51, 0x2c, 0x82}},
      {0xc0, 2, {0x11, 0x09}}, {0xc1, 1, {0x41}},
      {0xc5, 3, {0x00, 0x0a, 0x80}}, {0xb1, 2, {0xb0, 0x11}},
      {0xb4, 1, {0x02}}, {0xb6, 2, {0x02, 0x22}},
      {0xb7, 1, {0xc6}}, {0xbe, 2, {0x00, 0x04}}, {0xe9, 1, {0x00}},
      {0xe0, 15, {0x00, 0x07, 0x10, 0x09, 0x17, 0x0b, 0x41, 0x89, 0x4b, 0x0a, 0x0c, 0x0e, 0x18, 0x1b, 0x0f}},
      {0xe1, 15, {0x00, 0x17, 0x1a, 0x04, 0x0e, 0x06, 0x2f, 0x45, 0x43, 0x02, 0x0a, 0x09, 0x32, 0x36, 0x0f}},
      {0x3a, 1, {0x66}},
  };
  for (size_t i = 0; i < sizeof(registers) / sizeof(registers[0]); ++i)
    if (!ili9341_checked_cmd_data(display, registers[i].command, registers[i].data, registers[i].length))
      return display->last_error;
  const uint8_t madctl[] = {display->config.madctl};
  if (!ili9341_checked_cmd_data(display, 0x36, madctl, sizeof(madctl)) ||
      !ili9341_checked_cmd(display, display->config.invert_color ? 0x21 : 0x20) ||
      !ili9341_checked_cmd(display, 0x11)) return display->last_error;
  vTaskDelay(pdMS_TO_TICKS(120));
  return ESP_OK;
}

static esp_err_t ili9341_full_init(tft_ili9341_t *display) {
  ili9341_invalidate_shadow(display);
  ili9341_invalidate_color(display);
  ili9341_hardware_reset(display);

  if (!ili9341_checked_cmd(display, 0x01)) {
    return display->last_error;
  }
  vTaskDelay(pdMS_TO_TICKS(120));

#if SOLAR_OS_PACKAGE_DRIVER_DISPLAY_ST7789_I80
  if (display->i80_io != NULL) {
    const uint8_t colmod = 0x55;
    ESP_RETURN_ON_ERROR(ili9341_cmd(display, 0x11), TAG, "sleep out failed");
    vTaskDelay(pdMS_TO_TICKS(120));
    ESP_RETURN_ON_ERROR(ili9341_cmd_data(display, 0x36, &display->config.madctl, 1),
                        TAG, "MADCTL setup failed");
    ESP_RETURN_ON_ERROR(ili9341_cmd_data(display, 0x3a, &colmod, 1),
                        TAG, "pixel format setup failed");
    ESP_RETURN_ON_ERROR(ili9341_cmd(display, display->config.invert_color ? 0x21 : 0x20),
                        TAG, "color inversion setup failed");
  } else
#endif
  if (display->config.gc9a01) {
    ESP_RETURN_ON_ERROR(solar_os_gc9a01_init_registers(display), TAG,
                        "GC9A01 init failed");
  } else if (display->config.ili9488) {
    ESP_RETURN_ON_ERROR(solar_os_ili9488_init_registers(display), TAG,
                        "ILI9488 init failed");
  } else if (display->config.st7789) {
    const uint8_t colmod[] = {0x55};
    const uint8_t madctl[] = {display->config.madctl};
    const uint8_t porch[] = {0x0c, 0x0c, 0x00, 0x33, 0x33};
    const uint8_t gate[] = {0x75};
    const uint8_t vcom[] = {0x1a};
    const uint8_t lcm[] = {0x2c};
    const uint8_t vdv_enable[] = {0x01};
    const uint8_t vrh[] = {0x13};
    const uint8_t vdv[] = {0x20};
    const uint8_t frame_rate[] = {0x0f};
    const uint8_t power[] = {0xa4, 0xa1};
    const uint8_t gate_control[] = {0xa1};
    const uint8_t gamma_pos[] = {
        0xd0, 0x0d, 0x14, 0x0d, 0x0d, 0x09, 0x38,
        0x44, 0x4e, 0x3a, 0x17, 0x18, 0x2f, 0x30,
    };
    const uint8_t gamma_neg[] = {
        0xd0, 0x09, 0x0f, 0x08, 0x07, 0x14, 0x37,
        0x44, 0x4d, 0x38, 0x15, 0x16, 0x2c, 0x3e,
    };

    if (!ili9341_checked_cmd(display, 0x11)) {
      return display->last_error;
    }
    vTaskDelay(pdMS_TO_TICKS(120));
    if (!ili9341_checked_cmd_data(display, 0x3a, colmod, sizeof(colmod)) ||
        !ili9341_checked_cmd_data(display, 0x36, madctl, sizeof(madctl)) ||
        !ili9341_checked_cmd_data(display, 0xb2, porch, sizeof(porch)) ||
        !ili9341_checked_cmd_data(display, 0xb7, gate, sizeof(gate)) ||
        !ili9341_checked_cmd_data(display, 0xbb, vcom, sizeof(vcom)) ||
        !ili9341_checked_cmd_data(display, 0xc0, lcm, sizeof(lcm)) ||
        !ili9341_checked_cmd_data(display, 0xc2, vdv_enable, sizeof(vdv_enable)) ||
        !ili9341_checked_cmd_data(display, 0xc3, vrh, sizeof(vrh)) ||
        !ili9341_checked_cmd_data(display, 0xc4, vdv, sizeof(vdv)) ||
        !ili9341_checked_cmd_data(display, 0xc6, frame_rate, sizeof(frame_rate)) ||
        !ili9341_checked_cmd_data(display, 0xd0, power, sizeof(power)) ||
        !ili9341_checked_cmd_data(display, 0xd6, gate_control, sizeof(gate_control)) ||
        !ili9341_checked_cmd_data(display, 0xe0, gamma_pos, sizeof(gamma_pos)) ||
        !ili9341_checked_cmd_data(display, 0xe1, gamma_neg, sizeof(gamma_neg)) ||
        !ili9341_checked_cmd(display, 0x21)) {
      return display->last_error;
    }
  } else if (display->config.st7796) {
    const uint8_t f0_enable_1[] = {0xc3};
    const uint8_t f0_enable_2[] = {0x96};
    const uint8_t madctl[] = {display->config.madctl};
    const uint8_t colmod[] = {0x55};
    const uint8_t b4[] = {0x01};
    const uint8_t b6[] = {0x80, 0x02, 0x3b};
    const uint8_t e8[] = {0x40, 0x8a, 0x00, 0x00, 0x29, 0x19, 0xa5, 0x33};
    const uint8_t c1[] = {0x06};
    const uint8_t c2[] = {0xa7};
    const uint8_t c5[] = {0x18};
    const uint8_t e0[] = {
        0xf0, 0x09, 0x0b, 0x06, 0x04, 0x15, 0x2f,
        0x54, 0x42, 0x3c, 0x17, 0x14, 0x18, 0x1b,
    };
    const uint8_t e1[] = {
        0xe0, 0x09, 0x0b, 0x06, 0x04, 0x03, 0x2b,
        0x43, 0x42, 0x3b, 0x16, 0x14, 0x17, 0x1b,
    };
    const uint8_t f0_disable_1[] = {0x3c};
    const uint8_t f0_disable_2[] = {0x69};

    if (!ili9341_checked_cmd(display, 0x11)) {
      return display->last_error;
    }
    vTaskDelay(pdMS_TO_TICKS(120));
    if (!ili9341_checked_cmd_data(display, 0xf0, f0_enable_1,
                                  sizeof(f0_enable_1)) ||
        !ili9341_checked_cmd_data(display, 0xf0, f0_enable_2,
                                  sizeof(f0_enable_2)) ||
        !ili9341_checked_cmd_data(display, 0x36, madctl, sizeof(madctl)) ||
        !ili9341_checked_cmd_data(display, 0x3a, colmod, sizeof(colmod)) ||
        !ili9341_checked_cmd_data(display, 0xb4, b4, sizeof(b4)) ||
        !ili9341_checked_cmd_data(display, 0xb6, b6, sizeof(b6)) ||
        !ili9341_checked_cmd_data(display, 0xe8, e8, sizeof(e8)) ||
        !ili9341_checked_cmd_data(display, 0xc1, c1, sizeof(c1)) ||
        !ili9341_checked_cmd_data(display, 0xc2, c2, sizeof(c2)) ||
        !ili9341_checked_cmd_data(display, 0xc5, c5, sizeof(c5)) ||
        !ili9341_checked_cmd_data(display, 0xe0, e0, sizeof(e0)) ||
        !ili9341_checked_cmd_data(display, 0xe1, e1, sizeof(e1)) ||
        !ili9341_checked_cmd_data(display, 0xf0, f0_disable_1,
                                  sizeof(f0_disable_1)) ||
        !ili9341_checked_cmd_data(display, 0xf0, f0_disable_2,
                                  sizeof(f0_disable_2))) {
      return display->last_error;
    }
    vTaskDelay(pdMS_TO_TICKS(120));
  } else {
    const uint8_t ef[] = {0x03, 0x80, 0x02};
    const uint8_t cf[] = {0x00, 0xc1, 0x30};
    const uint8_t ed[] = {0x64, 0x03, 0x12, 0x81};
    const uint8_t e8[] = {0x85, 0x00, 0x78};
    const uint8_t cb[] = {0x39, 0x2c, 0x00, 0x34, 0x02};
    const uint8_t f7[] = {0x20};
    const uint8_t ea[] = {0x00, 0x00};
    const uint8_t c0[] = {0x23};
    const uint8_t c1[] = {0x10};
    const uint8_t c5[] = {0x3e, 0x28};
    const uint8_t c7[] = {0x86};
    const uint8_t madctl[] = {display->config.madctl};
    const uint8_t colmod[] = {0x55};
    const uint8_t b1[] = {0x00, 0x18};
    const uint8_t b6[] = {0x08, 0x82, 0x27};
    const uint8_t f2[] = {0x00};
    const uint8_t gamma[] = {0x01};
    const uint8_t e0[] = {
        0x0f, 0x31, 0x2b, 0x0c, 0x0e, 0x08, 0x4e, 0xf1,
        0x37, 0x07, 0x10, 0x03, 0x0e, 0x09, 0x00,
    };
    const uint8_t e1[] = {
        0x00, 0x0e, 0x14, 0x03, 0x11, 0x07, 0x31, 0xc1,
        0x48, 0x08, 0x0f, 0x0c, 0x31, 0x36, 0x0f,
    };

    if (!ili9341_checked_cmd_data(display, 0xef, ef, sizeof(ef)) ||
        !ili9341_checked_cmd_data(display, 0xcf, cf, sizeof(cf)) ||
        !ili9341_checked_cmd_data(display, 0xed, ed, sizeof(ed)) ||
        !ili9341_checked_cmd_data(display, 0xe8, e8, sizeof(e8)) ||
        !ili9341_checked_cmd_data(display, 0xcb, cb, sizeof(cb)) ||
        !ili9341_checked_cmd_data(display, 0xf7, f7, sizeof(f7)) ||
        !ili9341_checked_cmd_data(display, 0xea, ea, sizeof(ea)) ||
        !ili9341_checked_cmd_data(display, 0xc0, c0, sizeof(c0)) ||
        !ili9341_checked_cmd_data(display, 0xc1, c1, sizeof(c1)) ||
        !ili9341_checked_cmd_data(display, 0xc5, c5, sizeof(c5)) ||
        !ili9341_checked_cmd_data(display, 0xc7, c7, sizeof(c7)) ||
        !ili9341_checked_cmd_data(display, 0x36, madctl, sizeof(madctl)) ||
        !ili9341_checked_cmd_data(display, 0x3a, colmod, sizeof(colmod)) ||
        !ili9341_checked_cmd_data(display, 0xb1, b1, sizeof(b1)) ||
        !ili9341_checked_cmd_data(display, 0xb6, b6, sizeof(b6)) ||
        !ili9341_checked_cmd_data(display, 0xf2, f2, sizeof(f2)) ||
        !ili9341_checked_cmd_data(display, 0x26, gamma, sizeof(gamma)) ||
        !ili9341_checked_cmd_data(display, 0xe0, e0, sizeof(e0)) ||
        !ili9341_checked_cmd_data(display, 0xe1, e1, sizeof(e1)) ||
        !ili9341_checked_cmd(display, 0x11)) {
        return display->last_error;
    }

    vTaskDelay(pdMS_TO_TICKS(120));
  }

  ESP_RETURN_ON_ERROR(ili9341_fill_screen(display, display->background_rgb565),
                      TAG, "screen clear failed");

  if (!ili9341_checked_cmd(display, 0x29)) {
    return display->last_error;
  }
  /* Some IPS panels require display inversion on for literal RGB colors. */
  if (!display->config.gc9a01 && !display->config.ili9488 &&
      (display->config.st7796 || display->config.invert_color) &&
      !ili9341_checked_cmd(display, 0x21)) {
    return display->last_error;
  }
  vTaskDelay(pdMS_TO_TICKS(20));
  ili9341_set_backlight_power(display, true);

  ili9341_invalidate_shadow(display);
  display->last_error = ESP_OK;
  return ESP_OK;
}

static uint8_t ili9341_u8x8_byte_cb(u8x8_t *u8x8, uint8_t message,
                                    uint8_t arg_int, void *arg_ptr) {
  (void)u8x8;
  (void)message;
  (void)arg_int;
  (void)arg_ptr;
  return 1;
}

static tft_ili9341_t *ili9341_from_u8x8(u8x8_t *u8x8) {
  /* user_ptr belongs to the display geometry service. Recover our enclosing
   * context from the embedded U8g2 object instead of sharing that pointer. */
  return u8x8 == NULL ? active_display :
      (tft_ili9341_t *)((uint8_t *)u8x8 - offsetof(u8g2_t, u8x8) -
                        offsetof(tft_ili9341_t, u8g2));
}

static uint8_t ili9341_u8x8_display_cb(u8x8_t *u8x8, uint8_t message,
                                       uint8_t arg_int, void *arg_ptr) {
  tft_ili9341_t *display = ili9341_from_u8x8(u8x8);
  if (message == U8X8_MSG_DISPLAY_SETUP_MEMORY) {
    if (display == NULL) {
      return 0;
    }
    u8x8_d_helper_display_setup_memory(u8x8, &display->display_info);
    return 1;
  }

  if (display == NULL) {
    return 0;
  }

  switch (message) {
    case U8X8_MSG_DISPLAY_INIT:
      display->last_error = ili9341_full_init(display);
      return display->last_error == ESP_OK ? 1 : 0;

    case U8X8_MSG_DISPLAY_SET_POWER_SAVE:
      ili9341_invalidate_shadow(display);
      ili9341_invalidate_color(display);
      if (arg_int == 0) {
        ili9341_set_backlight_power(display, true);
        return ili9341_cmd(display, 0x29) == ESP_OK ? 1 : 0;
      }
      ili9341_set_backlight_power(display, false);
      return ili9341_cmd(display, 0x28) == ESP_OK ? 1 : 0;

    case U8X8_MSG_DISPLAY_DRAW_TILE:
      return ili9341_draw_tile(display, (const u8x8_tile_t *)arg_ptr) == ESP_OK
                 ? 1
                 : 0;

    default:
      return 0;
  }
}

static uint8_t *ili9341_alloc_framebuffer(size_t size) {
  /* SPI transmits the converted pixels from the separate internal DMA buffers. */
  uint8_t *buffer = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return buffer != NULL ? buffer : heap_caps_malloc(size, MALLOC_CAP_8BIT);
}

esp_err_t tft_ili9341_init(tft_ili9341_t *display,
                           const tft_ili9341_config_t *config) {
  if (display == NULL || config == NULL || !gpio_valid(config->cs_pin) ||
      !gpio_valid(config->dc_pin) || config->width == 0 ||
      config->height == 0 || config->width > 480 || config->height > 480) {
    return ESP_ERR_INVALID_ARG;
  }
  bool parallel = false;
#if SOLAR_OS_PACKAGE_DRIVER_DISPLAY_ST7789_I80
  parallel = config->i80_clock_hz != 0;
  if (parallel) {
    ESP_RETURN_ON_ERROR(ili9341_validate_i80_pins(config), TAG, "invalid i80 pins");
  }
#endif
  if (!parallel && (config->spi_bus == NULL || config->spi_bus[0] == '\0'))
    return ESP_ERR_INVALID_ARG;

  memset(display, 0, sizeof(*display));
  display->config = *config;
  if (display->config.spi_clock_hz == 0) {
    display->config.spi_clock_hz = 40000000U;
  }
  if (display->config.backlight_pwm_hz == 0) {
    display->config.backlight_pwm_hz = 20000U;
  }
  if (display->config.rotation == NULL) {
    display->config.rotation = U8G2_R0;
  }
  display->tile_width = (display->config.width + 7U) / 8U;
  display->tile_height = (display->config.height + 7U) / 8U;
  display->buffer_row_bytes = display->tile_width * 8U;
  display->display_info = ili9341_display_info_template;
  display->display_info.sck_clock_hz = parallel ? 0U : display->config.spi_clock_hz;
  display->display_info.tile_width = display->tile_width;
  display->display_info.tile_height = display->tile_height;
  display->display_info.pixel_width = display->config.width;
  display->display_info.pixel_height = display->config.height;
  display->last_error = ESP_OK;
  display->backlight_percent = 100;
  display->foreground_rgb565 = ILI9341_RGB565_BLACK;
  display->background_rgb565 = ILI9341_RGB565_WHITE;

  ESP_RETURN_ON_ERROR(ili9341_configure_control_pins(display), TAG,
                      "control pin config failed");
  ili9341_set_backlight_power(display, false);

  const spi_device_interface_config_t device_config = {
      .clock_speed_hz = (int)display->config.spi_clock_hz,
      .mode = 0,
      .spics_io_num = display->config.cs_pin,
      .queue_size = 2,
      .flags = SPI_DEVICE_HALFDUPLEX,
  };
  display->line_buffer_size =
      ili9341_wire_row_bytes(display, display->config.width) * ILI9341_DMA_LINES;
  esp_err_t transport_err;
#if SOLAR_OS_PACKAGE_DRIVER_DISPLAY_ST7789_I80
  if (parallel) {
    transport_err = ili9341_init_i80(display);
  } else
#endif
  {
    transport_err = solar_os_bus_spi_add_device(display->config.spi_bus,
                                                &device_config, &display->spi);
  }
  if (transport_err != ESP_OK) {
    tft_ili9341_deinit(display);
    return transport_err;
  }

  /* The LCD transport transmits directly from these internal DMA buffers. */
  display->line_buffer = heap_caps_malloc(display->line_buffer_size,
                                          MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
  display->line_buffer_alt = heap_caps_malloc(
      display->line_buffer_size, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
  if (display->line_buffer == NULL || display->line_buffer_alt == NULL) {
    tft_ili9341_deinit(display);
    return ESP_ERR_NO_MEM;
  }

  display->buffer_size = display->buffer_row_bytes * display->tile_height;
  display->buffer = ili9341_alloc_framebuffer(display->buffer_size);
  if (display->buffer == NULL) {
    tft_ili9341_deinit(display);
    return ESP_ERR_NO_MEM;
  }
  memset(display->buffer, 0, display->buffer_size);

  display->shadow_size = display->buffer_size;
  /* Full-frame shadow is large and never used as a DMA source. */
  display->shadow = heap_caps_malloc(display->shadow_size,
                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (display->shadow == NULL) {
    ESP_LOGW(
        TAG,
        "display shadow allocation failed, partial update skipping disabled");
    display->shadow_size = 0;
  } else {
    memset(display->shadow, 0, display->shadow_size);
    ili9341_invalidate_shadow(display);
  }

  if (display->config.ili9488) {
    const size_t bytes = sizeof(*display->color_cache) +
        (size_t)display->config.width *
        (display->config.height + ILI9488_COMPARE_LINES) * 2U;
    display->color_cache = solar_os_memory_alloc(
        bytes, SOLAR_OS_MEMORY_EXTERNAL_REQUIRED, "display.ili9488");
    if (display->color_cache != NULL) {
      display->color_cache->bounds = (solar_os_display_rect_t){0};
    }
  }

  active_display = display;
  u8g2_SetupDisplay(&display->u8g2, ili9341_u8x8_display_cb, u8x8_dummy_cb,
                    ili9341_u8x8_byte_cb, u8x8_dummy_cb);
  u8g2_SetupBuffer(&display->u8g2, display->buffer, display->tile_height,
                   u8g2_ll_hvline_vertical_top_lsb, display->config.rotation);
  u8g2_InitDisplay(&display->u8g2);
  if (display->last_error != ESP_OK) {
    const esp_err_t err = display->last_error;
    tft_ili9341_deinit(display);
    return err;
  }
  u8g2_SetPowerSave(&display->u8g2, 0);

  return display->last_error;
}

esp_err_t tft_ili9341_shutdown(tft_ili9341_t *display) {
  if (display == NULL) return ESP_ERR_INVALID_ARG;
  u8g2_SetPowerSave(&display->u8g2, 1);
  if (!gpio_valid(display->config.power_pin)) return ESP_OK;
  const esp_err_t err = gpio_set_level(display->config.power_pin,
      display->config.power_active_high ? 0 : 1);
  if (err == ESP_OK) {
    const esp_err_t hold_err = gpio_hold_en(display->config.power_pin);
    if (hold_err != ESP_OK) return hold_err;
    gpio_deep_sleep_hold_en();
  }
  return err;
}

esp_err_t tft_ili9341_resume(tft_ili9341_t *display) {
  if (display == NULL || !ili9341_transport_ready(display) || display->buffer == NULL ||
      display->line_buffer == NULL || display->line_buffer_alt == NULL) {
    return ESP_ERR_INVALID_STATE;
  }

  ESP_RETURN_ON_ERROR(ili9341_configure_control_pins(display), TAG,
                      "resume pin config failed");
  active_display = display;
  display->last_error = ESP_OK;
  ili9341_invalidate_shadow(display);
  display->indexed_surface_valid = false;
  u8g2_InitDisplay(&display->u8g2);
  u8g2_SetPowerSave(&display->u8g2, 0);
  return display->last_error;
}

esp_err_t tft_ili9341_set_colors(tft_ili9341_t *display,
                                 uint32_t foreground_rgb888,
                                 uint32_t background_rgb888) {
  if (display == NULL || foreground_rgb888 > 0xffffffU ||
      background_rgb888 > 0xffffffU) {
    return ESP_ERR_INVALID_ARG;
  }

  const uint16_t foreground_rgb565 =
      ili9341_rgb888_to_rgb565(foreground_rgb888);
  const uint16_t background_rgb565 =
      ili9341_rgb888_to_rgb565(background_rgb888);
  if (display->foreground_rgb565 != foreground_rgb565 ||
      display->background_rgb565 != background_rgb565) {
    display->foreground_rgb565 = foreground_rgb565;
    display->background_rgb565 = background_rgb565;
    ili9341_invalidate_shadow(display);
  }
  return ESP_OK;
}

void tft_ili9341_deinit(tft_ili9341_t *display) {
  if (display == NULL) {
    return;
  }

  ili9341_set_backlight_power(display, false);

#if SOLAR_OS_PACKAGE_DRIVER_DISPLAY_ST7789_I80
  if (display->i80_io != NULL) {
    esp_lcd_panel_io_del(display->i80_io);
    display->i80_io = NULL;
  }
  if (display->i80_bus != NULL) {
    esp_lcd_del_i80_bus(display->i80_bus);
    display->i80_bus = NULL;
    gpio_reset_pin(display->config.cs_pin);
    gpio_reset_pin(display->config.dc_pin);
    gpio_reset_pin(display->config.i80_wr_pin);
    for (size_t i = 0; i < 8U; i++) gpio_reset_pin(display->config.i80_data_pins[i]);
  }
  if (display->i80_transfers_done != NULL) {
    vSemaphoreDelete(display->i80_transfers_done);
    display->i80_transfers_done = NULL;
  }
  if (display->config.i80_clock_hz != 0) {
    if (display->config.backlight_pwm && gpio_valid(display->config.backlight_pin))
      pwm_port_stop(display->config.backlight_pin);
    if (gpio_valid(display->config.power_pin)) gpio_set_level(display->config.power_pin, 0);
    if (gpio_valid(display->config.reset_pin)) gpio_reset_pin(display->config.reset_pin);
  }
#endif
  if (display->spi != NULL) {
    spi_bus_remove_device(display->spi);
    display->spi = NULL;
  }

  if (display->line_buffer != NULL) {
    heap_caps_free(display->line_buffer);
    display->line_buffer = NULL;
  }
  if (display->line_buffer_alt != NULL) {
    heap_caps_free(display->line_buffer_alt);
    display->line_buffer_alt = NULL;
  }
  if (display->buffer != NULL) {
    heap_caps_free(display->buffer);
    display->buffer = NULL;
  }
  if (display->shadow != NULL) {
    heap_caps_free(display->shadow);
    display->shadow = NULL;
  }
  if (display->frame_scratch != NULL) {
    solar_os_memory_free(display->frame_scratch);
    display->frame_scratch = NULL;
    display->frame_scratch_size = 0U;
  }
  solar_os_memory_free(display->color_cache);
  display->color_cache = NULL;

  if (active_display == display) {
    active_display = NULL;
  }

  display->buffer_size = 0;
  display->shadow_size = 0;
  display->line_buffer_size = 0;
  display->shadow_valid_rows = 0;
  display->indexed_surface_data = NULL;
  display->indexed_surface_valid = false;
}

u8g2_t *tft_ili9341_get_u8g2(tft_ili9341_t *display) {
  return display == NULL ? NULL : &display->u8g2;
}

bool tft_ili9341_backlight_supported(void) {
  return active_display != NULL && ili9341_backlight_supported(active_display);
}

esp_err_t tft_ili9341_get_backlight(const tft_ili9341_t *display,
                                    uint8_t *percent) {
  if (percent == NULL) {
    return ESP_ERR_INVALID_ARG;
  }
  if (display == NULL) {
    *percent = 0;
    return ESP_ERR_INVALID_STATE;
  }
  if (!ili9341_backlight_supported(display)) {
    *percent = 100;
    return ESP_ERR_NOT_SUPPORTED;
  }

  _lock_acquire(&backlight_lock);
  *percent = display->backlight_percent;
  _lock_release(&backlight_lock);
  return ESP_OK;
}

esp_err_t tft_ili9341_set_backlight(tft_ili9341_t *display, uint8_t percent) {
  if (display == NULL) {
    return ESP_ERR_INVALID_STATE;
  }
  if (percent > 100) {
    return ESP_ERR_INVALID_ARG;
  }
  if (!ili9341_backlight_supported(display)) {
    return ESP_ERR_NOT_SUPPORTED;
  }

  _lock_acquire(&backlight_lock);
  const esp_err_t err = display->backlight_power ?
      ili9341_apply_backlight(display, percent) : ESP_OK;
  if (err == ESP_OK) {
    display->backlight_percent = percent;
  }
  _lock_release(&backlight_lock);
  return err;
}
