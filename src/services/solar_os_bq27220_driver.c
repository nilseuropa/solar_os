#include "solar_os_bq27220.h"

static const int addresses[] = {SOLAR_OS_BQ27220_ADDRESS};
static const solar_os_expansion_binding_spec_t binding_specs[] = {
    {.key = "i2c", .value_hint = "bus", .kind = SOLAR_OS_EXPANSION_BINDING_I2C_BUS, .required = true},
    {.key = "addr", .value_hint = "0x55", .kind = SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS, .required = true, .allowed_values = addresses, .allowed_value_count = sizeof(addresses) / sizeof(addresses[0])},
    {.key = "sense", .value_hint = "1..1000", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER,
     .role = "sense_milliohms", .has_value_range = true, .min_value = 1, .max_value = 1000},
};

const solar_os_expansion_driver_t solar_os_bq27220_expansion_driver = {
    .name = "bq27220",
    .category = SOLAR_OS_EXPANSION_CATEGORY_POWER,
    .summary = "BQ27220 fuel gauge",
    .required_capabilities = SOLAR_OS_BOARD_CAP_I2C,
    .probe_supported = false,
    .binding_specs = binding_specs,
    .binding_spec_count = sizeof(binding_specs) / sizeof(binding_specs[0]),
    .attach = solar_os_bq27220_attach,
    .detach = solar_os_bq27220_detach,
};
