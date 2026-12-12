#pragma once

/* Mirror of the Sticky board defaults, kept in sync with
 * boards/manifests/seeed_reterminal_sticky.toml. */
#define SOLAR_OS_BOARD_DEFAULT_EXPANSION_DEVICE_COUNT 2
#define SOLAR_OS_BOARD_DEFAULT_EXPANSION_DEVICES { \
    { .driver = "bq27220", .name = "battery0", .binding_count = 3, \
      .bindings = (const solar_os_expansion_binding_t[]){ \
          { .kind = SOLAR_OS_EXPANSION_BINDING_I2C_BUS, .target = "i2c0" }, \
          { .kind = SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS, .value = 0x55 }, \
          { .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER, .role = "sense_milliohms", .value = 100 } } }, \
    { .driver = "bq25616", .name = "charger0", .binding_count = 4, \
      .bindings = (const solar_os_expansion_binding_t[]){ \
          { .kind = SOLAR_OS_EXPANSION_BINDING_GPIO, .role = "pin", .value = 39 }, \
          { .kind = SOLAR_OS_EXPANSION_BINDING_GPIO, .role = "stat", .value = 40 }, \
          { .kind = SOLAR_OS_EXPANSION_BINDING_GPIO, .role = "power_detect", .value = 9 }, \
          { .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER, .role = "active", .value = 0 } } }, \
}

#define SOLAR_OS_BOARD_EXPANSION_GPIO_MASK \
    ((1ULL << 9) | (1ULL << 39) | (1ULL << 40))
#define SOLAR_OS_BOARD_EXPANSION_ADC_MASK 0ULL
#define SOLAR_OS_BOARD_EXPANSION_PWM_MASK 0ULL
#define SOLAR_OS_BOARD_RUNTIME_I2S_PORT_MASK 0U
