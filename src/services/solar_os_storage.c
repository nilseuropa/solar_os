#include "solar_os_storage.h"
#include "solar_os_disk_image.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_log.h"
#include "esp_random.h"
#include "ff.h"
#include "flash_storage.h"
#include "solar_os_board_caps.h"
#include "solar_os_config.h"
#include "solar_os_memory.h"
#include "solar_os_native_client_ui_utf8.h"
#if SOLAR_OS_PACKAGE_DRIVER_STORAGE_QEMU_HOST
#include "solar_os_qemu_hostfs.h"
#endif
#if SOLAR_OS_PACKAGE_SERVICE_USB_STORAGE
#include "solar_os_usb_storage.h"
#endif
#include "solar_os_ramfs.h"

#ifndef SOLAR_OS_PACKAGE_EXPANSION_SDSPI
#error "solar_os_config.h must define SOLAR_OS_PACKAGE_EXPANSION_SDSPI"
#endif
#ifndef SOLAR_OS_PACKAGE_EXPANSION_SDMMC
#error "solar_os_config.h must define SOLAR_OS_PACKAGE_EXPANSION_SDMMC"
#endif

#if SOLAR_OS_BOARD_HAS_SD || SOLAR_OS_PACKAGE_EXPANSION_SDSPI || \
    SOLAR_OS_PACKAGE_EXPANSION_SDMMC
#include "solar_os_board_storage.h"
#define SOLAR_OS_STORAGE_HAS_REMOVABLE 1
#else
#define SOLAR_OS_STORAGE_HAS_REMOVABLE 0
#endif

#define SOLAR_OS_STORAGE_COPY_BUFFER_SIZE 512
#define SOLAR_OS_STORAGE_FAT_NAME_UNITS_MAX 255U
#define SOLAR_OS_STORAGE_DEFAULT_MOUNT_POINT "/sdcard"

static const char *TAG = "storage";
static atomic_uint storage_revision;

uint32_t solar_os_storage_revision(void)
{
    return atomic_load(&storage_revision);
}

void solar_os_storage_notify_changed(void)
{
    atomic_fetch_add(&storage_revision, 1U);
}

