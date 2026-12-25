/* Host tests for the on-demand plumb dispatcher: seeding, routing tables,
 * argv and open-file delivery, supersede replacement, and the shell command
 * surface — all through solar_os_plumb_dispatch() on a path-validating fake
 * filesystem (the claim-path NUL regression). */
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "solar_os_plumb.h"

#define TEST_FS_MAX 40
#define TEST_FS_DATA_MAX 4096

typedef struct {
    char path[256];
    char data[TEST_FS_DATA_MAX];
    size_t length;
} test_fs_file_t;

static test_fs_file_t test_files[TEST_FS_MAX];
static size_t test_file_count;

static test_fs_file_t *test_fs_find(const char *path)
{
    for (size_t i = 0; i < test_file_count; i++)
        if (!strcmp(test_files[i].path, path)) return &test_files[i];
    return NULL;
}

/* The real filesystem rejects paths that are not valid absolute C strings;
 * the fake must too, so callers that pass truncated or garbage paths fail
 * like they would on the device (the claim-path NUL regression). */
static bool test_fs_path_valid(const char *path)
{
    return path != NULL && path[0] == '/' && strlen(path) < 256;
}

static void test_fs_put(const char *path, const char *data)
{
    assert(test_fs_path_valid(path));
    test_fs_file_t *file = test_fs_find(path);
    if (!file) {
        assert(test_file_count < TEST_FS_MAX);
        file = &test_files[test_file_count++];
        snprintf(file->path, sizeof(file->path), "%s", path);
    }
    file->length = strlen(data);
    memcpy(file->data, data, file->length);
    file->data[file->length] = '\0';
}

static bool test_fs_has(const char *path)
{
    return test_fs_find(path) != NULL;
}

static const char *test_fs_get(const char *path)
{
    const test_fs_file_t *file = test_fs_find(path);
    return file ? file->data : NULL;
}

static void test_fs_reset(void)
{
    test_file_count = 0;
}

static int test_fs_write(void *user, const char *path, const char *data,
    size_t length)
{
    (void)user;
    if (!test_fs_path_valid(path)) return SOLAR_OS_PLUMB_ERR_IO;
    test_fs_file_t *file = test_fs_find(path);
    if (!file) {
        assert(test_file_count < TEST_FS_MAX);
        file = &test_files[test_file_count++];
        snprintf(file->path, sizeof(file->path), "%s", path);
    }
    assert(length < sizeof(file->data));
    memcpy(file->data, data, length);
    file->data[length] = '\0';
    file->length = length;
    return SOLAR_OS_PLUMB_OK;
}

static int test_fs_remove_fn(void *user, const char *path)
{
    if (!test_fs_path_valid(path)) return SOLAR_OS_PLUMB_ERR_IO;
    (void)user;
    for (size_t i = 0; i < test_file_count; i++)
        if (!strcmp(test_files[i].path, path)) {
            memmove(&test_files[i], &test_files[i + 1],
                (test_file_count - i - 1) * sizeof(test_files[0]));
            test_file_count--;
            return SOLAR_OS_PLUMB_OK;
        }
    return SOLAR_OS_PLUMB_ERR_NOT_FOUND;
}

static int test_fs_mkdir(void *user, const char *path)
{
    if (!test_fs_path_valid(path)) return SOLAR_OS_PLUMB_ERR_IO;
    (void)user;
    if (!test_fs_has(path)) test_fs_put(path, "");
    return SOLAR_OS_PLUMB_OK;
}

static bool test_rom_slug_check;

static int test_fs_rom_slug(void *user, const char *slug, char *rom_path,
    size_t rom_capacity, char *workspace, size_t workspace_capacity)
{
    (void)user;
    if (test_rom_slug_check == false ||
        strcmp(slug, "reader") != 0) return SOLAR_OS_PLUMB_ERR_NOT_FOUND;
    snprintf(rom_path, rom_capacity, "/sdcard/sys/app/%s/%s.rom", slug, slug);
    snprintf(workspace, workspace_capacity, "/sdcard/sys/app/%s", slug);
    return SOLAR_OS_PLUMB_OK;
}

static unsigned test_sessions_started;
static bool test_session_busy;
static char test_first_arg[256], test_second_arg[32];
static char test_sessions_last[24];

