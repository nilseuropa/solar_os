#include "solar_os_bq25616.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "solar_os_charger.h"

/* TI BQ25616 charger, SLUSC89.
 *
 * CE (EN_BAT_CHGn) is active low and the board pulls it down with 100 kOhm, so
 * an undriven pin charges: the hardware default is charging enabled.
 *
 * PWR_IN_VOLT is a 5.1 kOhm/5.1 kOhm divider from VIN_5V on GPIO9: it reads
 * HIGH only well above VBAT, which is what makes an absent input provable. The
 * /PG output is not routed, so power-good cannot be measured.
 *
 * STAT is not sampled. It is an open-drain output that is LOW during a charge
 * cycle, HIGH when charging completed or the charger is in SLEEP mode, and
 * blinks at 1 Hz on a charge suspend; the board fits neither the 10 kOhm
 * pull-up the datasheet asks for nor any fault register. On-demand reads cannot
 * separate those cases, and the charger service has no field for "cycle running
 * but phase unknown", so the line stays unclaimed and the driver reports only
 * the states it can prove.
 *
 * CE is held with the pad hold function: the digital GPIO domain powers down in
 * light sleep, so an unheld output would float and the board's 100 kOhm
 * pull-down would silently re-enable a charger the user disabled. The hold is
 * released before every write because a held pad ignores level changes, and the
 * pad keeps its input path so the cached state can be checked against the pin.
 *
 * Nothing here depends on the fuel gauge, so input presence survives an I2C
 * fault on the battery bus. Without a power binding the driver cannot prove
 * absence either: it clears input_present and leaves the state UNKNOWN. */

#define BQ25616_DEVICE_MAX 2U

typedef struct {
    bool active;
    char name[SOLAR_OS_EXPANSION_DEVICE_NAME_MAX];
    int enable_pin;
    int enable_level;
    int power_pin;
    bool enabled;
    SemaphoreHandle_t mutex;
    StaticSemaphore_t mutex_storage;
} bq25616_device_t;

typedef struct {
    int enable_pin;
    int enable_level;
    int power_pin;
    bool have_pin;
    bool have_level;
} bq25616_bindings_t;

static const char *TAG = "bq25616";
static EXT_RAM_BSS_ATTR bq25616_device_t devices[BQ25616_DEVICE_MAX];

/* Charge current and voltage follow the board's ISET and VSET networks, so the
 * charger service advertises zero-width ranges: the setters below reject every
 * value and `charger status` reports no current or voltage limits. */
static const solar_os_charger_range_t fixed_range = {0U, 0U, 1U};

/* A held pad ignores level changes, so every write releases the hold first and
 * re-arms it afterwards. The readback catches a pad that did not follow, which
 * keeps the cached state honest instead of trusting the write. */
static esp_err_t drive_enable(bq25616_device_t *device, bool enabled)
{
    const int level = enabled ? device->enable_level : !device->enable_level;
    esp_err_t err = gpio_hold_dis((gpio_num_t)device->enable_pin);
    if (err == ESP_OK) {
        err = gpio_set_level((gpio_num_t)device->enable_pin, level);
    }
    if (err == ESP_OK) {
        err = gpio_hold_en((gpio_num_t)device->enable_pin);
    }
    if (err == ESP_OK &&
        (gpio_get_level((gpio_num_t)device->enable_pin) != 0) != (level != 0)) {
        err = ESP_ERR_INVALID_STATE;
    }
    return err;
}

static esp_err_t set_enabled(void *ctx, bool enabled)
{
    bq25616_device_t *device = ctx;
    if (device == NULL || !device->active) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(device->mutex, portMAX_DELAY);
    esp_err_t ret = ESP_ERR_INVALID_STATE;
    if (device->active) {
        ret = drive_enable(device, enabled);
        if (ret == ESP_OK) device->enabled = enabled;
    }
    xSemaphoreGive(device->mutex);
    return ret;
}

