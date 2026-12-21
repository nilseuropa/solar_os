#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "flash_storage.h"
#include "solar_os_board_storage.h"
#include "solar_os_ramfs.h"
#include "solar_os_storage.h"
#include "solar_os_disk_image.h"
#include "solar_os_memory.h"

void *solar_os_memory_alloc(size_t bytes, solar_os_memory_class_t kind, const char *tag)
{ (void)kind; (void)tag; return malloc(bytes); }
void solar_os_memory_free(void *memory) { free(memory); }
#if SOLAR_OS_PACKAGE_SERVICE_USB_STORAGE
#include "solar_os_usb_storage.h"
#include "ff.h"
FRESULT f_getfree(const char *path, DWORD *clusters, FATFS **fs)
{ (void)path; (void)clusters; (void)fs; return ESP_FAIL; }
esp_err_t flash_storage_get_usage(uint64_t *total, uint64_t *used, uint64_t *free_space)
{ (void)total; (void)used; (void)free_space; return ESP_FAIL; }
esp_err_t solar_os_ramfs_get_usage_for_path(const char *path, uint64_t *total, uint64_t *used, uint64_t *free_space)
{ (void)path; (void)total; (void)used; (void)free_space; return ESP_ERR_NOT_FOUND; }
esp_err_t solar_os_disk_image_unmount(const char *target) { (void)target; return ESP_ERR_NOT_FOUND; }
esp_err_t solar_os_board_storage_unmount_volume(const char *target) { (void)target; return ESP_ERR_NOT_SUPPORTED; }
static bool usb_connected, usb_mounted;
esp_err_t solar_os_usb_storage_init(void) { return ESP_OK; }
esp_err_t solar_os_usb_storage_mount(void) { usb_mounted = usb_connected; return usb_connected ? ESP_OK : ESP_ERR_INVALID_STATE; }
esp_err_t solar_os_usb_storage_unmount(void) { usb_mounted = false; return ESP_OK; }
void solar_os_usb_storage_get_status(solar_os_usb_storage_status_t *status)
{ memset(status, 0, sizeof(*status)); status->connected = usb_connected; status->mounted = usb_mounted; }
bool solar_os_usb_storage_get_block(solar_os_storage_block_t *block)
{
    if (!usb_connected) return false;
    memset(block, 0, sizeof(*block));
    strcpy(block->name, "usb0"); block->mounted = usb_mounted; block->mountable = true;
    block->logical_volume = SOLAR_OS_STORAGE_LOGICAL_VOLUME_INVALID;
    if (usb_mounted) strcpy(block->mount_point, "/usb0");
    return true;
}
esp_err_t solar_os_usb_storage_get_usage(solar_os_storage_usage_t *usage)
{ usage->total_bytes = 100; usage->used_bytes = 20; usage->free_bytes = 80; return usb_mounted ? ESP_OK : ESP_ERR_INVALID_STATE; }

static void assert_usb_mounts(void)
{
    size_t blocks = solar_os_storage_block_count(), mounts = solar_os_storage_mount_count();
    usb_connected = true;
    assert(solar_os_storage_mount_volume("usb0", "/elsewhere") == ESP_ERR_INVALID_ARG);
    assert(solar_os_storage_mount_volume("usb0", NULL) == ESP_OK);
    assert(solar_os_storage_block_count() == blocks + 1 && solar_os_storage_mount_count() == mounts + 1);
    solar_os_storage_mount_info_t mount;
    bool found = false;
    for (size_t i = 0; i < solar_os_storage_mount_count(); ++i) {
        assert(solar_os_storage_get_mount(i, &mount));
        if (!strcmp(mount.name, "usb0")) { assert(mount.type == SOLAR_OS_STORAGE_MOUNT_USB); found = true; }
    }
    assert(found);
    char prefix[32];
    assert(solar_os_storage_path_mount_point("/usb0/file", prefix, sizeof(prefix)) == ESP_OK && !strcmp(prefix, "/usb0"));
    solar_os_storage_usage_t usage;
    assert(solar_os_storage_get_usage_for_path("/usb0/file", &usage) == ESP_OK && usage.total_bytes == 100);
    solar_os_storage_block_t block;
    assert(solar_os_usb_storage_get_block(&block));
    assert(solar_os_storage_get_usage_for_block(&block, &usage) == ESP_OK);
    assert(solar_os_storage_unmount_volume("/usb0") == ESP_OK);
    assert(solar_os_storage_mount_count() == mounts);
    assert(solar_os_storage_path_mount_point("/usb0/file", prefix, sizeof(prefix)) == ESP_ERR_NOT_FOUND);
    assert(solar_os_storage_get_usage_for_path("/usb0/file", &usage) == ESP_ERR_INVALID_STATE);
    usb_connected = false;
    assert(solar_os_storage_block_count() == blocks);
}
#endif

