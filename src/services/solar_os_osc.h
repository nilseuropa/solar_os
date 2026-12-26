#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#include "solar_os_native_osc_abi.h"

typedef solar_os_native_osc_binding_config_v1_t solar_os_osc_binding_config_t;
/* last_error uses esp_err_t codes within the Core registry. */
typedef solar_os_native_osc_binding_info_v1_t solar_os_osc_binding_info_t;
typedef solar_os_native_osc_dispatch_result_v1_t solar_os_osc_dispatch_result_t;

esp_err_t solar_os_osc_bind(const solar_os_osc_binding_config_t *config,
                            uint32_t *binding_id);
esp_err_t solar_os_osc_unbind(const char *name);
esp_err_t solar_os_osc_clear(void);
/* Release receive writers on worker shutdown without deleting bindings.
 * Failed closes remain reachable for a later cleanup retry. */
esp_err_t solar_os_osc_receive_release(void);
size_t solar_os_osc_binding_count(void);
bool solar_os_osc_binding_get(size_t index, solar_os_osc_binding_info_t *info);
bool solar_os_osc_binding_due(const solar_os_osc_binding_info_t *info,
                              uint64_t now_ms);
void solar_os_osc_sample_prepare(solar_os_osc_binding_info_t *info,
    uint64_t now_ms, float value, bool *send, bool *send_integer);
esp_err_t solar_os_osc_binding_prepare(uint32_t id,
                                       uint64_t now_ms,
                                       float value,
                                       bool *send,
                                       bool *send_integer);
void solar_os_osc_binding_note_error(uint32_t id,
                                     uint64_t now_ms,
                                     esp_err_t error,
                                     bool send_error);
void solar_os_osc_binding_note_sent(uint32_t id, uint64_t now_ms);
void solar_os_osc_bindings_resend_scalars(void);

esp_err_t solar_os_osc_dispatch_packet(
    const uint8_t *packet,
    size_t packet_len,
    solar_os_osc_dispatch_result_t *result);
/* Answer a standalone registry query. ESP_ERR_NOT_FOUND means this is an
 * ordinary OSC packet. A query for an absent entry returns a header-only
 * response. The reply may reuse the request buffer. */
esp_err_t solar_os_osc_query_packet(const uint8_t *packet, size_t packet_len,
                                    uint8_t *reply, size_t reply_capacity,
                                    size_t *reply_len);

typedef enum {
    SOLAR_OS_OSC_QUERY_NODE,
    SOLAR_OS_OSC_QUERY_STREAMS,
    SOLAR_OS_OSC_QUERY_PARAMETERS,
    SOLAR_OS_OSC_QUERY_BINDINGS,
    SOLAR_OS_OSC_QUERY_SUBSCRIPTIONS,
    SOLAR_OS_OSC_QUERY_RECORDS,
} solar_os_osc_query_kind_t;

typedef struct {
    char type;
    union {
        int32_t integer;
        int64_t integer64;
        const char *string;
        float real;
    };
} solar_os_osc_query_arg_t;

#define SOLAR_OS_OSC_QUERY_REPLY_ARGS 26U
typedef struct {
    solar_os_osc_query_arg_t args[SOLAR_OS_OSC_QUERY_REPLY_ARGS];
    size_t count;
} solar_os_osc_query_reply_t;

/* Typed standalone messages used by the management protocol and diagnostics.
 * Strings borrow the packet; the decoder validates the complete message. */
esp_err_t solar_os_osc_message_encode(const char *address,
    const solar_os_osc_query_arg_t *args, size_t count, uint8_t *packet,
    size_t capacity, size_t *bytes);
esp_err_t solar_os_osc_message_decode(const uint8_t *packet, size_t bytes,
    const char **address, const char **types, solar_os_osc_query_reply_t *message);
bool solar_os_osc_address_valid(const char *address);
bool solar_os_osc_management_address(const char *address);
esp_err_t solar_os_osc_parameter_read(const char *path, bool normalized, float *value);
bool solar_os_osc_binding_find(const char *name, solar_os_osc_binding_info_t *info);

