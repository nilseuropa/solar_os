#pragma once

#include "solar_os_native_service_abi.h"

#define SOLAR_OS_NATIVE_RADIO_SERVICE "radio"
#define SOLAR_OS_NATIVE_RADIO_ABI 1U

#define SOLAR_OS_RADIO_NAME_MAX 20
#define SOLAR_OS_RADIO_DRIVER_MAX 20
#define SOLAR_OS_RADIO_SUMMARY_MAX 48
#define SOLAR_OS_RADIO_SYNC_WORD_MAX 8
#define SOLAR_OS_RADIO_PACKET_MAX 256
#define SOLAR_OS_RADIO_PROFILE_NAME_MAX 24
#define SOLAR_OS_RADIO_OWNER_MAX 24

typedef uint32_t solar_os_radio_modulations_t;
typedef uint32_t solar_os_radio_features_t;

typedef enum {
    SOLAR_OS_RADIO_MODULATION_NONE = 0,
    SOLAR_OS_RADIO_MODULATION_FSK = 1U << 0,
    SOLAR_OS_RADIO_MODULATION_GFSK = 1U << 1,
    SOLAR_OS_RADIO_MODULATION_MSK = 1U << 2,
    SOLAR_OS_RADIO_MODULATION_GMSK = 1U << 3,
    SOLAR_OS_RADIO_MODULATION_OOK = 1U << 4,
    SOLAR_OS_RADIO_MODULATION_LORA = 1U << 5,
} solar_os_radio_modulation_t;

typedef enum {
    SOLAR_OS_RADIO_FEATURE_PACKET = 1U << 0,
    SOLAR_OS_RADIO_FEATURE_RSSI = 1U << 1,
    SOLAR_OS_RADIO_FEATURE_SNR = 1U << 2,
    SOLAR_OS_RADIO_FEATURE_TX_POWER = 1U << 3,
    SOLAR_OS_RADIO_FEATURE_CRC = 1U << 4,
    SOLAR_OS_RADIO_FEATURE_SYNC_WORD = 1U << 5,
    SOLAR_OS_RADIO_FEATURE_PREAMBLE = 1U << 6,
    SOLAR_OS_RADIO_FEATURE_VARIABLE_LENGTH = 1U << 7,
    SOLAR_OS_RADIO_FEATURE_ADDRESSING = 1U << 8,
    SOLAR_OS_RADIO_FEATURE_AES = 1U << 9,
    SOLAR_OS_RADIO_FEATURE_PROMISCUOUS = 1U << 10,
    SOLAR_OS_RADIO_FEATURE_CONTINUOUS_RX = 1U << 11,
    SOLAR_OS_RADIO_FEATURE_CONTINUOUS_TX = 1U << 12,
    SOLAR_OS_RADIO_FEATURE_RX_GAIN = 1U << 13,
    SOLAR_OS_RADIO_FEATURE_LIVE_RSSI = 1U << 14,
    SOLAR_OS_RADIO_FEATURE_FAST_TUNE = 1U << 15,
} solar_os_radio_feature_t;

/* The v1 feature enum is fixed. Test these masks in info.features and
 * use format_features() to display it, including as a single feature. */
#define SOLAR_OS_RADIO_FEATURE_RX_ACTIVITY (1U << 16)
#define SOLAR_OS_RADIO_FEATURE_TX_GUARD (1U << 17)

typedef enum {
    SOLAR_OS_RADIO_RX_GAIN_DEFAULT = 0,
    SOLAR_OS_RADIO_RX_GAIN_POWER_SAVING,
    SOLAR_OS_RADIO_RX_GAIN_BOOSTED,
    SOLAR_OS_RADIO_RX_GAIN_AUTO,
    SOLAR_OS_RADIO_RX_GAIN_G1,
    SOLAR_OS_RADIO_RX_GAIN_G2,
    SOLAR_OS_RADIO_RX_GAIN_G3,
    SOLAR_OS_RADIO_RX_GAIN_G4,
    SOLAR_OS_RADIO_RX_GAIN_G5,
    SOLAR_OS_RADIO_RX_GAIN_G6,
    SOLAR_OS_RADIO_RX_GAIN_COUNT,
} solar_os_radio_rx_gain_t;

#define SOLAR_OS_RADIO_RX_GAIN_BIT(mode) (1U << (mode))
#define SOLAR_OS_RADIO_RX_GAIN_BOOST_MODES \
    (SOLAR_OS_RADIO_RX_GAIN_BIT(SOLAR_OS_RADIO_RX_GAIN_POWER_SAVING) | \
     SOLAR_OS_RADIO_RX_GAIN_BIT(SOLAR_OS_RADIO_RX_GAIN_BOOSTED))
