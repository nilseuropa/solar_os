#include "git_native.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>

#define IO solar_os_git_native.files
#define FS solar_os_git_native.fs

int open(const char *path, int flags, ...)
{
    uint32_t mode;
    switch (flags & O_ACCMODE) {
    case O_RDONLY: mode = SOLAR_OS_NATIVE_FILE_READ; break;
    case O_WRONLY: mode = SOLAR_OS_NATIVE_FILE_WRITE; break;
    case O_RDWR: mode = SOLAR_OS_NATIVE_FILE_READ | SOLAR_OS_NATIVE_FILE_WRITE; break;
    default: errno = EINVAL; return -1;
    }
    if (flags & O_CREAT) mode |= SOLAR_OS_NATIVE_FILE_CREATE;
    if (flags & O_EXCL) mode |= SOLAR_OS_NATIVE_FILE_EXCLUSIVE;
    if (flags & O_TRUNC) mode |= SOLAR_OS_NATIVE_FILE_TRUNCATE;
    if (flags & O_APPEND) mode |= SOLAR_OS_NATIVE_FILE_APPEND;
    solar_os_native_handle_t handle;
    if (solar_os_git_native_errno(IO->open(path, mode, &handle))) return -1;
    if (handle > INT_MAX) {
        IO->close(handle);
        errno = EMFILE;
        return -1;
    }
    return (int)handle;
}

int close(int fd) { return solar_os_git_native_errno(IO->close((uint32_t)fd)); }

ssize_t read(int fd, void *data, size_t size)
{
    size_t received;
    if (solar_os_git_native_errno(IO->read((uint32_t)fd, data, size, &received))) return -1;
    return (ssize_t)received;
}

ssize_t write(int fd, const void *data, size_t size)
{
    size_t sent;
    if (solar_os_git_native_errno(IO->write((uint32_t)fd, data, size, &sent))) return -1;
    return (ssize_t)sent;
}

off_t lseek(int fd, off_t offset, int origin)
{
    uint32_t mode;
    switch (origin) {
    case SEEK_SET: mode = SOLAR_OS_NATIVE_FILE_SEEK_START; break;
    case SEEK_CUR: mode = SOLAR_OS_NATIVE_FILE_SEEK_CURRENT; break;
    case SEEK_END: mode = SOLAR_OS_NATIVE_FILE_SEEK_END; break;
    default: errno = EINVAL; return -1;
    }
    uint64_t position;
    if (solar_os_git_native_errno(IO->seek((uint32_t)fd, offset, mode, &position))) return -1;
    if ((off_t)position < 0 || (uint64_t)(off_t)position != position) {
        errno = EOVERFLOW;
        return -1;
    }
    return (off_t)position;
}

ssize_t pread(int fd, void *data, size_t size, off_t offset)
{
    off_t previous = lseek(fd, 0, SEEK_CUR);
    if (previous < 0 || lseek(fd, offset, SEEK_SET) < 0) return -1;
    ssize_t count = read(fd, data, size);
    int saved = errno;
    if (lseek(fd, previous, SEEK_SET) < 0) return -1;
    errno = saved;
    return count;
}

ssize_t pwrite(int fd, const void *data, size_t size, off_t offset)
{
    off_t previous = lseek(fd, 0, SEEK_CUR);
    if (previous < 0 || lseek(fd, offset, SEEK_SET) < 0) return -1;
    ssize_t count = write(fd, data, size);
    int saved = errno;
    if (lseek(fd, previous, SEEK_SET) < 0) return -1;
    errno = saved;
    return count;
}

int fsync(int fd) { return solar_os_git_native_errno(IO->sync((uint32_t)fd)); }

int fcntl(int fd, int command, ...)
{
    (void)fd;
    /* The module cannot spawn processes; close-on-exec is implicit. */
    if (command == F_GETFD || command == F_SETFD) return 0;
    errno = ENOTSUP;
    return -1;
}

static void copy_stat(struct stat *st, const solar_os_native_file_stat_v1_t *metadata)
{
    memset(st, 0, sizeof(*st));
    st->st_mode = metadata->mode;
    st->st_size = (off_t)metadata->bytes;
    st->st_dev = metadata->device;
    st->st_ino = metadata->inode;
    st->st_atime = (time_t)metadata->accessed_seconds;
    st->st_mtime = (time_t)metadata->modified_seconds;
    st->st_ctime = (time_t)metadata->changed_seconds;
    st->st_nlink = metadata->links;
    st->st_uid = metadata->uid;
    st->st_gid = metadata->gid;
}

int stat(const char *path, struct stat *st)
{
    solar_os_native_file_stat_v1_t metadata;
    if (solar_os_git_native_errno(IO->path_stat(path, &metadata))) return -1;
    copy_stat(st, &metadata);
    return 0;
}

int fstat(int fd, struct stat *st)
{
    solar_os_native_file_stat_v1_t metadata;
    if (solar_os_git_native_errno(IO->file_stat((uint32_t)fd, &metadata))) return -1;
    copy_stat(st, &metadata);
    return 0;
}

int access(const char *path, int mode)
{
    struct stat value;
    if (stat(path, &value)) return -1;
    if ((mode & W_OK) && !(value.st_mode & S_IWUSR)) { errno = EACCES; return -1; }
    return 0;
}

int mkdir(const char *path, mode_t mode) { (void)mode; return solar_os_git_native_errno(FS->mkdir(path, false, false)); }
int unlink(const char *path) { return solar_os_git_native_errno(FS->remove(path, false)); }
int rmdir(const char *path) { return solar_os_git_native_errno(FS->remove(path, true)); }

int remove(const char *path)
{
    struct stat st;
    if (stat(path, &st)) return -1;
    return S_ISDIR(st.st_mode) ? rmdir(path) : unlink(path);
}

#undef rename
int rename(const char *from, const char *to) { return solar_os_git_native_errno(FS->rename(from, to)); }

int utime(const char *path, const struct utimbuf *times)
{
    time_t now = times ? 0 : time(NULL);
    if (!times && now == (time_t)-1) return -1;
    return solar_os_git_native_errno(IO->set_times(path,
        times ? times->actime : now, times ? times->modtime : now));
}

typedef struct {
    solar_os_native_handle_t handle;
    struct dirent entry;
} git_directory_t;

DIR *opendir(const char *path)
{
    git_directory_t *dir = calloc(1, sizeof(*dir));
    if (!dir) { errno = ENOMEM; return NULL; }
    if (solar_os_git_native_errno(IO->directory_open(path, &dir->handle))) {
        free(dir);
        return NULL;
    }
    return (DIR *)dir;
}

struct dirent *readdir(DIR *stream)
{
    git_directory_t *dir = (git_directory_t *)stream;
    bool available = false;
    errno = 0;
    if (solar_os_git_native_errno(IO->directory_read(dir->handle, dir->entry.d_name,
            sizeof(dir->entry.d_name), &available)) || !available) return NULL;
    dir->entry.d_type = DT_UNKNOWN;
    return &dir->entry;
}

int closedir(DIR *stream)
{
    git_directory_t *dir = (git_directory_t *)stream;
    int result = solar_os_git_native_errno(IO->directory_close(dir->handle));
    free(dir);
    return result;
}
