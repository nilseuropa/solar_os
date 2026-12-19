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
    assert(pane->count == 1 && pane->omitted == 3);
    assert(!strcmp(files_selected_entry(pane)->name, exact));
    char path[SOLAR_OS_STORAGE_PATH_MAX];
    assert(files_selected_path(pane, path, sizeof(path)));
    assert(!strcmp(files_basename(path), exact));
    files_begin_zip();
    assert(!files.input_len && !files.input[0]);
    files_begin_delete();
    files_draw_omitted(pane, 0, 0, 48);
    assert(strstr(warning, "3 omitted: name/path too long"));
    assert(strstr(files.message, "y/N"));
    files_draw_omitted(pane, 0, 0, 16);
    assert(strstr(warning, "3 omitted"));
    files_draw_omitted(pane, 0, 0, 8);
    assert(!strcmp(warning, "!3"));

    files.show_hidden = true;
    assert(files_refresh_pane(pane) == ESP_OK);
    assert(pane->count == 1 && pane->omitted == 4);
    assert(!unlink(hidden) && !unlink(utf8) && !rmdir(longer));
    longer[95] = 'a';
    assert(!unlink(longer));
    snprintf(utf8, sizeof(utf8), "%.93sż", exact);
    touch(utf8);
    assert(files_refresh_pane(pane) == ESP_OK);
    assert(pane->count == 2 && !pane->omitted && files_pane_has_name(pane, utf8));
    warning[0] = '\0';
    files_draw_omitted(pane, 0, 0, 48);
    assert(!warning[0]);
    assert(!unlink(utf8) && !unlink(exact));
}

static void check_paths(void)
{
    char dir[65], name[96], child[161];
    assert(snprintf(dir, sizeof(dir), "%s/%0*d", root, 63 - (int)strlen(root), 1) == 64);
    assert(!mkdir(dir, 0700));
    memset(name, 'x', 95);
    name[95] = '\0';
    touch("a");
    touch(name);
    snprintf(child, sizeof(child), "%s/%s", dir, name);
    assert(strlen(child) == 160);
    touch(child);
    child[159] = '\0';
    touch(child);

    files_pane_t *left = files_active_pane(), *right = files_other_pane();
    assert(files_pane_load(left, root) == ESP_OK);
    assert(files_pane_load(right, dir) == ESP_OK);
    assert(!left->omitted && right->omitted == 1);
    assert(right->count == 2 && right->entries[0].parent);
    right->cursor = 1;
    char path[SOLAR_OS_STORAGE_PATH_MAX];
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
    dir[63] = '\0';
    assert(files_worker_validate_destinations(FILES_TRANSACTION_COPY, &sources, dir));
    assert(files_worker_validate_destinations(FILES_TRANSACTION_MOVE, &sources, dir));
    files_source_list_free(&sources);

    /* A nested source fits at 159 bytes, but a longer destination would not. */
    dir[63] = '1';
    const char *dirs[] = {dir};
    files.worker.sources = (files_source_list_t){.sources = dirs, .count = 1};
    assert(!files_worker_measure_sources(false) && files.worker.error_no == ENAMETOOLONG);
    child[159] = 'x';
    assert(!unlink(child));
    child[159] = '\0';
    snprintf(files.worker.destination, sizeof(files.worker.destination), "%sx", root);
    assert(!files_worker_measure_sources(true) && files.worker.error_no == ENAMETOOLONG);
    assert(files_worker_measure_sources(false));
    snprintf(files.worker.destination, sizeof(files.worker.destination), "%.*sx",
             (int)strlen(root) - 1, root);
    assert(files_worker_measure_sources(true));
    files.worker.sources = (files_source_list_t){0};
    assert(!unlink(child));
    assert(!rmdir(dir) && !unlink(name) && !unlink("a"));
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
    assert(!doc_test_memory_used());
    assert(!chdir("/") && !rmdir(root));
    return 0;
}
