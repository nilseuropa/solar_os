#pragma once

#include "solar_os_messaging.h"

/* Atomically stop dispatch for a quiescent class with module-owned contexts.
 * On success the caller can destroy its contexts, without removal callbacks. */
esp_err_t solar_os_messaging_class_detach_all(const solar_os_messaging_provider_class_t *provider_class);
