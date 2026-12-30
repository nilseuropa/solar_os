#include "solar_os_native_file_io_abi.h"
#include "solar_os_native_file_io.h"

#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>
#include "solar_os.h"
#include "solar_os_disk_image.h"
#include "solar_os_memory.h"
#include "solar_os_native_handles.h"
#include "solar_os_native_support.h"
#include "solar_os_storage.h"

typedef struct {
    int fd;
    char path[SOLAR_OS_STORAGE_LONG_PATH_MAX];
} native_file_t;

static int file_error(void)
{
    switch (errno) {
    case ENOENT: return SOLAR_OS_NATIVE_ERROR_NOT_FOUND;
    case EEXIST: return SOLAR_OS_NATIVE_ERROR_EXISTS;
    case ENOSPC: return SOLAR_OS_NATIVE_ERROR_NO_SPACE;
    case EACCES: case EPERM: case EROFS: return SOLAR_OS_NATIVE_ERROR_PERMISSION;
    case EINVAL: return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    case ENOMEM: case EMFILE: case ENFILE: return SOLAR_OS_NATIVE_ERROR_NO_MEMORY;
    case EBUSY: return SOLAR_OS_NATIVE_ERROR_BUSY;
    case EFBIG: case ENAMETOOLONG: case EOVERFLOW: return SOLAR_OS_NATIVE_ERROR_INVALID_SIZE;
    default: return SOLAR_OS_NATIVE_ERROR_IO;
    }
}

static int file_path(const char *path, bool write, char *out, size_t capacity)
{
    if (!path || *path != '/') return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    int result = solar_os_native_result(solar_os_storage_normalize_path(path, out, capacity));
    char mount[SOLAR_OS_STORAGE_MOUNT_POINT_MAX];
    if (!result) result = solar_os_native_result(solar_os_storage_path_mount_point(out, mount, sizeof(mount)));
    if (!result && write) {
        result = solar_os_native_result(solar_os_storage_check_destination(out));
        if (!result && solar_os_disk_image_path_busy(out)) result = SOLAR_OS_NATIVE_ERROR_BUSY;
    }
    return result;
}

static int file_destroy(void *value)
{
    native_file_t *file = value;
    if (file->fd >= 0) (void)close(file->fd);
    solar_os_memory_free(file);
    return SOLAR_OS_NATIVE_OK;
}

static int file_open(const char *path, uint32_t flags, solar_os_native_handle_t *handle)
{
    if (!handle) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    *handle = 0;
    const void *owner = solar_os_application_descriptor();
    const uint32_t access = flags & (SOLAR_OS_NATIVE_FILE_READ | SOLAR_OS_NATIVE_FILE_WRITE);
    const uint32_t mutations = SOLAR_OS_NATIVE_FILE_CREATE | SOLAR_OS_NATIVE_FILE_EXCLUSIVE |
        SOLAR_OS_NATIVE_FILE_TRUNCATE | SOLAR_OS_NATIVE_FILE_APPEND;
    if (!owner || !access || (flags & ~(mutations | access)) ||
        ((flags & mutations) && !(access & SOLAR_OS_NATIVE_FILE_WRITE)) ||
        ((flags & SOLAR_OS_NATIVE_FILE_EXCLUSIVE) && !(flags & SOLAR_OS_NATIVE_FILE_CREATE)))
        return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    int mode = access == SOLAR_OS_NATIVE_FILE_READ ? O_RDONLY :
        access == SOLAR_OS_NATIVE_FILE_WRITE ? O_WRONLY : O_RDWR;
    if (flags & SOLAR_OS_NATIVE_FILE_CREATE) mode |= O_CREAT;
    if (flags & SOLAR_OS_NATIVE_FILE_EXCLUSIVE) mode |= O_EXCL;
    if (flags & SOLAR_OS_NATIVE_FILE_TRUNCATE) mode |= O_TRUNC;
    if (flags & SOLAR_OS_NATIVE_FILE_APPEND) mode |= O_APPEND;
    native_file_t *file = solar_os_memory_alloc(sizeof(*file),
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "native.file");
    if (!file) return SOLAR_OS_NATIVE_ERROR_NO_MEMORY;
    file->fd = -1;
    int result = solar_os_native_handle_create_owned(SOLAR_OS_NATIVE_HANDLE_FILE, file, file_destroy, owner, handle);
    if (result) {
        file_destroy(file);
        return result;
    }
    solar_os_disk_image_registry_lock();
    result = file_path(path, (access & SOLAR_OS_NATIVE_FILE_WRITE) != 0, file->path, sizeof(file->path));
    if (!result) {
        file->fd = open(file->path, mode, 0666);
        if (file->fd < 0) result = file_error();
    }
    solar_os_disk_image_registry_unlock();
    if (result) {
        (void)solar_os_native_handle_close_owned(*handle, SOLAR_OS_NATIVE_HANDLE_FILE, owner);
        *handle = 0;
    }
    return result;
}