static solar_os_plumb_session_state_t test_session_state(void *user,
    const char *target)
{
    (void)user; (void)target;
    return test_session_busy ? SOLAR_OS_PLUMB_SESSION_RUNNING : SOLAR_OS_PLUMB_SESSION_NONE;
}

static solar_os_plumb_create_result_t test_session_create(void *user,
    const char *target, const char *rom_path, const char *const *argv,
    size_t argc)
{
    (void)user; (void)rom_path;
    snprintf(test_first_arg, sizeof(test_first_arg), "%s", argc > 0 ? argv[0] : "");
    snprintf(test_second_arg, sizeof(test_second_arg), "%s", argc > 1 ? argv[1] : "");
    test_sessions_started++;
    snprintf(test_sessions_last, sizeof(test_sessions_last), "%s", target);
    return SOLAR_OS_PLUMB_CREATE_OK;
}

static const solar_os_plumb_io_t test_io = {
    .write = test_fs_write,
    .remove = test_fs_remove_fn,
    .mkdir = test_fs_mkdir,
    .rom_slug = test_fs_rom_slug,
};

static const solar_os_plumb_sessions_t test_sessions = {
    .state_of = test_session_state,
    .create = test_session_create,
};

static solar_os_plumb_table_t table;
static solar_os_plumb_workspace_t work;

static void configure(solar_os_plumb_t *plumb, const char *config)
{
    uint8_t key;
    assert(solar_os_plumb_configure(config, strlen(config), &table, &key));
    *plumb = (solar_os_plumb_t){.io = &test_io, .sessions = &test_sessions, .table = &table};
}

static void test_setup(solar_os_plumb_t *plumb)
{
    test_fs_reset();
    test_sessions_started = 0;
    test_session_busy = false;
    test_sessions_last[0] = '\0';
    test_rom_slug_check = false;
    configure(plumb, solar_os_plumb_default_config);
}

static int dispatch(solar_os_plumb_t *plumb, const solar_os_plumb_request_v1_t *request,
    solar_os_plumb_result_v1_t *result)
{
    return solar_os_plumb_dispatch(plumb, request, result, &work);
}

static void test_config(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);
    assert(test_file_count == 0);
    uint8_t key = 0;
    const char custom[] = "# routes\r\nkey ctrl+g\r\next .txt less\nscheme https: web\ntarget edit /sd/.edit\n";
    assert(solar_os_plumb_configure(custom, sizeof(custom) - 1, &table, &key));
    assert(key == 7);
    assert(!strcmp(solar_os_plumb_route_extension(&table, "x.TXT"), "less"));
    assert(!strcmp(solar_os_plumb_find_target(&table, "edit")->open_dir, "/sd/.edit"));
    const char invalid[] = "key ctrl+p\nkey ctrl+x\n";
    assert(!solar_os_plumb_configure(invalid, sizeof(invalid) - 1, &table, &key));
    assert(!solar_os_plumb_configure(custom, SOLAR_OS_PLUMB_CONFIG_MAX + 1, &table, &key));
}

static void test_dispatch_extension_routing(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);
    solar_os_plumb_request_v1_t request = {.path = "todo list.md", .wdir = "/notes", .position = "+12:3", .focus = true};
    solar_os_plumb_result_v1_t result;
    assert(dispatch(&plumb, &request, &result) == SOLAR_OS_PLUMB_OK);
    assert(!strcmp(result.target, "edit"));
    assert(!strcmp(test_first_arg, "/notes/todo list.md"));
    assert(!strcmp(test_second_arg, "+12:3"));
    assert(result.verdict == SOLAR_OS_PLUMB_DELIVERED);
    assert(test_file_count == 0);
    assert(test_sessions_started == 1);
    test_session_busy = true;
    assert(dispatch(&plumb, &request, &result) != SOLAR_OS_PLUMB_OK);
    assert(result.verdict == SOLAR_OS_PLUMB_DROPPED_BUSY);
    assert(test_sessions_started == 1);
}

