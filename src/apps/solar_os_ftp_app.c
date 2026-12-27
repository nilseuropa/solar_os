#include "solar_os_ftp_app.h"
#include "solar_os_sftp_app.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "solar_os_app_registry.h"
#include "solar_os_file_shortcuts.h"
#include "solar_os_file_search.h"
#include "solar_os_config.h"
#include "solar_os_ftp.h"
#include "solar_os_identity.h"
#include "solar_os_remote_files.h"
#include "solar_os_sftp.h"
#include "solar_os_keys.h"
#include "solar_os_log.h"
#include "solar_os_memory.h"
#include "solar_os_net.h"
#include "solar_os_queue.h"
#include "solar_os_shell.h"
#include "solar_os_storage.h"
#include "solar_os_task.h"
#include "solar_os_text_search.h"
#include "solar_os_tui.h"
#include "solar_os_tui_widgets.h"

#define FTP_APP_PANEL_MIN_WIDTH 18U
#define FTP_APP_MESSAGE_MAX 128U
#define FTP_APP_PATH_MAX SOLAR_OS_STORAGE_LONG_PATH_MAX
#define FTP_APP_PROGRESS_NAME_MAX 96U
#define FTP_APP_TASK_STACK 12288U
#define FTP_APP_TASK_PRIORITY (tskIDLE_PRIORITY + 2)
#define FTP_APP_QUEUE_LEN 2U

SOLAR_OS_TASK_REQUIRE_FOREGROUND_STACK(FTP_APP_TASK_STACK);

static const char *TAG = "solar_os_file_transfer_app";

typedef struct {
    char *name;
    uint64_t size;
    bool is_directory;
    bool parent;
    bool selected;
} ftp_app_entry_t;

typedef struct {
    char *path;
    ftp_app_entry_t *entries;
    size_t count;
    size_t listed_count;
    size_t capacity;
    size_t omitted;
    size_t cursor;
    size_t top;
} ftp_app_pane_t;

typedef enum {
    FTP_APP_INPUT_NONE,
    FTP_APP_INPUT_MKDIR,
    FTP_APP_INPUT_DELETE,
    FTP_APP_INPUT_CONNECT,
    FTP_APP_INPUT_SEARCH,
} ftp_app_input_t;

typedef enum {
    FTP_APP_CONNECT_HOST,
    FTP_APP_CONNECT_PORT,
    FTP_APP_CONNECT_USER,
    FTP_APP_CONNECT_PASSWORD,
    FTP_APP_CONNECT_REMOTE,
    FTP_APP_CONNECT_FIELD_COUNT,
} ftp_app_connect_field_t;

typedef struct {
    char host[SOLAR_OS_NET_HOST_MAX];
    char port[6];
    char username[64];
    char password[64];
    char *remote_path;
    solar_os_tui_input_state_t input[FTP_APP_CONNECT_FIELD_COUNT];
    ftp_app_connect_field_t field;
} ftp_app_connection_form_t;

typedef enum {
    FTP_APP_WORK_CONNECT,
    FTP_APP_WORK_LIST,
    FTP_APP_WORK_COPY,
    FTP_APP_WORK_MOVE,
    FTP_APP_WORK_DELETE,
    FTP_APP_WORK_MKDIR,
    FTP_APP_WORK_VIEW,
    FTP_APP_WORK_STOP,
} ftp_app_work_kind_t;

typedef struct {
    ftp_app_work_kind_t kind;
    bool remote_source;
    bool is_directory;
    uint64_t size;
    const char *source;
    const char *destination;
    const char *remote_directory;
    char *paths;  /* Owned by the queue for submitted work. */
} ftp_app_request_t;

typedef struct {
    ftp_app_work_kind_t kind;
    esp_err_t error;
    bool operation_done;
    ftp_app_pane_t remote;
    char *view_path;
    char detail[SOLAR_OS_REMOTE_FILE_ERROR_MAX];
} ftp_app_result_t;

typedef struct {
    uint64_t done;
    uint64_t total;
    bool total_known;
    char item[FTP_APP_PROGRESS_NAME_MAX];
} ftp_app_progress_event_t;

typedef struct {
    ftp_app_work_kind_t kind;
    uint64_t done;
    uint64_t total;
    bool active;
    bool total_known;
    char item[FTP_APP_PROGRESS_NAME_MAX];
} ftp_app_progress_t;

typedef struct {
    uint64_t done;
    uint64_t total;
    uint64_t file_base;
    char item[FTP_APP_PROGRESS_NAME_MAX];
} ftp_app_worker_progress_t;

typedef struct {
    solar_os_remote_file_protocol_t protocol;
    uint16_t port;
    const char *name;
    const char *label;
    const char *task_name;
} ftp_app_transport_t;

typedef struct {
    const ftp_app_transport_t *transport;
    solar_os_tui_t tui;
    ftp_app_pane_t panes[2];
    uint8_t active;
    bool show_hidden;
    ftp_app_input_t input_mode;
    char *directory_input;
    solar_os_tui_input_state_t create_input;
    solar_os_file_search_state_t search[2];
    bool alt_prefix_pending;
    bool suppress_shortcut_text;
    char message[FTP_APP_MESSAGE_MAX];
    char host[SOLAR_OS_NET_HOST_MAX];
    char username[64];
    char password[64];
    uint16_t port;
    bool connected;
    ftp_app_connection_form_t connection;
    QueueHandle_t requests;
    QueueHandle_t results;
    QueueHandle_t progress_events;
    TaskHandle_t worker;
    volatile bool cancel_requested;
    volatile bool worker_done;
    bool busy;
    ftp_app_request_t *batch_requests;
    size_t batch_count;
    size_t batch_next;
    ftp_app_progress_t progress;
    uint32_t temporary_serial;
    char *temporary_view;
} ftp_app_state_t;

#if SOLAR_OS_PACKAGE_APP_FTP
static void *ftp_app_state;
#endif
#if SOLAR_OS_PACKAGE_APP_SFTP
static void *sftp_app_state;
#endif

static ftp_app_state_t *ftp_app_current(void)
{
    const solar_os_app_t *app = solar_os_application_descriptor();
    return app && app->state_slot ? *app->state_slot : NULL;
}

#define ftp_app (*ftp_app_current())

static const ftp_app_transport_t *ftp_app_select_transport(void)
{
#if SOLAR_OS_PACKAGE_APP_SFTP
    static const ftp_app_transport_t sftp = {
        SOLAR_OS_REMOTE_FILE_SFTP, SOLAR_OS_SFTP_DEFAULT_PORT, "sftp", "SFTP", "sftp_app",
    };
    if (solar_os_application_descriptor() == &solar_os_sftp_app) return &sftp;
#endif
    static const ftp_app_transport_t ftp = {
        SOLAR_OS_REMOTE_FILE_FTP, SOLAR_OS_FTP_DEFAULT_PORT, "ftp", "FTP", "ftp_app",
    };
    return &ftp;
}

static void ftp_app_render(void);
static void ftp_app_release_cleanup(void);
static void ftp_app_stop(solar_os_context_t *ctx);
static void ftp_app_begin_connection(void);

static void *ftp_app_realloc(void *pointer, size_t size)
{
    return solar_os_memory_realloc(pointer,
                                   size,
                                   SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
                                   "file-transfer.entries");
}

static char *ftp_app_path_copy(const char *path)
{
    const size_t bytes = strlen(path) + 1U;
    char *copy = ftp_app_realloc(NULL, bytes);
    if (copy != NULL) memcpy(copy, path, bytes);
    return copy;
}

static void ftp_app_pane_clear(ftp_app_pane_t *pane)
{
    for (size_t i = 0; i < pane->listed_count; i++) solar_os_memory_free(pane->entries[i].name);
    solar_os_memory_free(pane->entries);
    solar_os_memory_free(pane->path);
    memset(pane, 0, sizeof(*pane));
}

static esp_err_t ftp_app_pane_add(ftp_app_pane_t *pane,
                                  const char *name,
                                  bool is_directory,
                                  bool parent,
                                  uint64_t size)
{
    if (pane->count == pane->capacity) {
        const size_t capacity = pane->capacity > 0 ? pane->capacity * 2U : 32U;
        if (capacity > SIZE_MAX / sizeof(*pane->entries)) return ESP_ERR_NO_MEM;
        ftp_app_entry_t *entries = ftp_app_realloc(
            pane->entries, capacity * sizeof(*entries));
        if (entries == NULL) return ESP_ERR_NO_MEM;
        pane->entries = entries;
        pane->capacity = capacity;
    }
    char *copy = ftp_app_path_copy(name);
    if (copy == NULL) return ESP_ERR_NO_MEM;
    pane->entries[pane->count++] = (ftp_app_entry_t){
        .name = copy, .size = size, .is_directory = is_directory, .parent = parent,
    };
    pane->listed_count = pane->count;
    return ESP_OK;
}

static int ftp_app_name_compare(const char *a, const char *b)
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

static int ftp_app_entry_compare(const void *a, const void *b)
{
    const ftp_app_entry_t *left = (const ftp_app_entry_t *)a;
    const ftp_app_entry_t *right = (const ftp_app_entry_t *)b;
    if (left->parent != right->parent) {
        return left->parent ? -1 : 1;
    }
    if (left->is_directory != right->is_directory) {
        return left->is_directory ? -1 : 1;
    }
    return ftp_app_name_compare(left->name, right->name);
}

/* Also supports appending to an existing full-size operation buffer. */
static size_t ftp_app_join_size(const char *directory, const char *name)
{
    const size_t length = strlen(directory);
    const bool separator = length != 0 && directory[length - 1U] != '/';
    return length + separator + strlen(name) + 1U;
}

static bool ftp_app_join(char *out, size_t capacity, const char *directory, const char *name)
{
    if (ftp_app_join_size(directory, name) > capacity) return false;
    size_t length = strlen(directory);
    if (out != directory) memcpy(out, directory, length);
    if (length != 0 && out[length - 1U] != '/') out[length++] = '/';
    strcpy(out + length, name);
    return true;
}

static esp_err_t ftp_app_join_alloc(const char *directory, const char *name, char **out)
{
    const size_t bytes = ftp_app_join_size(directory, name);
    *out = NULL;
    if (bytes > FTP_APP_PATH_MAX) return ESP_ERR_INVALID_SIZE;
    *out = ftp_app_realloc(NULL, bytes);
    if (*out == NULL) return ESP_ERR_NO_MEM;
    (void)ftp_app_join(*out, bytes, directory, name);
    return ESP_OK;
}

static size_t ftp_app_trimmed_path_len(const char *path)
{
    size_t len = path != NULL ? strlen(path) : 0U;
    while (len > 1U && path[len - 1U] == '/') {
        len--;
    }
    return len;
}

static bool ftp_app_paths_equal(const char *a, const char *b)
{
    const size_t a_len = ftp_app_trimmed_path_len(a);
    const size_t b_len = ftp_app_trimmed_path_len(b);
    return a != NULL && b != NULL && a_len == b_len &&
        strncmp(a, b, a_len) == 0;
}

static size_t ftp_app_parent_length(const char *path)
{
    size_t length = ftp_app_trimmed_path_len(path);
    while (length > 0U && path[length - 1U] != '/') length--;
    while (length > 1U && path[length - 1U] == '/') length--;
    return length;
}

static bool ftp_app_is_parent(const char *path, const char *parent)
{
    const size_t length = ftp_app_parent_length(path);
    return parent != NULL && (length == 0 ? strcmp(parent, ".") == 0 :
        length == ftp_app_trimmed_path_len(parent) && strncmp(path, parent, length) == 0);
}

static char *ftp_app_parent(const char *path)
{
    const size_t length = ftp_app_parent_length(path);
    if (length == 0) return ftp_app_path_copy(".");
    char *parent = ftp_app_realloc(NULL, length + 1U);
    if (parent != NULL) {
        memcpy(parent, path, length);
        parent[length] = '\0';
    }
    return parent;
}

