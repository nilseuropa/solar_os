#include "solar_os_m3u.h"
#include "solar_os_memory.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static atomic_flag write_busy = ATOMIC_FLAG_INIT;

bool solar_os_m3u_path(const char *path)
{
    const char *ext = path ? strrchr(path, '.') : NULL;
    return ext && (!strcasecmp(ext, ".m3u") || !strcasecmp(ext, ".m3u8"));
}

static bool single_line(const char *text, size_t capacity)
{
    if (!text || strnlen(text, capacity) >= capacity) return false;
    for (; *text; text++) if ((unsigned char)*text < 32U || *text == 127) return false;
    return true;
}

static esp_err_t local_file_uri(char **text)
{
    if (strncmp(*text, "file://", 7U)) return ESP_OK;
    char *source = *text + 7U;
    if (!strncmp(source, "localhost/", 10U)) source += 9U;
    if (*source != '/') return ESP_ERR_NOT_SUPPORTED;
    char *out = *text;
    while (*source) {
        if (*source == '%') {
            if (!source[1] || !source[2] || !isxdigit((unsigned char)source[1]) ||
                !isxdigit((unsigned char)source[2])) return ESP_ERR_INVALID_ARG;
            char hex[3] = {source[1], source[2], 0};
            unsigned long value = strtoul(hex, NULL, 16);
            if (value < 32U || value == 127U) return ESP_ERR_INVALID_ARG;
            *out++ = (char)value;
            source += 3;
        } else *out++ = *source++;
    }
    *out = 0;
    return ESP_OK;
}

esp_err_t solar_os_m3u_read_items(const char *path, solar_os_m3u_read_item_fn accept, void *user)
{
    if (!path || !accept) return ESP_ERR_INVALID_ARG;
    FILE *file = fopen(path, "rb");
    if (!file) return errno == ENOENT ? ESP_ERR_NOT_FOUND : ESP_FAIL;
    char *scratch = solar_os_memory_alloc(3U * SOLAR_OS_STORAGE_LONG_PATH_MAX + 1U,
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "m3u.read");
    if (scratch == NULL) {
        fclose(file);
        return ESP_ERR_NO_MEM;
    }
    const size_t line_capacity = SOLAR_OS_STORAGE_LONG_PATH_MAX + 1U;
    char *line = scratch;
    char *directory = line + line_capacity;
    char *resolved = directory + SOLAR_OS_STORAGE_LONG_PATH_MAX;
    esp_err_t result = solar_os_storage_join_child(directory, SOLAR_OS_STORAGE_LONG_PATH_MAX, "", path) ?
        ESP_OK : ESP_ERR_INVALID_SIZE;
    if (result != ESP_OK) {
        solar_os_memory_free(scratch);
        fclose(file);
        return result;
    }
    char *slash = strrchr(directory, '/');
    if (slash) slash[slash == directory ? 1 : 0] = 0;
    else strcpy(directory, ".");
    solar_os_m3u_item_t entry = {.duration = -1};
    esp_err_t err = ESP_OK;
    bool first = true;
    size_t bytes = 0;
    for (;;) {
        size_t len = 0;
        int ch;
        while ((ch = fgetc(file)) != EOF && ch != '\n') {
            if (!ch) { err = ESP_ERR_INVALID_ARG; break; }
            if (++bytes > SOLAR_OS_STORAGE_READ_MAX_BYTES || len == line_capacity - 1U) {
                err = ESP_ERR_INVALID_SIZE; break;
            }
            line[len++] = (char)ch;
        }
        if (err != ESP_OK || (ch == EOF && !len)) break;
        if (ch == '\n' && ++bytes > SOLAR_OS_STORAGE_READ_MAX_BYTES) { err = ESP_ERR_INVALID_SIZE; break; }
        line[len] = 0;
        char *text = line;
        if (first && len >= 3U && !memcmp(text, "\xef\xbb\xbf", 3U)) text += 3;
        first = false;
        while (isspace((unsigned char)*text)) text++;
        char *end = text + strlen(text);
        while (end > text && isspace((unsigned char)end[-1])) *--end = 0;
        if (!*text) continue;
        if (!strncmp(text, "#EXT-X-", 7U)) { err = ESP_ERR_NOT_SUPPORTED; break; }
        if (!strncmp(text, "#EXTINF:", 8U)) {
            char *comma = strchr(text + 8U, ',');
            char *duration_end;
            errno = 0;
            double duration = strtod(text + 8U, &duration_end);
            if (!comma || duration_end != comma || errno ||
                !((duration == -1.0 || duration >= 0.0) && duration <= INT32_MAX)) {
                err = ESP_ERR_INVALID_ARG; break;
            }
            entry.duration = (int32_t)duration;
            /* Titles are display metadata; paths are never truncated. */
            const char *title = comma + 1U;
            size_t title_len = strnlen(title, sizeof(entry.title) - 1U);
            while (title_len && ((unsigned char)title[title_len] & 0xc0U) == 0x80U) title_len--;
            memcpy(entry.title, title, title_len);
            entry.title[title_len] = 0;
            continue;
        }
        if (*text == '#') continue;
        err = local_file_uri(&text);
        if (err != ESP_OK) break;
        if (!single_line(text, SOLAR_OS_STORAGE_LONG_PATH_MAX)) { err = ESP_ERR_INVALID_SIZE; break; }
        if (strstr(text, "://")) {
            entry.path = text;
        } else {
            err = solar_os_storage_resolve_path_at(directory, text, resolved, SOLAR_OS_STORAGE_LONG_PATH_MAX);
            if (err != ESP_OK) break;
            entry.path = resolved;
        }
        if (!single_line(entry.title, sizeof(entry.title))) { err = ESP_ERR_INVALID_ARG; break; }
        err = accept(&entry, user);
        if (err != ESP_OK) break;
        memset(&entry, 0, sizeof(entry));
        entry.duration = -1;
    }
    if (ferror(file)) err = ESP_FAIL;
    if (fclose(file) != 0 && err == ESP_OK) err = ESP_FAIL;
    solar_os_memory_free(scratch);
    return err;
}