#define SOLAR_OS_RADIO_RX_GAIN_LNA_MODES \
    (SOLAR_OS_RADIO_RX_GAIN_BIT(SOLAR_OS_RADIO_RX_GAIN_AUTO) | \
     SOLAR_OS_RADIO_RX_GAIN_BIT(SOLAR_OS_RADIO_RX_GAIN_G1) | \
     SOLAR_OS_RADIO_RX_GAIN_BIT(SOLAR_OS_RADIO_RX_GAIN_G2) | \
     SOLAR_OS_RADIO_RX_GAIN_BIT(SOLAR_OS_RADIO_RX_GAIN_G3) | \
     SOLAR_OS_RADIO_RX_GAIN_BIT(SOLAR_OS_RADIO_RX_GAIN_G4) | \
     SOLAR_OS_RADIO_RX_GAIN_BIT(SOLAR_OS_RADIO_RX_GAIN_G5) | \
     SOLAR_OS_RADIO_RX_GAIN_BIT(SOLAR_OS_RADIO_RX_GAIN_G6))

typedef enum {
    SOLAR_OS_RADIO_STATE_UNKNOWN,
    SOLAR_OS_RADIO_STATE_SLEEP,
    SOLAR_OS_RADIO_STATE_STANDBY,
    SOLAR_OS_RADIO_STATE_RX,
    SOLAR_OS_RADIO_STATE_TX,
} solar_os_radio_state_t;

/*
 * LoRa low-data-rate optimize. Both ends of a link must agree on it, and
 * implementations draw the line in different places, so a user that has to
 * match a particular peer says which. Otherwise the driver decides.
 */
typedef enum {
    SOLAR_OS_RADIO_LOW_DATA_RATE_AUTO = 0,
    SOLAR_OS_RADIO_LOW_DATA_RATE_OFF,
    SOLAR_OS_RADIO_LOW_DATA_RATE_ON,
} solar_os_radio_low_data_rate_t;

typedef struct {
    uint32_t frequency_hz;
    solar_os_radio_modulation_t modulation;
    uint32_t bitrate_bps;
    uint32_t deviation_hz;
    uint32_t rx_bandwidth_hz;
    uint8_t spreading_factor;
    uint8_t coding_rate_denominator;
    uint16_t preamble_len;
    uint8_t sync_word_len;
    uint8_t sync_word[SOLAR_OS_RADIO_SYNC_WORD_MAX];
    int8_t tx_power_dbm;
    bool crc_enabled;
    bool variable_length;
    uint16_t payload_length;
    bool has_node_id;
    uint8_t node_id;
    bool has_network_id;
    uint8_t network_id;
    /* Appended in former tail padding; zero preserves the driver's default. */
    uint8_t rx_gain;
    /* The last byte of former tail padding. */
    uint8_t low_data_rate; /* solar_os_radio_low_data_rate_t */
} solar_os_radio_config_t;

typedef struct {
    solar_os_radio_state_t state;
    solar_os_radio_config_t config;
    bool has_rssi;
    int16_t rssi_dbm;
    bool has_snr;
    int16_t snr_db;
} solar_os_radio_status_t;

typedef struct {
    size_t len;
    uint8_t data[SOLAR_OS_RADIO_PACKET_MAX];
    bool has_source;
    uint16_t source;
    bool has_destination;
    uint16_t destination;
    bool has_rssi;
    int16_t rssi_dbm;
    bool has_snr;
    int16_t snr_db;
    bool crc_ok;
} solar_os_radio_packet_t;

typedef enum {
    SOLAR_OS_RADIO_ACTIVITY_UNKNOWN = 0,
    SOLAR_OS_RADIO_ACTIVITY_CLEAR,
    SOLAR_OS_RADIO_ACTIVITY_BUSY,
} solar_os_radio_activity_state_t;

/* Observations of the configured receiver. CLEAR describes detected
 * reception only. since_us uses time.now_us at observation, with polling
 * latency. Compare sequence only within one lease and configuration.
 * A detected gap or ambiguous ordering sets lost and invalidates earlier
 * observations. packet_sequence identifies the observed BUSY interval of
 * this packet, or zero when absent or uncertain. */
typedef struct {
    int64_t since_us;
    uint32_t sequence;
    uint32_t packet_sequence;
    solar_os_radio_activity_state_t state;
    bool lost;
} solar_os_radio_activity_t;

typedef struct {
    int64_t latest_start_us; /* Exclusive time.now_us deadline for submitting SetTx to SPI. */
    uint32_t clear_sequence; /* Last CLEAR from receive_activity on this lease. */
    uint32_t timeout_ms;     /* Completion timeout after submitting the command. */
} solar_os_radio_tx_guard_t;

typedef enum {
    SOLAR_OS_RADIO_TX_NOT_STARTED = 0,
    SOLAR_OS_RADIO_TX_UNCERTAIN,
    SOLAR_OS_RADIO_TX_DONE,
} solar_os_radio_tx_outcome_t;

