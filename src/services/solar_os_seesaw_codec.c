#include "solar_os_seesaw_codec.h"

#include <string.h>

uint32_t solar_os_seesaw_settle_ticks(uint32_t settle_us, uint32_t tick_period_us)
{
    if (tick_period_us == 0U) {
        return 0U;
    }
    const uint32_t full_periods = settle_us / tick_period_us + (settle_us % tick_period_us != 0U ? 1U : 0U);
    return full_periods + 1U;
}

bool solar_os_seesaw_hw_id_known(uint8_t hw_id)
{
    switch (hw_id) {
    /* Codes from Adafruit_seesaw.h. */
    case 0x55U: /* SAMD09 */
    case 0x46U: /* ATtiny416 */
    case 0x84U: /* ATtiny806 */
    case 0x85U: /* ATtiny807 */
    case 0x86U: /* ATtiny816 */
    case 0x87U: /* ATtiny817 */
    case 0x88U: /* ATtiny1616 */
    case 0x89U: /* ATtiny1617 */
    case 0x90U: /* STM32C011 */
    case 0x91U: /* STM32C031 */
    case 0x92U: /* STM32C051 */
    case 0x93U: /* STM32G071 */
        return true;
    default:
        return false;
    }
}

uint32_t solar_os_seesaw_get_be32(const uint8_t *data)
{
    if (data == NULL) {
        return 0;
    }
    return ((uint32_t)data[0] << 24) | ((uint32_t)data[1] << 16) |
           ((uint32_t)data[2] << 8) | (uint32_t)data[3];
}

void solar_os_seesaw_put_be32(uint8_t *data, uint32_t value)
{
    if (data == NULL) {
        return;
    }
    data[0] = (uint8_t)(value >> 24);
    data[1] = (uint8_t)(value >> 16);
    data[2] = (uint8_t)(value >> 8);
    data[3] = (uint8_t)value;
}

uint16_t solar_os_seesaw_product_id(uint32_t version)
{
    return (uint16_t)(version >> 16);
}

size_t solar_os_seesaw_command(uint8_t *out,
                               size_t out_len,
                               uint8_t base,
                               uint8_t reg,
                               const uint8_t *payload,
                               size_t payload_len)
{
    if (out == NULL || (payload == NULL && payload_len != 0U) ||
        payload_len > SOLAR_OS_SEESAW_COMMAND_MAX - 2U || out_len < payload_len + 2U) {
        return 0;
    }
    out[0] = base;
    out[1] = reg;
    if (payload_len != 0U) {
        memcpy(&out[2], payload, payload_len);
    }
    return payload_len + 2U;
}

size_t solar_os_seesaw_pixel_payload(uint8_t *out,
                                     size_t out_len,
                                     uint16_t offset,
                                     const uint8_t *color,
                                     size_t color_len)
{
    if (out == NULL || color == NULL || color_len == 0U ||
        color_len > SOLAR_OS_SEESAW_PIXEL_CHUNK || out_len < color_len + 2U) {
        return 0;
    }
    out[0] = (uint8_t)(offset >> 8);
    out[1] = (uint8_t)offset;
    memcpy(&out[2], color, color_len);
    return color_len + 2U;
}

static uint8_t scale(uint32_t component, uint8_t level)
{
    return (uint8_t)((component * level + 127U) / 255U);
}

void solar_os_seesaw_grb(uint32_t rgb, uint8_t level, uint8_t out[3])
{
    if (out == NULL) {
        return;
    }
    out[0] = scale((rgb >> 8) & 0xffU, level);
    out[1] = scale((rgb >> 16) & 0xffU, level);
    out[2] = scale(rgb & 0xffU, level);
}

int32_t solar_os_seesaw_clockwise_steps(int32_t raw_delta, bool invert, int32_t limit)
{
    if (limit <= 0) {
        return 0;
    }
    int64_t steps = invert ? (int64_t)raw_delta : -(int64_t)raw_delta;
    if (steps > limit) {
        steps = limit;
    } else if (steps < -(int64_t)limit) {
        steps = -(int64_t)limit;
    }
    return (int32_t)steps;
}

bool solar_os_seesaw_button_pressed(uint32_t gpio_bits, uint8_t pin)
{
    if (pin >= 32U) {
        return false;
    }
    return (gpio_bits & (1UL << pin)) == 0U;
}

void solar_os_seesaw_button_init(solar_os_seesaw_button_t *button, bool pressed, uint32_t now_ms)
{
    if (button == NULL) {
        return;
    }
    memset(button, 0, sizeof(*button));
    button->raw = pressed;
    button->stable = pressed;
    button->changed_ms = now_ms;
    button->pressed_ms = now_ms;
}

solar_os_seesaw_button_event_t solar_os_seesaw_button_update(solar_os_seesaw_button_t *button,
                                                             bool pressed,
                                                             uint32_t now_ms,
                                                             uint32_t debounce_ms,
                                                             uint32_t long_ms)
{
    if (button == NULL) {
        return SOLAR_OS_SEESAW_BUTTON_NONE;
    }
    if (pressed != button->raw) {
        button->raw = pressed;
        button->changed_ms = now_ms;
        return SOLAR_OS_SEESAW_BUTTON_NONE;
    }
    if (button->raw != button->stable &&
        (uint32_t)(now_ms - button->changed_ms) >= debounce_ms) {
        button->stable = button->raw;
        if (button->stable) {
            button->armed = true;
            button->long_sent = false;
            button->pressed_ms = now_ms;
            return SOLAR_OS_SEESAW_BUTTON_NONE;
        }
        const bool click = button->armed && !button->long_sent;
        button->armed = false;
        button->long_sent = false;
        return click ? SOLAR_OS_SEESAW_BUTTON_CLICK : SOLAR_OS_SEESAW_BUTTON_NONE;
    }
    if (button->stable && button->armed && !button->long_sent && long_ms != 0U &&
        (uint32_t)(now_ms - button->pressed_ms) >= long_ms) {
        button->long_sent = true;
        return SOLAR_OS_SEESAW_BUTTON_LONG;
    }
    return SOLAR_OS_SEESAW_BUTTON_NONE;
}
