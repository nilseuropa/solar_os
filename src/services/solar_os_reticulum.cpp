#include "solar_os_reticulum.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>

#include <exception>
#include <memory>

#include "solar_os_config.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_timer.h"

#include <microReticulum.h>
#include <microStore/Adapters/UniversalFileSystem.h>

extern "C" {
#include "solar_os_credentials.h"
#include "solar_os_messaging.h"
#include "solar_os_log.h"
#include "solar_os_radio.h"
#include "solar_os_time.h"
}
#include "solar_os_reticulum_lora.h"
#include "solar_os_reticulum_random.h"
#include "solar_os_reticulum_tcp.h"
#if SOLAR_OS_PACKAGE_SERVICE_LXMF
#include "solar_os_lxmf.h"
#include "solar_os_lxmf_internal.h"
#endif

namespace {

constexpr const char *TAG = "reticulum";
constexpr const char *kStorageRoot = "/sdcard/reticulum";
constexpr const char *kIdentityLabel = "identity";
constexpr size_t kPrivateKeySize = 64U;
constexpr time_t kMinimumSaneTime = 1577836800;  // 2020-01-01

struct AnnounceRecord {
    RNS::Bytes destination;
    uint8_t hops;
    int64_t received_us;
    char app_data[SOLAR_OS_RETICULUM_APP_DATA_MAX + 1U];
};

class AnnounceLog final : public RNS::AnnounceHandler {
public:
    void received_announce(const RNS::Bytes &destination_hash,
                           const RNS::Identity &,
                           const RNS::Bytes &app_data) override;
};

SemaphoreHandle_t lock = nullptr;
StaticSemaphore_t lock_storage;
bool initialized = false;
bool running = false;
/* Set by a start after the first; the worker reseeds the random generator,
 * on its larger stack, before its next pass. */
bool reseed_pending = false;
bool instance_created = false;
bool identity_set = false;
char start_error[128] = {};

/* What `job start` prints when a start fails; cleared by each start. */
void set_start_error(const char *format, ...) __attribute__((format(printf, 1, 2)));
void set_start_error(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vsnprintf(start_error, sizeof(start_error), format, args);
    va_end(args);
}
#if SOLAR_OS_PACKAGE_SERVICE_LXMF
bool interface_was_online = false;
#endif
solar_os_reticulum_status_t counters = {};
char host[SOLAR_OS_RETICULUM_HOST_MAX + 1U] = {};
uint16_t port = 0;
char radio_name[SOLAR_OS_RADIO_NAME_MAX] = {};
char profile_name[SOLAR_OS_RADIO_PROFILE_NAME_MAX] = {};

RNS::Reticulum reticulum({RNS::Type::NONE});
RNS::Identity identity({RNS::Type::NONE});
RNS::Destination destination({RNS::Type::NONE});
RNS::Interface tcp_interface({RNS::Type::NONE});
solar_os::ReticulumTcpInterface *tcp_impl = nullptr;
RNS::Interface lora_interface({RNS::Type::NONE});
solar_os::ReticulumLoraInterface *lora_impl = nullptr;
solar_os_radio_handle_t radio_handle = SOLAR_OS_RADIO_HANDLE_INIT;
solar_os_radio_status_t radio_saved = {};
RNS::HAnnounceHandler announce_handler;

AnnounceRecord announces[SOLAR_OS_RETICULUM_ANNOUNCE_LOG];
size_t announce_next = 0U;
size_t announce_count = 0U;

class Guard {
public:
    Guard() { xSemaphoreTake(lock, portMAX_DELAY); }
    ~Guard() { xSemaphoreGive(lock); }
    Guard(const Guard &) = delete;
    Guard &operator=(const Guard &) = delete;
};

void log_bridge(const char *message, RNS::LogLevel level)
{
    if (message == nullptr || message[0] == '\0') {
        return;
    }
    switch (level) {
    case RNS::LOG_CRITICAL:
    case RNS::LOG_ERROR:
        SOLAR_OS_LOGE(TAG, "%s", message);
        break;
    case RNS::LOG_WARNING:
        SOLAR_OS_LOGW(TAG, "%s", message);
        break;
    case RNS::LOG_NOTICE:
    case RNS::LOG_INFO:
        SOLAR_OS_LOGI(TAG, "%s", message);
        break;
    default:
        SOLAR_OS_LOGD(TAG, "%s", message);
        break;
    }
}

void AnnounceLog::received_announce(const RNS::Bytes &destination_hash,
                                    const RNS::Identity &,
                                    const RNS::Bytes &app_data)
{
    AnnounceRecord &record = announces[announce_next];
    record.destination = destination_hash;
    record.hops = RNS::Transport::hops_to(destination_hash);
    record.received_us = esp_timer_get_time();
    size_t length = app_data.size();
    if (length > SOLAR_OS_RETICULUM_APP_DATA_MAX) {
        length = SOLAR_OS_RETICULUM_APP_DATA_MAX;
    }
    for (size_t index = 0U; index < length; index++) {
        const unsigned char byte = app_data.data()[index];
        record.app_data[index] = isprint(byte) ? static_cast<char>(byte) : '.';
    }
    record.app_data[length] = '\0';
    announce_next = (announce_next + 1U) % SOLAR_OS_RETICULUM_ANNOUNCE_LOG;
    if (announce_count < SOLAR_OS_RETICULUM_ANNOUNCE_LOG) {
        announce_count++;
    }
    counters.announces_received++;
}

/* Fills secret, which the caller wipes. */
esp_err_t identity_read_raw(uint8_t secret[kPrivateKeySize])
{
    solar_os_credential_info_t record = {};
    esp_err_t error = solar_os_credentials_find(
        solar_os_reticulum_instance(),
        SOLAR_OS_CREDENTIAL_ASYMMETRIC_IDENTITY,
        kIdentityLabel,
        &record);
    if (error != ESP_OK) {
        return error;
    }
    size_t length = 0U;
    error = solar_os_credentials_read_secret(
        record.id, secret, kPrivateKeySize, &length);
    if (error == ESP_OK && length != kPrivateKeySize) {
        error = ESP_ERR_INVALID_SIZE;
    }
    return error;
}

esp_err_t identity_read(RNS::Bytes &private_key)
{
    uint8_t secret[kPrivateKeySize];
    esp_err_t error = identity_read_raw(secret);
    if (error == ESP_OK) {
        try {
            private_key = RNS::Bytes(secret, sizeof(secret));
        } catch (const std::exception &) {
            error = ESP_ERR_NO_MEM;
        }
    }
    solar_os_credentials_wipe(secret, sizeof(secret));
    return error;
}

esp_err_t identity_store_raw(const uint8_t *private_key, bool replace)
{
    return solar_os_credentials_put(
        solar_os_reticulum_instance(),
        SOLAR_OS_CREDENTIAL_ASYMMETRIC_IDENTITY,
        kIdentityLabel,
        private_key,
        kPrivateKeySize,
        replace,
        nullptr);
}

esp_err_t identity_store(const RNS::Bytes &private_key, bool replace)
{
    if (private_key.size() != kPrivateKeySize) {
        return ESP_ERR_INVALID_SIZE;
    }
    return identity_store_raw(private_key.data(), replace);
}

esp_err_t identity_load_locked()
{
    RNS::Bytes private_key;
    const esp_err_t error = identity_read(private_key);
    if (error != ESP_OK) {
        return error;
    }
    identity = RNS::Identity(false);
    if (!identity.load_private_key(private_key)) {
        return ESP_ERR_INVALID_STATE;
    }
    identity_set = true;
    return ESP_OK;
}

/* Lower-case hex of length bytes into out, which holds out_len; no
 * allocation, so it is safe in the C entry points. */
void hex_into(const uint8_t *bytes, size_t length, char *out, size_t out_len)
{
    static const char digits[] = "0123456789abcdef";
    size_t written = 0U;
    for (size_t i = 0U; bytes != nullptr && i < length &&
         written + 2U < out_len; i++) {
        out[written++] = digits[bytes[i] >> 4];
        out[written++] = digits[bytes[i] & 0x0fU];
    }
    out[written] = '\0';
}

void text_hash(const RNS::Bytes &hash, char *out)
{
    hex_into(hash.data(), hash.size(), out, SOLAR_OS_RETICULUM_HASH_HEX_LEN);
}

void adopt_provider_clock()
{
    struct timeval now = {};
    gettimeofday(&now, nullptr);
    if (now.tv_sec >= kMinimumSaneTime) {
        return;
    }
    uint64_t epoch_ms = 0;
    if (solar_os_time_get_utc_epoch_ms(&epoch_ms) == ESP_OK &&
        static_cast<time_t>(epoch_ms / 1000ULL) >= kMinimumSaneTime) {
        now.tv_sec = static_cast<time_t>(epoch_ms / 1000ULL);
        now.tv_usec = 0;
        if (settimeofday(&now, nullptr) == 0) {
            return;
        }
    }
    SOLAR_OS_LOGW(TAG, "system clock is not set; announces carry a "
                       "1970 timestamp until time is synchronised");
}

bool any_interface_online()
{
    return (tcp_interface && tcp_interface.online()) ||
           (lora_interface && lora_interface.online());
}

/* Gives the radio back as it was found, whoever had set it up. */
void radio_release_locked()
{
    if (!solar_os_radio_handle_valid(&radio_handle)) {
        return;
    }
    (void)solar_os_radio_handle_configure(&radio_handle, &radio_saved.config);
    if (radio_saved.state != SOLAR_OS_RADIO_STATE_UNKNOWN) {
        (void)solar_os_radio_handle_set_state(&radio_handle, radio_saved.state);
    }
    (void)solar_os_radio_release(&radio_handle);
    radio_handle = SOLAR_OS_RADIO_HANDLE_INIT;
}

esp_err_t radio_claim_locked(const char *radio, const char *profile)
{
    solar_os_radio_info_t info{};
    esp_err_t error = solar_os_radio_get_info(radio, &info);
    if (error != ESP_OK) {
        set_start_error("no radio named %s; see: radio list", radio);
        return error;
    }
    const solar_os_radio_features_t needed =
        SOLAR_OS_RADIO_FEATURE_PACKET | SOLAR_OS_RADIO_FEATURE_CRC |
        SOLAR_OS_RADIO_FEATURE_VARIABLE_LENGTH;
    if ((info.features & needed) != needed ||
        (info.modulations & SOLAR_OS_RADIO_MODULATION_LORA) == 0U ||
        info.max_packet_len < SOLAR_OS_RNODE_FRAME_MAX) {
        set_start_error("radio %s cannot carry Reticulum: it needs LoRa "
                        "packets of %u bytes", radio,
                        static_cast<unsigned>(SOLAR_OS_RNODE_FRAME_MAX));
        return ESP_ERR_NOT_SUPPORTED;
    }
    error = solar_os_radio_claim(radio, "reticulum", &radio_handle);
    if (error != ESP_OK) {
        if (info.owner[0] != '\0') {
            set_start_error("radio %s is in use by %s", radio, info.owner);
        } else {
            set_start_error("radio %s could not be claimed (%s)", radio,
                            esp_err_to_name(error));
        }
        return error;
    }
    solar_os_radio_status_t configured{};
    error = solar_os_radio_handle_get_status(&radio_handle, &radio_saved);
    if (error == ESP_OK) {
        error = solar_os_radio_handle_profile_apply(&radio_handle, profile);
    }
    if (error == ESP_OK) {
        error = solar_os_radio_handle_get_status(&radio_handle, &configured);
    }
    if (error != ESP_OK) {
        set_start_error("radio profile %s could not be applied to %s (%s)",
                        profile, radio, esp_err_to_name(error));
        radio_release_locked();
        return error;
    }
    lora_impl = new solar_os::ReticulumLoraInterface(radio_handle,
                                                     configured.config);
    lora_interface = lora_impl;
    lora_interface.mode(RNS::Type::Interface::MODE_FULL);
    RNS::Transport::register_interface(lora_interface);
    if (!lora_interface.start()) {
        RNS::Transport::deregister_interface(lora_interface);
        lora_interface.clear();
        lora_impl = nullptr;
        radio_release_locked();
        set_start_error("radio %s did not start listening", radio);
        return ESP_FAIL;
    }
    return ESP_OK;
}

/* Undoes start, completed or not: interfaces, radio and destination. */
void teardown_locked()
{
    try {
        if (tcp_interface) {
            tcp_interface.stop();
            RNS::Transport::deregister_interface(tcp_interface);
        }
        if (lora_interface) {
            lora_interface.stop();
            RNS::Transport::deregister_interface(lora_interface);
        }
        /* Transport keeps a destination until it is told otherwise, and
         * refuses the same one twice, so the job could not start again. */
        if (destination) {
            RNS::Transport::deregister_destination(destination);
        }
    } catch (const std::exception &failure) {
        SOLAR_OS_LOGE(TAG, "teardown failed: %s", failure.what());
        counters.exceptions++;
    }
    tcp_interface.clear();
    tcp_impl = nullptr;
    lora_interface.clear();
    lora_impl = nullptr;
    radio_release_locked();
    destination = RNS::Destination({RNS::Type::NONE});
}

#if SOLAR_OS_PACKAGE_SERVICE_LXMF
/* The node instance's profile records whether the default LXMF instance was
 * offered: once, so one the user removes stays removed, and on the first
 * start after an upgrade from a build without LXMF. */
constexpr uint32_t kProfileLxmfOffered = 2U;

void offer_lxmf_default()
{
    const solar_os_messaging_provider_id_t node = solar_os_reticulum_instance();
    uint32_t profile = 0U;
    if (node == 0 || solar_os_messaging_profile_load(node, &profile,
                                                     sizeof(profile)) != ESP_OK ||
        profile >= kProfileLxmfOffered) {
        return;
    }
    const esp_err_t error = solar_os_lxmf_create_default();
    if (error != ESP_OK) {
        SOLAR_OS_LOGW(TAG, "no LXMF instance: %s", esp_err_to_name(error));
        return;
    }
    profile = kProfileLxmfOffered;
    (void)solar_os_messaging_profile_save(node, &profile, sizeof(profile));
}
#endif

esp_err_t create_instance_locked()
{
    mkdir(kStorageRoot, 0775);
    /* A handle to shared state: microReticulum keeps its own copy. */
    microStore::FileSystem filesystem =
        microStore::Adapters::UniversalFileSystem(kStorageRoot);
    if (!filesystem.init()) {
        return ESP_FAIL;
    }
    RNS::Utilities::OS::register_filesystem(filesystem);
    reticulum = RNS::Reticulum();
    /* The constructor resets the storage path to ".", and microStore's POSIX
     * adapter does not put its base path in front of a relative one. */
    RNS::Reticulum::storagepath(kStorageRoot);
    reticulum.transport_enabled(false);
    reticulum.probe_destination_enabled(false);
    reticulum.start();
    /* With transport disabled, start() leaves the in-memory tables uncapped:
     * setting each size again is what applies it to its store. */
    RNS::Transport::path_table_maxsize(RNS::Transport::path_table_maxsize());
    RNS::Transport::hashlist_maxsize(RNS::Transport::hashlist_maxsize());
    RNS::Identity::known_destinations_maxsize(
        RNS::Identity::known_destinations_maxsize());
    announce_handler = std::make_shared<AnnounceLog>();
    RNS::Transport::register_announce_handler(announce_handler);
    instance_created = true;
    return ESP_OK;
}

}  // namespace

