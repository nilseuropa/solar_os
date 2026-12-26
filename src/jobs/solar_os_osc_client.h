#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "solar_os_osc.h"
#include "solar_os_parameters.h"

#define SOLAR_OS_OSC_REMOTE_PEER_MAX 4U

typedef enum {
    SOLAR_OS_OSC_REMOTE_BINDING,
    SOLAR_OS_OSC_REMOTE_STREAM,
    SOLAR_OS_OSC_REMOTE_PARAMETER,
    SOLAR_OS_OSC_REMOTE_PARAMETER_NORMALIZED,
    SOLAR_OS_OSC_REMOTE_RECORD,
} solar_os_osc_remote_kind_t;

typedef struct {
    char ip[16];
    uint16_t port;
    bool tcp;
    solar_os_osc_remote_kind_t kind;
    char source[SOLAR_OS_PARAMETER_PATH_MAX];
    char address[SOLAR_OS_OSC_ADDRESS_MAX];
    uint32_t interval_ms;
    float delta;
    bool send_always;
    int32_t edge;
    uint32_t layout;
} solar_os_osc_remote_config_t;

typedef struct {
    uint32_t id;
    uint32_t remote_id;
    solar_os_osc_remote_config_t config;
    bool active;
    bool removing;
    esp_err_t last_error;
} solar_os_osc_remote_info_t;

/* Snapshot of a runtime outgoing subscription served by the local job. */
typedef struct {
    uint32_t id;
    char ip[16];
    uint16_t port;
    bool tcp;
    solar_os_osc_source_t source_type;
    solar_os_osc_value_t value_type;
    char source[SOLAR_OS_PARAMETER_PATH_MAX];
    char address[SOLAR_OS_OSC_ADDRESS_MAX];
    uint32_t interval_ms;
    float delta;
    bool send_always;
    solar_os_osc_edge_t edge;
    uint32_t sent;
    bool source_available;
    esp_err_t last_error;
} solar_os_osc_served_info_t;

bool solar_os_osc_job_served_subscription_at(size_t index, solar_os_osc_served_info_t *info);

/* The running OSC job owns the subscription and its socket until removal
 * or job stop. Requests are queued for the worker and may be pending. */
esp_err_t solar_os_osc_job_subscribe(const solar_os_osc_remote_config_t *config, uint32_t *id);
esp_err_t solar_os_osc_job_unsubscribe(uint32_t id);
bool solar_os_osc_job_subscription_get(uint32_t id, solar_os_osc_remote_info_t *info);
bool solar_os_osc_job_subscription_at(size_t index, solar_os_osc_remote_info_t *info);
const char *solar_os_osc_remote_kind_name(solar_os_osc_remote_kind_t kind);
