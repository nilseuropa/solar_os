#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "solar_os.h"
#include "solar_os_memory.h"
#include "solar_os_native_file_io.h"
#include "solar_os_native_file_io_abi.h"
#include "solar_os_native_handles.h"
#include "solar_os_storage.h"

static const solar_os_app_t app, other_app;
static const solar_os_app_t *owner = &app;
static const char *root;
static unsigned allocations;
static bool busy;

const solar_os_app_t *solar_os_application_descriptor(void) { return owner; }

void *solar_os_memory_alloc(size_t size, solar_os_memory_class_t cls, const char *tag)
{
    assert(cls == SOLAR_OS_MEMORY_EXTERNAL_PREFERRED && tag);
    void *p = malloc(size);
    if (p) ++allocations;
    return p;
}

void solar_os_memory_free(void *p)
{
    if (p) --allocations;
    free(p);
}

void solar_os_disk_image_registry_lock(void) {}
void solar_os_disk_image_registry_unlock(void) {}
bool solar_os_disk_image_path_busy(const char *path) { assert(path); return busy; }

esp_err_t solar_os_storage_normalize_path(const char *in, char *out, size_t capacity)
{
    if (!in || strlen(in) >= capacity) return ESP_ERR_INVALID_SIZE;
    memcpy(out, in, strlen(in) + 1U);
    return ESP_OK;
}

esp_err_t solar_os_storage_path_mount_point(const char *path, char *out, size_t capacity)
{
    size_t length = strlen(root);
    if (strncmp(path, root, length) || (path[length] && path[length] != '/')) return ESP_ERR_NOT_FOUND;
    return solar_os_storage_normalize_path(root, out, capacity);
}

esp_err_t solar_os_storage_check_destination(const char *path)
{
    (void)path;
    return ESP_OK;
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    root = argv[1];
    const solar_os_native_file_io_api_v1_t *api =
        solar_os_native_file_io_get_service("fs.io", 1, sizeof(*api));
    assert(api);
    char path[512];
    snprintf(path, sizeof(path), "%s/file", root);
    solar_os_native_handle_t handle, duplicate;
    size_t bytes;
    const uint32_t rw = SOLAR_OS_NATIVE_FILE_READ | SOLAR_OS_NATIVE_FILE_WRITE;
    const uint32_t create = rw | SOLAR_OS_NATIVE_FILE_CREATE | SOLAR_OS_NATIVE_FILE_EXCLUSIVE;
    assert(!api->open(path, create, &handle));
    assert(api->open(path, create, &duplicate) == SOLAR_OS_NATIVE_ERROR_EXISTS && !duplicate);
    assert(!api->write(handle, "abcdef", 6, &bytes) && bytes == 6);
    uint64_t position;
    assert(!api->seek(handle, 2, SOLAR_OS_NATIVE_FILE_SEEK_START, &position) && position == 2);
    assert(!api->write(handle, "XY", 2, &bytes) && bytes == 2);
    assert(!api->sync(handle));
    solar_os_native_file_stat_v1_t meta, by_path;
    assert(!api->file_stat(handle, &meta) && meta.bytes == 6 && S_ISREG(meta.mode));
    assert(!api->path_stat(path, &by_path) && by_path.inode == meta.inode && by_path.device == meta.device);
    owner = &other_app;
    assert(api->close(handle) == SOLAR_OS_NATIVE_ERROR_NOT_FOUND);
    assert(api->write(handle, "Z", 1, &bytes) == SOLAR_OS_NATIVE_ERROR_NOT_FOUND);
    owner = &app;
    busy = true;
    assert(api->write(handle, "Z", 1, &bytes) == SOLAR_OS_NATIVE_ERROR_BUSY);
    assert(api->set_times(path, 1234567890, 1234567890) == SOLAR_OS_NATIVE_ERROR_BUSY);
    busy = false;
    assert(!api->close(handle));
    assert(!api->set_times(path, 1234567890, 1234567890));
    assert(!api->path_stat(path, &by_path) && by_path.modified_seconds == 1234567890);

    /* A failed exclusive create or unavailable handle must preserve existing data. */
    unsigned opened = 0;
    while (!api->open(path, SOLAR_OS_NATIVE_FILE_READ, &handle)) ++opened;
    assert(opened > 0 && opened < 1024);
    assert(api->open(path, rw | SOLAR_OS_NATIVE_FILE_TRUNCATE, &handle) == SOLAR_OS_NATIVE_ERROR_NO_MEMORY);
    assert(!solar_os_native_handle_close_owner(&app));
    assert(!allocations && !solar_os_native_handle_count());
    assert(!api->open(path, SOLAR_OS_NATIVE_FILE_READ, &handle));
    char content[7] = {0};
    assert(!api->read(handle, content, sizeof(content) - 1U, &bytes));
    assert(bytes == 6 && !strcmp(content, "abXYef"));
    assert(!api->close(handle));

    assert(!api->directory_open(root, &handle));
    char name[256];
    bool available, found = false;
    do {
        assert(!api->directory_read(handle, name, sizeof(name), &available));
        if (available && !strcmp(name, "file")) found = true;
    } while (available);
    assert(found);
    assert(!solar_os_native_handle_close_owner(&app));
    assert(!allocations && !solar_os_native_handle_count());
    puts("Native open, exclusive create, metadata, owner cleanup and directory iteration passed");
    return 0;
}
