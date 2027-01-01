#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "driver/gpio.h"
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
static int configured_pins[16];
static unsigned configured_count;
static unsigned power_configs;
static int power_pull_up;

static fake_registration_t registrations[FAKE_REGISTRATION_MAX];
static solar_os_charger_registration_t registration;
static unsigned registration_calls;
static unsigned unregister_calls;
static esp_err_t registration_error;

static int power_level;
static bool stuck;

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

esp_err_t gpio_set_level(gpio_num_t pin, uint32_t level)
{
    assert(pin >= 0 && pin < 64);
    level_writes++;
    if (level_error != ESP_OK) return level_error;
    if (!stuck) levels[pin] = (int)level;
    return ESP_OK;
}

esp_err_t gpio_set_direction(gpio_num_t pin, gpio_mode_t mode)
{
    assert(pin >= 0 && pin < 64);
    assert(mode == GPIO_MODE_INPUT_OUTPUT);
    assert(configured_count < sizeof(configured_pins) / sizeof(configured_pins[0]));
    configured_pins[configured_count++] = pin;
    return direction_error;
}

/* CE must never be held: shutdown arms the deep-sleep hold for the power latch,
 * and a held CE would keep a disabled charger off while the board is off. */
esp_err_t gpio_hold_en(gpio_num_t pin)
{
    (void)pin;
    assert(false);
    return ESP_FAIL;
}

esp_err_t gpio_config(const gpio_config_t *config)
{
    assert(config != NULL && config->mode == GPIO_MODE_INPUT);
    assert(config->intr_type == GPIO_INTR_DISABLE);
    assert(config->pin_bit_mask == (1ULL << 9));
    power_configs++;
    power_pull_up = config->pull_up_en;
    return ESP_OK;
}

int gpio_get_level(gpio_num_t pin)
{
    if (pin == 9) return power_level;
    assert(pin >= 0 && pin < 64);
    return levels[pin];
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
    return registration.ops->set_enabled(registrations[registered(name)].ctx,
                                         enabled);
}

static solar_os_charger_status_t read_status(const char *name)
{
    solar_os_charger_status_t status;
    assert(registration.ops->read_status(registrations[registered(name)].ctx,
                                         &status) == ESP_OK);
    return status;
}

static solar_os_expansion_binding_t pin_binding(int pin)
{
    return (solar_os_expansion_binding_t){
        .kind = SOLAR_OS_EXPANSION_BINDING_GPIO, .role = "pin", .value = pin};
}

static solar_os_expansion_binding_t role_binding(const char *role, int pin)
{
    solar_os_expansion_binding_t binding = {
        .kind = SOLAR_OS_EXPANSION_BINDING_GPIO, .value = pin};
    strlcpy(binding.role, role, sizeof(binding.role));
    return binding;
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
    configured_count = 0;
    power_configs = 0;
    power_pull_up = -1;
    memset(registrations, 0, sizeof(registrations));
    registration_calls = 0;
    unregister_calls = 0;
    registration_error = ESP_OK;
    power_level = 1;
}

