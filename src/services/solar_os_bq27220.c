#include "solar_os_bq27220.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "esp_check.h"
#include "esp_log.h"
#include "solar_os_battery.h"
#include "solar_os_buses.h"

/* TI BQ27220 standard commands, SLUUBD4A.
 *
 * BatteryStatus()[DSG] is clear in both CHARGE and RELAXATION mode, so it cannot
 * tell charging from a full or resting battery. The sign of Current() can. The
 * gauge does not measure external power; the charger service reports it. */

#define BQ27220_REG_VOLTAGE 0x08U /* mV, uint16 LE */
#define BQ27220_REG_CURRENT 0x0CU /* int16 LE, positive while charging */
#define BQ27220_REG_STATE_OF_CHARGE 0x2CU /* percent, uint16 LE */

/* Default Chg and Dsg Current Threshold (SLUUBD4A 4.9.56, 4.9.57). They are in
 * the gauge's own current scale, which depends on the board's sense resistor, so
 * they compare with the raw reading. */
#define BQ27220_CHARGE_THRESHOLD 75
#define BQ27220_DISCHARGE_THRESHOLD (-60)

typedef struct {
    bool active;
    char name[SOLAR_OS_EXPANSION_DEVICE_NAME_MAX];
    char i2c_bus[SOLAR_OS_EXPANSION_TARGET_MAX];
    uint8_t address;
} solar_os_bq27220_device_t;

static const char *TAG = "bq27220";
static solar_os_bq27220_device_t gauge_device;

static esp_err_t parse_bindings(const solar_os_expansion_binding_t *bindings,
                                size_t binding_count,
                                char *i2c_bus,
                                size_t i2c_bus_len,
                                uint8_t *address)
{
    bool have_i2c = false;
    bool have_address = false;

    if (bindings == NULL || i2c_bus == NULL || address == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    i2c_bus[0] = '\0';
    *address = 0U;

    for (size_t i = 0; i < binding_count; i++) {
        const solar_os_expansion_binding_t *binding = &bindings[i];
        switch (binding->kind) {
        case SOLAR_OS_EXPANSION_BINDING_I2C_BUS:
            if (have_i2c) {
                return ESP_ERR_INVALID_ARG;
            }
            strlcpy(i2c_bus, binding->target, i2c_bus_len);
            have_i2c = true;
            break;
        case SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS:
            if (have_address || binding->value != SOLAR_OS_BQ27220_ADDRESS) {
                return ESP_ERR_INVALID_ARG;
            }
            *address = (uint8_t)binding->value;
            have_address = true;
            break;
        default:
            return ESP_ERR_INVALID_ARG;
        }
    }

    return have_i2c && have_address &&
            solar_os_expansion_find_i2c_bus(i2c_bus, NULL, NULL)
        ? ESP_OK
        : ESP_ERR_INVALID_ARG;
}

static esp_err_t read_word(const solar_os_bq27220_device_t *device, uint8_t reg,
                           uint16_t *value)
{
    uint8_t data[2] = {0};
    ESP_RETURN_ON_ERROR(
        solar_os_bus_i2c_read_reg(device->i2c_bus, device->address, reg, data, sizeof(data)),
        TAG, "register read failed");
    *value = (uint16_t)(data[0] | (data[1] << 8));
    return ESP_OK;
}

static esp_err_t battery_read(void *user, solar_os_battery_sample_t *sample)
{
    solar_os_bq27220_device_t *device = user;
    if (device == NULL || !device->active || sample == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    uint16_t voltage_mv = 0;
    ESP_RETURN_ON_ERROR(read_word(device, BQ27220_REG_VOLTAGE, &voltage_mv),
                        TAG, "voltage read failed");
    uint16_t percent = 0;
    ESP_RETURN_ON_ERROR(read_word(device, BQ27220_REG_STATE_OF_CHARGE, &percent),
                        TAG, "state of charge read failed");
    if (percent > 100U) return ESP_ERR_INVALID_RESPONSE;

    /* Between the thresholds, or without a current reading, the direction is
     * unknown rather than "not charging". */
    uint16_t raw = 0;
    const bool current_valid = read_word(device, BQ27220_REG_CURRENT, &raw) == ESP_OK;
    const int16_t current = (int16_t)raw;
    const bool charging = current_valid && current > BQ27220_CHARGE_THRESHOLD;
    const bool discharging = current_valid && current < BQ27220_DISCHARGE_THRESHOLD;

    *sample = (solar_os_battery_sample_t) {
        .battery_mv = voltage_mv,
        .calibrated = true,
        .percent_valid = true,
        .percent = (uint8_t)percent,
        .charging_valid = charging || discharging,
        .charging = charging,
    };
    return ESP_OK;
}

static void clear_device(solar_os_bq27220_device_t *device)
{
    if (device == NULL) {
        return;
    }
    memset(device, 0, sizeof(*device));
}

esp_err_t solar_os_bq27220_attach(const char *name,
                                  const solar_os_expansion_binding_t *bindings,
                                  size_t binding_count)
{
    char i2c_bus[SOLAR_OS_EXPANSION_TARGET_MAX] = {0};
    uint8_t address = 0U;

    if (name == NULL || name[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    if (gauge_device.active) {
        return ESP_ERR_INVALID_STATE;
    }
    ESP_RETURN_ON_ERROR(parse_bindings(bindings, binding_count, i2c_bus, sizeof(i2c_bus), &address),
                        TAG, "invalid bindings");
    ESP_RETURN_ON_ERROR(solar_os_bus_i2c_probe(i2c_bus, address), TAG, "BQ27220 not found");

    clear_device(&gauge_device);
    gauge_device.active = true;
    gauge_device.address = address;
    strlcpy(gauge_device.name, name, sizeof(gauge_device.name));
    strlcpy(gauge_device.i2c_bus, i2c_bus, sizeof(gauge_device.i2c_bus));

    const solar_os_battery_provider_t provider = {
        .read = battery_read,
        .user = &gauge_device,
    };
    const esp_err_t ret = solar_os_battery_register_provider(name, &provider);
    if (ret != ESP_OK) {
        clear_device(&gauge_device);
        return ret;
    }

    ESP_LOGI(TAG, "%s attached on %s address 0x%02x", name, i2c_bus, address);
    return ESP_OK;
}

esp_err_t solar_os_bq27220_detach(const char *name)
{
    if (!gauge_device.active || name == NULL || strcmp(gauge_device.name, name) != 0) {
        return ESP_ERR_NOT_FOUND;
    }
    ESP_RETURN_ON_ERROR(solar_os_battery_unregister_provider(name), TAG, "unregister failed");
    clear_device(&gauge_device);
    return ESP_OK;
}
