#include "solar_os_bq25616.h"

static const solar_os_expansion_binding_spec_t binding_specs[] = {
    {.key = "pin", .value_hint = "gpio", .kind = SOLAR_OS_EXPANSION_BINDING_GPIO,
     .role = "pin", .required = true},
    {.key = "stat", .value_hint = "gpio", .kind = SOLAR_OS_EXPANSION_BINDING_GPIO,
     .role = "stat"},
    {.key = "power", .value_hint = "gpio", .kind = SOLAR_OS_EXPANSION_BINDING_GPIO,
     .role = "power_detect"},
    {.key = "active", .value_hint = "0|1", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER,
     .role = "active", .required = true, .has_value_range = true,
     .min_value = 0, .max_value = 1},
};

const solar_os_expansion_driver_t solar_os_bq25616_expansion_driver = {
    .name = "bq25616",
    .category = SOLAR_OS_EXPANSION_CATEGORY_POWER,
    .summary = "TI BQ25616 battery charger (enable, STAT, and input lines)",
    .required_capabilities = SOLAR_OS_BOARD_CAP_GPIO,
    .probe_supported = false,
    .early = true,
    .binding_specs = binding_specs,
    .binding_spec_count = sizeof(binding_specs) / sizeof(binding_specs[0]),
    .attach = solar_os_bq25616_attach,
    .detach = solar_os_bq25616_detach,
};
