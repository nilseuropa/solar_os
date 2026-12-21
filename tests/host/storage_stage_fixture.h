#pragma once

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "solar_os_memory.h"
#include "solar_os_storage.h"

void *solar_os_memory_alloc(size_t bytes, solar_os_memory_class_t kind, const char *tag)
{
    (void)kind;
    (void)tag;
    return malloc(bytes);
}

bool solar_os_storage_join_child(char *out, size_t capacity, const char *directory, const char *name)
{
    size_t length = strlen(directory);
    const char *separator = length && directory[length - 1U] != '/' ? "/" : "";
    const int written = snprintf(out, capacity, "%s%s%s", directory, separator, name);
    return written >= 0 && (size_t)written < capacity;
}

esp_err_t solar_os_storage_check_destination(const char *path)
{
    return path != NULL && strlen(path) < SOLAR_OS_STORAGE_LONG_PATH_MAX ? ESP_OK : ESP_ERR_INVALID_SIZE;
}

esp_err_t solar_os_storage_stage_file(const char *path, char **staged, char **backup, FILE **file)
{
    const char *slash = strrchr(path, '/');
    const size_t prefix = slash ? (size_t)(slash - path) + 1U : 0U;
    const size_t capacity = prefix + sizeof(".part-XXXXXX");
    *staged = malloc(capacity);
    *backup = malloc(capacity);
    *file = NULL;
    if (*staged != NULL && *backup != NULL) {
        snprintf(*staged, capacity, "%.*s.part-XXXXXX", (int)prefix, path);
        const int fd = mkstemp(*staged);
        if (fd >= 0) {
            *file = fdopen(fd, "wb");
            if (*file != NULL) {
                snprintf(*backup, capacity, "%s", *staged);
                (*backup)[prefix + 1U] = 'b';
                return ESP_OK;
            }
            close(fd);
            unlink(*staged);
        }
    }
    free(*staged);
    free(*backup);
    *staged = NULL;
    *backup = NULL;
    return ESP_FAIL;
}
