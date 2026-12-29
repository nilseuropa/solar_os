#pragma once

#include "esp_err.h"
#include "services/solar_os_memory.h"
#include "services/solar_os_path_limits.h"

#define SOLAR_OS_APP_ARG_MAX 12
#define SOLAR_OS_APP_ARGS_CAPACITY (2U * SOLAR_OS_STORAGE_LONG_PATH_MAX + 512U)
#define SOLAR_OS_APP_ARG_LEN 160

typedef struct {
    char *heap;
    int argc;
    uint16_t cwd_offset;
    uint16_t offsets[SOLAR_OS_APP_ARG_MAX];
    char small[SOLAR_OS_APP_ARG_LEN];
} solar_os_arguments_t;

esp_err_t solar_os_arguments_measure(int argc, const char *const *argv, size_t *bytes);
/* Set an initialized block. Source strings may be borrowed from its old value. */
esp_err_t solar_os_arguments_set(solar_os_arguments_t *args, int argc, const char *const *argv,
                                 const char *cwd, solar_os_memory_class_t memory);
void solar_os_arguments_clear(solar_os_arguments_t *args);

static inline const char *solar_os_arguments_get(const solar_os_arguments_t *args, int index)
{
    if (index < 0 || index >= args->argc) return NULL;
    return (args->heap != NULL ? args->heap : args->small) + args->offsets[index];
}

static inline const char *solar_os_arguments_cwd(const solar_os_arguments_t *args)
{
    return (args->heap != NULL ? args->heap : args->small) + args->cwd_offset;
}
