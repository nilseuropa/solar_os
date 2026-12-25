#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Adafruit seesaw wire protocol helpers. These functions have no ESP-IDF
 * dependency, so the host tests can check them.
 *
 * A seesaw read is two separate I2C transactions: write the module base and
 * function register, wait for the helper MCU, then read the reply. A write
 * sends the base, the register, and the payload in one transaction.
 */

#define SOLAR_OS_SEESAW_ADDRESS_MIN 0x36U
#define SOLAR_OS_SEESAW_ADDRESS_MAX 0x3dU

#define SOLAR_OS_SEESAW_STATUS_BASE 0x00U
#define SOLAR_OS_SEESAW_STATUS_HW_ID 0x01U
#define SOLAR_OS_SEESAW_STATUS_VERSION 0x02U
#define SOLAR_OS_SEESAW_STATUS_SWRST 0x7fU
#define SOLAR_OS_SEESAW_SWRST_VALUE 0xffU

#define SOLAR_OS_SEESAW_GPIO_BASE 0x01U
#define SOLAR_OS_SEESAW_GPIO_DIRCLR_BULK 0x03U
#define SOLAR_OS_SEESAW_GPIO_BULK 0x04U
#define SOLAR_OS_SEESAW_GPIO_BULK_SET 0x05U
#define SOLAR_OS_SEESAW_GPIO_PULLENSET 0x0bU

#define SOLAR_OS_SEESAW_ENCODER_BASE 0x11U
#define SOLAR_OS_SEESAW_ENCODER_POSITION 0x30U
#define SOLAR_OS_SEESAW_ENCODER_DELTA 0x40U

#define SOLAR_OS_SEESAW_NEOPIXEL_BASE 0x0eU
#define SOLAR_OS_SEESAW_NEOPIXEL_PIN 0x01U
#define SOLAR_OS_SEESAW_NEOPIXEL_SPEED 0x02U
#define SOLAR_OS_SEESAW_NEOPIXEL_BUF_LENGTH 0x03U
#define SOLAR_OS_SEESAW_NEOPIXEL_BUF 0x04U
#define SOLAR_OS_SEESAW_NEOPIXEL_SHOW 0x05U

/* Adafruit I2C QT Rotary Encoder (product 4991): push switch on pin 24 and
 * one GRB NeoPixel on pin 6. */
#define SOLAR_OS_SEESAW_ROTARY_PRODUCT_ID 4991U
#define SOLAR_OS_SEESAW_ROTARY_BUTTON_PIN 24U
#define SOLAR_OS_SEESAW_ROTARY_PIXEL_PIN 6U
#define SOLAR_OS_SEESAW_ROTARY_PIXEL_COUNT 1U

/* Longest command: base, register, and a 6-byte payload (a 2-byte NeoPixel
 * buffer offset and up to 4 color bytes). */
#define SOLAR_OS_SEESAW_COMMAND_MAX 8U
/* Color bytes in one NeoPixel buffer write. */
#define SOLAR_OS_SEESAW_PIXEL_CHUNK 4U

typedef enum {
    SOLAR_OS_SEESAW_BUTTON_NONE = 0,
    SOLAR_OS_SEESAW_BUTTON_CLICK,
    SOLAR_OS_SEESAW_BUTTON_LONG,
} solar_os_seesaw_button_event_t;

typedef struct {
    bool raw;
    bool stable;
    bool armed;
    bool long_sent;
    uint32_t changed_ms;
    uint32_t pressed_ms;
} solar_os_seesaw_button_t;

/* Time that the helper MCU needs between the register write and the reply
 * read. This is the default read delay of the Adafruit seesaw driver. */
#define SOLAR_OS_SEESAW_READ_SETTLE_US 250U

/* Ticks to pass to vTaskDelay() so that the task sleeps for at least
 * settle_us. A delay of N ticks ends at the Nth tick interrupt from now, and
 * the first one can arrive at once, so N ticks guarantee only N - 1 full
 * periods. Return 0 when tick_period_us is 0. */
uint32_t solar_os_seesaw_settle_ticks(uint32_t settle_us, uint32_t tick_period_us);

/* True for the hardware ID codes of the SAMD09 and ATtiny seesaw chips. */
bool solar_os_seesaw_hw_id_known(uint8_t hw_id);

uint32_t solar_os_seesaw_get_be32(const uint8_t *data);
void solar_os_seesaw_put_be32(uint8_t *data, uint32_t value);

/* The product number is in the upper 16 bits of the VERSION register. */
uint16_t solar_os_seesaw_product_id(uint32_t version);

/* Build one command frame. Return the frame length, or 0 when it does not fit. */
size_t solar_os_seesaw_command(uint8_t *out,
                               size_t out_len,
                               uint8_t base,
                               uint8_t reg,
                               const uint8_t *payload,
                               size_t payload_len);

/* Build the payload of a NeoPixel BUF write: a big-endian byte offset and up
 * to SOLAR_OS_SEESAW_PIXEL_CHUNK color bytes. Return the payload length, or 0
 * on bad input. */
size_t solar_os_seesaw_pixel_payload(uint8_t *out,
                                     size_t out_len,
                                     uint16_t offset,
                                     const uint8_t *color,
                                     size_t color_len);

/* Convert a 0xRRGGBB color to GRB bytes scaled by level (255 = full). */
void solar_os_seesaw_grb(uint32_t rgb, uint8_t level, uint8_t out[3]);

/* Convert a raw DELTA value to clockwise detents. The rotary encoder counts
 * down when it turns clockwise, so a negative raw delta is clockwise unless
 * invert is set. The result is clamped to +/-limit. */
int32_t solar_os_seesaw_clockwise_steps(int32_t raw_delta, bool invert, int32_t limit);

/* True when the active-low button bit is low in a GPIO BULK reading. */
bool solar_os_seesaw_button_pressed(uint32_t gpio_bits, uint8_t pin);

/* Start the debouncer. A button that is held during attach is not armed, so
 * its release does not send a click. */
void solar_os_seesaw_button_init(solar_os_seesaw_button_t *button, bool pressed, uint32_t now_ms);

/* Feed one sample. A release after a short press gives CLICK. A press held for
 * long_ms gives LONG once, and its release gives no CLICK. long_ms 0 disables
 * LONG. */
solar_os_seesaw_button_event_t solar_os_seesaw_button_update(solar_os_seesaw_button_t *button,
                                                             bool pressed,
                                                             uint32_t now_ms,
                                                             uint32_t debounce_ms,
                                                             uint32_t long_ms);
