#pragma once

#include "platform.h"
#include "solar_os_meshcore.h"
#include "solar_os_meshcore_ble.h"
#include "solar_os_meshcore_instances.h"
#include "solar_os_meshcore_stream.h"
#include "solar_os_native_library_abi.h"

#define SOLAR_OS_MESHCORE_LIBRARY_ID "meshcore"
#define SOLAR_OS_MESHCORE_LIBRARY_ABI 1U

typedef struct solar_os_meshcore_library_v1 {
    uint32_t abi_version, struct_size;
    int (*prepare)(const solar_os_meshcore_port_v1_t *port);
    esp_err_t (*init)(void);
    esp_err_t (*bind)(unsigned kind, int argc, const char *const *argv);
    void (*poll)(unsigned kind);
    void (*cancel)(unsigned kind);
    void (*stop)(unsigned kind);
    esp_err_t (*begin)(unsigned kind, solar_os_messaging_provider_id_t id, void **scope);
    void (*end)(void *scope);
#define MESHCORE_CALL(group, result, name, params, args, fallback) result (*call_##name) params;
#include "api_calls.inc"
#undef MESHCORE_CALL
} solar_os_meshcore_library_v1_t;
