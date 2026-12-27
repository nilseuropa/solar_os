#include "solar_os_storage_browser.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "solar_os_memory.h"

#define STORAGE_BROWSER_INITIAL_CAPACITY 24U

bool solar_os_storage_browser_media_entry(size_t index, solar_os_m3u_entry_t *entry, void *browser)
{
    solar_os_storage_browser_item_t item;
    if (!entry || !solar_os_storage_browser_item(browser, index, &item)) return false;
    memset(entry, 0, sizeof(*entry));
    entry->duration = -1;
    snprintf(entry->path, sizeof(entry->path), "%s%s", item.is_directory ? "[DIR] " : "", item.name);
    return true;
}

struct solar_os_storage_browser {
    char *path;
    solar_os_storage_browser_item_t *entries;
    size_t count;
    size_t capacity;
    size_t cursor;
    solar_os_storage_browser_filter_t filter;
    void *filter_user;
};

static int browser_name_compare(const char *a, const char *b)
{
    while (*a != '\0' && *b != '\0') {
        const int ca = tolower((unsigned char)*a++);
        const int cb = tolower((unsigned char)*b++);
        if (ca != cb) {
            return ca - cb;
        }
    }
    return (unsigned char)*a - (unsigned char)*b;
}

static int browser_entry_compare(const void *a, const void *b)
{
    const solar_os_storage_browser_item_t *left = a;
    const solar_os_storage_browser_item_t *right = b;
    if (left->is_parent != right->is_parent) {
        return left->is_parent ? -1 : 1;
    }
    if (left->is_directory != right->is_directory) {
        return left->is_directory ? -1 : 1;
    }
    return browser_name_compare(left->name, right->name);
}

static esp_err_t browser_reserve(solar_os_storage_browser_t *browser,
                                 size_t needed)
{
    if (needed <= browser->capacity) {
        return ESP_OK;
    }
    size_t capacity = browser->capacity != 0U ? browser->capacity :
        STORAGE_BROWSER_INITIAL_CAPACITY;
    while (capacity < needed) {
        if (capacity > SIZE_MAX / 2U / sizeof(browser->entries[0])) {
            return ESP_ERR_INVALID_SIZE;
        }
        capacity *= 2U;
    }
    void *entries = solar_os_memory_realloc(
        browser->entries,
        capacity * sizeof(browser->entries[0]),
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
        "storage.browser.entries");
    if (entries == NULL) {
        return ESP_ERR_NO_MEM;
    }
    browser->entries = entries;
    browser->capacity = capacity;
    return ESP_OK;
}

static esp_err_t browser_add(solar_os_storage_browser_t *browser,
                             const char *name,
                             bool directory,
                             bool parent,
                             uint64_t size)
{
    esp_err_t err = browser_reserve(browser, browser->count + 1U);
    if (err != ESP_OK) {
        return err;
    }
    const size_t bytes = strlen(name) + 1U;
    char *copy = solar_os_memory_alloc(bytes, SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "storage.browser.name");
    if (copy == NULL) return ESP_ERR_NO_MEM;
    memcpy(copy, name, bytes);
    browser->entries[browser->count++] = (solar_os_storage_browser_item_t){
        .name = copy, .size = size, .is_directory = directory, .is_parent = parent,
    };
    return ESP_OK;
}