static bool sd_mounted = true, sd_needs_reinit, image_busy;
bool solar_os_ramfs_path_has_mount_prefix(const char *path) { (void)path; return false; }
esp_err_t solar_os_ramfs_path_mount_point(const char *path, char *mount, size_t len)
{ (void)path; (void)mount; (void)len; return ESP_ERR_NOT_FOUND; }
static unsigned sd_mounts, sd_unmounts;
static esp_err_t sd_mount_error, sd_unmount_error;
size_t solar_os_disk_image_mount_count(void) { return 0; }
esp_err_t solar_os_disk_image_mount(const char *p, const char *m, unsigned partition)
{ (void)p; (void)m; (void)partition; assert(false); return ESP_FAIL; }
bool solar_os_disk_image_get_block(size_t i, solar_os_storage_block_t *b) { (void)i; (void)b; return false; }
bool solar_os_disk_image_get_mount(size_t i, solar_os_storage_mount_info_t *m) { (void)i; (void)m; return false; }
bool solar_os_disk_image_path_busy(const char *p) { (void)p; return false; }
bool solar_os_disk_image_backing_busy(const char *p) { (void)p; return image_busy; }
void solar_os_disk_image_registry_lock(void) {}
void solar_os_disk_image_registry_unlock(void) {}

static bool fail_write;
static bool fail_sync;
static bool fail_close;
static size_t open_closes;
static unsigned rename_calls, fail_renames;
static const char *fat_mount_root;

int __real_mkdir(const char *path, mode_t mode);
int __wrap_mkdir(const char *path, mode_t mode)
{
    if (fat_mount_root && strcmp(path, fat_mount_root) == 0) {
        errno = EINVAL;
        return -1;
    }
    return __real_mkdir(path, mode);
}

int __real_rename(const char *old_path, const char *new_path);
int __wrap_rename(const char *old_path, const char *new_path)
{
    unsigned call = rename_calls++;
    if (call < 32U && (fail_renames & (1U << call))) {
        errno = EIO;
        return -1;
    }
    return __real_rename(old_path, new_path);
}

size_t __real_fwrite(const void *data, size_t size, size_t count, FILE *file);
int __real_fsync(int fd);
int __real_fclose(FILE *file);

size_t __wrap_fwrite(const void *data, size_t size, size_t count, FILE *file)
{
    if (fail_write) {
        const size_t written = __real_fwrite(data, size, count / 2U, file);
        errno = ENOSPC;
        return written;
    }
    return __real_fwrite(data, size, count, file);
}

int __wrap_fsync(int fd)
{
    if (fail_sync) {
        errno = EIO;
        return -1;
    }
    return __real_fsync(fd);
}

int __wrap_fclose(FILE *file)
{
    open_closes++;
    const int result = __real_fclose(file);
    if (fail_close) {
        errno = EBADF;
        return EOF;
    }
    return result;
}

size_t strlcpy(char *dst, const char *src, size_t size)
{
    const size_t len = strlen(src);
    if (size > 0) {
        const size_t copy = len >= size ? size - 1 : len;
        memcpy(dst, src, copy);
        dst[copy] = '\0';
    }
    return len;
}

size_t solar_os_board_storage_block_count(void)
{
    return 2;
}

bool solar_os_board_storage_available(void)
{
    return true;
}

bool solar_os_board_storage_get_block(size_t index, solar_os_board_storage_block_t *block)
{
    if (block == NULL || index >= solar_os_board_storage_block_count()) {
        return false;
    }

    memset(block, 0, sizeof(*block));
    if (index == 0) {
        strlcpy(block->name, "sd0", sizeof(block->name));
        block->type = SOLAR_OS_BOARD_STORAGE_BLOCK_DISK;
        return true;
    }

    strlcpy(block->name, "sd0p1", sizeof(block->name));
    strlcpy(block->mount_point, "/sdcard", sizeof(block->mount_point));
    block->type = SOLAR_OS_BOARD_STORAGE_BLOCK_PARTITION;
    block->mounted = sd_mounted;
    block->mountable = true;
    block->logical_volume = 0;
    return true;
}

