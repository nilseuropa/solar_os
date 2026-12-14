#include "mcp23017.h"

#include "solar_os_buses.h"

#define MCP23017_IPOLA        0x02U
#define MCP23017_GPINTENA     0x04U
#define MCP23017_IOCON_BANKED 0x05U
#define MCP23017_IOCON        0x0AU
#define MCP23017_GPPUA        0x0CU
#define MCP23017_OLATA        0x14U

esp_err_t solar_os_mcp23017_read_port(const solar_os_mcp23017_t *chip, uint8_t reg,
                                     uint8_t *value)
{
    return solar_os_bus_i2c_read_reg(chip->bus, chip->address, reg, value, 1);
}

esp_err_t solar_os_mcp23017_write_port(const solar_os_mcp23017_t *chip, uint8_t reg,
                                      uint8_t value)
{
    return solar_os_bus_i2c_write_reg(chip->bus, chip->address, reg, &value, 1);
}

static esp_err_t write_pair(const solar_os_mcp23017_t *chip, uint8_t reg, uint16_t value)
{
    const uint8_t values[] = {(uint8_t)value, (uint8_t)(value >> 8)};
    return solar_os_bus_i2c_write_reg(chip->bus, chip->address, reg, values, sizeof(values));
}

esp_err_t solar_os_mcp23017_init(const solar_os_mcp23017_t *chip, uint16_t direction,
                                uint16_t output, uint16_t pullup)
{
    /* With BANK=1, 0x05 is IOCON. With BANK=0 it is GPINTENB. */
    esp_err_t err = solar_os_mcp23017_write_port(chip, MCP23017_IOCON_BANKED, 0);
    if (err == ESP_OK) err = solar_os_mcp23017_write_port(chip, MCP23017_IOCON, 0);
    if (err == ESP_OK) err = write_pair(chip, MCP23017_IODIRA, UINT16_MAX);
    if (err == ESP_OK) err = write_pair(chip, MCP23017_GPINTENA, 0);
    if (err == ESP_OK) err = write_pair(chip, MCP23017_IPOLA, 0);
    if (err == ESP_OK) err = write_pair(chip, MCP23017_OLATA, output);
    if (err == ESP_OK) err = write_pair(chip, MCP23017_GPPUA, pullup);
    if (err == ESP_OK && direction != UINT16_MAX) {
        err = write_pair(chip, MCP23017_IODIRA, direction);
        if (err != ESP_OK) (void)write_pair(chip, MCP23017_IODIRA, UINT16_MAX);
    }
    return err;
}

static esp_err_t update_line(const solar_os_mcp23017_t *chip, uint8_t reg,
                             uint8_t line, bool set)
{
    reg += line / 8U;
    const uint8_t mask = 1U << (line % 8U);
    uint8_t previous;
    const esp_err_t err = solar_os_mcp23017_read_port(chip, reg, &previous);
    if (err != ESP_OK) return err;

    const uint8_t next = set ? (previous | mask) : (previous & ~mask);
    return next == previous ? ESP_OK : solar_os_mcp23017_write_port(chip, reg, next);
}

esp_err_t solar_os_mcp23017_configure_line(const solar_os_mcp23017_t *chip, uint8_t line,
                                          bool output, bool pullup)
{
    if (line >= MCP23017_LINE_COUNT) return ESP_ERR_INVALID_ARG;
    /* GPA7 and GPB7 must remain outputs on the I2C variant. */
    if ((!output && ((1U << line) & MCP23017_INPUT_MASK) == 0) || (output && pullup)) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    const esp_err_t err = update_line(chip, MCP23017_GPPUA, line, pullup);
    return err == ESP_OK ? update_line(chip, MCP23017_IODIRA, line, !output) : err;
}

esp_err_t solar_os_mcp23017_read_line(const solar_os_mcp23017_t *chip, uint8_t line,
                                     bool *level)
{
    if (line >= MCP23017_LINE_COUNT || level == NULL) return ESP_ERR_INVALID_ARG;
    uint8_t value;
    const esp_err_t err = solar_os_mcp23017_read_port(chip, MCP23017_GPIOA + line / 8U, &value);
    if (err == ESP_OK) *level = (value & (1U << (line % 8U))) != 0;
    return err;
}

esp_err_t solar_os_mcp23017_write_line(const solar_os_mcp23017_t *chip, uint8_t line,
                                      bool level)
{
    if (line >= MCP23017_LINE_COUNT) return ESP_ERR_INVALID_ARG;
    /* Use the latch for RMW, since the GPIO register contains pin levels. */
    const esp_err_t err = update_line(chip, MCP23017_OLATA, line, level);
    return err == ESP_OK ? solar_os_mcp23017_configure_line(chip, line, true, false) : err;
}