static native_file_t *file_acquire(solar_os_native_handle_t handle)
{
    return solar_os_native_handle_acquire_owned(handle, SOLAR_OS_NATIVE_HANDLE_FILE,
        solar_os_application_descriptor());
}

static int file_close(solar_os_native_handle_t handle)
{
    native_file_t *file = file_acquire(handle);
    if (!file) return SOLAR_OS_NATIVE_ERROR_NOT_FOUND;
    int result = close(file->fd) ? file_error() : SOLAR_OS_NATIVE_OK;
    file->fd = -1;
    solar_os_native_handle_release(handle);
    int retired = solar_os_native_handle_close_owned(handle, SOLAR_OS_NATIVE_HANDLE_FILE,
        solar_os_application_descriptor());
    return result ? result : retired;
}

static int file_read(solar_os_native_handle_t handle, void *data, size_t capacity, size_t *bytes)
{
    if (!bytes || (!data && capacity) || capacity > INT_MAX) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    *bytes = 0;
    native_file_t *file = file_acquire(handle);
    if (!file) return SOLAR_OS_NATIVE_ERROR_NOT_FOUND;
    ssize_t count = read(file->fd, data, capacity);
    int result = count < 0 ? file_error() : SOLAR_OS_NATIVE_OK;
    if (!result) *bytes = (size_t)count;
    solar_os_native_handle_release(handle);
    return result;
}

static int file_write(solar_os_native_handle_t handle, const void *data, size_t size, size_t *bytes)
{
    if (!bytes || (!data && size) || size > INT_MAX) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    *bytes = 0;
    native_file_t *file = file_acquire(handle);
    if (!file) return SOLAR_OS_NATIVE_ERROR_NOT_FOUND;
    solar_os_disk_image_registry_lock();
    int result = SOLAR_OS_NATIVE_ERROR_BUSY;
    if (!solar_os_disk_image_path_busy(file->path)) {
        ssize_t count = write(file->fd, data, size);
        result = count < 0 ? file_error() : SOLAR_OS_NATIVE_OK;
        if (!result) *bytes = (size_t)count;
    }
    solar_os_disk_image_registry_unlock();
    solar_os_native_handle_release(handle);
    return result;
}

static int file_seek(solar_os_native_handle_t handle, int64_t offset, uint32_t origin, uint64_t *position)
{
    if (!position || origin > SOLAR_OS_NATIVE_FILE_SEEK_END || (off_t)offset != offset)
        return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    native_file_t *file = file_acquire(handle);
    if (!file) return SOLAR_OS_NATIVE_ERROR_NOT_FOUND;
    const int origins[] = {SEEK_SET, SEEK_CUR, SEEK_END};
    off_t value = lseek(file->fd, (off_t)offset, origins[origin]);
    int result = value < 0 ? file_error() : SOLAR_OS_NATIVE_OK;
    if (!result) *position = (uint64_t)value;
    solar_os_native_handle_release(handle);
    return result;
}

static int file_sync(solar_os_native_handle_t handle)
{
    native_file_t *file = file_acquire(handle);
    if (!file) return SOLAR_OS_NATIVE_ERROR_NOT_FOUND;
    int result = fsync(file->fd) ? file_error() : SOLAR_OS_NATIVE_OK;
    solar_os_native_handle_release(handle);
    return result;
}

static void copy_stat(const struct stat *value, solar_os_native_file_stat_v1_t *out)
{
    *out = (solar_os_native_file_stat_v1_t){
        .bytes = value->st_size, .device = value->st_dev, .inode = value->st_ino,
        .accessed_seconds = value->st_atime, .modified_seconds = value->st_mtime,
        .changed_seconds = value->st_ctime, .mode = value->st_mode,
        .links = value->st_nlink, .uid = value->st_uid, .gid = value->st_gid,
    };
}

