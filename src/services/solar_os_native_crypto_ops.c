#include "solar_os_native_crypto_ops.h"

#include "solar_os_config.h"
#include "solar_os_memory.h"
#include "solar_os_native_handles.h"
#include "solar_os_secure_wipe.h"
#include "aes/esp_aes.h"
#include "bootloader_random.h"
#include "esp_random.h"
#include "soc/soc_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include <string.h>

#if defined(SOLAR_OS_SDK_PSA_CRYPTO)
#define MBEDTLS_DECLARE_PRIVATE_IDENTIFIERS
#include "mbedtls/private/ctr_drbg.h"
#include "psa/crypto.h"
#else
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/sha512.h"
#endif
#include "mbedtls/md.h"

#if SOLAR_OS_PACKAGE_SERVICE_WIFI
#include "solar_os_wifi.h"
#endif
#if CONFIG_BT_CONTROLLER_ENABLED
#include "esp_bt.h"
#endif
#if SOLAR_OS_PACKAGE_SERVICE_ADC && SOLAR_OS_BOARD_HAS_ADC
#include "adc_port.h"
#endif

typedef struct {
    mbedtls_md_context_t context;
    size_t digest_size;
} native_hmac_t;

int solar_os_native_crypto_sha512(const void *bytes, size_t size, uint8_t digest[64])
{
    if ((!bytes && size) || !digest) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
#if defined(SOLAR_OS_SDK_PSA_CRYPTO)
    if (psa_crypto_init() != PSA_SUCCESS) return SOLAR_OS_NATIVE_ERROR_FAILED;
    size_t written;
    const int result = psa_hash_compute(PSA_ALG_SHA_512, bytes, size, digest, 64, &written);
    return result == PSA_SUCCESS && written == 64 ? SOLAR_OS_NATIVE_OK : SOLAR_OS_NATIVE_ERROR_FAILED;
#else
    return mbedtls_sha512(bytes, size, digest, 0) ? SOLAR_OS_NATIVE_ERROR_FAILED : SOLAR_OS_NATIVE_OK;
#endif
}

static int hmac_destroy(void *data)
{
    native_hmac_t *hmac = data;
    mbedtls_md_free(&hmac->context);
    solar_os_memory_free(hmac);
    return SOLAR_OS_NATIVE_OK;
}

int solar_os_native_crypto_hmac_open(uint32_t digest, const void *key, size_t key_size, solar_os_native_handle_t *id)
{
    if (!id || (!key && key_size)) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    *id = 0;
    mbedtls_md_type_t type;
    switch (digest) {
    case SOLAR_OS_NATIVE_CRYPTO_SHA256: type = MBEDTLS_MD_SHA256; break;
    case SOLAR_OS_NATIVE_CRYPTO_SHA512: type = MBEDTLS_MD_SHA512; break;
    default: return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    }
    const mbedtls_md_info_t *info = mbedtls_md_info_from_type(type);
    if (!info) return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
    native_hmac_t *hmac = solar_os_memory_calloc(1, sizeof(*hmac),
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "native.hmac");
    if (!hmac) return SOLAR_OS_NATIVE_ERROR_NO_MEMORY;
    hmac->digest_size = mbedtls_md_get_size(info);
    mbedtls_md_init(&hmac->context);
#if defined(SOLAR_OS_SDK_PSA_CRYPTO)
    int result = mbedtls_md_setup(&hmac->context, info, 0);
    if (!result) result = mbedtls_md_hmac_setup(&hmac->context, info);
#else
    int result = mbedtls_md_setup(&hmac->context, info, 1);
#endif
    if (!result) result = mbedtls_md_hmac_starts(&hmac->context, key, key_size);
    result = result ? SOLAR_OS_NATIVE_ERROR_FAILED :
        solar_os_native_handle_create(SOLAR_OS_NATIVE_HANDLE_HMAC, hmac, hmac_destroy, id);
    if (result != SOLAR_OS_NATIVE_OK) hmac_destroy(hmac);
    return result;
}

int solar_os_native_crypto_hmac_update(solar_os_native_handle_t id, const void *bytes, size_t size)
{
    if (!bytes && size) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    void *state;
    const int acquired = solar_os_native_handle_acquire_exclusive(id, SOLAR_OS_NATIVE_HANDLE_HMAC, &state);
    if (acquired != SOLAR_OS_NATIVE_OK) return acquired;
    native_hmac_t *hmac = state;
    const int result = mbedtls_md_hmac_update(&hmac->context, bytes, size);
    solar_os_native_handle_release_exclusive(id);
    return result ? SOLAR_OS_NATIVE_ERROR_FAILED : SOLAR_OS_NATIVE_OK;
}

int solar_os_native_crypto_hmac_finish(solar_os_native_handle_t id, uint8_t *digest, size_t capacity)
{
    if (!digest) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    void *state;
    int result = solar_os_native_handle_acquire_exclusive(id, SOLAR_OS_NATIVE_HANDLE_HMAC, &state);
    if (result != SOLAR_OS_NATIVE_OK) return result;
    native_hmac_t *hmac = state;
    if (capacity < hmac->digest_size) result = SOLAR_OS_NATIVE_ERROR_INVALID_SIZE;
    else if (mbedtls_md_hmac_finish(&hmac->context, digest) || mbedtls_md_hmac_reset(&hmac->context))
        result = SOLAR_OS_NATIVE_ERROR_FAILED;
    solar_os_native_handle_release_exclusive(id);
    return result;
}

