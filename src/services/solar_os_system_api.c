#include "solar_os_system_api.h"
#include "generated/native_root_provider_headers.inc"
#include "solar_os_native_app_manifest.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <pthread.h>
#include <errno.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <math.h>

#include "esp_timer.h"
#include "solar_os_native_time_abi.h"
#include "solar_os_native_thread_abi.h"
#include "solar_os_native_libc_abi.h"
#include "solar_os_native_storage_abi.h"
#include "solar_os_native_registry.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "solar_os_config.h"
#include "solar_os_memory.h"
#include "solar_os_native_driver_abi.h"
#include "solar_os_native_support.h"
#include "solar_os_native_job_abi.h"
#if SOLAR_OS_PACKAGE_SERVICE_CONTROLLERS
#endif
#include "solar_os_storage.h"

#if SOLAR_OS_PACKAGE_SERVICE_NATIVE_MODULES
#include "esp_cache.h"
#include "soc/soc.h"
#include "solar_os_native_code_abi.h"
#endif

#ifndef SOLAR_OS_VERSION
#define SOLAR_OS_VERSION "0.0.0"
#endif

/* ESP-IDF gives every FreeRTOS task its own compiler TLS area. Keep the
 * execution-scope stack there so service calls need no cross-core lock or
 * task-list traversal. This does not consume a FreeRTOS TLS pointer slot. */
static _Thread_local native_run_scope_t *native_run_scope_top;

static native_run_scope_t *native_run_scope_current(void)
{
    return native_run_scope_top;
}

void solar_os_system_scope_enter(native_run_scope_t *scope)
{
    scope->next = native_run_scope_top;
    native_run_scope_top = scope;
}

void solar_os_system_scope_leave(native_run_scope_t *scope)
{
    native_run_scope_t **link = &native_run_scope_top;
    while (*link && *link != scope) link = &(*link)->next;
    if (*link) *link = scope->next;
}

void *solar_os_native_run_service_user(void)
{
    native_run_scope_t *scope = native_run_scope_current();
    return scope ? scope->options.service_user : NULL;
}

#ifdef ESP_PLATFORM
__attribute__((noinline)) int solar_os_native_error_result(esp_err_t error)
{
    return solar_os_native_result_value(error);
}
#endif

static const solar_os_native_library_service_api_v1_t native_library_api = {
    .abi_version = SOLAR_OS_NATIVE_LIBRARY_ABI,
    .struct_size = sizeof(native_library_api),
    .acquire = solar_os_native_library_acquire,
    .retain = solar_os_native_library_retain,
    .release = solar_os_native_library_release,
    .unload = solar_os_native_library_unload,
};

static void native_time_sleep_ms(uint32_t milliseconds)
{
    const uint64_t ticks = ((uint64_t)milliseconds * configTICK_RATE_HZ + 999U) / 1000U;
    vTaskDelay(ticks > portMAX_DELAY - 1U ? portMAX_DELAY - 1U : (TickType_t)ticks);
}
static const solar_os_native_time_api_v1_t native_time_api = {
    .abi_version = SOLAR_OS_NATIVE_TIME_ABI, .struct_size = sizeof(native_time_api),
    .now_us = esp_timer_get_time, .sleep_ms = native_time_sleep_ms,
};

