#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "mcp23017.h"

#define MCP23017_MATRIX_BANK_PINS 7U
#define MCP23017_MATRIX_MAX_KEYS (MCP23017_MATRIX_BANK_PINS * MCP23017_MATRIX_BANK_PINS)

typedef struct {
    solar_os_mcp23017_t chip;
    uint8_t rows;
    uint8_t cols;
    uint8_t row_pin[MCP23017_MATRIX_BANK_PINS];
    uint8_t col_pin[MCP23017_MATRIX_BANK_PINS];
    bool columns_drive;
} mcp23017_matrix_t;

esp_err_t mcp23017_matrix_configure(const mcp23017_matrix_t *matrix);
esp_err_t mcp23017_matrix_idle(const mcp23017_matrix_t *matrix);
/* Bit zero is row 0 / column 0. Failed scans leave *pressed unchanged. */
esp_err_t mcp23017_matrix_scan(const mcp23017_matrix_t *matrix, uint64_t *pressed);
