#include "solar_os_identity.h"

#include <stdint.h>
#include <string.h>

#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#if defined(SOLAR_OS_SDK_PSA_CRYPTO)
#include "psa/crypto.h"
#else
#include "mbedtls/pkcs5.h"
#endif

#define IDENTITY_PASSWORD_NAMESPACE "identity"
#define IDENTITY_PASSWORD_KEY "password"
#define IDENTITY_PASSWORD_VERSION 1U
#define IDENTITY_PASSWORD_ITERATIONS 32768U

typedef struct {
    uint32_t version;
    uint32_t iterations;
    uint8_t salt[16];
    uint8_t verifier[32];
} identity_password_record_t;

/* The Telnet worker can run on a PSRAM stack, so login must not perform NVS
 * operations. Load once at job admission and publish changes after commit. */
static portMUX_TYPE password_lock = portMUX_INITIALIZER_UNLOCKED;
static StaticSemaphore_t password_mutex_storage;
static SemaphoreHandle_t password_mutex;
static identity_password_record_t cached_password;
static bool password_loaded, password_configured;

static SemaphoreHandle_t password_update_mutex(void)
{
    portENTER_CRITICAL(&password_lock);
    if (!password_mutex) password_mutex = xSemaphoreCreateMutexStatic(&password_mutex_storage);
    const SemaphoreHandle_t mutex = password_mutex;
    portEXIT_CRITICAL(&password_lock);
    return mutex;
}

static void password_publish(const identity_password_record_t *record)
{
    portENTER_CRITICAL(&password_lock);
    if (record) cached_password = *record;
    else memset(&cached_password, 0, sizeof(cached_password));
    password_configured = record != NULL;
    password_loaded = true;
    portEXIT_CRITICAL(&password_lock);
}

static bool password_valid(const char *password)
{
    if (password == NULL || !password[0] ||
        strnlen(password, SOLAR_OS_IDENTITY_PASSWORD_MAX) >= SOLAR_OS_IDENTITY_PASSWORD_MAX) {
        return false;
    }
    for (const unsigned char *p = (const unsigned char *)password; *p; p++) {
        if (*p < 0x20U || *p > 0x7eU) return false;
    }
    return true;
}

static esp_err_t password_derive(const char *password, const identity_password_record_t *record,
                                 uint8_t *verifier)
{
#if defined(SOLAR_OS_SDK_PSA_CRYPTO)
    psa_key_derivation_operation_t operation = PSA_KEY_DERIVATION_OPERATION_INIT;
    psa_status_t status = psa_crypto_init();
    if (status == PSA_SUCCESS) {
        status = psa_key_derivation_setup(&operation, PSA_ALG_PBKDF2_HMAC(PSA_ALG_SHA_256));
    }
    if (status == PSA_SUCCESS) {
        status = psa_key_derivation_input_integer(&operation, PSA_KEY_DERIVATION_INPUT_COST,
                                                 record->iterations);
    }
    if (status == PSA_SUCCESS) {
        status = psa_key_derivation_input_bytes(&operation, PSA_KEY_DERIVATION_INPUT_SALT,
                                               record->salt, sizeof(record->salt));
    }
    if (status == PSA_SUCCESS) {
        status = psa_key_derivation_input_bytes(&operation, PSA_KEY_DERIVATION_INPUT_PASSWORD,
                                               (const uint8_t *)password, strlen(password));
    }
    if (status == PSA_SUCCESS) {
        status = psa_key_derivation_output_bytes(&operation, verifier, sizeof(record->verifier));
    }
    (void)psa_key_derivation_abort(&operation);
    return status == PSA_SUCCESS ? ESP_OK : ESP_FAIL;
#else
    const int result = mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256,
        (const uint8_t *)password, strlen(password), record->salt, sizeof(record->salt),
        record->iterations, sizeof(record->verifier), verifier);
    return result == 0 ? ESP_OK : ESP_FAIL;
#endif
}

