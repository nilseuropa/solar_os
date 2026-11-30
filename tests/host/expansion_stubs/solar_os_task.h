#pragma once

#include <stdint.h>
#include "freertos/task.h"
#include "solar_os_native_task_admission_abi.h"

#define tskIDLE_PRIORITY 0U
#define tskNO_AFFINITY (-1)
#define pdPASS 1

void vTaskDelete(void *handle);
int solar_os_task_create_pinned_internal(void (*task)(void *), const char *name,
                                        uint32_t stack, void *args,
                                        unsigned priority, void **handle,
                                        int core, solar_os_task_role_t role);
