#pragma once

#include <stdint.h>
#include "esp_err.h"

struct solar_os_meshcore_library_v1;

typedef struct {
    uint32_t lease;
    const struct solar_os_meshcore_library_v1 *api;
} solar_os_meshcore_library_t;

esp_err_t solar_os_meshcore_worker_open(solar_os_meshcore_library_t *worker, unsigned kind,
                                       int argc, const char *const *argv);
void solar_os_meshcore_worker_poll(const solar_os_meshcore_library_t *worker, unsigned kind);
void solar_os_meshcore_worker_close(solar_os_meshcore_library_t *worker, unsigned kind);