int main(void)
{
    reset();
    solar_os_expansion_binding_t bindings[] = {
        pin_binding(39), role_binding("power_detect", 9), active_binding(0)};

    /* Malformed bindings never claim a slot or touch a pin. */
    assert(solar_os_bq25616_attach(NULL, bindings, 3) == ESP_ERR_INVALID_ARG);
    assert(solar_os_bq25616_attach("", bindings, 3) == ESP_ERR_INVALID_ARG);
    assert(solar_os_bq25616_attach("charger0", NULL, 0) == ESP_ERR_INVALID_ARG);
    assert(solar_os_bq25616_attach("charger0", bindings, 1) ==
           ESP_ERR_INVALID_ARG);
    solar_os_expansion_binding_t bad_active[] = {
        pin_binding(39), active_binding(2)};
    assert(solar_os_bq25616_attach("charger0", bad_active, 2) ==
           ESP_ERR_INVALID_ARG);
    solar_os_expansion_binding_t bad_pin[] = {
        pin_binding(-1), role_binding("power_detect", 9), active_binding(0)};
    assert(solar_os_bq25616_attach("charger0", bad_pin, 3) ==
           ESP_ERR_INVALID_ARG);
    solar_os_expansion_binding_t unknown[] = {
        pin_binding(39), active_binding(0),
        {.kind = SOLAR_OS_EXPANSION_BINDING_ADC, .role = "power_detect",
         .value = 9}};
    assert(solar_os_bq25616_attach("charger0", unknown, 3) ==
           ESP_ERR_INVALID_ARG);
    assert(level_writes == 0 && configured_count == 0 && power_configs == 0);
    assert(registration_calls == 0);

    /* Failures while claiming the pins or the registration leave no device. */
    level_error = ESP_FAIL;
    assert(solar_os_bq25616_attach("charger0", bindings, 3) == ESP_FAIL);
    assert(registration_calls == 0 && configured_count == 0);
    level_error = ESP_OK;
    registration_error = ESP_ERR_INVALID_STATE;
    assert(solar_os_bq25616_attach("charger0", bindings, 3) ==
           ESP_ERR_INVALID_STATE);
    assert(registration_calls == 0);
    registration_error = ESP_OK;

    /* Attachment keeps charging enabled and terminates both inputs. */
    const unsigned configured_before = configured_count;
    const unsigned power_before = power_configs;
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
    assert(power_configs == power_before + 1 &&
           power_pull_up == GPIO_PULLUP_DISABLE);

    /* Hardware-defined limits are rejected by every setter. */
    void *ctx = registrations[registered("charger0")].ctx;
    assert(registration.ops->set_charge_current(ctx, 100U) ==
           ESP_ERR_NOT_SUPPORTED);
    assert(registration.ops->set_charge_voltage(ctx, 4200U) ==
           ESP_ERR_NOT_SUPPORTED);
    assert(registration.ops->set_input_current_limit(ctx, 500U) ==
           ESP_ERR_NOT_SUPPORTED);

    /* USB present with charging enabled: input is provable, the phase is not. */
    power_level = 1;
    solar_os_charger_status_t status = read_status("charger0");
    assert(status.enabled && status.input_present);
    assert(status.state == SOLAR_OS_CHARGER_STATE_UNKNOWN);
    /* /PG is not routed: an input must not be reported as a good one. */
    assert(status.telemetry_unavailable && !status.power_good);

    /* USB absent: not charging is provable from the input line alone. */
    power_level = 0;
    status = read_status("charger0");
    assert(!status.input_present && status.telemetry_unavailable);
    assert(status.state == SOLAR_OS_CHARGER_STATE_NOT_CHARGING);

    /* The input query follows the same line without building a full status. */
    bool present = true;
    assert(registration.ops->read_input_present(ctx, &present) == ESP_OK && !present);
    power_level = 1;
    assert(registration.ops->read_input_present(ctx, &present) == ESP_OK && present);

    /* USB present with charging disabled: the request wins. */
    power_level = 1;
    assert(set_enabled("charger0", false) == ESP_OK);
    assert(levels[39] == 1);
    status = read_status("charger0");
    assert(!status.enabled && status.input_present);
    assert(status.state == SOLAR_OS_CHARGER_STATE_NOT_CHARGING);

    /* Re-enabling restores the enable level. */
    assert(set_enabled("charger0", true) == ESP_OK);
    assert(levels[39] == 0);

    /* A pad that does not follow is an error, not a silent success. */
    stuck = true;
    assert(set_enabled("charger0", false) == ESP_ERR_INVALID_STATE);
    stuck = false;
    assert(read_status("charger0").enabled);

    /* A pad that changed under the driver resynchronises the cached state. */
    levels[39] = 1; /* charging disabled behind the driver's back */
    status = read_status("charger0");
    assert(!status.enabled);
    assert(status.state == SOLAR_OS_CHARGER_STATE_NOT_CHARGING);
    assert(set_enabled("charger0", true) == ESP_OK);
    assert(levels[39] == 0);

    /* A duplicated name is refused. */
    assert(solar_os_bq25616_attach("charger0", bindings, 3) ==
           ESP_ERR_INVALID_STATE);

    /* The power line is required: without it absence cannot be proven. */
    solar_os_expansion_binding_t no_power[] = {pin_binding(41), active_binding(1)};
    assert(solar_os_bq25616_attach("charger1", no_power, 2) == ESP_ERR_INVALID_ARG);

    /* active = 1: high enables charging. */
    solar_os_expansion_binding_t high[] = {
        pin_binding(41), role_binding("power_detect", 9), active_binding(1)};
    assert(solar_os_bq25616_attach("charger1", high, 3) == ESP_OK);
    assert(levels[41] == 1);
    assert(set_enabled("charger1", false) == ESP_OK);
    assert(levels[41] == 0);

    /* Both slots are taken. */
    solar_os_expansion_binding_t third[] = {
        pin_binding(42), role_binding("power_detect", 9), active_binding(0)};
    assert(solar_os_bq25616_attach("charger2", third, 3) == ESP_ERR_NO_MEM);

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