static int file_stat(solar_os_native_handle_t handle, solar_os_native_file_stat_v1_t *out)
{
    if (!out) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    native_file_t *file = file_acquire(handle);
    if (!file) return SOLAR_OS_NATIVE_ERROR_NOT_FOUND;
    struct stat value;
    int result = fstat(file->fd, &value) ? file_error() : SOLAR_OS_NATIVE_OK;
    if (!result) copy_stat(&value, out);
    solar_os_native_handle_release(handle);
    return result;
}

static int path_stat(const char *path, solar_os_native_file_stat_v1_t *out)
{
    if (!out) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    char resolved[SOLAR_OS_STORAGE_LONG_PATH_MAX];
    struct stat value;
    solar_os_disk_image_registry_lock();
    int result = file_path(path, false, resolved, sizeof(resolved));
    if (!result && stat(resolved, &value)) result = file_error();
    if (!result) copy_stat(&value, out);
    solar_os_disk_image_registry_unlock();
    return result;
}

static int file_set_times(const char *path, int64_t accessed, int64_t modified)
{
    if ((time_t)accessed != accessed || (time_t)modified != modified)
        return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    char resolved[SOLAR_OS_STORAGE_LONG_PATH_MAX];
    struct utimbuf times = {.actime = accessed, .modtime = modified};
    solar_os_disk_image_registry_lock();
    int result = file_path(path, true, resolved, sizeof(resolved));
    if (!result && utime(resolved, &times)) result = file_error();
    solar_os_disk_image_registry_unlock();
    return result;
}

static int directory_destroy(void *value)
{
    (void)closedir(value);
    return SOLAR_OS_NATIVE_OK;
}

static int directory_open(const char *path, solar_os_native_handle_t *handle)
{
    if (!handle) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    *handle = 0;
    const void *owner = solar_os_application_descriptor();
    if (!owner) return SOLAR_OS_NATIVE_ERROR_INVALID_STATE;
    char resolved[SOLAR_OS_STORAGE_LONG_PATH_MAX];
    int result = file_path(path, false, resolved, sizeof(resolved));
    if (result) return result;
    DIR *dir = opendir(resolved);
    if (!dir) return file_error();
    result = solar_os_native_handle_create_owned(SOLAR_OS_NATIVE_HANDLE_DIRECTORY, dir, directory_destroy, owner, handle);
    if (result) directory_destroy(dir);
    return result;
}

static int directory_read(solar_os_native_handle_t handle, char *name, size_t capacity, bool *available)
{
    if (!name || !available || capacity < 256U) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    *available = false;
    DIR *dir = solar_os_native_handle_acquire_owned(handle, SOLAR_OS_NATIVE_HANDLE_DIRECTORY,
        solar_os_application_descriptor());
    if (!dir) return SOLAR_OS_NATIVE_ERROR_NOT_FOUND;
    errno = 0;
    struct dirent *entry = readdir(dir);
    int result = SOLAR_OS_NATIVE_OK;
    if (entry) {
        size_t length = strlen(entry->d_name);
        if (length >= capacity) result = SOLAR_OS_NATIVE_ERROR_INVALID_SIZE;
        else {
            memcpy(name, entry->d_name, length + 1U);
            *available = true;
        }
    } else if (errno) result = file_error();
    solar_os_native_handle_release(handle);
    return result;
}

static int directory_close(solar_os_native_handle_t handle)
{
    return solar_os_native_handle_close_owned(handle, SOLAR_OS_NATIVE_HANDLE_DIRECTORY,
        solar_os_application_descriptor());
}

static const solar_os_native_file_io_api_v1_t file_io_api = {
    .abi_version = SOLAR_OS_NATIVE_FILE_IO_ABI, .struct_size = sizeof(file_io_api),
    .open = file_open, .close = file_close, .read = file_read, .write = file_write,
    .seek = file_seek, .sync = file_sync, .file_stat = file_stat, .path_stat = path_stat, .set_times = file_set_times,
    .directory_open = directory_open, .directory_read = directory_read, .directory_close = directory_close,
};

const void *solar_os_native_file_io_get_service(const char *name, uint32_t abi, uint32_t minimum)
{
#include "generated/native_file_io_dispatch.inc"
    return NULL;
}
