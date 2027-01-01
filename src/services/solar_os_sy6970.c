#include "solar_os_sy6970.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "sy6970.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "solar_os_buses.h"
#include "solar_os_charger.h"
#include "solar_os_sync.h"
#include "solar_os_power.h"

#define SY6970_DEVICE_MAX 2U
/* The SY6970 answers at 0x6A on this board; 0x6B is the BQ25896's address
 * (confirmed by I2C probe on the T-Deck Max). */
#define SY6970_ADDRESS 0x6AU

typedef struct {
    bool active;
    char name[SOLAR_OS_EXPANSION_DEVICE_NAME_MAX];
    char i2c_bus[SOLAR_OS_EXPANSION_TARGET_MAX];
    uint8_t address;
    SemaphoreHandle_t mutex;
    StaticSemaphore_t mutex_storage;
    sy6970_t chip;
} sy6970_device_t;

typedef struct {
    char i2c_bus[SOLAR_OS_EXPANSION_TARGET_MAX];
    uint8_t address;
    bool have_charge_current;
    uint16_t charge_current_ma;
    bool have_charge_voltage;
    uint16_t charge_voltage_mv;
} sy6970_bindings_t;

static const char *TAG = "sy6970";
static EXT_RAM_BSS_ATTR sy6970_device_t devices[SY6970_DEVICE_MAX];
/* Held for a whole attach or detach, so that two of them never pick, fill or
 * clear the same slot. Callbacks use the per-device mutex instead. */
static EXT_RAM_BSS_ATTR solar_os_lifecycle_t lifecycle;

static esp_err_t chip_read(void *ctx, uint8_t reg, uint8_t *data, size_t len)
{
    sy6970_device_t *device = ctx;
    return solar_os_bus_i2c_read_reg(device->i2c_bus, device->address,
                                     reg, data, len);
}

static esp_err_t chip_write(void *ctx,
                            uint8_t reg,
                            const uint8_t *data,
                            size_t len)
{
    sy6970_device_t *device = ctx;
    return solar_os_bus_i2c_write_reg(device->i2c_bus, device->address,
                                      reg, data, len);
}

static esp_err_t power_off(void *context)
{
    sy6970_device_t *device = context;
    if (!device->active) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(device->mutex, portMAX_DELAY);
    const esp_err_t err = sy6970_power_off(&device->chip);
    xSemaphoreGive(device->mutex);
    return err;
}

static esp_err_t with_status(void *ctx, solar_os_charger_status_t *status)
{
    sy6970_device_t *device = ctx;
    if (device == NULL || !device->active) return ESP_ERR_INVALID_STATE;
    sy6970_status_t chip_status;
    xSemaphoreTake(device->mutex, portMAX_DELAY);
    const esp_err_t ret = sy6970_read_status(&device->chip, &chip_status);
    xSemaphoreGive(device->mutex);
    if (ret == ESP_OK) {
        *status = (solar_os_charger_status_t) {
            .enabled = chip_status.enabled,
            .input_present = chip_status.input_present,
            .power_good = chip_status.power_good,
            .state = (solar_os_charger_state_t)(chip_status.state + 1U),
            .input_current_limit_ma = chip_status.input_current_limit_ma,
            .charge_current_ma = chip_status.charge_current_ma,
            .charge_voltage_mv = chip_status.charge_voltage_mv,
            .fault = chip_status.fault,
        };
    }
    return ret;
}

static esp_err_t read_input_present(void *ctx, bool *present)
{
    sy6970_device_t *device = ctx;
    if (device == NULL || !device->active) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(device->mutex, portMAX_DELAY);
    const esp_err_t ret = sy6970_read_input_present(&device->chip, present);
    xSemaphoreGive(device->mutex);
    return ret;
}

#define CHIP_SETTER(name, function) \
    static esp_err_t name(void *ctx, uint16_t value) \
    { \
        sy6970_device_t *device = ctx; \
        if (device == NULL || !device->active) return ESP_ERR_INVALID_STATE; \
        xSemaphoreTake(device->mutex, portMAX_DELAY); \
        const esp_err_t ret = function(&device->chip, value); \
        xSemaphoreGive(device->mutex); \
        return ret; \
    }

