#pragma once
#include "solar_os_native_service_abi.h"

#define SOLAR_OS_NATIVE_PLUMB_SERVICE "plumb"
#define SOLAR_OS_NATIVE_PLUMB_ABI 1U

/* One handoff request: every field is optional except one of to/url/path. */
typedef struct {
    const char *to;
    const char *url;
    const char *path;
    const char *wdir;
    const char *position;
    const char *body;
    size_t body_length;
    bool focus;
} solar_os_native_plumb_request_v1_t;

typedef struct {
    char target[11];
    int verdict; /* a solar_os_plumb_verdict_t value */
} solar_os_native_plumb_result_v1_t;

typedef struct {
    uint32_t abi_version, struct_size;
    /* Dispatch one handoff synchronously: resolve the destination through
     * the routing tables, arrange the handoff (stage the target's open
     * file or launch it), and return the verdict in `result`. Runs in the
     * session scheduler while the plumb job is running. A cached table
     * returns INVALID_STATE after the job stops. */
    int (*dispatch)(const solar_os_native_plumb_request_v1_t *request,
        solar_os_native_plumb_result_v1_t *result);
} solar_os_native_plumb_api_v1_t;
