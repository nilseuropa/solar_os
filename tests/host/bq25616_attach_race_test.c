/* Attachments that overlap must not share a device slot. The first attach is
 * paused inside its GPIO setup while a second task attaches another charger. */
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "driver/gpio.h"
#include "solar_os_bq25616.h"
#include "solar_os_charger.h"

static atomic_int levels[64];
static atomic_bool pause_next;
static atomic_bool second_done;
static const char *second_name;
static int second_pin;
static esp_err_t second_result;
static pthread_t second;

static esp_err_t attach(const char *name, int pin)
{
    const solar_os_expansion_binding_t bindings[] = {
        {.kind = SOLAR_OS_EXPANSION_BINDING_GPIO, .role = "pin", .value = pin},
        {.kind = SOLAR_OS_EXPANSION_BINDING_GPIO, .role = "power_detect", .value = 9},
        {.kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER, .role = "active", .value = 0},
    };
    return solar_os_bq25616_attach(name, bindings, 3);
}

static void *attach_second(void *arg)
{
    (void)arg;
    second_result = attach(second_name, second_pin);
    atomic_store(&second_done, true);
    return NULL;
}

esp_err_t gpio_set_level(gpio_num_t pin, uint32_t level)
{
    if (atomic_exchange(&pause_next, false)) {
        assert(pthread_create(&second, NULL, attach_second, NULL) == 0);
        /* Long enough for an unserialised attach to finish; a serialised one
         * stays blocked until this attach returns. */
        for (int i = 0; i < 200 && !atomic_load(&second_done); i++) usleep(1000);
    }
    atomic_store(&levels[pin], (int)level);
    return ESP_OK;
}

esp_err_t gpio_set_direction(gpio_num_t pin, gpio_mode_t mode)
{
    (void)pin;
    (void)mode;
    return ESP_OK;
}

esp_err_t gpio_config(const gpio_config_t *config)
{
    (void)config;
    return ESP_OK;
}

int gpio_get_level(gpio_num_t pin) { return atomic_load(&levels[pin]); }

static esp_err_t attach_overlapping(const char *other, int other_pin)
{
    second_name = other;
    second_pin = other_pin;
    atomic_store(&second_done, false);
    atomic_store(&pause_next, true);
    const esp_err_t first_result = attach("charger0", 39);
    assert(pthread_join(second, NULL) == 0);
    return first_result;
}

int main(void)
{
    /* Two chargers: each name must drive its own enable pin. */
    assert(attach_overlapping("charger1", 41) == ESP_OK);
    assert(second_result == ESP_OK);
    assert(solar_os_charger_count() == 2U);
    assert(solar_os_charger_set_enabled("charger0", false) == ESP_OK);
    assert(atomic_load(&levels[39]) == 1 && atomic_load(&levels[41]) == 0);
    assert(solar_os_charger_set_enabled("charger1", false) == ESP_OK);
    assert(solar_os_charger_set_enabled("charger0", true) == ESP_OK);
    assert(atomic_load(&levels[39]) == 0 && atomic_load(&levels[41]) == 1);
    assert(solar_os_bq25616_detach("charger0") == ESP_OK);
    assert(solar_os_bq25616_detach("charger1") == ESP_OK);
    assert(solar_os_charger_count() == 0U);

    /* The same name twice: one wins, and the loser leaves it usable. */
    const esp_err_t first_result = attach_overlapping("charger0", 41);
    assert((first_result == ESP_OK) != (second_result == ESP_OK));
    assert(solar_os_charger_count() == 1U);
    assert(solar_os_charger_set_enabled("charger0", false) == ESP_OK);
    assert(solar_os_bq25616_detach("charger0") == ESP_OK);
    puts("bq25616 overlapping attach tests: ok");
    return 0;
}