bool solar_os_board_storage_is_mounted(void)
{
    return sd_mounted;
}

bool solar_os_board_storage_needs_reinit(void) { return sd_needs_reinit; }
esp_err_t solar_os_board_storage_mount(void)
{
    sd_mounts++;
    if (sd_mount_error == ESP_OK) { sd_needs_reinit = false; sd_mounted = true; }
    return sd_mount_error;
}
esp_err_t solar_os_board_storage_mount_volume(const char *name, const char *path)
{
    assert(!strcmp(name, "sd0p1") && !strcmp(path, "/sdcard"));
    return solar_os_board_storage_mount();
}
esp_err_t solar_os_board_storage_unmount(void)
{
    sd_unmounts++;
    if (sd_unmount_error == ESP_OK) sd_mounted = false;
    return sd_unmount_error;
}
esp_err_t flash_storage_mount(const char *path) { (void)path; assert(false); return ESP_FAIL; }
esp_err_t flash_storage_unmount(void) { assert(false); return ESP_FAIL; }

const char *solar_os_board_storage_mount_point(void)
{
    return "/sdcard";
}

static bool flash_unrecognized;

bool flash_storage_is_mounted(void)
{
    return !flash_unrecognized;
}

bool flash_storage_is_unrecognized(void)
{
    return flash_unrecognized;
}

const char *flash_storage_mount_point(void)
{
    return "/flash";
}

uint8_t flash_storage_logical_volume(void)
{
    return 1;
}

uint64_t flash_storage_size_bytes(void)
{
    return 600U * 1024U;
}

size_t solar_os_ramfs_mount_count(void)
{
    return 1;
}

bool solar_os_ramfs_get_info(size_t index, solar_os_ramfs_info_t *info)
{
    if (index != 0 || info == NULL) {
        return false;
    }
    memset(info, 0, sizeof(*info));
    strlcpy(info->mount_point, "/ram", sizeof(info->mount_point));
    return true;
}

static void assert_mount(size_t index,
                         const char *name,
                         const char *mount_point,
                         solar_os_storage_mount_type_t type)
{
    solar_os_storage_mount_info_t mount;
    assert(solar_os_storage_get_mount(index, &mount));
    assert(strcmp(mount.name, name) == 0);
    assert(strcmp(mount.mount_point, mount_point) == 0);
    assert(mount.type == type);
}

typedef struct {
    uint64_t last_done;
    uint64_t total;
    size_t calls;
} copy_progress_t;

static void copy_progress(uint64_t bytes_done, uint64_t bytes_total, void *user)
{
    copy_progress_t *progress = (copy_progress_t *)user;
    assert(progress != NULL);
    assert(bytes_done >= progress->last_done);
    assert(bytes_done <= bytes_total);
    progress->last_done = bytes_done;
    progress->total = bytes_total;
    progress->calls++;
}

static void assert_copy_progress(void)
{
    char source[] = "/tmp/solaros-storage-source-XXXXXX";
    char dest[] = "/tmp/solaros-storage-dest-XXXXXX";
    const int source_fd = mkstemp(source);
    const int dest_fd = mkstemp(dest);
    assert(source_fd >= 0);
    assert(dest_fd >= 0);

    uint8_t payload[8193];
    for (size_t i = 0U; i < sizeof(payload); i++) {
        payload[i] = (uint8_t)(i & 0xffU);
    }
    assert(write(source_fd, payload, sizeof(payload)) == (ssize_t)sizeof(payload));
    assert(close(source_fd) == 0);
    assert(close(dest_fd) == 0);

    copy_progress_t progress = {0};
    assert(solar_os_storage_copy_file_progress(source,
                                               dest,
                                               copy_progress,
                                               &progress) == ESP_OK);
    assert(progress.calls >= 2U);
    assert(progress.last_done == sizeof(payload));
    assert(progress.total == sizeof(payload));

    FILE *copied = fopen(dest, "rb");
    assert(copied != NULL);
    uint8_t actual[sizeof(payload)];
    assert(fread(actual, 1U, sizeof(actual), copied) == sizeof(actual));
    assert(fclose(copied) == 0);
    assert(memcmp(actual, payload, sizeof(payload)) == 0);
    assert(remove(source) == 0);
    assert(remove(dest) == 0);
}

