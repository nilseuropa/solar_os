#include "mcp23017_matrix.h"

static uint8_t pin_mask(const uint8_t *pins, uint8_t count)
{
    uint8_t mask = 0;
    for (uint8_t i = 0; i < count; ++i) mask |= 1U << pins[i];
    return mask;
}

esp_err_t mcp23017_matrix_configure(const mcp23017_matrix_t *matrix)
{
    /* Inactive drive lines are high impedance. The sense bank supplies the
     * pull-ups, so a closed switch reads low only when its drive is selected. */
    const uint8_t a = matrix->columns_drive ? pin_mask(matrix->row_pin, matrix->rows) : 0;
    const uint8_t b = matrix->columns_drive ? 0 : pin_mask(matrix->col_pin, matrix->cols);
    return solar_os_mcp23017_init(&matrix->chip, UINT16_MAX, 0, a | ((uint16_t)b << 8));
}

esp_err_t mcp23017_matrix_idle(const mcp23017_matrix_t *matrix)
{
    return solar_os_mcp23017_write_port(&matrix->chip, MCP23017_IODIRA + matrix->columns_drive, 0xFF);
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
        err = solar_os_mcp23017_write_port(&matrix->chip, direction_reg,
                                          (uint8_t)~(1U << drive_pins[drive]));
        if (err == ESP_OK) {
            err = solar_os_mcp23017_read_port(&matrix->chip, sense_reg, &levels);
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
