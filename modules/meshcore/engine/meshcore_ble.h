#pragma once

#include "solar_os_meshcore_ble.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t solar_os_meshcore_ble_start(const uint8_t bda[6], uint8_t addr_type,
                                      bool pin_supplied, uint32_t pin,
                                      const char *owner);
void solar_os_meshcore_ble_loop_once(void);
void solar_os_meshcore_ble_cancel(void);
void solar_os_meshcore_ble_stop(void);
void solar_os_meshcore_ble_note_stack_watermark(uint32_t bytes);

#ifdef __cplusplus
}
#endif
