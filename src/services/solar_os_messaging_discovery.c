#include "solar_os_messaging.h"
#include "solar_os_config.h"

#include <stdatomic.h>

#if SOLAR_OS_PACKAGE_SERVICE_LXMF
#include "solar_os_lxmf.h"
#endif
#if SOLAR_OS_PACKAGE_SERVICE_MESHCORE_COMMON
#include "solar_os_meshcore_instances.h"
#endif
#if SOLAR_OS_PACKAGE_SERVICE_NATIVE_MODULES
#include <string.h>

#include "solar_os_module_packages.h"
#include "solar_os_native_message_provider_abi.h"
#include "solar_os_native_runtime.h"
#include "solar_os_native_support.h"

static esp_err_t discover_libraries(void)
{
    solar_os_module_catalog_t *catalog = NULL;
    esp_err_t error = solar_os_module_catalog_load(&catalog, NULL, 0);
    if (error == ESP_ERR_NOT_FOUND) return ESP_OK;
    if (error != ESP_OK) return error;
    const char prefix[] = SOLAR_OS_NATIVE_MESSAGE_PROVIDER_PACKAGE_PREFIX;
    esp_err_t first_error = ESP_OK;
    for (size_t i = 0; i < catalog->count; i++) {
        const solar_os_module_package_t *package = &catalog->packages[i];
        if (package->type != SOLAR_OS_MODULE_TYPE_LIBRARY || !package->compatible ||
            strncmp(package->id, prefix, sizeof(prefix) - 1) || !package->id[sizeof(prefix) - 1])
            continue;

        solar_os_module_installed_info_t installed;
        error = solar_os_module_package_inspect(catalog, package->type, package->id, NULL, &installed);
        if (error == ESP_OK && installed.installed &&
            installed.compatibility == SOLAR_OS_MODULE_COMPATIBILITY_VERIFIED) {
            uint32_t lease;
            const void *table;
            int result = solar_os_native_library_acquire(package->id,
                SOLAR_OS_NATIVE_MESSAGE_PROVIDER_DISCOVERY_ABI,
                sizeof(solar_os_native_message_provider_discovery_v1_t), &lease, &table);
            if (result == SOLAR_OS_NATIVE_OK) {
                const solar_os_native_message_provider_discovery_v1_t *api = table;
                result = api->discover ? api->discover(lease) : SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
                (void)solar_os_native_library_release(lease);
            }
            error = solar_os_native_callback_result(result);
        }
        if (first_error == ESP_OK && error != ESP_OK) first_error = error;
    }
    solar_os_module_catalog_free(catalog);
    return first_error;
}
#endif

esp_err_t solar_os_messaging_discover(void)
{
    /* A provider can call Messaging during registration and restore. Avoid
     * running discovery recursively or on two tasks at once. */
    static atomic_flag discovering = ATOMIC_FLAG_INIT;
    if (atomic_flag_test_and_set(&discovering)) return ESP_ERR_INVALID_STATE;

    /* The two legacy SDK adapters bind their host tables before they can
     * publish their classes. Their registration and forms use the same
     * Messaging registry as firmware providers and discoverable libraries. */
    static esp_err_t (*const adapters[])(void) = {
#if SOLAR_OS_PACKAGE_SERVICE_MESHCORE_COMMON
        solar_os_meshcore_instances_init,
#endif
#if SOLAR_OS_PACKAGE_SERVICE_LXMF
        solar_os_lxmf_init,
#endif
#if SOLAR_OS_PACKAGE_SERVICE_NATIVE_MODULES
        discover_libraries,
#endif
        NULL,
    };
    esp_err_t first_error = ESP_OK;
    for (size_t i = 0; adapters[i]; i++) {
        const esp_err_t error = adapters[i]();
        if (first_error == ESP_OK && error != ESP_OK && error != ESP_ERR_NOT_FOUND) first_error = error;
    }
    atomic_flag_clear(&discovering);
    return first_error;
}
