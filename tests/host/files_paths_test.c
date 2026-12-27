/* Exercise Files against a temporary mount using real directory entries. */
#include <assert.h>
#include <stdbool.h>
#include "doc_test_support.h"
#include "freertos/queue.h"

void vTaskDelay(TickType_t ticks);
BaseType_t xQueueOverwrite(QueueHandle_t queue, const void *item)
{ (void)queue; (void)item; assert(false); return pdFAIL; }

#include "../../src/apps/solar_os_files.c"

static char root[] = "/tmp/solaros-files-XXXXXX";
static char warning[64];

bool solar_os_storage_root_is_mounted(void) { return true; }
const char *solar_os_storage_mount_point(void) { return root; }
size_t solar_os_storage_mount_count(void) { return 0; }
bool solar_os_storage_get_mount(size_t i, solar_os_storage_mount_info_t *mount)
{ (void)i; (void)mount; return false; }
esp_err_t solar_os_storage_path_mount_point(const char *path, char *out, size_t size)
{ (void)path; return strlcpy(out, root, size) < size ? ESP_OK : ESP_ERR_INVALID_SIZE; }
bool solar_os_storage_path_overlaps(const char *source, const char *target)
{
    const size_t length = strlen(source);
    return strncmp(source, target, length) == 0 &&
        (target[length] == '\0' || target[length] == '/');
}
bool solar_os_storage_join_child(char *out, size_t capacity, const char *dir, const char *name)
{
    const size_t length = strlen(dir);
    const bool separator = length > 0 && dir[length - 1U] != '/';
    const size_t bytes = strlen(name) + 1U;
    if (length + separator + bytes > capacity) return false;
    if (out != dir) memcpy(out, dir, length);
    if (separator) out[length] = '/';
    memcpy(out + length + separator, name, bytes);
    return true;
}
esp_err_t solar_os_storage_normalize_path(const char *path, char *out, size_t size)
{ return strlcpy(out, path, size) < size ? ESP_OK : ESP_ERR_INVALID_SIZE; }

esp_err_t solar_os_tui_write_cell(solar_os_tui_t *tui, size_t row, size_t col,
                                   size_t width, const char *text, uint8_t attr)
{
    (void)tui; (void)row; (void)attr;
    assert(width == strlen(text) && col + width <= sizeof(warning));
    strlcpy(warning, text, sizeof(warning));
    return ESP_OK;
}

static void touch(const char *name)
{
    FILE *file = fopen(name, "w");
    assert(file && fclose(file) == 0);
}

static void check_names(void)
{
    char exact[96], longer[100], utf8[97], hidden[97];
    memset(exact, 'x', 95);
    exact[95] = '\0';
    touch(exact);
    snprintf(longer, sizeof(longer), "%sa", exact);
    touch(longer);
    longer[95] = 'b';
    assert(mkdir(longer, 0700) == 0);
    snprintf(hidden, sizeof(hidden), ".%s", exact);
    touch(hidden);
    snprintf(utf8, sizeof(utf8), "%.94sż", exact);
    touch(utf8);

    files_pane_t *pane = files_active_pane();
    assert(files_pane_load(pane, root) == ESP_OK);
    assert(pane->count == 4 && pane->omitted == 0);
    assert(files_pane_has_name(pane, exact) && files_pane_has_name(pane, utf8));
    char path[FILES_PATH_MAX];
    pane->cursor = 0;
    assert(!strcmp(files_selected_entry(pane)->name, longer));
    assert(files_selected_path(pane, path, sizeof(path)));
    assert(!strcmp(files_basename(path), longer));
    files_begin_delete();
    assert(strstr(files.message, "y/N"));

    files.show_hidden = true;
    assert(files_refresh_pane(pane) == ESP_OK);
    assert(pane->count == 5 && pane->omitted == 0);
    assert(!unlink(hidden) && !unlink(utf8) && !rmdir(longer));
    longer[95] = 'a';
    assert(!unlink(longer));
    warning[0] = '\0';
    files_draw_omitted(pane, 0, 0, 48);
    assert(!warning[0]);
    assert(!unlink(exact));
}