static bool cancel_copy_after_progress(void *user)
{
    const copy_progress_t *progress = (const copy_progress_t *)user;
    return progress != NULL && progress->calls >= 2U;
}

static void assert_copy_cancel(void)
{
    char source[] = "/tmp/solaros-storage-cancel-source-XXXXXX";
    char dest[] = "/tmp/solaros-storage-cancel-dest-XXXXXX";
    const int source_fd = mkstemp(source);
    const int dest_fd = mkstemp(dest);
    assert(source_fd >= 0);
    assert(dest_fd >= 0);

    uint8_t payload[8193];
    memset(payload, 0x5a, sizeof(payload));
    assert(write(source_fd, payload, sizeof(payload)) == (ssize_t)sizeof(payload));
    assert(close(source_fd) == 0);
    assert(close(dest_fd) == 0);

    copy_progress_t progress = {0};
    errno = 0;
    assert(solar_os_storage_copy_file_progress_cancel(source,
                                                      dest,
                                                      copy_progress,
                                                      cancel_copy_after_progress,
                                                      &progress) ==
           ESP_ERR_INVALID_STATE);
    assert(errno == ECANCELED);
    assert(progress.calls >= 2U);
    assert(access(dest, F_OK) != 0);
    assert(remove(source) == 0);
}

static void write_text(const char *path, const char *text)
{
    FILE *file = fopen(path, "wb");
    assert(file != NULL);
    assert(fputs(text, file) >= 0);
    assert(solar_os_storage_sync_file(file) == ESP_OK);
    assert(fclose(file) == 0);
}

static void assert_file_text(const char *path, const char *expected)
{
    FILE *file = fopen(path, "rb");
    assert(file != NULL);
    char actual[32];
    assert(fgets(actual, sizeof(actual), file) != NULL);
    assert(fclose(file) == 0);
    assert(strcmp(actual, expected) == 0);
}

static void assert_replace_file(void)
{
    char active[] = "/tmp/solaros-storage-active-XXXXXX";
    const int active_fd = mkstemp(active);
    assert(active_fd >= 0);
    assert(close(active_fd) == 0);

    char staged[SOLAR_OS_STORAGE_PATH_MAX];
    char backup[SOLAR_OS_STORAGE_PATH_MAX];
    assert(solar_os_storage_sibling_path(
        active, ".tmp", staged, sizeof(staged)) == ESP_OK);
    assert(solar_os_storage_sibling_path(
        active, ".bak", backup, sizeof(backup)) == ESP_OK);

    write_text(active, "old");
    write_text(staged, "new");
    write_text(backup, "stale");
    assert(solar_os_storage_replace_file(staged, active, backup) == ESP_OK);
    assert_file_text(active, "new");
    assert(access(staged, F_OK) != 0);
    assert(access(backup, F_OK) != 0);

    write_text(staged, "first");
    assert(remove(active) == 0);
    assert(solar_os_storage_replace_file(staged, active, backup) == ESP_OK);
    assert_file_text(active, "first");
    assert(remove(active) == 0);

    assert(solar_os_storage_replace_file(staged, active, backup) ==
           ESP_ERR_NOT_FOUND);
    assert(solar_os_storage_sibling_path(
        active, ".too-long", staged, 4U) == ESP_ERR_INVALID_SIZE);
}

