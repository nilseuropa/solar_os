#include "est900_lcd.h"

#include <stddef.h>

#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "solar_os_board.h"

static const gpio_num_t data_pins[] = SOLAR_OS_BOARD_LCD_DATA_PINS;

static void write_byte(uint8_t value, bool data)
{
    gpio_set_level(SOLAR_OS_BOARD_PIN_LCD_DC, data);
    for (size_t bit = 0; bit < sizeof(data_pins) / sizeof(data_pins[0]); ++bit) {
        gpio_set_level(data_pins[bit], (value >> bit) & 1U);
    }
    gpio_set_level(SOLAR_OS_BOARD_PIN_LCD_WR, 0);
    esp_rom_delay_us(2);
    gpio_set_level(SOLAR_OS_BOARD_PIN_LCD_STROBE, 1);
    esp_rom_delay_us(2);
    gpio_set_level(SOLAR_OS_BOARD_PIN_LCD_STROBE, 0);
    esp_rom_delay_us(2);
    gpio_set_level(SOLAR_OS_BOARD_PIN_LCD_WR, 1);
    esp_rom_delay_us(10);
}

void solar_os_est900_lcd_write_frame(const uint8_t *white_bits)
{
    for (unsigned page = 0; page < SOLAR_OS_BOARD_DISPLAY_HEIGHT / 8U; ++page) {
        write_byte(page, false);
        write_byte(0x80, false);
        for (unsigned x = 0; x < SOLAR_OS_BOARD_DISPLAY_WIDTH; ++x) {
            /* The panel stores a dark pixel as one. SolarOS draws white as one. */
            write_byte((uint8_t)~*white_bits++, true);
        }
    }
}

void solar_os_est900_lcd_enable(bool enabled)
{
    write_byte(enabled ? 0x29 : 0x28, false);
}

esp_err_t solar_os_est900_lcd_backlight(bool enabled)
{
    return gpio_set_level(SOLAR_OS_BOARD_PIN_LCD_BL, enabled);
}

esp_err_t solar_os_est900_lcd_init(const uint8_t *white_bits)
{
    uint64_t pins = (UINT64_C(1) << SOLAR_OS_BOARD_PIN_LCD_DC) |
                    (UINT64_C(1) << SOLAR_OS_BOARD_PIN_LCD_WR) |
                    (UINT64_C(1) << SOLAR_OS_BOARD_PIN_LCD_STROBE) |
                    (UINT64_C(1) << SOLAR_OS_BOARD_PIN_LCD_CONTACT17) |
                    (UINT64_C(1) << SOLAR_OS_BOARD_PIN_LCD_BL);
    for (size_t bit = 0; bit < sizeof(data_pins) / sizeof(data_pins[0]); ++bit) {
        pins |= UINT64_C(1) << data_pins[bit];
        gpio_set_level(data_pins[bit], 0);
    }
    gpio_set_level(SOLAR_OS_BOARD_PIN_LCD_DC, 0);
    gpio_set_level(SOLAR_OS_BOARD_PIN_LCD_WR, 1);
    gpio_set_level(SOLAR_OS_BOARD_PIN_LCD_STROBE, 0);
    gpio_set_level(SOLAR_OS_BOARD_PIN_LCD_BL, 0);
    /* PCB12 holds contact 17 high throughout startup and operation. */
    gpio_set_level(SOLAR_OS_BOARD_PIN_LCD_CONTACT17, 1);
    const gpio_config_t outputs = {.pin_bit_mask = pins, .mode = GPIO_MODE_OUTPUT};
    esp_err_t err = gpio_config(&outputs);
    if (err != ESP_OK) return err;
    vTaskDelay(pdMS_TO_TICKS(10));

    /* Captured EST900 PCB12 power-up sequence. Delays are before each byte. */
    static const uint8_t setup[] = {
        0x0C, 0x33, 0x73, 0x7A, 0x7F, 0x68, 0x39, 0x2B, 0x20,
        0x2D, 0x6D, 0x31, 0x2F, 0x23, 0x25, 0x40, 0x81, 0x00,
    };
    for (unsigned pass = 0; pass < 2; ++pass) {
        for (size_t i = 0; i < sizeof(setup); ++i) {
            if (i != 0) esp_rom_delay_us(15);
            write_byte(setup[i], false);
        }
        if (pass == 0) {
            esp_rom_delay_us(102);
            write_byte(0x36, false);
            esp_rom_delay_us(8);
            write_byte(0x36, true);
            esp_rom_delay_us(50);
        }
    }
    static const struct { uint8_t gap_us; uint8_t value; } display_on[] = {
        {19, 0x10}, {87, 0x7F}, {9, 0x2D}, {9, 0x29},
    };
    for (size_t i = 0; i < sizeof(display_on) / sizeof(display_on[0]); ++i) {
        esp_rom_delay_us(display_on[i].gap_us);
        write_byte(display_on[i].value, false);
    }
    static const uint8_t finish[] = {0x3A, 0x76, 0x31, 0x14, 0x29, 0x62, 0x64, 0x60, 0x62};
    for (size_t i = 0; i < sizeof(finish); ++i) write_byte(finish[i], false);
    solar_os_est900_lcd_write_frame(white_bits);
    return ESP_OK;
}
