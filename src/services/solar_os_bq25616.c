#include "solar_os_bq25616.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "solar_os_battery.h"
#include "solar_os_charger.h"

/* TI BQ25616 charger, SLUSC89.
 *
 * CE (EN_BAT_CHGn) is active low and the board pulls it down with 100 kOhm, so
 * an undriven pin charges: the hardware default is charging enabled. STAT is an
 * open-drain output that is LOW during a charge cycle, HIGH when charging has
 * completed or the charger is in SLEEP mode, and blinks at 1 Hz on a charge
 * suspend (fault). The board does not fit the recommended 10 kOhm pull-up and
 * routes no fault register, so this driver enables the internal pull-up and
 * only uses STAT as digital evidence.
 *
 * PWR_IN_VOLT is not read here: it is divided from VIN_5V and reaches the board
 * power-detect binding of the battery service, which stays the single source of
 * truth for external power. The /PG output is only a test point, so power-good
 * is not observable.
 *
 * A single STAT sample cannot prove a charge phase: the same pin blinks on a
 * fault, and completion and SLEEP both release it. This driver therefore
 * reports DONE only while the pin is released with VIN certified present by
 * PWR_IN_VOLT (SLEEP needs VIN below VBAT, which that divider excludes), and
 * reports FAST_CHARGE only while STAT asserts a cycle and the gauge measures
 * charge current. The phase itself (precharge/CC/CV) is not observable. */

#define BQ25616_DEVICE_MAX 2U
/* STAT blinks at 1 Hz during a fault: two edges inside this window cannot be a
 * normal single transition, so the second edge latches a fault. */
#define BQ25616_STAT_BLINK_WINDOW_US 1500000LL
/* Consecutive reads farther apart than this cannot be paired into one edge. */
#define BQ25616_STAT_EDGE_GAP_US 2000000LL
/* A quiet STAT line for this long means the blink stopped. */
#define BQ25616_STAT_FAULT_CLEAR_US 5000000LL
#define BQ25616_FAULT_STAT_BLINK 0x01U

typedef struct {
    bool active;
    char name[SOLAR_OS_EXPANSION_DEVICE_NAME_MAX];
    int enable_pin;
    int enable_level;
    int stat_pin;
    bool enabled;
    bool stat_sampled;
    bool stat_level;
    int64_t stat_us;
    bool stat_edge_seen;
    int64_t stat_edge_us;
    bool fault;
    SemaphoreHandle_t mutex;
    StaticSemaphore_t mutex_storage;
} bq25616_device_t;

typedef struct {
    int enable_pin;
    int enable_level;
    int stat_pin;
    bool have_pin;
    bool have_level;
} bq25616_bindings_t;

static const char *TAG = "bq25616";
static EXT_RAM_BSS_ATTR bq25616_device_t devices[BQ25616_DEVICE_MAX];

/* Charge current and voltage follow the board's ISET and VSET networks, so the
 * charger service advertises zero-width ranges: the setters below reject every
 * value and `charger status` reports no current or voltage limits. */
static const solar_os_charger_range_t fixed_range = {0U, 0U, 1U};

static esp_err_t drive_enable(bq25616_device_t *device, bool enabled)
{
    const int level = enabled ? device->enable_level : !device->enable_level;
    return gpio_set_level((gpio_num_t)device->enable_pin, level);
}

static esp_err_t set_enabled(void *ctx, bool enabled)
{
    bq25616_device_t *device = ctx;
    if (device == NULL || !device->active) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(device->mutex, portMAX_DELAY);
    esp_err_t ret = ESP_ERR_INVALID_STATE;
    if (device->active) {
        ret = drive_enable(device, enabled);
        if (ret == ESP_OK) {
            device->enabled = enabled;
            if (!enabled) {
                /* STAT is released while CE is high, so a latched blink cannot
                 * still describe the charger. */
                device->fault = false;
                device->stat_edge_seen = false;
            }
        }
    }
    xSemaphoreGive(device->mutex);
    return ret;
}

/* Sample STAT and pair consecutive samples into edges. A 1 Hz blink produces
 * two edges inside BQ25616_STAT_BLINK_WINDOW_US; a normal charge completion
 * produces one. The latch clears when the line has been quiet long enough. */
static void sample_stat(bq25616_device_t *device, bool *level, bool *available)
{
    *available = false;
    if (device->stat_pin < 0) return;
    const bool current = gpio_get_level((gpio_num_t)device->stat_pin) != 0;
    const int64_t now_us = esp_timer_get_time();
    xSemaphoreTake(device->mutex, portMAX_DELAY);
    if (device->active) {
        if (device->stat_sampled && current != device->stat_level) {
            const int64_t gap_us = now_us - device->stat_us;
            if (gap_us >= 0 && gap_us <= BQ25616_STAT_EDGE_GAP_US) {
                if (device->stat_edge_seen &&
                    now_us - device->stat_edge_us <= BQ25616_STAT_BLINK_WINDOW_US) {
                    device->fault = true;
                }
                device->stat_edge_us = now_us;
                device->stat_edge_seen = true;
            }
        }
        if (device->fault && device->stat_edge_seen &&
            now_us - device->stat_edge_us > BQ25616_STAT_FAULT_CLEAR_US) {
            device->fault = false;
        }
        device->stat_sampled = true;
        device->stat_level = current;
        device->stat_us = now_us;
    }
    xSemaphoreGive(device->mutex);
    *level = current;
    *available = true;
}