#define SOLAR_OS_OSC_PARAMETER_GET "/solaros/request/parameter/get"
#define SOLAR_OS_OSC_PARAMETER_SET "/solaros/request/parameter/set"
#define SOLAR_OS_OSC_PARAMETER_REPLY "/solaros/reply/parameter"
#define SOLAR_OS_OSC_SUBSCRIBE "/solaros/request/subscribe"
#define SOLAR_OS_OSC_RENEW "/solaros/request/renew"
#define SOLAR_OS_OSC_UNSUBSCRIBE "/solaros/request/unsubscribe"
#define SOLAR_OS_OSC_SUBSCRIPTION_REPLY "/solaros/reply/subscription"
#define SOLAR_OS_OSC_QUERY_SUBSCRIPTION_PATH "/solaros/query/subscriptions"
#define SOLAR_OS_OSC_REPLY_SUBSCRIPTION_PATH "/solaros/reply/subscriptions"
#define SOLAR_OS_OSC_SUBSCRIPTION_MAX 16U
#define SOLAR_OS_OSC_LEASE_MS 15000U
/* Record layouts select schema fields in their declared order. An omitted
 * layout defaults to all fields, source uptime, validity and UTC timetag. */
#define SOLAR_OS_OSC_RECORD_FIELDS 0xffffu
#define SOLAR_OS_OSC_RECORD_TIME_ARG (1u<<16)
#define SOLAR_OS_OSC_RECORD_TIMETAG (1u<<17)
#define SOLAR_OS_OSC_RECORD_VALIDITY (1u<<18)
#define SOLAR_OS_OSC_RECORD_DEFAULT (SOLAR_OS_OSC_RECORD_TIME_ARG | SOLAR_OS_OSC_RECORD_TIMETAG | SOLAR_OS_OSC_RECORD_VALIDITY)
#define SOLAR_OS_OSC_RECORD_EXPLICIT (1u<<30)
#define SOLAR_OS_OSC_RECORD_OPTIONS (SOLAR_OS_OSC_RECORD_FIELDS | SOLAR_OS_OSC_RECORD_DEFAULT | SOLAR_OS_OSC_RECORD_EXPLICIT)

typedef struct {
    uint64_t time_ms;
    char peer[16];
    uint16_t port;
    size_t bytes;
    uint8_t packet[SOLAR_OS_OSC_PACKET_MAX];
} solar_os_osc_observation_t;
/* A single bounded diagnostic tap, independent of packet dispatch. */
esp_err_t solar_os_osc_monitor_start(void);
void solar_os_osc_monitor_stop(void);
bool solar_os_osc_monitor_read(solar_os_osc_observation_t *observation, uint32_t *dropped);
void solar_os_osc_monitor_packet(const uint8_t *packet, size_t bytes,
    const char *peer, uint16_t port, uint64_t time_ms);

/* Query replies borrow strings from the received packet. A different reply
 * address or correlation ID returns ESP_ERR_NOT_FOUND. */
esp_err_t solar_os_osc_query_request(solar_os_osc_query_kind_t kind, int32_t request_id,
                                    int32_t index, const char *name, uint8_t *packet,
                                    size_t capacity, size_t *bytes);
esp_err_t solar_os_osc_query_reply(solar_os_osc_query_kind_t kind, int32_t request_id,
                                  const uint8_t *packet, size_t bytes,
                                  solar_os_osc_query_reply_t *reply);
esp_err_t solar_os_osc_encode_float(const char *address,
                                    float value,
                                    uint8_t *packet,
                                    size_t packet_capacity,
                                    size_t *packet_len);
esp_err_t solar_os_osc_encode_floats(const char *address,
                                     const float *values, size_t count,
                                     uint8_t *packet, size_t packet_capacity,
                                     size_t *packet_len);
esp_err_t solar_os_osc_encode_int(const char *address,
                                  int32_t value,
                                  uint8_t *packet,
                                  size_t packet_capacity,
                                  size_t *packet_len);

const char *solar_os_osc_source_name(solar_os_osc_source_t source);
const char *solar_os_osc_value_name(solar_os_osc_value_t value);
const char *solar_os_osc_edge_name(solar_os_osc_edge_t edge);