static esp_err_t read_status(void *ctx, solar_os_charger_status_t *status)
{
    bq25616_device_t *device = ctx;
    if (device == NULL || status == NULL) return ESP_ERR_INVALID_STATE;

    xSemaphoreTake(device->mutex, portMAX_DELAY);
    const bool active = device->active;
    bool enabled = device->enabled;
    const int power_pin = device->power_pin;
    const int enable_pin = device->enable_pin;
    const int enable_level = device->enable_level;
    xSemaphoreGive(device->mutex);
    if (!active) return ESP_ERR_INVALID_STATE;

    /* The pin is the truth: a pad that did not keep its level (or was changed
     * while the hold was released) resynchronises the cached state instead of
     * reporting a stale request. */
    const bool physical = (gpio_get_level((gpio_num_t)enable_pin) != 0) ==
        (enable_level != 0);
    if (physical != enabled) {
        xSemaphoreTake(device->mutex, portMAX_DELAY);
        if (device->active) device->enabled = physical;
        xSemaphoreGive(device->mutex);
        enabled = physical;
        ESP_LOGW(TAG, "charge enable state resynchronised from GPIO%d", enable_pin);
    }

    const bool input_known = power_pin >= 0;
    const bool input = input_known &&
        gpio_get_level((gpio_num_t)power_pin) != 0;

    solar_os_charger_state_t state = SOLAR_OS_CHARGER_STATE_UNKNOWN;
    if (!enabled) {
        /* Charging is off by request, whatever the input does. */
        state = SOLAR_OS_CHARGER_STATE_NOT_CHARGING;
    } else if (input_known && !input) {
        state = SOLAR_OS_CHARGER_STATE_NOT_CHARGING;
    }

    *status = (solar_os_charger_status_t){
        .enabled = enabled,
        .input_present = input,
        /* /PG is a test point only. Mirroring input presence keeps the field
         * from reading as a confirmed power-good failure. */
        .power_good = input,
        .state = state,
        .input_current_limit_ma = 0U,
        .charge_current_ma = 0U,
        .charge_voltage_mv = 0U,
        /* No fault register is routed and a 1 Hz STAT blink cannot be resolved
         * by on-demand reads, so no fault is claimed either way. */
        .fault = 0U,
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
    parsed->power_pin = -1;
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
                   strcmp(binding->role, "power_detect") == 0 &&
                   parsed->power_pin < 0) {
            if (!GPIO_IS_VALID_GPIO(binding->value)) {
                return ESP_ERR_INVALID_ARG;
            }
            parsed->power_pin = binding->value;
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

static esp_err_t configure_input_pin(int pin)
{
    if (pin < 0) return ESP_OK;
    /* PWR_IN_VOLT comes from a resistor divider and needs no pull. */
    const gpio_config_t config = {
        .pin_bit_mask = 1ULL << pin,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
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
    device->power_pin = parsed.power_pin;
    strlcpy(device->name, name, sizeof(device->name));
    device->mutex = xSemaphoreCreateMutexStatic(&device->mutex_storage);
    if (device->mutex == NULL) {
        memset(device, 0, sizeof(*device));
        return ESP_ERR_NO_MEM;
    }

    /* Load the latch before enabling the driver so attachment never glitches the
     * charger off; the board's pull-down already holds CE at the enable level.
     * INPUT_OUTPUT keeps the pad readable for the state check, and the hold keeps
     * the level across light sleep. */
    esp_err_t ret = gpio_hold_dis((gpio_num_t)device->enable_pin);
    if (ret == ESP_OK) {
        ret = gpio_set_level((gpio_num_t)device->enable_pin,
                             device->enable_level);
    }
    if (ret == ESP_OK) {
        ret = gpio_set_direction((gpio_num_t)device->enable_pin,
                                 GPIO_MODE_INPUT_OUTPUT);
    }
    if (ret == ESP_OK) {
        ret = gpio_hold_en((gpio_num_t)device->enable_pin);
    }
    if (ret == ESP_OK) {
        ret = configure_input_pin(device->power_pin);
    }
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
    ESP_LOGI(TAG, "%s attached: CE GPIO%d level %d, power %s",
             name, device->enable_pin, device->enable_level,
             device->power_pin >= 0 ? "present" : "absent");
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
        /* Leave CE where the last request put it, but hand the pad back so a
         * detached driver does not keep a locked pin. From then on the board's
         * pull-down holds the charger enabled. The mutex lives in static
         * storage, so it is reused by the next attachment. */
        (void)gpio_hold_dis((gpio_num_t)device->enable_pin);
        memset(device, 0, sizeof(*device));
        return ESP_OK;
    }
    return ESP_ERR_NOT_FOUND;
}
