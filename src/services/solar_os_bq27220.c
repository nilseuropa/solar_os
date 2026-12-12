#include "solar_os_bq27220.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_log.h"
#include "solar_os_battery.h"
#include "solar_os_buses.h"

/* TI BQ27220 standard commands, SLUUBD4A.
 *
 * BatteryStatus()[DSG] is not used to report power or charging: the datasheet
 * defines it as set in DISCHARGE mode and clear in both CHARGE and RELAXATION
 * mode (SLUUBD4A 2.7 and 1.1.11), so a resting full battery and an active
 * charge look the same. Charge direction comes from Current() instead, and
 * external power comes from the board's power-detect input when one is wired.
 *
 * Current() is a signed value in mA calibrated for a 10 mOhm sense resistor.
 * Boards with a different resistor declare it through the sense binding; the
 * driver scales every reading and every gauge threshold by that ratio. */

#define BQ27220_REG_VOLTAGE 0x08U /* mV, uint16 LE */
#define BQ27220_REG_CURRENT 0x0CU /* signed mA, uint16 LE, gauge scale */
#define BQ27220_REG_STATE_OF_CHARGE 0x2CU /* percent, uint16 LE */
#define BQ27220_READ_LEN 2U

/* Chg Current Threshold, Dsg Current Threshold, and Quit Current defaults from
 * SLUUBD4A Table 3-2, in gauge units. */
#define BQ27220_CHARGE_DETECT_GAUGE_MA 75
#define BQ27220_DISCHARGE_DETECT_GAUGE_MA 60
#define BQ27220_GAUGE_SENSE_MILLIOHMS 10U
#define BQ27220_DEFAULT_SENSE_MILLIOHMS 10U

typedef struct {
    bool active;
    char name[SOLAR_OS_EXPANSION_DEVICE_NAME_MAX];
    char i2c_bus[SOLAR_OS_EXPANSION_TARGET_MAX];
    uint8_t address;
    int power_pin;
    uint16_t sense_milliohms;
} solar_os_bq27220_device_t;

typedef struct {
    char i2c_bus[SOLAR_OS_EXPANSION_TARGET_MAX];
    uint8_t address;
    int power_pin;
    uint16_t sense_milliohms;
    bool have_power;
    bool have_sense;
} solar_os_bq27220_bindings_t;

static const char *TAG = "bq27220";
static solar_os_bq27220_device_t gauge_device;

static esp_err_t read_word(const solar_os_bq27220_device_t *device, uint8_t reg,
                           uint16_t *value)
{
    uint8_t data[BQ27220_READ_LEN] = {0};
    ESP_RETURN_ON_ERROR(
        solar_os_bus_i2c_read_reg(device->i2c_bus, device->address, reg,
                                  data, sizeof(data)),
        TAG, "read failed");
    *value = (uint16_t)(data[0] | (data[1] << 8));
    return ESP_OK;
}

static int32_t scale_current(const solar_os_bq27220_device_t *device, int16_t raw)
{
    const int32_t scaled = (int32_t)(((int64_t)raw * BQ27220_GAUGE_SENSE_MILLIOHMS) /
                                     device->sense_milliohms);
    return scaled;
}

static int32_t scaled_threshold(const solar_os_bq27220_device_t *device,
                                int32_t gauge_ma)
{
    const int64_t numerator = (int64_t)gauge_ma * BQ27220_GAUGE_SENSE_MILLIOHMS;
    const int64_t denominator = device->sense_milliohms;
    int64_t scaled = (numerator + denominator - 1) / denominator; /* round up */
    if (scaled < 1 && gauge_ma > 0) scaled = 1;
    return (int32_t)scaled;
}

static esp_err_t read_charging(const solar_os_bq27220_device_t *device,
                               bool *valid,
                               bool *charging)
{
    uint16_t raw = 0;
    *valid = false;
    *charging = false;
    const esp_err_t err = read_word(device, BQ27220_REG_CURRENT, &raw);
    if (err != ESP_OK) return err;
    const int32_t current_ma = scale_current(device, (int16_t)raw);
    const int32_t charge_ma =
        scaled_threshold(device, BQ27220_CHARGE_DETECT_GAUGE_MA);
    const int32_t discharge_ma =
        scaled_threshold(device, BQ27220_DISCHARGE_DETECT_GAUGE_MA);
    if (current_ma >= charge_ma) {
        *valid = true;
        *charging = true;
    } else if (current_ma <= -discharge_ma) {
        *valid = true;
        *charging = false;
    }
    /* Between the thresholds the gauge is in RELAXATION mode or the current is
     * below its detection band, so neither direction is claimed. */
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

    /* A failed current read leaves charge direction unknown instead of turning
     * a bus error into a "not charging" reading. */
    bool charging_valid = false;
    bool charging = false;
    const bool have_current =
        read_charging(device, &charging_valid, &charging) == ESP_OK;
    if (!have_current) charging_valid = false;

    solar_os_battery_sample_t value = {
        .battery_mv = voltage_mv,
        .calibrated = true,
        .percent_valid = true,
        .percent = (uint8_t)percent,
        .charging_valid = charging_valid,
        .charging = charging,
    };
    if (device->power_pin >= 0) {
        value.external_power_valid = true;
        value.external_power = gpio_get_level((gpio_num_t)device->power_pin) != 0;
    }
    *sample = value;
    return ESP_OK;
}

