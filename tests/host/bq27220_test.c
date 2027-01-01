#include <assert.h>
#include <stdint.h>
#include <string.h>

#include "solar_os_battery.h"
#include "solar_os_bq27220.h"
#include "solar_os_buses.h"

static solar_os_battery_provider_t provider;
static uint16_t soc;
static int16_t current_raw;
static int failing_reg = -1;

size_t strlcpy(char *dst, const char *src, size_t size) {
    size_t len = strlen(src);
    if (size) { size_t n = len < size - 1 ? len : size - 1; memcpy(dst, src, n); dst[n] = 0; }
    return len;
}
bool solar_os_expansion_find_i2c_bus(const char *name, solar_os_expansion_i2c_bus_t *bus, size_t *index) {
    (void)bus; (void)index; return !strcmp(name, "i2c0");
}
esp_err_t solar_os_bus_i2c_probe(const char *bus, uint8_t address) {
    assert(!strcmp(bus, "i2c0") && address == 0x55); return ESP_OK;
}
esp_err_t solar_os_bus_i2c_read_reg(const char *bus, uint8_t address, uint8_t reg, uint8_t *data, size_t len) {
    assert(!strcmp(bus, "i2c0") && address == 0x55);
    if (reg == failing_reg) return ESP_FAIL;
    assert(len == 2);
    uint16_t value = 0;
    if (reg == 0x08) {
        value = 3800;
    } else if (reg == 0x2c) {
        value = soc;
    } else {
        assert(reg == 0x0c);
        value = (uint16_t)current_raw;
    }
    data[0] = (uint8_t)(value & 0xff);
    data[1] = (uint8_t)(value >> 8);
    return ESP_OK;
}
esp_err_t solar_os_battery_register_provider(const char *name, const solar_os_battery_provider_t *value) {
    assert(!strcmp(name, "battery0")); provider = *value; return ESP_OK;
}
esp_err_t solar_os_battery_unregister_provider(const char *name) {
    assert(!strcmp(name, "battery0")); memset(&provider, 0, sizeof(provider)); return ESP_OK;
}

static solar_os_battery_sample_t read_sample(void) {
    solar_os_battery_sample_t sample = {0};
    assert(provider.read(provider.user, &sample) == ESP_OK);
    assert(sample.battery_mv == 3800 && sample.percent_valid && sample.percent == 50);
    /* The gauge never reports external power: the charger owns that signal. */
    assert(!sample.external_power_valid && !sample.external_power);
    return sample;
}

int main(void) {
    const solar_os_expansion_binding_t bindings[] = {
        {.kind=SOLAR_OS_EXPANSION_BINDING_I2C_BUS, .target="i2c0"},
        {.kind=SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS, .value=0x55},
    };
    assert(solar_os_bq27220_attach("battery0", bindings, 2) == ESP_OK);
    soc = 50;

    static const struct { int16_t raw; bool valid, charging; } cases[] = {
        {INT16_MAX, true, true}, {5120, true, true}, {76, true, true},
        {75, false, false}, {0, false, false}, {-1, false, false}, {-60, false, false},
        {-61, true, false}, {-250, true, false}, {INT16_MIN, true, false},
    };
    solar_os_battery_sample_t sample;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        current_raw = cases[i].raw;
        sample = read_sample();
        assert(sample.charging_valid == cases[i].valid && sample.charging == cases[i].charging);
    }

    /* A failed current read leaves direction unknown but keeps the rest. */
    current_raw = 5120;
    failing_reg = 0x0c;
    sample = read_sample();
    assert(!sample.charging_valid && !sample.charging);
    failing_reg = -1;

    /* Voltage or state-of-charge failures still fail the whole sample. */
    for (unsigned which = 0; which < 2; which++) {
        failing_reg = which ? 0x2c : 0x08;
        solar_os_battery_sample_t untouched = {.battery_mv = 1234};
        const solar_os_battery_sample_t before = untouched;
        assert(provider.read(provider.user, &untouched) == ESP_FAIL);
        assert(!memcmp(&untouched, &before, sizeof(untouched)));
    }
    failing_reg = -1;

    /* Out-of-range state of charge is rejected. */
    soc = 101;
    solar_os_battery_sample_t untouched = {.battery_mv = 1234};
    const solar_os_battery_sample_t before = untouched;
    assert(provider.read(provider.user, &untouched) == ESP_ERR_INVALID_RESPONSE);
    assert(!memcmp(&untouched, &before, sizeof(untouched)));
    soc = 50;

    assert(solar_os_bq27220_detach("battery0") == ESP_OK);
    assert(solar_os_bq27220_detach("battery0") == ESP_ERR_NOT_FOUND);

    /* Malformed bindings are rejected and never leave the gauge attached. */
    const solar_os_expansion_binding_t unknown[] = {
        {.kind=SOLAR_OS_EXPANSION_BINDING_I2C_BUS, .target="i2c0"},
        {.kind=SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS, .value=0x55},
        {.kind=SOLAR_OS_EXPANSION_BINDING_GPIO, .role="power_detect", .value=9},
    };
    assert(solar_os_bq27220_attach("battery0", unknown, 3) == ESP_ERR_INVALID_ARG);
    const solar_os_expansion_binding_t no_address[] = {
        {.kind=SOLAR_OS_EXPANSION_BINDING_I2C_BUS, .target="i2c0"},
    };
    assert(solar_os_bq27220_attach("battery0", no_address, 1) == ESP_ERR_INVALID_ARG);
    assert(provider.read == NULL);
    return 0;
}
