#pragma once

#include <stdbool.h>
#include <dirent.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>

#include "esp_err.h"
#include "solar_os_path_limits.h"

#define SOLAR_OS_STORAGE_PATH_MAX 160
#define SOLAR_OS_STORAGE_BLOCK_NAME_MAX 12
#define SOLAR_OS_STORAGE_FS_NAME_MAX 8
#define SOLAR_OS_STORAGE_TYPE_NAME_MAX 12
#define SOLAR_OS_STORAGE_MOUNT_POINT_MAX 32
#define SOLAR_OS_STORAGE_READ_MAX_BYTES 65536U
#define SOLAR_OS_STORAGE_WRITE_MAX_BYTES 65536U
#define SOLAR_OS_STORAGE_SCANDIR_MAX_LIMIT 128U
#define SOLAR_OS_STORAGE_LOGICAL_VOLUME_INVALID UINT8_MAX

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SOLAR_OS_STORAGE_BLOCK_DISK,
    SOLAR_OS_STORAGE_BLOCK_PARTITION,
} solar_os_storage_block_type_t;

typedef struct {
    uint64_t total_bytes;
    uint64_t used_bytes;
    uint64_t free_bytes;
} solar_os_storage_usage_t;

typedef enum {
    SOLAR_OS_STORAGE_ENTRY_FILE,
    SOLAR_OS_STORAGE_ENTRY_DIRECTORY,
    SOLAR_OS_STORAGE_ENTRY_OTHER,
} solar_os_storage_entry_type_t;

typedef struct {
    solar_os_storage_entry_type_t type;
    uint64_t size_bytes;
    int64_t modified_seconds;
    uint32_t mode;
} solar_os_storage_metadata_t;

typedef struct {
    char name[SOLAR_OS_STORAGE_PATH_MAX];
    solar_os_storage_metadata_t metadata;
} solar_os_storage_entry_t;

typedef struct {
    char name[SOLAR_OS_STORAGE_BLOCK_NAME_MAX];
    solar_os_storage_block_type_t type;
    uint8_t partition_number;
    uint8_t mbr_type;
    bool bootable;
    bool mountable;
    bool mounted;
    bool whole_disk_filesystem;
    uint8_t logical_volume;
    uint64_t start_sector;
    uint64_t sector_count;
    uint32_t sector_size;
    uint64_t size_bytes;
    char fs[SOLAR_OS_STORAGE_FS_NAME_MAX];
    char type_name[SOLAR_OS_STORAGE_TYPE_NAME_MAX];
    char mount_point[SOLAR_OS_STORAGE_MOUNT_POINT_MAX];
} solar_os_storage_block_t;

typedef enum {
    SOLAR_OS_STORAGE_MOUNT_SD,
    SOLAR_OS_STORAGE_MOUNT_FLASH,
    SOLAR_OS_STORAGE_MOUNT_RAMFS,
    SOLAR_OS_STORAGE_MOUNT_IMAGE,
    SOLAR_OS_STORAGE_MOUNT_USB,
    SOLAR_OS_STORAGE_MOUNT_HOST,
} solar_os_storage_mount_type_t;

typedef struct {
    char mount_point[SOLAR_OS_STORAGE_MOUNT_POINT_MAX];
    char name[SOLAR_OS_STORAGE_BLOCK_NAME_MAX];
    solar_os_storage_mount_type_t type;
} solar_os_storage_mount_info_t;

esp_err_t solar_os_storage_init(void);
// Changes made through this service invalidate cached filesystem discovery.
// Streaming/VFS writers can notify after closing a changed file.
uint32_t solar_os_storage_revision(void);
void solar_os_storage_notify_changed(void);
esp_err_t solar_os_storage_mount(void);
esp_err_t solar_os_storage_mount_volume(const char *name, const char *mount_point);
esp_err_t solar_os_storage_unmount(void);
esp_err_t solar_os_storage_prepare_shutdown(void);
/* After the final display refresh, because SD/display supplies can be shared. */
esp_err_t solar_os_storage_shutdown_hardware(void);
esp_err_t solar_os_storage_unmount_volume(const char *target);
esp_err_t solar_os_storage_format(const char *target);
bool solar_os_storage_is_mounted(void);
void solar_os_storage_get_status(char *buffer, size_t len);
const char *solar_os_storage_mount_point(void);