#if SOLAR_OS_PACKAGE_SERVICE_NATIVE_MODULES
static void *native_code_publish(void *buffer, size_t bytes)
{
    const uintptr_t data = (uintptr_t)buffer;
#if CONFIG_IDF_TARGET_ARCH_RISCV
    const uintptr_t low = SOC_EXTRAM_LOW, high = SOC_EXTRAM_HIGH;
#else
    const uintptr_t low = SOC_DROM_LOW, high = SOC_DROM_HIGH;
#endif
    if (bytes == 0 || data < low || data >= high ||
        bytes > high - data ||
        !solar_os_memory_is_external(buffer) ||
        !solar_os_memory_is_external((const void *)(data + bytes - 1U))) {
        return NULL;
    }

    if (esp_cache_msync(buffer, bytes, ESP_CACHE_MSYNC_FLAG_DIR_C2M |
                                      ESP_CACHE_MSYNC_FLAG_UNALIGNED) != ESP_OK) {
        return NULL;
    }

#if CONFIG_IDF_TARGET_ESP32P4
    const uintptr_t entry = data;
    const uintptr_t line_mask = CONFIG_CACHE_L2_CACHE_LINE_SIZE - 1U;
#elif CONFIG_IDF_TARGET_ESP32S31
    const uintptr_t entry = data;
    const uintptr_t line_mask = CONFIG_CACHE_L1_ICACHE_LINE_SIZE - 1U;
#else
    /* ESP32-S3 shares the PSRAM MMU between the data and instruction buses. */
    const uintptr_t entry = data + (SOC_IROM_LOW - SOC_DROM_LOW);
    const uintptr_t line_mask = CONFIG_ESP32S3_INSTRUCTION_CACHE_LINE_SIZE - 1U;
#endif
    const uintptr_t begin = entry & ~line_mask;
    const uintptr_t end = (entry + bytes + line_mask) & ~line_mask;
    if (esp_cache_msync((void *)begin, end - begin, ESP_CACHE_MSYNC_FLAG_DIR_M2C |
                                                  ESP_CACHE_MSYNC_FLAG_TYPE_INST) != ESP_OK) {
        return NULL;
    }
    return (void *)entry;
}

static const solar_os_native_code_api_v1_t native_code_api = {
    .abi_version = SOLAR_OS_NATIVE_CODE_ABI,
    .struct_size = sizeof(native_code_api),
    .publish = native_code_publish,
};
#endif

static int *native_errno_location(void) { return &errno; }
static uint32_t native_parse_unsigned(const char *text, char **end, int base)
{ return (uint32_t)strtoul(text, end, base); }
static const char *native_error_name(int32_t error) { return esp_err_to_name(error); }
extern int __xpg_strerror_r(int error, char *out, size_t capacity);

static const solar_os_native_libc_api_v1_t native_libc_api = {
    .abi_version = SOLAR_OS_NATIVE_LIBC_ABI, .struct_size = sizeof(native_libc_api),
    .format = vsnprintf, .parse_float = strtof, .floor_value = floor,
    .exp_float = expf, .floor_float = floorf, .mod_float = fmodf,
    .log_float = logf, .pow_float = powf, .sqrt_float = sqrtf,
    .parse_double = strtod,
    .scale_double = ldexp,
    .explicit_bzero = explicit_bzero,
    .errno_location = native_errno_location, .parse_unsigned = native_parse_unsigned,
    .error_text = __xpg_strerror_r, .error_name = native_error_name,
};

static uint32_t native_system_service_count(void);
static int native_system_service_info(uint32_t index, solar_os_native_system_service_v1_t *info);
static const solar_os_native_system_api_v1_t native_system_api = {
    .abi_version = SOLAR_OS_NATIVE_SYSTEM_ABI, .struct_size = sizeof(native_system_api),
    .service_count = native_system_service_count, .service_info = native_system_service_info,
};