static esp_err_t password_read(identity_password_record_t *record)
{
    nvs_handle_t nvs;
    esp_err_t error = nvs_open(IDENTITY_PASSWORD_NAMESPACE, NVS_READONLY, &nvs);
    if (error != ESP_OK) return error;
    size_t size = sizeof(*record);
    error = nvs_get_blob(nvs, IDENTITY_PASSWORD_KEY, record, &size);
    nvs_close(nvs);
    if (error == ESP_OK && (size != sizeof(*record) || record->version != IDENTITY_PASSWORD_VERSION ||
                            record->iterations != IDENTITY_PASSWORD_ITERATIONS)) {
        return ESP_ERR_INVALID_STATE;
    }
    return error;
}

esp_err_t solar_os_identity_password_status(bool *configured)
{
    if (!configured) return ESP_ERR_INVALID_ARG;
    *configured = false;
    portENTER_CRITICAL(&password_lock);
    const bool loaded = password_loaded;
    *configured = password_configured;
    portEXIT_CRITICAL(&password_lock);
    if (loaded) return ESP_OK;

    const SemaphoreHandle_t mutex = password_update_mutex();
    if (!mutex || xSemaphoreTake(mutex, portMAX_DELAY) != pdTRUE) return ESP_ERR_INVALID_STATE;
    identity_password_record_t record;
    esp_err_t error = ESP_OK;
    if (!password_loaded) {
        error = password_read(&record);
#if defined(SOLAR_OS_SDK_PSA_CRYPTO)
        if (error == ESP_OK && psa_crypto_init() != PSA_SUCCESS) error = ESP_FAIL;
#endif
        if (error == ESP_OK) password_publish(&record);
        else if (error == ESP_ERR_NVS_NOT_FOUND) {
            password_publish(NULL);
            error = ESP_OK;
        }
    }
    *configured = password_configured;
    xSemaphoreGive(mutex);
    return error;
}

esp_err_t solar_os_identity_set_password(const char *password)
{
    if (!password_valid(password)) return ESP_ERR_INVALID_ARG;
    identity_password_record_t record = {
        .version = IDENTITY_PASSWORD_VERSION,
        .iterations = IDENTITY_PASSWORD_ITERATIONS,
    };
    esp_fill_random(record.salt, sizeof(record.salt));
    esp_err_t error = password_derive(password, &record, record.verifier);
    if (error != ESP_OK) return error;
    const SemaphoreHandle_t mutex = password_update_mutex();
    if (!mutex || xSemaphoreTake(mutex, portMAX_DELAY) != pdTRUE) return ESP_ERR_INVALID_STATE;
    nvs_handle_t nvs;
    error = nvs_open(IDENTITY_PASSWORD_NAMESPACE, NVS_READWRITE, &nvs);
    if (error == ESP_OK) {
        error = nvs_set_blob(nvs, IDENTITY_PASSWORD_KEY, &record, sizeof(record));
        if (error == ESP_OK) error = nvs_commit(nvs);
        nvs_close(nvs);
    }
    if (error == ESP_OK) password_publish(&record);
    xSemaphoreGive(mutex);
    return error;
}

esp_err_t solar_os_identity_clear_password(void)
{
    const SemaphoreHandle_t mutex = password_update_mutex();
    if (!mutex || xSemaphoreTake(mutex, portMAX_DELAY) != pdTRUE) return ESP_ERR_INVALID_STATE;
    nvs_handle_t nvs;
    esp_err_t error = nvs_open(IDENTITY_PASSWORD_NAMESPACE, NVS_READWRITE, &nvs);
    if (error == ESP_OK) {
        error = nvs_erase_key(nvs, IDENTITY_PASSWORD_KEY);
        if (error == ESP_OK) error = nvs_commit(nvs);
        else if (error == ESP_ERR_NVS_NOT_FOUND) error = ESP_OK;
        nvs_close(nvs);
    }
    if (error == ESP_OK) password_publish(NULL);
    xSemaphoreGive(mutex);
    return error;
}

bool solar_os_identity_verify_password(const char *password)
{
    identity_password_record_t record;
    uint8_t verifier[sizeof(record.verifier)];
    if (!password_valid(password)) return false;
    portENTER_CRITICAL(&password_lock);
    const bool configured = password_configured;
    record = cached_password;
    portEXIT_CRITICAL(&password_lock);
    if (!configured || password_derive(password, &record, verifier) != ESP_OK) return false;
    volatile unsigned difference = 0;
    for (size_t i = 0; i < sizeof(verifier); i++) difference |= verifier[i] ^ record.verifier[i];
    return difference == 0;
}