typedef struct {
    solar_os_m3u_read_fn accept;
    void *user;
} legacy_read_t;

static esp_err_t legacy_read_item(const solar_os_m3u_item_t *item, void *user)
{
    legacy_read_t *reader = user;
    if (strlen(item->path) >= SOLAR_OS_M3U_PATH_MAX) return ESP_ERR_INVALID_SIZE;
    solar_os_m3u_entry_t entry;
    solar_os_m3u_display_item(item, &entry);
    return reader->accept(&entry, reader->user);
}

esp_err_t solar_os_m3u_read(const char *path, solar_os_m3u_read_fn accept, void *user)
{
    if (!accept) return ESP_ERR_INVALID_ARG;
    legacy_read_t reader = {accept, user};
    return solar_os_m3u_read_items(path, legacy_read_item, &reader);
}

void solar_os_m3u_display_item(const solar_os_m3u_item_t *item, solar_os_m3u_entry_t *entry)
{
    *entry = (solar_os_m3u_entry_t){.duration = item->duration};
    memcpy(entry->title, item->title, sizeof(entry->title));
    const char *label = item->path;
    if (strlen(label) >= sizeof(entry->path)) {
        const char *leaf = strrchr(label, '/');
        if (leaf != NULL && leaf[1] != '\0') label = leaf + 1U;
    }
    size_t bytes = strnlen(label, sizeof(entry->path) - 1U);
    while (bytes > 0 && ((unsigned char)label[bytes] & 0xC0U) == 0x80U) bytes--;
    memcpy(entry->path, label, bytes);
}

static esp_err_t write_playlist(const char *path, size_t count,
                                solar_os_m3u_get_item_fn get, void *user)
{
    char *temporary = NULL;
    char *backup = NULL;
    FILE *file = NULL;
    const esp_err_t stage = solar_os_storage_stage_file(path, &temporary, &backup, &file);
    if (stage != ESP_OK) return stage;
    esp_err_t err = fputs("#EXTM3U\n", file) < 0 ? ESP_FAIL : ESP_OK;
    for (size_t i = 0; err == ESP_OK && i < count; i++) {
        solar_os_m3u_item_t entry = {.duration = -1};
        if (!get(i, &entry, user) || !entry.path || !single_line(entry.path, SOLAR_OS_STORAGE_LONG_PATH_MAX) ||
            !entry.path[0] || entry.path[0] == '#' ||
            !single_line(entry.title, sizeof(entry.title)) || entry.duration < -1) {
            err = ESP_ERR_INVALID_ARG; break;
        }
        if (fprintf(file, "#EXTINF:%ld,%s\n%s\n", (long)entry.duration,
                    entry.title, entry.path) < 0) err = ESP_FAIL;
    }
    if (err == ESP_OK) err = solar_os_storage_sync_file(file);
    if (fclose(file) != 0 && err == ESP_OK) err = ESP_FAIL;
    if (err == ESP_OK) err = solar_os_storage_check_destination(path);
    if (err == ESP_OK) err = solar_os_storage_replace_file(temporary, path, backup);
    if (err != ESP_OK) (void)solar_os_storage_remove(temporary);
    solar_os_memory_free(temporary);
    solar_os_memory_free(backup);
    return err;
}

esp_err_t solar_os_m3u_write_items(const char *path, size_t count,
                                   solar_os_m3u_get_item_fn get, void *user)
{
    if (!path || !get) return ESP_ERR_INVALID_ARG;
    /* A second writer could truncate or remove the first writer's staging
     * file. A try-lock also lets a nested call from get() fail immediately. */
    if (atomic_flag_test_and_set(&write_busy)) return ESP_ERR_INVALID_STATE;
    const esp_err_t err = write_playlist(path, count, get, user);
    atomic_flag_clear(&write_busy);
    return err;
}


typedef struct {
    solar_os_m3u_get_fn get;
    void *user;
    solar_os_m3u_entry_t entry;
} legacy_write_t;

static bool legacy_get_item(size_t index, solar_os_m3u_item_t *item, void *user)
{
    legacy_write_t *writer = user;
    writer->entry = (solar_os_m3u_entry_t){.duration = -1};
    if (!writer->get(index, &writer->entry, writer->user) ||
        !memchr(writer->entry.path, '\0', sizeof(writer->entry.path))) return false;
    item->path = writer->entry.path;
    memcpy(item->title, writer->entry.title, sizeof(item->title));
    item->duration = writer->entry.duration;
    return true;
}

esp_err_t solar_os_m3u_write(const char *path, size_t count, solar_os_m3u_get_fn get, void *user)
{
    if (!get) return ESP_ERR_INVALID_ARG;
    legacy_write_t writer = {.get = get, .user = user};
    return solar_os_m3u_write_items(path, count, legacy_get_item, &writer);
}
