#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_timer.h"
#include "solar_os_battery.h"
#include "solar_os_bq25616.h"
#include "solar_os_charger.h"

#define FAKE_REGISTRATION_MAX 4U

typedef struct {
    bool active;
    char name[SOLAR_OS_CHARGER_NAME_MAX];
    void *ctx;
} fake_registration_t;

static int levels[64];
static unsigned level_writes;
static esp_err_t level_error;
static esp_err_t direction_error;
static esp_err_t stat_config_error;
static int configured_pins[32];
static unsigned configured_count;
static unsigned stat_configs;
static int stat_pull_up;

static fake_registration_t registrations[FAKE_REGISTRATION_MAX];
static solar_os_charger_registration_t registration;
static unsigned registration_calls;
static unsigned unregister_calls;
static esp_err_t registration_error;

static solar_os_battery_status_t battery_status;
static esp_err_t battery_error;

static int64_t now_us;
static int stat_level;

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

int64_t esp_timer_get_time(void)
{
    return now_us;
}

esp_err_t gpio_set_level(gpio_num_t pin, uint32_t level)
{
    assert(pin >= 0 && pin < 64);
    level_writes++;
    if (level_error != ESP_OK) return level_error;
    levels[pin] = (int)level;
    return ESP_OK;
}

esp_err_t gpio_set_direction(gpio_num_t pin, gpio_mode_t mode)
{
    assert(pin >= 0 && pin < 64);
    assert(mode == GPIO_MODE_OUTPUT);
    assert(configured_count < sizeof(configured_pins) / sizeof(configured_pins[0]));
    configured_pins[configured_count++] = pin;
    return direction_error;
}

esp_err_t gpio_config(const gpio_config_t *config)
{
    assert(config != NULL);
    unsigned pin = 0;
    while (pin < 64U && !(config->pin_bit_mask & (1ULL << pin))) pin++;
    assert(pin < 64U);
    assert(config->mode == GPIO_MODE_INPUT);
    assert(config->intr_type == GPIO_INTR_DISABLE);
    stat_configs++;
    stat_pull_up = config->pull_up_en;
    return stat_config_error;
}

int gpio_get_level(gpio_num_t pin)
{
    assert(pin >= 0 && pin < 64);
    return stat_level;
}

esp_err_t solar_os_charger_register(
    const solar_os_charger_registration_t *value)
{
    assert(value != NULL && value->ops != NULL && value->ctx != NULL);
    if (registration_error != ESP_OK) return registration_error;
    for (size_t i = 0; i < FAKE_REGISTRATION_MAX; i++) {
        assert(!registrations[i].active ||
               strcmp(registrations[i].name, value->name) != 0);
    }
    for (size_t i = 0; i < FAKE_REGISTRATION_MAX; i++) {
        if (registrations[i].active) continue;
        registrations[i] = (fake_registration_t){.active = true,
                                                 .ctx = value->ctx};
        strlcpy(registrations[i].name, value->name, sizeof(registrations[i].name));
        registration = *value;
        registration_calls++;
        return ESP_OK;
    }
    assert(false);
    return ESP_ERR_NO_MEM;
}

esp_err_t solar_os_charger_unregister_owned(const char *name, const void *ctx)
{
    assert(name != NULL && ctx != NULL);
    for (size_t i = 0; i < FAKE_REGISTRATION_MAX; i++) {
        if (!registrations[i].active || strcmp(registrations[i].name, name) != 0) {
            continue;
        }
        assert(registrations[i].ctx == ctx);
        memset(&registrations[i], 0, sizeof(registrations[i]));
        unregister_calls++;
        return ESP_OK;
    }
    return ESP_ERR_NOT_FOUND;
}

esp_err_t solar_os_battery_get_status(solar_os_battery_status_t *status)
{
    if (battery_error != ESP_OK) return battery_error;
    *status = battery_status;
    return ESP_OK;
}

