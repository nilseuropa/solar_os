#pragma once

#include "solar_os_meshcore.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t solar_os_meshcore_init(void);
esp_err_t solar_os_meshcore_start(const char *radio,
                                  const char *profile,
                                  const char *owner);
void solar_os_meshcore_loop_once(void);
void solar_os_meshcore_note_stack_watermark(uint32_t bytes);
void solar_os_meshcore_stop(void);

#ifdef __cplusplus
}
#endif
