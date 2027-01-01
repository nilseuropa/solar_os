#include "solar_os_messaging.h"
#include "solar_os_config.h"

#include <stdatomic.h>

#if SOLAR_OS_PACKAGE_SERVICE_SYSTEM_API
#include <string.h>

#include "solar_os_components.h"
#include "solar_os_native_message_provider_abi.h"
#include "solar_os_native_runtime.h"
#include "solar_os_native_support.h"

static bool provider_id(const char *id)
{
    const char prefix[] = SOLAR_OS_NATIVE_MESSAGE_PROVIDER_PACKAGE_PREFIX;
    return !strncmp(id, prefix, sizeof(prefix) - 1) && id[sizeof(prefix) - 1];
}

static esp_err_t discover_provider(const char *id)
{
    uint32_t lease;
    const void *table;
    int result = solar_os_native_library_acquire(id, SOLAR_OS_NATIVE_MESSAGE_PROVIDER_DISCOVERY_ABI,
        sizeof(solar_os_native_message_provider_discovery_v1_t), &lease, &table);
    if (result == SOLAR_OS_NATIVE_OK) {
        const solar_os_native_message_provider_discovery_v1_t *api = table;
        result = api->discover ? api->discover(lease) : SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
        (void)solar_os_native_library_release(lease);
    }
    return solar_os_native_callback_result(result);
}

static esp_err_t discover_components(void)
{
    esp_err_t first_error = ESP_OK;
    for (size_t i = 0; i < solar_os_component_count(); ++i) {
        const solar_os_component_t *component = solar_os_component_get(i);
        if (component->type != SOLAR_OS_MODULE_TYPE_LIBRARY || !provider_id(component->id)) continue;
        esp_err_t error = discover_provider(component->id);
        if (first_error == ESP_OK && error != ESP_OK) first_error = error;
    }
    return first_error;
}

#if SOLAR_OS_PACKAGE_SERVICE_NATIVE_MODULES
#include "solar_os_module_packages.h"

static esp_err_t discover_libraries(void)
{
    solar_os_module_catalog_t *catalog = NULL;
    esp_err_t error = solar_os_module_catalog_load(&catalog, NULL, 0);
    if (error == ESP_ERR_NOT_FOUND) return ESP_OK;
    if (error != ESP_OK) return error;
    esp_err_t first_error = ESP_OK;
    for (size_t i = 0; i < catalog->count; i++) {
        const solar_os_module_package_t *package = &catalog->packages[i];
        if (package->type != SOLAR_OS_MODULE_TYPE_LIBRARY || !package->compatible ||
            !provider_id(package->id) || solar_os_component_find(SOLAR_OS_MODULE_TYPE_LIBRARY, package->id))
            continue;

        solar_os_module_installed_info_t installed;
        error = solar_os_module_package_inspect(catalog, package->type, package->id, NULL, &installed);
        if (error == ESP_OK && installed.installed &&
            installed.compatibility == SOLAR_OS_MODULE_COMPATIBILITY_VERIFIED) {
            error = discover_provider(package->id);
        }
        if (first_error == ESP_OK && error != ESP_OK) first_error = error;
    }
    solar_os_module_catalog_free(catalog);
    return first_error;
}
#endif
#endif

esp_err_t solar_os_messaging_discover(void)
{
    /* A provider can call Messaging during registration and restore. Avoid
     * running discovery recursively or on two tasks at once. */
    static atomic_flag discovering = ATOMIC_FLAG_INIT;
    if (atomic_flag_test_and_set(&discovering)) return ESP_ERR_INVALID_STATE;

    esp_err_t error = ESP_OK;
#if SOLAR_OS_PACKAGE_SERVICE_SYSTEM_API
    error = discover_components();
#if SOLAR_OS_PACKAGE_SERVICE_NATIVE_MODULES
    const esp_err_t modules_error = discover_libraries();
    if (error == ESP_OK) error = modules_error;
#endif
#endif
    atomic_flag_clear(&discovering);
    return error == ESP_ERR_NOT_FOUND ? ESP_OK : error;
}
