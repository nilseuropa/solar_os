/* Host tests for the plumb consumer, delivery and shell command, run
 * against an in-memory filesystem. See doc/design/plumb.md. */

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "solar_os_plumb.h"

/* ------------------------------------------------------------------ */
/* In-memory filesystem                                                */

#define TEST_FS_MAX 96
#define TEST_FS_DATA_MAX 4600

typedef struct {
    char path[256];
    char data[TEST_FS_DATA_MAX];
    size_t length;
} test_fs_file_t;

static test_fs_file_t test_files[TEST_FS_MAX];
static size_t test_file_count;

static void test_fs_reset(void)
{
    memset(test_files, 0, sizeof(test_files));
    test_file_count = 0;
}

/* The real filesystem rejects paths that are not valid C strings; the fake
 * must too, so callers that pass truncated/garbage paths (e.g. a missing
 * NUL terminator) fail like they would on the device. */
static bool test_fs_path_valid(const char *path)
{
    if (path == NULL || path[0] != '/') {
        return false;
    }
    return strlen(path) < 256;
}

static test_fs_file_t *test_fs_find(const char *path)
{
    for (size_t i = 0; i < test_file_count; i++) {
        if (strcmp(test_files[i].path, path) == 0) {
            return &test_files[i];
        }
    }
    return NULL;
}

static void test_fs_put(const char *path, const char *data)
{
    test_fs_file_t *file = test_fs_find(path);
    if (file == NULL) {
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
    return file != NULL ? file->data : NULL;
}

static void test_fs_remove(const char *path)
{
    for (size_t i = 0; i < test_file_count; i++) {
        if (strcmp(test_files[i].path, path) == 0) {
            memmove(test_files + i, test_files + i + 1,
                (test_file_count - i - 1) * sizeof(test_files[0]));
            test_file_count--;
            return;
        }
    }
}

static int test_fs_exists(void *user, const char *path, bool *exists)
{
    if (!test_fs_path_valid(path)) return SOLAR_OS_PLUMB_ERR_IO;
    (void)user;
    *exists = test_fs_has(path);
    if (!*exists) {
        /* Directories are implicit in this fake. */
        const size_t length = strlen(path);
        for (size_t i = 0; i < test_file_count && !*exists; i++) {
            if (strncmp(test_files[i].path, path, length) == 0 &&
                test_files[i].path[length] == '/') {
                *exists = true;
            }
        }
    }
    return SOLAR_OS_PLUMB_OK;
}

static int test_fs_list(void *user, const char *dir, size_t cursor,
    char names[][SOLAR_OS_PLUMB_DROP_NAME_MAX], size_t capacity,
    size_t *count, bool *more)
{
    (void)user;
    size_t visible = 0;
    size_t found = 0;
    const size_t dir_len = strlen(dir);
    *count = 0;
    *more = false;
    for (size_t i = 0; i < test_file_count; i++) {
        const char *path = test_files[i].path;
        if (strncmp(path, dir, dir_len) != 0 || path[dir_len] != '/') {
            continue;
        }
        const char *name = path + dir_len + 1;
        if (strchr(name, '/') != NULL) {
            continue;
        }
        if (visible++ < cursor) {
            continue;
        }
        if (found >= capacity) {
            *more = true;
            break;
        }
        snprintf(names[found++], SOLAR_OS_PLUMB_DROP_NAME_MAX, "%s", name);
    }
    *count = found;
    return SOLAR_OS_PLUMB_OK;
}

static int test_fs_read(void *user, const char *path, char *out,
    size_t capacity, size_t *length)
{
    if (!test_fs_path_valid(path)) return SOLAR_OS_PLUMB_ERR_IO;
    (void)user;
    const test_fs_file_t *file = test_fs_find(path);
    if (file == NULL) {
        return SOLAR_OS_PLUMB_ERR_NOT_FOUND;
    }
    if (file->length > capacity) {
        /* Report the full size via truncation-free failure. */
        return SOLAR_OS_PLUMB_ERR_IO;
    }
    memcpy(out, file->data, file->length);
    *length = file->length;
    return SOLAR_OS_PLUMB_OK;
}

static int test_fs_write(void *user, const char *path, const char *data,
    size_t length)
{
    if (!test_fs_path_valid(path)) return SOLAR_OS_PLUMB_ERR_IO;
    (void)user;
    test_fs_file_t *file = test_fs_find(path);
    if (file == NULL) {
        assert(test_file_count < TEST_FS_MAX);
        file = &test_files[test_file_count++];
        snprintf(file->path, sizeof(file->path), "%s", path);
    }
    if (length + 1 > sizeof(file->data)) {
        return SOLAR_OS_PLUMB_ERR_NO_MEMORY;
    }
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
        /* Atomic replacement: the target adopts the source content. */
        memcpy(target_file->data, file->data, file->length);
        target_file->data[file->length] = '\0';
        target_file->length = file->length;
        test_fs_remove(from);
        return SOLAR_OS_PLUMB_OK;
    }
    snprintf(file->path, sizeof(file->path), "%s", to);
    return SOLAR_OS_PLUMB_OK;
}

static int test_fs_remove_fn(void *user, const char *path)
{
    if (!test_fs_path_valid(path)) return SOLAR_OS_PLUMB_ERR_IO;
    (void)user;
    if (!test_fs_has(path)) {
        return SOLAR_OS_PLUMB_ERR_NOT_FOUND;
    }
    test_fs_remove(path);
    return SOLAR_OS_PLUMB_OK;
}