static const char *ftp_app_basename(const char *path)
{
    const char *slash = path != NULL ? strrchr(path, '/') : NULL;
    return slash != NULL ? slash + 1 : path != NULL ? path : "";
}

static void ftp_app_preview(char *out, size_t capacity, const char *text)
{
    size_t bytes = strnlen(text, capacity - 1U);
    while (bytes > 0 && ((unsigned char)text[bytes] & 0xC0U) == 0x80U) bytes--;
    memcpy(out, text, bytes);
    out[bytes] = '\0';
}

/* Keep the complete listing behind the visible entries so toggling hidden
 * items needs no remote request. Worker listings remain unfiltered for
 * recursive transfers and deletion. Only foreground panes use this helper. */
static void ftp_app_filter_hidden(ftp_app_pane_t *pane)
{
    pane->count = 0;
    for (size_t i = 0; i < pane->listed_count; i++) {
        if (!ftp_app.show_hidden && !pane->entries[i].parent &&
            pane->entries[i].name[0] == '.') {
            pane->entries[i].selected = false;
            continue;
        }
        if (pane->count != i) {
            const ftp_app_entry_t entry = pane->entries[pane->count];
            pane->entries[pane->count] = pane->entries[i];
            pane->entries[i] = entry;
        }
        pane->count++;
    }
    if (pane->count > 1U) {
        qsort(pane->entries, pane->count, sizeof(pane->entries[0]), ftp_app_entry_compare);
    }
    if (pane->cursor >= pane->count) {
        pane->cursor = pane->count > 0 ? pane->count - 1U : 0;
    }
    if (pane->top >= pane->count) {
        pane->top = pane->cursor;
    }
}

static size_t ftp_app_selection_count(const ftp_app_pane_t *pane)
{
    size_t count = 0;
    for (size_t i = 0; i < pane->count; i++) {
        if (pane->entries[i].selected && !pane->entries[i].parent) {
            count++;
        }
    }
    return count;
}

static void ftp_app_preserve_selection(ftp_app_pane_t *pane,
                                       const ftp_app_pane_t *previous)
{
    if (!ftp_app_paths_equal(pane->path, previous->path)) {
        return;
    }
    for (size_t i = 0; i < pane->count; i++) {
        for (size_t j = 0; j < previous->count; j++) {
            if (previous->entries[j].selected && !pane->entries[i].parent &&
                pane->entries[i].is_directory == previous->entries[j].is_directory &&
                strcmp(pane->entries[i].name, previous->entries[j].name) == 0) {
                pane->entries[i].selected = true;
                break;
            }
        }
    }
}

static esp_err_t ftp_app_read_local(ftp_app_pane_t *pane, const char *path, char *child,
                                    bool browsing)
{
    DIR *directory = opendir(path);
    if (directory == NULL) return ESP_ERR_NOT_FOUND;

    esp_err_t err = ESP_OK;
    char *name = child + FTP_APP_PATH_MAX;
    int status = 0;
    while (err == ESP_OK &&
           (status = solar_os_storage_read_dir(directory, name, SOLAR_OS_STORAGE_FILENAME_UTF8_MAX, NULL)) > 0) {
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
        struct stat st;
        if (!ftp_app_join(child, FTP_APP_PATH_MAX, path, name)) {
            err = ESP_ERR_INVALID_SIZE;
        } else if (stat(child, &st) != 0) {
            err = ESP_FAIL;
        } else {
            const bool is_directory = S_ISDIR(st.st_mode);
            err = ftp_app_pane_add(pane, name, is_directory, false,
                                   is_directory ? 0U : (uint64_t)st.st_size);
            continue;
        }
        if (browsing) {
            pane->omitted++;
            err = ESP_OK;
        }
    }
    if (status < 0 && err == ESP_OK) err = errno == ENAMETOOLONG ? ESP_ERR_INVALID_SIZE : ESP_FAIL;
    closedir(directory);
    return err;
}

static esp_err_t ftp_app_load_local(ftp_app_pane_t *pane, const char *path)
{
    char *scratch = ftp_app_realloc(NULL, 2U * FTP_APP_PATH_MAX + SOLAR_OS_STORAGE_FILENAME_UTF8_MAX);
    if (scratch == NULL) return ESP_ERR_NO_MEM;
    esp_err_t err = solar_os_storage_normalize_path(path, scratch, FTP_APP_PATH_MAX);
    if (err == ESP_OK) {
        pane->path = ftp_app_path_copy(scratch);
        if (pane->path == NULL) err = ESP_ERR_NO_MEM;
    }
    if (err == ESP_OK && strcmp(pane->path, "/") != 0) {
        err = ftp_app_pane_add(pane, "..", true, true, 0);
    }
    if (err == ESP_OK) err = ftp_app_read_local(pane, pane->path, scratch + FTP_APP_PATH_MAX, true);
    solar_os_memory_free(scratch);
    if (err != ESP_OK) ftp_app_pane_clear(pane);
    return err;
}

typedef struct {
    ftp_app_pane_t *pane;
    const char *path;
    esp_err_t error;
} ftp_app_listing_t;

static bool ftp_app_remote_collect(const solar_os_remote_file_entry_t *entry, void *user)
{
    ftp_app_listing_t *listing = user;
    if (ftp_app_join_size(listing->path, entry->name) > FTP_APP_PATH_MAX) {
        listing->pane->omitted++;
        return true;
    }
    listing->error = ftp_app_pane_add(listing->pane, entry->name, entry->is_directory,
                                     false, entry->size);
    return listing->error == ESP_OK;
}

static esp_err_t ftp_app_read_remote(solar_os_remote_files_t *session,
                                     const char *path, ftp_app_pane_t *pane, bool browsing)
{
    ftp_app_listing_t listing = {.pane = pane, .path = path, .error = ESP_OK};
    size_t omitted = 0;
    const esp_err_t err =
        solar_os_remote_files_list(session, path, ftp_app_remote_collect, &listing, &omitted);
    pane->omitted += omitted;
    if (listing.error != ESP_OK) return listing.error;
    if (err == ESP_OK && !browsing && pane->omitted != 0) return ESP_ERR_INVALID_SIZE;
    return err;
}

static esp_err_t ftp_app_list_remote(solar_os_remote_files_t *session,
                                     const char *path, ftp_app_pane_t *pane)
{
    pane->path = ftp_app_path_copy(path);
    if (pane->path == NULL) return ESP_ERR_NO_MEM;
    esp_err_t err = strcmp(path, "/") != 0 ? ftp_app_pane_add(pane, "..", true, true, 0) : ESP_OK;
    if (err == ESP_OK) err = ftp_app_read_remote(session, path, pane, true);
    if (err != ESP_OK) ftp_app_pane_clear(pane);
    return err;
}

static bool ftp_app_work_add(uint64_t *total, uint64_t amount)
{
    if (total == NULL || amount > UINT64_MAX - *total) {
        return false;
    }
    *total += amount;
    return true;
}

static void ftp_app_worker_publish(ftp_app_worker_progress_t *progress,
                                   const char *path,
                                   bool total_known)
{
    if (progress == NULL || ftp_app.progress_events == NULL) {
        return;
    }
    ftp_app_progress_event_t event = {
        .done = progress->done,
        .total = progress->total,
        .total_known = total_known,
    };
    if (path != NULL) {
        const char *item = ftp_app_basename(path);
        ftp_app_preview(progress->item, sizeof(progress->item), item[0] != '\0' ? item : path);
    }
    strlcpy(event.item, progress->item, sizeof(event.item));
    (void)xQueueOverwrite(ftp_app.progress_events, &event);
}

static void ftp_app_transfer_progress(uint64_t bytes, void *user)
{
    ftp_app_worker_progress_t *progress = (ftp_app_worker_progress_t *)user;
    progress->done = bytes > UINT64_MAX - progress->file_base ?
        UINT64_MAX : progress->file_base + bytes;
    ftp_app_worker_publish(progress, NULL, true);
}

typedef enum {
    FTP_APP_TREE_MEASURE,
    FTP_APP_TREE_COPY,
    FTP_APP_TREE_DELETE,
} ftp_app_tree_action_t;

typedef struct ftp_app_tree_frame {
    struct ftp_app_tree_frame *parent;
    ftp_app_pane_t items;
    size_t next;
    size_t source_length;
    size_t destination_length;
} ftp_app_tree_frame_t;

static esp_err_t ftp_app_copy_item(solar_os_remote_files_t *session, bool remote_source,
                                  const char *source, const char *destination,
                                  bool directory, uint64_t size,
                                  ftp_app_worker_progress_t *progress)
{
    esp_err_t err;
    if (directory) {
        if (remote_source) {
            struct stat st;
            if (mkdir(destination, 0777) != 0 &&
                (errno != EEXIST || stat(destination, &st) != 0 || !S_ISDIR(st.st_mode))) {
                return ESP_FAIL;
            }
        } else {
            err = solar_os_remote_files_mkdir(session, destination);
            if (err != ESP_OK) {
                /* A failed mkdir is harmless when the destination already exists as a directory. */
                err = solar_os_remote_files_list(session, destination, NULL, NULL, NULL);
                if (err != ESP_OK) return err;
            }
        }
        progress->done++;
    } else {
        progress->file_base = progress->done;
        ftp_app_worker_publish(progress, source, true);
        err = remote_source ?
            solar_os_remote_files_download(session, source, destination, ftp_app_transfer_progress, progress) :
            solar_os_remote_files_upload(session, source, destination, ftp_app_transfer_progress, progress);
        if (err != ESP_OK) return err;
        progress->done = progress->file_base + size + 1U;
    }
    ftp_app_worker_publish(progress, source, true);
    return ESP_OK;
}

static esp_err_t ftp_app_delete_item(solar_os_remote_files_t *session, bool remote_source,
                                    const char *source, bool directory)
{
    if (remote_source) {
        return directory ? solar_os_remote_files_rmdir(session, source) :
            solar_os_remote_files_remove(session, source);
    }
    return (directory ? rmdir(source) : unlink(source)) == 0 ? ESP_OK : ESP_FAIL;
}

static void ftp_app_tree_pop(ftp_app_tree_frame_t **top)
{
    ftp_app_tree_frame_t *frame = *top;
    *top = frame->parent;
    ftp_app_pane_clear(&frame->items);
    solar_os_memory_free(frame);
}

/* Retain directory listings in heap frames and reuse the operation paths at
 * every depth. Delete directories only after all children succeed. */
