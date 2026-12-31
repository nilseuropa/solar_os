#include <string.h>

#include "frontlight_pwm.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "solar_os_backlight.h"
#include "solar_os_expansion.h"
#include "solar_os_gpio_controller.h"

typedef struct {
    frontlight_pwm_t pwm;
    solar_os_gpio_line_ref_t power;
    bool powered;
} pwm_frontlight_t;

/* frontlight_pwm owns a dedicated LEDC timer and pair of channels. */
static pwm_frontlight_t frontlight;

static esp_err_t set_power(pwm_frontlight_t *light, bool enabled)
{
    const esp_err_t err = solar_os_gpio_line_write(&light->power, enabled);
    if (err == ESP_OK) light->powered = enabled;
    return err;
}

static esp_err_t set_backlight(void *context, uint8_t percent)
{
    pwm_frontlight_t *light = context;
    if (percent == 0) {
        const esp_err_t pwm_err = frontlight_pwm_set(&light->pwm, 0);
        const esp_err_t power_err = set_power(light, false);
        return pwm_err == ESP_OK ? power_err : pwm_err;
    }

    esp_err_t err = ESP_OK;
    if (!light->powered) {
        err = set_power(light, true);
        /* Let the load switch charge both boost inputs before starting PWM. */
        if (err == ESP_OK) vTaskDelay(pdMS_TO_TICKS(5) + 1U);
    }
    if (err == ESP_OK) err = frontlight_pwm_set(&light->pwm, percent);
    if (err != ESP_OK) (void)set_power(light, false);
    return err;
}

static esp_err_t attach(void *user, const char *name, const solar_os_expansion_binding_t *bindings,
                        size_t count, void **instance)
{
    (void)user;
    (void)name;
    if (frontlight.pwm.ready) return ESP_ERR_INVALID_STATE;

    int warm_pin = -1;
    int cool_pin = -1;
    for (size_t i = 0; i < count; ++i) {
        const solar_os_expansion_binding_t *binding = &bindings[i];
        if (strcmp(binding->role, "warm") == 0) {
            warm_pin = binding->value;
        } else if (strcmp(binding->role, "cool") == 0) {
            cool_pin = binding->value;
        } else if (strcmp(binding->role, "power") == 0) {
            strlcpy(frontlight.power.controller, binding->target, sizeof(frontlight.power.controller));
            frontlight.power.line = (uint8_t)binding->value;
        }
    }

    esp_err_t err = frontlight_pwm_init(&frontlight.pwm, cool_pin, warm_pin);
    if (err != ESP_OK) return err;
    err = solar_os_gpio_line_configure(&frontlight.power,
        SOLAR_OS_GPIO_LINE_MODE_OUTPUT, SOLAR_OS_GPIO_LINE_PULL_NONE);
    if (err == ESP_OK) err = set_power(&frontlight, false);
    if (err == ESP_OK) err = solar_os_backlight_register(set_backlight, &frontlight);
    if (err == ESP_OK) {
        *instance = &frontlight;
    } else {
        frontlight_pwm_deinit(&frontlight.pwm);
    }
    return err;
}

static esp_err_t detach(void *user, const char *name, void *instance)
{
    (void)user;
    (void)name;
    pwm_frontlight_t *light = instance;
    solar_os_backlight_unregister(light);
    const esp_err_t err = set_power(light, false);
    if (err == ESP_OK) frontlight_pwm_deinit(&light->pwm);
    return err;
}

static const solar_os_expansion_binding_spec_t bindings[] = {
    {.key = "warm", .role = "warm", .value_hint = "gpio", .kind = SOLAR_OS_EXPANSION_BINDING_PWM, .required = true},
    {.key = "cool", .role = "cool", .value_hint = "gpio", .kind = SOLAR_OS_EXPANSION_BINDING_PWM, .required = true},
    {.key = "power", .role = "power", .value_hint = "gpio|controller:line", .kind = SOLAR_OS_EXPANSION_BINDING_GPIO_LINE, .required = true},
};

const solar_os_expansion_driver_t solar_os_pwm_frontlight_expansion_driver = {
    .name = "pwm-frontlight",
    .summary = "Dual-channel PWM frontlight with a switched supply",
    .category = SOLAR_OS_EXPANSION_CATEGORY_DISPLAY,
    .required_capabilities = SOLAR_OS_BOARD_CAP_EXPANSION_GPIO,
    .binding_specs = bindings,
    .binding_spec_count = sizeof(bindings) / sizeof(bindings[0]),
    .attach_with_user = attach,
    .detach_with_user = detach,
};
