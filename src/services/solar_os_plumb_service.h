#pragma once

#include "solar_os_config.h"
#include "solar_os_plumb.h"

#if SOLAR_OS_PACKAGE_JOB_PLUMB
#include "solar_os.h"
extern const solar_os_job_t solar_os_plumb_job;
bool solar_os_plumb_service_active(void);
bool solar_os_plumb_service_key(uint8_t key);
int solar_os_plumb_service_dispatch(const solar_os_plumb_request_v1_t *request,
    solar_os_plumb_result_v1_t *result);
const char *solar_os_plumb_service_message(int status, const solar_os_plumb_result_v1_t *result);
/* Read and consume a staged request only for a configured open-directory
 * target. The caller releases returned workspace with solar_os_memory_free. */
solar_os_plumb_workspace_t *solar_os_plumb_service_take_open(const char *target);
#else
static inline bool solar_os_plumb_service_active(void) { return false; }
static inline bool solar_os_plumb_service_key(uint8_t key) { (void)key; return false; }
#endif