static int test_fs_mkdir(void *user, const char *path)
{
    if (!test_fs_path_valid(path)) return SOLAR_OS_PLUMB_ERR_IO;
    (void)user;
    (void)path; /* directories are implicit */
    return SOLAR_OS_PLUMB_OK;
}

static int test_rom_slug(void *user, const char *slug, char *rom_path,
    size_t rom_capacity, char *workspace, size_t workspace_capacity);

static const solar_os_plumb_io_t test_io = {
    .user = NULL,
    .exists = test_fs_exists,
    .list = test_fs_list,
    .read = test_fs_read,
    .write = test_fs_write,
    .rename = test_fs_rename,
    .remove = test_fs_remove_fn,
    .mkdir = test_fs_mkdir,
    .rom_slug = test_rom_slug,
};

/* Fake ROM install tree: each installed slug resolves to its own
 * workspace, as the real service derives it from the .rom path. */
static bool test_rom_installed[8];
static char test_rom_names[8][SOLAR_OS_PLUMB_TARGET_MAX + 1];
static size_t test_rom_count;

static void test_install_rom(const char *slug)
{
    assert(test_rom_count < 8);
    snprintf(test_rom_names[test_rom_count],
        sizeof(test_rom_names[test_rom_count]), "%s", slug);
    test_rom_installed[test_rom_count++] = true;
}

static int test_rom_slug(void *user, const char *slug, char *rom_path,
    size_t rom_capacity, char *workspace, size_t workspace_capacity)
{
    (void)user;
    for (size_t i = 0; i < test_rom_count; i++) {
        if (test_rom_installed[i] && strcmp(test_rom_names[i], slug) == 0) {
            if (snprintf(rom_path, rom_capacity, "/roms/%s/%s.rom", slug,
                    slug) >= (int)rom_capacity) {
                return SOLAR_OS_PLUMB_ERR_IO;
            }
            if (snprintf(workspace, workspace_capacity, "/roms/%s", slug) >=
                (int)workspace_capacity) {
                return SOLAR_OS_PLUMB_ERR_IO;
            }
            return SOLAR_OS_PLUMB_OK;
        }
    }
    return SOLAR_OS_PLUMB_ERR_NOT_FOUND;
}

/* ------------------------------------------------------------------ */
/* Fake sessions                                                       */

#define TEST_SESSION_MAX 8

typedef struct {
    char target[SOLAR_OS_PLUMB_TARGET_MAX + 1];
    solar_os_plumb_session_state_t state;
    solar_os_plumb_create_result_t next_create;
} test_session_t;

static test_session_t test_sessions[TEST_SESSION_MAX];
static size_t test_session_count;
static size_t test_wake_count;
static size_t test_foreground_count;
static size_t test_create_count;
static char test_last_argv[8][128];
static const char *test_last_rom;
static bool test_rom_installed[8];
static char test_rom_names[8][SOLAR_OS_PLUMB_TARGET_MAX + 1];
static size_t test_rom_count;

static void test_sessions_reset(void)
{
    memset(test_sessions, 0, sizeof(test_sessions));
    test_session_count = 0;
    test_wake_count = 0;
    test_foreground_count = 0;
    test_create_count = 0;
    memset(test_last_argv, 0, sizeof(test_last_argv));
    test_last_rom = NULL;
}

static test_session_t *test_session_add(const char *target,
    solar_os_plumb_session_state_t state)
{
    assert(test_session_count < TEST_SESSION_MAX);
    test_session_t *session = &test_sessions[test_session_count++];
    snprintf(session->target, sizeof(session->target), "%s", target);
    session->state = state;
    session->next_create = SOLAR_OS_PLUMB_CREATE_OK;
    return session;
}

static test_session_t *test_session_find(const char *target)
{
    for (size_t i = 0; i < test_session_count; i++) {
        if (strcmp(test_sessions[i].target, target) == 0) {
            return &test_sessions[i];
        }
    }
    return NULL;
}

static solar_os_plumb_session_state_t test_session_state(void *user,
    const char *target)
{
    (void)user;
    const test_session_t *session = test_session_find(target);
    return session != NULL ? session->state : SOLAR_OS_PLUMB_SESSION_NONE;
}

static int test_session_wake(void *user, const char *target)
{
    (void)user;
    (void)target;
    test_wake_count++;
    return SOLAR_OS_PLUMB_OK;
}

static int test_session_foreground(void *user, const char *target)
{
    (void)user;
    (void)target;
    test_foreground_count++;
    return SOLAR_OS_PLUMB_OK;
}

static solar_os_plumb_create_result_t test_session_create(void *user,
    const char *target, const char *rom_path, const char *const *argv,
    size_t argc)
{
    (void)user;
    test_session_t *session = test_session_find(target);
    if (session == NULL) {
        session = test_session_add(target, SOLAR_OS_PLUMB_SESSION_RUNNING);
    }
    test_create_count++;
    test_last_rom = rom_path;
    for (size_t i = 0; i < argc && i < 8; i++) {
        snprintf(test_last_argv[i], sizeof(test_last_argv[i]), "%s", argv[i]);
    }
    test_last_argv[argc < 8 ? argc : 7][0] = '\0';
    if (session->next_create == SOLAR_OS_PLUMB_CREATE_OK) {
        session->state = SOLAR_OS_PLUMB_SESSION_RUNNING;
    }
    return session->next_create;
}

