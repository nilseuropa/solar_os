#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#define EPD_PARALLEL_SIGNAL_COUNT 15U
#define EPD_PARALLEL_PROFILE_BYTES 8192U
#define EPD_PARALLEL_MAX_RUNS 32U
#define EPD_PARALLEL_MAX_PHASES 128U
#define EPD_PARALLEL_DMA_ALIGNMENT 64U
#define EPD_PARALLEL_DMA_MAX_BYTES (16U * 1024U * 1024U)

typedef struct {
    uint16_t samples, word;
} epd_parallel_run_t;

typedef struct {
    epd_parallel_run_t runs[EPD_PARALLEL_MAX_RUNS];
    size_t count, samples;
} epd_parallel_sequence_t;

typedef struct {
    uint8_t phases[EPD_PARALLEL_MAX_PHASES][4];
    size_t count;
} epd_parallel_waveform_t;

typedef struct {
    uint16_t width, height;
    uint32_t sample_hz;
    uint16_t power_timeout_ms, vcom_settle_ms, power_off_ms;
    uint16_t pixel_word;
    uint8_t pixel_low, pixel_high;
    bool first_pixel_msb, reverse_x, reverse_y;
    epd_parallel_sequence_t frame_start, row_start, row_end, frame_end;
    epd_parallel_waveform_t recovery, update;
    size_t max_transfer_bytes;
} epd_parallel_profile_t;

esp_err_t epd_parallel_profile_parse(const char *json, size_t size, epd_parallel_profile_t *profile);

/* Images are row-packed, black = 1, leftmost pixel in bit 0. A NULL previous
 * image selects the recovery waveform. Output includes zero idle padding. */
size_t epd_parallel_encode(const epd_parallel_profile_t *profile,
                           const uint8_t *previous, const uint8_t *image,
                           uint16_t *samples);
