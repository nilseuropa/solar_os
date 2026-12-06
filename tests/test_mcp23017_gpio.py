from test_shutdown_policy import ROOT, run_c


def test_mcp23017_gpio_directions_and_latches():
    run_c(r'''
#include <assert.h>
#include <string.h>
#include "mcp23017.h"

static uint8_t registers[0x16];
static int fail_read = -1;
static int fail_write = -1;
static unsigned reads, writes;

esp_err_t solar_os_bus_i2c_write_reg(const char *bus, uint8_t address, uint8_t reg,
                                    const uint8_t *data, size_t count)
{
    assert(strcmp(bus, "i2c1") == 0 && address == 0x27);
    assert(reg + count <= sizeof(registers));
    ++writes;
    if (reg == fail_write) return ESP_FAIL;
    if (reg == MCP23017_IODIRA && count == 2 && (data[0] != 0xff || data[1] != 0xff)) {
        assert(registers[0x14] == 0x81 && registers[0x15] == 0x82);
    }
    memcpy(registers + reg, data, count);
    return ESP_OK;
}

esp_err_t solar_os_bus_i2c_read_reg(const char *bus, uint8_t address, uint8_t reg,
                                   uint8_t *data, size_t count)
{
    assert(strcmp(bus, "i2c1") == 0 && address == 0x27);
    assert(reg + count <= sizeof(registers));
    ++reads;
    if (reg == fail_read) return ESP_FAIL;
    memcpy(data, registers + reg, count);
    return ESP_OK;
}

int main(void)
{
    const solar_os_mcp23017_t chip = {.bus = "i2c1", .address = 0x27};
    assert(solar_os_mcp23017_init(&chip, 0x7d7e, 0x8281, 0) == ESP_OK);
    assert(registers[0x00] == 0x7e && registers[0x01] == 0x7d);
    assert(registers[0x14] == 0x81 && registers[0x15] == 0x82);

    assert(solar_os_mcp23017_configure_line(&chip, 0, false, true) == ESP_OK);
    assert(registers[0x0c] == 0x01 && registers[0x00] == 0x7f);
    assert(solar_os_mcp23017_configure_line(&chip, 14, false, true) == ESP_OK);
    assert(registers[0x0d] == 0x40 && registers[0x01] == 0x7d);
    const unsigned before = reads + writes;
    assert(solar_os_mcp23017_configure_line(&chip, 7, false, false) == ESP_ERR_NOT_SUPPORTED);
    assert(solar_os_mcp23017_configure_line(&chip, 15, false, true) == ESP_ERR_NOT_SUPPORTED);
    assert(solar_os_mcp23017_write_line(&chip, 16, false) == ESP_ERR_INVALID_ARG);
    assert(reads + writes == before);

    registers[0x13] = 0x40;
    bool level = false;
    assert(solar_os_mcp23017_read_line(&chip, 14, &level) == ESP_OK && level);
    fail_read = 0x13;
    level = false;
    assert(solar_os_mcp23017_read_line(&chip, 14, &level) == ESP_FAIL && !level);
    fail_read = -1;

    fail_write = 0x15;
    assert(solar_os_mcp23017_write_line(&chip, 14, true) == ESP_FAIL);
    assert(registers[0x01] == 0x7d && registers[0x0d] == 0x40);
    fail_write = -1;
    assert(solar_os_mcp23017_write_line(&chip, 14, true) == ESP_OK);
    assert(registers[0x15] == 0xc2 && registers[0x01] == 0x3d && registers[0x0d] == 0);
    assert(registers[0x00] == 0x7f && registers[0x14] == 0x81 && registers[0x0c] == 1);
    return 0;
}
''', '-I', str(ROOT / 'tests/host/expansion_stubs'), '-I', str(ROOT / 'src/drivers'),
          '-I', str(ROOT / 'src/services'), '-fsanitize=address,undefined', '-no-pie',
          str(ROOT / 'src/drivers/mcp23017.c'))
