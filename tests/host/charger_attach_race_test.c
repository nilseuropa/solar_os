/* Attachments that overlap must not share a device slot. The first attach is
 * paused after it picked a slot while a second task attaches another charger,
 * on a second bus because the chips have a fixed address. */
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "solar_os_bq25896.h"
#include "solar_os_buses.h"
#include "solar_os_charger.h"
#include "solar_os_power.h"
#include "solar_os_sy6970.h"

#define CHARGE_ENABLE_REG 0x03U

typedef esp_err_t (*attach_fn_t)(const char *name,
                                 const solar_os_expansion_binding_t *bindings,
                                 size_t binding_count);

static _Atomic uint8_t registers[2][0x15];
static atomic_uint writes[2];
static atomic_bool pause_next;
static atomic_bool second_done;
static attach_fn_t attach_driver;
static uint8_t chip_address;
static const char *second_name;
static esp_err_t second_result;
static pthread_t second;

static size_t bus_index(const char *name)
{
    assert(strcmp(name, "i2c0") == 0 || strcmp(name, "i2c1") == 0);
    return (size_t)(name[3] - '0');
}

static esp_err_t attach(const char *name, const char *bus)
{
    solar_os_expansion_binding_t bindings[] = {
        {.kind = SOLAR_OS_EXPANSION_BINDING_I2C_BUS},
        {.kind = SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS, .value = chip_address},
    };
    strlcpy(bindings[0].target, bus, sizeof(bindings[0].target));
    return attach_driver(name, bindings, 2U);
}

static void *attach_second(void *arg)
{
    (void)arg;
    second_result = attach(second_name, "i2c1");
    atomic_store(&second_done, true);
    return NULL;
}

/* Called while the bindings are parsed, between the choice of a slot and the
 * moment it is marked as taken. */
bool solar_os_expansion_find_i2c_bus(const char *name,
                                     solar_os_expansion_i2c_bus_t *bus,
                                     size_t *index)
{
    (void)name;
    (void)bus;
    (void)index;
    if (atomic_exchange(&pause_next, false)) {
        assert(pthread_create(&second, NULL, attach_second, NULL) == 0);
        /* Long enough for an unserialised attach to finish; a serialised one
         * stays blocked until this attach returns. */
        for (int i = 0; i < 200 && !atomic_load(&second_done); i++) usleep(1000);
    }
    return true;
}

esp_err_t solar_os_bus_i2c_probe(const char *name, uint8_t address)
{
    (void)bus_index(name);
    return address == chip_address ? ESP_OK : ESP_ERR_NOT_FOUND;
}

esp_err_t solar_os_bus_i2c_read_reg(const char *name, uint8_t address,
                                    uint8_t reg, uint8_t *data, size_t len)
{
    assert(address == chip_address && reg < 0x15U && len == 1U);
    *data = atomic_load(&registers[bus_index(name)][reg]);
    return ESP_OK;
}

esp_err_t solar_os_bus_i2c_write_reg(const char *name, uint8_t address,
                                     uint8_t reg, const uint8_t *data, size_t len)
{
    assert(address == chip_address && reg < 0x15U && len == 1U);
    const size_t bus = bus_index(name);
    atomic_store(&registers[bus][reg], *data);
    if (reg == CHARGE_ENABLE_REG) atomic_fetch_add(&writes[bus], 1U);
    return ESP_OK;
}

esp_err_t solar_os_power_register_off_provider(const char *name,
                                               solar_os_power_off_fn_t off,
                                               void *user)
{
    (void)name;
    (void)off;
    (void)user;
    return ESP_OK;
}

esp_err_t solar_os_power_unregister_off_provider(void *user)
{
    (void)user;
    return ESP_OK;
}

static esp_err_t attach_overlapping(const char *other)
{
    second_name = other;
    atomic_store(&second_done, false);
    atomic_store(&pause_next, true);
    const esp_err_t first_result = attach("charger0", "i2c0");
    assert(pthread_join(second, NULL) == 0);
    return first_result;
}

static void expect_enable_reaches(const char *name, size_t bus)
{
    const unsigned before[2] = {atomic_load(&writes[0]), atomic_load(&writes[1])};
    assert(solar_os_charger_set_enabled(name, false) == ESP_OK);
    assert(atomic_load(&writes[bus]) > before[bus]);
    assert(atomic_load(&writes[1U - bus]) == before[1U - bus]);
}

static void test_charger(attach_fn_t driver, esp_err_t (*detach)(const char *name),
                         uint8_t address, uint8_t identity)
{
    attach_driver = driver;
    chip_address = address;
    for (size_t bus = 0; bus < 2U; bus++) {
        for (size_t reg = 0; reg < 0x15U; reg++) atomic_store(&registers[bus][reg], 0U);
        atomic_store(&registers[bus][0x14], identity);
    }

    /* Two chargers: each name must drive the chip on its own bus. */
    assert(attach_overlapping("charger1") == ESP_OK);
    assert(second_result == ESP_OK);
    assert(solar_os_charger_count() == 2U);
    expect_enable_reaches("charger0", 0U);
    expect_enable_reaches("charger1", 1U);
    assert(detach("charger0") == ESP_OK);
    assert(detach("charger1") == ESP_OK);
    assert(solar_os_charger_count() == 0U);

    /* The same name twice: one wins, and the loser leaves it usable. */
    const esp_err_t first_result = attach_overlapping("charger0");
    assert((first_result == ESP_OK) != (second_result == ESP_OK));
    assert(solar_os_charger_count() == 1U);
    assert(solar_os_charger_set_enabled("charger0", false) == ESP_OK);
    assert(detach("charger0") == ESP_OK);
    assert(solar_os_charger_count() == 0U);
}

int main(void)
{
    test_charger(solar_os_bq25896_attach, solar_os_bq25896_detach, 0x6BU, 0x02U);
    test_charger(solar_os_sy6970_attach, solar_os_sy6970_detach, 0x6AU, 0x08U);
    puts("charger overlapping attach tests: ok");
    return 0;
}
