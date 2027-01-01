#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <freertos/semphr.h>

static SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    static StaticSemaphore_t mutex;
    return xSemaphoreCreateMutexStatic(&mutex);
}

static void vSemaphoreDelete(SemaphoreHandle_t mutex) { (void)mutex; }

#include "../../src/drivers/sx1262.c"
#include "../../src/services/solar_os_radio.c"
#include "../../src/services/solar_os_sx1262.c"

static bool internal, fail_read, fail_write, sleeping;
static uint8_t chip_status = 0x24;
static unsigned writes, transmissions;
static TickType_t ticks;

#ifndef __APPLE__
size_t strlcpy(char *dst, const char *src, size_t size)
{
    assert(strlen(src) < size);
    return (size_t)snprintf(dst, size, "%s", src);
}
#endif
int64_t esp_timer_get_time(void) { return ticks * 1000; }
void esp_rom_delay_us(uint32_t us) { (void)us; }
TickType_t xTaskGetTickCount(void) { return ticks; }
void vTaskDelay(TickType_t delay) { ticks += delay; }
int gpio_get_level(gpio_num_t pin) { assert(pin == 6); return 0; }
esp_err_t gpio_config(const gpio_config_t *config) { (void)config; return ESP_OK; }
esp_err_t gpio_set_level(gpio_num_t pin, uint32_t level)
{ (void)pin; (void)level; return ESP_OK; }
void solar_os_power_get_status(solar_os_power_status_t *status)
{ *status = (solar_os_power_status_t){.explicit_sleep_active = sleeping}; }
bool solar_os_expansion_find_spi_bus(const char *name, solar_os_expansion_spi_bus_t *bus, size_t *index)
{ (void)bus; (void)index; return !strcmp(name, "spi0"); }
bool solar_os_expansion_spi_cs_allowed(const char *bus, int pin)
{ return !strcmp(bus, "spi0") && pin == 3; }
bool solar_os_gpio_line_is_native(const solar_os_gpio_line_ref_t *line)
{ return !line->controller[0]; }
esp_err_t solar_os_gpio_line_configure(const solar_os_gpio_line_ref_t *line,
    solar_os_gpio_line_mode_t mode, solar_os_gpio_line_pull_t pull)
{ (void)line; (void)mode; (void)pull; return ESP_FAIL; }

esp_err_t solar_os_gpio_line_write(const solar_os_gpio_line_ref_t *line, bool level)
{
    assert(!strcmp(line->controller, "gpiox0") && line->line == 4);
    writes++;
    internal = level; /* A partial I2C write can change the pin even on failure. */
    return fail_write ? ESP_FAIL : ESP_OK;
}

esp_err_t solar_os_gpio_line_read(const solar_os_gpio_line_ref_t *line, bool *level)
{
    assert(!strcmp(line->controller, "gpiox0") && line->line == 4);
    if (fail_read) return ESP_FAIL;
    *level = internal;
    return ESP_OK;
}

esp_err_t solar_os_bus_spi_transfer(const char *bus, int cs, uint8_t mode,
    uint32_t hz, const uint8_t *tx, uint8_t *rx, size_t len)
{
    assert(!strcmp(bus, "spi0") && cs == 3 && !mode && hz);
    if (rx) memset(rx, 0, len);
    if (tx[0] == SX1262_OP_GET_STATUS && rx) rx[1] = chip_status;
    if (tx[0] == SX1262_OP_GET_IRQ_STATUS) rx[3] = SX1262_IRQ_TX_DONE;
    if (tx[0] == SX1262_OP_SET_TX) transmissions++;
    return ESP_OK;
}