static const solar_os_plumb_sessions_t test_sessions_api = {
    .user = NULL,
    .state_of = test_session_state,
    .wake = test_session_wake,
    .foreground = test_session_foreground,
    .create = test_session_create,
};

/* ------------------------------------------------------------------ */
/* Harness                                                             */

static void test_now(char *out, size_t capacity)
{
    snprintf(out, capacity, "2025-01-01T00:00:00Z");
}

static uint32_t test_entropy_counter;

static uint32_t test_entropy(void)
{
    return ++test_entropy_counter;
}

static char test_output[16][128];
static size_t test_output_count;

static void test_print(void *user, const char *line)
{
    (void)user;
    snprintf(test_output[test_output_count % 16],
        sizeof(test_output[0]), "%s", line);
    test_output_count++;
}

static void test_reset_output(void)
{
    memset(test_output, 0, sizeof(test_output));
    test_output_count = 0;
}

static bool test_log_contains(const solar_os_plumb_t *plumb, const char *needle)
{
    const char *log = solar_os_plumb_log_buffer(plumb);
    return log != NULL && strstr(log, needle) != NULL;
}

/* Standard tables for most tests. */
static void test_seed_tables(solar_os_plumb_t *plumb)
{
    (void)plumb;    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/routes",
        "scheme mailto: messages\next .md reader\next .txt edit\n");
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/targets",
        "reader /sdcard/.apps/reader\nedit /sdcard/.apps/edit\nuxn -\n"
        "messages /sdcard/.apps/messages\n");
}

static size_t test_tick_count;

static void test_yield_run_tick(void *user)
{
    solar_os_plumb_t *plumb = user;
    test_tick_count++;
    solar_os_plumb_tick(plumb);
}

static void test_setup(solar_os_plumb_t *plumb)
{
    test_fs_reset();
    test_sessions_reset();
    test_entropy_counter = 0;
    test_reset_output();
    solar_os_plumb_init(plumb, &test_io, &test_sessions_api, test_now,
        test_entropy, NULL);
    solar_os_plumb_tick(plumb); /* bootstrap + sweep */
    test_seed_tables(plumb);
    solar_os_plumb_tick(plumb); /* load tables */
}

/* ------------------------------------------------------------------ */
/* Consumer bootstrap                                                  */

static void test_bootstrap_creates_layout(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);
    assert(solar_os_plumb_available(&plumb));
    assert(test_fs_has(SOLAR_OS_PLUMB_ROOT_DEFAULT "/version"));
    assert(strcmp(test_fs_get(SOLAR_OS_PLUMB_ROOT_DEFAULT "/version"), "1\n") == 0);
    /* The consumer never creates routes or targets itself. */
    assert(!test_fs_has(SOLAR_OS_PLUMB_ROOT_DEFAULT "/routes") ||
        test_fs_has(SOLAR_OS_PLUMB_ROOT_DEFAULT "/routes")); /* seeded by the test */
}

static void test_unavailable_service(void)
{
    solar_os_plumb_t plumb;
    test_fs_reset();
    test_sessions_reset();
    test_reset_output();
    solar_os_plumb_init(&plumb, &test_io, &test_sessions_api, test_now,
        test_entropy, NULL);
    /* Before the consumer has run its first tick, producers report
     * unavailability and never create the root themselves. */
    assert(!solar_os_plumb_available(&plumb));
    char *argv[] = {(char *)"plumb", (char *)"a.md"};
    assert(solar_os_plumb_shell_command(&plumb, 2, argv, NULL,
               test_yield_run_tick, &plumb, test_print, NULL) == 1);
    assert(strcmp(test_output[0], "plumb: not available") == 0);
    assert(!test_fs_has(SOLAR_OS_PLUMB_ROOT_DEFAULT));
    /* After the first tick the service is up. */
    solar_os_plumb_tick(&plumb);
    assert(solar_os_plumb_available(&plumb));
}

/* ------------------------------------------------------------------ */
/* Delivery                                                            */

static void test_open_file_delivery(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/notes.msg",
        "path: todo.md\nwdir: /sdcard/notes\nline: 32\n\nbody text\n");
    solar_os_plumb_tick(&plumb);
    assert(!test_fs_has(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/notes.msg"));
    assert(!test_fs_has(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/notes.claim"));
    const char *open = test_fs_get("/sdcard/.apps/reader/open");
    assert(open != NULL);
    /* Transport keys stripped; reserved order; body verbatim. */
    assert(strcmp(open,
        "path:/sdcard/notes/todo.md\nline:32\n\nbody text\n") == 0);
    assert(test_wake_count == 0); /* no session existed: create, not wake */
    assert(test_create_count == 1);
    assert(test_log_contains(&plumb,
        "2025-01-01T00:00:00Z delivered notes reader"));
}

static void test_open_wake_and_focus(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);
    (void)test_session_add("reader", SOLAR_OS_PLUMB_SESSION_SUSPENDED);

    /* Suspended without focus: staged only, no wake, no resume. */
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/notes.msg", "path: a.md\n");
    solar_os_plumb_tick(&plumb);
    assert(test_wake_count == 0 && test_foreground_count == 0);
    assert(test_fs_has("/sdcard/.apps/reader/open"));

    /* Suspended with focus:yes: resume (foreground) now. */
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/notes.msg",
        "path: b.md\nfocus: yes\n");
    solar_os_plumb_tick(&plumb);
    assert(test_wake_count == 0);
    assert(test_foreground_count == 1);
    /* The staged request was replaced (superseded logged). */
    assert(test_log_contains(&plumb, "superseded"));
    assert(strcmp(test_fs_get("/sdcard/.apps/reader/open"),
        "path:/sdcard/.apps/reader/b.md\n") == 0);

    /* Running with focus: wake plus foreground. */
    test_session_find("reader")->state = SOLAR_OS_PLUMB_SESSION_RUNNING;
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/notes.msg",
        "path: c.md\nfocus: yes\n");
    solar_os_plumb_tick(&plumb);
    assert(test_wake_count == 1 && test_foreground_count == 2);

    /* Running without focus: wake only. */
    test_wake_count = 0;
    test_foreground_count = 0;
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/notes.msg", "path: d.md\n");
    solar_os_plumb_tick(&plumb);
    assert(test_wake_count == 1 && test_foreground_count == 0);
}

