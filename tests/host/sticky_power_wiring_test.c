/* Regression test for the Sticky power wiring: the runtime expansion registry
 * validates the binding arrays against the C driver descriptors, and the driver
 * attach functions accept them. Manifest validation alone cannot catch a
 * descriptor that forgot an optional binding. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "driver/gpio.h"
#include "solar_os_battery.h"
#include "solar_os_bq25616.h"
#include "solar_os_bq27220.h"
#include "solar_os_buses.h"
#include "solar_os_charger.h"
#include "solar_os_expansion.h"
#include "solar_os_board_caps.h"
#include "solar_os_gpio_controller.h"
#include "solar_os_pins.h"
#include "solar_os_stream.h"

/* ---- board wiring exactly as boards/manifests/seeed_reterminal_sticky.toml
 * declares it, in generated-header order ---- */
static const solar_os_expansion_binding_t battery_bindings[] = {
    {.kind = SOLAR_OS_EXPANSION_BINDING_I2C_BUS, .target = "i2c0"},
    {.kind = SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS, .value = 0x55},
    {.kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER, .role = "sense_milliohms", .value = 100},
};
static const solar_os_expansion_binding_t charger_bindings[] = {
    {.kind = SOLAR_OS_EXPANSION_BINDING_GPIO, .role = "pin", .value = 39},
    {.kind = SOLAR_OS_EXPANSION_BINDING_GPIO, .role = "power_detect", .value = 9},
    {.kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER, .role = "active", .value = 0},
};

static int levels[64];
static int power_level;
static unsigned battery_registrations;

size_t strlcpy(char *dst, const char *src, size_t size)
{
    const size_t length = strlen(src);
    if (size > 0) {
        const size_t copy = length < size - 1 ? length : size - 1;
        memcpy(dst, src, copy);
        dst[copy] = '\0';
    }
    return length;
}

esp_err_t solar_os_bus_i2c_probe(const char *bus, uint8_t address)
{
    return strcmp(bus, "i2c0") == 0 && address == 0x55 ? ESP_OK
                                                      : ESP_ERR_NOT_FOUND;
}

esp_err_t solar_os_bus_i2c_read_reg(const char *bus, uint8_t address,
                                    uint8_t reg, uint8_t *data, size_t len)
{
    assert(strcmp(bus, "i2c0") == 0 && address == 0x55 && len == 2);
    uint16_t value = 0;
    if (reg == 0x08) value = 3800;         /* voltage */
    else if (reg == 0x2c) value = 55;      /* state of charge */
    else if (reg == 0x0c) value = 0;       /* current: relaxation */
    else assert(false);
    data[0] = (uint8_t)(value & 0xff);
    data[1] = (uint8_t)(value >> 8);
    return ESP_OK;
}

esp_err_t gpio_set_level(gpio_num_t pin, uint32_t level)
{
    assert(pin >= 0 && pin < 64);
    levels[pin] = (int)level;
    return ESP_OK;
}

esp_err_t gpio_set_direction(gpio_num_t pin, gpio_mode_t mode)
{
    assert(pin >= 0 && pin < 64 && mode == GPIO_MODE_INPUT_OUTPUT);
    return ESP_OK;
}

esp_err_t gpio_config(const gpio_config_t *config)
{
    assert(config != NULL && config->mode == GPIO_MODE_INPUT);
    return ESP_OK;
}

int gpio_get_level(gpio_num_t pin)
{
    if (pin == 9) return power_level;
    assert(pin == 39);
    return levels[39];
}

esp_err_t gpio_hold_en(gpio_num_t pin)
{
    (void)pin;
    return ESP_OK;
}

esp_err_t gpio_hold_dis(gpio_num_t pin)
{
    (void)pin;
    return ESP_OK;
}

esp_err_t solar_os_battery_register_provider(const char *owner,
                                             const solar_os_battery_provider_t *provider)
{
    assert(owner != NULL && provider != NULL && provider->read != NULL);
    battery_registrations++;
    return ESP_OK;
}

esp_err_t solar_os_battery_unregister_provider(const char *owner)
{
    assert(owner != NULL);
    return ESP_OK;
}

/* Registry dependencies that the wiring assertions never exercise. */
bool solar_os_board_has(solar_os_board_capability_t capability)
{
    (void)capability;
    return true;
}

bool solar_os_gpio_controller_find(const char *name,
                                   solar_os_gpio_controller_info_t *info)
{
    (void)name;
    (void)info;
    return false;
}

bool solar_os_pin_is_direct_gpio(int pin)
{
    return pin >= 0 && pin < 64;
}

bool solar_os_pin_get_info_by_pin(int pin, solar_os_pin_info_t *info)
{
    (void)info;
    return solar_os_pin_is_direct_gpio(pin);
}

static bool i2c0_bus(solar_os_bus_info_t *info)
{
    *info = (solar_os_bus_info_t){
        .active = true,
        .attached = true,
        .ready = true,
        .protocol = SOLAR_OS_BUS_PROTOCOL_I2C,
    };
    strlcpy(info->name, "i2c0", sizeof(info->name));
    return true;
}

size_t solar_os_bus_count_protocol(solar_os_bus_protocol_t protocol)
{
    return protocol == SOLAR_OS_BUS_PROTOCOL_I2C ? 1U : 0U;
}

bool solar_os_bus_get_protocol(solar_os_bus_protocol_t protocol,
                               size_t index,
                               solar_os_bus_info_t *info)
{
    if (protocol != SOLAR_OS_BUS_PROTOCOL_I2C || index != 0U || info == NULL) {
        return false;
    }
    return i2c0_bus(info);
}