int main(void)
{
    const solar_os_expansion_binding_t bindings[] = {
        {.kind = SOLAR_OS_EXPANSION_BINDING_SPI_BUS, .target = "spi0"},
        {.kind = SOLAR_OS_EXPANSION_BINDING_SPI_CS, .target = "spi0", .value = 3},
        {.kind = SOLAR_OS_EXPANSION_BINDING_GPIO, .role = "busy", .value = 6},
        {.kind = SOLAR_OS_EXPANSION_BINDING_GPIO_LINE, .role = "ant_sel", .target = "gpiox0", .value = 4},
    };
    const char *name = "radio0";
    bool external;
    solar_os_radio_handle_t owner = SOLAR_OS_RADIO_HANDLE_INIT;
    const solar_os_radio_packet_t packet = {.data = {1}, .len = 1};
    fail_read = true;
    assert(solar_os_sx1262_attach(name, bindings, 4) == ESP_FAIL && !solar_os_radio_count());
    fail_read = false;
    assert(solar_os_sx1262_attach(name, bindings, 4) == ESP_OK && internal);
    assert(solar_os_radio_get_antenna(name, &external) == ESP_OK && !external);
    /* Refuse every chip mode except the two standby modes, even when
     * the cached state says standby. A missing status is unsafe too. */
    const unsigned at_boot = writes;
    for (unsigned mode = 0; mode < 8; mode++) {
        if (mode == 2 || mode == 3) continue;
        chip_status = (uint8_t)((mode << 4) | 4);
        assert(solar_os_radio_set_antenna(name, true) == ESP_ERR_INVALID_STATE);
    }
    chip_status = 0xff;
    assert(solar_os_radio_set_antenna(name, true) == ESP_ERR_NOT_FOUND);
    assert(internal && writes == at_boot);
    chip_status = 0x34;
    assert(solar_os_radio_set_antenna(name, true) == ESP_OK && !internal);
    const unsigned before = writes;
    assert(solar_os_radio_claim(name, "test", &owner) == ESP_OK);
    assert(solar_os_radio_get_antenna(name, &external) == ESP_OK && external);
    assert(solar_os_radio_set_antenna(name, false) == ESP_ERR_INVALID_STATE);
    assert(solar_os_radio_prepare_sleep() == ESP_ERR_INVALID_STATE);
    solar_os_radio_config_t config = default_config();
    config.spreading_factor = 8;
    assert(solar_os_radio_handle_configure(&owner, &config) == ESP_OK);
    assert(solar_os_radio_handle_send(&owner, &packet, 100) == ESP_OK);
    assert(solar_os_radio_handle_set_state(&owner, SOLAR_OS_RADIO_STATE_RX) == ESP_OK);
    assert(solar_os_radio_release(&owner) == ESP_OK);
    assert(solar_os_radio_set_antenna(name, false) == ESP_ERR_INVALID_STATE);
    assert(writes == before && !internal && transmissions == 1);
    assert(solar_os_radio_set_state(name, SOLAR_OS_RADIO_STATE_STANDBY) == ESP_OK);
    sleeping = true;
    assert(solar_os_radio_prepare_sleep() == ESP_OK && internal);
    assert(solar_os_radio_set_antenna(name, true) == ESP_ERR_INVALID_STATE);
    sleeping = false;
    chip_status = 0x24;
    assert(solar_os_radio_claim(name, "test", &owner) == ESP_OK);
    assert(solar_os_radio_prepare_sleep() == ESP_OK && internal);
    assert(solar_os_radio_release(&owner) == ESP_OK);

    fail_write = true;
    assert(solar_os_radio_set_antenna(name, true) == ESP_FAIL && !internal);
    fail_write = false;
    assert(solar_os_radio_set_antenna(name, true) == ESP_ERR_INVALID_STATE);
    assert(solar_os_radio_set_state(name, SOLAR_OS_RADIO_STATE_TX) == ESP_ERR_INVALID_STATE);
    assert(solar_os_radio_send(name, &packet, 100) == ESP_ERR_INVALID_STATE);
    assert(solar_os_radio_set_antenna(name, false) == ESP_OK && internal);
    fail_read = true;
    assert(solar_os_radio_set_antenna(name, true) == ESP_FAIL && !internal);
    fail_read = false;
    assert(solar_os_radio_get_antenna(name, &external) == ESP_ERR_INVALID_STATE);
    assert(solar_os_radio_set_antenna(name, false) == ESP_OK && internal);
    internal = false;
    assert(solar_os_radio_send(name, &packet, 100) == ESP_ERR_INVALID_STATE);
    assert(solar_os_radio_set_antenna(name, false) == ESP_OK);
    fail_read = true;
    assert(solar_os_radio_set_state(name, SOLAR_OS_RADIO_STATE_TX) == ESP_FAIL);
    fail_read = false;
    assert(solar_os_radio_send(name, &packet, 100) == ESP_ERR_INVALID_STATE);
    assert(transmissions == 1);
    assert(solar_os_radio_set_antenna(name, false) == ESP_OK);
    assert(solar_os_radio_send(name, &packet, 100) == ESP_OK && transmissions == 2);
    assert(solar_os_radio_set_state(name, SOLAR_OS_RADIO_STATE_TX) == ESP_OK);
    assert(solar_os_radio_set_antenna(name, true) == ESP_ERR_INVALID_STATE && internal);
    assert(solar_os_radio_set_state(name, SOLAR_OS_RADIO_STATE_STANDBY) == ESP_OK);
    assert(solar_os_radio_set_antenna(name, true) == ESP_OK && !internal);
    assert(solar_os_radio_set_state(name, SOLAR_OS_RADIO_STATE_SLEEP) == ESP_OK);
    assert(solar_os_radio_prepare_sleep() == ESP_OK && internal);
    assert(solar_os_sx1262_detach(name) == ESP_OK);
    assert(solar_os_sx1262_attach(name, bindings, 3) == ESP_OK);
    assert(solar_os_radio_set_antenna(name, true) == ESP_ERR_NOT_SUPPORTED);
    assert(solar_os_radio_prepare_sleep() == ESP_OK);
    assert(solar_os_sx1262_detach(name) == ESP_OK);
}