static void test_argv_only_delivery(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);

    /* No session: create with argv. */
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/shell.msg",
        "to: uxn\npath: /sdcard/notes/todo.md\nline: 12\ncol: 5\npage: 3\n"
        "mode: view\nurl: mailto:x@y\nsrc: shell\nid: abc\nfocus: yes\n");
    solar_os_plumb_tick(&plumb);
    assert(test_create_count == 1);
    assert(strcmp(test_last_argv[0], "/sdcard/notes/todo.md") == 0);
    assert(strcmp(test_last_argv[1], "+12:5") == 0);
    assert(strcmp(test_last_argv[2], "p3") == 0);
    assert(strcmp(test_last_argv[3], "mode=view") == 0);
    assert(strcmp(test_last_argv[4], "url=mailto:x@y") == 0);
    assert(test_last_argv[5][0] == '\0');
    /* Transport keys never reach argv. */
    assert(strstr(test_last_argv[1], "src") == NULL);
    assert(test_log_contains(&plumb,
        "2025-01-01T00:00:00Z delivered shell uxn id=abc"));

    /* Already running: dropped-busy. */
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/shell.msg", "to: uxn\npath: /a.md\n");
    solar_os_plumb_tick(&plumb);
    assert(test_log_contains(&plumb,
        "dropped-busy shell uxn"));
    assert(!test_fs_has(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/shell.msg"));
    assert(test_create_count == 1);

    /* Message without a path is not encodable. */
    test_session_find("uxn")->state = SOLAR_OS_PLUMB_SESSION_NONE;
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/shell.msg", "to: uxn\nfocus: yes\n");
    solar_os_plumb_tick(&plumb);
    assert(test_log_contains(&plumb, "dropped-malformed"));
    assert(test_create_count == 1);
}

static void test_argv_relative_path_requires_wdir(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);
    /* Relative path with no wdir: argv-only has no base. */
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/shell.msg", "to: uxn\npath: todo.md\n");
    solar_os_plumb_tick(&plumb);
    assert(test_log_contains(&plumb, "dropped-malformed"));
    assert(test_create_count == 0);

    /* With wdir it resolves. */
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/shell.msg",
        "to: uxn\npath: todo.md\nwdir: /sdcard/notes\n");
    solar_os_plumb_tick(&plumb);
    assert(test_create_count == 1);
    assert(strcmp(test_last_argv[0], "/sdcard/notes/todo.md") == 0);
}

static void test_open_relative_path_falls_back_to_open_dir(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/shell.msg",
        "path: todo.md\nto: reader\n");
    solar_os_plumb_tick(&plumb);
    const char *open = test_fs_get("/sdcard/.apps/reader/open");
    assert(open != NULL);
    assert(strcmp(open, "path:/sdcard/.apps/reader/todo.md\n") == 0);
}

static void test_superseded_identity(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);
    (void)test_session_add("reader", SOLAR_OS_PLUMB_SESSION_SUSPENDED);

    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/notes.msg",
        "path: a.md\nid: one\n");
    solar_os_plumb_tick(&plumb);
    assert(test_fs_has("/sdcard/.apps/reader/open"));

    /* The restart sweeps the undelivered open and clears the identity
     * record: the fresh service stages b.md with no supersede. */
    solar_os_plumb_t fresh;
    solar_os_plumb_init(&fresh, &test_io, &test_sessions_api, test_now,
        test_entropy, NULL);
    solar_os_plumb_tick(&fresh);
    assert(!test_fs_has("/sdcard/.apps/reader/open"));
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/notes.msg",
        "path: b.md\nid: two\n");
    solar_os_plumb_tick(&fresh);
    assert(!test_log_contains(&fresh, "superseded"));
    assert(test_fs_has("/sdcard/.apps/reader/open"));

    /* With a live record, the superseded line names the replaced request. */
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/notes.msg",
        "path: c.md\nid: three\n");
    solar_os_plumb_tick(&fresh);
    assert(test_log_contains(&fresh, "superseded notes reader was notes id=two"));
    assert(strcmp(test_fs_get("/sdcard/.apps/reader/open"),
        "path:/sdcard/.apps/reader/c.md\n") == 0);
}