esp_err_t solar_os_storage_browser_create(
    solar_os_storage_browser_filter_t filter,
    void *filter_user,
    solar_os_storage_browser_t **browser_out)
{
    if (browser_out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *browser_out = NULL;
    solar_os_storage_browser_t *browser = solar_os_memory_alloc(
        sizeof(*browser), SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "storage.browser");
    if (browser == NULL) {
        return ESP_ERR_NO_MEM;
    }
    memset(browser, 0, sizeof(*browser));
    browser->filter = filter;
    browser->filter_user = filter_user;
    *browser_out = browser;
    return ESP_OK;
}

static void browser_release_listing(solar_os_storage_browser_t *browser)
{
    for (size_t i = 0; i < browser->count; i++) solar_os_memory_free((void *)browser->entries[i].name);
    solar_os_memory_free(browser->entries);
    solar_os_memory_free(browser->path);
}

void solar_os_storage_browser_destroy(solar_os_storage_browser_t *browser)
{
    if (browser == NULL) return;
    browser_release_listing(browser);
    solar_os_memory_free(browser);
}

esp_err_t solar_os_storage_browser_open_filtered(solar_os_storage_browser_t *browser,
    const char *path, solar_os_storage_browser_filter_t filter, void *user)
{
    if (browser == NULL || path == NULL) return ESP_ERR_INVALID_ARG;
    char *normalized = solar_os_memory_alloc(2U * SOLAR_OS_STORAGE_LONG_PATH_MAX + SOLAR_OS_STORAGE_FILENAME_UTF8_MAX,
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "storage.browser.scan");
    if (normalized == NULL) return ESP_ERR_NO_MEM;
    char *child = normalized + SOLAR_OS_STORAGE_LONG_PATH_MAX;
    char *name = child + SOLAR_OS_STORAGE_LONG_PATH_MAX;
    solar_os_storage_browser_t next = {.filter = browser->filter, .filter_user = browser->filter_user};
    esp_err_t err = solar_os_storage_normalize_path(path, normalized, SOLAR_OS_STORAGE_LONG_PATH_MAX);
    if (err == ESP_OK) {
        const size_t bytes = strlen(normalized) + 1U;
        next.path = solar_os_memory_alloc(bytes, SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "storage.browser.directory");
        if (next.path == NULL) err = ESP_ERR_NO_MEM;
        else memcpy(next.path, normalized, bytes);
    }
    DIR *directory = err == ESP_OK ? opendir(normalized) : NULL;
    if (err == ESP_OK && directory == NULL) err = errno == ENOENT ? ESP_ERR_NOT_FOUND : ESP_FAIL;
    if (err == ESP_OK && strcmp(normalized, "/") != 0) err = browser_add(&next, "..", true, true, 0U);
    int status = 0;
    while (err == ESP_OK &&
           (status = solar_os_storage_read_dir(directory, name, SOLAR_OS_STORAGE_FILENAME_UTF8_MAX, NULL)) > 0) {
        if (name[0] == '.') continue;
        struct stat info;
        if (!solar_os_storage_join_child(child, SOLAR_OS_STORAGE_LONG_PATH_MAX, normalized, name) ||
            stat(child, &info) != 0) continue;
        const bool is_directory = S_ISDIR(info.st_mode);
        if (!is_directory && filter != NULL && !filter(name, user)) continue;
        err = browser_add(&next, name, is_directory, false, (uint64_t)info.st_size);
    }
    if (status < 0 && err == ESP_OK) err = errno == ENAMETOOLONG ? ESP_ERR_INVALID_SIZE : ESP_FAIL;
    if (directory != NULL && closedir(directory) != 0 && err == ESP_OK) err = ESP_FAIL;
    solar_os_memory_free(normalized);
    if (err != ESP_OK) {
        browser_release_listing(&next);
        return err;
    }
    if (next.count > 1U) qsort(next.entries, next.count, sizeof(next.entries[0]), browser_entry_compare);
    browser_release_listing(browser);
    *browser = next;
    return ESP_OK;
}

esp_err_t solar_os_storage_browser_open(solar_os_storage_browser_t *browser, const char *path)
{
    if (!browser) return ESP_ERR_INVALID_ARG;
    return solar_os_storage_browser_open_filtered(browser, path, browser->filter, browser->filter_user);
}

esp_err_t solar_os_storage_browser_refresh(solar_os_storage_browser_t *browser)
{
    return browser != NULL ? solar_os_storage_browser_open(browser, browser->path) :
        ESP_ERR_INVALID_ARG;
}

const char *solar_os_storage_browser_path(const solar_os_storage_browser_t *browser)
{
    return browser != NULL && browser->path != NULL ? browser->path : "";
}

size_t solar_os_storage_browser_count(const solar_os_storage_browser_t *browser)
{
    return browser != NULL ? browser->count : 0U;
}

size_t solar_os_storage_browser_cursor(const solar_os_storage_browser_t *browser)
{
    return browser != NULL ? browser->cursor : 0U;
}

bool solar_os_storage_browser_item(const solar_os_storage_browser_t *browser,
                                    size_t index,
                                    solar_os_storage_browser_item_t *entry)
{
    if (browser == NULL || entry == NULL || index >= browser->count) {
        return false;
    }
    *entry = browser->entries[index];
    return true;
}

void solar_os_storage_browser_move(solar_os_storage_browser_t *browser,
                                   int offset)
{
    if (browser == NULL || browser->count == 0U) {
        return;
    }
    if (offset < 0) {
        const size_t distance = (size_t)(-(offset + 1)) + 1U;
        browser->cursor -= distance < browser->cursor ? distance : browser->cursor;
    } else {
        const size_t remaining = browser->count - browser->cursor - 1U;
        const size_t distance = (size_t)offset;
        browser->cursor += distance < remaining ? distance : remaining;
    }
}

esp_err_t solar_os_storage_browser_activate_filtered(solar_os_storage_browser_t *browser,
    char *selected, size_t selected_len, bool *file_selected,
    solar_os_storage_browser_filter_t filter, void *user)
{
    if (browser == NULL || selected == NULL || selected_len == 0U ||
        file_selected == NULL || browser->cursor >= browser->count) {
        return ESP_ERR_INVALID_ARG;
    }
    *file_selected = false;
    const solar_os_storage_browser_item_t *entry =
        &browser->entries[browser->cursor];
    if (!entry->is_directory) {
        if (!solar_os_storage_join_child(selected, selected_len, browser->path, entry->name)) {
            return ESP_ERR_INVALID_SIZE;
        }
        *file_selected = true;
        return ESP_OK;
    }

    const size_t base_len = strlen(browser->path);
    const char *separator = entry->is_parent ? strrchr(browser->path, '/') : NULL;
    const size_t parent_len = separator != NULL && separator != browser->path
        ? (size_t)(separator - browser->path) : 1U;
    const size_t bytes = entry->is_parent ? parent_len + 1U :
        base_len + (base_len > 1U) + strlen(entry->name) + 1U;
    if (bytes > SOLAR_OS_STORAGE_LONG_PATH_MAX) return ESP_ERR_INVALID_SIZE;
    char *path = solar_os_memory_alloc(bytes, SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "storage.browser.activate");
    if (path == NULL) return ESP_ERR_NO_MEM;
    if (entry->is_parent) {
        memcpy(path, browser->path, parent_len);
        path[parent_len] = '\0';
    } else {
        (void)solar_os_storage_join_child(path, bytes, browser->path, entry->name);
    }
    const esp_err_t err = solar_os_storage_browser_open_filtered(browser, path, filter, user);
    solar_os_memory_free(path);
    return err;
}

esp_err_t solar_os_storage_browser_activate(solar_os_storage_browser_t *browser,
    char *selected, size_t selected_len, bool *file_selected)
{
    if (!browser) return ESP_ERR_INVALID_ARG;
    return solar_os_storage_browser_activate_filtered(
        browser, selected, selected_len, file_selected, browser->filter, browser->filter_user);
}

esp_err_t solar_os_storage_browser_select_directory(
    const solar_os_storage_browser_t *browser,
    char *selected,
    size_t selected_len)
{
    if (browser == NULL || selected == NULL || selected_len == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    return solar_os_storage_normalize_path(browser->path, selected, selected_len);
}
