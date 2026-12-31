/* A charger registered while the battery service looks for the only one must
 * not be asked in its place. The service releases its lock between steps, so
 * this test registers the other charger at the first release. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "freertos/semphr.h"

static void lock_released(void);
static int give_and_notify(SemaphoreHandle_t semaphore)
{
    const int result = xSemaphoreGive(semaphore);
    lock_released();
    return result;
}

#define xSemaphoreGive give_and_notify
#include "solar_os_charger.c"
#undef xSemaphoreGive

static bool register_on_release;
static unsigned intruder_queries;

static esp_err_t read_status(void *ctx, solar_os_charger_status_t *status)
{
    (void)ctx;
    (void)status;
    return ESP_ERR_NOT_SUPPORTED;
}

static esp_err_t set_enabled(void *ctx, bool enabled)
{
    (void)ctx;
    (void)enabled;
    return ESP_ERR_NOT_SUPPORTED;
}

static esp_err_t set_value(void *ctx, uint16_t value)
{
    (void)ctx;
    (void)value;
    return ESP_ERR_NOT_SUPPORTED;
}

static esp_err_t read_input(void *ctx, bool *present)
{
    if (strcmp(ctx, "intruder") == 0) intruder_queries++;
    *present = strcmp(ctx, "sole") == 0;
    return ESP_OK;
}

static esp_err_t register_charger(char *name)
{
    static const solar_os_charger_ops_t ops = {
        .read_status = read_status,
        .set_enabled = set_enabled,
        .set_input_current_limit = set_value,
        .set_charge_current = set_value,
        .set_charge_voltage = set_value,
        .read_input_present = read_input,
    };
    return solar_os_charger_register(&(solar_os_charger_registration_t) {
        .name = name,
        .driver = "fake",
        .input_current_limit_ma = {0U, 0U, 1U},
        .charge_current_ma = {0U, 0U, 1U},
        .charge_voltage_mv = {0U, 0U, 1U},
        .ops = &ops,
        .ctx = name,
    });
}

static void lock_released(void)
{
    if (!register_on_release) return;
    register_on_release = false;
    assert(register_charger("intruder") == ESP_OK);
}

int main(void)
{
    /* Leave the first slot free, so the intruder becomes entry 0. */
    assert(register_charger("first") == ESP_OK);
    assert(register_charger("sole") == ESP_OK);
    assert(solar_os_charger_unregister("first") == ESP_OK);

    bool present = false;
    register_on_release = true;
    assert(solar_os_charger_read_sole_input_present(&present) == ESP_OK);
    assert(!register_on_release && present && intruder_queries == 0U);
    solar_os_charger_info_t info;
    assert(solar_os_charger_get(0U, &info) && strcmp(info.name, "intruder") == 0);

    /* Now there are two, and none is asked. The reference was returned. */
    assert(solar_os_charger_read_sole_input_present(&present) == ESP_ERR_INVALID_STATE);
    assert(intruder_queries == 0U);
    assert(solar_os_charger_unregister("sole") == ESP_OK);
    assert(solar_os_charger_unregister("intruder") == ESP_OK);
    puts("charger sole input tests: ok");
    return 0;
}
