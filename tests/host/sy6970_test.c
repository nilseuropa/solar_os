#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "sy6970.h"

/* SY6970 Rev.0.1: probe identity before writes, preserve unrelated bits,
 * 50 mA input and 64 mA charge steps, BATFET off for power off. */
static uint8_t registers[21];
static unsigned writes;
static esp_err_t read_error, write_error;
static esp_err_t read_regs(void *ctx, uint8_t reg, uint8_t *data, size_t size)
{
    (void)ctx; assert(reg < sizeof(registers) && size == 1);
    if (read_error) return read_error;
    *data = registers[reg]; return ESP_OK;
}
static esp_err_t write_regs(void *ctx, uint8_t reg, const uint8_t *data, size_t size)
{
    (void)ctx; assert(reg < sizeof(registers) && size == 1);
    if (write_error) return write_error;
    registers[reg] = *data; writes++; return ESP_OK;
}
int main(void)
{
    const sy6970_io_t io = {.read = read_regs, .write = write_regs};
    sy6970_t d;
    /* Never configure an unrelated charger merely because its address is 0x6a. */
    registers[0x14] = 0x02;
    assert(sy6970_init(&d, &io) == ESP_ERR_NOT_FOUND && writes == 0);
    /* PN=001 marks the SY6970; the watchdog bits (REG07[5:4]) clear on init. */
    registers[0x14] = 0x02 | (1U << 3); registers[7] = 0x10;
    assert(sy6970_init(&d, &io) == ESP_OK && registers[7] == 0x00);
    assert(d.part_number == 1);
    registers[0] = 0xe0; registers[4] = 0xc0; registers[6] = 0x07;
    assert(sy6970_set_input_current_limit(&d, 1000) == ESP_OK &&
           registers[0] == 0xd2);
    assert(sy6970_set_charge_current(&d, 704) == ESP_OK &&
           registers[4] == 0x8b);
    assert(sy6970_set_charge_voltage(&d, 4208) == ESP_OK &&
           registers[6] == 0x5f);
    assert(sy6970_set_input_voltage_limit(&d, 4200) == ESP_OK &&
           registers[0x0d] == (uint8_t)(0x80 | ((4200 - 2600) / 100)));
    assert(sy6970_set_input_voltage_limit(&d, 3800) == ESP_ERR_INVALID_ARG);
    unsigned before = writes;
    assert(sy6970_set_input_current_limit(&d, 1025) == ESP_ERR_INVALID_ARG);
    assert(sy6970_set_input_current_limit(&d, 3300) == ESP_ERR_INVALID_ARG);
    assert(sy6970_set_charge_current(&d, 500) == ESP_ERR_INVALID_ARG);
    assert(sy6970_set_charge_current(&d, 5120) == ESP_ERR_INVALID_ARG);
    assert(sy6970_set_charge_voltage(&d, 4200) == ESP_ERR_INVALID_ARG);
    assert(writes == before);
    registers[3] = 0x0f;
    assert(sy6970_set_enabled(&d, true) == ESP_OK && registers[3] == 0x1f);
    registers[0x0b] = 0x54; registers[0x0c] = 0x08;
    sy6970_status_t status;
    assert(sy6970_read_status(&d, &status) == ESP_OK);
    assert(status.input_present && status.power_good && status.enabled);
    assert(status.state == SY6970_CHARGE_STATE_FAST && status.fault == 8);
    assert(status.input_current_limit_ma == 1000 &&
           status.charge_current_ma == 704 && status.charge_voltage_mv == 4208);
    registers[0x0b] = 0xe0; /* OTG output is not an external input supply. */
    assert(sy6970_read_status(&d, &status) == ESP_OK && !status.input_present);
    registers[9] = 0x40;
    assert(sy6970_power_off(&d) == ESP_OK &&
           registers[9] == (0x40 | 0x20));
    read_error = ESP_ERR_TIMEOUT;
    assert(sy6970_read_status(&d, &status) == ESP_ERR_TIMEOUT);
    assert(sy6970_set_enabled(&d, false) == ESP_ERR_TIMEOUT);
    read_error = 0; write_error = ESP_FAIL;
    assert(sy6970_set_charge_current(&d, 704) == ESP_FAIL);
    write_error = 0;
    assert(sy6970_deinit(&d) == ESP_OK);
    assert(sy6970_set_enabled(&d, true) == ESP_ERR_INVALID_STATE);
    write_error = ESP_FAIL;
    assert(sy6970_init(&d, &io) == ESP_FAIL && !d.initialized);
    puts("SY6970 identity, current/voltage, status and error tests passed");
    return 0;
}
