#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "solar_os_expansion_types_v1.h"

#define MCP23017_LINE_COUNT 16U
#define MCP23017_INPUT_MASK 0x7F7FU

/* Paired register layout (IOCON.BANK=0). */
#define MCP23017_IODIRA 0x00U
#define MCP23017_GPIOA  0x12U

typedef struct {
    char bus[SOLAR_OS_EXPANSION_TARGET_MAX];
    uint8_t address;
} solar_os_mcp23017_t;

esp_err_t solar_os_mcp23017_init(const solar_os_mcp23017_t *chip, uint16_t direction,
                                uint16_t output, uint16_t pullup);
esp_err_t solar_os_mcp23017_read_port(const solar_os_mcp23017_t *chip, uint8_t reg,
                                     uint8_t *value);
esp_err_t solar_os_mcp23017_write_port(const solar_os_mcp23017_t *chip, uint8_t reg,
                                      uint8_t value);

/* Callers serialize register updates for each chip. */
esp_err_t solar_os_mcp23017_configure_line(const solar_os_mcp23017_t *chip, uint8_t line,
                                          bool output, bool pullup);
esp_err_t solar_os_mcp23017_read_line(const solar_os_mcp23017_t *chip, uint8_t line,
                                     bool *level);
esp_err_t solar_os_mcp23017_write_line(const solar_os_mcp23017_t *chip, uint8_t line,
                                      bool level);