static esp_err_t ftp_app_walk_tree(solar_os_remote_files_t *session,
                                  const ftp_app_request_t *request,
                                  ftp_app_tree_action_t action,
                                  ftp_app_worker_progress_t *progress)
{
    const bool remote_source = request->remote_source;
    const bool has_destination = action != FTP_APP_TREE_DELETE && request->destination != NULL;
    const size_t buffers = 1U + has_destination + !remote_source;
    const size_t name_bytes = remote_source ? 0U : SOLAR_OS_STORAGE_FILENAME_UTF8_MAX;
    char *source = ftp_app_realloc(NULL, buffers * FTP_APP_PATH_MAX + name_bytes);
    if (source == NULL) return ESP_ERR_NO_MEM;
    char *destination = has_destination ? source + FTP_APP_PATH_MAX : NULL;
    char *scratch = remote_source ? NULL : source + (buffers - 1U) * FTP_APP_PATH_MAX;
    strcpy(source, request->source);
    if (destination != NULL) strcpy(destination, request->destination);

    ftp_app_tree_frame_t *top = NULL;
    bool directory = request->is_directory;
    uint64_t size = request->size;
    esp_err_t err = ESP_OK;
    while (err == ESP_OK && !ftp_app.cancel_requested) {
        if (remote_source && destination != NULL &&
            (action == FTP_APP_TREE_MEASURE || (action == FTP_APP_TREE_COPY && directory))) {
            err = solar_os_storage_check_destination(destination);
            if (err != ESP_OK) break;
        }
        if (action == FTP_APP_TREE_MEASURE) {
            if ((!directory && !ftp_app_work_add(&progress->total, size)) ||
                !ftp_app_work_add(&progress->total, 1U)) err = ESP_ERR_INVALID_SIZE;
        } else if (action == FTP_APP_TREE_COPY) {
            err = ftp_app_copy_item(session, remote_source, source, destination, directory, size, progress);
        } else if (!directory) {
            err = ftp_app_delete_item(session, remote_source, source, false);
        }
        if (err == ESP_OK && directory) {
            ftp_app_tree_frame_t *frame = ftp_app_realloc(NULL, sizeof(*frame));
            if (frame == NULL) {
                err = ESP_ERR_NO_MEM;
            } else {
                *frame = (ftp_app_tree_frame_t){
                    .parent = top,
                    .source_length = strlen(source),
                    .destination_length = destination != NULL ? strlen(destination) : 0U,
                };
                top = frame;
                err = remote_source ? ftp_app_read_remote(session, source, &frame->items, false) :
                    ftp_app_read_local(&frame->items, source, scratch, false);
            }
        }

        bool next_item = false;
        while (err == ESP_OK && top != NULL && !ftp_app.cancel_requested) {
            source[top->source_length] = '\0';
            if (destination != NULL) destination[top->destination_length] = '\0';
            if (top->next == top->items.count) {
                if (action == FTP_APP_TREE_DELETE) {
                    err = ftp_app_delete_item(session, remote_source, source, true);
                }
                ftp_app_tree_pop(&top);
                continue;
            }

            const ftp_app_entry_t *item = &top->items.entries[top->next++];
            if (!ftp_app_join(source, FTP_APP_PATH_MAX, source, item->name) ||
                (destination != NULL && !ftp_app_join(destination, FTP_APP_PATH_MAX, destination, item->name))) {
                err = ESP_ERR_INVALID_SIZE;
                break;
            }
            directory = item->is_directory;
            size = item->size;
            next_item = true;
            break;
        }
        if (!next_item) break;
    }
    while (top != NULL) ftp_app_tree_pop(&top);
    solar_os_memory_free(source);
    return err == ESP_OK && ftp_app.cancel_requested ? ESP_ERR_INVALID_STATE : err;
}

static bool ftp_app_cancelled(void *user)
{
    const ftp_app_state_t *state = user;
    return state->cancel_requested;
}

static void ftp_app_worker(void *arg)
{
    solar_os_application_scope_t scope;
    solar_os_application_scope_enter(&scope, arg, NULL);
    ftp_app_state_t *state = ftp_app_current();
    solar_os_remote_files_t connection = {0};
    solar_os_remote_files_t *session = &connection;
    while (!ftp_app.cancel_requested) {
        ftp_app_request_t request;
        if (xQueueReceive(ftp_app.requests, &request, pdMS_TO_TICKS(100)) != pdTRUE) {
            continue;
        }
        if (request.kind == FTP_APP_WORK_STOP) {
            break;
        }
        ftp_app_result_t result = {.kind = request.kind, .error = ESP_OK};
        if (request.kind == FTP_APP_WORK_CONNECT && session->connection) {
            solar_os_remote_files_disconnect(session);
        }
        if (!session->connection && request.kind != FTP_APP_WORK_CONNECT) {
            result.error = ESP_ERR_INVALID_STATE;
            strlcpy(result.detail, "not connected", sizeof(result.detail));
        } else if (!session->connection) {
            const solar_os_remote_file_options_t options = {
                .host = ftp_app.host,
                .port = ftp_app.port,
                .username = ftp_app.username,
                .password = ftp_app.password,
                .timeout_ms = SOLAR_OS_REMOTE_FILE_TIMEOUT_MS,
                .error = result.detail,
                .error_len = sizeof(result.detail),
            };
            result.error = solar_os_remote_files_connect(session, state->transport->protocol,
                &options, ftp_app_cancelled, state);
        }
        ftp_app_worker_progress_t progress = {0};
        const bool transfer = request.kind == FTP_APP_WORK_COPY || request.kind == FTP_APP_WORK_MOVE;
        const bool deleting = request.kind == FTP_APP_WORK_DELETE;
        if (result.error == ESP_OK && (transfer || (deleting && request.is_directory))) {
            result.error = ftp_app_walk_tree(session, &request, FTP_APP_TREE_MEASURE, &progress);
        }
        if (result.error == ESP_OK && transfer) {
            ftp_app_worker_publish(&progress, request.source, true);
            result.error = ftp_app_walk_tree(session, &request, FTP_APP_TREE_COPY, &progress);
            if (result.error == ESP_OK && request.kind == FTP_APP_WORK_MOVE) {
                result.error = ftp_app_walk_tree(session, &request, FTP_APP_TREE_DELETE, &progress);
            }
        } else if (result.error == ESP_OK && deleting) {
            result.error = ftp_app_walk_tree(session, &request, FTP_APP_TREE_DELETE, &progress);
        } else if (result.error == ESP_OK && request.kind == FTP_APP_WORK_MKDIR) {
            if (request.remote_source) {
                result.error = solar_os_remote_files_mkdir(session, request.source);
            } else {
                result.error = solar_os_storage_check_destination(request.source);
                if (result.error == ESP_OK && mkdir(request.source, 0777) != 0) result.error = ESP_FAIL;
            }
        } else if (result.error == ESP_OK && request.kind == FTP_APP_WORK_VIEW) {
            result.view_path = ftp_app_path_copy(request.destination);
            result.error = result.view_path == NULL ? ESP_ERR_NO_MEM :
                solar_os_remote_files_download(session, request.source, result.view_path, NULL, NULL);
            if (result.error != ESP_OK) {
                solar_os_memory_free(result.view_path);
                result.view_path = NULL;
            }
        }
        result.operation_done = result.error == ESP_OK;
        if (result.error == ESP_OK && session->connection) {
            const char *remote_path = request.kind == FTP_APP_WORK_LIST ?
                request.source : request.remote_directory;
            result.error = ftp_app_list_remote(session, remote_path, &result.remote);
        }
        if (result.error == ESP_ERR_INVALID_SIZE) {
            strlcpy(result.detail, "name or path too long, or incomplete listing", sizeof(result.detail));
        } else if (result.error == ESP_FAIL && session->connection) {
            strlcpy(result.detail,
                    solar_os_remote_files_error(session),
                    sizeof(result.detail));
        }
        solar_os_memory_free(request.paths);
        (void)xQueueSend(ftp_app.results, &result, portMAX_DELAY);
    }
    solar_os_remote_files_disconnect(session);
    solar_os_application_scope_leave(&scope);
    state->worker_done = true;
    solar_os_task_delete(NULL);
}

static void ftp_app_set_message(const char *message)
{
    strlcpy(ftp_app.message, message != NULL ? message : "", sizeof(ftp_app.message));
}

static void ftp_app_format_size(uint64_t size, char *out, size_t out_len)
{
    if (size < 1024U) {
        snprintf(out, out_len, "%lluB", (unsigned long long)size);
    } else if (size < 1024U * 1024U) {
        snprintf(out, out_len, "%lluK", (unsigned long long)(size / 1024U));
    } else {
        snprintf(out, out_len, "%lluM", (unsigned long long)(size / (1024U * 1024U)));
    }
}

static void ftp_app_draw_list(ftp_app_pane_t *pane,
                              size_t index,
                              size_t row,
                              size_t col,
                              size_t height,
                              size_t width,
                              bool show_size)
{
    if (height == 0U) {
        return;
    }
    const bool active = ftp_app.active == index;
    if (pane->cursor < pane->top) {
        pane->top = pane->cursor;
    } else if (pane->cursor >= pane->top + height) {
        pane->top = pane->cursor - height + 1U;
    }
    for (size_t i = 0; i < height; i++) {
        const size_t item_index = pane->top + i;
        const size_t item_row = row + i;
        const uint8_t attr = active && item_index < pane->count && item_index == pane->cursor ?
            SOLAR_OS_TUI_ATTR_INVERSE : SOLAR_OS_TUI_ATTR_NORMAL;
        solar_os_tui_fill(&ftp_app.tui, item_row, col, 1U, width, ' ', attr);
        if (item_index >= pane->count) {
            continue;
        }
        const ftp_app_entry_t *entry = &pane->entries[item_index];
        (void)solar_os_tui_putch(&ftp_app.tui, item_row, col,
                                 entry->selected ? '*' : ' ', attr | SOLAR_OS_TUI_ATTR_BOLD);
        char size[12] = "";
        if (entry->is_directory && !entry->parent) {
            strlcpy(size, "<DIR>", sizeof(size));
        } else if (!entry->is_directory) {
            ftp_app_format_size(entry->size, size, sizeof(size));
        }
        const size_t name_width = show_size ? width - 10U : width - 1U;
        const uint8_t name_attr = entry->is_directory ? attr | SOLAR_OS_TUI_ATTR_BOLD : attr;
        solar_os_tui_write_cell(&ftp_app.tui, item_row, col + 1U,
                                name_width, entry->name, name_attr);
        if (entry->is_directory && !entry->parent) {
            const size_t cells = solar_os_tui_text_columns(&ftp_app.tui, entry->name, 0, strlen(entry->name));
            if (cells < name_width) {
                solar_os_tui_putch(&ftp_app.tui, item_row, col + 1U + cells, '/', name_attr);
            }
        }
        if (show_size) {
            solar_os_tui_write_cell(&ftp_app.tui, item_row,
                                    col + width - 8U, 8U, size, attr);
        }
    }
}

static void ftp_app_draw_omitted(const ftp_app_pane_t *pane, size_t row, size_t col, size_t width)
{
    if (pane->omitted == 0) return;
    char warning[24];
    snprintf(warning, sizeof(warning), " %u omitted", (unsigned)pane->omitted);
    if (strlen(warning) + 4U > width) {
        snprintf(warning, sizeof(warning), "!%u", (unsigned)pane->omitted);
    }
    const size_t len = strlen(warning);
    if (len <= width) {
        solar_os_tui_write_cell(&ftp_app.tui, row, col + width - len, len, warning,
                                SOLAR_OS_TUI_ATTR_BOLD);
    }
}

static void ftp_app_draw_pane(ftp_app_pane_t *pane,
                              size_t index,
                              size_t row,
                              size_t col,
                              size_t height,
                              size_t width)
{
    const uint8_t title_attr = ftp_app.active == index ?
        SOLAR_OS_TUI_ATTR_INVERSE | SOLAR_OS_TUI_ATTR_BOLD : SOLAR_OS_TUI_ATTR_BOLD;
    solar_os_tui_box(&ftp_app.tui, row, col, height, width, SOLAR_OS_TUI_ATTR_NORMAL);
    solar_os_tui_fill(&ftp_app.tui, row, col + 1U, 1U, width - 2U, ' ', title_attr);
    const size_t selected = ftp_app_selection_count(pane);
    size_t written = 0;
    if (selected > 0) {
        char label[32];
        snprintf(label, sizeof(label), "[%u selected] ", (unsigned)selected);
        written = strlen(label);
        solar_os_tui_write_cell(&ftp_app.tui, row, col + 2U, width - 4U, label, title_attr);
    }
    if (written < width - 4U) {
        solar_os_tui_write_cell(&ftp_app.tui, row, col + 2U + written,
                                width - 4U - written, pane->path, title_attr);
    }
    ftp_app_draw_omitted(pane, row, col + 2U, width - 4U);
    ftp_app_draw_list(pane, index, row + 1U, col + 1U, height - 2U, width - 2U, true);
}

static const char *ftp_app_progress_name(ftp_app_work_kind_t kind)
{
    return kind == FTP_APP_WORK_MOVE ? "move" : "copy";
}

static const char *ftp_app_progress_title(ftp_app_work_kind_t kind)
{
    return kind == FTP_APP_WORK_MOVE ? "Moving" : "Copying";
}