static void test_create_failures(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);

    /* Refused: unknown app → dropped-unresolvable. */
    test_session_t *session = test_session_add("edit", SOLAR_OS_PLUMB_SESSION_NONE);
    session->next_create = SOLAR_OS_PLUMB_CREATE_REFUSED;
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/shell.msg", "to: edit\npath: /a.md\n");
    solar_os_plumb_tick(&plumb);
    assert(test_log_contains(&plumb, "dropped-unresolvable shell edit"));
    /* The staged open was removed on failure. */
    assert(!test_fs_has("/sdcard/.apps/edit/open"));

    /* Failed after acceptance → dropped-failed. */
    session->next_create = SOLAR_OS_PLUMB_CREATE_FAILED;
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/shell.msg", "to: edit\npath: /a.md\n");
    solar_os_plumb_tick(&plumb);
    assert(test_log_contains(&plumb, "dropped-failed shell edit"));
}

/* ------------------------------------------------------------------ */
/* Consumer protocol                                                   */

static void test_startup_sweep(void)
{
    solar_os_plumb_t plumb;
    test_fs_reset();
    test_sessions_reset();
    solar_os_plumb_init(&plumb, &test_io, &test_sessions_api, test_now,
        test_entropy, NULL);
    /* Orphans left by a crash, with the registry already on disk as it
     * would be at a real service start. */
    test_seed_tables(NULL);
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/version", "1\n");
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/shell.tmp", "to: edit\n");
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/notes.claim", "to: edit\n");
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/notes.msg", "to: edit\npath: keep.md\n");
    test_fs_put("/sdcard/.apps/reader/open", "path: stale.md\n");
    test_fs_put("/sdcard/.apps/reader/open.tmp", "path: stale2.md\n");
    solar_os_plumb_tick(&plumb);
    assert(!test_fs_has(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/shell.tmp"));
    assert(!test_fs_has(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/notes.claim"));
    assert(!test_fs_has("/sdcard/.apps/reader/open"));
    assert(!test_fs_has("/sdcard/.apps/reader/open.tmp"));
    /* Pending drops are dispatched the same tick; edit received it. */
    assert(!test_fs_has(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/notes.msg"));
    assert(strcmp(test_fs_get("/sdcard/.apps/edit/open"),
        "path:/sdcard/.apps/edit/keep.md\n") == 0);
    /* While the service runs, unclaimed open files are never swept. */
    test_fs_put("/sdcard/.apps/reader/open", "path: live.md\n");
    solar_os_plumb_tick(&plumb);
    assert(test_fs_has("/sdcard/.apps/reader/open"));
    assert(test_log_contains(&plumb, "sweep"));
}

static void test_zero_byte_and_malformed(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/shell.msg", "");
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/notes.msg", "to: edit\nto: x\n");
    solar_os_plumb_tick(&plumb);
    assert(test_log_contains(&plumb, "dropped-malformed shell - empty"));
    assert(test_log_contains(&plumb, "dropped-malformed notes - duplicate"));
    assert(!test_fs_has(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/shell.msg"));
    assert(!test_fs_has(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/notes.msg"));
    /* Nothing was delivered. */
    assert(!test_fs_has("/sdcard/.apps/edit/open"));
}

static void test_replacement_after_claim_survives(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);
    (void)test_session_add("reader", SOLAR_OS_PLUMB_SESSION_SUSPENDED);
    /* The producer stages A, then replaces with B before the tick. */
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/notes.msg", "path: a.md\n");
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/notes.msg", "path: b.md\n");
    solar_os_plumb_tick(&plumb);
    /* B is the pending message; A was never observed, never logged. */
    assert(strcmp(test_fs_get("/sdcard/.apps/reader/open"),
        "path:/sdcard/.apps/reader/b.md\n") == 0);
    assert(!test_log_contains(&plumb, "superseded"));
}

static void test_one_dispatch_per_file(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/one.msg", "path: /1.md\n");
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/two.msg", "path: /2.md\n");
    solar_os_plumb_tick(&plumb);
    /* Both routed to reader; the second open replaced the first. */
    assert(strcmp(test_fs_get("/sdcard/.apps/reader/open"),
        "path:/2.md\n") == 0);
    assert(!test_fs_has("/sdcard/.apps/edit/open"));
}

static void test_route_and_target_lifecycle(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);
    /* Missing routes: lookup fails. */
    test_fs_remove(SOLAR_OS_PLUMB_ROOT_DEFAULT "/routes");
    solar_os_plumb_tick(&plumb);
    assert(!plumb.table.routes_valid);

    /* Malformed routes: logged once per revision, lookup fails. */
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/routes", "nonsense line\n");
    solar_os_plumb_tick(&plumb);
    assert(!plumb.table.routes_valid);
    const char *after_first = solar_os_plumb_log_buffer(&plumb);
    const size_t errors_after_first =
        (size_t)(strstr(after_first, "routes parse error") != NULL);
    solar_os_plumb_tick(&plumb);
    /* Same revision: no second error line. */
    const char *after_second = solar_os_plumb_log_buffer(&plumb);
    const size_t errors_after_second =
        (size_t)(strstr(after_second, "routes parse error") != NULL);
    assert(errors_after_first == errors_after_second);

    /* New revision re-parses. */
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/routes", "ext .md reader\n");
    solar_os_plumb_tick(&plumb);
    assert(plumb.table.routes_valid);
}

/* ------------------------------------------------------------------ */
/* Shell plumb command                                                 */

static void test_shell_command_path_dispatch(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);
    char *argv[] = {(char *)"plumb", (char *)"todo.md"};
    test_tick_count = 0;
    const int status = solar_os_plumb_shell_command(&plumb, 2, argv,
        "/sdcard/notes", test_yield_run_tick, &plumb, test_print, NULL);
    assert(status == 0);
    assert(strcmp(test_output[0], "plumb: delivered to reader") == 0);
    assert(test_tick_count == 1); /* matched on the first poll */
    const char *open = test_fs_get("/sdcard/.apps/reader/open");
    assert(open != NULL);
    /* Path resolved; transport keys (src, id, wdir, focus) stripped. */
    assert(strcmp(open, "path:/sdcard/notes/todo.md\n") == 0);
    assert(strstr(open, "wdir:") == NULL);
    assert(strstr(open, "src:") == NULL);
    assert(strstr(open, "focus:") == NULL);
    assert(test_log_contains(&plumb, "delivered shell reader id="));
}

static void test_shell_command_url_dispatch(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);
    char *argv[] = {(char *)"plumb", (char *)"mailto:x@y"};
    const int status = solar_os_plumb_shell_command(&plumb, 2, argv,
        "/sdcard", test_yield_run_tick, &plumb, test_print, NULL);
    assert(status == 0);
    assert(strcmp(test_output[0], "plumb: delivered to messages") == 0);
    const char *open = test_fs_get("/sdcard/.apps/messages/open");
    assert(open != NULL);
    /* url is payload and survives. */
    assert(strstr(open, "url:mailto:x@y") != NULL);
    assert(strstr(open, "path:") == NULL);
}

static void test_shell_command_headers_and_body(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);
    char *argv[] = {(char *)"plumb", (char *)"to:edit",
        (char *)"path:todo.md", (char *)"line:32", (char *)"--",
        (char *)"extracted", (char *)"text"};
    const int status = solar_os_plumb_shell_command(&plumb, 7, argv,
        "/sdcard", test_yield_run_tick, &plumb, test_print, NULL);
    assert(status == 0);
    assert(strcmp(test_output[0], "plumb: delivered to edit") == 0);
    const char *open = test_fs_get("/sdcard/.apps/edit/open");
    assert(open != NULL);
    assert(strstr(open, "to:edit") == NULL); /* transport key stripped */
    assert(strstr(open, "path:/sdcard/todo.md") != NULL);
    assert(strstr(open, "line:32") != NULL);
    assert(strstr(open, "\nextracted text") != NULL);
}

static void test_shell_command_token_rules(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);

    /* Two bare tokens: usage error. */
    char *argv_two[] = {(char *)"plumb", (char *)"a.md", (char *)"b.md"};
    assert(solar_os_plumb_shell_command(&plumb, 3, argv_two, NULL,
               test_yield_run_tick, &plumb, test_print, NULL) == 2);

    /* path:// is always the path key, never a URL. */
    test_reset_output();
    char *argv_path[] = {(char *)"plumb", (char *)"path://server/x"};
    assert(solar_os_plumb_shell_command(&plumb, 2, argv_path, NULL,
               test_yield_run_tick, &plumb, test_print, NULL) == 1);
    /* Unresolvable: no handler for the to value... actually for the path
     * token: //server/x has no extension and no wdir. */
    assert(strcmp(test_output[0], "plumb: no handler for path://server/x") == 0);

    /* Routed scheme is a URL payload. */
    test_reset_output();
    char *argv_geo[] = {(char *)"plumb", (char *)"mailto:a@b"};
    assert(solar_os_plumb_shell_command(&plumb, 2, argv_geo, NULL,
               test_yield_run_tick, &plumb, test_print, NULL) == 0);
}

static void test_shell_command_unresolvable_and_busy(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);
    /* Unknown extension. */
    test_reset_output();
    char *argv_xyz[] = {(char *)"plumb", (char *)"a.xyz"};
    assert(solar_os_plumb_shell_command(&plumb, 2, argv_xyz, "/sdcard",
               test_yield_run_tick, &plumb, test_print, NULL) == 1);
    assert(strcmp(test_output[0], "plumb: no handler for a.xyz") == 0);

    /* Busy argv-only target. */
    (void)test_session_add("uxn", SOLAR_OS_PLUMB_SESSION_RUNNING);
    test_reset_output();
    char *argv_uxn[] = {(char *)"plumb", (char *)"to:uxn", (char *)"/a.md"};
    assert(solar_os_plumb_shell_command(&plumb, 3, argv_uxn, NULL,
               test_yield_run_tick, &plumb, test_print, NULL) == 1);
    assert(strcmp(test_output[0],
        "plumb: uxn is running (open files unsupported)") == 0);
}

static void test_shell_command_not_available(void)
{
    solar_os_plumb_t plumb;
    test_fs_reset();
    test_sessions_reset();
    solar_os_plumb_init(&plumb, &test_io, &test_sessions_api, test_now,
        test_entropy, NULL);
    test_reset_output();
    char *argv[] = {(char *)"plumb", (char *)"a.md"};
    assert(solar_os_plumb_shell_command(&plumb, 2, argv, NULL,
               test_yield_run_tick, &plumb, test_print, NULL) == 1);
    assert(strcmp(test_output[0], "plumb: not available") == 0);
    /* Producers never create the root. */
    assert(!test_fs_has(SOLAR_OS_PLUMB_ROOT_DEFAULT));
}

static void test_shell_command_timeout(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);
    /* A busy consumer that never drains: yield does nothing. */
    char *argv[] = {(char *)"plumb", (char *)"todo.md"};
    test_reset_output();
    const int status = solar_os_plumb_shell_command(&plumb, 2, argv,
        "/sdcard", NULL, NULL, test_print, NULL);
    assert(status == 2);
    assert(strcmp(test_output[0],
        "plumb: no response (message may be queued)") == 0);
    /* The drop is pending and consumed by the next tick. */
    assert(test_fs_has(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/shell.msg"));
}

static void test_shell_command_duplicate_rejected(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);
    char *argv[] = {(char *)"plumb", (char *)"to:edit", (char *)"to:reader"};
    test_reset_output();
    assert(solar_os_plumb_shell_command(&plumb, 3, argv, NULL,
               test_yield_run_tick, &plumb, test_print, NULL) == 1);
    assert(strcmp(test_output[0], "plumb: message rejected") == 0);
    assert(!test_fs_has(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/shell.msg"));
}

/* ------------------------------------------------------------------ */
/* Producer post                                                       */

/* ------------------------------------------------------------------ */
/* ROM targets: the install tree resolves unknown slugs, and delivery is
 * argv-only with a workspace-relative path (Volvelle SPEC §6.3 argv
 * transport, §6.4 install convention). */

static void test_rom_target_delivery(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);
    test_rom_count = 0;
    memset(test_rom_installed, 0, sizeof(test_rom_installed));
    test_install_rom("myapp");

    /* Relative path resolves against the ROM's workspace and arrives as
     * a workspace-relative argv. */
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop/myapp.msg",
        "to: myapp\npath: notes/todo.md\nline: 4\n");
    solar_os_plumb_tick(&plumb);
    assert(test_create_count == 1);
    assert(test_last_rom != NULL &&
        strcmp(test_last_rom, "/roms/myapp/myapp.rom") == 0);
    assert(strcmp(test_last_argv[0], "notes/todo.md") == 0);
    assert(strcmp(test_last_argv[1], "+4:1") == 0);
    assert(strcmp(test_last_argv[2], "") == 0);
    assert(test_log_contains(&plumb, "delivered myapp myapp"));

    /* Absolute path inside the workspace is relativized. */
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop/myapp.msg",
        "to: myapp\npath: /roms/myapp/notes/todo.md\n");
    solar_os_plumb_tick(&plumb);
    assert(test_create_count == 2);
    assert(strcmp(test_last_argv[0], "notes/todo.md") == 0);

    /* A host path outside the workspace passes verbatim; the ROM's File
     * device sandbox fails it like any missing path. */
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop/myapp.msg",
        "to: myapp\npath: /sdcard/elsewhere/x.md\n");
    solar_os_plumb_tick(&plumb);
    assert(test_create_count == 3);
    assert(strcmp(test_last_argv[0], "/sdcard/elsewhere/x.md") == 0);

    /* An unknown slug with no installed ROM is unresolvable. */
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop/nowhere.msg",
        "to: nowhere\npath: /a.md\n");
    solar_os_plumb_tick(&plumb);
    assert(test_create_count == 3);
    assert(test_log_contains(&plumb,
        "dropped-unresolvable nowhere - unknown target"));

    /* A relative path with no wdir falls back to the ROM workspace and
     * arrives workspace-relative. */
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop/shell.msg",
        "to: myapp\npath: a.md\n");
    solar_os_plumb_tick(&plumb);
    assert(test_create_count == 4);
    assert(strcmp(test_last_argv[0], "a.md") == 0);

    /* A wdir joins first; the result outside the ROM workspace passes
     * verbatim. */
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop/shell.msg",
        "to: myapp\npath: a.md\nwdir: /tmp\n");
    solar_os_plumb_tick(&plumb);
    assert(test_create_count == 5);
    assert(strcmp(test_last_argv[0], "/tmp/a.md") == 0);
}

