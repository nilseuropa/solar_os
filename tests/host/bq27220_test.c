#include <assert.h>
#include <string.h>

#include "driver/gpio.h"
#include "solar_os_battery.h"
#include "solar_os_bq27220.h"
#include "solar_os_buses.h"

static solar_os_battery_provider_t provider;
static uint16_t soc;
static int16_t current_ma;
static int failing_reg = -1;
static int power_pin = -1;
static int power_level;
static unsigned gpio_configs;
static int configured_pin = -1;
static int configured_mode = -1;
static int configured_pull = -1;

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
        value = 3700;
    } else if (reg == 0x2c) {
        value = soc;
    } else {
        assert(reg == 0x0c);
        value = (uint16_t)current_ma;
    }
    data[0] = (uint8_t)(value & 0xff);
    data[1] = (uint8_t)(value >> 8);
    return ESP_OK;
}
esp_err_t gpio_config(const gpio_config_t *config) {
    assert(power_pin >= 0);
    assert(config->pin_bit_mask == (1ULL << power_pin));
    assert(config->mode == GPIO_MODE_INPUT);
    assert(config->pull_up_en == GPIO_PULLUP_DISABLE);
    assert(config->pull_down_en == GPIO_PULLDOWN_DISABLE);
    assert(config->intr_type == GPIO_INTR_DISABLE);
    gpio_configs++;
    configured_pin = power_pin;
    configured_mode = config->mode;
    configured_pull = config->pull_up_en;
    return ESP_OK;
}
int gpio_get_level(gpio_num_t pin) {
    assert(pin == power_pin);
    return power_level;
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
    assert(sample.battery_mv == 3700 && sample.percent_valid && sample.percent == 50);
    return sample;
}

int main(void) {
    const solar_os_expansion_binding_t bindings[] = {
        {.kind=SOLAR_OS_EXPANSION_BINDING_I2C_BUS, .target="i2c0"},
        {.kind=SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS, .value=0x55},
        {.kind=SOLAR_OS_EXPANSION_BINDING_GPIO, .role="power_detect", .value=9},
        {.kind=SOLAR_OS_EXPANSION_BINDING_PARAMETER, .role="sense_milliohms", .value=100},
    };
    power_pin = 9;
    assert(solar_os_bq27220_attach("battery0", bindings, 4) == ESP_OK);
    assert(gpio_configs == 1 && configured_pin == 9);
    assert(configured_mode == GPIO_MODE_INPUT);
    assert(configured_pull == GPIO_PULLUP_DISABLE);
    soc = 50;

    /* External power follows the board's power-detect input, not the gauge. */
    power_level = 1;
    solar_os_battery_sample_t sample = read_sample();
    assert(sample.external_power_valid && sample.external_power);
    power_level = 0;
    sample = read_sample();
    assert(sample.external_power_valid && !sample.external_power);

    /* Charge direction comes from signed current. With a 100 mOhm resistor the
     * gauge's 75 mA charge threshold becomes 8 mA and the 60 mA discharge
     * threshold becomes 6 mA. */
    current_ma = 100;  /* 10 mA */
    sample = read_sample();
    assert(sample.charging_valid && sample.charging);
    current_ma = 80;   /* 8 mA, at the threshold */
    sample = read_sample();
    assert(sample.charging_valid && sample.charging);
    current_ma = 79;   /* 7 mA, below the charge threshold */
    sample = read_sample();
    assert(!sample.charging_valid && !sample.charging);
    current_ma = 0;    /* relaxation */
    sample = read_sample();
    assert(!sample.charging_valid && !sample.charging);
    current_ma = -60;  /* -6 mA, at the discharge threshold */
    sample = read_sample();
    assert(sample.charging_valid && !sample.charging);
    current_ma = -59;
    sample = read_sample();
    assert(!sample.charging_valid && !sample.charging);
    current_ma = -250;
    sample = read_sample();
    assert(sample.charging_valid && !sample.charging);

    /* A failed current read leaves direction unknown but keeps the rest. */
    failing_reg = 0x0c;
    sample = read_sample();
    assert(!sample.charging_valid && !sample.charging);
    assert(sample.external_power_valid);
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

    /* Without a power binding the sample leaves external power unknown. */
    const solar_os_expansion_binding_t gauge_only[] = {
        {.kind=SOLAR_OS_EXPANSION_BINDING_I2C_BUS, .target="i2c0"},
        {.kind=SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS, .value=0x55},
    };
    power_pin = -1;
    assert(solar_os_bq27220_attach("battery0", gauge_only, 2) == ESP_OK);
    assert(gpio_configs == 1);
    sample = read_sample();
    assert(!sample.external_power_valid && !sample.external_power);
    assert(solar_os_bq27220_detach("battery0") == ESP_OK);

    /* A 10 mOhm board uses the gauge thresholds unscaled. */
    const solar_os_expansion_binding_t plain_sense[] = {
        {.kind=SOLAR_OS_EXPANSION_BINDING_I2C_BUS, .target="i2c0"},
        {.kind=SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS, .value=0x55},
        {.kind=SOLAR_OS_EXPANSION_BINDING_PARAMETER, .role="sense_milliohms", .value=10},
    };
    assert(solar_os_bq27220_attach("battery0", plain_sense, 3) == ESP_OK);
    current_ma = 70;
    sample = read_sample();
    assert(!sample.charging_valid);
    current_ma = 80;
    sample = read_sample();
    assert(sample.charging_valid && sample.charging);
    assert(solar_os_bq27220_detach("battery0") == ESP_OK);

    /* Malformed bindings are rejected and never leave the gauge attached. */
    const solar_os_expansion_binding_t bad_sense[] = {
        {.kind=SOLAR_OS_EXPANSION_BINDING_I2C_BUS, .target="i2c0"},
        {.kind=SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS, .value=0x55},
        {.kind=SOLAR_OS_EXPANSION_BINDING_PARAMETER, .role="sense_milliohms", .value=0},
    };
    assert(solar_os_bq27220_attach("battery0", bad_sense, 3) == ESP_ERR_INVALID_ARG);
    const solar_os_expansion_binding_t unknown[] = {
        {.kind=SOLAR_OS_EXPANSION_BINDING_I2C_BUS, .target="i2c0"},
        {.kind=SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS, .value=0x55},
        {.kind=SOLAR_OS_EXPANSION_BINDING_ADC, .role="power_detect", .value=1},
    };
    assert(solar_os_bq27220_attach("battery0", unknown, 3) == ESP_ERR_INVALID_ARG);
    assert(provider.read == NULL);
    return 0;
}