int solar_os_native_crypto_aes_cbc(bool encrypt, const uint8_t *key, size_t key_size, const uint8_t iv[16],
    const uint8_t *input, size_t size, uint8_t *output)
{
    if (!key || !iv || (key_size != 16 && key_size != 32) || size % 16 ||
        (size && (!input || !output))) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    if (!size) return SOLAR_OS_NATIVE_OK;
    uint8_t working_iv[16];
    memcpy(working_iv, iv, sizeof(working_iv));
    esp_aes_context context;
    esp_aes_init(&context);
    int result = esp_aes_setkey(&context, key, key_size * 8U);
    if (!result) result = esp_aes_crypt_cbc(&context, encrypt ? ESP_AES_ENCRYPT : ESP_AES_DECRYPT,
        size, working_iv, input, output);
    esp_aes_free(&context);
    return result ? SOLAR_OS_NATIVE_ERROR_FAILED : SOLAR_OS_NATIVE_OK;
}

static mbedtls_ctr_drbg_context secure_rng;
static bool seeded;
static StaticSemaphore_t rng_lock_storage;
static portMUX_TYPE rng_init_lock = portMUX_INITIALIZER_UNLOCKED;

static SemaphoreHandle_t rng_lock(void)
{
    static SemaphoreHandle_t lock;
    portENTER_CRITICAL(&rng_init_lock);
    if (!lock) lock = xSemaphoreCreateMutexStatic(&rng_lock_storage);
    SemaphoreHandle_t handle = lock;
    portEXIT_CRITICAL(&rng_init_lock);
    return handle && xSemaphoreTake(handle, portMAX_DELAY) == pdTRUE ? handle : NULL;
}

static int hardware_entropy(void *context, unsigned char *out, size_t size)
{
    (void)context;
    bool radio = false;
#if SOLAR_OS_PACKAGE_SERVICE_WIFI && SOC_WIFI_SUPPORTED
    radio = solar_os_wifi_radio_started();
#endif
#if CONFIG_BT_CONTROLLER_ENABLED
    radio = radio || esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_ENABLED;
#endif
    if (radio) {
        esp_fill_random(out, size);
        return 0;
    }
#if SOLAR_OS_PACKAGE_SERVICE_ADC && SOLAR_OS_BOARD_HAS_ADC
    if (adc_port_lock() != ESP_OK) return MBEDTLS_ERR_CTR_DRBG_ENTROPY_SOURCE_FAILED;
#endif
    bootloader_random_enable();
    esp_fill_random(out, size);
    bootloader_random_disable();
#if SOLAR_OS_PACKAGE_SERVICE_ADC && SOLAR_OS_BOARD_HAS_ADC
    adc_port_unlock();
#endif
    return 0;
}

static int seed_locked(void)
{
    if (seeded) return mbedtls_ctr_drbg_reseed(&secure_rng, NULL, 0);
    static const unsigned char personalization[] = "SolarOS native crypto";
    mbedtls_ctr_drbg_init(&secure_rng);
    const int result = mbedtls_ctr_drbg_seed(&secure_rng, hardware_entropy, NULL,
        personalization, sizeof(personalization) - 1U);
    if (result) mbedtls_ctr_drbg_free(&secure_rng);
    else seeded = true;
    return result;
}

int solar_os_native_crypto_secure_random_reseed(void)
{
    SemaphoreHandle_t lock = rng_lock();
    if (!lock) return SOLAR_OS_NATIVE_ERROR_NO_MEMORY;
    const int result = seed_locked();
    xSemaphoreGive(lock);
    return result ? SOLAR_OS_NATIVE_ERROR_FAILED : SOLAR_OS_NATIVE_OK;
}

int solar_os_native_crypto_secure_random(uint8_t *bytes, size_t size)
{
    if (!size) return SOLAR_OS_NATIVE_OK;
    if (!bytes) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    SemaphoreHandle_t lock = rng_lock();
    if (!lock) return SOLAR_OS_NATIVE_ERROR_NO_MEMORY;
    int result = seeded ? 0 : seed_locked();
    uint8_t *cursor = bytes;
    size_t remaining = size;
    while (!result && remaining) {
        const size_t count = remaining < MBEDTLS_CTR_DRBG_MAX_REQUEST ? remaining : MBEDTLS_CTR_DRBG_MAX_REQUEST;
        uint8_t fresh[16];
        esp_fill_random(fresh, sizeof(fresh));
        result = mbedtls_ctr_drbg_random_with_add(&secure_rng, cursor, count, fresh, sizeof(fresh));
        solar_os_secure_wipe(fresh, sizeof(fresh));
        cursor += count;
        remaining -= count;
    }
    xSemaphoreGive(lock);
    if (result) solar_os_secure_wipe(bytes, size);
    return result ? SOLAR_OS_NATIVE_ERROR_FAILED : SOLAR_OS_NATIVE_OK;
}