static esp_err_t read_status(void *ctx, solar_os_charger_status_t *status)
{
    bq25616_device_t *device = ctx;
    if (device == NULL || status == NULL) return ESP_ERR_INVALID_STATE;

    bool level = false;
    bool stat_available = false;
    sample_stat(device, &level, &stat_available);

    xSemaphoreTake(device->mutex, portMAX_DELAY);
    const bool active = device->active;
    const bool enabled = device->enabled;
    const bool fault = device->fault;
    xSemaphoreGive(device->mutex);
    if (!active) return ESP_ERR_INVALID_STATE;

    solar_os_battery_status_t battery;
    memset(&battery, 0, sizeof(battery));
    const bool have_battery = solar_os_battery_get_status(&battery) == ESP_OK;
    const bool input_known = have_battery && battery.external_power_known;
    const bool input = input_known && battery.external_power;
    /* Only used to corroborate that a charge cycle is moving current. */
    const bool charge_current = have_battery && battery.charging_known &&
        battery.charging;

    bool fault_reported = fault;
    if (!enabled || (input_known && !input)) fault_reported = false;

    solar_os_charger_state_t state = SOLAR_OS_CHARGER_STATE_UNKNOWN;
    if (!enabled) {
        /* Charging is off by request, whatever the input does. */
        state = SOLAR_OS_CHARGER_STATE_NOT_CHARGING;
    } else if (input_known && !input) {
        state = SOLAR_OS_CHARGER_STATE_NOT_CHARGING;
    } else if (input_known && stat_available && !fault_reported) {
        if (!level) {
            /* STAT asserted: a charge cycle is running. The BQ25616 does not
             * distinguish precharge from CC/CV, so the phase label is only
             * claimed when the gauge also measures charge current. */
            state = charge_current ? SOLAR_OS_CHARGER_STATE_FAST_CHARGE
                                   : SOLAR_OS_CHARGER_STATE_UNKNOWN;
        } else {
            /* STAT released with VIN certified above VBAT: charging completed,
             * since SLEEP needs VIN below VBAT and a fault blink was ruled out. */
            state = SOLAR_OS_CHARGER_STATE_DONE;
        }
    }

    *status = (solar_os_charger_status_t){
        .enabled = enabled,
        .input_present = input,
        /* /PG is only a test point on this board; there is no evidence for it. */
        .power_good = false,
        .state = state,
        .input_current_limit_ma = 0U,
        .charge_current_ma = 0U,
        .charge_voltage_mv = 0U,
        .fault = fault_reported ? BQ25616_FAULT_STAT_BLINK : 0U,
    };
    return ESP_OK;
}

static esp_err_t set_input_current_limit(void *ctx, uint16_t current_ma)
{
    (void)ctx;
    (void)current_ma;
    return ESP_ERR_NOT_SUPPORTED;
}

static esp_err_t set_charge_current(void *ctx, uint16_t current_ma)
{
    (void)ctx;
    (void)current_ma;
    return ESP_ERR_NOT_SUPPORTED;
}

static esp_err_t set_charge_voltage(void *ctx, uint16_t voltage_mv)
{
    (void)ctx;
    (void)voltage_mv;
    return ESP_ERR_NOT_SUPPORTED;
}

static const solar_os_charger_ops_t charger_ops = {
    .read_status = read_status,
    .set_enabled = set_enabled,
    .set_input_current_limit = set_input_current_limit,
    .set_charge_current = set_charge_current,
    .set_charge_voltage = set_charge_voltage,
};

