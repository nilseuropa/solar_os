#include <stdlib.h>
#include <string.h>

#include "pwm_port.h"
#include "solar_os_backlight.h"
#include "solar_os_expansion.h"
#include "solar_os_memory.h"

typedef struct {
    gpio_num_t pin;
    char name[SOLAR_OS_EXPANSION_DEVICE_NAME_MAX];
} pwm_backlight_t;

static esp_err_t set_backlight(void *context, uint8_t percent)
{
    const pwm_backlight_t *light = context;
    return pwm_port_write_percent(light->pin, light->name, percent);
}

static esp_err_t attach(void *user, const char *name, const solar_os_expansion_binding_t *bindings,
                        size_t count, void **instance)
{
    (void)user;
    if (name == NULL || !name[0] || strlen(name) >= SOLAR_OS_EXPANSION_DEVICE_NAME_MAX ||
        bindings == NULL || count != 2 || instance == NULL) return ESP_ERR_INVALID_ARG;

    int pin = -1;
    uint32_t frequency = 0;
    for (size_t i = 0; i < count; ++i) {
        const solar_os_expansion_binding_t *binding = &bindings[i];
        if (binding->kind == SOLAR_OS_EXPANSION_BINDING_PWM && strcmp(binding->role, "pwm") == 0) {
            pin = binding->value;
        } else if (binding->kind == SOLAR_OS_EXPANSION_BINDING_PARAMETER &&
            strcmp(binding->role, "frequency") == 0 && binding->value > 0) {
            frequency = binding->value;
        } else return ESP_ERR_INVALID_ARG;
    }
    if (pin < 0 || frequency < PWM_PORT_FREQ_MIN_HZ || frequency > PWM_PORT_FREQ_MAX_HZ) {
        return ESP_ERR_INVALID_ARG;
    }

    pwm_backlight_t *light = solar_os_memory_alloc(sizeof(*light),
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "pwm-backlight");
    if (light == NULL) return ESP_ERR_NO_MEM;
    light->pin = pin;
    strlcpy(light->name, name, sizeof(light->name));
    esp_err_t err = pwm_port_open(light->pin, frequency, light->name);
    if (err == ESP_OK) {
        err = solar_os_backlight_register(set_backlight, light);
        if (err != ESP_OK) (void)pwm_port_close(light->pin, light->name);
    }
    if (err == ESP_OK) *instance = light;
    else free(light);
    return err;
}

static esp_err_t detach(void *user, const char *name, void *instance)
{
    (void)user;
    (void)name;
    pwm_backlight_t *light = instance;
    if (light == NULL) return ESP_ERR_INVALID_ARG;
    solar_os_backlight_unregister(light);
    const esp_err_t err = pwm_port_close(light->pin, light->name);
    if (err == ESP_OK) free(light);
    return err;
}

static const solar_os_expansion_binding_spec_t bindings[] = {
    {.key = "pwm", .role = "pwm", .value_hint = "gpio", .kind = SOLAR_OS_EXPANSION_BINDING_PWM, .required = true},
    {.key = "frequency", .role = "frequency", .value_hint = "1..40000 Hz", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER,
     .required = true, .has_value_range = true, .min_value = PWM_PORT_FREQ_MIN_HZ, .max_value = PWM_PORT_FREQ_MAX_HZ},
};

const solar_os_expansion_driver_t solar_os_pwm_backlight_expansion_driver = {
    .name = "pwm-backlight",
    .category = SOLAR_OS_EXPANSION_CATEGORY_DISPLAY,
    .summary = "Active-high PWM backlight",
    .required_capabilities = SOLAR_OS_BOARD_CAP_EXPANSION_PWM,
    .binding_specs = bindings,
    .binding_spec_count = sizeof(bindings) / sizeof(bindings[0]),
    .attach_with_user = attach,
    .detach_with_user = detach,
};