static void assert_replace_bundle(void)
{
    char root[] = "/tmp/solaros-storage-bundle-XXXXXX";
    assert(mkdtemp(root) != NULL);
    char paths[6][SOLAR_OS_STORAGE_PATH_MAX];
    for (unsigned i = 0; i < 6; i++)
        assert(snprintf(paths[i], sizeof(paths[i]), "%s/%u", root, i) > 0);
    solar_os_storage_replacement_t items[] = {
        {paths[0], paths[1], paths[2]}, {paths[3], paths[4], paths[5]},
    };
    for (unsigned failure = 0; failure < 4; failure++) {
        write_text(paths[0], "catalog-new"); write_text(paths[1], "catalog-old");
        write_text(paths[3], "source-new"); write_text(paths[4], "source-old");
        rename_calls = 0; fail_renames = 1U << failure;
        assert(solar_os_storage_replace_files(items, 2) == ESP_FAIL);
        assert_file_text(paths[1], "catalog-old"); assert_file_text(paths[4], "source-old");
        assert(access(paths[2], F_OK) != 0 && access(paths[5], F_OK) != 0);
    }
    fail_renames = 0;
    /* Missing later members and aliased paths are rejected before mutation. */
    write_text(paths[0], "catalog-new"); remove(paths[3]);
    assert(solar_os_storage_replace_files(items, 2) == ESP_ERR_NOT_FOUND);
    assert_file_text(paths[1], "catalog-old");
    write_text(paths[3], "source-new");
    items[1].backup_path = paths[0];
    assert(solar_os_storage_replace_files(items, 2) == ESP_ERR_INVALID_ARG);
    items[1].backup_path = paths[5];
    /* Preserve the sole old copy even when publishing fails after recovery. */
    assert(rename(paths[1], paths[2]) == 0);
    rename_calls = 0; fail_renames = 1U << 3;
    assert(solar_os_storage_replace_files(items, 2) == ESP_FAIL);
    assert_file_text(paths[1], "catalog-old"); assert_file_text(paths[4], "source-old");
    /* If rollback itself fails, retain its backup for a later retry. */
    write_text(paths[0], "catalog-new"); write_text(paths[3], "source-new");
    rename_calls = 0; fail_renames = (1U << 3) | (1U << 4);
    assert(solar_os_storage_replace_files(items, 2) == ESP_FAIL);
    assert_file_text(paths[1], "catalog-old"); assert_file_text(paths[5], "source-old");
    write_text(paths[0], "catalog-new"); write_text(paths[3], "source-new");
    fail_renames = 0;
    assert(solar_os_storage_replace_files(items, 2) == ESP_OK);
    assert_file_text(paths[1], "catalog-new"); assert_file_text(paths[4], "source-new");
    for (unsigned i = 0; i < 6; i++) remove(paths[i]);
    assert(rmdir(root) == 0);
}

