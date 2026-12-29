#pragma once
#include "solar_os_native_service_abi.h"

#define SOLAR_OS_NATIVE_SAVED_CONFIG_SERVICE "settings.blob"
#define SOLAR_OS_NATIVE_SAVED_CONFIG_ABI 1U
#define SOLAR_OS_NATIVE_SAVED_CONFIG_MAX 16384U

typedef bool (*solar_os_native_saved_config_validate_fn)(const void *bytes, size_t size);

/* Access a named checked blob in mounted storage. A handle keeps the selected
 * volume for its lifetime. Names are up to 15 ASCII letters, digits, or '_'.
 * Loading can migrate the legacy "settings" blob from the matching NVS
 * namespace. Validation runs synchronously on the calling task and is never
 * retained. A rejected record is not migrated. */
typedef struct {
    uint32_t abi_version, struct_size;
    int (*open)(const char *name, solar_os_native_handle_t *config);
    int (*load)(solar_os_native_handle_t config, void *bytes, size_t capacity,
        size_t *size, solar_os_native_saved_config_validate_fn validate);
    int (*save)(solar_os_native_handle_t config, const void *bytes, size_t size);
    int (*close)(solar_os_native_handle_t config);
} solar_os_native_saved_config_api_v1_t;
