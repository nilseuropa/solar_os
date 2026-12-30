#include "solar_os_status_led.h"

#include "solar_os_board_caps.h"

#if SOLAR_OS_BOARD_HAS_STATUS_LED
#include "gpio_port.h"
#include "solar_os_board.h"
#ifdef SOLAR_OS_BOARD_STATUS_LED_GPIO_LINE
#include "solar_os_gpio_controller.h"

static solar_os_gpio_line_ref_t status_led_line;
#endif
#endif

#ifndef SOLAR_OS_BOARD_STATUS_LED_ACTIVE_LEVEL
#define SOLAR_OS_BOARD_STATUS_LED_ACTIVE_LEVEL 1
#endif

static bool status_led_initialized;
static bool status_led_on;

#if SOLAR_OS_BOARD_HAS_STATUS_LED
static bool status_led_level(bool on)
{
    return SOLAR_OS_BOARD_STATUS_LED_ACTIVE_LEVEL ? on : !on;
}

static esp_err_t status_led_configure(void)
{
#ifdef SOLAR_OS_BOARD_STATUS_LED_GPIO_LINE
    if (!solar_os_gpio_line_parse(SOLAR_OS_BOARD_STATUS_LED_GPIO_LINE, &status_led_line)) {
        return ESP_ERR_INVALID_ARG;
    }
    return solar_os_gpio_line_configure(&status_led_line, SOLAR_OS_GPIO_LINE_MODE_OUTPUT,
                                       SOLAR_OS_GPIO_LINE_PULL_NONE);
#else
    return gpio_port_configure(SOLAR_OS_BOARD_PIN_STATUS_LED, GPIO_PORT_MODE_OUTPUT,
                               GPIO_PORT_PULL_NONE);
#endif
}
#endif

esp_err_t solar_os_status_led_init(void)
{
    status_led_initialized = false;
    return solar_os_status_led_set(false);
}

esp_err_t solar_os_status_led_set(bool on)
{
#if !SOLAR_OS_BOARD_HAS_STATUS_LED
    (void)on;
    return ESP_ERR_NOT_SUPPORTED;
#else
    if (!status_led_initialized) {
        const esp_err_t init_err = status_led_configure();
        if (init_err != ESP_OK) {
            return init_err;
        }
        status_led_initialized = true;
    }

#ifdef SOLAR_OS_BOARD_STATUS_LED_GPIO_LINE
    const esp_err_t err = solar_os_gpio_line_write(&status_led_line, status_led_level(on));
#else
    const esp_err_t err = gpio_port_write(SOLAR_OS_BOARD_PIN_STATUS_LED, status_led_level(on));
#endif
    if (err == ESP_OK) {
        status_led_on = on;
    }
    return err;
#endif
}

esp_err_t solar_os_status_led_toggle(bool *on_after)
{
#if !SOLAR_OS_BOARD_HAS_STATUS_LED
    if (on_after != NULL) {
        *on_after = false;
    }
    return ESP_ERR_NOT_SUPPORTED;
#else
    const esp_err_t err = solar_os_status_led_set(!status_led_on);
    if (err == ESP_OK && on_after != NULL) {
        *on_after = status_led_on;
    }
    return err;
#endif
}

esp_err_t solar_os_status_led_get(bool *on)
{
    if (on == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
#if !SOLAR_OS_BOARD_HAS_STATUS_LED
    *on = false;
    return ESP_ERR_NOT_SUPPORTED;
#else
    *on = status_led_on;
    return ESP_OK;
#endif
}