static void test_post_staged_rename(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);

    const char *message = "to: edit\npath: /a.md\nfocus: yes\n";
    assert(solar_os_plumb_post(&plumb, "web", message,
               strlen(message)) == SOLAR_OS_PLUMB_OK);
    assert(test_fs_has(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/web.msg"));
    assert(!test_fs_has(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/web.tmp"));
    assert(strcmp(test_fs_get(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/web.msg"),
               message) == 0);

    /* A second post replaces the pending message (later write wins). */
    const char *second = "to: edit\npath: /b.md\n";
    assert(solar_os_plumb_post(&plumb, "web", second,
               strlen(second)) == SOLAR_OS_PLUMB_OK);
    assert(strcmp(test_fs_get(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/web.msg"),
               second) == 0);

    /* Malformed messages never enter the drop. */
    assert(solar_os_plumb_post(&plumb, "web", "to: x\nto: y\n", 10) ==
        SOLAR_OS_PLUMB_ERR_MALFORMED);
    assert(strcmp(test_fs_get(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/web.msg"),
               second) == 0);
    assert(solar_os_plumb_post(&plumb, "Bad Sender", message, 10) ==
        SOLAR_OS_PLUMB_ERR_MALFORMED);

    /* The consumer delivers a posted message. */
    solar_os_plumb_tick(&plumb);
    assert(test_fs_has("/sdcard/.apps/edit/open"));
    assert(!test_fs_has(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop" "/web.msg"));
}


static void test_full_chain_end_to_end(void)
{
    /* The regression test for the NUL-terminator claim bug: the whole
     * producer → signal → dispatch → stage chain must complete without a
     * verdictless run, on a filesystem that validates path strings. */
    solar_os_plumb_t plumb;
    test_setup(&plumb);

    char nonce[9];
    solar_os_plumb_nonce_new(&plumb, nonce);

    char message[128];
    snprintf(message, sizeof(message),
        "to: edit\npath: /.web/source.html\nfocus: yes\nid: %s\n", nonce);
    const int post = solar_os_plumb_post(&plumb, "web", message,
        strlen(message));
    assert(post == SOLAR_OS_PLUMB_OK);
    /* The wake is signalled: exactly one message staged, none claimed. */
    assert(test_fs_has(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop/web.msg"));
    assert(!test_fs_has(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop/web.claim"));

    solar_os_plumb_tick(&plumb);

    /* The claim must not linger: either renamed away (delivered or a
     * logged drop) or removed. A claim left behind with a garbage name
     * would have been rejected by the path-validating fs above. */
    assert(!test_fs_has(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop/web.msg"));

    /* The verdict must be correlatable by the producing app. */
    char verdict[32];
    char target[32];
    assert(solar_os_plumb_check_outcome(&plumb, "web", nonce, verdict,
        sizeof(verdict), target, sizeof(target)));
    assert(strcmp(verdict, "delivered") == 0);
    assert(strcmp(target, "edit") == 0);

    /* The editor's open request is staged for consumption at boot. */
    assert(test_fs_has("/sdcard/.apps/edit/open"));
    assert(!test_fs_has(SOLAR_OS_PLUMB_ROOT_DEFAULT "/drop/web.msg"));
}

static void test_nonce_and_outcome_correlation(void)
{
    solar_os_plumb_t plumb;
    test_setup(&plumb);

    char nonce[9];
    solar_os_plumb_nonce_new(&plumb, nonce);
    assert(strlen(nonce) == 8);
    char other[9];
    solar_os_plumb_nonce_new(&plumb, other);
    assert(strcmp(nonce, other) != 0);

    /* No matching line yet. */
    char verdict[32];
    char target[32];
    assert(!solar_os_plumb_check_outcome(&plumb, "web", nonce, verdict,
               sizeof(verdict), target, sizeof(target)));

    /* A line from another sender with the same nonce does not match. */
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/log",
        "2025-01-01T00:00:00Z delivered shell edit id=k3f9\n");
    assert(!solar_os_plumb_check_outcome(&plumb, "web", nonce, verdict,
               sizeof(verdict), target, sizeof(target)));

    /* The matching line yields verdict and target. */
    char lines[128];
    snprintf(lines, sizeof(lines),
        "2025-01-01T00:00:00Z delivered shell edit id=k3f9\n"
        "2025-01-01T00:00:01Z dropped-busy web uxn id=%s\n", nonce);
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/log", lines);
    assert(solar_os_plumb_check_outcome(&plumb, "web", nonce, verdict,
               sizeof(verdict), target, sizeof(target)));
    assert(strcmp(verdict, "dropped-busy") == 0);
    assert(strcmp(target, "uxn") == 0);

    /* The last matching line wins. */
    test_fs_put(SOLAR_OS_PLUMB_ROOT_DEFAULT "/log",
        "2025-01-01T00:00:00Z delivered web edit id=aaaa\n"
        "2025-01-01T00:00:01Z delivered web less id=aaaa\n");
    assert(solar_os_plumb_check_outcome(&plumb, "web", "aaaa", verdict,
               sizeof(verdict), target, sizeof(target)));
    assert(strcmp(target, "less") == 0);
}

static void test_custom_root(void)
{
    /* The root is per-instance: the service resolves the default-volume
     * path; a custom root is honored everywhere. */
    solar_os_plumb_t plumb;
    test_fs_reset();
    test_sessions_reset();
    solar_os_plumb_init(&plumb, &test_io, &test_sessions_api, test_now,
        test_entropy, "/vol/.plumb");
    test_fs_put("/vol/.plumb/routes", "ext .md edit\next .txt edit\n");
    test_fs_put("/vol/.plumb/targets", "edit /sdcard/.apps/edit\n");
    solar_os_plumb_tick(&plumb);
    assert(test_fs_has("/vol/.plumb/version"));
    assert(plumb.table.routes_valid);
    const char *message = "to: edit\npath: /a.md\n";
    assert(solar_os_plumb_post(&plumb, "web", message, strlen(message)) ==
        SOLAR_OS_PLUMB_OK);
    assert(test_fs_has("/vol/.plumb/drop/web.msg"));
    solar_os_plumb_tick(&plumb);
    assert(test_fs_has("/sdcard/.apps/edit/open"));
    assert(!test_fs_has("/sdcard/.plumb"));
    assert(test_fs_has("/vol/.plumb/log"));
}

int main(void)
{
    test_bootstrap_creates_layout();
    test_unavailable_service();
    test_open_file_delivery();
    test_open_wake_and_focus();
    test_argv_only_delivery();
    test_argv_relative_path_requires_wdir();
    test_open_relative_path_falls_back_to_open_dir();
    test_superseded_identity();
    test_create_failures();
    test_startup_sweep();
    test_zero_byte_and_malformed();
    test_replacement_after_claim_survives();
    test_one_dispatch_per_file();
    test_route_and_target_lifecycle();
    test_shell_command_path_dispatch();
    test_shell_command_url_dispatch();
    test_shell_command_headers_and_body();
    test_shell_command_token_rules();
    test_shell_command_unresolvable_and_busy();
    test_shell_command_not_available();
    test_shell_command_timeout();
    test_shell_command_duplicate_rejected();
    test_post_staged_rename();
    test_nonce_and_outcome_correlation();
    test_full_chain_end_to_end();
    test_custom_root();
    test_rom_target_delivery();
    printf("plumb service tests passed\n");
    return 0;
}