bool solar_os_bus_find(const char *name, solar_os_bus_protocol_t protocol,
                       solar_os_bus_info_t *info)
{
    if (name == NULL || info == NULL || strcmp(name, "i2c0") != 0 ||
        protocol != SOLAR_OS_BUS_PROTOCOL_I2C) {
        return false;
    }
    return i2c0_bus(info);
}

esp_err_t solar_os_stream_get_info(const char *id, solar_os_stream_info_t *info)
{
    (void)id;
    (void)info;
    return ESP_ERR_NOT_FOUND;
}

static void expect_invalid(const char *driver,
                           const solar_os_expansion_binding_t *bindings,
                           size_t count,
                           solar_os_expansion_binding_validation_reason_t reason)
{
    solar_os_expansion_binding_validation_t validation = {0};
    assert(solar_os_expansion_validate_bindings(driver, bindings, count,
                                                &validation) ==
           ESP_ERR_INVALID_ARG);
    if (reason != SOLAR_OS_EXPANSION_BINDINGS_VALID) {
        assert(validation.reason == reason);
    }
}

int main(void)
{
    /* Both descriptors are compiled into the built-in table through
     * SOLAR_OS_EXPANSION_DRIVER_SYMBOLS, exactly like the firmware. */

    /* The runtime registry accepts every binding the manifest emits. A driver
     * descriptor that forgot "power" or "sense" fails right here. */
    solar_os_expansion_binding_validation_t validation = {0};
    assert(solar_os_expansion_validate_bindings("bq27220", battery_bindings,
                                                sizeof(battery_bindings) /
                                                    sizeof(battery_bindings[0]),
                                                &validation) == ESP_OK);
    assert(solar_os_expansion_validate_bindings("bq25616", charger_bindings,
                                                sizeof(charger_bindings) /
                                                    sizeof(charger_bindings[0]),
                                                &validation) == ESP_OK);

    /* Undeclared bindings are still rejected. */
    solar_os_expansion_binding_t extra_charger[4];
    memcpy(extra_charger, charger_bindings, sizeof(charger_bindings));
    extra_charger[3] = (solar_os_expansion_binding_t){
        .kind = SOLAR_OS_EXPANSION_BINDING_ADC, .role = "power_detect", .value = 1};
    expect_invalid("bq25616", extra_charger, 4,
                   SOLAR_OS_EXPANSION_BINDINGS_UNEXPECTED);
    solar_os_expansion_binding_t extra_battery[4];
    memcpy(extra_battery, battery_bindings, sizeof(battery_bindings));
    extra_battery[3] = (solar_os_expansion_binding_t){
        .kind = SOLAR_OS_EXPANSION_BINDING_GPIO, .role = "power_detect", .value = 9};
    expect_invalid("bq27220", extra_battery, 4,
                   SOLAR_OS_EXPANSION_BINDINGS_UNEXPECTED);

    /* Missing required bindings are rejected too. */
    expect_invalid("bq25616", charger_bindings, 1,
                   SOLAR_OS_EXPANSION_BINDINGS_MISSING);

    /* Out-of-range values are rejected before attachment. */
    solar_os_expansion_binding_t bad_sense[3];
    memcpy(bad_sense, battery_bindings, sizeof(battery_bindings));
    bad_sense[2].value = 0;
    expect_invalid("bq27220", bad_sense, 3,
                   SOLAR_OS_EXPANSION_BINDINGS_INVALID_VALUE);

    /* Both devices attach through their public entry points. */
    assert(solar_os_bq27220_expansion_driver.attach(
               "battery0", battery_bindings,
               sizeof(battery_bindings) / sizeof(battery_bindings[0])) == ESP_OK);
    assert(levels[39] == 0); /* charging stays enabled by default */
    assert(solar_os_bq25616_expansion_driver.attach(
               "charger0", charger_bindings,
               sizeof(charger_bindings) / sizeof(charger_bindings[0])) == ESP_OK);
    assert(battery_registrations == 1);
    assert(solar_os_charger_count() == 1U);
    solar_os_charger_info_t info;
    assert(solar_os_charger_get(0U, &info) && strcmp(info.name, "charger0") == 0);
    assert(strcmp(info.driver, "bq25616") == 0);

    /* The charger reports input presence from its own pin, so a battery bus
     * fault cannot turn USB presence into a false negative. */
    power_level = 1;
    solar_os_charger_status_t status;
    assert(solar_os_charger_read_status("charger0", &status) == ESP_OK);
    assert(status.enabled && status.input_present && status.power_good);
    /* A single STAT sample cannot prove a phase, so the state stays unknown. */
    assert(status.state == SOLAR_OS_CHARGER_STATE_UNKNOWN);

    /* Unplugged: not charging is provable from the input line alone. */
    power_level = 0;
    assert(solar_os_charger_read_status("charger0", &status) == ESP_OK);
    assert(!status.input_present && !status.power_good);
    assert(status.state == SOLAR_OS_CHARGER_STATE_NOT_CHARGING);

    /* Disabled with the cable plugged stays not charging. */
    power_level = 1;
    assert(solar_os_charger_set_enabled("charger0", false) == ESP_OK);
    assert(levels[39] == 1);
    assert(solar_os_charger_read_status("charger0", &status) == ESP_OK);
    assert(!status.enabled && status.input_present);
    assert(status.state == SOLAR_OS_CHARGER_STATE_NOT_CHARGING);

    assert(solar_os_bq25616_expansion_driver.detach("charger0") == ESP_OK);
    assert(solar_os_bq27220_expansion_driver.detach("battery0") == ESP_OK);
    return 0;
}