static void ftp_app_draw_progress(size_t rows, size_t cols)
{
    if (!ftp_app.progress.active || rows < 4U || cols < 12U) {
        return;
    }
    const size_t height = solar_os_tui_screen_content_rows(&ftp_app.tui, 1U, 2U);
    const solar_os_tui_rect_t bounds = {
        .row = rows > 2U ? 1U : 0U,
        .col = 0U,
        .height = rows > 2U ? height : rows,
        .width = cols,
    };
    solar_os_tui_rect_t popup = {0};
    char text[FTP_APP_PROGRESS_NAME_MAX + 24U];
    snprintf(text,
             sizeof(text),
             "%s %s",
             ftp_app.progress.total_known ? "Transferring" : "Preparing",
             ftp_app.progress.item);
    if (solar_os_tui_text_popup(&ftp_app.tui,
                                &bounds,
                                ftp_app_progress_title(ftp_app.progress.kind),
                                text,
                                &popup) != ESP_OK ||
        popup.height <= 2U || popup.width <= 4U) {
        return;
    }
    (void)solar_os_tui_progress_bar(&ftp_app.tui,
                                    popup.row + popup.height - 2U,
                                    popup.col + 2U,
                                    popup.width - 4U,
                                    ftp_app_progress_name(ftp_app.progress.kind),
                                    ftp_app.progress.done,
                                    ftp_app.progress.total,
                                    ftp_app.progress.total_known);
}

static char *ftp_app_connection_value(ftp_app_connect_field_t field,
                                      size_t *capacity,
                                      const char **label,
                                      bool *masked)
{
    if (capacity == NULL || label == NULL || masked == NULL) {
        return NULL;
    }
    *masked = false;
    switch (field) {
    case FTP_APP_CONNECT_HOST:
        *capacity = sizeof(ftp_app.connection.host);
        *label = "Host:     ";
        return ftp_app.connection.host;
    case FTP_APP_CONNECT_PORT:
        *capacity = sizeof(ftp_app.connection.port);
        *label = "Port:     ";
        return ftp_app.connection.port;
    case FTP_APP_CONNECT_USER:
        *capacity = sizeof(ftp_app.connection.username);
        *label = "User:     ";
        return ftp_app.connection.username;
    case FTP_APP_CONNECT_PASSWORD:
        *capacity = sizeof(ftp_app.connection.password);
        *label = "Password: ";
        *masked = true;
        return ftp_app.connection.password;
    case FTP_APP_CONNECT_REMOTE:
        *capacity = FTP_APP_PATH_MAX;
        *label = "Remote:   ";
        return ftp_app.connection.remote_path;
    default:
        return NULL;
    }
}

static void ftp_app_draw_connection_field(size_t row,
                                          size_t col,
                                          size_t width,
                                          size_t index)
{
    size_t capacity = 0U;
    const char *label = NULL;
    bool masked = false;
    char *value = ftp_app_connection_value((ftp_app_connect_field_t)index,
                                            &capacity,
                                            &label,
                                            &masked);
    (void)capacity;
    if (value == NULL) {
        return;
    }
    const bool active = index == (size_t)ftp_app.connection.field;
    (void)solar_os_tui_draw_input_ex(&ftp_app.tui,
                                     row,
                                     col,
                                     width,
                                     label,
                                     value,
                                     &ftp_app.connection.input[index],
                                     active ? SOLAR_OS_TUI_ATTR_INVERSE :
                                         SOLAR_OS_TUI_ATTR_NORMAL,
                                     masked);
}

static void ftp_app_draw_connection(size_t rows, size_t cols)
{
    if (ftp_app.input_mode != FTP_APP_INPUT_CONNECT) {
        return;
    }
    if (rows < 8U || cols < 32U) {
        solar_os_tui_clear(&ftp_app.tui);
        const ftp_app_connect_field_t field = ftp_app.connection.field;
        size_t capacity = 0U;
        const char *label = NULL;
        bool masked = false;
        const char *value = ftp_app_connection_value(field, &capacity, &label, &masked);
        if (value == NULL) {
            return;
        }
        char title[24];
        snprintf(title, sizeof(title), "%u/%u %.*s", (unsigned)field + 1U,
                 (unsigned)FTP_APP_CONNECT_FIELD_COUNT, (int)strcspn(label, ":"), label);
        solar_os_tui_write_cell(&ftp_app.tui, 0, 0, cols, title, SOLAR_OS_TUI_ATTR_INVERSE);
        if (rows >= 3U) {
            const char *hint = cols >= 16U ? "Tab  Enter  Esc" : "Tab Enter";
            solar_os_tui_write_cell(&ftp_app.tui, 2U, 0, cols,
                                    rows == 3U && ftp_app.message[0] != '\0' ? ftp_app.message : hint,
                                    SOLAR_OS_TUI_ATTR_BOLD);
        }
        if (rows >= 4U && ftp_app.message[0] != '\0') {
            solar_os_tui_write_cell(&ftp_app.tui, 3U, 0, cols, ftp_app.message, SOLAR_OS_TUI_ATTR_BOLD);
        }
        (void)solar_os_tui_draw_input_ex(&ftp_app.tui, 1U, 0, cols, "", value,
            &ftp_app.connection.input[field], SOLAR_OS_TUI_ATTR_NORMAL, masked);
        return;
    }
    const size_t width = cols > 62U ? 60U : cols - 2U;
    const size_t height = 8U;
    const size_t row = (rows - height) / 2U;
    const size_t col = (cols - width) / 2U;
    char title[24];
    snprintf(title, sizeof(title), "%s connection", ftp_app.transport->label);
    solar_os_tui_box(&ftp_app.tui,
                     row,
                     col,
                     height,
                     width,
                     SOLAR_OS_TUI_ATTR_BOLD);
    solar_os_tui_write_cell(&ftp_app.tui,
                            row,
                            col + 2U,
                            width - 4U,
                            title,
                            SOLAR_OS_TUI_ATTR_INVERSE | SOLAR_OS_TUI_ATTR_BOLD);
    for (size_t index = 0; index < FTP_APP_CONNECT_FIELD_COUNT; index++) {
        ftp_app_draw_connection_field(row + 1U + index,
                                      col + 2U,
                                      width - 4U,
                                      index);
    }
    solar_os_tui_write_cell(&ftp_app.tui,
                            row + height - 2U,
                            col + 2U,
                            width - 4U,
                            "Tab field  Enter connect  Esc cancel",
                            SOLAR_OS_TUI_ATTR_BOLD);
    const size_t active = (size_t)ftp_app.connection.field;
    ftp_app_draw_connection_field(row + 1U + active,
                                  col + 2U,
                                  width - 4U,
                                  active);
}

static void ftp_app_draw_operation_help(size_t cols)
{
    static const char help[] =
        "F2 Connect F3 View F5 Copy F6 Move F7 mKdir F8 Delete Alt+S Search Space Select";
    static const struct {
        const char *label;
        size_t offset;
    } mnemonics[] = {
        {"Connect", 2U},
        {"View", 0U},
        {"Copy", 0U},
        {"Move", 0U},
        {"mKdir", 1U},
        {"Delete", 0U},
        {"Search", 0U},
    };
    solar_os_tui_draw_help(&ftp_app.tui, help);
    if (!solar_os_tui_screen_fullscreen(&ftp_app.tui)) {
        const size_t help_row = solar_os_tui_rows(&ftp_app.tui) - 1U;
        for (size_t index = 0;
             index < sizeof(mnemonics) / sizeof(mnemonics[0]);
             index++) {
            const char *label = strstr(help, mnemonics[index].label);
            const size_t col = label != NULL ?
                (size_t)(label - help) + mnemonics[index].offset : cols;
            if (col < cols) {
                (void)solar_os_tui_putch(&ftp_app.tui,
                                         help_row,
                                         col,
                                         help[col],
                                         SOLAR_OS_TUI_ATTR_INVERSE |
                                             SOLAR_OS_TUI_ATTR_BOLD);
            }
        }
    }
}

static bool ftp_app_compact(size_t rows, size_t cols)
{
    return rows < 6U || cols < FTP_APP_PANEL_MIN_WIDTH * 2U;
}

static size_t ftp_app_list_rows(size_t rows, size_t cols)
{
    const bool input_active = ftp_app.input_mode != FTP_APP_INPUT_NONE;
    size_t reserved = 5U;
    if (ftp_app_compact(rows, cols)) {
        reserved = 1U + (input_active || ftp_app.message[0] != '\0' || ftp_app.progress.active);
    } else if (solar_os_tui_screen_fullscreen(&ftp_app.tui)) {
        reserved = 3U + input_active;
    }
    return rows > reserved ? rows - reserved : 0U;
}

static void ftp_app_draw_message(size_t row, size_t cols, bool compact)
{
    if (ftp_app.input_mode == FTP_APP_INPUT_MKDIR || ftp_app.input_mode == FTP_APP_INPUT_SEARCH) {
        const bool search = ftp_app.input_mode == FTP_APP_INPUT_SEARCH;
        const char *label = search ? "search: " : "mkdir: ";
        const char *value = search ? solar_os_file_search_input(&ftp_app.search[ftp_app.active]) : ftp_app.directory_input;
        solar_os_tui_input_state_t viewport = {.cursor = strlen(value)};
        (void)solar_os_tui_draw_input(&ftp_app.tui, row, 0, cols, label, value,
                                      search ? &viewport : &ftp_app.create_input, SOLAR_OS_TUI_ATTR_NORMAL);
    } else if (compact && ftp_app.input_mode == FTP_APP_INPUT_DELETE) {
        const size_t selected = ftp_app_selection_count(&ftp_app.panes[ftp_app.active]);
        char prompt[24];
        snprintf(prompt, sizeof(prompt), "y/N del %u?", (unsigned)(selected ? selected : 1U));
        solar_os_tui_write_cell(&ftp_app.tui, row, 0, cols, prompt, SOLAR_OS_TUI_ATTR_BOLD);
    } else if (compact && ftp_app.progress.active) {
        solar_os_tui_progress_bar(&ftp_app.tui, row, 0, cols,
            ftp_app_progress_name(ftp_app.progress.kind), ftp_app.progress.done,
            ftp_app.progress.total, ftp_app.progress.total_known);
    } else {
        solar_os_tui_write_cell(&ftp_app.tui, row, 0, cols, ftp_app.message,
                                ftp_app.input_mode == FTP_APP_INPUT_DELETE ?
                                    SOLAR_OS_TUI_ATTR_BOLD : SOLAR_OS_TUI_ATTR_NORMAL);
    }
}

static void ftp_app_draw_compact(size_t rows, size_t cols)
{
    const bool remote = ftp_app.active != 0U;
    ftp_app_pane_t *pane = &ftp_app.panes[ftp_app.active];
    const char *label = remote ? "Remote " : "Local ";
    const size_t label_width = strlen(label);
    solar_os_tui_write_cell(&ftp_app.tui, 0, 0, cols, label, SOLAR_OS_TUI_ATTR_INVERSE);
    if (cols > label_width) {
        solar_os_tui_write_cell(&ftp_app.tui, 0, label_width, cols - label_width,
                                remote && !ftp_app.connected ? "off" : pane->path,
                                SOLAR_OS_TUI_ATTR_INVERSE);
    }
    const size_t visible = ftp_app_list_rows(rows, cols);
    ftp_app_draw_omitted(pane, 0, 0, cols);
    ftp_app_draw_list(pane, ftp_app.active, 1U, 0, visible, cols, false);
    if (1U + visible < rows) {
        ftp_app_draw_message(rows - 1U, cols, true);
    } else if (remote && !ftp_app.connected) {
        solar_os_tui_write_cell(&ftp_app.tui, 1U, 0, cols, "F2 setup",
                                SOLAR_OS_TUI_ATTR_NORMAL);
    }
}

