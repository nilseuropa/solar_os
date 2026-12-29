#pragma once

#include "solar_os_native_service_abi.h"
#include "solar_os_native_messages_abi.h"

#define SOLAR_OS_NATIVE_MESHCORE_RADIO_SERVICE "meshcore.radio"
#define SOLAR_OS_NATIVE_MESHCORE_RADIO_ABI 1U
#define SOLAR_OS_NATIVE_MESHCORE_BLE_SERVICE "meshcore.ble"
#define SOLAR_OS_NATIVE_MESHCORE_BLE_ABI 1U

#define SOLAR_OS_MESHCORE_NAME_MAX 31U
#define SOLAR_OS_MESHCORE_GROUP_CAPACITY 8U
#define SOLAR_OS_MESHCORE_GROUP_NAME_MAX 24U
#define SOLAR_OS_MESHCORE_PUBLIC_GROUP "Public"
#define SOLAR_OS_MESHCORE_PRIVATE_KEY_HEX_LEN 129U
#define SOLAR_OS_MESHCORE_PUBLIC_KEY_HEX_LEN 65U

typedef enum {
    SOLAR_OS_MESHCORE_ADVERT_ZERO = 0,
    SOLAR_OS_MESHCORE_ADVERT_FLOOD,
} solar_os_meshcore_advert_t;

typedef struct {
    uint32_t id;
    bool builtin;
    bool enabled;
    char name[SOLAR_OS_MESHCORE_GROUP_NAME_MAX + 1U];
} solar_os_meshcore_channel_t;

typedef struct {
    bool initialized;
    bool running;
    bool context_in_psram;
    bool identity_set;
    bool public_channel_enabled;
    char name[SOLAR_OS_MESHCORE_NAME_MAX + 1U];
    char public_key_hex[SOLAR_OS_MESHCORE_PUBLIC_KEY_HEX_LEN];
    char radio[20];
    char profile[24];
    size_t channels;
    size_t contacts_loaded;
    size_t packet_pool_free;
    uint32_t transmitted;
    uint32_t received;
    uint32_t send_errors;
    uint32_t receive_errors;
    uint32_t adverts_received;
    uint32_t adverts_sent;
    uint32_t direct_received;
    uint32_t group_received;
    uint32_t acknowledgements;
    uint32_t retries;
    uint32_t duplicate_direct;
    uint32_t duplicate_flood;
    uint32_t stack_watermark_bytes;
    uint32_t generation;
    int32_t last_error;
} solar_os_meshcore_status_t;

typedef enum {
    SOLAR_OS_MESHCORE_BLE_STOPPED = 0,
    SOLAR_OS_MESHCORE_BLE_CONNECTING,
    SOLAR_OS_MESHCORE_BLE_PAIRING,
    SOLAR_OS_MESHCORE_BLE_SYNCING,
    SOLAR_OS_MESHCORE_BLE_ONLINE,
    SOLAR_OS_MESHCORE_BLE_BACKOFF,
} solar_os_meshcore_ble_state_t;

typedef struct {
    bool running;
    bool connected;
    bool encrypted;
    bool bonded;
    bool pin_supplied;
    uint8_t bda[6];
    uint8_t addr_type;
    uint16_t mtu;
    uint8_t protocol_version;
    uint8_t firmware_code;
    size_t contacts;
    size_t contacts_seen;
    size_t contacts_skipped;
    uint16_t companion_contact_capacity;
    size_t channels;
    uint32_t received;
    uint32_t transmitted;
    uint32_t reconnects;
    uint32_t errors;
    uint32_t stack_watermark_bytes;
    int32_t last_error;
    solar_os_meshcore_ble_state_t state;
    char device[41];
    char model[41];
    char version[21];
    char build[13];
    char detail[80];
} solar_os_meshcore_ble_status_t;

/* The provider ID comes from the messaging registry. Zero selects the default
 * or the sole instance for the requested transport. The messaging service
 * configures providers and owns their settings and lifecycle. Set the provider
 * cursor to zero before enumeration. Identity and name outputs require the
 * declared maximum capacity, including the terminator. Channels returns the
 * number copied. The private identity export is for explicit backup. */
typedef struct {
    uint32_t abi_version, struct_size;
    bool (*provider_next)(solar_os_messaging_provider_id_t *cursor, solar_os_messaging_provider_status_t *status);
    int (*status)(solar_os_messaging_provider_id_t provider, solar_os_meshcore_status_t *status);
    int (*identity_generate)(solar_os_messaging_provider_id_t provider, bool replace_existing);
    int (*identity_import)(solar_os_messaging_provider_id_t provider, const char *private_key_hex);
    int (*identity_public)(solar_os_messaging_provider_id_t provider, char *out, size_t capacity);
    int (*identity_export_private)(solar_os_messaging_provider_id_t provider, char *out, size_t capacity);
    int (*get_name)(solar_os_messaging_provider_id_t provider, char *out, size_t capacity);
    int (*set_name)(solar_os_messaging_provider_id_t provider, const char *name);
    int (*channels)(solar_os_messaging_provider_id_t provider, solar_os_meshcore_channel_t *out,
                    size_t capacity, size_t *count);
    int (*channel_add)(solar_os_messaging_provider_id_t provider, const char *name, const char *base64_psk);
    int (*channel_remove)(solar_os_messaging_provider_id_t provider, const char *name);
    int (*channel_public_set)(solar_os_messaging_provider_id_t provider, bool enabled);
    int (*advertise)(solar_os_messaging_provider_id_t provider, solar_os_meshcore_advert_t mode);
} solar_os_native_meshcore_radio_api_v1_t;

typedef struct {
    uint32_t abi_version, struct_size;
    bool (*provider_next)(solar_os_messaging_provider_id_t *cursor, solar_os_messaging_provider_status_t *status);
    int (*status)(solar_os_messaging_provider_id_t provider, solar_os_meshcore_ble_status_t *status);
    const char *(*state_name)(solar_os_meshcore_ble_state_t state);
} solar_os_native_meshcore_ble_api_v1_t;

#define SOLAR_OS_NATIVE_MESHCORE_HOST_SERVICE "meshcore.host"
#define SOLAR_OS_NATIVE_MESHCORE_HOST_ABI 1U
struct solar_os_meshcore_port_v1;

/* Adapter for the matching SolarOS SDK. The module checks the port's
 * ABI, size, and SDK layout before using it. */
typedef struct {
    uint32_t abi_version, struct_size;
    const struct solar_os_meshcore_port_v1 *(*get_port)(void);
} solar_os_native_meshcore_host_api_v1_t;