static int native_thread_mutex_create(void **out, uint32_t recursive)
{
    if (!out || recursive > 1U) return EINVAL;
    *out = NULL;
    pthread_mutex_t *mutex = solar_os_memory_alloc(sizeof(*mutex),
        SOLAR_OS_MEMORY_INTERNAL_CRITICAL, "native.mutex");
    if (!mutex) return ENOMEM;
    pthread_mutexattr_t attr;
    int error = pthread_mutexattr_init(&attr);
    if (error) { solar_os_memory_free(mutex); return error; }
    if (recursive) error = pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    if (!error) error = pthread_mutex_init(mutex, &attr);
    pthread_mutexattr_destroy(&attr);
    if (error) { solar_os_memory_free(mutex); return error; }
    *out = mutex;
    return 0;
}
static int native_thread_mutex_lock(void *mutex)
{ return mutex ? pthread_mutex_lock(mutex) : EINVAL; }
static int native_thread_mutex_unlock(void *mutex)
{ return mutex ? pthread_mutex_unlock(mutex) : EINVAL; }
static int native_thread_mutex_destroy(void *mutex)
{
    if (!mutex) return EINVAL;
    const int error = pthread_mutex_destroy(mutex);
    if (!error) solar_os_memory_free(mutex);
    return error;
}
static int native_thread_key_create(uint32_t *out, void (*destructor)(void *))
{
    if (!out) return EINVAL;
    pthread_key_t key;
    const int error = pthread_key_create(&key, destructor);
    if (!error) *out = key;
    return error;
}
static int native_thread_key_delete(uint32_t key) { return pthread_key_delete(key); }
static void *native_thread_key_get(uint32_t key) { return pthread_getspecific(key); }
static int native_thread_key_set(uint32_t key, const void *value)
{ return pthread_setspecific(key, value); }
static int native_thread_condition_create(void **out)
{
    if (!out) return EINVAL;
    *out = NULL;
    pthread_cond_t *condition = solar_os_memory_alloc(sizeof(*condition),
        SOLAR_OS_MEMORY_INTERNAL_CRITICAL, "native.condition");
    if (!condition) return ENOMEM;
    int error = pthread_cond_init(condition, NULL);
    if (error) { solar_os_memory_free(condition); return error; }
    *out = condition;
    return 0;
}
static int native_thread_condition_wait(void *condition, void *mutex)
{ return condition && mutex ? pthread_cond_wait(condition, mutex) : EINVAL; }
static int native_thread_condition_broadcast(void *condition)
{ return condition ? pthread_cond_broadcast(condition) : EINVAL; }
static int native_thread_condition_destroy(void *condition)
{
    if (!condition) return EINVAL;
    int error = pthread_cond_destroy(condition);
    if (!error) solar_os_memory_free(condition);
    return error;
}
typedef struct {
    StaticTask_t task_buffer;
    TaskHandle_t task;
    void (*entry)(void *);
    void *argument;
    StackType_t stack[];
} native_thread_worker_t;
static void native_thread_worker_entry(void *argument)
{
    native_thread_worker_t *worker = argument;
    worker->entry(worker->argument);
    /* The joining task deletes a suspended worker. Its stack/TCB cannot be
     * released while the other CPU still executes the provider's epilogue. */
    vTaskSuspend(NULL);
}
static int native_thread_worker_start(void **out, void (*entry)(void *), void *argument,
                                     uint32_t stack_bytes, uint32_t core)
{
    if (!out) return EINVAL;
    *out = NULL;
    if (!entry || core >= CONFIG_FREERTOS_NUMBER_OF_CORES ||
        stack_bytes < 2048 || stack_bytes > 16384 || stack_bytes % sizeof(StackType_t))
        return EINVAL;
    native_thread_worker_t *worker = solar_os_memory_calloc(1, sizeof(*worker) + stack_bytes,
        SOLAR_OS_MEMORY_INTERNAL_CRITICAL, "native.worker");
    if (!worker) return ENOMEM;
    worker->entry = entry; worker->argument = argument;
    worker->task = xTaskCreateStaticPinnedToCore(native_thread_worker_entry, "native_dl",
        stack_bytes, worker, uxTaskPriorityGet(NULL), worker->stack, &worker->task_buffer, core);
    if (!worker->task) { solar_os_memory_free(worker); return ENOMEM; }
    *out = worker;
    return 0;
}
static int native_thread_worker_join(void *value)
{
    native_thread_worker_t *worker = value;
    if (!worker || worker->task == xTaskGetCurrentTaskHandle()) return EINVAL;
    while (eTaskGetState(worker->task) != eSuspended) vTaskDelay(1);
    vTaskDelete(worker->task);
    solar_os_memory_free(worker);
    return 0;
}
static uint32_t native_compare_exchange_32(volatile uint32_t *word, uint32_t *expected, uint32_t desired)
{ return __atomic_compare_exchange_n(word, expected, desired, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); }
static uint32_t native_exchange_32(volatile uint32_t *word, uint32_t value)
{ return __atomic_exchange_n(word, value, __ATOMIC_SEQ_CST); }
static uint32_t native_fetch_add_32(volatile uint32_t *word, uint32_t value)
{ return __atomic_fetch_add(word, value, __ATOMIC_SEQ_CST); }

