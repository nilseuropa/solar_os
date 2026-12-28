#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

/* Silergy SY6970 buck charger with power path (T-Deck Max). Register map
 * and field encodings follow the SY6970 Rev.0.1 datasheet; the map is
 * BQ2589x-compatible for the registers this driver touches, but the part
 * identity (REG14 PN=001) and the maximum fast-charge current differ. */
#define SY6970_INPUT_CURRENT_MIN_MA 100U
#define SY6970_INPUT_CURRENT_MAX_MA 3250U
#define SY6970_INPUT_CURRENT_STEP_MA 50U
#define SY6970_CHARGE_CURRENT_MIN_MA 0U
#define SY6970_CHARGE_CURRENT_MAX_MA 5056U
#define SY6970_CHARGE_CURRENT_STEP_MA 64U
#define SY6970_CHARGE_VOLTAGE_MIN_MV 3840U
#define SY6970_CHARGE_VOLTAGE_MAX_MV 4608U
#define SY6970_CHARGE_VOLTAGE_STEP_MV 16U

#define SY6970_PART_NUMBER 1U

typedef struct {
    esp_err_t (*read)(void *ctx, uint8_t reg, uint8_t *data, size_t len);
    esp_err_t (*write)(void *ctx, uint8_t reg, const uint8_t *data, size_t len);
    void *ctx;
} sy6970_io_t;

typedef enum {
    SY6970_CHARGE_STATE_NONE,
    SY6970_CHARGE_STATE_PRECHARGE,
    SY6970_CHARGE_STATE_FAST,
    SY6970_CHARGE_STATE_DONE,
} sy6970_charge_state_t;

typedef struct {
    bool enabled;
    bool input_present;
    bool power_good;
    sy6970_charge_state_t state;
    uint16_t input_current_limit_ma;
    uint16_t charge_current_ma;
    uint16_t charge_voltage_mv;
    uint8_t fault;
} sy6970_status_t;

typedef struct {
    sy6970_io_t io;
    bool initialized;
    uint8_t part_number;
    uint8_t revision;
} sy6970_t;

esp_err_t sy6970_init(sy6970_t *device, const sy6970_io_t *io);
esp_err_t sy6970_deinit(sy6970_t *device);
/* Also reads REG0C. On the BQ2589x that clears the latched faults; treat this
 * chip the same way. */
esp_err_t sy6970_read_status(sy6970_t *device, sy6970_status_t *status);
/* Reads the status register alone and leaves the faults for read_status. */
esp_err_t sy6970_read_input_present(sy6970_t *device, bool *present);
esp_err_t sy6970_set_enabled(sy6970_t *device, bool enabled);
esp_err_t sy6970_set_input_current_limit(sy6970_t *device,
                                         uint16_t current_ma);
esp_err_t sy6970_set_charge_current(sy6970_t *device, uint16_t current_ma);
esp_err_t sy6970_set_charge_voltage(sy6970_t *device, uint16_t voltage_mv);
/* Absolute VINDPM threshold (REG0D): 3.9 V minimum, 100 mV steps. */
esp_err_t sy6970_set_input_voltage_limit(sy6970_t *device, uint16_t voltage_mv);
/* BATFET off (REG09 BATFET_DIS): power path off, board loses power. */
esp_err_t sy6970_power_off(sy6970_t *device);
