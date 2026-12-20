#include "solar_os_native_saved_config.h"
#include "solar_os_native_saved_config_abi.h"
#include "solar_os_native_handles.h"
#include "solar_os_native_support.h"
#include "solar_os_saved_config.h"

typedef struct {
    solar_os_saved_config_t store;
    char name[16];
} native_config_t;

static int config_destroy(void *state)
{
    solar_os_memory_free(state);
    return SOLAR_OS_NATIVE_OK;
}

static int config_open(const char *name, solar_os_native_handle_t *id)
{
    if (!id) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    *id = 0;
    const size_t size = name ? strnlen(name, sizeof(((native_config_t *)0)->name)) : 0;
    if (!size || size >= sizeof(((native_config_t *)0)->name) ||
        strspn(name, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") != size)
        return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    native_config_t *state = solar_os_memory_calloc(1, sizeof(*state),
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "native.settings");
    if (!state) return SOLAR_OS_NATIVE_ERROR_NO_MEMORY;
    memcpy(state->name, name, size + 1U);
    const int result = solar_os_native_handle_create(SOLAR_OS_NATIVE_HANDLE_SAVED_CONFIG,
        state, config_destroy, id);
    if (result != SOLAR_OS_NATIVE_OK) config_destroy(state);
    return result;
}

static int config_load(solar_os_native_handle_t id, void *bytes, size_t capacity,
    size_t *size, solar_os_native_saved_config_validate_fn validate)
{
    if (!size || !bytes || !capacity || capacity > SOLAR_OS_NATIVE_SAVED_CONFIG_MAX || !validate)
        return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    *size = 0;
    void *state;
    int result = solar_os_native_handle_acquire_exclusive(id, SOLAR_OS_NATIVE_HANDLE_SAVED_CONFIG, &state);
    if (result != SOLAR_OS_NATIVE_OK) return result;
    native_config_t *config = state;
    result = solar_os_native_result(solar_os_saved_config_load(&config->store, config->name,
        config->name, "settings", bytes, capacity, size, validate));
    solar_os_native_handle_release_exclusive(id);
    return result;
}

static int config_save(solar_os_native_handle_t id, const void *bytes, size_t size)
{
    if (!bytes || !size || size > SOLAR_OS_NATIVE_SAVED_CONFIG_MAX)
        return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    void *state;
    int result = solar_os_native_handle_acquire_exclusive(id, SOLAR_OS_NATIVE_HANDLE_SAVED_CONFIG, &state);
    if (result != SOLAR_OS_NATIVE_OK) return result;
    native_config_t *config = state;
    result = solar_os_native_result(solar_os_saved_config_save(&config->store, config->name, bytes, size));
    solar_os_native_handle_release_exclusive(id);
    return result;
}

static int config_close(solar_os_native_handle_t id)
{
    return solar_os_native_handle_close_kind(id, SOLAR_OS_NATIVE_HANDLE_SAVED_CONFIG);
}

static const solar_os_native_saved_config_api_v1_t saved_config_api = {
    .abi_version = SOLAR_OS_NATIVE_SAVED_CONFIG_ABI, .struct_size = sizeof(saved_config_api),
    .open = config_open, .load = config_load, .save = config_save, .close = config_close,
};

const void *solar_os_native_saved_config_get_service(const char *name, uint32_t abi, uint32_t minimum)
{
#include "generated/native_saved_config_dispatch.inc"
    return NULL;
}
