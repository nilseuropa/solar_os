#pragma once
#include "solar_os_native_service_abi.h"

#define SOLAR_OS_NATIVE_PLUMB_SERVICE "plumb"
#define SOLAR_OS_NATIVE_PLUMB_ABI 1U

typedef struct {
    uint32_t abi_version, struct_size;
    /* Signal the dispatcher: stage a complete drop message (the /.plumb
     * grammar, doc/design/plumb.md) from `sender` and wake the consumer.
     * Routing, delivery, and target launches stay centralized; the
     * dispatcher sleeps between signalled requests. Returns the native
     * status; SOLAR_OS_NATIVE_OK means the request is queued. */
    int (*post)(const char *sender, const char *message, size_t length);
} solar_os_native_plumb_api_v1_t;
