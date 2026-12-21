#include "solar_os_arguments.h"

#include <string.h>

esp_err_t solar_os_arguments_measure(int argc, const char *const *argv, size_t *bytes)
{
    if (argc < 0 || argc > SOLAR_OS_APP_ARG_MAX || (argc > 0 && argv == NULL)) return ESP_ERR_INVALID_ARG;
    size_t size = 0;
    for (int i = 0; i < argc; i++) {
        if (argv[i] == NULL) return ESP_ERR_INVALID_ARG;
        const size_t length = strlen(argv[i]);
        if (length >= SOLAR_OS_APP_ARGS_CAPACITY - size) return ESP_ERR_INVALID_SIZE;
        size += length + 1U;
    }
    if (bytes != NULL) *bytes = size;
    return ESP_OK;
}

esp_err_t solar_os_arguments_set(solar_os_arguments_t *args, int argc, const char *const *argv,
                                 const char *cwd, solar_os_memory_class_t memory)
{
    size_t bytes;
    const esp_err_t error = solar_os_arguments_measure(argc, argv, &bytes);
    if (error != ESP_OK) return error;
    if (cwd == NULL) cwd = "";
    const size_t cwd_len = strlen(cwd);
    if (cwd_len >= SOLAR_OS_STORAGE_LONG_PATH_MAX) return ESP_ERR_INVALID_SIZE;

    solar_os_arguments_t next = {.argc = argc, .cwd_offset = (uint16_t)bytes};
    char *buffer = next.small;
    if (bytes + cwd_len + 1U > sizeof(next.small)) {
        next.heap = solar_os_memory_alloc(bytes + cwd_len + 1U, memory, "arguments");
        if (next.heap == NULL) return ESP_ERR_NO_MEM;
        buffer = next.heap;
    }
    size_t used = 0;
    for (int i = 0; i < argc; i++) {
        const size_t length = strlen(argv[i]) + 1U;
        next.offsets[i] = (uint16_t)used;
        memcpy(buffer + used, argv[i], length);
        used += length;
    }
    memcpy(buffer + used, cwd, cwd_len + 1U);
    if (args->heap != NULL) solar_os_memory_free(args->heap);
    *args = next;
    return ESP_OK;
}

void solar_os_arguments_clear(solar_os_arguments_t *args)
{
    if (args->heap != NULL) solar_os_memory_free(args->heap);
    *args = (solar_os_arguments_t){0};
}