CHIP_SETTER(set_input_current_limit, sy6970_set_input_current_limit)
CHIP_SETTER(set_charge_current, sy6970_set_charge_current)
CHIP_SETTER(set_charge_voltage, sy6970_set_charge_voltage)
#undef CHIP_SETTER

static esp_err_t set_enabled(void *ctx, bool enabled)
{
    sy6970_device_t *device = ctx;
    if (device == NULL || !device->active) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(device->mutex, portMAX_DELAY);
    const esp_err_t ret = sy6970_set_enabled(&device->chip, enabled);
    xSemaphoreGive(device->mutex);
    return ret;
}

static const solar_os_charger_ops_t charger_ops = {
    .read_status = with_status,
    .set_enabled = set_enabled,
    .set_input_current_limit = set_input_current_limit,
    .set_charge_current = set_charge_current,
    .set_charge_voltage = set_charge_voltage,
    .read_input_present = read_input_present,
};

static esp_err_t parse_bindings(const solar_os_expansion_binding_t *bindings,
                                size_t binding_count,
                                sy6970_bindings_t *parsed)
{
    bool have_i2c = false;
    bool have_address = false;
    if (bindings == NULL || parsed == NULL) return ESP_ERR_INVALID_ARG;
    memset(parsed, 0, sizeof(*parsed));
    for (size_t i = 0; i < binding_count; i++) {
        const solar_os_expansion_binding_t *binding = &bindings[i];
        if (binding->kind == SOLAR_OS_EXPANSION_BINDING_I2C_BUS && !have_i2c) {
            strlcpy(parsed->i2c_bus, binding->target, sizeof(parsed->i2c_bus));
            have_i2c = true;
        } else if (binding->kind == SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS &&
                   !have_address && binding->value == SY6970_ADDRESS) {
            parsed->address = (uint8_t)binding->value;
            have_address = true;
        } else if (binding->kind == SOLAR_OS_EXPANSION_BINDING_PARAMETER &&
                   strcmp(binding->role, "charge_current") == 0 &&
                   !parsed->have_charge_current) {
            parsed->charge_current_ma = (uint16_t)binding->value;
            parsed->have_charge_current = true;
        } else if (binding->kind == SOLAR_OS_EXPANSION_BINDING_PARAMETER &&
                   strcmp(binding->role, "charge_voltage") == 0 &&
                   !parsed->have_charge_voltage) {
            parsed->charge_voltage_mv = (uint16_t)binding->value;
            parsed->have_charge_voltage = true;
        } else {
            return ESP_ERR_INVALID_ARG;
        }
    }
    return have_i2c && have_address &&
        solar_os_expansion_find_i2c_bus(parsed->i2c_bus, NULL, NULL) ?
        ESP_OK : ESP_ERR_INVALID_ARG;
}

static void clear_device(sy6970_device_t *device)
{
    if (device->mutex != NULL) vSemaphoreDelete(device->mutex);
    memset(device, 0, sizeof(*device));
}