solar_os_messaging_provider_id_t solar_os_reticulum_instance(void)
{
    static solar_os_messaging_provider_id_t instance = 0;
    if (instance != 0) {
        return instance;
    }
    solar_os_messaging_provider_id_t cursor = 0;
    solar_os_messaging_provider_status_t status = {};
    while (solar_os_messaging_provider_next(&cursor, &status)) {
        if (strcmp(status.class_name, "reticulum") == 0) {
            instance = cursor;
            break;
        }
    }
    if (instance == 0) {
        const uint32_t profile_version = 1U;
        solar_os_messaging_provider_id_t created = 0;
        if (solar_os_messaging_instance_create("reticulum", "reticulum",
                                               &profile_version,
                                               sizeof(profile_version),
                                               &created) == ESP_OK) {
            instance = created;
            /* The identity is made with its instance and only then, so one
             * that goes missing later is reported rather than replaced. */
            try {
                RNS::Identity fresh;
                (void)identity_store(fresh.get_private_key(), false);
            } catch (const std::exception &) {
            }
        }
    }
    if (instance != 0) {
        /* Not a chat provider: it holds the node identity, nothing else. */
        (void)solar_os_messaging_provider_set_status(
            instance, false, false, ESP_OK, "node identity");
    }
    return instance;
}

