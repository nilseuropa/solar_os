#include "solar_os_pa1010d.h"

static const int addresses[] = {0x10};
static const solar_os_expansion_binding_spec_t binding_specs[] = {
    {.key = "i2c", .value_hint = "bus", .kind = SOLAR_OS_EXPANSION_BINDING_I2C_BUS, .required = true},
    {.key = "addr", .value_hint = "0x10", .kind = SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS, .required = true,
        .allowed_values = addresses, .allowed_value_count = sizeof(addresses) / sizeof(addresses[0])},
};

const solar_os_expansion_driver_t solar_os_pa1010d_expansion_driver = {
    .name = "pa1010d",
    .category = SOLAR_OS_EXPANSION_CATEGORY_SENSOR,
    .summary = "PA1010D GNSS receiver on I2C (Adafruit Mini GPS)",
    .required_capabilities = SOLAR_OS_BOARD_CAP_EXPANSION_I2C,
    .probe_supported = true,
    .background_attach = true,
    .binding_specs = binding_specs,
    .binding_spec_count = sizeof(binding_specs) / sizeof(binding_specs[0]),
    .attach = solar_os_pa1010d_attach,
    .detach = solar_os_pa1010d_detach,
};
