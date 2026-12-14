#include "solar_os_meshcore_client.h"
#include "../../modules/meshcore/library.h"
#include "freertos/semphr.h"
#include "solar_os_config.h"
#include "solar_os_native_runtime.h"

extern bool __atomic_test_and_set(volatile void *address, int order);

/* The ELF loader maps no TLS sections. Preserve per-task instance selection
 * with a firmware slot, including calls from the Messaging registry. */
static _Thread_local struct meshcore_instance *selected_instance;
static _Thread_local solar_os_meshcore_library_t scoped_library;

static struct meshcore_instance **selected_instance_slot(void)
{
    return &selected_instance;
}

#define MESHCORE_COMMON(name) .call_##name = name,
#if SOLAR_OS_PACKAGE_SERVICE_MESHCORE
#define MESHCORE_RADIO(name) MESHCORE_COMMON(name)
#else
#define MESHCORE_RADIO(name)
#endif
#if SOLAR_OS_PACKAGE_SERVICE_MESHCORE_BLE
#define MESHCORE_BLE(name) MESHCORE_COMMON(name)
#else
#define MESHCORE_BLE(name)
#endif

/* The SDK accesses these synchronization objects in critical sections. */
static portMUX_TYPE radio_lock = portMUX_INITIALIZER_UNLOCKED;
static portMUX_TYPE ble_lock = portMUX_INITIALIZER_UNLOCKED;
static portMUX_TYPE stream_lock = portMUX_INITIALIZER_UNLOCKED;
static StaticSemaphore_t stream_mutex_storage;

static const solar_os_meshcore_port_v1_t port = {
    .abi_version = SOLAR_OS_MESHCORE_PORT_ABI,
    .struct_size = sizeof(port),
    .sdk_layout = SOLAR_OS_MESHCORE_PORT_LAYOUT,
    .radio = SOLAR_OS_PACKAGE_SERVICE_MESHCORE,
    .ble = SOLAR_OS_PACKAGE_SERVICE_MESHCORE_BLE,
    .reclaiming = solar_os_native_library_reclaiming,
    .radio_lock = &radio_lock,
    .ble_lock = &ble_lock,
    .stream_lock = &stream_lock,
    .stream_mutex_storage = &stream_mutex_storage,
    .selected_instance_slot = selected_instance_slot,
    .log = esp_log_va,
    .format = vsnprintf,
    .format_unbounded = vsprintf,
    .scan = vsscanf,
#define MESHCORE_PORT(group, result, name, params, args) MESHCORE_##group(name)
#define MESHCORE_PORT_VOID(group, name, params, args) MESHCORE_##group(name)
#include "../../modules/meshcore/port_calls.inc"
#undef MESHCORE_PORT_VOID
#undef MESHCORE_PORT
};
#undef MESHCORE_BLE
#undef MESHCORE_RADIO
#undef MESHCORE_COMMON

static portMUX_TYPE prepare_lock_init = portMUX_INITIALIZER_UNLOCKED;
static StaticSemaphore_t prepare_lock_storage;
static SemaphoreHandle_t prepare_lock;

static void library_close(solar_os_meshcore_library_t *library)
{
    if (library->lease) solar_os_native_library_release(library->lease);
    *library = (solar_os_meshcore_library_t){0};
}