static void check_paths(void)
{
    char dir[FILES_PATH_MAX], name[96], child[FILES_PATH_MAX + 1U];
    const size_t dir_length = FILES_PATH_MAX - sizeof(name);
    strlcpy(dir, root, sizeof(dir));
    size_t parents[8];
    size_t depth = 0;
    while (strlen(dir) < dir_length) {
        const size_t current = strlen(dir);
        const size_t left = dir_length - current;
        const size_t take = left > 221U ? 220U : left - 1U;
        parents[depth++] = current;
        dir[current] = '/';
        memset(dir + current + 1U, 'd', take);
        dir[current + 1U + take] = '\0';
        assert(!mkdir(dir, 0700));
    }
    memset(name, 'x', 95);
    name[95] = '\0';
    touch("a");
    touch(name);
    snprintf(child, sizeof(child), "%s/%s", dir, name);
    assert(strlen(child) == FILES_PATH_MAX);
    touch(child);
    child[FILES_PATH_MAX - 1U] = '\0';
    touch(child);

    files_pane_t *left = files_active_pane(), *right = files_other_pane();
    assert(files_pane_load(left, root) == ESP_OK);
    assert(files_pane_load(right, dir) == ESP_OK);
    assert(!left->omitted && right->omitted == 1);
    assert(right->count == 2 && right->entries[0].parent);
    right->cursor = 1;
    char path[FILES_PATH_MAX];
    assert(files_selected_path(right, path, sizeof(path)) && !strcmp(path, child));

    /* A later marked destination is too long. Reject the entire selection. */
    assert(left->count == 3 && left->entries[0].is_dir);
    left->cursor = 1;
    files_begin_zip();
    assert(!strcmp(files.input, "a.zip"));
    left->entries[1].selected = left->entries[2].selected = true;
    files_source_list_t sources;
    assert(files_collect_sources(left, &sources, "copy") && sources.count == 2);
    assert(!strcmp(files_basename(sources.sources[1]), name));
    assert(!files_worker_validate_destinations(FILES_TRANSACTION_COPY, &sources, dir));
    assert(!files_worker_validate_destinations(FILES_TRANSACTION_MOVE, &sources, dir));
    dir[dir_length - 1U] = '\0';
    assert(files_worker_validate_destinations(FILES_TRANSACTION_COPY, &sources, dir));
    assert(files_worker_validate_destinations(FILES_TRANSACTION_MOVE, &sources, dir));
    files_source_list_free(&sources);

    /* A nested source fits exactly, while a longer destination fails preflight. */
    dir[dir_length - 1U] = 'd';
    const char *dirs[] = {dir};
    files.worker.sources = (files_source_list_t){.sources = dirs, .count = 1};
    assert(!files_worker_measure_sources(false) && files.worker.error_no == ENAMETOOLONG);
    child[FILES_PATH_MAX - 1U] = 'x';
    assert(!unlink(child));
    child[FILES_PATH_MAX - 1U] = '\0';
    snprintf(files.worker.destination, sizeof(files.worker.destination), "%.*sx",
             (int)parents[depth - 1U], dir);
    assert(!files_worker_measure_sources(true) && files.worker.error_no == ENAMETOOLONG);
    assert(files_worker_measure_sources(false));
    snprintf(files.worker.destination, sizeof(files.worker.destination), "%.*s",
             (int)parents[depth - 1U], dir);
    assert(files_worker_measure_sources(true));
    files.worker.sources = (files_source_list_t){0};
    assert(!unlink(child));
    while (depth) {
        assert(!rmdir(dir));
        dir[parents[--depth]] = '\0';
    }
    assert(!unlink(name) && !unlink("a"));
}

static void check_deep_measurement(void)
{
    char path[FILES_PATH_MAX];
    strlcpy(path, root, sizeof(path));
    const size_t root_length = strlen(path);
    for (size_t depth = 1; depth <= 120; depth++) {
        memcpy(path + root_length + 2U * (depth - 1U), "/d", 3);
        assert(!mkdir(path, 0700));
    }

    char source[FILES_PATH_MAX];
    snprintf(source, sizeof(source), "%s/d", root);
    const char *paths[] = {source};
    files.worker.sources = (files_source_list_t){.sources = paths, .count = 1};
    strlcpy(files.worker.destination, root, sizeof(files.worker.destination));
    doc_test_memory_budget(8U * 1024U);
    assert(files_worker_measure_sources(true) && files.worker.total == 120);
    assert(!doc_test_memory_used());
    files.worker.sources = (files_source_list_t){0};
    for (size_t depth = 120; depth > 0; depth--) {
        assert(!rmdir(path));
        path[root_length + 2U * (depth - 1U)] = '\0';
    }
}

int main(void)
{
    files_state_t state = {0};
    files_state = &state;
    assert(mkdtemp(root) && !chdir(root));
    check_names();
    check_paths();
    files_pane_clear(files_active_pane());
    files_pane_clear(files_other_pane());
    check_deep_measurement();
    assert(!doc_test_memory_used());
    assert(!chdir("/") && !rmdir(root));
    return 0;
}
