#include <string.h>

#include "solar_os_expansion.h"
#include "solar_os_servo.h"

static esp_err_t attach(const char *name, const solar_os_expansion_binding_t *bindings,
                        size_t count)
{
    const float radians_per_degree = 0.017453292519943295f;
    solar_os_servo_config_t config = {
        .output = {.provider = "native", .output = UINT16_MAX},
        .freq_hz = SOLAR_OS_SERVO_FREQ_DEFAULT_HZ,
        .pulse_min_us = 1000, .pulse_max_us = 2000,
        .angle_min_rad = -90 * radians_per_degree, .angle_max_rad = 90 * radians_per_degree,
    };
    for (size_t i = 0; i < count; i++) {
        const solar_os_expansion_binding_t *binding = &bindings[i];
        if (strcmp(binding->role, "signal") == 0) config.output.output = binding->value;
        else if (strcmp(binding->role, "min_us") == 0) config.pulse_min_us = binding->value;
        else if (strcmp(binding->role, "max_us") == 0) config.pulse_max_us = binding->value;
        else if (strcmp(binding->role, "min_deg") == 0) config.angle_min_rad = binding->value * radians_per_degree;
        else if (strcmp(binding->role, "max_deg") == 0) config.angle_max_rad = binding->value * radians_per_degree;
        else if (strcmp(binding->role, "hz") == 0) config.freq_hz = binding->value;
    }
    return solar_os_servo_open_expansion(name, &config);
}

static esp_err_t detach(const char *name)
{
    return solar_os_servo_close(name, SOLAR_OS_SERVO_EXPANSION_OWNER);
}

static const solar_os_expansion_binding_spec_t bindings[] = {
    {.key = "signal", .role = "signal", .value_hint = "gpio", .kind = SOLAR_OS_EXPANSION_BINDING_PWM, .required = true},
    {.key = "min_us", .role = "min_us", .value_hint = "1000", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER,
     .has_value_range = true, .min_value = 1, .max_value = 999999},
    {.key = "max_us", .role = "max_us", .value_hint = "2000", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER,
     .has_value_range = true, .min_value = 1, .max_value = 999999},
    {.key = "min_deg", .role = "min_deg", .value_hint = "-90", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER},
    {.key = "max_deg", .role = "max_deg", .value_hint = "90", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER},
    {.key = "hz", .role = "hz", .value_hint = "50", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER,
     .has_value_range = true, .min_value = 1, .max_value = SOLAR_OS_SERVO_FREQ_MAX_HZ},
};

const solar_os_expansion_driver_t solar_os_pwm_servo_expansion_driver = {
    .name = "pwm-servo", .category = SOLAR_OS_EXPANSION_CATEGORY_UTILITY,
    .summary = "Hobby servo on a native PWM signal",
    .required_capabilities = SOLAR_OS_BOARD_CAP_EXPANSION_PWM,
    .binding_specs = bindings, .binding_spec_count = sizeof(bindings) / sizeof(bindings[0]),
    .attach = attach, .detach = detach,
};