static void ftp_app_render(void)
{
    const size_t rows = solar_os_tui_rows(&ftp_app.tui);
    const size_t cols = solar_os_tui_cols(&ftp_app.tui);
    solar_os_tui_set_cursor_visible(&ftp_app.tui,
                                    ftp_app.input_mode == FTP_APP_INPUT_MKDIR ||
                                        ftp_app.input_mode == FTP_APP_INPUT_CONNECT ||
                                        ftp_app.input_mode == FTP_APP_INPUT_SEARCH);
    solar_os_tui_clear(&ftp_app.tui);
    if (rows < 2U || cols < 4U) {
        solar_os_tui_draw_too_small(&ftp_app.tui, ftp_app.transport->name);
        solar_os_tui_refresh(&ftp_app.tui);
        return;
    }
    if (ftp_app_compact(rows, cols)) {
        if (ftp_app.input_mode == FTP_APP_INPUT_CONNECT) {
            ftp_app_draw_connection(rows, cols);
        } else {
            ftp_app_draw_compact(rows, cols);
        }
        solar_os_tui_refresh(&ftp_app.tui);
        return;
    }
    char title[FTP_APP_MESSAGE_MAX];
    if (ftp_app.connected) {
        snprintf(title,
                 sizeof(title),
                 "%s %s:%u  %s  hidden:%s  Tab switch  q quit",
                 ftp_app.transport->name,
                 ftp_app.host,
                 (unsigned)ftp_app.port,
                 ftp_app.username,
                 ftp_app.show_hidden ? "on" : "off");
    } else {
        snprintf(title,
                 sizeof(title),
                 "%s disconnected  hidden:%s  F2 connect  q quit",
                 ftp_app.transport->name,
                 ftp_app.show_hidden ? "on" : "off");
    }
    solar_os_tui_fill(&ftp_app.tui, 0, 0, 1, cols, ' ',
                      SOLAR_OS_TUI_ATTR_INVERSE | SOLAR_OS_TUI_ATTR_BOLD);
    solar_os_tui_write_cell(&ftp_app.tui, 0, 0, cols, title,
                            SOLAR_OS_TUI_ATTR_INVERSE | SOLAR_OS_TUI_ATTR_BOLD);
    const size_t left_width = cols / 2U;
    const size_t footer_rows = solar_os_tui_screen_fullscreen(&ftp_app.tui) ?
        (ftp_app.input_mode != FTP_APP_INPUT_NONE ? 1U : 0U) : 2U;
    const size_t pane_height = rows > 1U + footer_rows ?
        rows - 1U - footer_rows : 1U;
    ftp_app_draw_pane(&ftp_app.panes[0], 0, 1, 0, pane_height, left_width);
    ftp_app_draw_pane(&ftp_app.panes[1], 1, 1, left_width,
                      pane_height, cols - left_width);
    const size_t message_row = rows - (solar_os_tui_screen_fullscreen(&ftp_app.tui) ? 1U : 2U);
    if (solar_os_tui_screen_fullscreen(&ftp_app.tui) &&
        ftp_app.input_mode == FTP_APP_INPUT_NONE) {
        solar_os_tui_draw_footer(&ftp_app.tui, ftp_app.message, NULL);
        ftp_app_draw_progress(rows, cols);
        solar_os_tui_refresh(&ftp_app.tui);
        return;
    }
    ftp_app_draw_message(message_row, cols, false);
    ftp_app_draw_operation_help(cols);
    ftp_app_draw_progress(rows, cols);
    ftp_app_draw_connection(rows, cols);
    solar_os_tui_refresh(&ftp_app.tui);
}

static ftp_app_entry_t *ftp_app_selected(void)
{
    ftp_app_pane_t *pane = &ftp_app.panes[ftp_app.active];
    return pane->cursor < pane->count ? &pane->entries[pane->cursor] : NULL;
}

static esp_err_t ftp_app_selected_path(char **path)
{
    ftp_app_pane_t *pane = &ftp_app.panes[ftp_app.active];
    const ftp_app_entry_t *entry = ftp_app_selected();
    *path = NULL;
    if (entry == NULL) return ESP_ERR_NOT_FOUND;
    if (entry->parent) {
        *path = ftp_app_parent(pane->path);
        return *path != NULL ? ESP_OK : ESP_ERR_NO_MEM;
    }
    return ftp_app_join_alloc(pane->path, entry->name, path);
}

static void ftp_app_toggle_selection(ftp_app_pane_t *pane)
{
    ftp_app_entry_t *entry = ftp_app_selected();
    if (entry == NULL || entry->parent) {
        ftp_app_set_message("select: no file selected");
        return;
    }
    entry->selected = !entry->selected;
    char message[FTP_APP_MESSAGE_MAX];
    snprintf(message, sizeof(message), "%u selected", (unsigned)ftp_app_selection_count(pane));
    ftp_app_set_message(message);
    if (pane->cursor + 1U < pane->count) {
        pane->cursor++;
    }
}

static bool ftp_app_submit(const ftp_app_request_t *request, const char *message)
{
    if (ftp_app.busy) return false;
    ftp_app_request_t copy = *request;
    const char **fields[] = {&copy.source, &copy.destination, &copy.remote_directory};
    size_t bytes = 0;
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
        if (*fields[i] != NULL) bytes += strlen(*fields[i]) + 1U;
    }
    copy.paths = ftp_app_realloc(NULL, bytes);
    if (copy.paths == NULL) {
        ftp_app_set_message("no memory for transfer paths");
        return false;
    }
    char *cursor = copy.paths;
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
        if (*fields[i] != NULL) {
            const size_t length = strlen(*fields[i]) + 1U;
            memcpy(cursor, *fields[i], length);
            *fields[i] = cursor;
            cursor += length;
        }
    }
    if (xQueueSend(ftp_app.requests, &copy, 0) != pdTRUE) {
        solar_os_memory_free(copy.paths);
        snprintf(ftp_app.message, sizeof(ftp_app.message), "%s worker is busy", ftp_app.transport->label);
        return false;
    }
    ftp_app.busy = true;
    ftp_app_set_message(message);
    return true;
}

static void ftp_app_batch_clear(void)
{
    for (size_t i = 0; i < ftp_app.batch_count; i++) {
        solar_os_memory_free((void *)ftp_app.batch_requests[i].source);
        solar_os_memory_free((void *)ftp_app.batch_requests[i].destination);
    }
    solar_os_memory_free(ftp_app.batch_requests);
    ftp_app.batch_requests = NULL;
    ftp_app.batch_count = 0;
    ftp_app.batch_next = 0;
}

static bool ftp_app_batch_continue(void)
{
    if (ftp_app.batch_next >= ftp_app.batch_count) {
        return false;
    }
    ftp_app_request_t request = ftp_app.batch_requests[ftp_app.batch_next];
    request.remote_directory = ftp_app.panes[1].path;
    const bool transfer = request.kind != FTP_APP_WORK_DELETE;
    if (!ftp_app_submit(&request, transfer ? "transferring..." : "deleting...")) {
        return false;
    }
    ftp_app.batch_next++;
    memset(&ftp_app.progress, 0, sizeof(ftp_app.progress));
    ftp_app.progress.active = transfer;
    ftp_app.progress.kind = request.kind;
    ftp_app_preview(ftp_app.progress.item, sizeof(ftp_app.progress.item), ftp_app_basename(request.source));
    return true;
}

static void ftp_app_batch_complete_item(void)
{
    const ftp_app_request_t *request = &ftp_app.batch_requests[ftp_app.batch_next - 1U];
    ftp_app_pane_t *pane = &ftp_app.panes[request->remote_source ? 1 : 0];
    if (!ftp_app_is_parent(request->source, pane->path)) return;
    for (size_t i = 0; i < pane->count; i++) {
        if (strcmp(pane->entries[i].name, ftp_app_basename(request->source)) == 0) {
            pane->entries[i].selected = false;
            break;
        }
    }
}

/* Snapshot the entire selection before starting work: listing refreshes and
 * cursor changes must never change the remaining sources or destinations. */
static void ftp_app_begin_operation(ftp_app_work_kind_t kind)
{
    ftp_app_pane_t *pane = &ftp_app.panes[ftp_app.active];
    const size_t selected = ftp_app_selection_count(pane);
    const ftp_app_entry_t *current = ftp_app_selected();
    if (selected == 0 && (current == NULL || current->parent)) {
        ftp_app_set_message("select a file or directory");
        return;
    }
    const size_t count = selected > 0 ? selected : 1U;
    if (count > SIZE_MAX / sizeof(ftp_app_request_t)) {
        ftp_app_set_message("too many selected items");
        return;
    }
    ftp_app_request_t *requests = ftp_app_realloc(NULL, count * sizeof(*requests));
    if (requests == NULL) {
        ftp_app_set_message("no memory for selected items");
        return;
    }
    ftp_app.batch_requests = requests;
    for (size_t i = 0; i < pane->count; i++) {
        const ftp_app_entry_t *entry = &pane->entries[i];
        if (entry->parent || (selected > 0 ? !entry->selected : i != pane->cursor)) continue;
        char *source = NULL;
        char *destination = NULL;
        esp_err_t err = ftp_app_join_alloc(pane->path, entry->name, &source);
        if (err == ESP_OK && kind != FTP_APP_WORK_DELETE) {
            err = ftp_app_join_alloc(ftp_app.panes[ftp_app.active ^ 1U].path, entry->name, &destination);
        }
        requests[ftp_app.batch_count++] = (ftp_app_request_t){
            .kind = kind,
            .remote_source = ftp_app.active == 1,
            .is_directory = entry->is_directory,
            .size = entry->size,
            .source = source,
            .destination = destination,
        };
        if (err != ESP_OK) {
            ftp_app_batch_clear();
            ftp_app_set_message(esp_err_to_name(err));
            return;
        }
    }
    if (!ftp_app_batch_continue()) {
        ftp_app_batch_clear();
    }
}

static const char *ftp_app_default_viewer(solar_os_context_t *ctx, const char *path)
{
    const solar_os_app_registry_entry_t *entry = solar_os_app_registry_find_opener(path);
    const bool port = solar_os_shell_io_kind(solar_os_context_shell_io(ctx)) ==
        SOLAR_OS_SHELL_IO_KIND_PORT;
    if (entry != NULL && !(port && strcmp(entry->name, "web") == 0)) {
        return entry->name;
    }
    return solar_os_app_registry_find("less") != NULL ? "less" : "edit";
}

static void ftp_app_view_local(solar_os_context_t *ctx, const char *path)
{
    const char *name = ftp_app_default_viewer(ctx, path);
    const solar_os_app_registry_entry_t *entry = solar_os_app_registry_find(name);
    if (entry == NULL || entry->app == NULL) {
        ftp_app_set_message("viewer not available");
        return;
    }
    char *argv[] = {(char *)name, (char *)path};
    const esp_err_t err = solar_os_context_request_launch_ex(ctx,
                                                             entry->app,
                                                             2,
                                                             argv,
                                                             SOLAR_OS_LAUNCH_CHILD_RETURN);
    if (err != ESP_OK) {
        ftp_app_set_message(esp_err_to_name(err));
    }
}

static void ftp_app_restore_position(ftp_app_pane_t *pane,
                                     size_t cursor,
                                     size_t top)
{
    if (pane->count == 0) {
        pane->cursor = 0;
        pane->top = 0;
        return;
    }
    pane->cursor = cursor < pane->count ? cursor : pane->count - 1U;
    pane->top = top < pane->count ? top : pane->count - 1U;
}

static void ftp_app_select_child_path(ftp_app_pane_t *pane,
                                      const char *child_path)
{
    const size_t length = ftp_app_trimmed_path_len(child_path);
    for (size_t i = 0; i < pane->count; i++) {
        const ftp_app_entry_t *entry = &pane->entries[i];
        const size_t bytes = strlen(entry->name);
        if (!entry->parent && entry->is_directory && bytes <= length &&
            (length == bytes || child_path[length - bytes - 1U] == '/') &&
            strncmp(child_path + length - bytes, entry->name, bytes) == 0) {
            pane->cursor = i;
            return;
        }
    }
}

