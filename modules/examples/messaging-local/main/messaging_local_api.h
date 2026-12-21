#pragma once

#include "solar_os_native_message_provider_abi.h"

/* The shell uses the class name in "messages add local alice".
 * The library and job IDs must match their package manifests. */
#define LOCAL_CLASS_NAME "local"
#define LOCAL_LIBRARY_ID "messaging-local"
#define LOCAL_JOB_ID     "local-sync"

/* SolarOS looks for the discovery table at the start of the library API.
 * Only local-sync requests the full table and calls the two methods below.
 * Other providers can choose how their worker talks to their library. */
typedef struct {
    solar_os_native_message_provider_discovery_v1_t discovery;
    void (*set_running)(bool running);
    void (*poll)(solar_os_messaging_outbound_t *out);
} local_api_v1_t;
