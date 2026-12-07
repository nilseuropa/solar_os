from test_shutdown_policy import ROOT, run_c


def test_mcp23017_matrix_wiring_and_failed_scan():
    run_c(r'''
#include <assert.h>
#include <string.h>
#include "mcp23017_matrix.h"

static const mcp23017_matrix_t *wiring;
static uint8_t input_direction[2], pull_up[2];
static bool banked, fail_read;
static uint64_t closed;

esp_err_t solar_os_bus_i2c_write_reg(const char *bus, uint8_t address, uint8_t reg,
                                    const uint8_t *data, size_t count)
{
    assert(!strcmp(bus, "i2c0") && address == 0x20);
    if (banked) {
        assert(reg == 0x05 && count == 1 && data[0] == 0);
        banked = false;
    } else if (reg <= 0x01) {
        assert(reg + count <= 2);
        memcpy(input_direction + reg, data, count);
    } else if (reg == 0x0C) {
        assert(count == 2);
        memcpy(pull_up, data, count);
    } else {
        assert(reg == 0x0A || reg == 0x05 || reg == 0x04 || reg == 0x02 || reg == 0x14);
        for (size_t i = 0; i < count; ++i) assert(data[i] == 0);
    }
    return ESP_OK;
}

esp_err_t solar_os_bus_i2c_read_reg(const char *bus, uint8_t address, uint8_t reg,
                                   uint8_t *data, size_t count)
{
    const unsigned drive = wiring->columns_drive;
    const unsigned sense = !drive;
    assert(!strcmp(bus, "i2c0") && address == 0x20 && count == 1 && reg == 0x12 + sense);
    assert(input_direction[sense] == 0xFF);
    const uint8_t active = (uint8_t)~input_direction[drive];
    assert(active && (active & (active - 1U)) == 0);
    if (fail_read) return ESP_FAIL;
    *data = pull_up[sense];
    for (unsigned row = 0; row < wiring->rows; ++row) {
        for (unsigned col = 0; col < wiring->cols; ++col) {
            const uint8_t drive_pin = drive ? wiring->col_pin[col] : wiring->row_pin[row];
            const uint8_t sense_pin = drive ? wiring->row_pin[row] : wiring->col_pin[col];
            if (active == (1U << drive_pin) && (closed & (UINT64_C(1) << (row * wiring->cols + col))))
                *data &= ~(1U << sense_pin);
        }
    }
    return ESP_OK;
}

int main(void)
{
    mcp23017_matrix_t matrix = {.chip = {.bus = "i2c0", .address = 0x20}, .rows = 6, .cols = 6,
        .row_pin = {5, 4, 3, 2, 1, 0}, .col_pin = {0, 1, 2, 3, 4, 5}};
    wiring = &matrix;
    closed = (UINT64_C(1) << 1) | (UINT64_C(1) << 14) | (UINT64_C(1) << 35);
    for (unsigned direction = 0; direction < 2; ++direction) {
        matrix.columns_drive = direction;
        banked = true;
        assert(mcp23017_matrix_configure(&matrix) == ESP_OK && !banked);
        assert(input_direction[0] == 0xFF && input_direction[1] == 0xFF);
        assert(pull_up[direction] == 0 && pull_up[!direction] == 0x3F);
        uint64_t pressed = 0;
        assert(mcp23017_matrix_scan(&matrix, &pressed) == ESP_OK && pressed == closed);
        assert(input_direction[direction] == 0xFF);
        fail_read = true;
        pressed = UINT64_MAX;
        assert(mcp23017_matrix_scan(&matrix, &pressed) == ESP_FAIL && pressed == UINT64_MAX);
        assert(input_direction[direction] == 0xFF);
        fail_read = false;
        assert(mcp23017_matrix_scan(&matrix, &pressed) == ESP_OK && pressed == closed);
    }
    return 0;
}
''', '-I', str(ROOT / 'tests/host/expansion_stubs'), '-I', str(ROOT / 'src/drivers'),
          '-I', str(ROOT / 'src/services'), '-fsanitize=address,undefined', '-no-pie',
          str(ROOT / 'src/drivers/mcp23017_matrix.c'), str(ROOT / 'src/drivers/mcp23017.c'))