static void ftp_app_replace_pane(ftp_app_pane_t *pane, ftp_app_pane_t replacement, bool preserve)
{
    ftp_app_pane_t previous = *pane;
    *pane = replacement;
    ftp_app_filter_hidden(pane);
    if (previous.path != NULL && ftp_app_paths_equal(previous.path, pane->path)) {
        if (preserve) ftp_app_preserve_selection(pane, &previous);
        ftp_app_restore_position(pane, previous.cursor, previous.top);
    } else if (previous.path != NULL && ftp_app_is_parent(previous.path, pane->path)) {
        ftp_app_select_child_path(pane, previous.path);
    }
    ftp_app_pane_clear(&previous);
}

static esp_err_t ftp_app_change_local_dir(ftp_app_pane_t *pane, const char *path)
{
    ftp_app_pane_t replacement = {0};
    const esp_err_t err = ftp_app_load_local(&replacement, path);
    if (err == ESP_OK) ftp_app_replace_pane(pane, replacement, true);
    return err;
}

static esp_err_t ftp_app_refresh_local(void)
{
    ftp_app_pane_t *pane = &ftp_app.panes[0];
    return ftp_app_change_local_dir(pane, pane->path);
}

static void ftp_app_view_cleanup(char *path)
{
    if (path == NULL) return;
    (void)unlink(path);
    solar_os_memory_free(path);
}

static void ftp_app_poll(solar_os_context_t *ctx)
{
    bool redraw = false;
    ftp_app_progress_event_t progress;
    if (ftp_app.progress_events != NULL &&
        xQueueReceive(ftp_app.progress_events, &progress, 0) == pdTRUE) {
        ftp_app.progress.done = progress.done;
        ftp_app.progress.total = progress.total;
        ftp_app.progress.total_known = progress.total_known;
        strlcpy(ftp_app.progress.item,
                progress.item,
                sizeof(ftp_app.progress.item));
        redraw = true;
    }
    ftp_app_result_t result;
    while (ftp_app.results != NULL && xQueueReceive(ftp_app.results, &result, 0) == pdTRUE) {
        ftp_app.busy = false;
        ftp_app.progress.active = false;
        if (ftp_app.batch_requests != NULL && result.operation_done) {
            ftp_app_batch_complete_item();
        }
        if (result.error == ESP_OK) {
            if (result.kind == FTP_APP_WORK_CONNECT) {
                ftp_app.connected = true;
            }
            ftp_app_replace_pane(&ftp_app.panes[1], result.remote, result.kind != FTP_APP_WORK_CONNECT);
            (void)ftp_app_refresh_local();
            ftp_app_set_message(result.kind == FTP_APP_WORK_CONNECT ? "connected" : "done");
            if (result.view_path != NULL) {
                ftp_app_view_cleanup(ftp_app.temporary_view);
                ftp_app.temporary_view = result.view_path;
                ftp_app_view_local(ctx, result.view_path);
            }
        } else {
            if (result.kind == FTP_APP_WORK_CONNECT) {
                ftp_app.connected = false;
            }
            ftp_app_pane_clear(&result.remote);
            ftp_app_view_cleanup(result.view_path);
            if (result.kind == FTP_APP_WORK_CONNECT &&
                result.error == ESP_ERR_INVALID_CRC) {
                ftp_app_begin_connection();
                ftp_app.connection.field = FTP_APP_CONNECT_PASSWORD;
                ftp_app_set_message("authentication failed; enter password");
                redraw = true;
                continue;
            }
            ftp_app_set_message(result.detail[0] != '\0' ?
                                    result.detail : esp_err_to_name(result.error));
        }
        if (ftp_app.batch_requests != NULL &&
            (result.error != ESP_OK || !ftp_app_batch_continue())) {
            ftp_app_batch_clear();
        }
        redraw = true;
    }
    if (redraw) {
        ftp_app_render();
    }
}

static void ftp_app_open_selected(void)
{
    ftp_app_entry_t *entry = ftp_app_selected();
    if (entry == NULL || !entry->is_directory) {
        return;
    }
    char *path = NULL;
    const esp_err_t err = ftp_app_selected_path(&path);
    if (err != ESP_OK) {
        ftp_app_set_message(esp_err_to_name(err));
        return;
    }
    if (ftp_app.active == 0) {
        if (ftp_app_change_local_dir(&ftp_app.panes[0], path) != ESP_OK) {
            ftp_app_set_message("cannot open local directory");
        }
    } else {
        const ftp_app_request_t request = {.kind = FTP_APP_WORK_LIST, .source = path};
        (void)ftp_app_submit(&request, "loading remote directory...");
    }
    solar_os_memory_free(path);
}

static void ftp_app_transfer(bool move)
{
    ftp_app_begin_operation(move ? FTP_APP_WORK_MOVE : FTP_APP_WORK_COPY);
}

static void ftp_app_delete(void)
{
    ftp_app.input_mode = FTP_APP_INPUT_NONE;
    ftp_app_begin_operation(FTP_APP_WORK_DELETE);
}

static void ftp_app_create_directory(void)
{
    const char *name = ftp_app.directory_input;
    if (name[0] == '\0' || strchr(name, '/') || strchr(name, '\\') ||
        strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
        ftp_app_set_message("enter one directory name");
        return;
    }
    char *path = NULL;
    const esp_err_t err = ftp_app_join_alloc(ftp_app.panes[ftp_app.active].path, name, &path);
    if (err != ESP_OK) {
        ftp_app_set_message(esp_err_to_name(err));
        return;
    }
    const ftp_app_request_t request = {
        .kind = FTP_APP_WORK_MKDIR,
        .remote_source = ftp_app.active == 1,
        .source = path,
        .remote_directory = ftp_app.panes[1].path,
    };
    if (ftp_app_submit(&request, "creating directory...")) {
        ftp_app.input_mode = FTP_APP_INPUT_NONE;
        solar_os_memory_free(ftp_app.directory_input);
        ftp_app.directory_input = NULL;
    }
    solar_os_memory_free(path);
}

static bool ftp_app_parse_port(const char *text, uint16_t *port)
{
    char *end = NULL;
    const unsigned long value = strtoul(text, &end, 10);
    if (end == text || *end != '\0' || value == 0 || value > UINT16_MAX) {
        return false;
    }
    *port = (uint16_t)value;
    return true;
}

static esp_err_t ftp_app_temporary_view_path(const char *name, char **out)
{
    const char *extension = strrchr(name, '.');
    if (extension == NULL || extension == name || strlen(extension) > 24U) extension = "";
    for (size_t attempt = 0; attempt < 256U; attempt++) {
        char temporary_name[48];
        snprintf(temporary_name, sizeof(temporary_name), ".%s-view-%" PRIu32 "%s",
                 ftp_app.transport->name, ++ftp_app.temporary_serial, extension);
        const esp_err_t err = ftp_app_join_alloc(ftp_app.panes[0].path, temporary_name, out);
        if (err != ESP_OK) return err;
        struct stat info;
        if (stat(*out, &info) != 0 && errno == ENOENT) return ESP_OK;
        solar_os_memory_free(*out);
        *out = NULL;
    }
    return ESP_ERR_INVALID_STATE;
}

static bool ftp_app_parse_sftp_target(const char *target, char *remote_path)
{
    if (target == NULL || target[0] == '\0' || remote_path == NULL) {
        return false;
    }
    const char *colon = strchr(target, ':');
    const size_t authority_len = colon != NULL ?
        (size_t)(colon - target) : strlen(target);
    if (authority_len == 0U ||
        authority_len >= sizeof(ftp_app.username) + sizeof(ftp_app.host) + 1U ||
        (colon != NULL &&
         (colon[1] == '\0' || strlen(colon + 1) >= FTP_APP_PATH_MAX))) {
        return false;
    }
    char authority[sizeof(ftp_app.username) + sizeof(ftp_app.host) + 1U];
    memcpy(authority, target, authority_len);
    authority[authority_len] = '\0';

    char *host = authority;
    char *at = strchr(authority, '@');
    if (at != NULL) {
        if (at == authority || at[1] == '\0' || strchr(at + 1, '@') != NULL) {
            return false;
        }
        *at = '\0';
        host = at + 1;
        if (strlen(authority) >= sizeof(ftp_app.username)) {
            return false;
        }
        strlcpy(ftp_app.username, authority, sizeof(ftp_app.username));
    }
    if (strlen(host) >= sizeof(ftp_app.host)) {
        return false;
    }
    strlcpy(ftp_app.host, host, sizeof(ftp_app.host));
    if (colon != NULL) {
        strlcpy(remote_path, colon + 1, FTP_APP_PATH_MAX);
    }
    return ftp_app.host[0] != '\0' && ftp_app.username[0] != '\0';
}

