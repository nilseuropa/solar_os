#pragma once

#include <stddef.h>

#include "esp_err.h"
#include "solar_os_expansion.h"

esp_err_t solar_os_tdeck_max_keyboard_attach(const char *name,
                                             const solar_os_expansion_binding_t *bindings,
                                             size_t count);
esp_err_t solar_os_tdeck_max_keyboard_detach(const char *name);