static esp_err_t get_usage_for_fatfs_path(const char *fatfs_path, solar_os_storage_usage_t *usage)
{
    if (usage == NULL || fatfs_path == NULL || fatfs_path[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }

    DWORD free_clusters = 0;
    FATFS *fs = NULL;
    const FRESULT result = f_getfree(fatfs_path, &free_clusters, &fs);
    if (result != FR_OK || fs == NULL) {
        return ESP_FAIL;
    }

#if FF_MAX_SS != FF_MIN_SS
    const uint32_t sector_size = fs->ssize;
#else
    const uint32_t sector_size = FF_MAX_SS;
#endif
    const uint64_t cluster_size = (uint64_t)fs->csize * sector_size;
    const uint64_t total_clusters = fs->n_fatent > 2 ? (uint64_t)fs->n_fatent - 2ULL : 0ULL;

    usage->total_bytes = total_clusters * cluster_size;
    usage->free_bytes = (uint64_t)free_clusters * cluster_size;
    usage->used_bytes =
        usage->total_bytes >= usage->free_bytes ? usage->total_bytes - usage->free_bytes : 0ULL;
    return ESP_OK;
}

static bool path_is_on_mount(const char *path, const char *mount_point)
{
    if (path == NULL || mount_point == NULL || mount_point[0] == '\0') {
        return false;
    }
    if (strcmp(mount_point, "/") == 0) {
        return path[0] == '/';
    }

    const size_t len = strlen(mount_point);
    return strncmp(path, mount_point, len) == 0 &&
        (path[len] == '\0' || path[len] == '/');
}

static const char *storage_default_base_path(void)
{
    return solar_os_ramfs_path_has_mount_prefix("/") ? "/" : solar_os_storage_mount_point();
}

static const char *storage_flash_default_mount_point(void)
{
#if SOLAR_OS_BOARD_HAS_SD
    return FLASH_STORAGE_MOUNT_POINT;
#else
    return FLASH_STORAGE_ROOT_MOUNT_POINT;
#endif
}

static bool storage_flash_path_matches(const char *path)
{
    return path_is_on_mount(path, storage_flash_default_mount_point());
}

static bool storage_flash_prefix_is_reserved(void)
{
    return strcmp(storage_flash_default_mount_point(), FLASH_STORAGE_ROOT_MOUNT_POINT) != 0;
}

static esp_err_t storage_flash_get_usage(solar_os_storage_usage_t *usage)
{
    uint64_t total = 0;
    uint64_t used = 0;
    uint64_t free_space = 0;
    esp_err_t ret = flash_storage_get_usage(&total, &used, &free_space);
    if (ret != ESP_OK) {
        return ret;
    }

    usage->total_bytes = total;
    usage->used_bytes = used;
    usage->free_bytes = free_space;
    return ESP_OK;
}

esp_err_t solar_os_storage_init(void)
{
#if SOLAR_OS_PACKAGE_DRIVER_STORAGE_QEMU_HOST
    const esp_err_t host_err = solar_os_qemu_hostfs_mount();
    if (host_err != ESP_OK && host_err != ESP_ERR_NOT_SUPPORTED)
        ESP_LOGW(TAG, "host storage unavailable: %s", esp_err_to_name(host_err));
#endif
#if SOLAR_OS_PACKAGE_SERVICE_USB_STORAGE
    const esp_err_t usb_err = solar_os_usb_storage_init();
    if (usb_err != ESP_OK) return usb_err;
#endif
#if SOLAR_OS_BOARD_HAS_SD
    const esp_err_t sd_err = solar_os_board_storage_mount();
#endif

    const esp_err_t flash_err = flash_storage_mount(storage_flash_default_mount_point());
    if (flash_err != ESP_OK) {
        ESP_LOGW(TAG, "flash storage unavailable: %s", esp_err_to_name(flash_err));
    }

    if (flash_err == ESP_OK) {
        return ESP_OK;
    }
#if SOLAR_OS_BOARD_HAS_SD
    return sd_err;
#else
    return flash_err;
#endif
}

#if SOLAR_OS_STORAGE_HAS_REMOVABLE
static esp_err_t storage_unmount_locked(void);

static esp_err_t storage_prepare_sd_mount_locked(void)
{
    if (!solar_os_board_storage_needs_reinit()) return ESP_OK;
    bool had_mounts = false;
    for (size_t i = 0; i < solar_os_board_storage_block_count(); i++) {
        solar_os_board_storage_block_t block;
        if (solar_os_board_storage_get_block(i, &block) && block.mounted) {
            had_mounts = true;
            break;
        }
    }
    const esp_err_t err = storage_unmount_locked();
    if (had_mounts && err == ESP_OK) solar_os_storage_notify_changed();
    return !had_mounts && err == ESP_ERR_INVALID_STATE ? ESP_OK : err;
}
#endif

static esp_err_t storage_mount_locked(void)
{
#if SOLAR_OS_STORAGE_HAS_REMOVABLE
    if (solar_os_board_storage_available()) {
        const esp_err_t err = storage_prepare_sd_mount_locked();
        return err == ESP_OK ? solar_os_board_storage_mount() : err;
    }
#endif
    return flash_storage_mount(storage_flash_default_mount_point());
}

esp_err_t solar_os_storage_mount(void)
{
    solar_os_disk_image_registry_lock();
    esp_err_t err = storage_mount_locked();
    solar_os_disk_image_registry_unlock();
    if (err == ESP_OK) solar_os_storage_notify_changed();
    return err;
}

static esp_err_t storage_mount_volume_locked(const char *name, const char *mount_point)
{
#if SOLAR_OS_PACKAGE_DRIVER_STORAGE_QEMU_HOST
    if (name && (!strcmp(name, "host") || !strcmp(name, SOLAR_OS_QEMU_HOSTFS_MOUNT))) {
        if (mount_point && mount_point[0] && strcmp(mount_point, SOLAR_OS_QEMU_HOSTFS_MOUNT))
            return ESP_ERR_INVALID_ARG;
        return solar_os_qemu_hostfs_mount();
    }
#endif
#if SOLAR_OS_PACKAGE_SERVICE_USB_STORAGE
    if (name && !strcmp(name, "usb0")) {
        if (mount_point && mount_point[0] && strcmp(mount_point, SOLAR_OS_USB_STORAGE_MOUNT_POINT))
            return ESP_ERR_INVALID_ARG;
        return solar_os_usb_storage_mount();
    }
#endif
    if (name && name[0] && strcmp(name, "flash") &&
        (strncmp(name, "sd0", 3) || strchr(name, '/') || strchr(name, '.'))) {
        char path[SOLAR_OS_STORAGE_PATH_MAX];
        esp_err_t err = solar_os_storage_resolve_path(name, path, sizeof(path));
        return err == ESP_OK ? solar_os_disk_image_mount(path, mount_point, 0) : err;
    }
    if (name != NULL && strcmp(name, "flash") == 0) {
        return flash_storage_mount(
            mount_point != NULL && mount_point[0] != '\0' ?
                mount_point : storage_flash_default_mount_point());
    }
#if SOLAR_OS_STORAGE_HAS_REMOVABLE
    if (solar_os_board_storage_available()) {
        const esp_err_t err = storage_prepare_sd_mount_locked();
        return err == ESP_OK ? solar_os_board_storage_mount_volume(name, mount_point) : err;
    }
#endif
    (void)name;
    (void)mount_point;
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t solar_os_storage_mount_volume(const char *name, const char *mount_point)
{
    solar_os_disk_image_registry_lock();
    esp_err_t err = storage_mount_volume_locked(name, mount_point);
    solar_os_disk_image_registry_unlock();
    if (err == ESP_OK) solar_os_storage_notify_changed();
    return err;
}

static esp_err_t storage_unmount_locked(void)
{
#if SOLAR_OS_STORAGE_HAS_REMOVABLE
    const size_t count = solar_os_storage_mount_count();
    for (size_t i = 0; i < count; ++i) {
        solar_os_storage_mount_info_t mount;
        if (solar_os_storage_get_mount(i, &mount) && mount.type == SOLAR_OS_STORAGE_MOUNT_SD &&
            solar_os_disk_image_backing_busy(mount.mount_point)) return ESP_ERR_INVALID_STATE;
    }
#endif
#if SOLAR_OS_STORAGE_HAS_REMOVABLE
    if (solar_os_board_storage_available()) {
        return solar_os_board_storage_unmount();
    }
#endif
    if (solar_os_disk_image_backing_busy(flash_storage_mount_point())) return ESP_ERR_INVALID_STATE;
    return flash_storage_unmount();
}

esp_err_t solar_os_storage_unmount(void)
{
    solar_os_disk_image_registry_lock();
    esp_err_t err = storage_unmount_locked();
    solar_os_disk_image_registry_unlock();
    if (err == ESP_OK) solar_os_storage_notify_changed();
    return err;
}

static esp_err_t storage_unmount_volume_locked(const char *target)
{
    if (!target || !target[0]) return solar_os_storage_unmount();
    esp_err_t image_err = solar_os_disk_image_unmount(target);
    if (image_err != ESP_ERR_NOT_FOUND) return image_err;
    for (size_t i = 0; target && i < solar_os_storage_mount_count(); ++i) {
        solar_os_storage_mount_info_t mount;
        if (solar_os_storage_get_mount(i, &mount) &&
            (!strcmp(target, mount.name) || !strcmp(target, mount.mount_point)) &&
            solar_os_disk_image_backing_busy(mount.mount_point)) return ESP_ERR_INVALID_STATE;
    }
#if SOLAR_OS_PACKAGE_SERVICE_USB_STORAGE
    if (!strcmp(target, "usb0") || !strcmp(target, SOLAR_OS_USB_STORAGE_MOUNT_POINT))
        return solar_os_usb_storage_unmount();
#endif
#if SOLAR_OS_PACKAGE_DRIVER_STORAGE_QEMU_HOST
    if (!strcmp(target, "host") || !strcmp(target, SOLAR_OS_QEMU_HOSTFS_MOUNT))
        return solar_os_qemu_hostfs_unmount();
#endif
    if (target != NULL &&
        (strcmp(target, "flash") == 0 ||
         (flash_storage_is_mounted() &&
          strcmp(target, flash_storage_mount_point()) == 0))) {
        return flash_storage_unmount();
    }
#if SOLAR_OS_STORAGE_HAS_REMOVABLE
    if (solar_os_board_storage_available()) {
        return solar_os_board_storage_unmount_volume(target);
    }
#endif
    (void)target;
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t solar_os_storage_shutdown_hardware(void)
{
#if SOLAR_OS_STORAGE_HAS_REMOVABLE
    return solar_os_board_storage_shutdown();
#else
    return ESP_OK;
#endif
}

esp_err_t solar_os_storage_prepare_shutdown(void)
{
    if (fflush(NULL) != 0) return ESP_FAIL;
    for (;;) {
        solar_os_storage_mount_info_t target;
        bool found = false;
        const size_t count = solar_os_storage_mount_count();
        /* Release image backing-file claims before their parent volumes. */
        for (unsigned pass = 0; pass < 2U && !found; pass++) {
            for (size_t i = 0; i < count; i++) {
                if (!solar_os_storage_get_mount(i, &target)) continue;
                if ((pass == 0 && target.type == SOLAR_OS_STORAGE_MOUNT_IMAGE) ||
                    (pass == 1 && target.type != SOLAR_OS_STORAGE_MOUNT_RAMFS)) {
                    found = true;
                    break;
                }
            }
        }
        if (!found) return ESP_OK;
        const esp_err_t err = solar_os_storage_unmount_volume(target.mount_point);
        if (err != ESP_OK) return err;
        if (solar_os_storage_mount_count() >= count) return ESP_ERR_INVALID_STATE;
    }
}

esp_err_t solar_os_storage_unmount_volume(const char *target)
{
    solar_os_disk_image_registry_lock();
    esp_err_t err = storage_unmount_volume_locked(target);
    solar_os_disk_image_registry_unlock();
    if (err == ESP_OK) solar_os_storage_notify_changed();
    return err;
}

static esp_err_t storage_format_locked(const char *target)
{
    if (target == NULL || target[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    if (strcmp(target, "flash") == 0) {
        if (solar_os_disk_image_backing_busy(flash_storage_mount_point())) return ESP_ERR_INVALID_STATE;
        return flash_storage_format(storage_flash_default_mount_point());
    }
#if SOLAR_OS_STORAGE_HAS_REMOVABLE
    if (solar_os_board_storage_available()) {
        return solar_os_board_storage_format(target);
    }
#endif
    return ESP_ERR_NOT_FOUND;
}

esp_err_t solar_os_storage_format(const char *target)
{
    solar_os_disk_image_registry_lock();
    esp_err_t err = storage_format_locked(target);
    solar_os_disk_image_registry_unlock();
    if (err == ESP_OK) solar_os_storage_notify_changed();
    return err;
}

bool solar_os_storage_is_mounted(void)
{
#if SOLAR_OS_STORAGE_HAS_REMOVABLE
    if (solar_os_board_storage_is_mounted()) {
        return true;
    }
#endif
    return flash_storage_is_mounted();
}

bool solar_os_storage_sd_is_mounted(void)
{
#if SOLAR_OS_STORAGE_HAS_REMOVABLE
    return solar_os_board_storage_available() && solar_os_board_storage_is_mounted();
#else
    return false;
#endif
}

void solar_os_storage_get_status(char *buffer, size_t len)
{
#if SOLAR_OS_STORAGE_HAS_REMOVABLE
    if (solar_os_board_storage_is_mounted()) {
        solar_os_board_storage_get_status(buffer, len);
        return;
    }
#endif
    flash_storage_get_status(buffer, len);
}

void solar_os_storage_sd_get_status(char *buffer, size_t len)
{
#if SOLAR_OS_STORAGE_HAS_REMOVABLE
    if (solar_os_board_storage_available()) {
        solar_os_board_storage_get_status(buffer, len);
        return;
    }
#endif
    if (buffer != NULL && len > 0) {
        strlcpy(buffer, "not supported", len);
    }
}

const char *solar_os_storage_mount_point(void)
{
#if SOLAR_OS_STORAGE_HAS_REMOVABLE
    if (solar_os_board_storage_is_mounted()) {
        return solar_os_board_storage_mount_point();
    }
#endif
    return flash_storage_is_mounted() ?
        flash_storage_mount_point() :
        storage_flash_default_mount_point();
}

bool solar_os_storage_flash_is_mounted(void)
{
    return flash_storage_is_mounted();
}

void solar_os_storage_flash_get_status(char *buffer, size_t len)
{
    flash_storage_get_status(buffer, len);
}

bool solar_os_storage_flash_is_unrecognized(void)
{
    return flash_storage_is_unrecognized();
}

const char *solar_os_storage_flash_mount_point(void)
{
    return flash_storage_is_mounted() ?
        flash_storage_mount_point() :
        storage_flash_default_mount_point();
}

const char *solar_os_storage_sd_mount_point(void)
{
#if SOLAR_OS_STORAGE_HAS_REMOVABLE
    return solar_os_board_storage_mount_point();
#else
    return SOLAR_OS_STORAGE_DEFAULT_MOUNT_POINT;
#endif
}

esp_err_t solar_os_storage_get_usage(solar_os_storage_usage_t *usage)
{
    return solar_os_storage_get_usage_for_path(solar_os_storage_mount_point(), usage);
}

esp_err_t solar_os_storage_get_usage_for_path(const char *path, solar_os_storage_usage_t *usage)
{
    if (usage == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (path == NULL || path[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    solar_os_storage_block_t image_block;
    for (size_t i = 0; solar_os_disk_image_get_block(i, &image_block); ++i)
        if (path_is_on_mount(path, image_block.mount_point))
            return solar_os_storage_get_usage_for_block(&image_block, usage);
    uint64_t total = 0;
    uint64_t used = 0;
    uint64_t free_space = 0;
    esp_err_t ramfs_err = solar_os_ramfs_get_usage_for_path(path, &total, &used, &free_space);
    if (ramfs_err == ESP_OK) {
        usage->total_bytes = total;
        usage->used_bytes = used;
        usage->free_bytes = free_space;
        return ESP_OK;
    }

#if SOLAR_OS_PACKAGE_SERVICE_USB_STORAGE
    if (path_is_on_mount(path, SOLAR_OS_USB_STORAGE_MOUNT_POINT))
        return solar_os_usb_storage_get_usage(usage);
#endif
#if SOLAR_OS_PACKAGE_DRIVER_STORAGE_QEMU_HOST
    if (path_is_on_mount(path, SOLAR_OS_QEMU_HOSTFS_MOUNT))
        return solar_os_qemu_hostfs_get_usage(usage);
#endif
    if (storage_flash_path_matches(path)) {
        return flash_storage_is_mounted() ? storage_flash_get_usage(usage) : ESP_ERR_INVALID_STATE;
    }

#if !SOLAR_OS_STORAGE_HAS_REMOVABLE
    return ESP_ERR_NOT_FOUND;
#else
    if (!solar_os_storage_sd_is_mounted() &&
        strcmp(path, solar_os_storage_sd_mount_point()) == 0) {
        return ESP_ERR_INVALID_STATE;
    }

    solar_os_storage_block_t match;
    bool found = false;
    size_t best_len = 0;
    const size_t count = solar_os_storage_block_count();
    for (size_t i = 0; i < count; i++) {
        solar_os_storage_block_t block;
        if (!solar_os_storage_get_block(i, &block) || !block.mounted) {
            continue;
        }

        const size_t mount_len = strlen(block.mount_point);
        if (mount_len > best_len && path_is_on_mount(path, block.mount_point)) {
            match = block;
            found = true;
            best_len = mount_len;
        }
    }

    return found ? solar_os_storage_get_usage_for_block(&match, usage) : ESP_ERR_NOT_FOUND;
#endif
}

esp_err_t solar_os_storage_get_usage_for_block(const solar_os_storage_block_t *block,
                                               solar_os_storage_usage_t *usage)
{
    if (block == NULL || usage == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
#if SOLAR_OS_PACKAGE_SERVICE_USB_STORAGE
    if (!strcmp(block->name, "usb0")) return solar_os_usb_storage_get_usage(usage);
#endif
    if (!block->mounted || block->logical_volume == SOLAR_OS_STORAGE_LOGICAL_VOLUME_INVALID) {
        return ESP_ERR_INVALID_STATE;
    }
    if (strcmp(block->name, "flash") == 0) {
        return storage_flash_get_usage(usage);
    }

    char drive[3] = {(char)('0' + block->logical_volume), ':', '\0'};
    return get_usage_for_fatfs_path(drive, usage);
}

esp_err_t solar_os_storage_rescan(void)
{
#if SOLAR_OS_STORAGE_HAS_REMOVABLE
    return solar_os_board_storage_available() ? solar_os_board_storage_rescan() : ESP_OK;
#else
    return ESP_OK;
#endif
}

size_t solar_os_storage_block_count(void)
{
    size_t usb_count = 0;
#if SOLAR_OS_PACKAGE_SERVICE_USB_STORAGE
    solar_os_storage_block_t usb;
    usb_count = solar_os_usb_storage_get_block(&usb) ? 1U : 0U;
#endif
#if SOLAR_OS_STORAGE_HAS_REMOVABLE
    return solar_os_board_storage_block_count() + 1U + solar_os_disk_image_mount_count() + usb_count;
#else
    return 1U + solar_os_disk_image_mount_count() + usb_count;
#endif
}

bool solar_os_storage_get_block(size_t index, solar_os_storage_block_t *block)
{
    if (block == NULL) {
        return false;
    }

#if SOLAR_OS_STORAGE_HAS_REMOVABLE
    const size_t board_count = solar_os_board_storage_block_count();
    if (index < board_count) {
        solar_os_board_storage_block_t board_block;
        if (!solar_os_board_storage_get_block(index, &board_block)) {
            return false;
        }

        memset(block, 0, sizeof(*block));
        strlcpy(block->name, board_block.name, sizeof(block->name));
        block->type = board_block.type == SOLAR_OS_BOARD_STORAGE_BLOCK_PARTITION ?
            SOLAR_OS_STORAGE_BLOCK_PARTITION :
            SOLAR_OS_STORAGE_BLOCK_DISK;
        block->partition_number = board_block.partition_number;
        block->mbr_type = board_block.mbr_type;
        block->bootable = board_block.bootable;
        block->mountable = board_block.mountable;
        block->mounted = board_block.mounted;
        block->whole_disk_filesystem = board_block.whole_disk_filesystem;
        block->logical_volume = board_block.logical_volume;
        block->start_sector = board_block.start_sector;
        block->sector_count = board_block.sector_count;
        block->sector_size = board_block.sector_size;
        block->size_bytes = board_block.size_bytes;
        strlcpy(block->fs, board_block.fs, sizeof(block->fs));
        strlcpy(block->type_name, board_block.type_name, sizeof(block->type_name));
        strlcpy(block->mount_point, board_block.mount_point, sizeof(block->mount_point));
        return true;
    }
    index -= board_count;
#endif
    if (index != 0) {
        index--;
#if SOLAR_OS_PACKAGE_SERVICE_USB_STORAGE
        solar_os_storage_block_t usb;
        if (solar_os_usb_storage_get_block(&usb)) {
            if (!index) { *block = usb; return true; }
            index--;
        }
#endif
        return solar_os_disk_image_get_block(index, block);
    }
    memset(block, 0, sizeof(*block));
    strlcpy(block->name, "flash", sizeof(block->name));
    block->type = SOLAR_OS_STORAGE_BLOCK_PARTITION;
    block->mountable = true;
    block->mounted = flash_storage_is_mounted();
    block->logical_volume = block->mounted ?
        flash_storage_logical_volume() :
        SOLAR_OS_STORAGE_LOGICAL_VOLUME_INVALID;
    block->sector_size = 4096U;
    block->size_bytes = flash_storage_size_bytes();
    block->sector_count = block->size_bytes / block->sector_size;
    strlcpy(block->fs, flash_storage_is_unrecognized() ? "?" : "FAT",
            sizeof(block->fs));
    strlcpy(block->type_name, "internal", sizeof(block->type_name));
    if (block->mounted) {
        strlcpy(block->mount_point,
                flash_storage_mount_point(),
                sizeof(block->mount_point));
    }
    return block->size_bytes > 0;
}

static bool storage_fill_sd_mount(const solar_os_storage_block_t *block,
                                  solar_os_storage_mount_info_t *mount)
{
    if (block == NULL || mount == NULL || !block->mounted || block->mount_point[0] == '\0') {
        return false;
    }

    memset(mount, 0, sizeof(*mount));
    strlcpy(mount->mount_point, block->mount_point, sizeof(mount->mount_point));
    strlcpy(mount->name, block->name, sizeof(mount->name));
    mount->type = SOLAR_OS_STORAGE_MOUNT_SD;
    return true;
}

static bool storage_fill_flash_mount(solar_os_storage_mount_info_t *mount)
{
    if (mount == NULL || !flash_storage_is_mounted()) {
        return false;
    }

    memset(mount, 0, sizeof(*mount));
    strlcpy(mount->mount_point, flash_storage_mount_point(), sizeof(mount->mount_point));
    strlcpy(mount->name, "flash", sizeof(mount->name));
    mount->type = SOLAR_OS_STORAGE_MOUNT_FLASH;
    return true;
}

static bool storage_block_mount_point_seen(const char *mount_point)
{
    if (mount_point == NULL || mount_point[0] == '\0') {
        return false;
    }

#if SOLAR_OS_STORAGE_HAS_REMOVABLE
    const size_t count = solar_os_board_storage_block_count();
    for (size_t i = 0; i < count; i++) {
        solar_os_storage_block_t block;
        if (solar_os_storage_get_block(i, &block) &&
            block.mounted &&
            strcmp(block.mount_point, mount_point) == 0) {
            return true;
        }
    }
#endif

    return false;
}

size_t solar_os_storage_mount_count(void)
{
    size_t count = 0;
#if SOLAR_OS_PACKAGE_DRIVER_STORAGE_QEMU_HOST
    if (solar_os_qemu_hostfs_is_mounted()) count++;
#endif
#if SOLAR_OS_PACKAGE_SERVICE_USB_STORAGE
    solar_os_storage_block_t usb;
    if (solar_os_usb_storage_get_block(&usb) && usb.mounted) count++;
#endif

#if SOLAR_OS_STORAGE_HAS_REMOVABLE
    const size_t block_count = solar_os_board_storage_block_count();
    for (size_t i = 0; i < block_count; i++) {
        solar_os_storage_block_t block;
        if (solar_os_storage_get_block(i, &block) &&
            block.mounted &&
            block.mount_point[0] != '\0') {
            count++;
        }
    }
    if (solar_os_storage_sd_is_mounted() &&
        !storage_block_mount_point_seen(solar_os_storage_sd_mount_point())) {
        count++;
    }
#endif

    if (flash_storage_is_mounted()) {
        count++;
    }

    count += solar_os_ramfs_mount_count();
    count += solar_os_disk_image_mount_count();
    return count;
}

bool solar_os_storage_get_mount(size_t index, solar_os_storage_mount_info_t *mount)
{
    if (mount == NULL) {
        return false;
    }

#if SOLAR_OS_STORAGE_HAS_REMOVABLE
    const size_t block_count = solar_os_board_storage_block_count();
    for (size_t i = 0; i < block_count; i++) {
        solar_os_storage_block_t block;
        if (!solar_os_storage_get_block(i, &block) ||
            !block.mounted ||
            block.mount_point[0] == '\0') {
            continue;
        }

        if (index == 0) {
            return storage_fill_sd_mount(&block, mount);
        }
        index--;
    }

    const char *default_mount = solar_os_storage_sd_mount_point();
    if (solar_os_storage_sd_is_mounted() && !storage_block_mount_point_seen(default_mount)) {
        if (index == 0) {
            memset(mount, 0, sizeof(*mount));
            strlcpy(mount->mount_point, default_mount, sizeof(mount->mount_point));
            strlcpy(mount->name, "sd", sizeof(mount->name));
            mount->type = SOLAR_OS_STORAGE_MOUNT_SD;
            return true;
        }
        index--;
    }
#endif

    if (flash_storage_is_mounted()) {
        if (index == 0) {
            return storage_fill_flash_mount(mount);
        }
        index--;
    }

#if SOLAR_OS_PACKAGE_DRIVER_STORAGE_QEMU_HOST
    if (solar_os_qemu_hostfs_is_mounted()) {
        if (!index) {
            memset(mount, 0, sizeof(*mount));
            mount->type = SOLAR_OS_STORAGE_MOUNT_HOST;
            strlcpy(mount->name, "host", sizeof(mount->name));
            strlcpy(mount->mount_point, SOLAR_OS_QEMU_HOSTFS_MOUNT, sizeof(mount->mount_point));
            return true;
        }
        index--;
    }
#endif
    solar_os_ramfs_info_t ramfs;
#if SOLAR_OS_PACKAGE_SERVICE_USB_STORAGE
    solar_os_storage_block_t usb;
    if (solar_os_usb_storage_get_block(&usb) && usb.mounted) {
        if (!index) {
            memset(mount, 0, sizeof(*mount));
            mount->type = SOLAR_OS_STORAGE_MOUNT_USB;
            strlcpy(mount->name, "usb0", sizeof(mount->name));
            strlcpy(mount->mount_point, SOLAR_OS_USB_STORAGE_MOUNT_POINT, sizeof(mount->mount_point));
            return true;
        }
        index--;
    }
#endif
    if (index >= solar_os_ramfs_mount_count()) {
        return solar_os_disk_image_get_mount(index - solar_os_ramfs_mount_count(), mount);
    }
    if (!solar_os_ramfs_get_info(index, &ramfs)) {
        return false;
    }

    memset(mount, 0, sizeof(*mount));
    strlcpy(mount->mount_point, ramfs.mount_point, sizeof(mount->mount_point));
    strlcpy(mount->name, "ramfs", sizeof(mount->name));
    mount->type = SOLAR_OS_STORAGE_MOUNT_RAMFS;
    return true;
}

bool solar_os_storage_root_is_mounted(void)
{
    char mount[SOLAR_OS_STORAGE_MOUNT_POINT_MAX];
    return solar_os_storage_path_mount_point("/", mount, sizeof(mount)) == ESP_OK &&
        strcmp(mount, "/") == 0;
}

bool solar_os_storage_path_has_mount_prefix(const char *path)
{
    char mount_point[SOLAR_OS_STORAGE_MOUNT_POINT_MAX];
    return solar_os_storage_path_mount_point(path, mount_point, sizeof(mount_point)) == ESP_OK;
}

esp_err_t solar_os_storage_path_mount_point(const char *path,
                                            char *mount_point,
                                            size_t mount_point_len)
{
    if (path == NULL || path[0] == '\0' || mount_point == NULL || mount_point_len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
#if SOLAR_OS_PACKAGE_SERVICE_USB_STORAGE
    if (path_is_on_mount(path, SOLAR_OS_USB_STORAGE_MOUNT_POINT)) {
        solar_os_usb_storage_status_t usb;
        solar_os_usb_storage_get_status(&usb);
        if (!usb.mounted) return ESP_ERR_NOT_FOUND;
    }
#endif
    char best_mount[SOLAR_OS_STORAGE_MOUNT_POINT_MAX] = {0};
    size_t best_len = 0;
#if SOLAR_OS_PACKAGE_DRIVER_STORAGE_QEMU_HOST
    if (path_is_on_mount(path, SOLAR_OS_QEMU_HOSTFS_MOUNT)) {
        if (!solar_os_qemu_hostfs_is_mounted()) return ESP_ERR_NOT_FOUND;
        strlcpy(best_mount, SOLAR_OS_QEMU_HOSTFS_MOUNT, sizeof(best_mount));
        best_len = strlen(best_mount);
    }
#endif
    char ramfs_mount[SOLAR_OS_RAMFS_MOUNT_POINT_MAX];
    if (solar_os_ramfs_path_mount_point(path, ramfs_mount, sizeof(ramfs_mount)) == ESP_OK) {
        if (strlen(ramfs_mount) > best_len &&
            strlcpy(best_mount, ramfs_mount, sizeof(best_mount)) >= sizeof(best_mount)) {
            return ESP_ERR_INVALID_SIZE;
        }
        best_len = strlen(best_mount);
    }

    const char *default_mount = solar_os_storage_sd_mount_point();
    if (solar_os_storage_sd_is_mounted() && strlen(default_mount) > best_len && path_is_on_mount(path, default_mount)) {
        best_len = strlen(default_mount);
        if (strlcpy(best_mount, default_mount, sizeof(best_mount)) >= sizeof(best_mount)) {
            return ESP_ERR_INVALID_SIZE;
        }
    }

    const size_t count = solar_os_storage_block_count();
    for (size_t i = 0; i < count; i++) {
        solar_os_storage_block_t block;
        if (!solar_os_storage_get_block(i, &block) ||
            !block.mounted ||
            block.mount_point[0] == '\0') {
            continue;
        }

        const size_t mount_len = strlen(block.mount_point);
        if (mount_len > best_len && path_is_on_mount(path, block.mount_point)) {
            best_len = mount_len;
            strlcpy(best_mount, block.mount_point, sizeof(best_mount));
        }
    }
    if (flash_storage_is_mounted() || storage_flash_prefix_is_reserved()) {
        const char *flash_mount = flash_storage_is_mounted() ?
            flash_storage_mount_point() :
            storage_flash_default_mount_point();
        const size_t mount_len = strlen(flash_mount);
        if (mount_len > best_len && path_is_on_mount(path, flash_mount)) {
            best_len = mount_len;
            strlcpy(best_mount, flash_mount, sizeof(best_mount));
        }
    }

    if (best_mount[0] == '\0') {
        return ESP_ERR_NOT_FOUND;
    }
    if (strlcpy(mount_point, best_mount, mount_point_len) >= mount_point_len) {
        return ESP_ERR_INVALID_SIZE;
    }
    return ESP_OK;
}

static esp_err_t storage_append_path_segment(char *out,
                                             size_t out_len,
                                             const char *segment,
                                             size_t segment_len)
{
    const size_t out_used = strlen(out);
    const bool needs_slash = !(out_used == 1 && out[0] == '/');
    const size_t slash_len = needs_slash ? 1 : 0;

    if (out_used + slash_len + segment_len >= out_len) {
        return ESP_ERR_INVALID_SIZE;
    }

    if (needs_slash) {
        out[out_used] = '/';
    }
    memcpy(&out[out_used + slash_len], segment, segment_len);
    out[out_used + slash_len + segment_len] = '\0';
    return ESP_OK;
}

static void storage_pop_path_segment(char *out, size_t root_len)
{
    const size_t len = strlen(out);
    if (len <= root_len) {
        out[root_len] = '\0';
        return;
    }

    char *slash = strrchr(out, '/');
    if (slash == NULL || (size_t)(slash - out) <= root_len) {
        out[root_len] = '\0';
        return;
    }

    *slash = '\0';
}

esp_err_t solar_os_storage_join_path(const char *base_path,
                                     const char *relative_path,
                                     char *path,
                                     size_t path_len)
{
    if (base_path == NULL || base_path[0] != '/' || path == NULL || path_len == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    size_t base_len = strlen(base_path);
    while (base_len > 1 && base_path[base_len - 1] == '/') {
        base_len--;
    }
    if (base_len >= path_len) {
        return ESP_ERR_INVALID_SIZE;
    }
    memcpy(path, base_path, base_len);
    path[base_len] = '\0';
    const size_t root_len = base_len;

    const char *cursor = relative_path;
    if (cursor == NULL) {
        return ESP_OK;
    }

    while (*cursor != '\0') {
        while (*cursor == '/') {
            cursor++;
        }
        const char *segment = cursor;
        while (*cursor != '\0' && *cursor != '/') {
            cursor++;
        }
        const size_t segment_len = (size_t)(cursor - segment);

        if (segment_len == 0 ||
            (segment_len == 1 && segment[0] == '.')) {
            continue;
        }
        if (segment_len == 2 && segment[0] == '.' && segment[1] == '.') {
            storage_pop_path_segment(path, root_len);
            continue;
        }

        esp_err_t ret = storage_append_path_segment(path, path_len, segment, segment_len);
        if (ret != ESP_OK) {
            return ret;
        }
    }

    return ESP_OK;
}

esp_err_t solar_os_storage_default_path(const char *relative_path, char *path, size_t path_len)
{
    return solar_os_storage_join_path(solar_os_storage_mount_point(),
                                      relative_path,
                                      path,
                                      path_len);
}

esp_err_t solar_os_storage_normalize_path(const char *path, char *out, size_t out_len)
{
    if (path == NULL || path[0] == '\0' || out == NULL || out_len == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    char root[SOLAR_OS_STORAGE_MOUNT_POINT_MAX];
    esp_err_t ret = solar_os_storage_path_mount_point(path, root, sizeof(root));
    if (ret != ESP_OK) {
        return ret;
    }

    const size_t root_len = strlen(root);
    if (root_len >= out_len) {
        return ESP_ERR_INVALID_SIZE;
    }
    strlcpy(out, root, out_len);

    const char *cursor = path + root_len;
    while (*cursor == '/') {
        cursor++;
    }

    while (*cursor != '\0') {
        const char *segment = cursor;
        while (*cursor != '\0' && *cursor != '/') {
            cursor++;
        }
        const size_t segment_len = (size_t)(cursor - segment);

        while (*cursor == '/') {
            cursor++;
        }

        if (segment_len == 0 ||
            (segment_len == 1 && segment[0] == '.')) {
            continue;
        }

        if (segment_len == 2 && segment[0] == '.' && segment[1] == '.') {
            storage_pop_path_segment(out, root_len);
            continue;
        }

        ret = storage_append_path_segment(out, out_len, segment, segment_len);
        if (ret != ESP_OK) {
            return ret;
        }
    }

    return ESP_OK;
}

esp_err_t solar_os_storage_resolve_path_at(const char *cwd,
                                           const char *arg,
                                           char *path,
                                           size_t path_len)
{
    if (path == NULL || path_len == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    const char *base = cwd;
    if (!solar_os_storage_path_has_mount_prefix(base)) {
        base = storage_default_base_path();
    }

    const char *separator = "";
    if (!arg) arg = "";
    if (arg[0] == '/') {
        base = solar_os_storage_path_has_mount_prefix(arg) ? "" : storage_default_base_path();
        if (strcmp(base, "/") == 0) base = "";
    } else if (arg[0] != '\0') {
        separator = strcmp(base, "/") == 0 ? "" : "/";
    }

    char scratch[SOLAR_OS_STORAGE_PATH_MAX];
    const size_t base_len = strlen(base);
    const size_t arg_len = strnlen(arg, 2U * SOLAR_OS_STORAGE_LONG_PATH_MAX);
    const size_t needed = base_len + strlen(separator) + arg_len + 1U;
    if (needed > 2U * SOLAR_OS_STORAGE_LONG_PATH_MAX) return ESP_ERR_INVALID_SIZE;

    /* Allow a temporary spelling longer than the result, for example when
     * moving up from a directory already at the path limit. */
    const bool copy_normalized = needed > path_len;
    char *raw = scratch;
    if (copy_normalized || needed > sizeof(scratch)) {
        raw = solar_os_memory_alloc(needed + (copy_normalized ? needed : 0U),
            SOLAR_OS_MEMORY_TRANSIENT, "storage.path");
        if (raw == NULL) return ESP_ERR_NO_MEM;
    }
    snprintf(raw, needed, "%s%s%s", base, separator, arg);
    char *normalized = copy_normalized ? raw + needed : path;
    esp_err_t result = solar_os_storage_normalize_path(raw, normalized, copy_normalized ? needed : path_len);
    if (result == ESP_OK && copy_normalized) {
        const size_t bytes = strlen(normalized) + 1U;
        if (bytes > path_len) result = ESP_ERR_INVALID_SIZE;
        else memcpy(path, normalized, bytes);
    }
    if (raw != scratch) solar_os_memory_free(raw);
    return result;
}

esp_err_t solar_os_storage_resolve_path(const char *arg, char *path, size_t path_len)
{
    return solar_os_storage_resolve_path_at(NULL, arg, path, path_len);
}

bool solar_os_storage_join_child(char *out, size_t capacity, const char *directory, const char *name)
{
    const size_t length = strlen(directory);
    const size_t separator = length != 0 && directory[length - 1U] != '/';
    const size_t bytes = strlen(name) + 1U;
    if (length >= capacity || bytes > capacity - length - separator) return false;
    if (out != directory) memcpy(out, directory, length);
    if (separator) out[length] = '/';
    memcpy(out + length + separator, name, bytes);
    return true;
}

static bool storage_names_may_alias(const char *source, const char *source_name,
                                      size_t source_len, const char *target,
                                      const char *target_name, size_t target_len)
{
    const size_t source_end = (size_t)(source_name - source) + source_len;
    const size_t target_end = (size_t)(target_name - target) + target_len;
    const size_t scratch_bytes = (source_end > target_end ? source_end : target_end) + 1U;
    char *prefix = solar_os_memory_alloc(scratch_bytes + SOLAR_OS_STORAGE_FILENAME_UTF8_MAX,
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "storage.path-alias");
    if (prefix == NULL) return true;
    memcpy(prefix, target, target_end);
    prefix[target_end] = '\0';
    struct stat target_info;
    if (stat(prefix, &target_info) != 0) {
        solar_os_memory_free(prefix);
        return false;
    }

    memcpy(prefix, source, source_end);
    prefix[source_end] = '\0';
    struct stat source_info;
    if (stat(prefix, &source_info) == 0 && source_info.st_ino != 0 && target_info.st_ino != 0) {
        solar_os_memory_free(prefix);
        return source_info.st_dev == target_info.st_dev && source_info.st_ino == target_info.st_ino;
    }

    /* FAT can resolve a long name and an 8.3 alias to the same entry. */
    const size_t parent_len = (size_t)(source_name - source);
    if (parent_len != 0U) prefix[parent_len > 1U ? parent_len - 1U : 1U] = '\0';
    DIR *dir = opendir(parent_len == 0U ? "." : prefix);
    if (dir == NULL) {
        solar_os_memory_free(prefix);
        return true;
    }
    const bool same_casefold = source_len == target_len &&
        strncasecmp(source_name, target_name, source_len) == 0;
    bool found_source = false;
    bool found_target = false;
    char *name = prefix + scratch_bytes;
    while (!(found_source && found_target) &&
           solar_os_storage_read_dir(dir, name, SOLAR_OS_STORAGE_FILENAME_UTF8_MAX, NULL) > 0) {
        const size_t len = strlen(name);
        const int cmp_source = same_casefold ? strncmp(name, source_name, source_len) :
            strncasecmp(name, source_name, source_len);
        const int cmp_target = same_casefold ? strncmp(name, target_name, target_len) :
            strncasecmp(name, target_name, target_len);
        found_source |= len == source_len && cmp_source == 0;
        found_target |= len == target_len && cmp_target == 0;
    }
    closedir(dir);
    solar_os_memory_free(prefix);
    return !(found_source && found_target);
}

bool solar_os_storage_path_overlaps(const char *source, const char *target)
{
    if (source == NULL || target == NULL || source[0] == '\0' || target[0] == '\0') return false;
    char source_mount[SOLAR_OS_STORAGE_MOUNT_POINT_MAX];
    char target_mount[SOLAR_OS_STORAGE_MOUNT_POINT_MAX];
    if (solar_os_storage_path_mount_point(source, source_mount, sizeof(source_mount)) == ESP_OK &&
        solar_os_storage_path_mount_point(target, target_mount, sizeof(target_mount)) == ESP_OK &&
        strcmp(source_mount, target_mount) != 0) {
        const size_t len = strlen(source);
        return len > 1U && strncasecmp(source, target, len) == 0 && target[len] == '/';
    }

    const char *source_name = source + (source[0] == '/');
    const char *target_name = target + (target[0] == '/');
    while (*source_name != '\0' && *target_name != '\0') {
        const size_t source_len = strcspn(source_name, "/");
        const size_t target_len = strcspn(target_name, "/");
        if (source_len != target_len || memcmp(source_name, target_name, source_len) != 0) {
            if (!storage_names_may_alias(source, source_name, source_len,
                                            target, target_name, target_len)) {
                return false;
            }
            /* An ambiguous FAT name can span multiple components via '\\'. */
            if (memchr(source_name, '\\', source_len) || memchr(target_name, '\\', target_len)) {
                return true;
            }
        }
        source_name += source_len;
        target_name += target_len;
        if (*source_name == '/') source_name++;
        if (*target_name == '/') target_name++;
    }
    return *source_name == '\0';
}

bool solar_os_storage_fat_legacy_path(const char *path, char *legacy, size_t capacity)
{
#if defined(CONFIG_FATFS_API_ENCODING_UTF_8)
    char mount_point[SOLAR_OS_STORAGE_MOUNT_POINT_MAX];
    if (!legacy || !capacity || !path ||
        solar_os_storage_path_mount_point(path, mount_point, sizeof(mount_point)) != ESP_OK) return false;
    solar_os_storage_mount_info_t mount;
    size_t index = 0;
    bool found = false;
    while (solar_os_storage_get_mount(index++, &mount)) {
        if (strcmp(mount_point, mount.mount_point) == 0) {
            found = true;
            break;
        }
    }
    if (!found || mount.type == SOLAR_OS_STORAGE_MOUNT_RAMFS ||
        mount.type == SOLAR_OS_STORAGE_MOUNT_HOST) return false;

    const size_t length = strlen(path);
    size_t written = 0;
    for (size_t offset = 0; offset < length;) {
        uint32_t codepoint;
        const size_t bytes = solar_os_ui_utf8_decode_checked(path + offset, length - offset, &codepoint);
        if (!bytes || codepoint > UINT16_MAX || written + 1U >= capacity) return false;
        const WCHAR oem = ff_uni2oem((WCHAR)codepoint, 437);
        if (!oem || oem > UINT8_MAX) return false;
        legacy[written++] = (char)oem;
        offset += bytes;
    }
    legacy[written] = '\0';
    return written != length;
#else
    (void)path;
    (void)legacy;
    (void)capacity;
    return false;
#endif
}

static esp_err_t storage_errno_to_esp(int error)
{
    switch (error) {
    case ENOENT:
    case ENOTDIR:
        return ESP_ERR_NOT_FOUND;
    case ENOMEM:
        return ESP_ERR_NO_MEM;
    case ENAMETOOLONG:
        return ESP_ERR_INVALID_SIZE;
    case EINVAL:
        return ESP_ERR_INVALID_ARG;
    default:
        return ESP_FAIL;
    }
}

static void storage_metadata_from_stat(const struct stat *info,
                                       solar_os_storage_metadata_t *metadata)
{
    metadata->type = S_ISREG(info->st_mode) ? SOLAR_OS_STORAGE_ENTRY_FILE :
        S_ISDIR(info->st_mode) ? SOLAR_OS_STORAGE_ENTRY_DIRECTORY :
        SOLAR_OS_STORAGE_ENTRY_OTHER;
    metadata->size_bytes = info->st_size >= 0 ? (uint64_t)info->st_size : 0U;
    metadata->modified_seconds = (int64_t)info->st_mtime;
    metadata->mode = (uint32_t)info->st_mode;
}

const char *solar_os_storage_entry_type_name(solar_os_storage_entry_type_t type)
{
    switch (type) {
    case SOLAR_OS_STORAGE_ENTRY_FILE:
        return "file";
    case SOLAR_OS_STORAGE_ENTRY_DIRECTORY:
        return "directory";
    default:
        return "other";
    }
}

esp_err_t solar_os_storage_stat(const char *path, solar_os_storage_metadata_t *metadata)
{
    if (path == NULL || path[0] == '\0' || metadata == NULL) {
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }

    struct stat info;
    if (stat(path, &info) != 0) {
        return storage_errno_to_esp(errno);
    }
    storage_metadata_from_stat(&info, metadata);
    return ESP_OK;
}

esp_err_t solar_os_storage_exists(const char *path, bool *exists)
{
    if (path == NULL || path[0] == '\0' || exists == NULL) {
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }

    struct stat info;
    if (stat(path, &info) == 0) {
        *exists = true;
        return ESP_OK;
    }
    if (errno == ENOENT || errno == ENOTDIR) {
        *exists = false;
        return ESP_OK;
    }
    return storage_errno_to_esp(errno);
}

esp_err_t solar_os_storage_scan_directory(const char *path, size_t cursor, size_t limit,
    solar_os_storage_directory_visitor_fn visitor, void *user, size_t *next_cursor, bool *has_more)
{
    if (path == NULL || path[0] == '\0' || visitor == NULL || next_cursor == NULL || has_more == NULL ||
        limit == 0U || limit > SOLAR_OS_STORAGE_SCANDIR_MAX_LIMIT || cursor > SIZE_MAX - limit) {
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }
    *next_cursor = cursor;
    *has_more = false;
    char *child = solar_os_memory_alloc(SOLAR_OS_STORAGE_LONG_PATH_MAX + SOLAR_OS_STORAGE_FILENAME_UTF8_MAX,
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "storage.scan");
    if (child == NULL) return ESP_ERR_NO_MEM;
    char *name = child + SOLAR_OS_STORAGE_LONG_PATH_MAX;
    DIR *directory = opendir(path);
    if (directory == NULL) {
        const int error = errno;
        solar_os_memory_free(child);
        errno = error;
        return storage_errno_to_esp(error);
    }

    size_t index = 0;
    int status;
    esp_err_t result = ESP_OK;
    while ((status = solar_os_storage_read_dir(directory, name, SOLAR_OS_STORAGE_FILENAME_UTF8_MAX, NULL)) > 0) {
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0 || index++ < cursor) continue;
        if (*next_cursor - cursor == limit) {
            *has_more = true;
            break;
        }
        if (!solar_os_storage_join_child(child, SOLAR_OS_STORAGE_LONG_PATH_MAX, path, name)) {
            errno = ENAMETOOLONG;
            result = ESP_ERR_INVALID_SIZE;
            break;
        }

        struct stat info;
        if (stat(child, &info) != 0) {
            result = storage_errno_to_esp(errno);
            break;
        }
        solar_os_storage_metadata_t metadata;
        storage_metadata_from_stat(&info, &metadata);
        result = visitor(name, &metadata, user);
        if (result != ESP_OK) break;
        (*next_cursor)++;
    }
    if (status < 0 && result == ESP_OK) result = storage_errno_to_esp(errno);
    int read_errno = errno;
    if (closedir(directory) != 0 && result == ESP_OK) {
        read_errno = errno;
        result = storage_errno_to_esp(errno);
    }
    solar_os_memory_free(child);
    errno = read_errno;
    return result;
}

typedef struct {
    solar_os_storage_entry_t *entries;
    size_t count;
} storage_legacy_scan_t;

static esp_err_t storage_legacy_scan_entry(const char *name, const solar_os_storage_metadata_t *metadata,
                                           void *user)
{
    storage_legacy_scan_t *scan = user;
    solar_os_storage_entry_t *entry = &scan->entries[scan->count];
    const size_t bytes = strlen(name) + 1U;
    if (bytes > sizeof(entry->name)) {
        errno = ENAMETOOLONG;
        return ESP_ERR_INVALID_SIZE;
    }
    memcpy(entry->name, name, bytes);
    entry->metadata = *metadata;
    scan->count++;
    return ESP_OK;
}

esp_err_t solar_os_storage_scandir(const char *path,
                                   size_t cursor,
                                   size_t limit,
                                   solar_os_storage_entry_t *entries,
                                   size_t *entry_count,
                                   size_t *next_cursor,
                                   bool *has_more)
{
    if (!entries || !entry_count) {
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }
    storage_legacy_scan_t scan = {.entries = entries};
    esp_err_t result = solar_os_storage_scan_directory(path, cursor, limit, storage_legacy_scan_entry, &scan,
                                                        next_cursor, has_more);
    *entry_count = scan.count;
    return result;
}

esp_err_t solar_os_storage_mkdir(const char *path)
{
    if (path == NULL || path[0] == '\0') {
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }

    if (mkdir(path, 0777) != 0) return ESP_FAIL;
    solar_os_storage_notify_changed();
    return ESP_OK;
}

static esp_err_t storage_ensure_directory(const char *path, bool exist_ok)
{
    struct stat info;
    /* FatFs accepts stat on the mount root and rejects mkdir on it. */
    if (stat(path, &info) != 0) {
        if (mkdir(path, 0777) == 0) {
            solar_os_storage_notify_changed();
            return ESP_OK;
        }
        if (errno != EEXIST) {
            return storage_errno_to_esp(errno);
        }
        /* Another caller may have created the path after the first stat. */
        if (stat(path, &info) != 0) {
            errno = ENOTDIR;
            return ESP_ERR_NOT_FOUND;
        }
    }

    if (!S_ISDIR(info.st_mode)) {
        errno = ENOTDIR;
        return ESP_ERR_NOT_FOUND;
    }
    if (!exist_ok) {
        errno = EEXIST;
        return ESP_ERR_INVALID_STATE;
    }
    return ESP_OK;
}

esp_err_t solar_os_storage_makedirs(const char *path, bool exist_ok)
{
    if (path == NULL || path[0] == '\0') {
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }

    char copy[SOLAR_OS_STORAGE_LONG_PATH_MAX];
    if (strlcpy(copy, path, sizeof(copy)) >= sizeof(copy)) {
        errno = ENAMETOOLONG;
        return ESP_ERR_INVALID_SIZE;
    }
    size_t len = strlen(copy);
    while (len > 1U && copy[len - 1U] == '/') {
        copy[--len] = '\0';
    }

    for (char *separator = copy + (copy[0] == '/' ? 1 : 0);
         (separator = strchr(separator, '/')) != NULL;
         separator++) {
        *separator = '\0';
        const esp_err_t err = storage_ensure_directory(copy, true);
        *separator = '/';
        if (err != ESP_OK) {
            return err;
        }
    }
    return storage_ensure_directory(copy, exist_ok);
}

esp_err_t solar_os_storage_rmdir(const char *path)
{
    if (path == NULL || path[0] == '\0') {
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }

    if (solar_os_disk_image_path_busy(path)) { errno = EBUSY; return ESP_ERR_INVALID_STATE; }
    if (rmdir(path) != 0) return ESP_FAIL;
    solar_os_storage_notify_changed();
    return ESP_OK;
}

esp_err_t solar_os_storage_remove(const char *path)
{
    if (path == NULL || path[0] == '\0') {
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }

    if (solar_os_disk_image_path_busy(path)) { errno = EBUSY; return ESP_ERR_INVALID_STATE; }
    if (remove(path) != 0) return ESP_FAIL;
    solar_os_storage_notify_changed();
    return ESP_OK;
}

esp_err_t solar_os_storage_rename(const char *old_path, const char *new_path)
{
    if (old_path == NULL || old_path[0] == '\0' || new_path == NULL || new_path[0] == '\0') {
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }

    if (solar_os_disk_image_path_busy(old_path) || solar_os_disk_image_path_busy(new_path)) {
        errno = EBUSY; return ESP_ERR_INVALID_STATE;
    }
    if (rename(old_path, new_path) != 0) return ESP_FAIL;
    solar_os_storage_notify_changed();
    return ESP_OK;
}

esp_err_t solar_os_storage_sync_file(FILE *file)
{
    if (file == NULL) {
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }
    if (fflush(file) != 0) {
        return ESP_FAIL;
    }
    const int fd = fileno(file);
    return fd >= 0 && fsync(fd) == 0 ? ESP_OK : ESP_FAIL;
}

esp_err_t solar_os_storage_sibling_path(const char *path,
                                        const char *suffix,
                                        char *out,
                                        size_t out_len)
{
    if (path == NULL || path[0] == '\0' || suffix == NULL || suffix[0] == '\0' ||
        out == NULL || out_len == 0U) {
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }
    const int written = snprintf(out, out_len, "%s%s", path, suffix);
    return written >= 0 && (size_t)written < out_len ?
        ESP_OK : ESP_ERR_INVALID_SIZE;
}

esp_err_t solar_os_storage_check_destination(const char *path)
{
    if (path == NULL || path[0] == '\0') return ESP_ERR_INVALID_ARG;
    if (strlen(path) >= SOLAR_OS_STORAGE_LONG_PATH_MAX) return ESP_ERR_INVALID_SIZE;

    solar_os_storage_mount_info_t mount;
    size_t mount_length = 0;
    bool fat = false;
    for (size_t i = 0; solar_os_storage_get_mount(i, &mount); i++) {
        const size_t length = strlen(mount.mount_point);
        if (length > mount_length && path_is_on_mount(path, mount.mount_point)) {
            mount_length = length;
            fat = mount.type != SOLAR_OS_STORAGE_MOUNT_RAMFS &&
                mount.type != SOLAR_OS_STORAGE_MOUNT_HOST;
        }
    }
    if (!fat) return ESP_OK;

    /* FatFs terminates paths at control bytes and strips trailing dots and spaces.
     * Reject those spellings before stat or rename can address another file. */
    const char *leaf = NULL;
    const char *segment = path + mount_length;
    for (;;) {
        while (*segment == '/') segment++;
        if (*segment == '\0') break;
        leaf = segment;
        const size_t length = strcspn(segment, "/");
        if (segment[length - 1U] == ' ' || segment[length - 1U] == '.') return ESP_ERR_INVALID_ARG;
        size_t units = 0;
        for (size_t offset = 0; offset < length;) {
            uint32_t codepoint;
            const size_t count = solar_os_ui_utf8_decode_checked(segment + offset, length - offset, &codepoint);
            if (count == 0 || codepoint < ' ' ||
                (codepoint < 0x80U && strchr("*:<>|\"?\\\x7f", (int)codepoint))) {
                return ESP_ERR_INVALID_ARG;
            }
            units += codepoint > UINT16_MAX ? 2U : 1U;
            offset += count;
        }
        if (units > SOLAR_OS_STORAGE_FAT_NAME_UNITS_MAX) return ESP_ERR_INVALID_SIZE;
        segment += length;
    }
    if (leaf == NULL || strchr(leaf, '/') != NULL) return ESP_ERR_INVALID_ARG;

    struct stat info;
    if (stat(path, &info) != 0) return errno == ENOENT ? ESP_OK : storage_errno_to_esp(errno);

    /* A successful stat can be an 8.3 alias or a case-insensitive match. */
    const size_t parent_length = (size_t)(leaf - path);
    char *scratch = solar_os_memory_alloc(parent_length + 1U + SOLAR_OS_STORAGE_FILENAME_UTF8_MAX,
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "storage.transfer-target");
    if (scratch == NULL) return ESP_ERR_NO_MEM;
    memcpy(scratch, path, parent_length);
    scratch[parent_length] = '\0';
    DIR *directory = opendir(scratch);
    esp_err_t err = ESP_FAIL;
    if (directory != NULL) {
        char *name = scratch + parent_length + 1U;
        int status;
        err = ESP_ERR_INVALID_STATE;
        while ((status = solar_os_storage_read_dir(directory, name, SOLAR_OS_STORAGE_FILENAME_UTF8_MAX, NULL)) > 0) {
            if (strcmp(leaf, name) == 0) {
                err = ESP_OK;
                break;
            }
        }
        if (status < 0) err = storage_errno_to_esp(errno);
        closedir(directory);
    }
    solar_os_memory_free(scratch);
    return err;
}

esp_err_t solar_os_storage_alloc_sibling(const char *path, const char *name, char **out)
{
    if (out == NULL || path == NULL || name == NULL || name[0] == '\0') return ESP_ERR_INVALID_ARG;
    *out = NULL;
    const size_t path_bytes = strlen(path) + 1U;
    const size_t name_bytes = strlen(name) + 1U;
    if (path_bytes > SOLAR_OS_STORAGE_LONG_PATH_MAX ||
        name_bytes > SOLAR_OS_STORAGE_FILENAME_UTF8_MAX) return ESP_ERR_INVALID_SIZE;
    const char *slash = strrchr(path, '/');
    const size_t prefix = slash != NULL ? (size_t)(slash - path) + 1U : 0U;
    /* Staging basenames are independent of the target's remaining path budget. */

    char *sibling = solar_os_memory_alloc(prefix + name_bytes,
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "storage.transfer-sibling");
    if (sibling == NULL) return ESP_ERR_NO_MEM;
    memcpy(sibling, path, prefix);
    memcpy(sibling + prefix, name, name_bytes);
    *out = sibling;
    return ESP_OK;
}

esp_err_t solar_os_storage_stage_file(const char *path, char **staged, char **backup, FILE **file)
{
    if (staged == NULL || backup == NULL || file == NULL) return ESP_ERR_INVALID_ARG;
    *staged = NULL;
    *backup = NULL;
    *file = NULL;
    const esp_err_t validation = solar_os_storage_check_destination(path);
    if (validation != ESP_OK) return validation;
    for (size_t attempt = 0; attempt < 32U; attempt++) {
        const uint32_t token = esp_random();
        char name[16];
        snprintf(name, sizeof(name), ".p%08" PRIx32, token);
        esp_err_t err = solar_os_storage_alloc_sibling(path, name, staged);
        if (err != ESP_OK) return err;
        snprintf(name, sizeof(name), ".b%08" PRIx32, token);
        err = solar_os_storage_alloc_sibling(path, name, backup);
        if (err != ESP_OK) {
            solar_os_memory_free(*staged);
            *staged = NULL;
            return err;
        }

        /* Check the backup and avoid even a case-insensitive alias of the target. */
        struct stat info;
        if (strcasecmp(path, *staged) != 0 && strcasecmp(path, *backup) != 0 &&
            stat(*backup, &info) != 0 && errno == ENOENT) {
            const int fd = open(*staged, O_WRONLY | O_CREAT | O_EXCL, 0666);
            if (fd >= 0) {
                *file = fdopen(fd, "wb");
                if (*file != NULL) return ESP_OK;
                close(fd);
                (void)unlink(*staged);
                err = ESP_FAIL;
            } else if (errno != EEXIST) {
                err = ESP_FAIL;
            }
        }
        solar_os_memory_free(*staged);
        solar_os_memory_free(*backup);
        *staged = NULL;
        *backup = NULL;
        if (err != ESP_OK) return err;
    }
    return ESP_ERR_INVALID_STATE;
}

esp_err_t solar_os_storage_replace_file(const char *staged_path,
                                        const char *active_path,
                                        const char *backup_path)
{
    const solar_os_storage_replacement_t item = {staged_path, active_path, backup_path};
    return solar_os_storage_replace_files(&item, 1U);
}

static esp_err_t storage_finish_staged_file(const char *path, char *staged, char *backup,
    FILE *file, esp_err_t result, solar_os_storage_cancel_fn cancel, void *user)
{
    if (result == ESP_OK) {
        errno = 0;
        result = solar_os_storage_sync_file(file);
    }
    int error = errno;
    if (fclose(file) != 0 && result == ESP_OK) {
        error = errno;
        result = ESP_FAIL;
    }
    if (result == ESP_OK && cancel != NULL && cancel(user)) {
        error = ECANCELED;
        result = ESP_ERR_INVALID_STATE;
    }
    if (result == ESP_OK) {
        errno = 0;
        result = solar_os_storage_check_destination(path);
        if (result == ESP_OK) result = solar_os_storage_replace_file(staged, path, backup);
        error = errno;
    }
    if (result != ESP_OK) (void)remove(staged);
    solar_os_memory_free(staged);
    solar_os_memory_free(backup);
    if (result != ESP_OK) errno = error != 0 ? error : EIO;
    return result;
}

esp_err_t solar_os_storage_write_file_staged(const char *path, const void *data, size_t data_len)
{
    if (path == NULL || path[0] == '\0' || (data == NULL && data_len != 0U)) {
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }
    if (solar_os_disk_image_path_busy(path)) { errno = EBUSY; return ESP_ERR_INVALID_STATE; }
    char *staged, *backup;
    FILE *file;
    esp_err_t result = solar_os_storage_stage_file(path, &staged, &backup, &file);
    if (result != ESP_OK) return result;
    errno = 0;
    if (data_len != 0 && fwrite(data, 1, data_len, file) != data_len) result = ESP_FAIL;
    return storage_finish_staged_file(path, staged, backup, file, result, NULL, NULL);
}

esp_err_t solar_os_storage_replace_files(
    const solar_os_storage_replacement_t *items, size_t count)
{
    if (items == NULL || count == 0U || count > SOLAR_OS_STORAGE_REPLACE_MAX) {
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }
    for (size_t i = 0; i < count; i++) {
        const char *member[] = {items[i].staged_path, items[i].active_path, items[i].backup_path};
        for (size_t p = 0; p < 3U; p++) {
            if (p == 0U && member[p] == NULL) continue;
            if (member[p] == NULL || member[p][0] == '\0') {
                errno = EINVAL; return ESP_ERR_INVALID_ARG;
            }
            for (size_t prior = 0; prior <= i; prior++) {
                const char *previous[] = {items[prior].staged_path,
                    items[prior].active_path, items[prior].backup_path};
                const size_t members = prior < i ? 3U : p;
                for (size_t q = 0; q < members; q++) {
                    if (previous[q] && strcmp(member[p], previous[q]) == 0) {
                        errno = EINVAL; return ESP_ERR_INVALID_ARG;
                    }
                }
            }
            if (solar_os_disk_image_path_busy(member[p])) {
                errno = EBUSY; return ESP_ERR_INVALID_STATE;
            }
            struct stat info;
            if (stat(member[p], &info) == 0) {
                if (!S_ISREG(info.st_mode)) { errno = EINVAL; return ESP_ERR_INVALID_ARG; }
            } else if (p == 0U) {
                return errno == ENOENT ? ESP_ERR_NOT_FOUND : ESP_FAIL;
            } else if (errno != ENOENT) return ESP_FAIL;
        }
    }
    /* Two bits per file keep transaction state bounded without a large stack
     * path array or an allocation during recovery. */
    uint32_t backed_up[(SOLAR_OS_STORAGE_REPLACE_MAX + 31U) / 32U] = {0};
    uint32_t published[(SOLAR_OS_STORAGE_REPLACE_MAX + 31U) / 32U] = {0};
    /* A failed rollback can still change the namespace. */
    solar_os_storage_notify_changed();
    for (size_t i = 0; i < count; i++) {
        const solar_os_storage_replacement_t *item = &items[i];
        struct stat info;
        bool active = stat(item->active_path, &info) == 0;
        if (!active && errno != ENOENT) goto rollback;
        bool backup = stat(item->backup_path, &info) == 0;
        if (!backup && errno != ENOENT) goto rollback;
        /* Never discard the only copy left by an interrupted replacement. */
        if (!active && backup) {
            if (rename(item->backup_path, item->active_path) != 0) goto rollback;
            active = true;
            backup = false;
        }
        if (backup && remove(item->backup_path) != 0) goto rollback;
        if (active) {
            if (rename(item->active_path, item->backup_path) != 0) goto rollback;
            backed_up[i / 32U] |= 1U << (i % 32U);
        }
    }
    for (size_t i = 0; i < count; i++) {
        if (!items[i].staged_path) continue;
        if (rename(items[i].staged_path, items[i].active_path) != 0) goto rollback;
        published[i / 32U] |= 1U << (i % 32U);
    }
    for (size_t i = 0; i < count; i++) {
        if ((backed_up[i / 32U] & (1U << (i % 32U))) && remove(items[i].backup_path) != 0)
            ESP_LOGW(TAG, "stale replacement backup remains: %s", items[i].backup_path);
    }
    solar_os_storage_notify_changed();
    return ESP_OK;

rollback:;
    const int replace_errno = errno;
    for (size_t i = count; i > 0U; i--) {
        const size_t index = i - 1U;
        const solar_os_storage_replacement_t *item = &items[index];
        if ((published[index / 32U] & (1U << (index % 32U))) && remove(item->active_path) != 0) {
            ESP_LOGW(TAG, "replacement cleanup failed: %s", item->active_path);
            continue;
        }
        if ((backed_up[index / 32U] & (1U << (index % 32U))) && rename(item->backup_path, item->active_path) != 0)
            ESP_LOGW(TAG, "file replacement rollback failed: %s", item->active_path);
    }
    solar_os_storage_notify_changed();
    errno = replace_errno;
    return ESP_FAIL;
}

esp_err_t solar_os_storage_read_file(const char *path,
                                     void *buffer,
                                     size_t buffer_len,
                                     size_t *read_len)
{
    if (path == NULL || path[0] == '\0' || buffer == NULL || buffer_len == 0) {
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }

    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        return ESP_ERR_NOT_FOUND;
    }

    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return ESP_FAIL;
    }

    const size_t length = fread(buffer, 1, buffer_len, file);
    const bool read_failed = ferror(file) != 0;
    const int read_errno = read_failed ? errno : 0;
    const int close_ret = fclose(file);
    const int close_errno = close_ret != 0 ? errno : 0;
    if (read_failed || close_ret != 0) {
        errno = read_errno != 0 ? read_errno : (close_errno != 0 ? close_errno : EIO);
        return ESP_FAIL;
    }

    if (read_len != NULL) {
        *read_len = length;
    }
    return ESP_OK;
}

esp_err_t solar_os_storage_write_file(const char *path,
                                      const void *data,
                                      size_t data_len,
                                      bool append)
{
    if (path == NULL || path[0] == '\0' || (data == NULL && data_len != 0U)) {
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }
    if (data_len > SOLAR_OS_STORAGE_WRITE_MAX_BYTES) {
        errno = EFBIG;
        return ESP_ERR_INVALID_SIZE;
    }

    struct stat info;
    if (stat(path, &info) == 0) {
        if (!S_ISREG(info.st_mode)) {
            errno = S_ISDIR(info.st_mode) ? EISDIR : EINVAL;
            return ESP_ERR_INVALID_ARG;
        }
    } else if (errno != ENOENT) {
        return storage_errno_to_esp(errno);
    }

    if (solar_os_disk_image_path_busy(path)) { errno = EBUSY; return ESP_ERR_INVALID_STATE; }
    FILE *file = fopen(path, append ? "ab" : "wb");
    if (file == NULL) {
        return storage_errno_to_esp(errno);
    }

    errno = 0;
    esp_err_t result = ESP_OK;
    if (data_len != 0U && fwrite(data, 1, data_len, file) != data_len) {
        result = ESP_FAIL;
    }
    if (result == ESP_OK) {
        result = solar_os_storage_sync_file(file);
    }
    const int write_errno = errno;
    const int close_ret = fclose(file);
    solar_os_storage_notify_changed();
    if (result != ESP_OK) {
        errno = write_errno != 0 ? write_errno : EIO;
    } else if (close_ret != 0) {
        result = ESP_FAIL;
        if (errno == 0) {
            errno = EIO;
        }
    }
    return result;
}

esp_err_t solar_os_storage_copy_file_progress_cancel(
    const char *source_path,
    const char *dest_path,
    solar_os_storage_copy_progress_fn progress,
    solar_os_storage_cancel_fn should_cancel,
    void *user)
{
    if (source_path == NULL || source_path[0] == '\0' || dest_path == NULL || dest_path[0] == '\0') {
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }
    if (strcmp(source_path, dest_path) == 0) {
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }

    if (solar_os_disk_image_path_busy(dest_path)) { errno = EBUSY; return ESP_ERR_INVALID_STATE; }
    FILE *source = fopen(source_path, "rb");
    if (source == NULL) {
        return ESP_FAIL;
    }

    struct stat source_st;
    if (fstat(fileno(source), &source_st) != 0 || source_st.st_size < 0) {
        const int stat_errno = errno;
        fclose(source);
        errno = stat_errno;
        return ESP_FAIL;
    }
    const uint64_t bytes_total = (uint64_t)source_st.st_size;

    struct stat dest_st;
    if (stat(dest_path, &dest_st) == 0 &&
        ((source_st.st_ino != 0 && source_st.st_dev == dest_st.st_dev && source_st.st_ino == dest_st.st_ino) ||
         solar_os_storage_path_overlaps(source_path, dest_path))) {
        fclose(source);
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }

    char *staged, *backup;
    FILE *dest;
    esp_err_t ret = solar_os_storage_stage_file(dest_path, &staged, &backup, &dest);
    if (ret != ESP_OK) {
        const int error = errno;
        fclose(source);
        errno = error;
        return ret;
    }
    uint8_t buffer[SOLAR_OS_STORAGE_COPY_BUFFER_SIZE];
    uint64_t bytes_done = 0U;

    if (progress != NULL) {
        progress(0U, bytes_total, user);
    }

    while (true) {
        if (should_cancel != NULL && should_cancel(user)) {
            errno = ECANCELED;
            ret = ESP_ERR_INVALID_STATE;
            break;
        }
        errno = 0;
        const size_t bytes_read = fread(buffer, 1, sizeof(buffer), source);
        if (bytes_read > 0 && fwrite(buffer, 1, bytes_read, dest) != bytes_read) {
            ret = ESP_FAIL;
            break;
        }
        bytes_done += bytes_read;
        if (bytes_read > 0U && progress != NULL) {
            progress(bytes_done, bytes_total, user);
        }

        if (bytes_read < sizeof(buffer)) {
            if (ferror(source)) {
                ret = ESP_FAIL;
            }
            break;
        }
    }

    const int error = errno;
    if (fclose(source) == 0 || ret != ESP_OK) errno = error;
    else ret = ESP_FAIL;
    return storage_finish_staged_file(dest_path, staged, backup, dest, ret, should_cancel, user);
}

esp_err_t solar_os_storage_copy_file_progress(
    const char *source_path,
    const char *dest_path,
    solar_os_storage_copy_progress_fn progress,
    void *user)
{
    return solar_os_storage_copy_file_progress_cancel(source_path,
                                                      dest_path,
                                                      progress,
                                                      NULL,
                                                      user);
}

esp_err_t solar_os_storage_copy_file(const char *source_path,
                                     const char *dest_path)
{
    return solar_os_storage_copy_file_progress(source_path,
                                               dest_path,
                                               NULL,
                                               NULL);
}