static void assert_write_file(void)
{
    char root[] = "/tmp/solaros-storage-write-XXXXXX";
    assert(mkdtemp(root) != NULL);
    char path[SOLAR_OS_STORAGE_PATH_MAX];
    assert(snprintf(path, sizeof(path), "%s/data.bin", root) > 0);

    // Empty creation, binary round trip, truncation, and append all share the
    // service used by both interpreters.
    assert(solar_os_storage_write_file(path, NULL, 0U, false) == ESP_OK);
    solar_os_storage_metadata_t metadata;
    assert(solar_os_storage_stat(path, &metadata) == ESP_OK);
    assert(metadata.type == SOLAR_OS_STORAGE_ENTRY_FILE && metadata.size_bytes == 0U);
    const uint8_t binary[] = {0U, 1U, 255U, 0U};
    assert(solar_os_storage_write_file(path, binary, sizeof(binary), false) == ESP_OK);
    uint8_t actual[16];
    size_t length = 99U;
    assert(solar_os_storage_read_file(path, actual, sizeof(actual), &length) == ESP_OK);
    assert(length == sizeof(binary) && memcmp(actual, binary, length) == 0);
    assert(solar_os_storage_write_file(path, "ok", 2U, false) == ESP_OK);
    assert(solar_os_storage_write_file(path, binary, sizeof(binary), true) == ESP_OK);
    assert(solar_os_storage_write_file(path, NULL, 0U, true) == ESP_OK);
    assert(solar_os_storage_read_file(path, actual, sizeof(actual), &length) == ESP_OK);
    assert(length == 2U + sizeof(binary) && memcmp(actual, "ok", 2U) == 0);
    assert(memcmp(actual + 2U, binary, sizeof(binary)) == 0);

    // Invalid data and oversized requests must not truncate an existing file.
    assert(solar_os_storage_write_file(path, NULL, 1U, false) == ESP_ERR_INVALID_ARG);
    assert(solar_os_storage_write_file(path, binary,
        SOLAR_OS_STORAGE_WRITE_MAX_BYTES + 1U, false) == ESP_ERR_INVALID_SIZE);
    assert(solar_os_storage_stat(path, &metadata) == ESP_OK);
    assert(metadata.size_bytes == 2U + sizeof(binary));
    assert(solar_os_storage_write_file(root, binary, sizeof(binary), false) ==
           ESP_ERR_INVALID_ARG);
    assert(errno == EISDIR);
    assert(solar_os_storage_write_file(NULL, binary, sizeof(binary), false) ==
           ESP_ERR_INVALID_ARG);
    assert(solar_os_storage_write_file("", binary, sizeof(binary), false) ==
           ESP_ERR_INVALID_ARG);

    // Disk-full, sync, and close failures are reported, and close is still
    // attempted after an earlier failure without replacing its errno.
    size_t closes_before = open_closes;
    fail_write = true;
    fail_close = true;
    assert(solar_os_storage_write_file(path, binary, sizeof(binary), false) == ESP_FAIL);
    assert(errno == ENOSPC && open_closes == closes_before + 1U);
    fail_write = false;
    fail_close = false;
    closes_before = open_closes;
    fail_sync = true;
    assert(solar_os_storage_write_file(path, binary, sizeof(binary), false) == ESP_FAIL);
    assert(errno == EIO && open_closes == closes_before + 1U);
    fail_sync = false;
    fail_close = true;
    assert(solar_os_storage_write_file(path, binary, sizeof(binary), false) == ESP_FAIL);
    assert(errno == EBADF);
    fail_close = false;

    uint8_t *large = malloc(SOLAR_OS_STORAGE_WRITE_MAX_BYTES);
    assert(large != NULL);
    memset(large, 0xA5, SOLAR_OS_STORAGE_WRITE_MAX_BYTES);
    assert(solar_os_storage_write_file(path, large,
        SOLAR_OS_STORAGE_WRITE_MAX_BYTES, false) == ESP_OK);
    memset(large, 0, SOLAR_OS_STORAGE_WRITE_MAX_BYTES);
    assert(solar_os_storage_read_file(path, large,
        SOLAR_OS_STORAGE_WRITE_MAX_BYTES, &length) == ESP_OK);
    assert(length == SOLAR_OS_STORAGE_WRITE_MAX_BYTES);
    for (size_t i = 0; i < length; i++) {
        assert(large[i] == 0xA5);
    }
    free(large);
    assert(solar_os_storage_write_file(path, "", 0U, false) == ESP_OK);
    assert(solar_os_storage_stat(path, &metadata) == ESP_OK && metadata.size_bytes == 0U);
    assert(remove(path) == 0);
    assert(solar_os_storage_write_file(path, "appended", 8U, true) == ESP_OK);
    assert_file_text(path, "appended");
    assert(remove(path) == 0);
    assert(rmdir(root) == 0);
    assert(solar_os_storage_write_file(path, binary, sizeof(binary), false) ==
           ESP_ERR_NOT_FOUND);
}

