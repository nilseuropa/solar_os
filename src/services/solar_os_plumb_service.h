/* Plumb service: device-side adapters binding the plumb core to the fs
 * service, the session registry and the shell launch path. The consumer
 * tick runs from the runtime loop between events. */

#pragma once

#include <stdint.h>

#include "solar_os_plumb.h"

/* The singleton service instance (never NULL once linked in). */
solar_os_plumb_t *solar_os_plumb_service(void);

/* Drain the drop directory at most every SOLAR_OS_PLUMB_POLL_INTERVAL_MS. */
void solar_os_plumb_service_poll(uint32_t now_ms);
