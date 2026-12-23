/* Host tests for the on-demand plumb dispatcher: seeding, routing tables,
 * open-file staging, argv-only delivery, ROM targets, and the shell command
 * surface — all through solar_os_plumb_dispatch on a path-validating fake
 * filesystem. */
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "solar_os_plumb.h"
#include "solar_os_native_storage_abi.h"

#define SOLAR_OS_STORAGE_PATH_MAX 256

#define TEST_FS_MAX 32
#define TEST_FS_DATA_MAX 4096

typedef struct {
    char path[SOLAR_OS_STORAGE_PATH_MAX];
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
    if (path == NULL || path[0] != '/') {
        return false;
    }
    return strlen(path) < SOLAR_OS_STORAGE_PATH_MAX;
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

static int test_fs_exists(void *user, const char *path, bool *exists)
{
    (void)user;
    if (!test_fs_path_valid(path)) return SOLAR_OS_PLUMB_ERR_IO;
    *exists = test_fs_has(path);
    return SOLAR_OS_PLUMB_OK;
}

static int test_fs_read(void *user, const char *path, char *out,
    size_t capacity, size_t *length)
{
    (void)user;
    if (!test_fs_path_valid(path)) return SOLAR_OS_PLUMB_ERR_IO;
    const test_fs_file_t *file = test_fs_find(path);
    if (!file) return SOLAR_OS_PLUMB_ERR_NOT_FOUND;
    *length = file->length < capacity ? file->length : capacity;
    memcpy(out, file->data, *length);
    return SOLAR_OS_PLUMB_OK;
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

static int test_fs_rename(void *user, const char *from, const char *to)
{
    if (!test_fs_path_valid(from) || !test_fs_path_valid(to)) {
        return SOLAR_OS_PLUMB_ERR_IO;
    }
    (void)user;
    test_fs_file_t *file = test_fs_find(from);
    if (file == NULL) {
        return SOLAR_OS_PLUMB_ERR_NOT_FOUND;
    }
    test_fs_file_t *target_file = test_fs_find(to);
    if (target_file != NULL) {
        memcpy(target_file->data, file->data, file->length);
        target_file->data[file->length] = '\0';
        target_file->length = file->length;
        memmove(file, file + 1, (test_file_count - (size_t)(file - test_files) - 1) * sizeof(*file));
        test_file_count--;
        return SOLAR_OS_PLUMB_OK;
    }
    snprintf(file->path, sizeof(file->path), "%s", to);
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

static int test_fs_rom_slug(void *user, const char *slug, char *rom_path,
    size_t rom_capacity, char *workspace, size_t workspace_capacity)
{
    (void)user; (void)rom_path;
    if (strcmp(slug, "reader") != 0) return SOLAR_OS_PLUMB_ERR_NOT_FOUND;
    snprintf(rom_path, rom_capacity, "/sdcard/sys/app/%s/%s.rom", slug, slug);
    snprintf(workspace, workspace_capacity, "/sdcard/sys/app/%s", slug);
    return SOLAR_OS_PLUMB_OK;
}

static void test_now(char *out, size_t capacity)
{
    snprintf(out, capacity, "t");
}

static uint32_t test_entropy_counter;
static uint32_t test_entropy(void) { return ++test_entropy_counter; }

static const solar_os_plumb_io_t test_io = {
    .exists = test_fs_exists,
    .read = test_fs_read,
    .write = test_fs_write,
    .rename = test_fs_rename,
    .remove = test_fs_remove_fn,
    .mkdir = test_fs_mkdir,
    .rom_slug = test_fs_rom_slug,
};

static unsigned test_sessions_started;
static const char *test_sessions_last;

static solar_os_plumb_session_state_t test_session_state(void *user,
    const char *target)
{
    (void)user; (void)target;
    return SOLAR_OS_PLUMB_SESSION_NONE;
}

static int test_session_wake(void *user, const char *target)
{
    (void)user; (void)target;
    return SOLAR_OS_PLUMB_OK;
}

static int test_session_foreground(void *user, const char *target)
{
    (void)user; (void)target;
    return SOLAR_OS_PLUMB_OK;
}

static solar_os_plumb_create_result_t test_session_create(void *user,
    const char *target, const char *rom_path, const char *const *argv,
    size_t argc)
{
    (void)user; (void)argc; (void)argv; (void)rom_path;
    if (strcmp(target, "busy") == 0) return SOLAR_OS_PLUMB_CREATE_BUSY;
    test_sessions_started++;
    test_sessions_last = target;
    return SOLAR_OS_PLUMB_CREATE_OK;
}

static const solar_os_plumb_sessions_t test_sessions = {
    .state_of = test_session_state,
    .wake = test_session_wake,
    .foreground = test_session_foreground,
    .create = test_session_create,
};

static void test_setup(solar_os_plumb_t *plumb)
{
    test_fs_reset();
    test_sessions_started = 0;
    test_sessions_last = NULL;
    test_entropy_counter = 0;
    solar_os_plumb_init(plumb, &test_io, &test_sessions, NULL);
}

static void test_bootstrap_seeds_tables_and_version(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);

    assert(test_fs_has("/.plumb/drop") || test_fs_has("/.plumb"));
    assert(test_fs_has("/.plumb/version"));
    assert(!strcmp(test_fs_get("/.plumb/version"), "1\n"));
    assert(test_fs_has("/.plumb/routes"));
    assert(test_fs_has("/.plumb/targets"));
    /* Never overwritten: an operator edit survives a re-init. */
    test_fs_put("/.plumb/routes", "# operator rules\n");
    solar_os_plumb_init(&plumb, &test_io, &test_sessions, NULL);
    assert(!strcmp(test_fs_get("/.plumb/routes"), "# operator rules\n"));
}

static void test_dispatch_extension_routing(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);

    const solar_os_plumb_request_v1_t request = {
        .path = "/notes/todo.md",
        .wdir = "/notes",
    };
    solar_os_plumb_result_v1_t result;
    assert(solar_os_plumb_dispatch(&plumb, &request, &result) == SOLAR_OS_PLUMB_OK);
    assert(!strcmp(result.target, "edit"));
    assert(result.verdict == SOLAR_OS_PLUMB_DELIVERED);
    /* argv-only edit target: a session launch with the resolved path. */
    assert(test_sessions_started == 1);
    assert(!strcmp(test_sessions_last, "edit"));
}

static void test_dispatch_to_target(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);

    const solar_os_plumb_request_v1_t request = {
        .to = "reader",
        .path = "/books/x.epub",
        .wdir = "/notes",
    };
    solar_os_plumb_result_v1_t result;
    assert(solar_os_plumb_dispatch(&plumb, &request, &result) == SOLAR_OS_PLUMB_OK);
    assert(!strcmp(result.target, "reader"));
}