static void assert_storage_discovery(void)
{
    char root[] = "/tmp/solaros-storage-scan-XXXXXX";
    assert(mkdtemp(root) != NULL);

    char alpha[SOLAR_OS_STORAGE_PATH_MAX];
    char beta[SOLAR_OS_STORAGE_PATH_MAX];
    char gamma[SOLAR_OS_STORAGE_PATH_MAX];
    char nested[SOLAR_OS_STORAGE_PATH_MAX];
    char nested_parent[SOLAR_OS_STORAGE_PATH_MAX];
    assert(snprintf(alpha, sizeof(alpha), "%s/alpha.txt", root) > 0);
    assert(snprintf(beta, sizeof(beta), "%s/beta", root) > 0);
    assert(snprintf(gamma, sizeof(gamma), "%s/gamma.txt", root) > 0);
    assert(snprintf(nested, sizeof(nested), "%s/one/two", root) > 0);
    assert(snprintf(nested_parent, sizeof(nested_parent), "%s/one", root) > 0);

    write_text(alpha, "abc");
    write_text(gamma, "hello");
    assert(solar_os_storage_mkdir(beta) == ESP_OK);
    fat_mount_root = root;
    assert(solar_os_storage_makedirs(nested, true) == ESP_OK);
    assert(solar_os_storage_makedirs(nested, true) == ESP_OK);
    assert(solar_os_storage_makedirs(root, true) == ESP_OK);
    assert(solar_os_storage_makedirs(root, false) == ESP_ERR_INVALID_STATE);
    assert(errno == EEXIST);
    fat_mount_root = NULL;
    errno = 0;
    assert(solar_os_storage_makedirs(nested, false) == ESP_ERR_INVALID_STATE);
    assert(errno == EEXIST);
    assert(solar_os_storage_makedirs(alpha, true) == ESP_ERR_NOT_FOUND);
    assert(errno == ENOTDIR);

    solar_os_storage_metadata_t metadata;
    assert(solar_os_storage_stat(alpha, &metadata) == ESP_OK);
    assert(metadata.type == SOLAR_OS_STORAGE_ENTRY_FILE);
    assert(metadata.size_bytes == 3U);
    assert(solar_os_storage_stat(beta, &metadata) == ESP_OK);
    assert(metadata.type == SOLAR_OS_STORAGE_ENTRY_DIRECTORY);

    bool exists = false;
    assert(solar_os_storage_exists(alpha, &exists) == ESP_OK);
    assert(exists);
    char missing[SOLAR_OS_STORAGE_PATH_MAX];
    assert(snprintf(missing, sizeof(missing), "%s/missing", root) > 0);
    assert(solar_os_storage_exists(missing, &exists) == ESP_OK);
    assert(!exists);

    bool saw_alpha = false;
    bool saw_beta = false;
    bool saw_gamma = false;
    bool saw_one = false;
    size_t cursor = 0U;
    size_t total = 0U;
    bool has_more = false;
    do {
        solar_os_storage_entry_t entries[2];
        size_t count = 0U;
        size_t next_cursor = cursor;
        assert(solar_os_storage_scandir(root,
                                        cursor,
                                        2U,
                                        entries,
                                        &count,
                                        &next_cursor,
                                        &has_more) == ESP_OK);
        assert(count <= 2U);
        for (size_t i = 0U; i < count; i++) {
            if (strcmp(entries[i].name, "alpha.txt") == 0) {
                assert(!saw_alpha);
                saw_alpha = true;
                assert(entries[i].metadata.type == SOLAR_OS_STORAGE_ENTRY_FILE);
            } else if (strcmp(entries[i].name, "beta") == 0) {
                assert(!saw_beta);
                saw_beta = true;
                assert(entries[i].metadata.type == SOLAR_OS_STORAGE_ENTRY_DIRECTORY);
            } else if (strcmp(entries[i].name, "gamma.txt") == 0) {
                assert(!saw_gamma);
                saw_gamma = true;
                assert(entries[i].metadata.type == SOLAR_OS_STORAGE_ENTRY_FILE);
            } else if (strcmp(entries[i].name, "one") == 0) {
                assert(!saw_one);
                saw_one = true;
                assert(entries[i].metadata.type == SOLAR_OS_STORAGE_ENTRY_DIRECTORY);
            } else {
                assert(false);
            }
        }
        total += count;
        if (has_more) {
            assert(count == 2U);
            assert(next_cursor == cursor + count);
            cursor = next_cursor;
        }
    } while (has_more);
    assert(total == 4U);
    assert(saw_alpha && saw_beta && saw_gamma && saw_one);

    assert(remove(alpha) == 0);
    assert(remove(gamma) == 0);
    assert(rmdir(nested) == 0);
    assert(rmdir(nested_parent) == 0);
    assert(rmdir(beta) == 0);
    assert(rmdir(root) == 0);
}

static void assert_discovery_notifications(void)
{
    char root[] = "/tmp/solaros-storage-revision-XXXXXX";
    assert(mkdtemp(root));
    char file[SOLAR_OS_STORAGE_PATH_MAX], moved[SOLAR_OS_STORAGE_PATH_MAX];
    snprintf(file, sizeof(file), "%s/app.elf", root);
    snprintf(moved, sizeof(moved), "%s/new.elf", root);
    uint32_t revision = solar_os_storage_revision();
    assert(solar_os_storage_write_file(file, "ELF", 3U, false) == ESP_OK);
    assert(solar_os_storage_revision() != revision);
    revision = solar_os_storage_revision();
    char content[4];
    size_t read;
    assert(solar_os_storage_read_file(file, content, sizeof(content), &read) == ESP_OK);
    assert(read == 3U && solar_os_storage_revision() == revision);
    assert(solar_os_storage_remove(moved) == ESP_FAIL);
    assert(solar_os_storage_revision() == revision);
    assert(solar_os_storage_rename(file, moved) == ESP_OK);
    assert(solar_os_storage_revision() != revision);
    revision = solar_os_storage_revision();
    assert(solar_os_storage_remove(moved) == ESP_OK);
    assert(solar_os_storage_revision() != revision);
    revision = solar_os_storage_revision();
    assert(solar_os_storage_rmdir(root) == ESP_OK);
    assert(solar_os_storage_revision() != revision);
    revision = solar_os_storage_revision();
    solar_os_storage_notify_changed();
    assert(solar_os_storage_revision() != revision);
}

