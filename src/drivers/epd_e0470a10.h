#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define EPD_E0470A10_WIDTH 684
#define EPD_E0470A10_HEIGHT 1216
#define EPD_E0470A10_STRIDE (EPD_E0470A10_WIDTH / 2)
#define EPD_E0470A10_FRAME_BYTES ((size_t)EPD_E0470A10_STRIDE * EPD_E0470A10_HEIGHT)

typedef struct epd_e0470a10 epd_e0470a10_t;
typedef struct {
    int data[8];
    int xcl, xstl, xle, xoe, ckv, spv, mode, vcom_enable;
    int vcom_mv;
    void *context;
    esp_err_t (*logic_power)(void *, bool);
    esp_err_t (*read_register)(void *, uint8_t, uint8_t *);
    esp_err_t (*write_register)(void *, uint8_t, uint8_t);
} epd_e0470a10_config_t;

typedef enum {
    EPD_E0470A10_DU,
    EPD_E0470A10_GC16,
    EPD_E0470A10_GL16,
} epd_e0470a10_mode_t;

/* The caller serializes access and owns the callback context. */
esp_err_t epd_e0470a10_create(const epd_e0470a10_config_t *config, epd_e0470a10_t **out);
esp_err_t epd_e0470a10_refresh(epd_e0470a10_t *panel, const uint8_t *frame,
                              epd_e0470a10_mode_t mode, int temperature_c);
/* Hold the PMIC input supply in standby briefly for a voltage measurement. */
esp_err_t epd_e0470a10_probe_input(epd_e0470a10_t *panel);
esp_err_t epd_e0470a10_shutdown(epd_e0470a10_t *panel);
esp_err_t epd_e0470a10_destroy(epd_e0470a10_t *panel);

#ifdef __cplusplus
}
#endif
