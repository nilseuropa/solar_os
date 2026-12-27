#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "solar_os_storage.h"
#include "solar_os_native_media_types_abi.h"

typedef esp_err_t (*solar_os_m3u_read_fn)(const solar_os_m3u_entry_t *, void *);

typedef struct {
    const char *path;
    char title[SOLAR_OS_M3U_TITLE_MAX];
    int32_t duration;
} solar_os_m3u_item_t;

typedef esp_err_t (*solar_os_m3u_read_item_fn)(const solar_os_m3u_item_t *, void *);
typedef bool (*solar_os_m3u_get_item_fn)(size_t, solar_os_m3u_item_t *, void *);

esp_err_t solar_os_m3u_read_items(const char *path, solar_os_m3u_read_item_fn accept, void *user);
esp_err_t solar_os_m3u_write_items(const char *path, size_t count, solar_os_m3u_get_item_fn get, void *user);
void solar_os_m3u_display_item(const solar_os_m3u_item_t *item, solar_os_m3u_entry_t *entry);

bool solar_os_m3u_path(const char *path);
/* Local M3U/M3U8 files. Relative entries resolve against the playlist folder.
 * Callbacks may reject unsupported entries. HLS manifests are rejected. */
esp_err_t solar_os_m3u_read(const char *path, solar_os_m3u_read_fn accept, void *user);
esp_err_t solar_os_m3u_write(const char *path, size_t count,
                             solar_os_m3u_get_fn get, void *user);