static size_t registered(const char *name)
{
    for (size_t i = 0; i < FAKE_REGISTRATION_MAX; i++) {
        if (registrations[i].active && strcmp(registrations[i].name, name) == 0) {
            return i;
        }
    }
    assert(false);
    return FAKE_REGISTRATION_MAX;
}

static esp_err_t set_enabled(const char *name, bool enabled)
{
    const size_t index = registered(name);
    return registration.ops->set_enabled(registrations[index].ctx, enabled);
}

static solar_os_charger_status_t read_status(const char *name)
{
    const size_t index = registered(name);
    solar_os_charger_status_t status;
    assert(registration.ops->read_status(registrations[index].ctx, &status) ==
           ESP_OK);
    return status;
}

static solar_os_expansion_binding_t pin_binding(int pin)
{
    return (solar_os_expansion_binding_t){
        .kind = SOLAR_OS_EXPANSION_BINDING_GPIO, .role = "pin", .value = pin};
}

static solar_os_expansion_binding_t stat_binding(int pin)
{
    return (solar_os_expansion_binding_t){
        .kind = SOLAR_OS_EXPANSION_BINDING_GPIO, .role = "stat", .value = pin};
}

static solar_os_expansion_binding_t active_binding(int level)
{
    return (solar_os_expansion_binding_t){
        .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER, .role = "active",
        .value = level};
}

static void reset(void)
{
    memset(levels, 0, sizeof(levels));
    level_writes = 0;
    level_error = ESP_OK;
    direction_error = ESP_OK;
    stat_config_error = ESP_OK;
    configured_count = 0;
    stat_configs = 0;
    stat_pull_up = -1;
    memset(registrations, 0, sizeof(registrations));
    registration_calls = 0;
    unregister_calls = 0;
    registration_error = ESP_OK;
    battery_error = ESP_OK;
    now_us = 0;
    stat_level = 1;
    battery_status = (solar_os_battery_status_t){
        .external_power = true,
        .external_power_known = true,
        .charging = true,
        .charging_known = true,
    };
}

