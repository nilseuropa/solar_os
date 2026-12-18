#pragma once

#include "driver/gpio.h"
#include "driver/parlio_tx.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "epd_parallel_waveform.h"

typedef struct {
    gpio_num_t signals[EPD_PARALLEL_SIGNAL_COUNT]; // D0..D7, XCL, XLE, XOE, XSTL, CKV, SPV, MODE
    gpio_num_t power_good;
    esp_err_t (*set_power)(void *context, bool enable);
    esp_err_t (*set_vcom)(void *context, bool enable);
    void *context;
} epd_parallel_io_t;

typedef struct {
    epd_parallel_io_t io;
    epd_parallel_profile_t profile;
    parlio_tx_unit_handle_t tx;
    SemaphoreHandle_t done;
    uint16_t *samples;
    bool enabled;
    bool power_pending;
} epd_parallel_t;

/* The caller fills in io and profile before initialization and serializes calls. */
esp_err_t epd_parallel_init(epd_parallel_t *driver);
esp_err_t epd_parallel_refresh(epd_parallel_t *driver, const uint8_t *previous, const uint8_t *image);
esp_err_t epd_parallel_deinit(epd_parallel_t *driver);
