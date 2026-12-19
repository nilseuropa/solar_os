#include "../../modules/reticulum/library.h"

#include <fcntl.h>
#include <string.h>
#include "bootloader_random.h"
#include "esp_random.h"
#include "freertos/semphr.h"
#include "solar_os_config.h"
#include "solar_os_identity.h"
#include "solar_os_native_runtime.h"
#include "solar_os_time.h"
#include "solar_os_wifi.h"

#define RETICULUM_PROVIDER_ID "messaging-reticulum"

/* Match the module's C ABI while using the SDK's real variadic overloads. */
static int file_open(const char *path, int flags, mode_t mode)
{
    return open(path, flags, mode);
}

static int file_control(int fd, int command, int flags)
{
    return fcntl(fd, command, flags);
}

int __xpg_strerror_r(int error, char *out, size_t size);
extern bool __atomic_compare_exchange_4(volatile void *, void *, unsigned, bool, int, int);
extern unsigned __atomic_exchange_4(volatile void *, unsigned, int);
extern unsigned __atomic_fetch_add_4(volatile void *, unsigned, int);

#if !SOLAR_OS_BOARD_HAS_ADC
static esp_err_t lock_absent_adc(void) { return ESP_OK; }
static void unlock_absent_adc(void) {}
#define adc_port_lock lock_absent_adc
#define adc_port_unlock unlock_absent_adc
#endif
#if !CONFIG_BT_ENABLED
static esp_bt_controller_status_t absent_bluetooth(void) { return ESP_BT_CONTROLLER_STATUS_IDLE; }
#define esp_bt_controller_get_status absent_bluetooth
#endif

#if defined(SOLAR_OS_SDK_PSA_CRYPTO)
static int reticulum_md_setup(mbedtls_md_context_t *ctx,
                              const mbedtls_md_info_t *info,
                              int hmac)
{
    const int result = mbedtls_md_setup(ctx, info, 0);
    return result == 0 && hmac ? mbedtls_md_hmac_setup(ctx, info) : result;
}

static int reticulum_sha256(const unsigned char *data, size_t size,
                             unsigned char out[32], int is224)
{
    size_t written;
    if (psa_crypto_init() != PSA_SUCCESS) {
        return -1;
    }
    return psa_hash_compute(is224 ? PSA_ALG_SHA_224 : PSA_ALG_SHA_256,
                            data, size, out, 32, &written);
}

static int reticulum_sha512(const unsigned char *data, size_t size,
                             unsigned char out[64], int is384)
{
    size_t written;
    if (psa_crypto_init() != PSA_SUCCESS) {
        return -1;
    }
    return psa_hash_compute(is384 ? PSA_ALG_SHA_384 : PSA_ALG_SHA_512,
                            data, size, out, 64, &written);
}

#define mbedtls_md_setup reticulum_md_setup
#define mbedtls_sha256 reticulum_sha256
#define mbedtls_sha512 reticulum_sha512
#endif

static const solar_os_reticulum_port_v1_t port = {
    .abi_version = SOLAR_OS_RETICULUM_PORT_ABI,
    .struct_size = sizeof(port),
    .sdk_layout = SOLAR_OS_RETICULUM_PORT_LAYOUT,
    .file_open = file_open,
    .file_control = file_control,
    .log = solar_os_log_vwrite,
#define RETICULUM_CALL(result, name, params, args) .call_##name = name,
#define RETICULUM_VOID(name, params, args) .call_##name = name,
#include "../../modules/reticulum/port_calls.inc"
#undef RETICULUM_VOID
#undef RETICULUM_CALL
};
#if defined(SOLAR_OS_SDK_PSA_CRYPTO)
#undef mbedtls_md_setup
#undef mbedtls_sha256
#undef mbedtls_sha512
#endif

typedef struct {
    uint32_t lease;
    const solar_os_reticulum_library_v1_t *api;
} reticulum_library_t;

static portMUX_TYPE prepare_lock_init = portMUX_INITIALIZER_UNLOCKED;
static StaticSemaphore_t prepare_lock_storage;
static SemaphoreHandle_t prepare_lock;

static esp_err_t library_open(reticulum_library_t *library)
{
    const void *api = NULL;
    int result = solar_os_native_library_acquire(RETICULUM_PROVIDER_ID,
        SOLAR_OS_RETICULUM_LIBRARY_ABI, sizeof(solar_os_reticulum_library_v1_t),
        &library->lease, &api);
    if (result == SOLAR_OS_NATIVE_ERROR_NOT_FOUND) {
        result = solar_os_native_library_acquire(SOLAR_OS_RETICULUM_LIBRARY_ID,
            SOLAR_OS_RETICULUM_LIBRARY_ABI, sizeof(solar_os_reticulum_library_v1_t),
            &library->lease, &api);
    }
    if (result != SOLAR_OS_NATIVE_OK) {
        return result == SOLAR_OS_NATIVE_ERROR_NOT_FOUND ? ESP_ERR_NOT_FOUND : ESP_ERR_INVALID_STATE;
    }
    library->api = api;
    portENTER_CRITICAL(&prepare_lock_init);
    if (prepare_lock == NULL) {
        prepare_lock = xSemaphoreCreateMutexStatic(&prepare_lock_storage);
    }
    portEXIT_CRITICAL(&prepare_lock_init);
    xSemaphoreTake(prepare_lock, portMAX_DELAY);
    result = library->api->prepare(&port);
    xSemaphoreGive(prepare_lock);
    if (result != SOLAR_OS_NATIVE_OK) {
        solar_os_native_library_release(library->lease);
        *library = (reticulum_library_t){0};
        return ESP_ERR_NOT_SUPPORTED;
    }
    return ESP_OK;
}

esp_err_t solar_os_lxmf_init(void)
{
    reticulum_library_t library;
    esp_err_t result = library_open(&library);
    if (result != ESP_OK) {
        return result;
    }
    /* Library ABI v1 restores the provider before looking up an instance.
     * Zero is unassigned, so NOT_FOUND confirms initialization succeeded. */
    solar_os_lxmf_status_t status;
    xSemaphoreTake(prepare_lock, portMAX_DELAY);
    result = library.api->lxmf_status(0, &status);
    xSemaphoreGive(prepare_lock);
    solar_os_native_library_release(library.lease);
    return result == ESP_ERR_NOT_FOUND ? ESP_OK : result;
}