static esp_err_t library_open(solar_os_meshcore_library_t *library)
{
    const void *api = NULL;
    int result = solar_os_native_library_acquire(SOLAR_OS_MESHCORE_LIBRARY_ID,
        SOLAR_OS_MESHCORE_LIBRARY_ABI, sizeof(solar_os_meshcore_library_v1_t),
        &library->lease, &api);
    if (result != SOLAR_OS_NATIVE_OK) {
        switch (result) {
        case SOLAR_OS_NATIVE_ERROR_NOT_FOUND: return ESP_ERR_NOT_FOUND;
        case SOLAR_OS_NATIVE_ERROR_NO_MEMORY: return ESP_ERR_NO_MEM;
        case SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED: return ESP_ERR_NOT_SUPPORTED;
        default: return ESP_ERR_INVALID_STATE;
        }
    }
    library->api = api;
    portENTER_CRITICAL(&prepare_lock_init);
    if (!prepare_lock) prepare_lock = xSemaphoreCreateMutexStatic(&prepare_lock_storage);
    portEXIT_CRITICAL(&prepare_lock_init);
    xSemaphoreTake(prepare_lock, portMAX_DELAY);
    result = library->api->prepare(&port);
    xSemaphoreGive(prepare_lock);
    if (result == SOLAR_OS_NATIVE_OK) return ESP_OK;
    library_close(library);
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t solar_os_meshcore_instances_init(void)
{
    solar_os_meshcore_library_t library = {0};
    esp_err_t error = library_open(&library);
    if (error == ESP_OK) {
        error = library.api->init();
        library_close(&library);
    }
    return error;
}

esp_err_t solar_os_meshcore_instance_begin(unsigned kind, solar_os_messaging_provider_id_t id, void **scope)
{
    if (!scope) return ESP_ERR_INVALID_ARG;
    *scope = NULL;
    if (scoped_library.lease) return scoped_library.api->begin(kind, id, scope);

    solar_os_meshcore_library_t library = {0};
    esp_err_t error = library_open(&library);
    if (error != ESP_OK) return error;
    error = library.api->begin(kind, id, scope);
    if (error == ESP_OK && *scope) scoped_library = library;
    else library_close(&library);
    return error;
}

void solar_os_meshcore_legacy_end(void *scope)
{
    if (!scope) return;
    scoped_library.api->end(scope);
    library_close(&scoped_library);
}

esp_err_t solar_os_meshcore_worker_open(solar_os_meshcore_library_t *worker, unsigned kind,
                                       int argc, const char *const *argv)
{
    esp_err_t error = library_open(worker);
    if (error == ESP_OK) {
        error = argc ? worker->api->bind(kind, argc, argv) : worker->api->init();
        if (error != ESP_OK) library_close(worker);
    }
    return error;
}

void solar_os_meshcore_worker_poll(const solar_os_meshcore_library_t *worker, unsigned kind)
{
    worker->api->poll(kind);
}

void solar_os_meshcore_worker_close(solar_os_meshcore_library_t *worker, unsigned kind)
{
    if (worker->api) worker->api->stop(kind);
    library_close(worker);
}

void solar_os_meshcore_instances_cancel(unsigned kind)
{
    solar_os_meshcore_library_t library = {0};
    if (library_open(&library) == ESP_OK) {
        library.api->cancel(kind);
        library_close(&library);
    }
}

#define MESHCORE_DEFINE(result, name, params, args, fallback) \
    result name params \
    { \
        if (scoped_library.lease) return scoped_library.api->call_##name args; \
        solar_os_meshcore_library_t library = {0}; \
        esp_err_t error = library_open(&library); \
        if (error != ESP_OK) return fallback; \
        result value = library.api->call_##name args; \
        library_close(&library); \
        return value; \
    }
#define MESHCORE_COMMON MESHCORE_DEFINE
#if SOLAR_OS_PACKAGE_SERVICE_MESHCORE
#define MESHCORE_RADIO MESHCORE_DEFINE
#else
#define MESHCORE_RADIO(result, name, params, args, fallback)
#endif
#if SOLAR_OS_PACKAGE_SERVICE_MESHCORE_BLE
#define MESHCORE_BLE MESHCORE_DEFINE
#else
#define MESHCORE_BLE(result, name, params, args, fallback)
#endif
#define MESHCORE_CALL(group, result, name, params, args, fallback) \
    MESHCORE_##group(result, name, params, args, fallback)
#include "../../modules/meshcore/api_calls.inc"
#undef MESHCORE_CALL
#undef MESHCORE_BLE
#undef MESHCORE_RADIO
#undef MESHCORE_COMMON
#undef MESHCORE_DEFINE

#if SOLAR_OS_PACKAGE_SERVICE_MESHCORE_BLE
const char *solar_os_meshcore_ble_state_name(solar_os_meshcore_ble_state_t state)
{
    switch (state) {
    case SOLAR_OS_MESHCORE_BLE_STOPPED: return "stopped";
    case SOLAR_OS_MESHCORE_BLE_CONNECTING: return "connecting";
    case SOLAR_OS_MESHCORE_BLE_PAIRING: return "pairing";
    case SOLAR_OS_MESHCORE_BLE_SYNCING: return "syncing";
    case SOLAR_OS_MESHCORE_BLE_ONLINE: return "online";
    case SOLAR_OS_MESHCORE_BLE_BACKOFF: return "backoff";
    default: return "unknown";
    }
}

#endif
