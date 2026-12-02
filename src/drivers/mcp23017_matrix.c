#include "mcp23017_matrix.h"

#include "solar_os_buses.h"

#define MCP23017_IODIRA 0x00U
#define MCP23017_IPOLA 0x02U
#define MCP23017_GPINTENA 0x04U
#define MCP23017_IOCON_BANKED 0x05U
#define MCP23017_IOCON 0x0AU
#define MCP23017_GPPUA 0x0CU
#define MCP23017_GPIOA 0x12U
#define MCP23017_OLATA 0x14U

static esp_err_t write_reg(const mcp23017_matrix_t *matrix, uint8_t reg, uint8_t value)
{
    return solar_os_bus_i2c_write_reg(matrix->bus, matrix->address, reg, &value, 1);
}

static esp_err_t write_pair(const mcp23017_matrix_t *matrix, uint8_t reg, uint8_t a, uint8_t b)
{
    const uint8_t values[] = {a, b};
    return solar_os_bus_i2c_write_reg(matrix->bus, matrix->address, reg, values, sizeof(values));
}

static uint8_t pin_mask(const uint8_t *pins, uint8_t count)
{
    uint8_t mask = 0;
    for (uint8_t i = 0; i < count; ++i) mask |= 1U << pins[i];
    return mask;
}

esp_err_t mcp23017_matrix_configure(const mcp23017_matrix_t *matrix)
{
    /* With BANK=1, 0x05 is IOCON. With BANK=0 it is GPINTENB, so the first
     * write either selects paired bank registers or disables B interrupts. */
    esp_err_t err = write_reg(matrix, MCP23017_IOCON_BANKED, 0);
    if (err == ESP_OK) err = write_reg(matrix, MCP23017_IOCON, 0);
    if (err == ESP_OK) err = write_pair(matrix, MCP23017_IODIRA, 0xFF, 0xFF);
    if (err == ESP_OK) err = write_pair(matrix, MCP23017_GPINTENA, 0, 0);
    if (err == ESP_OK) err = write_pair(matrix, MCP23017_IPOLA, 0, 0);
    if (err == ESP_OK) err = write_pair(matrix, MCP23017_OLATA, 0, 0);

    /* Inactive drive lines are high impedance. The sense bank supplies the
     * pull-ups, so a closed switch reads low only when its drive is selected. */
    const uint8_t a = matrix->columns_drive ? pin_mask(matrix->row_pin, matrix->rows) : 0;
    const uint8_t b = matrix->columns_drive ? 0 : pin_mask(matrix->col_pin, matrix->cols);
    if (err == ESP_OK) err = write_pair(matrix, MCP23017_GPPUA, a, b);
    return err;
}

esp_err_t mcp23017_matrix_idle(const mcp23017_matrix_t *matrix)
{
    return write_reg(matrix, MCP23017_IODIRA + matrix->columns_drive, 0xFF);
}

esp_err_t mcp23017_matrix_scan(const mcp23017_matrix_t *matrix, uint64_t *pressed)
{
    const bool columns_drive = matrix->columns_drive;
    const uint8_t *drive_pins = columns_drive ? matrix->col_pin : matrix->row_pin;
    const uint8_t *sense_pins = columns_drive ? matrix->row_pin : matrix->col_pin;
    const uint8_t drives = columns_drive ? matrix->cols : matrix->rows;
    const uint8_t senses = columns_drive ? matrix->rows : matrix->cols;
    const uint8_t direction_reg = MCP23017_IODIRA + columns_drive;
    const uint8_t sense_reg = MCP23017_GPIOA + !columns_drive;
    uint64_t snapshot = 0;
    esp_err_t err = ESP_OK;

    for (uint8_t drive = 0; drive < drives && err == ESP_OK; ++drive) {
        uint8_t levels;
        err = write_reg(matrix, direction_reg, (uint8_t)~(1U << drive_pins[drive]));
        if (err == ESP_OK) {
            err = solar_os_bus_i2c_read_reg(matrix->bus, matrix->address, sense_reg, &levels, 1);
        }
        if (err != ESP_OK) break;
        for (uint8_t sense = 0; sense < senses; ++sense) {
            const uint8_t row = columns_drive ? sense : drive;
            const uint8_t col = columns_drive ? drive : sense;
            if ((levels & (1U << sense_pins[sense])) == 0) {
                snapshot |= UINT64_C(1) << (row * matrix->cols + col);
            }
        }
    }
    const esp_err_t idle = mcp23017_matrix_idle(matrix);
    if (err != ESP_OK) return err;
    if (idle == ESP_OK) *pressed = snapshot;
    return idle;
}