static esp_err_t ftp_app_parse_args(solar_os_context_t *ctx,
                                    char *local_path,
                                    char *remote_path,
                                    bool *connect_immediately)
{
    const int argc = solar_os_context_argc(ctx);
    if (local_path == NULL || remote_path == NULL || connect_immediately == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    const bool secure = ftp_app.transport->protocol == SOLAR_OS_REMOTE_FILE_SFTP;
    if (secure) {
        solar_os_identity_get_user(ftp_app.username, sizeof(ftp_app.username));
        ftp_app.password[0] = '\0';
    } else {
        strlcpy(ftp_app.username, "anonymous", sizeof(ftp_app.username));
        strlcpy(ftp_app.password, "solaros@", sizeof(ftp_app.password));
    }
    ftp_app.port = ftp_app.transport->port;
    strlcpy(remote_path, "/", FTP_APP_PATH_MAX);
    strlcpy(local_path, ".", FTP_APP_PATH_MAX);
    *connect_immediately = argc >= 2;
    if (argc < 2) {
        return ESP_OK;
    }
    if (secure) {
        if (!ftp_app_parse_sftp_target(solar_os_context_argv(ctx, 1), remote_path)) {
            return ESP_ERR_INVALID_ARG;
        }
    } else {
        strlcpy(ftp_app.host, solar_os_context_argv(ctx, 1), sizeof(ftp_app.host));
    }
    bool user_set = false;
    bool password_set = false;
    bool port_set = false;
    for (int i = 2; i < argc; i++) {
        const char *arg = solar_os_context_argv(ctx, i);
        if (strcmp(arg, "--user") == 0 && i + 1 < argc && !user_set) {
            strlcpy(ftp_app.username,
                    solar_os_context_argv(ctx, ++i),
                    sizeof(ftp_app.username));
            user_set = true;
        } else if (strcmp(arg, "--password") == 0 && i + 1 < argc && !password_set) {
            strlcpy(ftp_app.password,
                    solar_os_context_argv(ctx, ++i),
                    sizeof(ftp_app.password));
            password_set = true;
        } else if ((strcmp(arg, "--remote") == 0 || strcmp(arg, "--local") == 0) && i + 1 < argc) {
            char *path = strcmp(arg, "--remote") == 0 ? remote_path : local_path;
            const size_t len = strlcpy(path, solar_os_context_argv(ctx, ++i), FTP_APP_PATH_MAX);
            if (len == 0 || len >= FTP_APP_PATH_MAX) {
                return ESP_ERR_INVALID_ARG;
            }
        } else if (port_set || !ftp_app_parse_port(arg, &ftp_app.port)) {
            return ESP_ERR_INVALID_ARG;
        } else {
            port_set = true;
        }
    }
    if (remote_path[0] == '\0') return ESP_ERR_INVALID_ARG;
    if (secure) {
        return ftp_app.host[0] != '\0' && ftp_app.username[0] != '\0' ? ESP_OK : ESP_ERR_INVALID_ARG;
    }
    return user_set == password_set ? ESP_OK : ESP_ERR_INVALID_ARG;
}

static esp_err_t ftp_app_start(solar_os_context_t *ctx)
{
    memset(&ftp_app, 0, sizeof(ftp_app));
    ftp_app.transport = ftp_app_select_transport();
    ftp_app.show_hidden = true;
    char *local_arg = ftp_app_realloc(NULL, 3U * FTP_APP_PATH_MAX);
    if (local_arg == NULL) return ESP_ERR_NO_MEM;
    char *remote_path = local_arg + FTP_APP_PATH_MAX;
    char *local_path = remote_path + FTP_APP_PATH_MAX;
    bool connect_immediately = false;
    esp_err_t err = ftp_app_parse_args(ctx, local_arg, remote_path, &connect_immediately);
    if (err == ESP_OK) err = solar_os_shell_resolve_path(ctx, local_arg, local_path, FTP_APP_PATH_MAX);
    if (err == ESP_OK) err = ftp_app_change_local_dir(&ftp_app.panes[0], local_path);
    if (err == ESP_OK) {
        ftp_app.panes[1].path = ftp_app_path_copy(remote_path);
        if (ftp_app.panes[1].path == NULL) err = ESP_ERR_NO_MEM;
    }
    solar_os_memory_free(local_arg);
    if (err != ESP_OK) {
        ftp_app_pane_clear(&ftp_app.panes[0]);
        return err;
    }
    err = solar_os_tui_screen_begin_minimum(&ftp_app.tui, ctx, 4U, 2U);
    if (err != ESP_OK) {
        ftp_app_pane_clear(&ftp_app.panes[0]);
        ftp_app_pane_clear(&ftp_app.panes[1]);
        return err;
    }
    ftp_app.requests = solar_os_queue_create(FTP_APP_QUEUE_LEN, sizeof(ftp_app_request_t));
    ftp_app.results = solar_os_queue_create(FTP_APP_QUEUE_LEN, sizeof(ftp_app_result_t));
    ftp_app.progress_events = solar_os_queue_create(1U, sizeof(ftp_app_progress_event_t));
    if (ftp_app.requests == NULL || ftp_app.results == NULL ||
        ftp_app.progress_events == NULL ||
        solar_os_task_create_pinned(ftp_app_worker,
                                    ftp_app.transport->task_name,
                                    FTP_APP_TASK_STACK,
                                    (void *)solar_os_application_descriptor(),
                                    FTP_APP_TASK_PRIORITY,
                                    &ftp_app.worker,
                                    tskNO_AFFINITY,
                                    SOLAR_OS_TASK_ROLE_FOREGROUND) != pdPASS) {
        ftp_app_release_cleanup();
        return ESP_ERR_NO_MEM;
    }
    if (connect_immediately) {
        const ftp_app_request_t connect = {
            .kind = FTP_APP_WORK_CONNECT, .remote_directory = ftp_app.panes[1].path,
        };
        if (!ftp_app_submit(&connect, "connecting...")) {
            ftp_app_stop(ctx);
            return ESP_ERR_NO_MEM;
        }
    } else {
        ftp_app_set_message("F2 opens the connection setup");
    }
    ftp_app_render();
    return ESP_OK;
}

static void ftp_app_stop(solar_os_context_t *ctx)
{
    (void)ctx;
    if (!ftp_app_current()) return;
    ftp_app.cancel_requested = true;
    if (ftp_app.requests != NULL && ftp_app.worker != NULL) {
        const ftp_app_request_t stop = {.kind = FTP_APP_WORK_STOP};
        (void)xQueueSend(ftp_app.requests, &stop, 0);
    }
    if (ftp_app.worker != NULL &&
        !solar_os_task_wait_done(ftp_app.worker,
                                 &ftp_app.worker_done,
                                 SOLAR_OS_TASK_STOP_WAIT_MS)) {
        SOLAR_OS_LOGW(TAG, "%s worker did not stop in time", ftp_app.transport->label);
        return;
    }
    solar_os_tui_set_cursor_visible(&ftp_app.tui, true);
    ftp_app_release_cleanup();
}

static void ftp_app_resume(solar_os_context_t *ctx)
{
    (void)ctx;
    ftp_app_view_cleanup(ftp_app.temporary_view);
    ftp_app.temporary_view = NULL;
    (void)ftp_app_refresh_local();
    ftp_app_render();
}

static void ftp_app_begin_connection(void)
{
    ftp_app_connection_form_t *form = &ftp_app.connection;
    char *remote_path = ftp_app_realloc(NULL, FTP_APP_PATH_MAX);
    if (remote_path == NULL) {
        ftp_app_set_message("no memory for remote path");
        return;
    }
    solar_os_memory_free(form->remote_path);
    memset(form, 0, sizeof(*form));
    form->remote_path = remote_path;
    strlcpy(form->host, ftp_app.host, sizeof(form->host));
    snprintf(form->port, sizeof(form->port), "%u", (unsigned)ftp_app.port);
    strlcpy(form->username, ftp_app.username, sizeof(form->username));
    strlcpy(form->password, ftp_app.password, sizeof(form->password));
    strlcpy(form->remote_path, ftp_app.panes[1].path, FTP_APP_PATH_MAX);
    for (size_t index = 0; index < FTP_APP_CONNECT_FIELD_COUNT; index++) {
        size_t capacity = 0U;
        const char *label = NULL;
        bool masked = false;
        char *value = ftp_app_connection_value((ftp_app_connect_field_t)index,
                                                &capacity,
                                                &label,
                                                &masked);
        (void)capacity;
        (void)label;
        (void)masked;
        form->input[index].cursor = value != NULL ? strlen(value) : 0U;
    }
    form->field = FTP_APP_CONNECT_HOST;
    ftp_app.input_mode = FTP_APP_INPUT_CONNECT;
    ftp_app_set_message("");
}

static void ftp_app_connect_from_form(void)
{
    ftp_app_connection_form_t *form = &ftp_app.connection;
    uint16_t port = 0U;
    if (form->host[0] == '\0' || form->username[0] == '\0' ||
        form->remote_path[0] == '\0' ||
        !ftp_app_parse_port(form->port, &port)) {
        ftp_app_set_message("host, port, user, and remote path are required");
        return;
    }
    char *path = ftp_app_path_copy(form->remote_path);
    if (path == NULL) {
        ftp_app_set_message("no memory for remote path");
        return;
    }
    strlcpy(ftp_app.host, form->host, sizeof(ftp_app.host));
    strlcpy(ftp_app.username, form->username, sizeof(ftp_app.username));
    strlcpy(ftp_app.password, form->password, sizeof(ftp_app.password));
    ftp_app.port = port;
    const ftp_app_request_t request = {.kind = FTP_APP_WORK_CONNECT, .remote_directory = path};
    if (!ftp_app_submit(&request, "connecting...")) {
        solar_os_memory_free(path);
        return;
    }
    ftp_app_pane_clear(&ftp_app.panes[1]);
    ftp_app.panes[1].path = path;
    solar_os_memory_free(form->remote_path);
    form->remote_path = NULL;
    ftp_app.input_mode = FTP_APP_INPUT_NONE;
    ftp_app.connected = false;
}

static bool ftp_app_search_segment(void *user,
                                   size_t segment_index,
                                   const char **text,
                                   size_t *text_len)
{
    const ftp_app_pane_t *pane = (const ftp_app_pane_t *)user;
    if (pane == NULL || text == NULL || text_len == NULL ||
        segment_index >= pane->count) {
        return false;
    }
    *text = pane->entries[segment_index].name;
    *text_len = strlen(*text);
    return true;
}

static void ftp_app_begin_search(void)
{
    ftp_app_pane_t *pane = &ftp_app.panes[ftp_app.active];
    solar_os_file_search_begin(&ftp_app.search[ftp_app.active], pane->count,
                               ftp_app_search_segment, pane, &pane->cursor);
    ftp_app.input_mode = ftp_app.search[ftp_app.active].input_active ?
        FTP_APP_INPUT_SEARCH : FTP_APP_INPUT_NONE;
    ftp_app_set_message("");
}

static bool ftp_app_input_event(uint8_t ch, const solar_os_event_t *event)
{
    if (ftp_app.input_mode == FTP_APP_INPUT_CONNECT) {
        if (ch == SOLAR_OS_KEY_ESCAPE) {
            ftp_app.input_mode = FTP_APP_INPUT_NONE;
            solar_os_memory_free(ftp_app.connection.remote_path);
            ftp_app.connection.remote_path = NULL;
            ftp_app_set_message(ftp_app.connected ? "connected" :
                                                   "F2 opens the connection setup");
            return true;
        }
        if (ch == '\t' || ch == SOLAR_OS_KEY_DOWN) {
            ftp_app.connection.field = (ftp_app_connect_field_t)(
                ((size_t)ftp_app.connection.field + 1U) %
                FTP_APP_CONNECT_FIELD_COUNT);
            return true;
        }
        if (ch == SOLAR_OS_KEY_UP) {
            ftp_app.connection.field = (ftp_app_connect_field_t)(
                ((size_t)ftp_app.connection.field +
                 FTP_APP_CONNECT_FIELD_COUNT - 1U) %
                FTP_APP_CONNECT_FIELD_COUNT);
            return true;
        }
        if (ch == '\r' || ch == '\n' || ch == SOLAR_OS_KEY_ENTER) {
            ftp_app_connect_from_form();
            return true;
        }
        size_t capacity = 0U;
        const char *label = NULL;
        bool masked = false;
        char *value = ftp_app_connection_value(ftp_app.connection.field,
                                                &capacity,
                                                &label,
                                                &masked);
        (void)label;
        (void)masked;
        if (value != NULL) {
            (void)solar_os_tui_input_event(value, capacity,
                &ftp_app.connection.input[ftp_app.connection.field], event);
        }
        return true;
    }
    if (ftp_app.input_mode == FTP_APP_INPUT_SEARCH) {
        ftp_app_pane_t *pane = &ftp_app.panes[ftp_app.active];
        solar_os_file_search_state_t *search = &ftp_app.search[ftp_app.active];
        if (event->type == SOLAR_OS_EVENT_TEXT) {
            solar_os_file_search_text(search, event->data.text,
                strnlen(event->data.text, sizeof(event->data.text)),
                pane->count, ftp_app_search_segment, pane, &pane->cursor);
            return true;
        }
        const bool handled = solar_os_file_search_key(search, ch, pane->count,
                                                      ftp_app_search_segment,
                                                      pane, &pane->cursor);
        if (!search->input_active) {
            ftp_app.input_mode = FTP_APP_INPUT_NONE;
            ftp_app_set_message("");
        }
        return handled;
    }
    if (ftp_app.input_mode == FTP_APP_INPUT_DELETE) {
        if (ch == 'y' || ch == 'Y') {
            ftp_app_delete();
        } else {
            ftp_app.input_mode = FTP_APP_INPUT_NONE;
            ftp_app_set_message("");
        }
        return true;
    }
    if (ftp_app.input_mode != FTP_APP_INPUT_MKDIR) {
        return false;
    }
    if (ch == SOLAR_OS_KEY_ESCAPE) {
        ftp_app.input_mode = FTP_APP_INPUT_NONE;
        solar_os_memory_free(ftp_app.directory_input);
        ftp_app.directory_input = NULL;
        ftp_app_set_message("");
    } else if (ch == '\r' || ch == '\n' || ch == SOLAR_OS_KEY_ENTER) {
        ftp_app_create_directory();
    } else {
        (void)solar_os_tui_input_event(ftp_app.directory_input, FTP_APP_PATH_MAX, &ftp_app.create_input, event);
    }
    return true;
}

static void ftp_app_page(ftp_app_pane_t *pane, bool down)
{
    const size_t visible = ftp_app_list_rows(solar_os_tui_rows(&ftp_app.tui),
                                             solar_os_tui_cols(&ftp_app.tui));
    const size_t page = visible > 0U ? visible : 1U;
    const size_t last = pane->count > 0 ? pane->count - 1U : 0;
    if (pane->cursor > last) {
        pane->cursor = last;
    }
    if (down) {
        pane->cursor = page < last - pane->cursor ? pane->cursor + page : last;
    } else {
        pane->cursor = pane->cursor > page ? pane->cursor - page : 0;
    }
}

static bool ftp_app_event(solar_os_context_t *ctx, const solar_os_event_t *event)
{
    if (event == NULL) {
        return true;
    }
    if (event->type == SOLAR_OS_EVENT_TICK) {
        ftp_app_poll(ctx);
        return true;
    }
    solar_os_file_shortcut_t shortcut;
    if (!solar_os_file_shortcut_event(event, &ftp_app.suppress_shortcut_text, &shortcut)) return true;
    uint8_t ch = 0U;
    if (event->type == SOLAR_OS_EVENT_TEXT) {
        if (!solar_os_tui_event_key(event, &ch) && ftp_app.input_mode != FTP_APP_INPUT_CONNECT &&
            ftp_app.input_mode != FTP_APP_INPUT_MKDIR && ftp_app.input_mode != FTP_APP_INPUT_SEARCH) return false;
    } else if (event->type == SOLAR_OS_EVENT_CHAR) {
        ch = (uint8_t)event->data.ch;
    } else if (event->type == SOLAR_OS_EVENT_KEY) {
        if (event->data.key.action == SOLAR_OS_INPUT_KEY_RELEASE) {
            return true;
        }
        if (shortcut == SOLAR_OS_FILE_SHORTCUT_FULLSCREEN) {
            (void)solar_os_tui_screen_key(&ftp_app.tui,
                                          SOLAR_OS_KEY_ALT_PREFIX);
            if (solar_os_tui_screen_key(&ftp_app.tui,
                                        SOLAR_OS_KEY_ENTER) ==
                SOLAR_OS_TUI_SCREEN_KEY_TOGGLED) {
                ftp_app_render();
            }
            return true;
        }
        if (shortcut == SOLAR_OS_FILE_SHORTCUT_NONE && solar_os_tui_key_defers_text(&event->data.key)) return true;
        ch = event->data.key.key;
    } else {
        return true;
    }
    if (ftp_app.busy) {
        if (ch == SOLAR_OS_KEY_APP_EXIT || ch == SOLAR_OS_KEY_F10) {
            solar_os_context_finish(ctx, 0, NULL);
        }
        return true;
    }
    if (ftp_app.input_mode == FTP_APP_INPUT_NONE || ftp_app.input_mode == FTP_APP_INPUT_SEARCH) {
        if (ch == SOLAR_OS_KEY_ALT_PREFIX) {
            ftp_app.alt_prefix_pending = true;
            return true;
        }
        if (ftp_app.alt_prefix_pending) {
            ftp_app.alt_prefix_pending = false;
            if (ch == 's' || ch == 'S') {
                shortcut = SOLAR_OS_FILE_SHORTCUT_SEARCH;
            }
        }
        if (ch == 0x13U || shortcut == SOLAR_OS_FILE_SHORTCUT_SEARCH) {
            ftp_app_begin_search();
            ftp_app_render();
            return true;
        }
    }
    if (shortcut == SOLAR_OS_FILE_SHORTCUT_SEARCH) return true;
    if (ftp_app_input_event(ch, event)) {
        ftp_app_render();
        return true;
    }
    ftp_app_pane_t *pane = &ftp_app.panes[ftp_app.active];
    switch (ch) {
    case SOLAR_OS_KEY_ESCAPE:
    case SOLAR_OS_KEY_APP_EXIT:
    case SOLAR_OS_KEY_F10:
    case 'q':
    case 'Q':
        solar_os_context_finish(ctx, 0, NULL);
        return true;
    case SOLAR_OS_KEY_F2:
    case 'n':
    case 'N':
        ftp_app_begin_connection();
        break;
    case '\t':
    case SOLAR_OS_KEY_LEFT:
    case SOLAR_OS_KEY_RIGHT:
        ftp_app.active ^= 1U;
        break;
    case SOLAR_OS_KEY_UP:
        if (pane->cursor > 0) {
            pane->cursor--;
        }
        break;
    case SOLAR_OS_KEY_DOWN:
        if (pane->cursor + 1U < pane->count) {
            pane->cursor++;
        }
        break;
    case SOLAR_OS_KEY_PAGE_UP:
        ftp_app_page(pane, false);
        break;
    case SOLAR_OS_KEY_PAGE_DOWN:
        ftp_app_page(pane, true);
        break;
    case SOLAR_OS_KEY_HOME:
        pane->cursor = 0;
        break;
    case SOLAR_OS_KEY_END:
        pane->cursor = pane->count > 0 ? pane->count - 1U : 0;
        break;
    case ' ':
        ftp_app_toggle_selection(pane);
        break;
    case '\b':
    case 0x7f: {
        char *parent = ftp_app_parent(pane->path);
        if (parent == NULL) {
            ftp_app_set_message("no memory for parent path");
        } else if (ftp_app.active == 0) {
            if (ftp_app_change_local_dir(pane, parent) != ESP_OK) {
                ftp_app_set_message("cannot open local directory");
            }
        } else if (ftp_app.connected) {
            const ftp_app_request_t request = {.kind = FTP_APP_WORK_LIST, .source = parent};
            (void)ftp_app_submit(&request, "loading remote directory...");
        }
        solar_os_memory_free(parent);
        break;
    }
    case '\r':
    case '\n':
        ftp_app_open_selected();
        break;
    case SOLAR_OS_KEY_F3:
    case 'v':
    case 'V': {
        ftp_app_entry_t *entry = ftp_app_selected();
        if (entry == NULL || entry->is_directory) break;
        char *path = NULL;
        esp_err_t err = ftp_app_selected_path(&path);
        if (err == ESP_OK && ftp_app.active == 0) {
            ftp_app_view_local(ctx, path);
        } else if (err == ESP_OK) {
            char *destination = NULL;
            err = ftp_app_temporary_view_path(entry->name, &destination);
            if (err == ESP_OK) {
                const ftp_app_request_t request = {
                    .kind = FTP_APP_WORK_VIEW,
                    .remote_source = true,
                    .source = path,
                    .destination = destination,
                    .remote_directory = ftp_app.panes[1].path,
                };
                (void)ftp_app_submit(&request, "downloading for view...");
            }
            solar_os_memory_free(destination);
        }
        if (err != ESP_OK) ftp_app_set_message(esp_err_to_name(err));
        solar_os_memory_free(path);
        break;
    }
    case SOLAR_OS_KEY_F5:
    case 'c':
    case 'C':
        ftp_app_transfer(false);
        break;
    case SOLAR_OS_KEY_F6:
    case 'm':
    case 'M':
        ftp_app_transfer(true);
        break;
    case SOLAR_OS_KEY_F7:
    case 'k':
    case 'K':
        ftp_app.directory_input = ftp_app_realloc(NULL, FTP_APP_PATH_MAX);
        if (ftp_app.directory_input == NULL) {
            ftp_app_set_message("no memory for directory name");
            break;
        }
        ftp_app.input_mode = FTP_APP_INPUT_MKDIR;
        ftp_app.directory_input[0] = '\0';
        ftp_app.create_input = (solar_os_tui_input_state_t){0};
        break;
    case SOLAR_OS_KEY_F8:
    case SOLAR_OS_KEY_DELETE:
    case 'd':
    case 'D': {
        ftp_app_entry_t *entry = ftp_app_selected();
        const size_t selected = ftp_app_selection_count(pane);
        if (selected > 0 || (entry != NULL && !entry->parent)) {
            ftp_app.input_mode = FTP_APP_INPUT_DELETE;
            char message[FTP_APP_MESSAGE_MAX];
            if (selected > 0) {
                snprintf(message, sizeof(message), "delete %u selected items? y/N", (unsigned)selected);
            } else {
                char preview[FTP_APP_PROGRESS_NAME_MAX];
                ftp_app_preview(preview, sizeof(preview), entry->name);
                snprintf(message, sizeof(message), "delete %s? y/N", preview);
            }
            ftp_app_set_message(message);
        }
        break;
    }
    case 'h':
    case 'H':
        ftp_app.show_hidden = !ftp_app.show_hidden;
        ftp_app_filter_hidden(&ftp_app.panes[0]);
        ftp_app_filter_hidden(&ftp_app.panes[1]);
        break;
    case 'r':
    case 'R': {
        const ftp_app_request_t request = {.kind = FTP_APP_WORK_LIST, .source = ftp_app.panes[1].path};
        (void)ftp_app_submit(&request, "refreshing...");
        break;
    }
    default:
        return true;
    }
    ftp_app_render();
    return true;
}

static bool ftp_app_release_ready(void)
{
    const ftp_app_state_t *state = ftp_app_current();
    return !state || !state->worker || state->worker_done;
}

static void ftp_app_release_cleanup(void)
{
    if (!ftp_app_current()) {
        return;
    }
    solar_os_file_search_release(&ftp_app.search[0]);
    solar_os_file_search_release(&ftp_app.search[1]);
    ftp_app_batch_clear();
    ftp_app_view_cleanup(ftp_app.temporary_view);
    ftp_app.temporary_view = NULL;
    solar_os_memory_free(ftp_app.connection.remote_path);
    ftp_app.connection.remote_path = NULL;
    solar_os_memory_free(ftp_app.directory_input);
    ftp_app.directory_input = NULL;
    if (ftp_app.requests != NULL) {
        ftp_app_request_t request;
        while (xQueueReceive(ftp_app.requests, &request, 0) == pdTRUE) {
            solar_os_memory_free(request.paths);
        }
        solar_os_queue_delete(ftp_app.requests);
        ftp_app.requests = NULL;
    }
    if (ftp_app.results != NULL) {
        ftp_app_result_t result;
        while (xQueueReceive(ftp_app.results, &result, 0) == pdTRUE) {
            ftp_app_pane_clear(&result.remote);
            ftp_app_view_cleanup(result.view_path);
        }
        solar_os_queue_delete(ftp_app.results);
        ftp_app.results = NULL;
    }
    if (ftp_app.progress_events != NULL) {
        solar_os_queue_delete(ftp_app.progress_events);
        ftp_app.progress_events = NULL;
    }
    solar_os_tui_end(&ftp_app.tui);
    ftp_app_pane_clear(&ftp_app.panes[0]);
    ftp_app_pane_clear(&ftp_app.panes[1]);
    memset(ftp_app.password, 0, sizeof(ftp_app.password));
    memset(ftp_app.connection.password, 0, sizeof(ftp_app.connection.password));
}

#define FILE_TRANSFER_APP(command, summary_text, slot) { \
    .name = command, \
    .summary = summary_text, \
    .app_class = SOLAR_OS_APP_CLASS_TUI, \
    .flags = SOLAR_OS_APP_FLAG_RESUMABLE | SOLAR_OS_APP_FLAG_KEY_EVENTS | SOLAR_OS_APP_FLAG_TEXT_EVENTS, \
    .start = ftp_app_start, \
    .resume = ftp_app_resume, \
    .stop = ftp_app_stop, \
    .event = ftp_app_event, \
    .state_slot = &(slot), \
    .state_size = sizeof(ftp_app_state_t), \
    .state_storage = SOLAR_OS_APP_STATE_EXTERNAL_PREFERRED, \
    .state_release_ready = ftp_app_release_ready, \
    .state_release_cleanup = ftp_app_release_cleanup, \
    .worker_stack_bytes = FTP_APP_TASK_STACK, \
}

#if SOLAR_OS_PACKAGE_APP_FTP
const solar_os_app_t solar_os_ftp_app = FILE_TRANSFER_APP("ftp", "two-pane FTP file manager", ftp_app_state);
#endif
#if SOLAR_OS_PACKAGE_APP_SFTP
const solar_os_app_t solar_os_sftp_app = FILE_TRANSFER_APP("sftp", "two-pane SFTP file manager", sftp_app_state);
#endif
#undef FILE_TRANSFER_APP