static esp_err_t attach_locked(
    const char *name,
    const solar_os_expansion_binding_t *bindings,
    size_t binding_count)
{
    sy6970_device_t *device = NULL;
    for (size_t i = 0; i < SY6970_DEVICE_MAX; i++) {
        if (devices[i].active && strcmp(devices[i].name, name) == 0)
            return ESP_ERR_INVALID_STATE;
        if (!devices[i].active && device == NULL) device = &devices[i];
    }
    if (device == NULL) return ESP_ERR_NO_MEM;

    sy6970_bindings_t parsed;
    ESP_RETURN_ON_ERROR(parse_bindings(bindings, binding_count, &parsed),
                        TAG, "invalid bindings");
    memset(device, 0, sizeof(*device));
    device->active = true;
    device->address = parsed.address;
    strlcpy(device->name, name, sizeof(device->name));
    strlcpy(device->i2c_bus, parsed.i2c_bus, sizeof(device->i2c_bus));
    device->mutex = xSemaphoreCreateMutexStatic(&device->mutex_storage);
    if (device->mutex == NULL) {
        clear_device(device);
        return ESP_ERR_NO_MEM;
    }

    esp_err_t ret = solar_os_bus_i2c_probe(device->i2c_bus, device->address);
    const sy6970_io_t io = {
        .read = chip_read,
        .write = chip_write,
        .ctx = device,
    };
    if (ret == ESP_OK) ret = sy6970_init(&device->chip, &io);
    if (ret == ESP_OK && parsed.have_charge_current)
        ret = sy6970_set_charge_current(&device->chip,
                                         parsed.charge_current_ma);
    if (ret == ESP_OK && parsed.have_charge_voltage)
        ret = sy6970_set_charge_voltage(&device->chip,
                                         parsed.charge_voltage_mv);
    if (ret != ESP_OK) {
        if (device->chip.initialized) (void)sy6970_deinit(&device->chip);
        clear_device(device);
        return ret;
    }

    const solar_os_charger_registration_t registration = {
        .name = name,
        .driver = "sy6970",
        .input_current_limit_ma = {
            SY6970_INPUT_CURRENT_MIN_MA,
            SY6970_INPUT_CURRENT_MAX_MA,
            SY6970_INPUT_CURRENT_STEP_MA,
        },
        .charge_current_ma = {
            SY6970_CHARGE_CURRENT_MIN_MA,
            SY6970_CHARGE_CURRENT_MAX_MA,
            SY6970_CHARGE_CURRENT_STEP_MA,
        },
        .charge_voltage_mv = {
            SY6970_CHARGE_VOLTAGE_MIN_MV,
            SY6970_CHARGE_VOLTAGE_MAX_MV,
            SY6970_CHARGE_VOLTAGE_STEP_MV,
        },
        .ops = &charger_ops,
        .ctx = device,
    };
    ret = solar_os_charger_register(&registration);
    if (ret != ESP_OK) {
        (void)sy6970_deinit(&device->chip);
        clear_device(device);
        return ret;
    }
    (void)solar_os_power_register_off_provider(name, power_off, device);
    ESP_LOGI(TAG, "%s attached on %s addr=0x%02x part=%u rev=%u",
             name, device->i2c_bus, device->address,
             device->chip.part_number, device->chip.revision);
    return ESP_OK;
}

esp_err_t solar_os_sy6970_attach(
    const char *name,
    const solar_os_expansion_binding_t *bindings,
    size_t binding_count)
{
    if (name == NULL || name[0] == '\0') return ESP_ERR_INVALID_ARG;
    if (!solar_os_lifecycle_enter(&lifecycle)) return ESP_ERR_NO_MEM;
    const esp_err_t ret = attach_locked(name, bindings, binding_count);
    solar_os_lifecycle_leave(&lifecycle);
    return ret;
}

static esp_err_t detach_locked(const char *name)
{
    for (size_t i = 0; i < SY6970_DEVICE_MAX; i++) {
        sy6970_device_t *device = &devices[i];
        if (!device->active || strcmp(device->name, name) != 0) continue;
        const esp_err_t charger_error = solar_os_charger_unregister_owned(name, device);
        if (charger_error != ESP_OK && charger_error != ESP_ERR_NOT_FOUND) return charger_error;
        const esp_err_t power_error = solar_os_power_unregister_off_provider(device);
        if (power_error != ESP_OK && power_error != ESP_ERR_NOT_FOUND) return power_error;
        const esp_err_t ret = sy6970_deinit(&device->chip);
        clear_device(device);
        return ret;
    }
    return ESP_ERR_NOT_FOUND;
}

esp_err_t solar_os_sy6970_detach(const char *name)
{
    if (name == NULL) return ESP_ERR_INVALID_ARG;
    if (!solar_os_lifecycle_enter(&lifecycle)) return ESP_ERR_NO_MEM;
    const esp_err_t ret = detach_locked(name);
    solar_os_lifecycle_leave(&lifecycle);
    return ret;
}
