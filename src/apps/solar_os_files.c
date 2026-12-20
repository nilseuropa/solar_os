#include "solar_os_files.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "solar_os_app_file_types.h"
#include "solar_os_app_registry.h"
#include "solar_os_file_search.h"
#include "solar_os_file_shortcuts.h"
#include "solar_os_keys.h"
#include "solar_os_log.h"
#include "solar_os_memory.h"
#include "solar_os_queue.h"
#include "solar_os_shell.h"
#include "solar_os_shell_launch.h"
#include "solar_os_storage.h"
#include "solar_os_task.h"
#include "solar_os_terminal.h"
#include "solar_os_text_search.h"
#include "solar_os_tui.h"
#include "solar_os_tui_widgets.h"
#include "solar_os_zip.h"

#define FILES_PROGRESS_NAME_MAX 96
#define FILES_PATH_MAX SOLAR_OS_STORAGE_LONG_PATH_MAX
#define FILES_MESSAGE_MAX 96
#define FILES_INPUT_MAX SOLAR_OS_STORAGE_FILENAME_UTF8_MAX
#define FILES_INITIAL_CAPACITY 32U
#define FILES_PANEL_MIN_WIDTH 18U
#define FILES_ZIP_TASK_STACK 24576
#define FILES_ZIP_TASK_PRIORITY 4
SOLAR_OS_TASK_REQUIRE_FOREGROUND_STACK(FILES_ZIP_TASK_STACK);
#define FILES_ZIP_WAIT_POLL_MS 20U
#define FILES_WORKER_EVENT_QUEUE_LEN 1U

static const char *TAG = "solar_os_files";

typedef struct {
    char *name;
    uint64_t size;
    bool is_dir;
    bool parent;
    bool selected;
} files_entry_t;

typedef struct {
    char path[FILES_PATH_MAX];
    files_entry_t *entries;
    size_t count;
    size_t omitted;
    size_t capacity;
    size_t cursor;
    size_t top;
    bool loaded;
    esp_err_t last_error;
} files_pane_t;

typedef enum {
    FILES_INPUT_NONE,
    FILES_INPUT_MKDIR,
    FILES_INPUT_DELETE_CONFIRM,
    FILES_INPUT_ZIP,
    FILES_INPUT_SEARCH,
} files_input_mode_t;

typedef enum {
    FILES_TRANSACTION_NONE,
    FILES_TRANSACTION_COPY,
    FILES_TRANSACTION_MOVE,
    FILES_TRANSACTION_DELETE,
} files_transaction_kind_t;

typedef struct {
    files_transaction_kind_t kind;
    uint64_t done;
    uint64_t total;
    char item[FILES_PROGRESS_NAME_MAX];
    bool active;
    bool total_known;
    bool cancelling;
} files_transaction_t;

typedef struct {
    const char **sources;
    size_t count;
    size_t capacity;
} files_source_list_t;

typedef struct {
    uint64_t done;
    uint64_t total;
    bool total_known;
    char item[FILES_PROGRESS_NAME_MAX];
} files_worker_event_t;

typedef struct {
    QueueHandle_t events;
    TaskHandle_t task;
    files_source_list_t sources;
    files_transaction_kind_t kind;
    char destination[FILES_PATH_MAX];
    volatile bool cancel_requested;
    volatile bool task_done;
    bool running;
    bool success;
    bool cancelled;
    size_t completed;
    uint64_t done;
    uint64_t total;
    int error_no;
    char error_path[FILES_PATH_MAX];
} files_worker_t;

typedef struct {
    const char *archive;
    const char **sources;
    size_t source_count;
    volatile bool done;
    esp_err_t result;
} files_zip_request_t;

typedef struct {
    solar_os_tui_t tui;
    files_pane_t panes[2];
    uint8_t active;
    bool launcher_mode;
    bool show_hidden;
    files_input_mode_t input_mode;
    char input[FILES_INPUT_MAX];
    solar_os_tui_input_state_t input_state;
    solar_os_text_search_state_t search[2];
    bool alt_prefix_pending;
    char message[FILES_MESSAGE_MAX];
    files_transaction_t transaction;
    files_worker_t worker;
} files_state_t;

static void *files_state;
#define files (*(files_state_t *)files_state)

static void files_set_message(const char *message);
static void files_render(solar_os_context_t *ctx);

static void *files_realloc(void *ptr, size_t size)
{
    return solar_os_memory_realloc(ptr,
                                   size,
                                   SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
                                   "files.entries");
}

static void files_free(void *ptr)
{
    solar_os_memory_free(ptr);
}

static files_pane_t *files_active_pane(void)
{
    return &files.panes[files.active & 1U];
}

static files_pane_t *files_other_pane(void)
{
    return &files.panes[(files.active ^ 1U) & 1U];
}

static bool files_mount_entry_name(const char *mount_point, const char **name)
{
    if (mount_point == NULL || mount_point[0] != '/' || name == NULL) {
        return false;
    }
    if (strcmp(mount_point, "/") == 0) {
        return false;
    }

    const char *entry = mount_point + 1;
    if (entry[0] == '\0') {
        return false;
    }
    *name = entry;
    return true;
}

static const char *files_basename(const char *path)
{
    if (path == NULL || path[0] == '\0') {
        return "";
    }

    const char *end = path + strlen(path);
    while (end > path + 1 && end[-1] == '/') {
        end--;
    }
    const char *base = end;
    while (base > path && base[-1] != '/') {
        base--;
    }
    return base;
}

static bool files_is_hidden_name(const char *name)
{
    return name != NULL && name[0] == '.' && strcmp(name, ".") != 0 && strcmp(name, "..") != 0;
}

static bool files_join_path(char *out, size_t out_len, const char *dir, const char *name)
{
    if (out == NULL || out_len == 0 || dir == NULL || name == NULL) {
        return false;
    }

    const size_t dir_len = strlen(dir);
    const int written = dir_len > 0 && dir[dir_len - 1] == '/' ?
        snprintf(out, out_len, "%s%s", dir, name) :
        snprintf(out, out_len, "%s/%s", dir, name);
    return written >= 0 && (size_t)written < out_len;
}

static bool files_parent_path(const char *path, char *out, size_t out_len)
{
    char mount[SOLAR_OS_STORAGE_MOUNT_POINT_MAX];
    if (path == NULL || out == NULL || out_len == 0) {
        return false;
    }
    if (strcmp(path, "/") == 0) {
        strlcpy(out, "/", out_len);
        return true;
    }
    if (solar_os_storage_path_mount_point(path, mount, sizeof(mount)) != ESP_OK) {
        strlcpy(mount, solar_os_storage_mount_point(), sizeof(mount));
    }

    size_t mount_len = strlen(mount);
    while (mount_len > 1 && mount[mount_len - 1] == '/') {
        mount_len--;
    }

    size_t len = strlen(path);
    while (len > mount_len && path[len - 1] == '/') {
        len--;
    }
    if (len <= mount_len) {
        if (!solar_os_storage_root_is_mounted() && strcmp(mount, "/") != 0) {
            strlcpy(out, "/", out_len);
        } else {
            strlcpy(out, mount, out_len);
        }
        return true;
    }

    while (len > mount_len && path[len - 1] != '/') {
        len--;
    }
    if (len > mount_len && path[len - 1] == '/') {
        len--;
    }
    if (len < mount_len) {
        len = mount_len;
    }
    if (len + 1 > out_len) {
        return false;
    }
    memcpy(out, path, len);
    out[len] = '\0';
    return true;
}

static void files_format_size(uint64_t size, char *out, size_t out_len)
{
    static const char units[] = {'B', 'K', 'M', 'G'};
    uint64_t scaled_x10 = size * 10U;
    size_t unit = 0;

    if (out == NULL || out_len == 0) {
        return;
    }

    while (scaled_x10 >= 10240U && unit + 1 < sizeof(units)) {
        scaled_x10 = (scaled_x10 + 512U) / 1024U;
        unit++;
    }

    if (unit == 0) {
        snprintf(out, out_len, "%lluB", (unsigned long long)(scaled_x10 / 10U));
    } else if (scaled_x10 < 100U) {
        snprintf(out,
                 out_len,
                 "%llu.%llu%c",
                 (unsigned long long)(scaled_x10 / 10U),
                 (unsigned long long)(scaled_x10 % 10U),
                 units[unit]);
    } else {
        snprintf(out,
                 out_len,
                 "%llu%c",
                 (unsigned long long)((scaled_x10 + 5U) / 10U),
                 units[unit]);
    }
}