int main(void)
{
    reset();
    solar_os_expansion_binding_t bindings[] = {
        pin_binding(39), stat_binding(40), active_binding(0)};

    /* Malformed bindings never claim a slot or touch a pin. */
    assert(solar_os_bq25616_attach(NULL, bindings, 3) == ESP_ERR_INVALID_ARG);
    assert(solar_os_bq25616_attach("", bindings, 3) == ESP_ERR_INVALID_ARG);
    assert(solar_os_bq25616_attach("charger0", NULL, 0) == ESP_ERR_INVALID_ARG);
    assert(solar_os_bq25616_attach("charger0", bindings, 2) ==
           ESP_ERR_INVALID_ARG);
    solar_os_expansion_binding_t bad_active[] = {
        pin_binding(39), stat_binding(40), active_binding(2)};
    assert(solar_os_bq25616_attach("charger0", bad_active, 3) ==
           ESP_ERR_INVALID_ARG);
    solar_os_expansion_binding_t bad_pin[] = {
        pin_binding(-1), stat_binding(40), active_binding(0)};
    assert(solar_os_bq25616_attach("charger0", bad_pin, 3) ==
           ESP_ERR_INVALID_ARG);
    solar_os_expansion_binding_t unknown[] = {
        pin_binding(39), stat_binding(40), active_binding(0),
        {.kind = SOLAR_OS_EXPANSION_BINDING_ADC, .role = "stat", .value = 3}};
    assert(solar_os_bq25616_attach("charger0", unknown, 4) ==
           ESP_ERR_INVALID_ARG);
    assert(level_writes == 0 && configured_count == 0 && stat_configs == 0);
    assert(registration_calls == 0);

    /* A pin that cannot be driven must not register a charger or leak a slot. */
    level_error = ESP_FAIL;
    assert(solar_os_bq25616_attach("charger0", bindings, 3) == ESP_FAIL);
    assert(registration_calls == 0 && configured_count == 0);
    level_error = ESP_OK;

    /* A STAT input that cannot be configured fails attachment cleanly. */
    stat_config_error = ESP_FAIL;
    assert(solar_os_bq25616_attach("charger0", bindings, 3) == ESP_FAIL);
    assert(registration_calls == 0);
    stat_config_error = ESP_OK;

    /* The charger service refusing the registration must not leave a device
     * behind. */
    registration_error = ESP_ERR_INVALID_STATE;
    assert(solar_os_bq25616_attach("charger0", bindings, 3) ==
           ESP_ERR_INVALID_STATE);
    assert(registration_calls == 0);
    registration_error = ESP_OK;

    /* Attachment keeps charging enabled and configures STAT with its pull-up. */
    stat_level = 1;
    const unsigned configured_before = configured_count;
    assert(solar_os_bq25616_attach("charger0", bindings, 3) == ESP_OK);
    assert(registration_calls == 1);
    assert(strcmp(registration.name, "charger0") == 0);
    assert(strcmp(registration.driver, "bq25616") == 0);
    assert(registration.input_current_limit_ma.maximum == 0U);
    assert(registration.input_current_limit_ma.step == 1U);
    assert(registration.charge_current_ma.maximum == 0U);
    assert(registration.charge_voltage_mv.maximum == 0U);
    assert(configured_count == configured_before + 1);
    assert(configured_pins[configured_count - 1] == 39);
    assert(levels[39] == 0); /* active low: low keeps charging enabled */
    assert(stat_configs >= 1 && stat_pull_up == GPIO_PULLUP_ENABLE);

    /* Hardware-defined limits are rejected by every setter. */
    assert(registration.ops->set_charge_current(
               registrations[registered("charger0")].ctx, 100U) ==
           ESP_ERR_NOT_SUPPORTED);
    assert(registration.ops->set_charge_voltage(
               registrations[registered("charger0")].ctx, 4200U) ==
           ESP_ERR_NOT_SUPPORTED);
    assert(registration.ops->set_input_current_limit(
               registrations[registered("charger0")].ctx, 500U) ==
           ESP_ERR_NOT_SUPPORTED);

    /* USB connected, charging enabled, STAT asserted, gauge measuring charge
     * current: an active cycle. */
    stat_level = 0;
    solar_os_charger_status_t status = read_status("charger0");
    assert(status.enabled && status.input_present);
    assert(status.state == SOLAR_OS_CHARGER_STATE_FAST_CHARGE);
    assert(status.fault == 0U);
    assert(status.input_current_limit_ma == 0U);
    assert(status.charge_current_ma == 0U && status.charge_voltage_mv == 0U);

    /* Without a corroborating current reading the phase cannot be claimed. */
    battery_status.charging_known = false;
    assert(read_status("charger0").state == SOLAR_OS_CHARGER_STATE_UNKNOWN);
    battery_status.charging_known = true;

    /* Battery relaxation: no current evidence, STAT still asserted. */
    battery_status.charging = false;
    assert(read_status("charger0").state == SOLAR_OS_CHARGER_STATE_UNKNOWN);

    /* STAT released with certified input means charging completed. */
    stat_level = 1;
    status = read_status("charger0");
    assert(status.state == SOLAR_OS_CHARGER_STATE_DONE);
    assert(status.input_present && status.enabled);

    /* USB connected with charging disabled: the request wins over STAT. */
    stat_level = 0;
    assert(set_enabled("charger0", false) == ESP_OK);
    assert(levels[39] == 1);
    status = read_status("charger0");
    assert(!status.enabled && status.input_present);
    assert(status.state == SOLAR_OS_CHARGER_STATE_NOT_CHARGING);
    assert(status.fault == 0U);

    /* Re-enabling restores the enable level and the driven state. */
    assert(set_enabled("charger0", true) == ESP_OK);
    assert(levels[39] == 0);

    /* USB disconnected: not charging regardless of STAT or current. */
    battery_status.external_power = false;
    stat_level = 0;
    status = read_status("charger0");
    assert(!status.input_present);
    assert(status.state == SOLAR_OS_CHARGER_STATE_NOT_CHARGING);

    /* Unavailable battery telemetry only removes the input evidence; it must not
     * become a definitive "no external power" reading. */
    battery_error = ESP_ERR_TIMEOUT;
    status = read_status("charger0");
    assert(!status.input_present);
    assert(status.state == SOLAR_OS_CHARGER_STATE_UNKNOWN);
    battery_error = ESP_OK;
    battery_status.external_power = true;

    /* A board without a power-detect input is unknown, not "no power". */
    battery_status.external_power_known = false;
    assert(read_status("charger0").state == SOLAR_OS_CHARGER_STATE_UNKNOWN);
    battery_status.external_power_known = true;

    /* STAT fault blink: two edges inside 1.5 s latch a fault and hide the phase;
     * the latch clears once the line stays quiet. */
    assert(solar_os_bq25616_detach("charger0") == ESP_OK);
    reset();
    assert(solar_os_bq25616_attach("charger0", bindings, 3) == ESP_OK);
    stat_level = 1;
    now_us = 0;
    assert(read_status("charger0").fault == 0U);
    stat_level = 0;
    now_us = 300000; /* edge 1 */
    assert(read_status("charger0").fault == 0U);
    stat_level = 1;
    now_us = 600000; /* edge 2 inside the blink window */
    status = read_status("charger0");
    assert(status.fault == 0x01U);
    assert(status.state == SOLAR_OS_CHARGER_STATE_UNKNOWN);
    now_us = 7000000; /* quiet longer than the clear window */
    status = read_status("charger0");
    assert(status.fault == 0U);
    assert(status.state == SOLAR_OS_CHARGER_STATE_DONE);

    /* Disabling charging clears a latched blink immediately. */
    now_us = 7100000;
    stat_level = 0;
    (void)read_status("charger0");
    now_us = 7300000;
    stat_level = 1;
    (void)read_status("charger0");
    now_us = 7500000;
    stat_level = 0;
    assert(read_status("charger0").fault == 0x01U);
    assert(set_enabled("charger0", false) == ESP_OK);
    assert(levels[39] == 1);
    assert(read_status("charger0").fault == 0U);

    /* A second attachment of the same name is refused. */
    assert(solar_os_bq25616_attach("charger0", bindings, 3) ==
           ESP_ERR_INVALID_STATE);

    /* A charger without a STAT binding still reports enable and input state. */
    solar_os_expansion_binding_t no_stat[] = {pin_binding(41), active_binding(1)};
    assert(solar_os_bq25616_attach("charger1", no_stat, 2) == ESP_OK);
    assert(levels[41] == 1); /* active = 1: high enables charging */
    status = read_status("charger1");
    assert(status.enabled && status.input_present);
    assert(status.state == SOLAR_OS_CHARGER_STATE_UNKNOWN);
    assert(status.fault == 0U);
    assert(set_enabled("charger1", false) == ESP_OK);
    assert(levels[41] == 0);
    assert(read_status("charger1").state == SOLAR_OS_CHARGER_STATE_NOT_CHARGING);

    /* Both slots are taken. */
    solar_os_expansion_binding_t third[] = {pin_binding(42), active_binding(0)};
    assert(solar_os_bq25616_attach("charger2", third, 2) == ESP_ERR_NO_MEM);

    /* Detaching unregisters without touching the pin and frees the slot. */
    const int level = levels[39];
    assert(solar_os_bq25616_detach("charger0") == ESP_OK);
    assert(unregister_calls == 1);
    assert(levels[39] == level);
    assert(solar_os_bq25616_detach("charger0") == ESP_ERR_NOT_FOUND);
    assert(solar_os_bq25616_detach(NULL) == ESP_ERR_INVALID_ARG);
    assert(solar_os_bq25616_attach("charger0", bindings, 3) == ESP_OK);
    assert(levels[39] == 0);
    assert(solar_os_bq25616_detach("charger1") == ESP_OK);
    assert(solar_os_bq25616_detach("charger0") == ESP_OK);
    assert(unregister_calls == 3);
    return 0;
}