static void test_dispatch_url_and_explicit_target(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);
    solar_os_plumb_request_v1_t request = {.url = "https://example.org/a", .focus = true};
    solar_os_plumb_result_v1_t result;
    assert(dispatch(&plumb, &request, &result) == SOLAR_OS_PLUMB_OK);
    assert(!strcmp(result.target, "web"));
    assert(!strcmp(test_first_arg, request.url));
    request = (solar_os_plumb_request_v1_t){.to = "reader", .path = "/books/x.epub", .focus = true};
    assert(dispatch(&plumb, &request, &result) == SOLAR_OS_PLUMB_OK);
    assert(!strcmp(result.target, "reader"));
    request = (solar_os_plumb_request_v1_t){.path = "/x.bin", .focus = true};
    assert(dispatch(&plumb, &request, &result) == SOLAR_OS_PLUMB_ERR_REFUSED);
    assert(result.verdict == SOLAR_OS_PLUMB_DROPPED_UNRESOLVABLE);
}

static void test_dispatch_open_dir(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);
    configure(&plumb, "target notes /sdcard/.apps/notes\n");
    solar_os_plumb_request_v1_t request = {.to = "notes", .path = "/notes/todo.md", .body = "text", .body_length = 4};
    solar_os_plumb_result_v1_t result;
    assert(dispatch(&plumb, &request, &result) == SOLAR_OS_PLUMB_OK);
    assert(!strcmp(result.target, "notes"));
    assert(test_sessions_started == 0);
    assert(!strcmp(test_fs_get("/sdcard/.apps/notes/open"), "path:/notes/todo.md\n\ntext"));
    request.path = "/b.md";
    assert(dispatch(&plumb, &request, &result) == SOLAR_OS_PLUMB_OK);
    assert(strstr(test_fs_get("/sdcard/.apps/notes/open"), "path:/b.md"));
    request.focus = true;
    assert(dispatch(&plumb, &request, &result) == SOLAR_OS_PLUMB_OK);
    assert(test_sessions_started == 1);
}

static void test_request_bounds(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);
    char huge[4096];
    memset(huge, 'a', sizeof(huge) - 1);
    huge[sizeof(huge) - 1] = '\0';
    solar_os_plumb_request_v1_t request = {.to = huge, .url = huge, .path = huge, .focus = true};
    solar_os_plumb_result_v1_t result;
    assert(dispatch(&plumb, &request, &result) == SOLAR_OS_PLUMB_ERR_MALFORMED);
    request = (solar_os_plumb_request_v1_t){.to = "edit\npath:/injected", .path = "/ok.txt", .focus = true};
    assert(dispatch(&plumb, &request, &result) == SOLAR_OS_PLUMB_ERR_MALFORMED);
    request = (solar_os_plumb_request_v1_t){.to = "notes", .body = huge, .body_length = SIZE_MAX};
    assert(dispatch(&plumb, &request, &result) == SOLAR_OS_PLUMB_ERR_MALFORMED);
    assert(test_sessions_started == 0 && test_file_count == 0);
    assert(solar_os_plumb_dispatch(&plumb, &request, &result, NULL) == SOLAR_OS_PLUMB_ERR_NO_MEMORY);
}

static void test_shell_command(void)
{
    char body[32], position[32];
    solar_os_plumb_request_v1_t request;
    char *args[] = {"plumb", "to:edit", "path:todo.md", "line:12", "col:3"};
    assert(solar_os_plumb_parse_command(5, args, "/notes", body, sizeof(body), position, &request));
    assert(!strcmp(request.path, "todo.md") && !strcmp(request.to, "edit"));
    assert(!strcmp(request.position, "+12:3") && request.focus);
    char *url[] = {"plumb", "https://example.org"};
    assert(solar_os_plumb_parse_command(2, url, NULL, body, sizeof(body), position, &request));
    assert(!strcmp(request.url, url[1]));
    char *duplicate[] = {"plumb", "a.txt", "b.txt"};
    assert(!solar_os_plumb_parse_command(3, duplicate, NULL, body, sizeof(body), position, &request));
    char *fragment[] = {"plumb", "to:notes", "focus:no", "--", "hello", "world"};
    assert(solar_os_plumb_parse_command(6, fragment, NULL, body, sizeof(body), position, &request));
    assert(request.body_length == 11 && !memcmp(request.body, "hello world", 11) && !request.focus);
    assert(!solar_os_plumb_parse_command(6, fragment, NULL, body, 10, position, &request));
}

int main(void)
{
    test_config();
    test_dispatch_extension_routing();
    test_dispatch_url_and_explicit_target();
    test_dispatch_open_dir();
    test_request_bounds();
    test_shell_command();
    puts("plumb service tests passed");
    return 0;
}
