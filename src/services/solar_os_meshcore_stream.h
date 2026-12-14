#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "solar_os_link_stream.h"
#include "solar_os_messaging_types.h"
#include "solar_os_native_meshcore_stream_abi.h"

#define SOLAR_OS_MESHCORE_STREAM_MAX SOLAR_OS_LINK_STREAM_MAX

bool solar_os_meshcore_stream_transport_active(solar_os_messaging_provider_id_t provider);

esp_err_t solar_os_meshcore_stream_create(
    const char *port,
    solar_os_endpoint_id_t endpoint_id);
esp_err_t solar_os_meshcore_stream_remove(const char *port);
size_t solar_os_meshcore_stream_count(void);
bool solar_os_meshcore_stream_get(size_t index,
                                  solar_os_meshcore_stream_status_t *status);
esp_err_t solar_os_meshcore_stream_get_status(
    const char *port,
    solar_os_meshcore_stream_status_t *status);