static void test_dispatch_unresolvable(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);

    const solar_os_plumb_request_v1_t request = {
        .path = "/x.bin",
    };
    solar_os_plumb_result_v1_t result;
    assert(solar_os_plumb_dispatch(&plumb, &request, &result) == SOLAR_OS_PLUMB_ERR_REFUSED);
    assert(!strcmp(result.target, "-"));
}

static void test_dispatch_rom_target(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);

    const solar_os_plumb_request_v1_t request = {
        .to = "reader",
        .path = "/books/x.epub",
    };
    /* The seeded targets table is replaced by one naming reader argv-only
     * after the ROM check; override the seed to force the ROM path. */
    test_fs_put("/.plumb/targets", "reader -\n");
    solar_os_plumb_result_v1_t result;
    assert(solar_os_plumb_dispatch(&plumb, &request, &result) == SOLAR_OS_PLUMB_OK);
    assert(!strcmp(result.target, "reader"));
    assert(test_sessions_started == 1);
}

static void test_dispatch_open_dir_stages_request(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);

    /* An operator targets file giving an app an open directory. */
    test_fs_put("/.plumb/targets",
        "notes /sdcard/.apps/notes\n");
    const solar_os_plumb_request_v1_t request = {
        .to = "notes",
        .path = "/notes/todo.md",
    };
    solar_os_plumb_result_v1_t result;
    assert(solar_os_plumb_dispatch(&plumb, &request, &result) == SOLAR_OS_PLUMB_OK);
    assert(!strcmp(result.target, "notes"));
    assert(test_fs_has("/sdcard/.apps/notes/open"));
    const char *open = test_fs_get("/sdcard/.apps/notes/open");
    assert(strstr(open, "path: /notes/todo.md") != NULL);
    assert(strstr(open, "focus: yes") == NULL); /* not requested */
}

static void test_dispatch_supersede(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);
    test_fs_put("/.plumb/targets", "notes /sdcard/.apps/notes\n");

    const solar_os_plumb_request_v1_t first = {
        .to = "notes",
        .path = "/a.md",
    };
    solar_os_plumb_result_v1_t result;
    assert(solar_os_plumb_dispatch(&plumb, &first, &result) == SOLAR_OS_PLUMB_OK);
    const solar_os_plumb_request_v1_t second = {
        .to = "notes",
        .path = "/b.md",
    };
    assert(solar_os_plumb_dispatch(&plumb, &second, &result) == SOLAR_OS_PLUMB_OK);
    assert(result.verdict == SOLAR_OS_PLUMB_SUPERSEDED);
    const char *open = test_fs_get("/sdcard/.apps/notes/open");
    assert(strstr(open, "path: /b.md") != NULL);
}

static void test_shell_command_end_to_end(void)
{
    /* The dispatch chain the shell command drives: argv-style request
     * fields, synchronous verdict, staged open file. */
    solar_os_plumb_t plumb;
    test_setup(&plumb);
    test_fs_put("/.plumb/targets", "notes /sdcard/.apps/notes\n");

    const solar_os_plumb_request_v1_t request = {
        .to = "notes",
        .path = "/notes/todo.md",
        .focus = true,
    };
    solar_os_plumb_result_v1_t result;
    assert(solar_os_plumb_dispatch(&plumb, &request, &result) == SOLAR_OS_PLUMB_OK);
    assert(!strcmp(result.target, "notes"));
    assert(result.verdict == SOLAR_OS_PLUMB_DELIVERED);
    assert(test_fs_has("/sdcard/.apps/notes/open"));
}

int main(void)
{
    test_bootstrap_seeds_tables_and_version();
    test_dispatch_extension_routing();
    test_dispatch_to_target();
    test_dispatch_unresolvable();
    test_dispatch_rom_target();
    test_dispatch_open_dir_stages_request();
    test_dispatch_supersede();
    test_shell_command_end_to_end();
    printf("plumb service tests passed\n");
    return 0;
}
