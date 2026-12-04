#include "solar_os_seesaw_encoder.h"

#include <stdint.h>

static const int addresses[] = {0x36, 0x37, 0x38, 0x39, 0x3a, 0x3b, 0x3c, 0x3d};
static const int booleans[] = {0, 1};
static const solar_os_expansion_binding_spec_t binding_specs[] = {
    {.key = "i2c", .value_hint = "bus", .kind = SOLAR_OS_EXPANSION_BINDING_I2C_BUS, .required = true},
    {.key = "addr", .value_hint = "0x36", .kind = SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS, .required = true,
        .allowed_values = addresses, .allowed_value_count = sizeof(addresses) / sizeof(addresses[0])},
    {.key = "invert", .value_hint = "0|1", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER, .role = "invert",
        .allowed_values = booleans, .allowed_value_count = 2},
    {.key = "keys", .value_hint = "0|1", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER, .role = "keys",
        .allowed_values = booleans, .allowed_value_count = 2},
    {.key = "long_ms", .value_hint = "600", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER, .role = "long_ms",
        .has_value_range = true, .min_value = 0, .max_value = 5000},
    {.key = "led", .value_hint = "0|1", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER, .role = "led",
        .allowed_values = booleans, .allowed_value_count = 2},
    {.key = "led_level", .value_hint = "32", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER, .role = "led_level",
        .has_value_range = true, .min_value = 1, .max_value = 255},
};

const solar_os_expansion_driver_t solar_os_seesaw_encoder_expansion_driver = {
    .name = "seesaw-encoder",
    .category = SOLAR_OS_EXPANSION_CATEGORY_INPUT,
    .summary = "Adafruit I2C seesaw rotary encoder (Up/Down, Enter, Escape)",
    .required_capabilities = SOLAR_OS_BOARD_CAP_EXPANSION_I2C,
    .probe_supported = true,
    .binding_specs = binding_specs,
    .binding_spec_count = sizeof(binding_specs) / sizeof(binding_specs[0]),
    .attach = solar_os_seesaw_encoder_attach,
    .detach = solar_os_seesaw_encoder_detach,
};