static const solar_os_native_thread_api_v1_t native_thread_api = {
    .abi_version = SOLAR_OS_NATIVE_THREAD_ABI, .struct_size = sizeof(native_thread_api),
    .mutex_create = native_thread_mutex_create, .mutex_lock = native_thread_mutex_lock,
    .mutex_unlock = native_thread_mutex_unlock, .mutex_destroy = native_thread_mutex_destroy,
    .key_create = native_thread_key_create, .key_delete = native_thread_key_delete,
    .key_get = native_thread_key_get, .key_set = native_thread_key_set,
    .condition_create = native_thread_condition_create,
    .condition_wait = native_thread_condition_wait,
    .condition_broadcast = native_thread_condition_broadcast,
    .condition_destroy = native_thread_condition_destroy,
    .worker_start = native_thread_worker_start, .worker_join = native_thread_worker_join,
    .compare_exchange_32 = native_compare_exchange_32,
    .exchange_32 = native_exchange_32, .fetch_add_32 = native_fetch_add_32,
};

static const void *native_job_get_service(const char *name,
                                          uint32_t abi_version,
                                          uint32_t minimum_struct_size);

static esp_err_t native_write_utf8(const char *text, size_t text_len)
{
    native_run_scope_t *scope = native_run_scope_current();
    if (text == NULL || (text_len > 0U && (scope == NULL || scope->options.write == NULL))) {
        return ESP_ERR_INVALID_ARG;
    }
    if (text_len == 0U) {
        return ESP_OK;
    }
    return scope->options.write(text, text_len, scope->options.write_user);
}

static const solar_os_native_host_api_v1_t native_host_v1 = {
    .abi_version = SOLAR_OS_NATIVE_ABI_VERSION,
    .struct_size = sizeof(solar_os_native_host_api_v1_t),
    .target = CONFIG_IDF_TARGET,
    .firmware_version = SOLAR_OS_VERSION,
    .write_utf8 = native_write_utf8,
    .get_service = native_job_get_service,
};

const solar_os_native_host_api_v1_t *solar_os_native_host_v1(void)
{
    return &native_host_v1;
}

#if SOLAR_OS_PACKAGE_SERVICE_EXPANSION
static const solar_os_native_driver_registration_api_v1_t native_driver_registration_api = {
    .abi_version = SOLAR_OS_NATIVE_DRIVER_REGISTRATION_ABI,
    .struct_size = sizeof(native_driver_registration_api),
    .register_driver = solar_os_native_register_bound_driver,
};
#endif

static const void *native_get_service(const char *name,
                                      uint32_t abi_version,
                                      uint32_t minimum_struct_size,
                                      bool scoped)
{
    const uint32_t abi = abi_version, minimum = minimum_struct_size;
    if (!name) return NULL;
#include "generated/native_root_early_dispatch.inc"
    native_run_scope_t *scope = scoped ? native_run_scope_current() : NULL;
    if (scope != NULL && scope->options.get_service != NULL) {
        const void *custom = scope->options.get_service(name, abi_version,
            minimum_struct_size, scope->options.service_user);
        if (custom != NULL) return custom;
    }
#include "generated/native_root_providers.inc"
#include "generated/native_root_late_dispatch.inc"
    return NULL;
}

static uint32_t native_system_service_count(void)
{
    return sizeof(native_service_descriptors) / sizeof(native_service_descriptors[0]);
}

static int native_system_service_info(uint32_t index, solar_os_native_system_service_v1_t *info)
{
    if (!info) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    memset(info, 0, sizeof(*info));
    if (index >= native_system_service_count()) return SOLAR_OS_NATIVE_ERROR_NOT_FOUND;
    const native_service_descriptor_t *entry = &native_service_descriptors[index];
    memcpy(info->name, entry->name, strlen(entry->name) + 1U);
    info->abi_version = entry->abi;
    info->flags = entry->flags;
    const void *api = native_get_service(entry->name, entry->abi, 8U, true);
    if (api) {
        uint32_t header[2];
        memcpy(header, api, sizeof(header));
        if (header[0] == entry->abi && header[1] >= sizeof(header)) {
            info->struct_size = header[1];
            info->flags |= SOLAR_OS_NATIVE_SYSTEM_AVAILABLE;
        }
    }
    return SOLAR_OS_NATIVE_OK;
}

