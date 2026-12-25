/* Plumb service: device-side adapters binding the plumb core to the fs
 * service, the session registry and the shell launch path. There is no
 * resident service and no polling: every handoff runs on demand in the
 * caller's context through solar_os_plumb_dispatch(). */

#pragma once

#include "solar_os_plumb.h"

/* The singleton dispatcher binding (NULL until storage is up). */
solar_os_plumb_t *solar_os_plumb_service(void);