typedef struct {
    char name[SOLAR_OS_RADIO_NAME_MAX];
    char driver[SOLAR_OS_RADIO_DRIVER_MAX];
    char summary[SOLAR_OS_RADIO_SUMMARY_MAX];
    solar_os_radio_modulations_t modulations;
    solar_os_radio_features_t features;
    uint32_t rx_gain_modes;
    size_t max_packet_len;
    bool claimed;
    char owner[SOLAR_OS_RADIO_OWNER_MAX];
} solar_os_radio_info_t;

typedef struct {
    char name[SOLAR_OS_RADIO_PROFILE_NAME_MAX];
    bool builtin;
    solar_os_radio_config_t config;
} solar_os_radio_profile_t;

/* Records contain copies from the Core radio registry. Observe status or RSSI
 * by device name while another client holds a lease. Claim a device before
 * configuring it, retuning it, or transferring data. Serialize operations
 * on a single lease and close it when finished.
 *
 * Radio profiles share the built-in and saved profiles used by the shell.
 * Apply a profile within a lease. A saved profile copies the radio's current
 * settings. Profile list capacity is measured in records. */
typedef struct {
    uint32_t abi_version, struct_size;
    size_t (*count)(void);
    int (*info)(size_t index, solar_os_radio_info_t *info);
    int (*find)(const char *name, solar_os_radio_info_t *info);
    int (*observe)(const char *name, solar_os_radio_status_t *status);
    int (*read_rssi)(const char *name, int16_t *dbm);
    int (*open)(const char *name, const char *owner, solar_os_native_handle_t *radio);
    int (*close)(solar_os_native_handle_t radio);
    bool (*valid)(solar_os_native_handle_t radio);
    int (*status)(solar_os_native_handle_t radio, solar_os_radio_status_t *status);
    int (*configure)(solar_os_native_handle_t radio, const solar_os_radio_config_t *config);
    int (*set_state)(solar_os_native_handle_t radio, solar_os_radio_state_t state);
    int (*tune_rx)(solar_os_native_handle_t radio, uint32_t frequency_hz, uint32_t *settle_ms);
    int (*send)(solar_os_native_handle_t radio, const solar_os_radio_packet_t *packet, uint32_t timeout_ms);
    int (*send_stream)(solar_os_native_handle_t radio, const void *bytes, size_t size, uint32_t timeout_ms);
    int (*receive)(solar_os_native_handle_t radio, solar_os_radio_packet_t *packet, uint32_t timeout_ms);
    int (*profile_list)(solar_os_radio_profile_t *profiles, size_t capacity, size_t *count);
    int (*profile_get)(const char *name, solar_os_radio_profile_t *profile);
    int (*profile_apply)(solar_os_native_handle_t radio, const char *name);
    int (*profile_save)(const char *radio_name, const char *profile_name);
    int (*profile_remove)(const char *name);
    const char *(*modulation_name)(solar_os_radio_modulation_t modulation);
    solar_os_radio_modulation_t (*modulation_from_name)(const char *name);
    const char *(*feature_name)(solar_os_radio_feature_t feature);
    const char *(*state_name)(solar_os_radio_state_t state);
    solar_os_radio_state_t (*state_from_name)(const char *name);
    const char *(*rx_gain_name)(solar_os_radio_rx_gain_t gain);
    bool (*rx_gain_parse)(const char *name, uint8_t *gain);
    void (*format_modulations)(solar_os_radio_modulations_t modulations, char *buffer, size_t capacity);
    void (*format_features)(solar_os_radio_features_t features, char *buffer, size_t capacity);
    void (*format_rx_gains)(uint32_t modes, char *buffer, size_t capacity);
    /* Optional RX_ACTIVITY. Poll once without waiting for a packet. Both
     * outputs are caller-owned copies. OK returns one packet (check crc_ok).
     * TIMEOUT returns no packet. Both results include the activity snapshot.
     * SX1262 supports LoRa. Start from standby for a fresh observation.
     * Joining RX in progress or missing an edge can leave activity UNKNOWN
     * until a complete interval is observed or the receiver is restarted. */
    int (*receive_activity)(solar_os_native_handle_t radio, solar_os_radio_packet_t *packet,
                            solar_os_radio_activity_t *activity);
    /* Optional TX_GUARD. Stale or busy RX returns INVALID_STATE without
     * consuming a pending packet. Expiry returns TIMEOUT. The deadline applies
     * at driver submission. Bus and radio latency follow.
     * Check outcome even on error. Only NOT_STARTED rules out transmission.
     * DONE confirms local TX even if cleanup fails. It does not confirm peer
     * delivery. Poll again before retrying a request that did not start. */
    int (*send_guarded)(solar_os_native_handle_t radio, const solar_os_radio_packet_t *packet,
                        const solar_os_radio_tx_guard_t *guard, solar_os_radio_tx_outcome_t *outcome);
} solar_os_native_radio_api_v1_t;