static const void *native_job_get_service(const char *name, uint32_t abi, uint32_t size)
{
    return native_get_service(name, abi, size, true);
}

bool solar_os_native_service_available(const char *name, uint32_t abi, uint32_t size)
{
    if (name && !strcmp(name, SOLAR_OS_NATIVE_STORAGE_SERVICE))
        return abi == SOLAR_OS_NATIVE_STORAGE_ABI && size <= sizeof(solar_os_native_storage_api_v1_t);
    return native_get_service(name, abi, size, false) != NULL;
}

static const solar_os_native_job_host_api_v1_t native_job_host_v1 = {
    .abi_version = SOLAR_OS_NATIVE_JOB_LIFECYCLE_ABI,
    .struct_size = sizeof(solar_os_native_job_host_api_v1_t),
    .target = CONFIG_IDF_TARGET,
    .firmware_version = SOLAR_OS_VERSION,
    .register_job = solar_os_native_register_job,
    .get_service = native_job_get_service,
};

const solar_os_native_job_host_api_v1_t *solar_os_native_job_host_v1(void)
{
    return &native_job_host_v1;
}

static const solar_os_native_driver_host_api_v1_t native_driver_host_v1 = {
    .abi_version = SOLAR_OS_NATIVE_DRIVER_LIFECYCLE_ABI,
    .struct_size = sizeof(solar_os_native_driver_host_api_v1_t),
    .target = CONFIG_IDF_TARGET,
    .firmware_version = SOLAR_OS_VERSION,
    .register_driver = solar_os_native_register_driver,
};

const solar_os_native_driver_host_api_v1_t *solar_os_native_driver_host_v1(void)
{
    return &native_driver_host_v1;
}

static const solar_os_native_library_host_api_v1_t native_library_host_v1 = {
    .abi_version = SOLAR_OS_NATIVE_LIBRARY_LIFECYCLE_ABI,
    .struct_size = sizeof(native_library_host_v1),
    .target = CONFIG_IDF_TARGET,
    .firmware_version = SOLAR_OS_VERSION,
    .register_library = solar_os_native_register_library,
    .get_service = native_job_get_service,
};

const solar_os_native_library_host_api_v1_t *solar_os_native_library_host_v1(void)
{
    return &native_library_host_v1;
}

static esp_err_t native_run_firmware(int (*entry)(int, char **), int argc,
                                      char **argv,
                                      const solar_os_native_run_options_t *options,
                                      int *exit_status)
{
    if (!entry || argc < 1 || !argv || !options || !options->write ||
        !exit_status) return ESP_ERR_INVALID_ARG;
    native_run_scope_t scope = {.options = *options};
    solar_os_system_scope_enter(&scope);
    *exit_status = entry(argc, argv);
    if (options->cleanup) options->cleanup(options->service_user);
    solar_os_system_scope_leave(&scope);
    return ESP_OK;
}

esp_err_t solar_os_native_run_builtin(int (*entry)(int, char **), int argc,
    char **argv, const solar_os_native_run_options_t *options, int *exit_status)
{
    static atomic_bool running;
    if (!options || options->expected_manifest) return ESP_ERR_INVALID_ARG;
    if (atomic_exchange(&running, true)) return ESP_ERR_INVALID_STATE;
    const esp_err_t result = native_run_firmware(entry, argc, argv, options, exit_status);
    atomic_store(&running, false);
    return result;
}

esp_err_t solar_os_native_run_compiled_app(const solar_os_component_t *component,
    int argc, char **argv, const solar_os_native_run_options_t *options, int *exit_status)
{
    if (!component || !component->id || component->type != SOLAR_OS_MODULE_TYPE_APP ||
        component != solar_os_component_find(SOLAR_OS_MODULE_TYPE_APP, component->id) ||
        component->lifecycle_abi != 2U || !solar_os_native_app_manifest_valid(component->manifest) ||
        strcmp(component->id, component->manifest->id) || !options || !options->expected_manifest ||
        memcmp(component->manifest, options->expected_manifest, sizeof(*component->manifest)))
        return ESP_ERR_INVALID_ARG;
    return native_run_firmware(component->entry, argc, argv, options, exit_status);
}