esp_err_t solar_os_reticulum_init(void)
{
    /* The worker's first start and a shell command can get here together:
     * a function-local static is made exactly once. */
    static const SemaphoreHandle_t made =
        xSemaphoreCreateMutexStatic(&lock_storage);
    lock = made;
    Guard guard;
    if (initialized) {
        return ESP_OK;
    }
    const esp_err_t error = solar_os_credentials_init();
    if (error != ESP_OK) {
        return error;
    }
    RNS::set_log_callback(log_bridge);
    RNS::loglevel(RNS::LOG_NOTICE);
    initialized = true;
    return ESP_OK;
}

esp_err_t solar_os_reticulum_identity_hash(
    char hash_hex[SOLAR_OS_RETICULUM_HASH_HEX_LEN])
{
    if (hash_hex == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    const esp_err_t error = solar_os_reticulum_init();
    if (error != ESP_OK) {
        return error;
    }
    Guard guard;
    try {
        RNS::Bytes key;
        const esp_err_t read_error = identity_read(key);
        if (read_error != ESP_OK) {
            return read_error;
        }
        RNS::Identity loaded(false);
        if (!loaded.load_private_key(key)) {
            return ESP_ERR_INVALID_STATE;
        }
        text_hash(loaded.hash(), hash_hex);
    } catch (const std::exception &) {
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t solar_os_reticulum_identity_generate(bool force)
{
    esp_err_t error = solar_os_reticulum_init();
    if (error != ESP_OK) {
        return error;
    }
    Guard guard;
    if (running) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t existing[kPrivateKeySize];
    const bool exists = identity_read_raw(existing) == ESP_OK;
    solar_os_credentials_wipe(existing, sizeof(existing));
    if (!force && exists) {
        return ESP_ERR_INVALID_STATE;
    }
    try {
        RNS::Identity fresh;
        error = identity_store(fresh.get_private_key(), true);
    } catch (const std::exception &) {
        return ESP_FAIL;
    }
    identity_set = false;
    return error;
}

esp_err_t solar_os_reticulum_identity_import(const char *private_key_hex)
{
    esp_err_t error = solar_os_reticulum_init();
    if (error != ESP_OK) {
        return error;
    }
    if (private_key_hex == nullptr ||
        strlen(private_key_hex) != kPrivateKeySize * 2U) {
        return ESP_ERR_INVALID_ARG;
    }
    /* assignHex reads any character as a digit: a typo would store a
     * different key. */
    for (const char *c = private_key_hex; *c != '\0'; c++) {
        if (!isxdigit(static_cast<unsigned char>(*c))) {
            return ESP_ERR_INVALID_ARG;
        }
    }
    Guard guard;
    if (running) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t key[kPrivateKeySize];
    for (size_t i = 0U; i < kPrivateKeySize; i++) {
        const char pair[3] = {private_key_hex[2U * i], private_key_hex[2U * i + 1U], '\0'};
        key[i] = static_cast<uint8_t>(strtoul(pair, nullptr, 16));
    }
    error = identity_store_raw(key, true);
    solar_os_credentials_wipe(key, sizeof(key));
    identity_set = false;
    return error;
}

esp_err_t solar_os_reticulum_identity_export_private(
    char private_key_hex[SOLAR_OS_RETICULUM_PRIVATE_KEY_HEX_LEN])
{
    if (private_key_hex == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t error = solar_os_reticulum_init();
    if (error != ESP_OK) {
        return error;
    }
    Guard guard;
    uint8_t key[kPrivateKeySize];
    error = identity_read_raw(key);
    if (error == ESP_OK) {
        hex_into(key, sizeof(key), private_key_hex,
                 SOLAR_OS_RETICULUM_PRIVATE_KEY_HEX_LEN);
    }
    solar_os_credentials_wipe(key, sizeof(key));
    return error;
}

void solar_os_reticulum_start_error(char *buffer, size_t buffer_len)
{
    if (buffer != nullptr && buffer_len > 0U) {
        strlcpy(buffer, start_error, buffer_len);
    }
}

esp_err_t solar_os_reticulum_start(const solar_os_reticulum_config_t *config)
{
    esp_err_t error = solar_os_reticulum_init();
    if (error != ESP_OK) {
        return error;
    }
    if (config == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    const char *server = config->host;
    const uint16_t server_port = config->port;
    const bool want_tcp = server != nullptr && server[0] != '\0';
    const bool want_lora = config->radio != nullptr && config->radio[0] != '\0';
    if ((!want_tcp && !want_lora) ||
        (want_tcp && (strlen(server) > SOLAR_OS_RETICULUM_HOST_MAX ||
                      server_port == 0U)) ||
        (want_lora && (config->profile == nullptr || config->profile[0] == '\0' ||
                       strlen(config->radio) >= sizeof(radio_name) ||
                       strlen(config->profile) >= sizeof(profile_name)))) {
        return ESP_ERR_INVALID_ARG;
    }
    Guard guard;
    if (running) {
        return ESP_ERR_INVALID_STATE;
    }
    start_error[0] = '\0';
    adopt_provider_clock();
    try {
        if (!instance_created) {
            error = create_instance_locked();
            if (error != ESP_OK) {
                set_start_error("cannot use %s; is the SD card in?",
                                kStorageRoot);
                return error;
            }
        } else {
            /* Creating the instance seeds the random generator; later starts
             * reseed it, as the radios may have changed since. mbedtls needs
             * about 1 KiB of stack for that, more than a small caller (a
             * scheduled script) has spare, so the worker does it. */
            reseed_pending = true;
        }
        error = identity_load_locked();
        if (error != ESP_OK) {
            snprintf(start_error, sizeof(start_error),
                     "node identity not in %s; restore it, or: "
                     "reticulum identity generate",
                     solar_os_credentials_location());
            SOLAR_OS_LOGE(TAG, "%s (%s)", start_error, esp_err_to_name(error));
            return error;
        }
#if SOLAR_OS_PACKAGE_SERVICE_LXMF
        offer_lxmf_default();
#endif
        destination = RNS::Destination(
            identity,
            RNS::Type::Destination::IN,
            RNS::Type::Destination::SINGLE,
            SOLAR_OS_RETICULUM_APP_NAME,
            SOLAR_OS_RETICULUM_ASPECT);

        /* The radio first: it is the one that can refuse. */
        if (want_lora) {
            error = radio_claim_locked(config->radio, config->profile);
        }
        if (error == ESP_OK && want_tcp) {
            tcp_impl = new solar_os::ReticulumTcpInterface(server, server_port);
            tcp_interface = tcp_impl;
            tcp_interface.mode(RNS::Type::Interface::MODE_FULL);
            RNS::Transport::register_interface(tcp_interface);
            tcp_interface.start();
        }
#if SOLAR_OS_PACKAGE_SERVICE_LXMF
        (void)solar_os::lxmf::attach(identity);
        interface_was_online = false;
#endif
    } catch (const std::exception &failure) {
        SOLAR_OS_LOGE(TAG, "start failed: %s", failure.what());
        set_start_error("start failed: %s", failure.what());
        counters.exceptions++;
        error = ESP_FAIL;
    }
    if (error != ESP_OK) {
        /* Leave nothing behind that would make the next start fail. */
        teardown_locked();
        return error;
    }
    memset(host, 0, sizeof(host));
    memset(radio_name, 0, sizeof(radio_name));
    memset(profile_name, 0, sizeof(profile_name));
    port = 0;
    if (want_tcp) {
        strncpy(host, server, sizeof(host) - 1U);
        port = server_port;
    }
    if (want_lora) {
        strncpy(radio_name, config->radio, sizeof(radio_name) - 1U);
        strncpy(profile_name, config->profile, sizeof(profile_name) - 1U);
    }
    running = true;
    counters.last_error = ESP_OK;
    SOLAR_OS_LOGI(TAG, "started, server=%s:%u radio=%s profile=%s",
                  want_tcp ? host : "-", static_cast<unsigned>(port),
                  want_lora ? radio_name : "-", want_lora ? profile_name : "-");
    return ESP_OK;
}

esp_err_t solar_os_reticulum_stop(void)
{
    if (!initialized) {
        return ESP_OK;
    }
    Guard guard;
    if (!running) {
        return ESP_OK;
    }
    running = false;
#if SOLAR_OS_PACKAGE_SERVICE_LXMF
    solar_os::lxmf::detach();
#endif
    try {
        RNS::Transport::persist_data();
    } catch (const std::exception &failure) {
        SOLAR_OS_LOGE(TAG, "stop failed: %s", failure.what());
        counters.exceptions++;
    }
    teardown_locked();
    SOLAR_OS_LOGI(TAG, "stopped");
    return ESP_OK;
}

void solar_os_reticulum_loop_once(void)
{
    if (!initialized) {
        return;
    }
    Guard guard;
    if (!running) {
        return;
    }
    if (reseed_pending) {
        reseed_pending = false;
        /* On failure the generator keeps its earlier true-random seed. */
        if (solar_os_reticulum_random_reseed() != ESP_OK) {
            SOLAR_OS_LOGW(TAG, "random generator not reseeded; "
                          "keeping its earlier seed");
        }
    }
    try {
        reticulum.loop();
#if SOLAR_OS_PACKAGE_SERVICE_LXMF
        /* An announce before an interface is up has nowhere to go. */
        const bool online = any_interface_online();
        if (online && !interface_was_online) {
            solar_os::lxmf::request_announce();
        }
        interface_was_online = online;
        solar_os::lxmf::tick();
#endif
    } catch (const std::exception &failure) {
        SOLAR_OS_LOGE(TAG, "loop exception: %s", failure.what());
        counters.exceptions++;
    }
}

void solar_os_reticulum_note_stack_watermark(uint32_t bytes)
{
    if (counters.stack_watermark_bytes == 0U ||
        bytes < counters.stack_watermark_bytes) {
        counters.stack_watermark_bytes = bytes;
    }
}

esp_err_t solar_os_reticulum_announce(void)
{
    if (!initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    Guard guard;
    if (!running || !destination) {
        return ESP_ERR_INVALID_STATE;
    }
    try {
        destination.announce(RNS::bytesFromString("SolarOS"));
    } catch (const std::exception &failure) {
        SOLAR_OS_LOGE(TAG, "announce failed: %s", failure.what());
        counters.exceptions++;
        return ESP_FAIL;
    }
    counters.announces_sent++;
    return ESP_OK;
}

size_t solar_os_reticulum_announce_snapshot(
    solar_os_reticulum_announce_t *records, size_t max_records)
{
    if (!initialized || records == nullptr) {
        return 0U;
    }
    Guard guard;
    const int64_t now = esp_timer_get_time();
    size_t written = 0U;
    for (size_t index = 0U; index < announce_count && written < max_records;
         index++) {
        const size_t slot = (announce_next + SOLAR_OS_RETICULUM_ANNOUNCE_LOG -
                             1U - index) % SOLAR_OS_RETICULUM_ANNOUNCE_LOG;
        const AnnounceRecord &record = announces[slot];
        solar_os_reticulum_announce_t &out = records[written++];
        text_hash(record.destination, out.destination_hex);
        out.hops = record.hops;
        out.age_ms = static_cast<uint32_t>((now - record.received_us) / 1000);
        memcpy(out.app_data, record.app_data, sizeof(out.app_data));
    }
    return written;
}

esp_err_t solar_os_reticulum_get_status(solar_os_reticulum_status_t *status)
{
    if (status == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!initialized) {
        memset(status, 0, sizeof(*status));
        return ESP_OK;
    }
    Guard guard;
    *status = counters;
    status->initialized = initialized;
    status->running = running;
    status->identity_set = identity_set;
    strncpy(status->host, host, sizeof(status->host) - 1U);
    status->port = port;
    if (identity_set) {
        text_hash(identity.hash(), status->identity_hash_hex);
    }
    strncpy(status->radio, radio_name, sizeof(status->radio) - 1U);
    strncpy(status->profile, profile_name, sizeof(status->profile) - 1U);
    if (running && destination) {
        text_hash(destination.hash(), status->destination_hex);
        status->interface_online = any_interface_online();
        if (tcp_interface) {
            status->tcp_online = tcp_interface.online();
            status->rx_frames = static_cast<uint32_t>(tcp_interface.rx());
            status->tx_frames = static_cast<uint32_t>(tcp_interface.tx());
            status->rx_bytes = static_cast<uint32_t>(tcp_interface.rxbytes());
            status->tx_bytes = static_cast<uint32_t>(tcp_interface.txbytes());
            status->connects = tcp_impl != nullptr ? tcp_impl->connects() : 0U;
        }
        if (lora_interface && lora_impl != nullptr) {
            status->lora_online = lora_interface.online();
            status->lora_heard = lora_impl->heard();
            status->lora_rx_frames = static_cast<uint32_t>(lora_interface.rx());
            status->lora_tx_frames = static_cast<uint32_t>(lora_interface.tx());
            status->lora_rx_bytes = static_cast<uint32_t>(lora_interface.rxbytes());
            status->lora_tx_bytes = static_cast<uint32_t>(lora_interface.txbytes());
            status->lora_send_errors = lora_impl->send_errors();
            status->lora_crc_errors = lora_impl->crc_errors();
            status->lora_recoveries = lora_impl->recoveries();
            status->lora_rssi_dbm = lora_impl->last_rssi_dbm();
            status->lora_snr_db = lora_impl->last_snr_db();
        }
        status->paths = RNS::Transport::new_path_table().size();
    }
    return ESP_OK;
}