static void assert_sd_reinsertion_recovery(void)
{
    assert(solar_os_storage_mount() == ESP_OK && sd_mounts == 1 && sd_unmounts == 0);
    sd_needs_reinit = true;
    image_busy = true;
    assert(solar_os_storage_mount() == ESP_ERR_INVALID_STATE);
    assert(sd_mounted && sd_mounts == 1 && sd_unmounts == 0);
    image_busy = false;
    sd_unmount_error = ESP_FAIL;
    assert(solar_os_storage_mount() == ESP_FAIL && sd_mounts == 1 && sd_unmounts == 1);
    sd_unmount_error = ESP_OK;
    sd_mount_error = ESP_ERR_TIMEOUT;
    uint32_t revision = solar_os_storage_revision();
    assert(solar_os_storage_mount() == ESP_ERR_TIMEOUT);
    assert(!sd_mounted && sd_mounts == 2 && sd_unmounts == 2);
    assert(solar_os_storage_revision() != revision);
    sd_mount_error = ESP_OK;
    sd_needs_reinit = false;
    assert(solar_os_storage_mount() == ESP_OK && sd_mounted && sd_unmounts == 2);
    sd_needs_reinit = true;
    assert(solar_os_storage_mount_volume("sd0p1", "/sdcard") == ESP_OK);
    assert(sd_mounted && sd_mounts == 4 && sd_unmounts == 3);
    sd_mounted = false;
    sd_needs_reinit = true;
    sd_unmount_error = ESP_ERR_INVALID_STATE;
    assert(solar_os_storage_mount() == ESP_OK && sd_mounted && sd_unmounts == 4);
    sd_unmount_error = ESP_OK;
}

static void assert_flash_unrecognized_block(void)
{
    solar_os_storage_block_t block;
    assert(solar_os_storage_get_block(2, &block));
    assert(strcmp(block.name, "flash") == 0 && strcmp(block.fs, "FAT") == 0);

    flash_unrecognized = true;
    assert(solar_os_storage_get_block(2, &block));
    assert(strcmp(block.name, "flash") == 0 && strcmp(block.fs, "?") == 0);
    assert(!block.mounted && block.mount_point[0] == '\0');
    flash_unrecognized = false;
}

int main(void)
{
    assert(solar_os_storage_block_count() == 3);
    assert(solar_os_storage_mount_count() == 3);
    assert_mount(0, "sd0p1", "/sdcard", SOLAR_OS_STORAGE_MOUNT_SD);
    assert_mount(1, "flash", "/flash", SOLAR_OS_STORAGE_MOUNT_FLASH);
    assert_mount(2, "ramfs", "/ram", SOLAR_OS_STORAGE_MOUNT_RAMFS);

    solar_os_storage_mount_info_t mount;
    assert(!solar_os_storage_get_mount(3, &mount));

    char path[SOLAR_OS_STORAGE_PATH_MAX];
    assert(solar_os_storage_default_path(".player", path, sizeof(path)) == ESP_OK);
    assert(strcmp(path, "/sdcard/.player") == 0);

    assert_copy_progress();
    assert_copy_cancel();
    assert_replace_file();
    assert_replace_bundle();
    assert_write_file();
    assert_storage_discovery();
    assert_discovery_notifications();
    assert_sd_reinsertion_recovery();
    assert_flash_unrecognized_block();
#if SOLAR_OS_PACKAGE_SERVICE_USB_STORAGE
    assert_usb_mounts();
#endif

    puts("storage mount tests: ok");
    return 0;
}
