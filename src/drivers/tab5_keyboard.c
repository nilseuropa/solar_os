#include "tab5_keyboard.h"

#include <stddef.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "solar_os_buses.h"

#define TAB5_CONTROL_ATTEMPTS 3U
#define TAB5_CONTROL_RETRY_MS 2U

/* Register protocol and FIFO behavior checked against M5Stack's internal FW:
 * https://github.com/m5stack/M5Tab5-Keyboard-Internal-FW
 * Core/User/i2c/user_i2c_callback.c and fifo/user_event_fifo.c.
 * No upstream implementation is incorporated. */
static esp_err_t write_byte(const char *bus, uint8_t address, uint8_t reg, uint8_t value)
{
    return solar_os_bus_i2c_write_reg(bus, address, reg, &value, 1U);
}

static esp_err_t transfer_control_byte(const char *bus, uint8_t address,
                                       uint8_t reg, uint8_t *value, bool write)
{
    for (unsigned attempt = 1U; ; attempt++) {
        const esp_err_t err = write ? write_byte(bus, address, reg, *value) :
            solar_os_bus_i2c_read_reg(bus, address, reg, value, 1U);
        if (attempt == TAB5_CONTROL_ATTEMPTS ||
            (err != ESP_ERR_INVALID_STATE && err != ESP_ERR_TIMEOUT)) {
            return err;
        }
        const TickType_t delay = pdMS_TO_TICKS(TAB5_CONTROL_RETRY_MS);
        vTaskDelay(delay > 0U ? delay : 1U);
    }
}

esp_err_t solar_os_tab5_keyboard_decode(uint8_t event, uint16_t *physical,
                                      bool *pressed)
{
    if (physical == NULL || pressed == NULL) return ESP_ERR_INVALID_ARG;
    if (event == 0xffU) return ESP_ERR_NOT_FOUND;
    const unsigned row = (event >> 4U) & 7U, col = event & 15U;
    if (row >= SOLAR_OS_TAB5_KEYBOARD_ROWS || col >= SOLAR_OS_TAB5_KEYBOARD_COLS)
        return ESP_ERR_INVALID_RESPONSE;
    *physical = (uint16_t)(1U + row * SOLAR_OS_TAB5_KEYBOARD_COLS + col);
    *pressed = (event & 0x80U) != 0U;
    return ESP_OK;
}

esp_err_t solar_os_tab5_keyboard_clear(const char *bus, uint8_t address)
{
    esp_err_t err = write_byte(bus, address, SOLAR_OS_TAB5_KEYBOARD_REG_COUNT, 0U);
    if (err == ESP_OK)
        err = solar_os_tab5_keyboard_acknowledge(bus, address);
    return err;
}

esp_err_t solar_os_tab5_keyboard_acknowledge(const char *bus, uint8_t address)
{
    uint8_t clear = 0U;
    return transfer_control_byte(bus, address, SOLAR_OS_TAB5_KEYBOARD_REG_INT_STAT,
                                 &clear, true);
}

esp_err_t solar_os_tab5_keyboard_configure(const char *bus, uint8_t address)
{
    esp_err_t err = write_byte(bus, address, SOLAR_OS_TAB5_KEYBOARD_REG_MODE, 0U);
    /* Enable only Normal-mode INT. Polling also works without wiring INT. */
    if (err == ESP_OK)
        err = write_byte(bus, address, SOLAR_OS_TAB5_KEYBOARD_REG_INT_CFG, 1U);
    if (err == ESP_OK) err = solar_os_tab5_keyboard_clear(bus, address);
    return err;
}

esp_err_t solar_os_tab5_keyboard_read(const char *bus, uint8_t address,
    uint8_t events[SOLAR_OS_TAB5_KEYBOARD_FIFO_DEPTH], unsigned *count)
{
    if (events == NULL || count == NULL) return ESP_ERR_INVALID_ARG;
    *count = 0U;
    uint8_t mode, pending;
    esp_err_t err = transfer_control_byte(bus, address,
        SOLAR_OS_TAB5_KEYBOARD_REG_MODE, &mode, false);
    if (err != ESP_OK) return err;
    if (mode != 0U) return ESP_ERR_INVALID_STATE;
    /* Never gate queue reads on INT_STAT: acknowledging INT can race with a
     * new event, and the firmware keeps INT low until explicitly cleared. */
    for (unsigned i = 0; i < SOLAR_OS_TAB5_KEYBOARD_FIFO_DEPTH; i++) {
        err = transfer_control_byte(bus, address,
            SOLAR_OS_TAB5_KEYBOARD_REG_COUNT, &pending, false);
        if (err != ESP_OK) return err;
        if (pending >= SOLAR_OS_TAB5_KEYBOARD_FIFO_DEPTH) return ESP_ERR_INVALID_RESPONSE;
        if (pending == 0U) return ESP_OK;
        uint8_t event;
        /* Selecting EVENT pops the FIFO, so a failed read cannot be retried. */
        err = solar_os_bus_i2c_read_reg(bus, address,
            SOLAR_OS_TAB5_KEYBOARD_REG_EVENT, &event, 1U);
        if (err != ESP_OK) return err;
        uint16_t physical;
        bool pressed;
        err = solar_os_tab5_keyboard_decode(event, &physical, &pressed);
        if (err == ESP_ERR_NOT_FOUND) return ESP_OK;
        if (err != ESP_OK) return err;
        events[(*count)++] = event;
    }
    err = transfer_control_byte(bus, address,
        SOLAR_OS_TAB5_KEYBOARD_REG_COUNT, &pending, false);
    if (err != ESP_OK) return err;
    return pending >= SOLAR_OS_TAB5_KEYBOARD_FIFO_DEPTH ? ESP_ERR_INVALID_RESPONSE : ESP_OK;
}