static void clear_device(solar_os_bq27220_device_t *device)
{
    if (device == NULL) {
        return;
    }
    memset(device, 0, sizeof(*device));
    device->power_pin = -1;
}

static esp_err_t parse_bindings(const solar_os_expansion_binding_t *bindings,
                                size_t binding_count,
                                solar_os_bq27220_bindings_t *parsed)
{
    if (bindings == NULL || parsed == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(parsed, 0, sizeof(*parsed));
    parsed->power_pin = -1;
    parsed->sense_milliohms = BQ27220_DEFAULT_SENSE_MILLIOHMS;
    bool have_i2c = false;
    bool have_address = false;

    for (size_t i = 0; i < binding_count; i++) {
        const solar_os_expansion_binding_t *binding = &bindings[i];
        switch (binding->kind) {
        case SOLAR_OS_EXPANSION_BINDING_I2C_BUS:
            if (have_i2c) return ESP_ERR_INVALID_ARG;
            strlcpy(parsed->i2c_bus, binding->target, sizeof(parsed->i2c_bus));
            have_i2c = true;
            break;
        case SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS:
            if (have_address || binding->value != SOLAR_OS_BQ27220_ADDRESS) {
                return ESP_ERR_INVALID_ARG;
            }
            parsed->address = (uint8_t)binding->value;
            have_address = true;
            break;
        case SOLAR_OS_EXPANSION_BINDING_GPIO:
            if (strcmp(binding->role, "power_detect") != 0 || parsed->have_power ||
                !GPIO_IS_VALID_GPIO(binding->value)) {
                return ESP_ERR_INVALID_ARG;
            }
            parsed->power_pin = binding->value;
            parsed->have_power = true;
            break;
        case SOLAR_OS_EXPANSION_BINDING_PARAMETER:
            if (strcmp(binding->role, "sense_milliohms") != 0 ||
                parsed->have_sense ||
                binding->value <= 0 || binding->value > 1000) {
                return ESP_ERR_INVALID_ARG;
            }
            parsed->sense_milliohms = (uint16_t)binding->value;
            parsed->have_sense = true;
            break;
        default:
            return ESP_ERR_INVALID_ARG;
        }
    }

    return have_i2c && have_address &&
            solar_os_expansion_find_i2c_bus(parsed->i2c_bus, NULL, NULL)
        ? ESP_OK
        : ESP_ERR_INVALID_ARG;
}

esp_err_t solar_os_bq27220_attach(const char *name,
                                  const solar_os_expansion_binding_t *bindings,
                                  size_t binding_count)
{
    solar_os_bq27220_bindings_t parsed;

    if (name == NULL || name[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    if (gauge_device.active) {
        return ESP_ERR_INVALID_STATE;
    }
    ESP_RETURN_ON_ERROR(parse_bindings(bindings, binding_count, &parsed),
                        TAG, "invalid bindings");
    ESP_RETURN_ON_ERROR(solar_os_bus_i2c_probe(parsed.i2c_bus, parsed.address),
                        TAG, "BQ27220 not found");

    if (parsed.have_power) {
        const gpio_config_t config = {
            .pin_bit_mask = 1ULL << parsed.power_pin,
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        ESP_RETURN_ON_ERROR(gpio_config(&config), TAG,
                            "power detect GPIO config failed");
    }

    clear_device(&gauge_device);
    gauge_device.active = true;
    gauge_device.address = parsed.address;
    gauge_device.power_pin = parsed.power_pin;
    gauge_device.sense_milliohms = parsed.sense_milliohms;
    strlcpy(gauge_device.name, name, sizeof(gauge_device.name));
    strlcpy(gauge_device.i2c_bus, parsed.i2c_bus, sizeof(gauge_device.i2c_bus));

    const solar_os_battery_provider_t provider = {
        .read = battery_read,
        .user = &gauge_device,
    };
    const esp_err_t ret = solar_os_battery_register_provider(name, &provider);
    if (ret != ESP_OK) {
        clear_device(&gauge_device);
        return ret;
    }

    ESP_LOGI(TAG, "%s attached on %s address 0x%02x sense=%umOhm power=%s",
             name, parsed.i2c_bus, parsed.address,
             (unsigned)parsed.sense_milliohms,
             parsed.have_power ? "gpio" : "none");
    return ESP_OK;
}

esp_err_t solar_os_bq27220_detach(const char *name)
{
    if (!gauge_device.active || name == NULL ||
        strcmp(gauge_device.name, name) != 0) {
        return ESP_ERR_NOT_FOUND;
    }
    ESP_RETURN_ON_ERROR(solar_os_battery_unregister_provider(name), TAG,
                        "unregister failed");
    clear_device(&gauge_device);
    return ESP_OK;
}
