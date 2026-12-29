#pragma once
#include "solar_os_native_service_abi.h"

#define SOLAR_OS_NATIVE_FILE_IO_SERVICE "fs.io"
#define SOLAR_OS_NATIVE_FILE_IO_ABI 1U
#define SOLAR_OS_NATIVE_FILE_READ 1U
#define SOLAR_OS_NATIVE_FILE_WRITE 2U
#define SOLAR_OS_NATIVE_FILE_CREATE 4U
#define SOLAR_OS_NATIVE_FILE_EXCLUSIVE 8U
#define SOLAR_OS_NATIVE_FILE_TRUNCATE 16U
#define SOLAR_OS_NATIVE_FILE_APPEND 32U
#define SOLAR_OS_NATIVE_FILE_SEEK_START 0U
#define SOLAR_OS_NATIVE_FILE_SEEK_CURRENT 1U
#define SOLAR_OS_NATIVE_FILE_SEEK_END 2U

typedef struct {
    uint64_t bytes, device, inode;
    int64_t accessed_seconds, modified_seconds, changed_seconds;
    uint32_t mode, links, uid, gid;
} solar_os_native_file_stat_v1_t;

/* Foreground-owned open files. Exclusive creation and append use the
 * filesystem's atomic open flags. Operations on a handle are serialized by
 * its caller. The host closes leftover handles when the foreground exits. */
typedef struct {
    uint32_t abi_version, struct_size;
    int (*open)(const char *path, uint32_t flags, solar_os_native_handle_t *handle);
    int (*close)(solar_os_native_handle_t handle);
    int (*read)(solar_os_native_handle_t handle, void *data, size_t capacity, size_t *bytes);
    int (*write)(solar_os_native_handle_t handle, const void *data, size_t size, size_t *bytes);
    int (*seek)(solar_os_native_handle_t handle, int64_t offset, uint32_t origin, uint64_t *position);
    int (*sync)(solar_os_native_handle_t handle);
    int (*file_stat)(solar_os_native_handle_t handle, solar_os_native_file_stat_v1_t *metadata);
    int (*path_stat)(const char *path, solar_os_native_file_stat_v1_t *metadata);
    int (*set_times)(const char *path, int64_t accessed_seconds, int64_t modified_seconds);
    int (*directory_open)(const char *path, solar_os_native_handle_t *handle);
    int (*directory_read)(solar_os_native_handle_t handle, char *name, size_t capacity, bool *available);
    int (*directory_close)(solar_os_native_handle_t handle);
} solar_os_native_file_io_api_v1_t;