static esp_err_t parse_bindings(const solar_os_expansion_binding_t *bindings,
                                size_t binding_count,
                                bq25616_bindings_t *parsed)
{
    if (bindings == NULL || parsed == NULL) return ESP_ERR_INVALID_ARG;
    memset(parsed, 0, sizeof(*parsed));
    parsed->stat_pin = -1;
    for (size_t i = 0; i < binding_count; i++) {
        const solar_os_expansion_binding_t *binding = &bindings[i];
        if (binding->kind == SOLAR_OS_EXPANSION_BINDING_GPIO &&
                   strcmp(binding->role, "pin") == 0 && !parsed->have_pin) {
            if (!GPIO_IS_VALID_OUTPUT_GPIO(binding->value)) {
                return ESP_ERR_INVALID_ARG;
            }
            parsed->enable_pin = binding->value;
            parsed->have_pin = true;
        } else if (binding->kind == SOLAR_OS_EXPANSION_BINDING_GPIO &&
                   strcmp(binding->role, "stat") == 0 && parsed->stat_pin < 0) {
            if (!GPIO_IS_VALID_GPIO(binding->value)) {
                return ESP_ERR_INVALID_ARG;
            }
            parsed->stat_pin = binding->value;
        } else if (binding->kind == SOLAR_OS_EXPANSION_BINDING_PARAMETER &&
                   strcmp(binding->role, "active") == 0 && !parsed->have_level) {
            if (binding->value < 0 || binding->value > 1) {
                return ESP_ERR_INVALID_ARG;
            }
            parsed->enable_level = binding->value;
            parsed->have_level = true;
        } else {
            return ESP_ERR_INVALID_ARG;
        }
    }
    return parsed->have_pin && parsed->have_level ? ESP_OK : ESP_ERR_INVALID_ARG;
}

static esp_err_t configure_stat_pin(int pin)
{
    if (pin < 0) return ESP_OK;
    /* The board fits no external STAT pull-up, so the internal one defines the
     * released level. STAT is slow (a 1 Hz blink at worst), so 45 kOhm is ample. */
    const gpio_config_t config = {
        .pin_bit_mask = 1ULL << pin,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    return gpio_config(&config);
}

esp_err_t solar_os_bq25616_attach(
    const char *name,
    const solar_os_expansion_binding_t *bindings,
    size_t binding_count)
{
    if (name == NULL || name[0] == '\0') return ESP_ERR_INVALID_ARG;
    bq25616_device_t *device = NULL;
    for (size_t i = 0; i < BQ25616_DEVICE_MAX; i++) {
        if (devices[i].active && strcmp(devices[i].name, name) == 0)
            return ESP_ERR_INVALID_STATE;
        if (!devices[i].active && device == NULL) device = &devices[i];
    }
    if (device == NULL) return ESP_ERR_NO_MEM;

    bq25616_bindings_t parsed;
    ESP_RETURN_ON_ERROR(parse_bindings(bindings, binding_count, &parsed),
                        TAG, "invalid bindings");

    memset(device, 0, sizeof(*device));
    device->enable_pin = parsed.enable_pin;
    device->enable_level = parsed.enable_level;
    device->stat_pin = parsed.stat_pin;
    strlcpy(device->name, name, sizeof(device->name));
    device->mutex = xSemaphoreCreateMutexStatic(&device->mutex_storage);
    if (device->mutex == NULL) {
        memset(device, 0, sizeof(*device));
        return ESP_ERR_NO_MEM;
    }

    /* Load the latch before enabling the driver so attachment never glitches the
     * charger off; the board's pull-down already holds CE at the enable level. */
    esp_err_t ret = gpio_set_level((gpio_num_t)device->enable_pin,
                                   device->enable_level);
    if (ret == ESP_OK) {
        ret = gpio_set_direction((gpio_num_t)device->enable_pin,
                                 GPIO_MODE_OUTPUT);
    }
    if (ret == ESP_OK) ret = configure_stat_pin(device->stat_pin);
    if (ret != ESP_OK) {
        memset(device, 0, sizeof(*device));
        return ret;
    }
    device->enabled = true;

    const solar_os_charger_registration_t registration = {
        .name = name,
        .driver = "bq25616",
        .input_current_limit_ma = fixed_range,
        .charge_current_ma = fixed_range,
        .charge_voltage_mv = fixed_range,
        .ops = &charger_ops,
        .ctx = device,
    };
    ret = solar_os_charger_register(&registration);
    if (ret != ESP_OK) {
        memset(device, 0, sizeof(*device));
        return ret;
    }
    device->active = true;
    ESP_LOGI(TAG, "%s attached: CE GPIO%d level %d, STAT %s",
             name, device->enable_pin, device->enable_level,
             device->stat_pin >= 0 ? "present" : "absent");
    return ESP_OK;
}

esp_err_t solar_os_bq25616_detach(const char *name)
{
    if (name == NULL) return ESP_ERR_INVALID_ARG;
    for (size_t i = 0; i < BQ25616_DEVICE_MAX; i++) {
        bq25616_device_t *device = &devices[i];
        if (!device->active || strcmp(device->name, name) != 0) continue;
        const esp_err_t charger_error =
            solar_os_charger_unregister_owned(name, device);
        if (charger_error != ESP_OK && charger_error != ESP_ERR_NOT_FOUND) {
            return charger_error;
        }
        /* Leave CE where the last request put it: detaching the driver must not
         * silently change whether the pack is charging. The mutex lives in
         * static storage, so it is reused by the next attachment instead of
         * being deleted. */
        memset(device, 0, sizeof(*device));
        return ESP_OK;
    }
    return ESP_ERR_NOT_FOUND;
}
