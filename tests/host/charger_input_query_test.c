/* The BQ25896 latches faults in REG0C until it is read, and the SY6970 shares
 * its register map. The input query runs on every battery reading, so it must
 * leave REG0C alone on both. */
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "solar_os_bq25896.h"
#include "solar_os_buses.h"
#include "solar_os_charger.h"
#include "solar_os_power.h"
#include "solar_os_sy6970.h"

static uint8_t registers[0x15];
static unsigned reads;
static esp_err_t read_error;

esp_err_t solar_os_bus_i2c_probe(const char *name, uint8_t address)
{
    (void)name;
    (void)address;
    return ESP_OK;
}

esp_err_t solar_os_bus_i2c_read_reg(const char *name, uint8_t address,
                                    uint8_t reg, uint8_t *data, size_t len)
{
    (void)name;
    (void)address;
    assert(reg < sizeof(registers) && len == 1U);
    reads++;
    if (read_error != ESP_OK) return read_error;
    *data = registers[reg];
    if (reg == 0x0CU) registers[reg] = 0U;
    return ESP_OK;
}

esp_err_t solar_os_bus_i2c_write_reg(const char *name, uint8_t address,
                                     uint8_t reg, const uint8_t *data, size_t len)
{
    (void)name;
    (void)address;
    assert(reg < sizeof(registers) && len == 1U);
    registers[reg] = *data;
    return ESP_OK;
}

bool solar_os_expansion_find_i2c_bus(const char *name,
                                     solar_os_expansion_i2c_bus_t *bus,
                                     size_t *index)
{
    (void)name;
    (void)bus;
    (void)index;
    return true;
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

typedef esp_err_t (*attach_fn_t)(const char *name,
                                 const solar_os_expansion_binding_t *bindings,
                                 size_t binding_count);

static void test_charger(attach_fn_t attach,
                         esp_err_t (*detach)(const char *name),
                         uint8_t address,
                         uint8_t identity)
{
    const solar_os_expansion_binding_t bindings[] = {
        {.kind = SOLAR_OS_EXPANSION_BINDING_I2C_BUS, .target = "i2c0"},
        {.kind = SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS, .value = address},
    };
    memset(registers, 0, sizeof(registers));
    registers[0x14] = identity;
    assert(attach("charger0", bindings, 2U) == ESP_OK);

    registers[0x0B] = 2U << 5;
    registers[0x0C] = 0x08U;
    bool present = false;
    reads = 0U;
    for (unsigned i = 1U; i <= 3U; i++) {
        assert(solar_os_charger_read_sole_input_present(&present) == ESP_OK && present);
        assert(reads == i);
    }
    solar_os_charger_status_t status;
    assert(solar_os_charger_read_status("charger0", &status) == ESP_OK);
    assert(status.input_present && status.fault == 0x08U);

    registers[0x0B] = 0U;
    assert(solar_os_charger_read_sole_input_present(&present) == ESP_OK && !present);
    /* OTG output is not an external supply. */
    registers[0x0B] = 7U << 5;
    present = true;
    assert(solar_os_charger_read_sole_input_present(&present) == ESP_OK && !present);
    read_error = ESP_ERR_TIMEOUT;
    assert(solar_os_charger_read_sole_input_present(&present) == ESP_ERR_TIMEOUT);
    read_error = ESP_OK;
    assert(detach("charger0") == ESP_OK);
}

int main(void)
{
    test_charger(solar_os_bq25896_attach, solar_os_bq25896_detach, 0x6BU, 0x02U);
    test_charger(solar_os_sy6970_attach, solar_os_sy6970_detach, 0x6AU, 0x08U);
    puts("charger input query tests: ok");
    return 0;
}