// Explicit internal-flash state. Internal flash is mounted at /flash on
// SD-capable boards and at / on boards without SD support.
bool solar_os_storage_flash_is_mounted(void);
void solar_os_storage_flash_get_status(char *buffer, size_t len);
/* Internal flash is not erased and has no readable FAT volume (often another
 * firmware's data); SolarOS leaves it until `disk format flash --force`. */
bool solar_os_storage_flash_is_unrecognized(void);
const char *solar_os_storage_flash_mount_point(void);

// Explicit removable-media state. The generic helpers above select the
// preferred mounted persistent storage, falling back to internal flash when
// an SD-capable board has no card inserted.
bool solar_os_storage_sd_is_mounted(void);
void solar_os_storage_sd_get_status(char *buffer, size_t len);
const char *solar_os_storage_sd_mount_point(void);

// Joins a relative path under a storage-owned base path. Dot-dot segments are
// clamped to base_path, so this is for app/service state paths, not shell cwd
// resolution where users expect `..` to walk upward.
esp_err_t solar_os_storage_join_path(const char *base_path,
                                     const char *relative_path,
                                     char *path,
                                     size_t path_len);
esp_err_t solar_os_storage_default_path(const char *relative_path,
                                        char *path,
                                        size_t path_len);
esp_err_t solar_os_storage_get_usage(solar_os_storage_usage_t *usage);
esp_err_t solar_os_storage_get_usage_for_path(const char *path, solar_os_storage_usage_t *usage);
esp_err_t solar_os_storage_get_usage_for_block(const solar_os_storage_block_t *block,
                                               solar_os_storage_usage_t *usage);
esp_err_t solar_os_storage_rescan(void);
size_t solar_os_storage_block_count(void);
bool solar_os_storage_get_block(size_t index, solar_os_storage_block_t *block);
size_t solar_os_storage_mount_count(void);
bool solar_os_storage_get_mount(size_t index, solar_os_storage_mount_info_t *mount);
bool solar_os_storage_root_is_mounted(void);
bool solar_os_storage_path_has_mount_prefix(const char *path);
esp_err_t solar_os_storage_path_mount_point(const char *path,
                                            char *mount_point,
                                            size_t mount_point_len);
esp_err_t solar_os_storage_normalize_path(const char *path, char *out, size_t out_len);
esp_err_t solar_os_storage_resolve_path_at(const char *cwd,
                                           const char *arg,
                                           char *path,
                                           size_t path_len);
esp_err_t solar_os_storage_resolve_path(const char *arg, char *path, size_t path_len);
/* Recover the old CP437 spelling of a path on a mounted FAT volume. */
bool solar_os_storage_fat_legacy_path(const char *path, char *legacy, size_t capacity);
const char *solar_os_storage_entry_type_name(solar_os_storage_entry_type_t type);
esp_err_t solar_os_storage_stat(const char *path, solar_os_storage_metadata_t *metadata);
esp_err_t solar_os_storage_exists(const char *path, bool *exists);
/* Like readdir, but copies the whole filename into caller-owned storage.
 * Returns 1 for an entry, 0 at end of directory, or -1 with errno set. */
int solar_os_storage_read_dir(DIR *dir, char *name, size_t capacity, unsigned char *type);
/* Join a directory and an already parsed name without reinterpreting either.
 * The output may be the directory buffer itself. */
bool solar_os_storage_join_child(char *out, size_t capacity, const char *directory, const char *name);
/* Compare resolved paths. True if target may name source or a child of source. */
bool solar_os_storage_path_overlaps(const char *source, const char *target);
typedef esp_err_t (*solar_os_storage_directory_visitor_fn)(const char *name,
    const solar_os_storage_metadata_t *metadata, void *user);
/* The visitor borrows the complete name and metadata for the duration of the call. */
esp_err_t solar_os_storage_scan_directory(const char *path, size_t cursor, size_t limit,
    solar_os_storage_directory_visitor_fn visitor, void *user, size_t *next_cursor, bool *has_more);