static int files_name_cmp(const char *a, const char *b)
{
    while (*a != '\0' && *b != '\0') {
        const int ca = tolower((unsigned char)*a);
        const int cb = tolower((unsigned char)*b);
        if (ca != cb) {
            return ca - cb;
        }
        a++;
        b++;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

static int files_entry_cmp(const void *a, const void *b)
{
    const files_entry_t *ea = (const files_entry_t *)a;
    const files_entry_t *eb = (const files_entry_t *)b;

    if (ea->parent != eb->parent) {
        return ea->parent ? -1 : 1;
    }
    if (ea->is_dir != eb->is_dir) {
        return ea->is_dir ? -1 : 1;
    }
    return files_name_cmp(ea->name, eb->name);
}

static void files_pane_free_entries(files_pane_t *pane)
{
    for (size_t i = 0; i < pane->count; i++) files_free(pane->entries[i].name);
    files_free(pane->entries);
}

static void files_pane_clear(files_pane_t *pane)
{
    if (pane == NULL) {
        return;
    }
    files_pane_free_entries(pane);
    memset(pane, 0, sizeof(*pane));
}

static esp_err_t files_pane_reserve(files_pane_t *pane, size_t needed)
{
    if (needed <= pane->capacity) {
        return ESP_OK;
    }

    size_t next_capacity = pane->capacity > 0 ? pane->capacity : FILES_INITIAL_CAPACITY;
    while (next_capacity < needed) {
        next_capacity *= 2U;
    }

    files_entry_t *next = files_realloc(pane->entries, next_capacity * sizeof(next[0]));
    if (next == NULL) {
        return ESP_ERR_NO_MEM;
    }
    pane->entries = next;
    pane->capacity = next_capacity;
    return ESP_OK;
}

static esp_err_t files_pane_add(files_pane_t *pane,
                                const char *name,
                                bool is_dir,
                                bool parent,
                                uint64_t size)
{
    const size_t bytes = strlen(name) + 1U;
    esp_err_t err = files_pane_reserve(pane, pane->count + 1U);
    if (err != ESP_OK) return err;

    char *copy = files_realloc(NULL, bytes);
    if (!copy) return ESP_ERR_NO_MEM;
    memcpy(copy, name, bytes);
    files_entry_t *entry = &pane->entries[pane->count++];
    memset(entry, 0, sizeof(*entry));
    entry->name = copy;
    entry->is_dir = is_dir;
    entry->parent = parent;
    entry->size = size;
    return ESP_OK;
}

static bool files_pane_has_name(const files_pane_t *pane, const char *name)
{
    if (pane == NULL || name == NULL) {
        return false;
    }

    for (size_t i = 0; i < pane->count; i++) {
        if (strcmp(pane->entries[i].name, name) == 0) {
            return true;
        }
    }
    return false;
}

static esp_err_t files_pane_add_mount(files_pane_t *pane, const char *mount_point)
{
    const char *name = NULL;
    if (!files_mount_entry_name(mount_point, &name) ||
        files_pane_has_name(pane, name)) {
        return ESP_OK;
    }
    return files_pane_add(pane, name, true, false, 0);
}

static void files_pane_reset_entries(files_pane_t *pane, const char *path)
{
    files_pane_free_entries(pane);
    pane->entries = NULL;
    pane->count = 0;
    pane->omitted = 0;
    pane->capacity = 0;
    pane->cursor = 0;
    pane->top = 0;
    strlcpy(pane->path, path, sizeof(pane->path));
}

static bool files_path_is_root(const char *path)
{
    char parent[FILES_PATH_MAX];
    if (!files_parent_path(path, parent, sizeof(parent))) {
        return true;
    }
    return strcmp(parent, path) == 0;
}

static size_t files_trimmed_path_len(const char *path)
{
    size_t len = path != NULL ? strlen(path) : 0;
    while (len > 1 && path[len - 1] == '/') {
        len--;
    }
    return len;
}

static bool files_paths_equal(const char *a, const char *b)
{
    const size_t a_len = files_trimmed_path_len(a);
    const size_t b_len = files_trimmed_path_len(b);
    return a != NULL && b != NULL && a_len == b_len && strncmp(a, b, a_len) == 0;
}

static bool files_virtual_root_path(const char *path)
{
    return path != NULL && files_paths_equal(path, "/") && !solar_os_storage_root_is_mounted();
}

static esp_err_t files_pane_load_virtual_root(files_pane_t *pane)
{
    files_pane_reset_entries(pane, "/");

    esp_err_t err = ESP_OK;
    const size_t mount_count = solar_os_storage_mount_count();
    for (size_t i = 0; i < mount_count; i++) {
        solar_os_storage_mount_info_t mount;
        if (!solar_os_storage_get_mount(i, &mount)) {
            continue;
        }

        err = files_pane_add_mount(pane, mount.mount_point);
        if (err != ESP_OK) {
            return err;
        }
    }

    if (pane->count > 1U) {
        qsort(pane->entries, pane->count, sizeof(pane->entries[0]), files_entry_cmp);
    }
    pane->loaded = true;
    pane->last_error = ESP_OK;
    return ESP_OK;
}

static bool files_path_inside(const char *parent, const char *child)
{
    if (parent == NULL || child == NULL) {
        return false;
    }
    const size_t parent_len = files_trimmed_path_len(parent);
    return strncmp(parent, child, parent_len) == 0 &&
        (child[parent_len] == '/' || child[parent_len] == '\0');
}

typedef struct {
    char normalized[FILES_PATH_MAX];
    char child[FILES_PATH_MAX];
    char name[SOLAR_OS_STORAGE_FILENAME_UTF8_MAX];
} files_directory_buffer_t;

static esp_err_t files_pane_scan(files_pane_t *pane, DIR *dir, files_directory_buffer_t *buffer)
{
    files_pane_reset_entries(pane, buffer->normalized);
    if (!files_path_is_root(buffer->normalized)) {
        const esp_err_t err = files_pane_add(pane, "..", true, true, 0);
        if (err != ESP_OK) return err;
    }

    int read_status;
    while ((read_status = solar_os_storage_read_dir(dir, buffer->name, sizeof(buffer->name), NULL)) > 0) {
        const char *name = buffer->name;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
        if (!files.show_hidden && files_is_hidden_name(name)) continue;

        if (!files_join_path(buffer->child, sizeof(buffer->child), buffer->normalized, name)) {
            pane->omitted++;
            continue;
        }

        struct stat st;
        const bool stat_ok = stat(buffer->child, &st) == 0;
        const bool is_dir = stat_ok && S_ISDIR(st.st_mode);
        const uint64_t size = stat_ok && !is_dir ? (uint64_t)st.st_size : 0;
        const esp_err_t err = files_pane_add(pane, name, is_dir, false, size);
        if (err != ESP_OK) return err;
    }
    if (read_status < 0) return errno == ENAMETOOLONG ? ESP_ERR_INVALID_SIZE : ESP_FAIL;

    if (pane->count > 1U)
        qsort(pane->entries, pane->count, sizeof(pane->entries[0]), files_entry_cmp);
    pane->loaded = true;
    pane->last_error = ESP_OK;
    return ESP_OK;
}

static esp_err_t files_pane_load(files_pane_t *pane, const char *path)
{
    if (!pane || !path || !*path) return ESP_ERR_INVALID_ARG;
    if (files_virtual_root_path(path)) return files_pane_load_virtual_root(pane);

    files_directory_buffer_t *buffer = files_realloc(NULL, sizeof(*buffer));
    if (!buffer) return ESP_ERR_NO_MEM;
    esp_err_t err = solar_os_storage_normalize_path(path, buffer->normalized, sizeof(buffer->normalized));
    if (err == ESP_OK) {
        DIR *dir = opendir(buffer->normalized);
        if (!dir) {
            pane->loaded = false;
            pane->last_error = err = ESP_FAIL;
        } else {
            err = files_pane_scan(pane, dir, buffer);
            closedir(dir);
            if (err != ESP_OK) files_pane_clear(pane);
        }
    }
    files_free(buffer);
    return err;
}

static void files_set_message(const char *message)
{
    strlcpy(files.message, message != NULL ? message : "", sizeof(files.message));
}

static void files_set_error(const char *operation, const char *path)
{
    char message[FILES_MESSAGE_MAX];
    snprintf(message,
             sizeof(message),
             "%s: %s",
             operation != NULL ? operation : "error",
             strerror(errno));
    if (path != NULL && path[0] != '\0') {
        const size_t used = strlen(message);
        if (used + 2 < sizeof(message)) {
            snprintf(message + used, sizeof(message) - used, ": %s", files_basename(path));
        }
    }
    files_set_message(message);
}

static files_entry_t *files_selected_entry(files_pane_t *pane)
{
    if (pane == NULL || pane->count == 0 || pane->cursor >= pane->count) {
        return NULL;
    }
    return &pane->entries[pane->cursor];
}

static bool files_selected_path(files_pane_t *pane, char *out, size_t out_len)
{
    files_entry_t *entry = files_selected_entry(pane);
    if (entry == NULL) {
        return false;
    }
    if (entry->parent) {
        return files_parent_path(pane->path, out, out_len);
    }
    return files_join_path(out, out_len, pane->path, entry->name);
}

static bool files_entry_path(files_pane_t *pane,
                             const files_entry_t *entry,
                             char *out,
                             size_t out_len)
{
    if (pane == NULL || entry == NULL || entry->parent) {
        return false;
    }
    return files_join_path(out, out_len, pane->path, entry->name);
}

static size_t files_selection_count(const files_pane_t *pane)
{
    if (pane == NULL) {
        return 0;
    }

    size_t count = 0;
    for (size_t i = 0; i < pane->count; i++) {
        const files_entry_t *entry = &pane->entries[i];
        if (entry->selected && !entry->parent) {
            count++;
        }
    }
    return count;
}

static files_entry_t *files_first_selected_entry(files_pane_t *pane)
{
    if (pane == NULL) {
        return NULL;
    }

    for (size_t i = 0; i < pane->count; i++) {
        files_entry_t *entry = &pane->entries[i];
        if (entry->selected && !entry->parent) {
            return entry;
        }
    }
    return NULL;
}

static void files_advance_to_next_selectable(files_pane_t *pane)
{
    if (pane == NULL || pane->count == 0) {
        return;
    }

    for (size_t i = pane->cursor + 1U; i < pane->count; i++) {
        if (!pane->entries[i].parent) {
            pane->cursor = i;
            return;
        }
    }
}

static void files_toggle_selection(files_pane_t *pane)
{
    files_entry_t *entry = files_selected_entry(pane);
    if (files_virtual_root_path(pane != NULL ? pane->path : NULL)) {
        files_set_message("select: open a mount first");
        return;
    }
    if (entry == NULL || entry->parent) {
        files_set_message("select: no file selected");
        return;
    }

    entry->selected = !entry->selected;
    const size_t count = files_selection_count(pane);
    char message[FILES_MESSAGE_MAX];
    snprintf(message, sizeof(message), "%u selected", (unsigned)count);
    files_set_message(message);
    files_advance_to_next_selectable(pane);
}

static const char *files_transaction_name(files_transaction_kind_t kind)
{
    switch (kind) {
    case FILES_TRANSACTION_COPY:
        return "copy";
    case FILES_TRANSACTION_MOVE:
        return "move";
    case FILES_TRANSACTION_DELETE:
        return "delete";
    case FILES_TRANSACTION_NONE:
    default:
        return "files";
    }
}

static const char *files_transaction_title(files_transaction_kind_t kind)
{
    switch (kind) {
    case FILES_TRANSACTION_COPY:
        return "Copying";
    case FILES_TRANSACTION_MOVE:
        return "Moving";
    case FILES_TRANSACTION_DELETE:
        return "Deleting";
    case FILES_TRANSACTION_NONE:
    default:
        return "File transaction";
    }
}

static void files_transaction_set_item(const char *path)
{
    const char *item = files_basename(path);
    strlcpy(files.transaction.item,
            item[0] != '\0' ? item : path != NULL ? path : "",
            sizeof(files.transaction.item));
}

static void files_transaction_begin(files_transaction_kind_t kind,
                                    const char *item)
{
    memset(&files.transaction, 0, sizeof(files.transaction));
    files.transaction.kind = kind;
    files.transaction.active = true;
    files_transaction_set_item(item);
    files_render(NULL);
}

static void files_transaction_end(void)
{
    memset(&files.transaction, 0, sizeof(files.transaction));
}

static void files_draw_transaction(size_t rows, size_t cols)
{
    if (!files.transaction.active || rows < 4U || cols < 12U) {
        return;
    }
    const size_t height = solar_os_tui_screen_content_rows(&files.tui, 1U, 2U);
    const solar_os_tui_rect_t bounds = {
        .row = rows > 2U ? 1U : 0U,
        .col = 0U,
        .height = rows > 2U ? height : rows,
        .width = cols,
    };
    solar_os_tui_rect_t popup = {0};
    char text[FILES_PROGRESS_NAME_MAX + 32U];
    snprintf(text,
             sizeof(text),
             "%s %s\nEsc cancel",
             files.transaction.cancelling ? "Cancelling" :
             files.transaction.total_known ? "Processing" : "Preparing",
             files.transaction.item);
    if (solar_os_tui_text_popup(&files.tui,
                                &bounds,
                                files_transaction_title(files.transaction.kind),
                                text,
                                &popup) != ESP_OK ||
        popup.height <= 2U || popup.width <= 4U) {
        return;
    }
    (void)solar_os_tui_progress_bar(&files.tui,
                                    popup.row + popup.height - 2U,
                                    popup.col + 2U,
                                    popup.width - 4U,
                                    files_transaction_name(files.transaction.kind),
                                    files.transaction.done,
                                    files.transaction.total,
                                    files.transaction.total_known);
}

static void files_draw_entry(files_pane_t *pane,
                             size_t pane_index,
                             size_t row,
                             size_t col,
                             size_t width,
                             size_t index,
                             bool with_size)
{
    const bool active = pane_index == files.active;
    files_entry_t *entry = index < pane->count ? &pane->entries[index] : NULL;
    const bool current = entry != NULL && active && index == pane->cursor;
    const bool marked = entry != NULL && entry->selected && !entry->parent;
    const uint8_t base_attr = current ? SOLAR_OS_TUI_ATTR_INVERSE : SOLAR_OS_TUI_ATTR_NORMAL;

    solar_os_tui_fill(&files.tui, row, col, 1, width, ' ', base_attr);
    if (entry == NULL || width < 4) {
        return;
    }

    char size_text[12] = "";
    if (entry->is_dir) {
        strlcpy(size_text, entry->parent ? "" : "<DIR>", sizeof(size_text));
    } else {
        files_format_size(entry->size, size_text, sizeof(size_text));
    }

    const size_t size_width = with_size && width >= 18 ? 8U : 0U;
    const size_t mark_width = width >= 8 ? 2U : 0U;
    const size_t content_col = col + mark_width;
    const size_t content_width = width - mark_width;
    const size_t name_width = size_width > 0 && content_width > size_width + 1U ?
        content_width - size_width - 1U : content_width;
    uint8_t name_attr = base_attr;
    if (entry->is_dir || marked) {
        name_attr |= SOLAR_OS_TUI_ATTR_BOLD;
    }
    if (mark_width > 0) {
        solar_os_tui_putch(&files.tui,
                           row,
                           col,
                           marked ? '*' : ' ',
                           marked ? (base_attr | SOLAR_OS_TUI_ATTR_BOLD) : base_attr);
    }
    solar_os_tui_write_cell(&files.tui, row, content_col, name_width, entry->name, name_attr);
    if (entry->is_dir) {
        const size_t length = strlen(entry->name);
        const size_t columns = solar_os_tui_text_columns(&files.tui, entry->name, 0, length);
        if (columns < name_width)
            solar_os_tui_putch(&files.tui, row, content_col + columns, '/', name_attr);
    }
    if (size_width > 0) {
        solar_os_tui_write_cell(&files.tui, row, col + width - size_width, size_width, size_text, base_attr);
    }
}

static void files_draw_list(files_pane_t *pane,
                            size_t pane_index,
                            size_t row,
                            size_t col,
                            size_t height,
                            size_t width,
                            bool with_size)
{
    if (height == 0U) {
        return;
    }
    if (pane->cursor < pane->top) {
        pane->top = pane->cursor;
    } else if (pane->cursor >= pane->top + height) {
        pane->top = pane->cursor - height + 1U;
    }
    for (size_t i = 0; i < height; i++) {
        const size_t index = pane->top + i;
        files_draw_entry(pane, pane_index, row + i, col, width, index, with_size);
    }
}

static void files_draw_omitted(const files_pane_t *pane, size_t row, size_t col, size_t width)
{
    if (pane->omitted == 0) {
        return;
    }
    char warning[40];
    const unsigned count = (unsigned)pane->omitted;
    snprintf(warning, sizeof(warning), " %u omitted: name/path too long", count);
    if (strlen(warning) + 8U > width) {
        snprintf(warning, sizeof(warning), " %u omitted", count);
    }
    if (strlen(warning) + 4U > width) {
        snprintf(warning, sizeof(warning), "!%u", count);
    }
    const size_t len = strlen(warning);
    if (len <= width) {
        solar_os_tui_write_cell(&files.tui, row, col + width - len, len, warning,
                                SOLAR_OS_TUI_ATTR_BOLD);
    }
}

static void files_draw_pane(files_pane_t *pane,
                            size_t pane_index,
                            size_t row,
                            size_t col,
                            size_t height,
                            size_t width)
{
    if (height < 3 || width < FILES_PANEL_MIN_WIDTH) {
        return;
    }

    const bool active = pane_index == files.active;
    const uint8_t title_attr = active ? SOLAR_OS_TUI_ATTR_INVERSE | SOLAR_OS_TUI_ATTR_BOLD
                                      : SOLAR_OS_TUI_ATTR_BOLD;
    solar_os_tui_box(&files.tui, row, col, height, width, SOLAR_OS_TUI_ATTR_NORMAL);
    solar_os_tui_fill(&files.tui, row, col + 1, 1, width - 2U, ' ', title_attr);
    solar_os_tui_write_cell(&files.tui, row, col + 2, width - 4U, pane->path, title_attr);
    files_draw_omitted(pane, row, col + 2U, width - 4U);
    files_draw_list(pane, pane_index, row + 1U, col + 1U, height - 2U, width - 2U, true);
}

static void files_draw_bottom(size_t rows, size_t cols, bool compact)
{
    static const char help[] =
        "F3 View F4 Edit F5 Copy F6 Move F7 mKdir F8 Delete F9 Zip Alt+S Search";
    static const struct {
        const char *label;
        size_t offset;
    } mnemonics[] = {
        {"View", 0U},
        {"Edit", 0U},
        {"Copy", 0U},
        {"Move", 0U},
        {"mKdir", 1U},
        {"Delete", 0U},
        {"Zip", 0U},
        {"Search", 0U},
    };
    const bool input_active = files.input_mode != FILES_INPUT_NONE;
    if (!compact && solar_os_tui_screen_fullscreen(&files.tui) && !input_active) {
        solar_os_tui_draw_footer(&files.tui, files.message, NULL);
        return;
    }
    const size_t bottom_rows = compact || solar_os_tui_screen_fullscreen(&files.tui) ? 1U : 2U;
    const size_t msg_row = rows >= bottom_rows ? rows - bottom_rows : 0U;
    solar_os_tui_fill(&files.tui, msg_row, 0, 1, cols, ' ', SOLAR_OS_TUI_ATTR_NORMAL);
    if (files.input_mode == FILES_INPUT_MKDIR ||
        files.input_mode == FILES_INPUT_ZIP ||
        files.input_mode == FILES_INPUT_SEARCH) {
        const char *label = files.input_mode == FILES_INPUT_ZIP ? "zip: " :
            files.input_mode == FILES_INPUT_SEARCH ? "search: " : "mkdir: ";
        solar_os_text_search_state_t *search = &files.search[files.active];
        solar_os_tui_input_state_t search_input = {.cursor = search->input_len};
        const bool searching = files.input_mode == FILES_INPUT_SEARCH;
        solar_os_tui_draw_input(&files.tui, msg_row, 0, cols, label,
            searching ? search->input : files.input,
            searching ? &search_input : &files.input_state, SOLAR_OS_TUI_ATTR_NORMAL);
    } else if (files.input_mode == FILES_INPUT_DELETE_CONFIRM) {
        const char *message = files.message;
        char prompt[32];
        if (compact) {
            const size_t selected = files_selection_count(files_active_pane());
            snprintf(prompt, sizeof(prompt), "y/N del %u?", (unsigned)(selected ? selected : 1U));
            message = prompt;
        }
        solar_os_tui_write_cell(&files.tui, msg_row, 0, cols, message, SOLAR_OS_TUI_ATTR_BOLD);
    } else {
        solar_os_tui_write_cell(&files.tui, msg_row, 0, cols, files.message, SOLAR_OS_TUI_ATTR_NORMAL);
    }

    if (compact) {
        return;
    }
    solar_os_tui_draw_help(&files.tui, help);
    if (!solar_os_tui_screen_fullscreen(&files.tui)) {
        const size_t help_row = solar_os_tui_rows(&files.tui) - 1U;
        for (size_t index = 0;
             index < sizeof(mnemonics) / sizeof(mnemonics[0]);
             index++) {
            const char *label = strstr(help, mnemonics[index].label);
            const size_t col = label != NULL ?
                (size_t)(label - help) + mnemonics[index].offset : cols;
            if (col < cols) {
                (void)solar_os_tui_putch(&files.tui,
                                         help_row,
                                         col,
                                         help[col],
                                         SOLAR_OS_TUI_ATTR_INVERSE |
                                             SOLAR_OS_TUI_ATTR_BOLD);
            }
        }
    }
}

static size_t files_framed_rows(void)
{
    return files.launcher_mode ? 3U : 3U + solar_os_tui_screen_bottom_rows(&files.tui, 2U);
}

static bool files_use_compact_layout(size_t rows, size_t cols)
{
    const size_t width = FILES_PANEL_MIN_WIDTH * (files.launcher_mode ? 1U : 2U);
    return cols < width || rows < files_framed_rows() + 2U;
}

static size_t files_compact_footer_rows(void)
{
    return files.input_mode != FILES_INPUT_NONE || files.message[0] != '\0' ||
        files.transaction.active ? 1U : 0U;
}

static size_t files_compact_header_rows(size_t rows, size_t footer_rows)
{
    return rows > footer_rows + 1U ? 1U : 0U;
}

static void files_draw_compact(size_t rows, size_t cols)
{
    files_pane_t *pane = &files.panes[files.active];
    const size_t footer_rows = files_compact_footer_rows();
    const size_t header_rows = files_compact_header_rows(rows, footer_rows);
    if (header_rows > 0U) {
        char title[FILES_PATH_MAX + 4];
        if (files.launcher_mode) {
            strlcpy(title, pane->path, sizeof(title));
        } else {
            snprintf(title, sizeof(title), "%u %s", (unsigned)(files.active + 1U), pane->path);
        }
        const uint8_t attr = SOLAR_OS_TUI_ATTR_BOLD | SOLAR_OS_TUI_ATTR_INVERSE;
        solar_os_tui_fill(&files.tui, 0, 0, 1, cols, ' ', attr);
        solar_os_tui_write_cell(&files.tui, 0, 0, cols, title, attr);
        files_draw_omitted(pane, 0, 0, cols);
    }
    files_draw_list(pane, files.active, header_rows, 0, rows - header_rows - footer_rows, cols, false);
    if (files.transaction.active) {
        solar_os_tui_write_cell(&files.tui, rows - 1U, 0, cols,
                                files.transaction.cancelling ? "Cancelling..." : "Esc: cancel",
                                SOLAR_OS_TUI_ATTR_INVERSE);
    } else if (footer_rows > 0U) {
        files_draw_bottom(rows, cols, true);
    }
}

static void files_render(solar_os_context_t *ctx)
{
    (void)ctx;
    solar_os_tui_set_cursor_visible(&files.tui,
                                    files.input_mode == FILES_INPUT_MKDIR ||
                                    files.input_mode == FILES_INPUT_ZIP ||
                                    files.input_mode == FILES_INPUT_SEARCH);
    const size_t rows = solar_os_tui_rows(&files.tui);
    const size_t cols = solar_os_tui_cols(&files.tui);
    if (rows == 0U || cols < 4U) {
        solar_os_tui_clear(&files.tui);
        solar_os_tui_draw_too_small(&files.tui, "files");
        solar_os_tui_refresh(&files.tui);
        return;
    }

    solar_os_tui_clear(&files.tui);
    if (files_use_compact_layout(rows, cols)) {
        files_draw_compact(rows, cols);
        solar_os_tui_refresh(&files.tui);
        return;
    }
    if (!files.launcher_mode) {
        solar_os_tui_fill(&files.tui,
                          0,
                          0,
                          1,
                          cols,
                          ' ',
                          SOLAR_OS_TUI_ATTR_INVERSE | SOLAR_OS_TUI_ATTR_BOLD);
        const char *title = files.show_hidden ?
            "files  hidden:on  Tab switch  Enter open  q quit" :
            "files  hidden:off Tab switch  Enter open  q quit";
        solar_os_tui_write_cell(&files.tui, 0,
                          0,
                          cols,
                          title,
                          SOLAR_OS_TUI_ATTR_INVERSE | SOLAR_OS_TUI_ATTR_BOLD);
    }

    const size_t pane_row = 1;
    if (files.launcher_mode) {
        if (files.input_mode == FILES_INPUT_SEARCH) {
            const solar_os_text_search_state_t *search = &files.search[files.active];
            solar_os_tui_input_state_t search_input = {.cursor = search->input_len};
            solar_os_tui_draw_input(&files.tui, 0, 0, cols, "search: ", search->input,
                                    &search_input, SOLAR_OS_TUI_ATTR_NORMAL);
        }
        files_draw_pane(&files.panes[0], 0, pane_row, 0, rows - pane_row, cols);
        solar_os_tui_refresh(&files.tui);
        return;
    }
    const size_t footer_rows = solar_os_tui_screen_fullscreen(&files.tui) ?
        (files.input_mode != FILES_INPUT_NONE ? 1U : 0U) : 2U;
    const size_t pane_height = rows > 1U + footer_rows ?
        rows - 1U - footer_rows : 1U;
    const size_t left_width = cols / 2U;
    const size_t right_width = cols - left_width;
    files_draw_pane(&files.panes[0], 0, pane_row, 0, pane_height, left_width);
    files_draw_pane(&files.panes[1], 1, pane_row, left_width, pane_height, right_width);
    files_draw_bottom(rows, cols, false);
    files_draw_transaction(rows, cols);
    solar_os_tui_refresh(&files.tui);
}

static esp_err_t files_refresh_pane(files_pane_t *pane)
{
    char path[FILES_PATH_MAX];
    size_t old_cursor = pane->cursor;
    strlcpy(path, pane->path, sizeof(path));
    esp_err_t err = files_pane_load(pane, path);
    if (err == ESP_OK && pane->count > 0) {
        pane->cursor = old_cursor < pane->count ? old_cursor : pane->count - 1U;
    }
    return err;
}

static void files_refresh_all(void)
{
    (void)files_refresh_pane(&files.panes[0]);
    if (!files.launcher_mode) {
        (void)files_refresh_pane(&files.panes[1]);
    }
}

static void files_move_cursor(files_pane_t *pane, int delta)
{
    if (pane == NULL || pane->count == 0) {
        return;
    }
    if (delta < 0) {
        const size_t amount = (size_t)(-delta);
        pane->cursor = amount > pane->cursor ? 0 : pane->cursor - amount;
    } else {
        pane->cursor += (size_t)delta;
        if (pane->cursor >= pane->count) {
            pane->cursor = pane->count - 1U;
        }
    }
}

static void files_page(files_pane_t *pane, bool down)
{
    const size_t rows = solar_os_tui_rows(&files.tui);
    size_t reserved = files_framed_rows();
    if (files_use_compact_layout(rows, solar_os_tui_cols(&files.tui))) {
        const size_t footer_rows = files_compact_footer_rows();
        reserved = files_compact_header_rows(rows, footer_rows) + footer_rows;
    } else if (!files.launcher_mode && solar_os_tui_screen_fullscreen(&files.tui) &&
               files.input_mode != FILES_INPUT_NONE) {
        reserved++;
    }
    const size_t page = rows > reserved ? rows - reserved : 1U;
    files_move_cursor(pane, down ? (int)page : -(int)page);
}

static void files_select_child_path(files_pane_t *pane, const char *child_path)
{
    if (pane == NULL || child_path == NULL) {
        return;
    }

    for (size_t i = 0; i < pane->count; i++) {
        const files_entry_t *entry = &pane->entries[i];
        char entry_path[FILES_PATH_MAX];
        if (entry->parent || !entry->is_dir ||
            !files_join_path(entry_path, sizeof(entry_path), pane->path, entry->name)) {
            continue;
        }
        if (files_paths_equal(entry_path, child_path)) {
            pane->cursor = i;
            return;
        }
    }
}

static bool files_change_dir(files_pane_t *pane, const char *path)
{
    if (pane == NULL || path == NULL) {
        return false;
    }

    char previous_path[FILES_PATH_MAX];
    char previous_parent[FILES_PATH_MAX];
    strlcpy(previous_path, pane->path, sizeof(previous_path));
    const bool moving_to_parent =
        files_parent_path(previous_path, previous_parent, sizeof(previous_parent)) &&
        files_paths_equal(previous_parent, path) &&
        !files_paths_equal(previous_path, path);

    esp_err_t err = files_pane_load(pane, path);
    if (err != ESP_OK) {
        files_set_error("open", path);
        return false;
    }
    if (moving_to_parent) {
        files_select_child_path(pane, previous_path);
    }
    files_set_message("");
    return true;
}

static bool files_app_available(const char *app_name)
{
    const solar_os_app_registry_entry_t *entry = solar_os_app_registry_find(app_name);
    return entry != NULL && entry->app != NULL;
}

static const char *files_default_viewer(const char *path)
{
    const solar_os_app_registry_entry_t *entry =
        solar_os_app_registry_find_opener(path);
    if (entry != NULL) {
        return entry->name;
    }
    if (files_app_available("less")) {
        return "less";
    }
    return files_app_available("edit") ? "edit" : NULL;
}

static bool files_launch_app(solar_os_context_t *ctx,
                             const char *app_name,
                             const char *option,
                             const char *path)
{
    const solar_os_app_registry_entry_t *entry = solar_os_app_registry_find(app_name);
    if (entry == NULL || entry->app == NULL) {
        files_set_message("app not available");
        return false;
    }

    char *argv[3] = {(char *)app_name};
    int argc = 1;
    if (option && *option) argv[argc++] = (char *)option;
    argv[argc++] = (char *)path;
    const esp_err_t err = solar_os_context_request_launch_ex(ctx,
                                                             entry->app,
                                                             argc,
                                                             argv,
                                                             SOLAR_OS_LAUNCH_CHILD_RETURN);
    if (err != ESP_OK) {
        files_set_message(esp_err_to_name(err));
        return false;
    }
    return true;
}

static bool files_open_file(solar_os_context_t *ctx, const char *path)
{
    if (solar_os_shell_path_is_script(path)) {
        (void)solar_os_shell_run_script(ctx, path, path, true);
        return true;
    }
    const char *app_name = files_default_viewer(path);
    const char *option = files.launcher_mode && app_name != NULL &&
                                 strcmp(app_name, "reader") == 0
                             ? "--pager"
                             : NULL;
    return files_launch_app(ctx, app_name, option, path);
}

static void files_open_selected(solar_os_context_t *ctx)
{
    files_pane_t *pane = files_active_pane();
    files_entry_t *entry = files_selected_entry(pane);
    char path[FILES_PATH_MAX];

    if (entry == NULL || !files_selected_path(pane, path, sizeof(path))) {
        return;
    }
    if (entry->is_dir) {
        files_change_dir(pane, path);
        return;
    }
    files_open_file(ctx, path);
}

static bool files_work_add(uint64_t *total, uint64_t amount)
{
    if (total == NULL || amount > UINT64_MAX - *total) {
        errno = EOVERFLOW;
        return false;
    }
    *total += amount;
    return true;
}

static bool files_worker_should_cancel(void *user)
{
    (void)user;
    return files.worker.cancel_requested;
}

static void files_worker_publish(const char *path,
                                 uint64_t done,
                                 bool total_known)
{
    if (files.worker.events == NULL) {
        return;
    }

    files_worker_event_t event = {
        .done = done,
        .total = files.worker.total,
        .total_known = total_known,
    };
    const char *item = files_basename(path);
    strlcpy(event.item,
            item[0] != '\0' ? item : path != NULL ? path : "",
            sizeof(event.item));
    (void)xQueueOverwrite(files.worker.events, &event);
}

/* Keep the scratch buffers off the recursive worker stack. */
static char *files_worker_directory_buffer(DIR *dir, size_t paths_size)
{
    char *buffer = solar_os_memory_alloc(SOLAR_OS_STORAGE_FILENAME_UTF8_MAX + paths_size,
                                        SOLAR_OS_MEMORY_TRANSIENT, "files.directory");
    if (!buffer) {
        closedir(dir);
        errno = ENOMEM;
    }
    return buffer;
}

static bool files_worker_close_directory(DIR *dir, char *buffer, bool ok)
{
    const int error = errno;
    closedir(dir);
    solar_os_memory_free(buffer);
    if (!ok) errno = error ? error : EIO;
    return ok;
}

static bool files_worker_measure_tree(const char *path,
                                      bool include_file_bytes,
                                      size_t path_capacity)
{
    if (files_worker_should_cancel(NULL)) {
        errno = ECANCELED;
        return false;
    }
    struct stat st;
    if (stat(path, &st) != 0) {
        return false;
    }
    uint64_t work = 1U;
    if (include_file_bytes && !S_ISDIR(st.st_mode)) {
        if (st.st_size < 0 || !files_work_add(&work, (uint64_t)st.st_size)) {
            return false;
        }
    }
    if (!files_work_add(&files.worker.total, work)) {
        return false;
    }
    files_worker_publish(path, 0U, false);

    if (!S_ISDIR(st.st_mode)) {
        return true;
    }
    DIR *dir = opendir(path);
    if (dir == NULL) {
        return false;
    }
    char *name = files_worker_directory_buffer(dir, path_capacity);
    if (!name) return false;
    char *child = name + SOLAR_OS_STORAGE_FILENAME_UTF8_MAX;
    bool ok = true;
    int status;
    while ((status = solar_os_storage_read_dir(dir, name, SOLAR_OS_STORAGE_FILENAME_UTF8_MAX, NULL)) > 0) {
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        if (!files_join_path(child, path_capacity, path, name)) {
            errno = ENAMETOOLONG;
            ok = false;
            break;
        }
        if (!files_worker_measure_tree(child, include_file_bytes, path_capacity)) {
            ok = false;
            break;
        }
    }
    ok = files_worker_close_directory(dir, name, ok && status == 0);
    return ok;
}

static void files_copy_progress(uint64_t bytes_done,
                                uint64_t bytes_total,
                                void *user)
{
    (void)bytes_total;
    const char *path = (const char *)user;
    const uint64_t done = bytes_done > UINT64_MAX - files.worker.done ?
        UINT64_MAX : files.worker.done + bytes_done;
    files_worker_publish(path, done, true);
}

static bool files_worker_copy_recursive(const char *source, const char *dest)
{
    if (files_worker_should_cancel(NULL)) {
        errno = ECANCELED;
        return false;
    }
    struct stat st;
    if (stat(source, &st) != 0) {
        return false;
    }
    if (!S_ISDIR(st.st_mode)) {
        const uint64_t size = st.st_size >= 0 ? (uint64_t)st.st_size : 0U;
        if (solar_os_storage_copy_file_progress_cancel(source,
                                                       dest,
                                                       files_copy_progress,
                                                       files_worker_should_cancel,
                                                       (void *)source) != ESP_OK) {
            return false;
        }
        files.worker.done += size + 1U;
        files_worker_publish(source, files.worker.done, true);
        return true;
    }

    if (solar_os_storage_mkdir(dest) != ESP_OK && errno != EEXIST) {
        return false;
    }
    files.worker.done++;
    files_worker_publish(source, files.worker.done, true);

    DIR *dir = opendir(source);
    if (dir == NULL) {
        return false;
    }

    char *name = files_worker_directory_buffer(dir, 2U * FILES_PATH_MAX);
    if (!name) return false;
    char *child_source = name + SOLAR_OS_STORAGE_FILENAME_UTF8_MAX;
    char *child_dest = child_source + FILES_PATH_MAX;
    bool ok = true;
    int status;
    while ((status = solar_os_storage_read_dir(dir, name, SOLAR_OS_STORAGE_FILENAME_UTF8_MAX, NULL)) > 0) {
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        if (!files_join_path(child_source, FILES_PATH_MAX, source, name) ||
            !files_join_path(child_dest, FILES_PATH_MAX, dest, name)) {
            errno = ENAMETOOLONG;
            ok = false;
            break;
        }
        if (!files_worker_copy_recursive(child_source, child_dest)) {
            ok = false;
            break;
        }
    }
    ok = files_worker_close_directory(dir, name, ok && status == 0);
    return ok;
}

static bool files_worker_remove_recursive(const char *path)
{
    if (files_worker_should_cancel(NULL)) {
        errno = ECANCELED;
        return false;
    }
    struct stat st;
    if (stat(path, &st) != 0) {
        return false;
    }
    if (!S_ISDIR(st.st_mode)) {
        if (solar_os_storage_remove(path) != ESP_OK) {
            return false;
        }
        files.worker.done++;
        files_worker_publish(path, files.worker.done, true);
        return true;
    }

    DIR *dir = opendir(path);
    if (dir == NULL) {
        return false;
    }

    char *name = files_worker_directory_buffer(dir, FILES_PATH_MAX);
    if (!name) return false;
    char *child = name + SOLAR_OS_STORAGE_FILENAME_UTF8_MAX;
    bool ok = true;
    int status;
    while ((status = solar_os_storage_read_dir(dir, name, SOLAR_OS_STORAGE_FILENAME_UTF8_MAX, NULL)) > 0) {
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        if (!files_join_path(child, FILES_PATH_MAX, path, name)) {
            errno = ENAMETOOLONG;
            ok = false;
            break;
        }
        if (!files_worker_remove_recursive(child)) {
            ok = false;
            break;
        }
    }
    ok = files_worker_close_directory(dir, name, ok && status == 0);
    if (!ok || solar_os_storage_rmdir(path) != ESP_OK) {
        return false;
    }
    files.worker.done++;
    files_worker_publish(path, files.worker.done, true);
    return true;
}

static bool files_source_list_alloc(files_source_list_t *list, size_t capacity)
{
    memset(list, 0, sizeof(*list));
    list->capacity = capacity > 0 ? capacity : 1U;
    list->sources = solar_os_memory_calloc(list->capacity,
                                           sizeof(*list->sources),
                                           SOLAR_OS_MEMORY_TRANSIENT,
                                           "files.sources");
    if (!list->sources) {
        memset(list, 0, sizeof(*list));
        return false;
    }
    return true;
}

static void files_source_list_free(files_source_list_t *list)
{
    if (list == NULL) {
        return;
    }

    for (size_t i = 0; i < list->count; i++) solar_os_memory_free((void *)list->sources[i]);
    solar_os_memory_free(list->sources);
    memset(list, 0, sizeof(*list));
}

static bool files_source_list_add(files_source_list_t *list, const char *path)
{
    if (list == NULL || path == NULL || list->count >= list->capacity) {
        return false;
    }
    const size_t bytes = strlen(path) + 1U;
    char *copy = solar_os_memory_alloc(bytes, SOLAR_OS_MEMORY_TRANSIENT, "files.path");
    if (!copy) return false;
    memcpy(copy, path, bytes);
    list->sources[list->count++] = copy;
    return true;
}

static bool files_collect_sources(files_pane_t *pane,
                                  files_source_list_t *list,
                                  const char *operation)
{
    const char *name = operation != NULL ? operation : "files";
    const size_t selected = files_selection_count(pane);
    const size_t capacity = selected > 0 ? selected : 1U;
    if (!files_source_list_alloc(list, capacity)) {
        char message[FILES_MESSAGE_MAX];
        snprintf(message, sizeof(message), "%s: no memory", name);
        files_set_message(message);
        return false;
    }

    if (selected == 0) {
        char path[FILES_PATH_MAX];
        files_entry_t *entry = files_selected_entry(pane);
        if (entry == NULL || entry->parent ||
            !files_entry_path(pane, entry, path, sizeof(path)) ||
            !files_source_list_add(list, path)) {
            char message[FILES_MESSAGE_MAX];
            snprintf(message, sizeof(message), "%s: no file selected", name);
            files_set_message(message);
            files_source_list_free(list);
            return false;
        }
        return true;
    }

    for (size_t i = 0; i < pane->count; i++) {
        files_entry_t *entry = &pane->entries[i];
        char path[FILES_PATH_MAX];
        if (!entry->selected || entry->parent) {
            continue;
        }
        if (!files_entry_path(pane, entry, path, sizeof(path)) ||
            !files_source_list_add(list, path)) {
            char message[FILES_MESSAGE_MAX];
            snprintf(message, sizeof(message), "%s: path too long", name);
            files_set_message(message);
            files_source_list_free(list);
            return false;
        }
    }
    return true;
}

static const char *files_zip_error_reason(esp_err_t err)
{
    switch (err) {
    case ESP_ERR_NO_MEM:
        return "no memory";
    case ESP_ERR_INVALID_ARG:
        return "invalid archive path";
    case ESP_ERR_INVALID_SIZE:
        return "ZIP64 or path size is not supported";
    case ESP_ERR_NOT_SUPPORTED:
        return "unsupported ZIP feature";
    case ESP_ERR_INVALID_RESPONSE:
        return "corrupt ZIP archive";
    case ESP_ERR_INVALID_CRC:
        return "CRC mismatch";
    default:
        break;
    }

    return errno != 0 ? strerror(errno) : "I/O error";
}

static void files_zip_task(void *arg)
{
    files_zip_request_t *request = (files_zip_request_t *)arg;
    const solar_os_zip_options_t options = {
        .store_only = false,
    };

    request->result = solar_os_zip_create(request->archive,
                                          request->sources,
                                          request->source_count,
                                          &options);
    request->done = true;
    solar_os_task_delete_internal(NULL);
}

static esp_err_t files_run_zip_task(files_zip_request_t *request)
{
    TaskHandle_t task = NULL;
    request->done = false;
    request->result = ESP_FAIL;

    const BaseType_t created = solar_os_task_create_pinned_internal(
        files_zip_task,
        "files_zip",
        FILES_ZIP_TASK_STACK,
        request,
        FILES_ZIP_TASK_PRIORITY,
        &task,
        tskNO_AFFINITY,
        SOLAR_OS_TASK_ROLE_FOREGROUND);
    if (created != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    TickType_t poll_ticks = pdMS_TO_TICKS(FILES_ZIP_WAIT_POLL_MS);
    if (poll_ticks == 0) {
        poll_ticks = 1;
    }
    while (!request->done) {
        vTaskDelay(poll_ticks);
    }
    return request->result;
}

static bool files_worker_destination(const char *source,
                                     char *destination,
                                     size_t destination_len)
{
    return files_join_path(destination,
                           destination_len,
                           files.worker.destination,
                           files_basename(source));
}

static void files_worker_record_error(const char *path)
{
    files.worker.error_no = errno != 0 ? errno : EIO;
    strlcpy(files.worker.error_path,
            path != NULL ? path : "",
            sizeof(files.worker.error_path));
}

static bool files_worker_measure_sources(bool copy)
{
    files.worker.total = 0U;
    for (size_t i = 0; i < files.worker.sources.count; i++) {
        const char *source = files.worker.sources.sources[i];
        size_t path_capacity = FILES_PATH_MAX;
        if (copy) {
            char destination[FILES_PATH_MAX];
            if (!files_worker_destination(source, destination, sizeof(destination))) {
                errno = ENAMETOOLONG;
                files_worker_record_error(source);
                return false;
            }
            /* Descendants append the same suffix to both paths. */
            const size_t src_len = strlen(source);
            const size_t dst_len = strlen(destination);
            if (dst_len > src_len) {
                path_capacity -= dst_len - src_len;
            }
        }
        if (!files_worker_measure_tree(source, copy, path_capacity)) {
            if (!files_worker_should_cancel(NULL)) {
                files_worker_record_error(source);
            }
            return false;
        }
    }
    files_worker_publish(files.worker.sources.sources[0], 0U, true);
    return true;
}

static void files_worker_task(void *arg)
{
    (void)arg;
    bool ok = true;

    if (files.worker.kind == FILES_TRANSACTION_COPY) {
        ok = files_worker_measure_sources(true);
    } else if (files.worker.kind == FILES_TRANSACTION_DELETE) {
        ok = files_worker_measure_sources(false);
    } else {
        files.worker.total = files.worker.sources.count;
        files_worker_publish(files.worker.sources.sources[0], 0U, true);
    }

    for (size_t i = 0; ok && i < files.worker.sources.count; i++) {
        const char *source = files.worker.sources.sources[i];
        if (files_worker_should_cancel(NULL)) {
            errno = ECANCELED;
            ok = false;
            break;
        }

        if (files.worker.kind == FILES_TRANSACTION_COPY) {
            char destination[FILES_PATH_MAX];
            if (!files_worker_destination(source, destination, sizeof(destination))) {
                errno = ENAMETOOLONG;
                ok = false;
            } else {
                ok = files_worker_copy_recursive(source, destination);
            }
        } else if (files.worker.kind == FILES_TRANSACTION_MOVE) {
            char destination[FILES_PATH_MAX];
            if (!files_worker_destination(source, destination, sizeof(destination))) {
                errno = ENAMETOOLONG;
                ok = false;
            } else {
                ok = solar_os_storage_rename(source, destination) == ESP_OK;
                if (ok) {
                    files.worker.done++;
                    files_worker_publish(source, files.worker.done, true);
                }
            }
        } else if (files.worker.kind == FILES_TRANSACTION_DELETE) {
            ok = files_worker_remove_recursive(source);
        }

        if (ok) {
            files.worker.completed++;
        } else if (!files_worker_should_cancel(NULL)) {
            files_worker_record_error(source);
        }
    }

    files.worker.cancelled = files_worker_should_cancel(NULL);
    files.worker.success = ok && !files.worker.cancelled;
    files.worker.task_done = true;
    solar_os_task_delete_internal(NULL);
}

static void files_worker_cleanup(void)
{
    if (files.worker.events != NULL) {
        solar_os_queue_delete(files.worker.events);
    }
    files_source_list_free(&files.worker.sources);
    memset(&files.worker, 0, sizeof(files.worker));
}

static bool files_worker_validate_destinations(files_transaction_kind_t kind,
                                               const files_source_list_t *sources,
                                               const char *destination_dir)
{
    if (kind == FILES_TRANSACTION_DELETE) {
        return true;
    }
    for (size_t i = 0; i < sources->count; i++) {
        const char *source = sources->sources[i];
        char destination[FILES_PATH_MAX];
        if (!files_join_path(destination,
                             sizeof(destination),
                             destination_dir,
                             files_basename(source))) {
            files_set_message(kind == FILES_TRANSACTION_COPY ?
                                  "copy: path too long" : "move: path too long");
            return false;
        }
        if (files_paths_equal(source, destination)) {
            files_set_message(kind == FILES_TRANSACTION_COPY ?
                                  "copy: source and destination are the same" :
                                  "move: source and destination are the same");
            return false;
        }
        struct stat st;
        if (stat(source, &st) == 0 && S_ISDIR(st.st_mode) &&
            files_path_inside(source, destination)) {
            files_set_message(kind == FILES_TRANSACTION_COPY ?
                                  "copy: destination is inside source" :
                                  "move: destination is inside source");
            return false;
        }
    }
    return true;
}

static bool files_worker_start(files_transaction_kind_t kind,
                               files_pane_t *source_pane,
                               const char *destination_dir)
{
    const char *operation = files_transaction_name(kind);
    files_source_list_t sources;
    if (files.worker.running ||
        !files_collect_sources(source_pane, &sources, operation)) {
        return false;
    }
    if (!files_worker_validate_destinations(kind, &sources, destination_dir)) {
        files_source_list_free(&sources);
        return false;
    }

    memset(&files.worker, 0, sizeof(files.worker));
    files.worker.sources = sources;
    files.worker.kind = kind;
    files.worker.events = solar_os_queue_create(FILES_WORKER_EVENT_QUEUE_LEN,
                                                 sizeof(files_worker_event_t));
    if (destination_dir != NULL) {
        strlcpy(files.worker.destination,
                destination_dir,
                sizeof(files.worker.destination));
    }
    if (files.worker.events == NULL) {
        files_set_message("files: no memory");
        files_worker_cleanup();
        return false;
    }

    files.worker.running = true;
    files_transaction_begin(kind, files_basename(sources.sources[0]));
    const BaseType_t created = solar_os_task_create_pinned_internal(
        files_worker_task,
        "files_worker",
        FILES_ZIP_TASK_STACK,
        NULL,
        FILES_ZIP_TASK_PRIORITY,
        &files.worker.task,
        tskNO_AFFINITY,
        SOLAR_OS_TASK_ROLE_FOREGROUND);
    if (created != pdPASS) {
        files_set_message("files: task create failed");
        files_transaction_end();
        files_worker_cleanup();
        return false;
    }
    return true;
}

static void files_worker_apply_progress(void)
{
    if (files.worker.events == NULL) {
        return;
    }
    files_worker_event_t event;
    if (xQueueReceive(files.worker.events, &event, 0) != pdPASS) {
        return;
    }
    files.transaction.done = event.done;
    files.transaction.total = event.total;
    files.transaction.total_known = event.total_known;
    strlcpy(files.transaction.item, event.item, sizeof(files.transaction.item));
}

static void files_worker_finish(void)
{
    const files_transaction_kind_t kind = files.worker.kind;
    const bool cancelled = files.worker.cancelled;
    const bool success = files.worker.success;
    const size_t completed = files.worker.completed;
    const int error_no = files.worker.error_no;
    char error_path[FILES_PATH_MAX];
    strlcpy(error_path, files.worker.error_path, sizeof(error_path));

    files_worker_cleanup();
    files_transaction_end();
    if (cancelled) {
        char message[FILES_MESSAGE_MAX];
        snprintf(message,
                 sizeof(message),
                 "%s cancelled",
                 files_transaction_name(kind));
        files_set_message(message);
    } else if (!success) {
        errno = error_no != 0 ? error_no : EIO;
        files_set_error(files_transaction_name(kind), error_path);
    } else {
        char message[FILES_MESSAGE_MAX];
        const char *past = kind == FILES_TRANSACTION_COPY ? "copied" :
                           kind == FILES_TRANSACTION_MOVE ? "moved" : "deleted";
        if (completed == 1U) {
            strlcpy(message, past, sizeof(message));
        } else {
            snprintf(message, sizeof(message), "%u %s", (unsigned)completed, past);
        }
        files_set_message(message);
    }
    files_refresh_all();
}

static void files_worker_poll(solar_os_context_t *ctx)
{
    if (!files.worker.running) {
        return;
    }
    files_worker_apply_progress();
    if (files.worker.task_done) {
        files_worker_finish();
    }
    files_render(ctx);
}

static void files_copy_selected(void)
{
    files_pane_t *source_pane = files_active_pane();
    files_pane_t *dest_pane = files_other_pane();
    if (files_virtual_root_path(source_pane->path) ||
        files_virtual_root_path(dest_pane->path)) {
        files_set_message("copy: open a mount first");
        return;
    }
    (void)files_worker_start(FILES_TRANSACTION_COPY,
                             source_pane,
                             dest_pane->path);
}

static void files_move_selected(void)
{
    files_pane_t *source_pane = files_active_pane();
    files_pane_t *dest_pane = files_other_pane();
    if (files_virtual_root_path(source_pane->path) ||
        files_virtual_root_path(dest_pane->path)) {
        files_set_message("move: open a mount first");
        return;
    }
    (void)files_worker_start(FILES_TRANSACTION_MOVE,
                             source_pane,
                             dest_pane->path);
}

static void files_begin_mkdir(void)
{
    if (files_virtual_root_path(files_active_pane()->path)) {
        files_set_message("mkdir: open a mount first");
        return;
    }
    files.input_mode = FILES_INPUT_MKDIR;
    files.input_state = (solar_os_tui_input_state_t){0};
    files.input[0] = '\0';
    files_set_message("");
}

static void files_begin_delete(void)
{
    files_pane_t *pane = files_active_pane();
    files_entry_t *entry = files_selected_entry(pane);
    const size_t selected = files_selection_count(pane);
    if (files_virtual_root_path(pane->path)) {
        files_set_message("delete: open a mount first");
        return;
    }
    if (selected == 0 && (entry == NULL || entry->parent)) {
        files_set_message("delete: no file selected");
        return;
    }

    files.input_mode = FILES_INPUT_DELETE_CONFIRM;
    if (selected > 0) {
        snprintf(files.message, sizeof(files.message), "delete %u selected items? y/N", (unsigned)selected);
    } else {
        const int len = snprintf(files.message, sizeof(files.message), "delete %s? y/N", entry->name);
        if (len < 0 || (size_t)len >= sizeof(files.message)) {
            files_set_message("delete current item? y/N");
        }
    }
}

static void files_delete_confirmed(void)
{
    files_pane_t *pane = files_active_pane();
    files.input_mode = FILES_INPUT_NONE;
    (void)files_worker_start(FILES_TRANSACTION_DELETE, pane, NULL);
}

static void files_create_directory(void)
{
    files_pane_t *pane = files_active_pane();
    char path[FILES_PATH_MAX];

    if (!files.input[0]) {
        files.input_mode = FILES_INPUT_NONE;
        files_set_message("");
        return;
    }
    if (!files_join_path(path, sizeof(path), pane->path, files.input)) {
        files_set_message("mkdir: path too long");
    } else if (solar_os_storage_mkdir(path) != ESP_OK) {
        files_set_error("mkdir", path);
    } else {
        files_set_message("created");
    }
    files.input_mode = FILES_INPUT_NONE;
    files_refresh_all();
}

static bool files_zip_archive_path(files_pane_t *dest_pane, char *out, size_t out_len)
{
    if (!files.input[0] || out == NULL || out_len == 0) {
        return false;
    }

    char requested[FILES_PATH_MAX];
    if (strlcpy(requested, files.input, sizeof(requested)) >= sizeof(requested)) {
        return false;
    }
    if (!solar_os_app_file_types_match(".zip", requested)) {
        const size_t len = strlen(requested);
        if (len + strlen(".zip") >= sizeof(requested)) {
            return false;
        }
        strlcpy(&requested[len], ".zip", sizeof(requested) - len);
    }

    if (requested[0] == '/') {
        return solar_os_storage_resolve_path(requested, out, out_len) == ESP_OK;
    }
    return files_join_path(out, out_len, dest_pane->path, requested);
}

static bool files_zip_archive_safe(const files_source_list_t *sources, const char *archive)
{
    if (sources == NULL || archive == NULL) {
        return false;
    }

    for (size_t i = 0; i < sources->count; i++) {
        const char *source = sources->sources[i];
        if (files_paths_equal(source, archive)) {
            files_set_message("zip: archive is one of the sources");
            return false;
        }

        struct stat st;
        if (stat(source, &st) == 0 && S_ISDIR(st.st_mode) && files_path_inside(source, archive)) {
            files_set_message("zip: archive is inside source");
            return false;
        }
    }
    return true;
}

static void files_create_zip(solar_os_context_t *ctx)
{
    files_pane_t *source_pane = files_active_pane();
    files_pane_t *dest_pane = files_other_pane();
    files_source_list_t sources;
    char archive[FILES_PATH_MAX];

    if (!files.input[0]) {
        files.input_mode = FILES_INPUT_NONE;
        files_set_message("");
        return;
    }
    if (files_virtual_root_path(source_pane->path) || files_virtual_root_path(dest_pane->path)) {
        files.input_mode = FILES_INPUT_NONE;
        files_set_message("zip: open a mount first");
        return;
    }
    if (!files_zip_archive_path(dest_pane, archive, sizeof(archive))) {
        files.input_mode = FILES_INPUT_NONE;
        files_set_message("zip: invalid archive path");
        return;
    }
    if (!files_collect_sources(source_pane, &sources, "zip")) {
        files.input_mode = FILES_INPUT_NONE;
        return;
    }
    if (!files_zip_archive_safe(&sources, archive)) {
        files_source_list_free(&sources);
        files.input_mode = FILES_INPUT_NONE;
        return;
    }

    files.input_mode = FILES_INPUT_NONE;
    files_set_message("zipping...");
    files_render(ctx);

    files_zip_request_t request = {
        .archive = archive,
        .sources = sources.sources,
        .source_count = sources.count,
    };
    const esp_err_t err = files_run_zip_task(&request);
    files_source_list_free(&sources);

    if (err != ESP_OK) {
        char message[FILES_MESSAGE_MAX];
        snprintf(message, sizeof(message), "zip: %s", files_zip_error_reason(err));
        files_set_message(message);
    } else {
        files_set_message("zipped");
    }
    files_refresh_all();
}

static void files_begin_zip(void)
{
    files_pane_t *source_pane = files_active_pane();
    files_pane_t *dest_pane = files_other_pane();
    files_entry_t *entry = files_selected_entry(source_pane);
    const size_t selected = files_selection_count(source_pane);

    if (files_virtual_root_path(source_pane->path) || files_virtual_root_path(dest_pane->path)) {
        files_set_message("zip: open a mount first");
        return;
    }
    if (selected == 0 && (entry == NULL || entry->parent)) {
        files_set_message("zip: no file selected");
        return;
    }

    files.input_mode = FILES_INPUT_ZIP;
    files_entry_t *name_entry = selected == 1 ? files_first_selected_entry(source_pane) : entry;
    if (selected <= 1 && name_entry != NULL && !name_entry->parent) {
        const int len = snprintf(files.input, sizeof(files.input), "%s.zip", name_entry->name);
        if (len < 0 || (size_t)len >= sizeof(files.input)) {
            files.input[0] = '\0';
        }
    } else {
        strlcpy(files.input, "archive.zip", sizeof(files.input));
    }
    files.input_state = (solar_os_tui_input_state_t){.cursor = strlen(files.input)};
    files_set_message("");
}

static bool files_search_segment(void *user,
                                 size_t segment_index,
                                 const char **text,
                                 size_t *text_len)
{
    const files_pane_t *pane = (const files_pane_t *)user;
    if (pane == NULL || text == NULL || text_len == NULL ||
        segment_index >= pane->count) {
        return false;
    }
    *text = pane->entries[segment_index].name;
    *text_len = strlen(*text);
    return true;
}

static void files_begin_search(void)
{
    files_pane_t *pane = files_active_pane();
    solar_os_file_search_begin(&files.search[files.active], pane->count,
                               files_search_segment, pane, &pane->cursor);
    files.input_mode = files.search[files.active].input_active ?
        FILES_INPUT_SEARCH : FILES_INPUT_NONE;
    files_set_message("");
}

static bool files_input_event(solar_os_context_t *ctx, uint8_t ch)
{
    if (files.input_mode == FILES_INPUT_DELETE_CONFIRM) {
        if (ch == 'y' || ch == 'Y') {
            files_delete_confirmed();
        } else {
            files.input_mode = FILES_INPUT_NONE;
            files_set_message("");
        }
        return true;
    }

    if (files.input_mode == FILES_INPUT_SEARCH) {
        files_pane_t *pane = files_active_pane();
        solar_os_text_search_state_t *search = &files.search[files.active];
        const bool handled = solar_os_file_search_key(search, ch, pane->count,
                                                      files_search_segment,
                                                      pane, &pane->cursor);
        if (!search->input_active) {
            files.input_mode = FILES_INPUT_NONE;
            files_set_message("");
        }
        return handled;
    }

    if (files.input_mode != FILES_INPUT_MKDIR && files.input_mode != FILES_INPUT_ZIP) {
        return false;
    }

    switch (ch) {
    case SOLAR_OS_KEY_ESCAPE:
        files.input_mode = FILES_INPUT_NONE;
        files_set_message("");
        return true;
    case '\r':
    case '\n':
        if (files.input_mode == FILES_INPUT_ZIP) {
            files_create_zip(ctx);
        } else {
            files_create_directory();
        }
        return true;
    default:
        solar_os_tui_input_key(files.input, sizeof(files.input), &files.input_state,
                               ch, solar_os_tui_cols(&files.tui));
        return true;
    }
}

static esp_err_t files_start(solar_os_context_t *ctx)
{
    memset(&files, 0, sizeof(files));
    const int argc = solar_os_context_argc(ctx);
    const char *arg = ".";
    if (argc >= 2 && strcmp(solar_os_context_argv(ctx, 1), "--launcher") == 0) {
        files.launcher_mode = true;
        if (argc >= 3) {
            arg = solar_os_context_argv(ctx, 2);
        }
    } else if (argc == 2) {
        arg = solar_os_context_argv(ctx, 1);
    } else if (argc > 2) {
        return ESP_ERR_INVALID_ARG;
    }
    files.show_hidden = !files.launcher_mode;
    esp_err_t err = solar_os_tui_screen_begin_minimum(&files.tui, ctx, 4U, 2U);
    if (err != ESP_OK) {
        return err;
    }

    char *start = files_realloc(NULL, 2U * FILES_PATH_MAX);
    if (!start) {
        solar_os_tui_end(&files.tui);
        return ESP_ERR_NO_MEM;
    }
    err = solar_os_shell_resolve_path(ctx, arg, start, FILES_PATH_MAX);
    if (err == ESP_OK) {
        struct stat st;
        if (stat(start, &st) == 0 && !S_ISDIR(st.st_mode)) {
            char *parent = start + FILES_PATH_MAX;
            if (files_parent_path(start, parent, FILES_PATH_MAX))
                strlcpy(start, parent, FILES_PATH_MAX);
        }

        err = files_pane_load(&files.panes[0], start);
        if (err == ESP_OK && !files.launcher_mode) err = files_pane_load(&files.panes[1], start);
    }
    files_free(start);
    if (err != ESP_OK) {
        files_pane_clear(&files.panes[0]);
        files_pane_clear(&files.panes[1]);
        solar_os_tui_end(&files.tui);
        return err;
    }

    files_set_message("");
    solar_os_tui_set_cursor_visible(&files.tui, false);
    files_render(ctx);
    return ESP_OK;
}

static void files_stop(solar_os_context_t *ctx)
{
    (void)ctx;
    if (files.worker.running) {
        files.worker.cancel_requested = true;
        if (!solar_os_task_wait_done(files.worker.task,
                                     &files.worker.task_done,
                                     SOLAR_OS_TASK_STOP_WAIT_MS)) {
            SOLAR_OS_LOGW(TAG,
                          "files worker did not stop within %u ms",
                          (unsigned)SOLAR_OS_TASK_STOP_WAIT_MS);
            return;
        }
        files_worker_cleanup();
        files_transaction_end();
    }
    solar_os_tui_set_cursor_visible(&files.tui, true);
    solar_os_tui_refresh(&files.tui);
    solar_os_tui_end(&files.tui);
    files_pane_clear(&files.panes[0]);
    files_pane_clear(&files.panes[1]);
    memset(&files, 0, sizeof(files));
}

static void files_resume(solar_os_context_t *ctx)
{
    files_refresh_all();
    solar_os_tui_set_cursor_visible(&files.tui, false);
    files_render(ctx);
}

static bool files_event(solar_os_context_t *ctx, const solar_os_event_t *event)
{
    if (event == NULL) {
        return true;
    }
    if (event->type == SOLAR_OS_EVENT_TICK) {
        files_worker_poll(ctx);
        return true;
    }
    if (event->type == SOLAR_OS_EVENT_TEXT) {
        if (files.worker.running) return true;
        const size_t length = strnlen(event->data.text, sizeof(event->data.text));
        if (files.input_mode == FILES_INPUT_SEARCH) {
            files_pane_t *pane = files_active_pane();
            solar_os_file_search_text(&files.search[files.active], event->data.text, length,
                                      pane->count, files_search_segment, pane, &pane->cursor);
        } else if (files.input_mode == FILES_INPUT_MKDIR || files.input_mode == FILES_INPUT_ZIP) {
            solar_os_tui_input_text(files.input, sizeof(files.input), &files.input_state,
                                    event->data.text, length, solar_os_tui_cols(&files.tui));
        } else {
            return true;
        }
        files_render(ctx);
        return true;
    }
    solar_os_file_shortcut_t shortcut = SOLAR_OS_FILE_SHORTCUT_NONE;
    uint8_t ch = 0U;
    if (event->type == SOLAR_OS_EVENT_CHAR) {
        ch = (uint8_t)event->data.ch;
    } else if (event->type == SOLAR_OS_EVENT_KEY) {
        shortcut = solar_os_file_shortcut_from_key_event(&event->data.key);
        if (event->data.key.action == SOLAR_OS_INPUT_KEY_RELEASE) {
            return true;
        }
        if (shortcut == SOLAR_OS_FILE_SHORTCUT_FULLSCREEN) {
            (void)solar_os_tui_screen_key(&files.tui,
                                          SOLAR_OS_KEY_ALT_PREFIX);
            if (solar_os_tui_screen_key(&files.tui,
                                        SOLAR_OS_KEY_ENTER) ==
                SOLAR_OS_TUI_SCREEN_KEY_TOGGLED) {
                files_render(ctx);
            }
            return true;
        }
        ch = event->data.key.key;
    } else {
        return true;
    }
    files_pane_t *pane = files_active_pane();

    if (files.worker.running) {
        if (ch == SOLAR_OS_KEY_ESCAPE) {
            files.worker.cancel_requested = true;
            files.transaction.cancelling = true;
            files_render(ctx);
        } else if (ch == SOLAR_OS_KEY_APP_EXIT || ch == SOLAR_OS_KEY_F10) {
            solar_os_context_finish(ctx, 0, NULL);
        }
        return true;
    }

    if (files.input_mode == FILES_INPUT_NONE || files.input_mode == FILES_INPUT_SEARCH) {
        if (ch == SOLAR_OS_KEY_ALT_PREFIX) {
            files.alt_prefix_pending = true;
            return true;
        }
        if (files.alt_prefix_pending) {
            files.alt_prefix_pending = false;
            if (ch == 's' || ch == 'S') {
                shortcut = SOLAR_OS_FILE_SHORTCUT_SEARCH;
            }
        }
        if (ch == 0x13U || shortcut == SOLAR_OS_FILE_SHORTCUT_SEARCH) {
            files_begin_search();
            files_render(ctx);
            return true;
        }
    }

    const bool editing = files.input_mode == FILES_INPUT_SEARCH ||
        files.input_mode == FILES_INPUT_MKDIR || files.input_mode == FILES_INPUT_ZIP;
    if (editing && event->type == SOLAR_OS_EVENT_KEY && ch >= ' ' && ch < 0x7fU &&
        (event->data.key.modifiers & (SOLAR_OS_INPUT_MOD_CTRL | SOLAR_OS_INPUT_MOD_LEFT_ALT)) == 0) {
        /* A local printable key is followed by a composed text event. */
        return true;
    }

    if (files_input_event(ctx, ch)) {
        files_render(ctx);
        return true;
    }

    switch (ch) {
    case SOLAR_OS_KEY_ESCAPE:
    case SOLAR_OS_KEY_APP_EXIT:
    case SOLAR_OS_KEY_F10:
    case 'q':
    case 'Q':
        solar_os_context_finish(ctx, 0, NULL);
        return true;
    case '\t':
    case SOLAR_OS_KEY_LEFT:
    case SOLAR_OS_KEY_RIGHT:
        if (!files.launcher_mode) {
            files.active ^= 1U;
        }
        break;
    case SOLAR_OS_KEY_UP:
        files_move_cursor(pane, -1);
        break;
    case SOLAR_OS_KEY_DOWN:
        files_move_cursor(pane, 1);
        break;
    case SOLAR_OS_KEY_PAGE_UP:
        files_page(pane, false);
        break;
    case SOLAR_OS_KEY_PAGE_DOWN:
        files_page(pane, true);
        break;
    case SOLAR_OS_KEY_HOME:
        pane->cursor = 0;
        break;
    case SOLAR_OS_KEY_END:
        pane->cursor = pane->count > 0 ? pane->count - 1U : 0;
        break;
    case '\b':
    case 0x7f: {
        char parent[FILES_PATH_MAX];
        if (files_parent_path(pane->path, parent, sizeof(parent))) {
            files_change_dir(pane, parent);
        }
        break;
    }
    case '\r':
    case '\n':
        files_open_selected(ctx);
        break;
    case ' ':
        if (!files.launcher_mode) {
            files_toggle_selection(pane);
        }
        break;
    case SOLAR_OS_KEY_F3:
    case 'v':
    case 'V': {
        char path[FILES_PATH_MAX];
        files_entry_t *entry = files_selected_entry(pane);
        if (entry != NULL && !entry->is_dir && files_selected_path(pane, path, sizeof(path))) {
            files_open_file(ctx, path);
        }
        break;
    }
    case SOLAR_OS_KEY_F4:
    case 'e':
    case 'E':
    case 'w':
    case 'W': {
        if (files.launcher_mode) {
            break;
        }
        char path[FILES_PATH_MAX];
        files_entry_t *entry = files_selected_entry(pane);
        if (entry != NULL && !entry->is_dir && files_selected_path(pane, path, sizeof(path))) {
            files_launch_app(ctx, ch == 'w' || ch == 'W' ? "writer" : "edit", NULL, path);
        }
        break;
    }
    case SOLAR_OS_KEY_F5:
    case 'c':
    case 'C':
        if (!files.launcher_mode) {
            files_copy_selected();
        }
        break;
    case SOLAR_OS_KEY_F6:
    case 'm':
    case 'M':
        if (!files.launcher_mode) {
            files_move_selected();
        }
        break;
    case SOLAR_OS_KEY_F7:
    case 'k':
    case 'K':
        if (!files.launcher_mode) {
            files_begin_mkdir();
        }
        break;
    case SOLAR_OS_KEY_F8:
    case SOLAR_OS_KEY_DELETE:
    case 'd':
    case 'D':
        if (!files.launcher_mode) {
            files_begin_delete();
        }
        break;
    case SOLAR_OS_KEY_F9:
    case 'z':
    case 'Z':
        if (!files.launcher_mode) {
            files_begin_zip();
        }
        break;
    case 'h':
    case 'H':
        if (!files.launcher_mode) {
            files.show_hidden = !files.show_hidden;
            files_refresh_all();
        }
        break;
    case 'r':
    case 'R':
        files_refresh_all();
        files_set_message("refreshed");
        break;
    default:
        return true;
    }

    files_render(ctx);
    return true;
}

static bool files_state_release_ready(void)
{
    return files_state == NULL || !files.worker.running || files.worker.task_done;
}

static void files_state_release_cleanup(void)
{
    if (files_state == NULL) {
        return;
    }
    if (files.worker.task_done || !files.worker.running) {
        files_worker_cleanup();
    }
    solar_os_tui_end(&files.tui);
    files_pane_clear(&files.panes[0]);
    files_pane_clear(&files.panes[1]);
}

const solar_os_app_t solar_os_files_app = {
    .name = "files",
    .summary = "file manager and launcher",
    .app_class = SOLAR_OS_APP_CLASS_TUI,
    .flags = SOLAR_OS_APP_FLAG_RESUMABLE | SOLAR_OS_APP_FLAG_KEY_EVENTS | SOLAR_OS_APP_FLAG_TEXT_EVENTS,
    .start = files_start,
    .resume = files_resume,
    .stop = files_stop,
    .event = files_event,
    .state_slot = &files_state,
    .state_size = sizeof(files_state_t),
    .state_storage = SOLAR_OS_APP_STATE_EXTERNAL_PREFERRED,
    .state_release_ready = files_state_release_ready,
    .state_release_cleanup = files_state_release_cleanup,
    .worker_stack_bytes = FILES_ZIP_TASK_STACK,
};
