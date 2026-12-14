#pragma once
#include "solar_os_messaging.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { SOLAR_OS_MESHCORE_BACKEND_RADIO = 1, SOLAR_OS_MESHCORE_BACKEND_BLE = 2 };
esp_err_t solar_os_meshcore_instances_init(void);
/* A nonzero ID selects an exact messaging instance of the requested backend.
 * Zero preserves the default/sole-instance resolution. */
esp_err_t solar_os_meshcore_instance_begin(unsigned kind, solar_os_messaging_provider_id_t id, void **lease);
void solar_os_meshcore_legacy_end(void *lease);

void solar_os_meshcore_instances_cancel(unsigned kind);
bool solar_os_meshcore_instances_next(unsigned kind, solar_os_messaging_provider_id_t *cursor,
    solar_os_messaging_provider_status_t *status);

#ifdef __cplusplus
}
#endif