esp_err_t solar_os_storage_scandir(const char *path,
                                   size_t cursor,
                                   size_t limit,
                                   solar_os_storage_entry_t *entries,
                                   size_t *entry_count,
                                   size_t *next_cursor,
                                   bool *has_more);
esp_err_t solar_os_storage_mkdir(const char *path);
esp_err_t solar_os_storage_makedirs(const char *path, bool exist_ok);
esp_err_t solar_os_storage_rmdir(const char *path);
esp_err_t solar_os_storage_remove(const char *path);
esp_err_t solar_os_storage_rename(const char *old_path, const char *new_path);
esp_err_t solar_os_storage_sync_file(FILE *file);
esp_err_t solar_os_storage_sibling_path(const char *path,
                                        const char *suffix,
                                        char *out,
                                        size_t out_len);
/* Reject destinations whose FAT spelling would resolve to a different name. */
esp_err_t solar_os_storage_check_destination(const char *path);
/* Allocate a sibling path from a complete replacement basename. */
esp_err_t solar_os_storage_alloc_sibling(const char *path, const char *name, char **out);
/* Open a new staging file exclusively. Caller owns the file and both paths. */
esp_err_t solar_os_storage_stage_file(const char *path, char **staged, char **backup, FILE **file);

/* Publish a synced staging file and restore the active file if the rename fails. */
esp_err_t solar_os_storage_replace_file(const char *staged_path,
                                        const char *active_path,
                                        const char *backup_path);
/* Allows an upgrade to publish up to 16 ELF/receipt pairs together. */
#define SOLAR_OS_STORAGE_REPLACE_MAX 512U
typedef struct {
    const char *staged_path;
    const char *active_path;
    const char *backup_path;
} solar_os_storage_replacement_t;
/* Publish a bounded group of regular files, rolling all members back on an
 * I/O error. Callers exclusively own these resolved, distinct paths and sync
 * staged contents first. A NULL staged_path removes the corresponding file.
 * This is error rollback, not a power-loss journal or
 * atomic visibility to concurrent readers. A sole backup is recovered before
 * replacement; backups survive failed rollback for later recovery. */
esp_err_t solar_os_storage_replace_files(
    const solar_os_storage_replacement_t *items, size_t count);
esp_err_t solar_os_storage_read_file(const char *path,
                                     void *buffer,
                                     size_t buffer_len,
                                     size_t *read_len);
// Creates or truncates a regular file, or appends when append is true. Empty
// data is allowed. Flushes and syncs before success; failures can leave partial
// data. The caller resolves the path and creates any parent directories.
esp_err_t solar_os_storage_write_file(const char *path,
                                      const void *data,
                                      size_t data_len,
                                      bool append);
esp_err_t solar_os_storage_write_file_staged(const char *path, const void *data, size_t data_len);
typedef void (*solar_os_storage_copy_progress_fn)(uint64_t bytes_done,
                                                  uint64_t bytes_total,
                                                  void *user);
typedef bool (*solar_os_storage_cancel_fn)(void *user);
typedef enum {
    SOLAR_OS_STORAGE_WALK_FILE,
    SOLAR_OS_STORAGE_WALK_ENTER,
    SOLAR_OS_STORAGE_WALK_LEAVE,
} solar_os_storage_walk_phase_t;
typedef esp_err_t (*solar_os_storage_walk_fn)(solar_os_storage_walk_phase_t phase,
    const char *path, const char *target, const struct stat *info, void *user);
/* Walk in directory order. Paths are borrowed, target is optional, and info
 * is NULL on LEAVE. A visitor error or cancellation closes all directories. */
esp_err_t solar_os_storage_walk_tree(const char *root, const char *target,
    solar_os_storage_walk_fn visit, solar_os_storage_cancel_fn cancel, void *user);
esp_err_t solar_os_storage_copy_file_progress_cancel(
    const char *source_path,
    const char *dest_path,
    solar_os_storage_copy_progress_fn progress,
    solar_os_storage_cancel_fn should_cancel,
    void *user);
esp_err_t solar_os_storage_copy_file_progress(
    const char *source_path,
    const char *dest_path,
    solar_os_storage_copy_progress_fn progress,
    void *user);
esp_err_t solar_os_storage_copy_file(const char *source_path, const char *dest_path);

#ifdef __cplusplus
}
#endif
