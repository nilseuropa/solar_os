#include "solar_os_shell_commands.h"

#include <dirent.h>
#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "solar_os_shell.h"
#include "solar_os_shell_common.h"
#include "solar_os_shell_io.h"
#include "solar_os_keys.h"
#include "solar_os_memory.h"
#include "solar_os_storage.h"
#include "solar_os_task.h"
#include "solar_os_zip.h"
#include "solar_os_utf8.h"

#define SHELL_PATH_MAX SOLAR_OS_STORAGE_LONG_PATH_MAX
#define SHELL_CAT_MAX_BYTES 4096
#define SHELL_ZIP_SOURCE_MAX 64
#define SHELL_ZIP_TASK_STACK 24576
#define SHELL_ZIP_TASK_PRIORITY 4
SOLAR_OS_TASK_REQUIRE_FOREGROUND_STACK(SHELL_ZIP_TASK_STACK);
#define SHELL_ZIP_WAIT_POLL_MS 20U

typedef struct {
    bool show_all;
    bool human;
} shell_ls_options_t;

typedef struct {
    char dir_path[SHELL_PATH_MAX];
    char dir_arg[SHELL_PATH_MAX];
    char name[SOLAR_OS_STORAGE_FILENAME_UTF8_MAX];
    char full_path[SHELL_PATH_MAX];
    char display_path[SHELL_PATH_MAX];
    size_t base_len;
    const char *name_pattern;
} shell_wildcard_path_t;

typedef bool (*shell_wildcard_match_callback_t)(solar_os_context_t *ctx,
                                                const char *full_path,
                                                const char *display_path,
                                                const char *name,
                                                void *user);

static solar_os_shell_io_t *terminal(solar_os_context_t *ctx)
{
    return solar_os_shell_context_io(ctx);
}

static bool shell_arg_has_wildcards(const char *arg)
{
    return arg != NULL && (strchr(arg, '*') != NULL || strchr(arg, '?') != NULL);
}

static const char *shell_path_basename(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

static bool shell_path_is_dir(const char *path)
{
    DIR *dir = opendir(path);
    if (dir == NULL) {
        return false;
    }

    closedir(dir);
    return true;
}

static bool shell_prepare_wildcard_path(solar_os_context_t *ctx,
                                        const char *arg,
                                        shell_wildcard_path_t *wildcard)
{
    const char *slash = strrchr(arg, '/');
    const char *dir_to_resolve = NULL;
    wildcard->base_len = slash == NULL ? 0U : (size_t)(slash - arg) + 1U;
    wildcard->name_pattern = arg + wildcard->base_len;
    if (wildcard->base_len != 0) {
        if (wildcard->base_len >= sizeof(wildcard->dir_arg)) return false;
        memcpy(wildcard->dir_arg, arg, wildcard->base_len);
        wildcard->dir_arg[wildcard->base_len] = '\0';
        if (shell_arg_has_wildcards(wildcard->dir_arg)) return false;
        dir_to_resolve = wildcard->dir_arg;
    }
    return shell_arg_has_wildcards(wildcard->name_pattern) &&
        solar_os_shell_resolve_path(ctx, dir_to_resolve, wildcard->dir_path,
                                    sizeof(wildcard->dir_path)) == ESP_OK;
}

static size_t shell_for_each_wildcard_match(solar_os_context_t *ctx,
                                            const char *command,
                                            const char *arg,
                                            shell_wildcard_match_callback_t callback,
                                            void *user,
                                            bool *had_error)
{
    solar_os_shell_io_t *term = terminal(ctx);
    if (had_error != NULL) *had_error = true;
    shell_wildcard_path_t *work = solar_os_memory_alloc(sizeof(*work),
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "shell.glob");
    if (work == NULL) {
        solar_os_shell_io_printf(term, "%s: no memory for paths\n", command);
        return 0;
    }
    if (!shell_prepare_wildcard_path(ctx, arg, work)) {
        solar_os_shell_io_printf(term, "%s: invalid wildcard path: %s\n", command, arg);
        solar_os_memory_free(work);
        return 0;
    }
    DIR *dir = opendir(work->dir_path);
    if (dir == NULL) {
        solar_os_shell_io_printf(term, "%s: cannot open %s: %s\n",
                                 command, work->dir_path, strerror(errno));
        solar_os_memory_free(work);
        return 0;
    }

    bool failed = false;
    size_t matches = 0;
    int status;
    while ((status = solar_os_storage_read_dir(dir, work->name, sizeof(work->name), NULL)) > 0) {
        if (strcmp(work->name, ".") == 0 || strcmp(work->name, "..") == 0 ||
            !solar_os_utf8_glob_match(work->name_pattern, work->name)) continue;
        matches++;
        if (callback != NULL) {
            const int displayed = snprintf(work->display_path, sizeof(work->display_path),
                                            "%.*s%s", (int)work->base_len, arg, work->name);
            if (displayed < 0 || (size_t)displayed >= sizeof(work->display_path) ||
                !solar_os_storage_join_child(work->full_path, sizeof(work->full_path),
                                             work->dir_path, work->name)) {
                failed = true;
                solar_os_shell_io_printf(term, "%s: path too long below %s\n", command, work->dir_path);
                continue;
            }
            if (!callback(ctx, work->full_path, work->display_path, work->name, user)) break;
        }
    }
    if (status < 0) {
        failed = true;
        solar_os_shell_io_printf(term, "%s: cannot read %s: %s\n", command, work->dir_path, strerror(errno));
    }
    if (had_error != NULL) *had_error = failed;
    closedir(dir);
    solar_os_memory_free(work);
    return matches;
}

static void shell_report_no_wildcard_matches(solar_os_shell_io_t *term,
                                             const char *command,
                                             const char *arg,
                                             size_t match_count,
                                             bool had_error)
{
    if (match_count == 0 && !had_error) {
        solar_os_shell_io_printf(term, "%s: no match: %s\n", command, arg);
    }
}

void solar_os_shell_cmd_cd(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *term = terminal(ctx);
    char path[SHELL_PATH_MAX];

    if (argc > 2) {
        solar_os_shell_diag_unexpected(term, "cd", argv[2], "cd [path]");
        return;
    }

    if (!solar_os_shell_resolve_path_for_command(ctx,
                                                 term,
                                                 "cd",
                                                 argc == 2 ? argv[1] : "/",
                                                 path,
                                                 sizeof(path))) {
        return;
    }

    DIR *dir = opendir(path);
    if (dir == NULL) {
        solar_os_shell_io_printf(term,
                                 "cd: cannot open %s: %s\n",
                                 argc == 2 ? argv[1] : "/",
                                 strerror(errno));
        return;
    }
    closedir(dir);

    (void)solar_os_shell_set_cwd(ctx, path);
}

static bool shell_ls_hidden_name(const char *name)
{
    return name != NULL && name[0] == '.';
}

static void shell_format_file_size(char *buffer, size_t buffer_len, off_t size, bool human)
{
    if (buffer == NULL || buffer_len == 0) {
        return;
    }

    if (size < 0) {
        strlcpy(buffer, "?", buffer_len);
        return;
    }

    if (!human) {
        snprintf(buffer, buffer_len, "%lld", (long long)size);
        return;
    }

    static const char units[] = {'B', 'K', 'M', 'G'};
    uint64_t scaled_x10 = (uint64_t)size * 10U;
    size_t unit = 0;
    while (scaled_x10 >= 10240U && unit + 1 < sizeof(units)) {
        scaled_x10 = (scaled_x10 + 512U) / 1024U;
        unit++;
    }

    if (unit == 0) {
        snprintf(buffer, buffer_len, "%lluB", (unsigned long long)(scaled_x10 / 10U));
    } else if (scaled_x10 < 100U) {
        snprintf(buffer,
                 buffer_len,
                 "%llu.%llu%c",
                 (unsigned long long)(scaled_x10 / 10U),
                 (unsigned long long)(scaled_x10 % 10U),
                 units[unit]);
    } else {
        snprintf(buffer,
                 buffer_len,
                 "%llu%c",
                 (unsigned long long)((scaled_x10 + 5U) / 10U),
                 units[unit]);
    }
}

static void shell_ls_print_entry_with_options(solar_os_shell_io_t *term,
                                              const char *full_path,
                                              const char *display_name,
                                              const shell_ls_options_t *options)
{
    struct stat st;
    const bool stat_ok = full_path != NULL && stat(full_path, &st) == 0;
    const bool is_dir = stat_ok ? S_ISDIR(st.st_mode) : shell_path_is_dir(full_path);
    char size_text[16];

    if (is_dir) {
        strlcpy(size_text, "<DIR>", sizeof(size_text));
    } else if (stat_ok) {
        shell_format_file_size(size_text,
                               sizeof(size_text),
                               st.st_size,
                               options != NULL && options->human);
    } else {
        strlcpy(size_text, "?", sizeof(size_text));
    }

    solar_os_shell_io_table_printf(term, "%8s ", size_text);
    if (is_dir) {
        solar_os_shell_io_table_write_bold(term, display_name);
        solar_os_shell_io_table_put_char(term, '/');
    } else {
        solar_os_shell_io_table_write(term, display_name);
    }
    solar_os_shell_io_table_put_char(term, '\n');
}

static void shell_list_directory(solar_os_shell_io_t *term,
                                 const char *path,
                                 const shell_ls_options_t *options)
{
    DIR *dir = opendir(path);
    if (dir == NULL) {
        solar_os_shell_io_table_printf(term, "ls: cannot open %s: %s\n", path, strerror(errno));
        return;
    }

    char name[SOLAR_OS_STORAGE_FILENAME_UTF8_MAX];
    int status;
    while ((status = solar_os_storage_read_dir(dir, name, sizeof(name), NULL)) > 0) {
        char child_path[SOLAR_OS_STORAGE_LONG_PATH_MAX];
        if ((options == NULL || !options->show_all) && shell_ls_hidden_name(name)) continue;
        if (!solar_os_storage_join_child(child_path, sizeof(child_path), path, name)) {
            solar_os_shell_io_table_printf(term, "%8s %s\n", "?", name);
            continue;
        }
        shell_ls_print_entry_with_options(term, child_path, name, options);
    }
    if (status < 0)
        solar_os_shell_io_table_printf(term, "ls: cannot finish listing %s: %s\n", path, strerror(errno));

    closedir(dir);
}

static bool shell_ls_match(solar_os_context_t *ctx,
                           const char *full_path,
                           const char *display_path,
                           const char *name,
                           void *user)
{
    solar_os_shell_io_t *term = terminal(ctx);
    const shell_ls_options_t *options = (const shell_ls_options_t *)user;

    if ((options == NULL || !options->show_all) && shell_ls_hidden_name(name)) {
        return true;
    }
    shell_ls_print_entry_with_options(term, full_path, display_path, options);
    return true;
}

static bool shell_ls_parse_options(solar_os_shell_io_t *term,
                                   int argc,
                                   char **argv,
                                   shell_ls_options_t *options,
                                   const char **path_arg)
{
    bool end_options = false;

    memset(options, 0, sizeof(*options));
    *path_arg = NULL;

    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        if (!end_options && strcmp(arg, "--") == 0) {
            end_options = true;
            continue;
        }

        if (!end_options && arg[0] == '-' && arg[1] != '\0') {
            for (const char *p = &arg[1]; *p != '\0'; p++) {
                if (*p == 'a') {
                    options->show_all = true;
                } else if (*p == 'h') {
                    options->human = true;
                } else {
                    char option[3] = {'-', *p, '\0'};
                    solar_os_shell_diag_invalid(term, "ls", "option", option, "-a or -h",
                                                "ls [-a] [-h] [path|pattern]", false);
                    return false;
                }
            }
            continue;
        }

        if (*path_arg != NULL) {
            solar_os_shell_diag_unexpected(term, "ls", arg, "ls [-a] [-h] [path|pattern]");
            return false;
        }
        *path_arg = arg;
    }

    return true;
}

void solar_os_shell_cmd_ls(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *term = terminal(ctx);
    shell_ls_options_t options;
    const char *path_arg = NULL;

    if (!shell_ls_parse_options(term, argc, argv, &options, &path_arg)) {
        return;
    }

    char path[SOLAR_OS_STORAGE_LONG_PATH_MAX];
    if (path_arg != NULL && shell_arg_has_wildcards(path_arg)) {
        bool had_error = false;
        const size_t match_count =
            shell_for_each_wildcard_match(ctx, "ls", path_arg, shell_ls_match, &options, &had_error);
        shell_report_no_wildcard_matches(term, "ls", path_arg, match_count, had_error);
        return;
    }

    if (!solar_os_shell_resolve_path_for_command(ctx, term, "ls", path_arg, path, sizeof(path))) {
        return;
    }

    struct stat st;
    if (stat(path, &st) == 0 && !S_ISDIR(st.st_mode)) {
        shell_ls_print_entry_with_options(term, path, path_arg != NULL ? path_arg : path, &options);
        return;
    }

    shell_list_directory(term, path, &options);
}

static bool shell_cat_file(solar_os_shell_io_t *term, const char *path, const char *display_path)
{
    FILE *file = fopen(path, "r");
    if (file == NULL) {
        solar_os_shell_io_printf(term, "cat: cannot open %s: %s\n", display_path, strerror(errno));
        return false;
    }

    char buffer[96];
    size_t bytes_read = 0;
    bool wrote_data = false;
    char last_char = '\0';
    while (bytes_read < SHELL_CAT_MAX_BYTES && fgets(buffer, sizeof(buffer), file) != NULL) {
        const size_t length = strlen(buffer);
        bytes_read += length;
        if (length > 0) {
            wrote_data = true;
            last_char = buffer[length - 1U];
        }
        solar_os_shell_io_write(term, buffer);
    }

    if (!feof(file)) {
        solar_os_shell_io_printf(term, "\ncat: %s: truncated\n", display_path);
    } else if (wrote_data && last_char != '\n') {
        solar_os_shell_io_newline(term);
    }

    fclose(file);
    return true;
}

typedef struct {
    solar_os_shell_io_t *term;
    bool had_error;
} shell_file_action_t;

static bool shell_cat_match(solar_os_context_t *ctx,
                            const char *full_path,
                            const char *display_path,
                            const char *name,
                            void *user)
{
    shell_file_action_t *action = (shell_file_action_t *)user;

    (void)ctx;
    (void)name;

    if (!shell_cat_file(action->term, full_path, display_path)) {
        action->had_error = true;
    }
    return true;
}

void solar_os_shell_cmd_cat(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *term = terminal(ctx);

    if (argc != 2) {
        if (argc < 2) {
            solar_os_shell_diag_missing(term, "cat", "path or pattern", "cat <path|pattern>");
        } else {
            solar_os_shell_diag_unexpected(term, "cat", argv[2], "cat <path|pattern>");
        }
        return;
    }

    if (shell_arg_has_wildcards(argv[1])) {
        bool had_error = false;
        shell_file_action_t action = {
            .term = term,
            .had_error = false,
        };
        const size_t match_count =
            shell_for_each_wildcard_match(ctx, "cat", argv[1], shell_cat_match, &action, &had_error);
        shell_report_no_wildcard_matches(term,
                                         "cat",
                                         argv[1],
                                         match_count,
                                         had_error || action.had_error);
        return;
    }

    char path[SOLAR_OS_STORAGE_LONG_PATH_MAX];
    if (!solar_os_shell_resolve_path_for_command(ctx, term, "cat", argv[1], path, sizeof(path))) {
        return;
    }
    shell_cat_file(term, path, path);
}

static bool shell_make_directory(solar_os_shell_io_t *term,
                                 const char *path,
                                 const char *display_path)
{
    if (solar_os_storage_mkdir(path) != ESP_OK) {
        solar_os_shell_io_printf(term,
                                 "mkdir: cannot create %s: %s\n",
                                 display_path,
                                 strerror(errno));
        return false;
    }

    return true;
}

void solar_os_shell_cmd_mkdir(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *term = terminal(ctx);

    if (argc < 2) {
        solar_os_shell_diag_missing(term, "mkdir", "path", "mkdir <path> [path...]");
        return;
    }

    for (int i = 1; i < argc; i++) {
        if (shell_arg_has_wildcards(argv[i])) {
            solar_os_shell_io_printf(term,
                                     "mkdir: wildcards are not supported: %s\n",
                                     argv[i]);
            continue;
        }

        char path[SOLAR_OS_STORAGE_LONG_PATH_MAX];
        if (!solar_os_shell_resolve_path_for_command(ctx, term, "mkdir", argv[i], path, sizeof(path))) {
            continue;
        }
        shell_make_directory(term, path, path);
    }
}

typedef struct {
    bool force;
    bool recursive;
} shell_rm_options_t;

typedef struct {
    solar_os_shell_io_t *term;
    shell_rm_options_t options;
    bool had_error;
} shell_rm_action_t;

static size_t trimmed_path_len(const char *path)
{
    size_t len = path != NULL ? strlen(path) : 0;

    while (len > 1 && path[len - 1] == '/') {
        len--;
    }
    return len;
}

static bool paths_equal_trimmed(const char *a, const char *b)
{
    if (a == NULL || b == NULL) {
        return false;
    }

    const size_t a_len = trimmed_path_len(a);
    const size_t b_len = trimmed_path_len(b);

    return a_len == b_len && strncmp(a, b, a_len) == 0;
}

static bool shell_path_is_protected_root(const char *path)
{
    return paths_equal_trimmed(path, "/") ||
           paths_equal_trimmed(path, solar_os_storage_mount_point());
}

static bool shell_remove_file(solar_os_shell_io_t *term,
                              const char *path,
                              const char *display_path,
                              const shell_rm_options_t *options)
{
    if (solar_os_storage_remove(path) == ESP_OK) {
        return true;
    }

    if (options != NULL && options->force && errno == ENOENT) {
        return true;
    }

    solar_os_shell_io_printf(term, "rm: cannot remove %s: %s\n", display_path, strerror(errno));
    return false;
}

static bool shell_remove_empty_directory(solar_os_shell_io_t *term,
                                         const char *path,
                                         const char *display_path)
{
    if (solar_os_storage_rmdir(path) == ESP_OK) {
        return true;
    }

    solar_os_shell_io_printf(term, "rm: cannot remove %s: %s\n", display_path, strerror(errno));
    return false;
}

static bool shell_remove_recursive(solar_os_shell_io_t *term,
                                   const char *path,
                                   const char *display_path,
                                   const shell_rm_options_t *options)
{
    if (shell_path_is_protected_root(path)) {
        solar_os_shell_io_printf(term, "rm: refusing to remove root: %s\n", display_path);
        return false;
    }

    typedef struct remove_frame {
        struct remove_frame *parent;
        DIR *dir;
        size_t path_len;
        size_t display_len;
    } remove_frame_t;
    char *scratch = solar_os_memory_alloc(2U * SHELL_PATH_MAX + SOLAR_OS_STORAGE_FILENAME_UTF8_MAX,
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "shell.rm");
    if (scratch == NULL) {
        solar_os_shell_io_printf(term, "rm: no memory for paths\n");
        return false;
    }

    char *current = scratch;
    char *display = current + SHELL_PATH_MAX;
    char *name = display + SHELL_PATH_MAX;
    memcpy(current, path, strlen(path) + 1U);
    memcpy(display, display_path, strlen(display_path) + 1U);

    remove_frame_t *top = NULL;
    bool ok = true;
    bool visit = true;
    do {
        if (visit) {
            if (shell_path_is_protected_root(current)) {
                solar_os_shell_io_printf(term, "rm: refusing to remove root: %s\n", display);
                ok = false;
                visit = false;
                continue;
            }
            DIR *dir = opendir(current);
            if (dir == NULL) {
                if (!shell_remove_file(term, current, display, options)) ok = false;
            } else {
                remove_frame_t *frame = solar_os_memory_alloc(sizeof(*frame),
                    SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "shell.rm.frame");
                if (frame == NULL) {
                    closedir(dir);
                    solar_os_shell_io_printf(term, "rm: no memory for %s\n", display);
                    ok = false;
                } else {
                    *frame = (remove_frame_t){top, dir, strlen(current), strlen(display)};
                    top = frame;
                }
            }
        }
        visit = false;
        if (top != NULL) {
            current[top->path_len] = '\0';
            display[top->display_len] = '\0';
            const int status = solar_os_storage_read_dir(top->dir, name, SOLAR_OS_STORAGE_FILENAME_UTF8_MAX, NULL);
            if (status <= 0) {
                if (status < 0) {
                    solar_os_shell_io_printf(term, "rm: cannot read %s: %s\n", display, strerror(errno));
                    ok = false;
                }
                closedir(top->dir);
                if (status == 0 && !shell_remove_empty_directory(term, current, display)) ok = false;
                remove_frame_t *previous = top->parent;
                solar_os_memory_free(top);
                top = previous;
            } else if (strcmp(name, ".") != 0 && strcmp(name, "..") != 0) {
                if (solar_os_storage_join_child(current, SHELL_PATH_MAX, current, name) &&
                    solar_os_storage_join_child(display, SHELL_PATH_MAX, display, name)) {
                    visit = true;
                } else {
                    current[top->path_len] = '\0';
                    display[top->display_len] = '\0';
                    solar_os_shell_io_printf(term, "rm: path too long below %s\n", display);
                    ok = false;
                }
            }
        }
    } while (top != NULL || visit);
    solar_os_memory_free(scratch);
    return ok;
}

static bool shell_remove_path(solar_os_shell_io_t *term,
                              const char *path,
                              const char *display_path,
                              const shell_rm_options_t *options)
{
    if (shell_path_is_dir(path)) {
        if (options != NULL && options->recursive) {
            return shell_remove_recursive(term, path, display_path, options);
        }
        if (options != NULL && options->force) {
            return shell_remove_empty_directory(term, path, display_path);
        }

        solar_os_shell_io_printf(term,
                                 "rm: %s is a directory; use rm -f for empty dirs or rm -rf recursively\n",
                                 display_path);
        return false;
    }

    return shell_remove_file(term, path, display_path, options);
}

static bool shell_rm_match(solar_os_context_t *ctx,
                           const char *full_path,
                           const char *display_path,
                           const char *name,
                           void *user)
{
    shell_rm_action_t *action = (shell_rm_action_t *)user;

    (void)ctx;
    (void)name;

    if (!shell_remove_path(action->term, full_path, display_path, &action->options)) {
        action->had_error = true;
    }
    return true;
}

static bool shell_rm_parse_options(solar_os_shell_io_t *term,
                                   int argc,
                                   char **argv,
                                   shell_rm_options_t *options,
                                   int *first_path)
{
    memset(options, 0, sizeof(*options));
    *first_path = 1;

    while (*first_path < argc && argv[*first_path][0] == '-' && argv[*first_path][1] != '\0') {
        if (strcmp(argv[*first_path], "--") == 0) {
            (*first_path)++;
            break;
        }

        for (const char *p = &argv[*first_path][1]; *p != '\0'; p++) {
            if (*p == 'f') {
                options->force = true;
            } else if (*p == 'r' || *p == 'R') {
                options->recursive = true;
            } else {
                solar_os_shell_io_printf(term, "rm: unsupported option: -%c\n", *p);
                return false;
            }
        }
        (*first_path)++;
    }

    if (*first_path >= argc) {
        solar_os_shell_diag_missing(term, "rm", "path or pattern",
                                    "rm [-f|-rf] <path|pattern> [path|pattern...]");
        return false;
    }

    return true;
}

void solar_os_shell_cmd_rm(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *term = terminal(ctx);
    shell_rm_options_t options;
    int first_path = 1;

    if (!shell_rm_parse_options(term, argc, argv, &options, &first_path)) {
        return;
    }

    for (int i = first_path; i < argc; i++) {
        if (shell_arg_has_wildcards(argv[i])) {
            bool had_error = false;
            shell_rm_action_t action = {
                .term = term,
                .options = options,
                .had_error = false,
            };
            const size_t match_count =
                shell_for_each_wildcard_match(ctx, "rm", argv[i], shell_rm_match, &action, &had_error);
            if (!options.force) {
                shell_report_no_wildcard_matches(term,
                                                 "rm",
                                                 argv[i],
                                                 match_count,
                                                 had_error || action.had_error);
            }
            continue;
        }

        char path[SHELL_PATH_MAX];
        if (!solar_os_shell_resolve_path_for_command(ctx, term, "rm", argv[i], path, sizeof(path))) {
            continue;
        }
        shell_remove_path(term, path, path, &options);
    }
}

typedef struct {
    solar_os_shell_io_t *term;
    const char *dest_path;
    const char *command;
    bool dest_is_dir;
    bool move;
    bool recursive;
    bool cancelled;
} shell_copy_move_action_t;

typedef struct {
    DIR *dir;
    size_t source_len;
    size_t dest_len;
} shell_copy_dir_t;

static bool shell_copy_cancelled(void *user)
{
    shell_copy_move_action_t *action = user;
    uint8_t keys[8];
    size_t count = 0;
    if (solar_os_shell_io_poll_input(action->term, keys, sizeof(keys), &count) == ESP_OK) {
        for (size_t i = 0; i < count; i++) {
            if (keys[i] == SOLAR_OS_KEY_APP_EXIT || keys[i] == 0x1dU || keys[i] == 0x03U) {
                action->cancelled = true;
                break;
            }
        }
    }
    return action->cancelled;
}

static bool shell_copy_enter_dir(shell_copy_dir_t *frame, const char *source, const char *dest)
{
    DIR *dir = opendir(source);
    if (dir == NULL) {
        return false;
    }
    if (solar_os_storage_mkdir(dest) != ESP_OK &&
        (errno != EEXIST || !shell_path_is_dir(dest))) {
        const int error = errno;
        closedir(dir);
        errno = error;
        return false;
    }
    *frame = (shell_copy_dir_t){.dir = dir, .source_len = strlen(source), .dest_len = strlen(dest)};
    return true;
}

static esp_err_t shell_copy_directory(shell_copy_move_action_t *action,
                                      const char *source, const char *dest)
{
    typedef struct copy_frame {
        struct copy_frame *parent;
        shell_copy_dir_t dir;
    } copy_frame_t;
    char *source_path = solar_os_memory_alloc(2U * SHELL_PATH_MAX + SOLAR_OS_STORAGE_FILENAME_UTF8_MAX,
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "shell.cp.paths");
    if (source_path == NULL) {
        errno = ENOMEM;
        return ESP_ERR_NO_MEM;
    }
    char *dest_path = source_path + SHELL_PATH_MAX;
    char *name = dest_path + SHELL_PATH_MAX;
    memcpy(source_path, source, strlen(source) + 1U);
    memcpy(dest_path, dest, strlen(dest) + 1U);

    copy_frame_t *top = NULL;
    int error = 0;
    bool enter = true;
    while (error == 0 && (enter || top != NULL)) {
        if (shell_copy_cancelled(action)) {
            error = ECANCELED;
            break;
        }
        if (enter) {
            copy_frame_t *frame = solar_os_memory_alloc(sizeof(*frame),
                SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "shell.cp.frame");
            if (frame == NULL) {
                error = ENOMEM;
                break;
            }
            if (!shell_copy_enter_dir(&frame->dir, source_path, dest_path)) {
                error = errno != 0 ? errno : EIO;
                solar_os_memory_free(frame);
                break;
            }
            frame->parent = top;
            top = frame;
            enter = false;
        }
        source_path[top->dir.source_len] = '\0';
        dest_path[top->dir.dest_len] = '\0';
        const int status = solar_os_storage_read_dir(top->dir.dir, name, SOLAR_OS_STORAGE_FILENAME_UTF8_MAX, NULL);
        if (status <= 0) {
            if (status < 0) error = errno != 0 ? errno : EIO;
            if (closedir(top->dir.dir) != 0 && error == 0) error = errno != 0 ? errno : EIO;
            copy_frame_t *previous = top->parent;
            solar_os_memory_free(top);
            top = previous;
            continue;
        }
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
        if (!solar_os_storage_join_child(source_path, SHELL_PATH_MAX, source_path, name) ||
            !solar_os_storage_join_child(dest_path, SHELL_PATH_MAX, dest_path, name)) {
            error = ENAMETOOLONG;
            break;
        }
        struct stat st;
        if (stat(source_path, &st) != 0) {
            error = errno != 0 ? errno : EIO;
        } else if (S_ISDIR(st.st_mode)) {
            enter = true;
        } else if (!S_ISREG(st.st_mode)) {
            error = ENOTSUP;
        } else if (solar_os_storage_copy_file_progress_cancel(source_path, dest_path,
                    NULL, shell_copy_cancelled, action) != ESP_OK) {
            error = errno != 0 ? errno : EIO;
        }
    }
    while (top != NULL) {
        closedir(top->dir.dir);
        copy_frame_t *previous = top->parent;
        solar_os_memory_free(top);
        top = previous;
    }
    solar_os_memory_free(source_path);
    if (error != 0) {
        errno = error;
        return ESP_FAIL;
    }
    return ESP_OK;
}

static bool shell_copy_names_may_alias(const char *source, const char *source_name,
                                      size_t source_len, const char *target,
                                      const char *target_name, size_t target_len)
{
    const size_t source_end = (size_t)(source_name - source) + source_len;
    const size_t target_end = (size_t)(target_name - target) + target_len;
    const size_t scratch_bytes = (source_end > target_end ? source_end : target_end) + 1U;
    char *prefix = solar_os_memory_alloc(scratch_bytes + SOLAR_OS_STORAGE_FILENAME_UTF8_MAX,
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "shell.cp.alias");
    if (prefix == NULL) return true;
    memcpy(prefix, target, target_end);
    prefix[target_end] = '\0';
    struct stat target_info;
    if (stat(prefix, &target_info) != 0) {
        solar_os_memory_free(prefix);
        return false;
    }

    memcpy(prefix, source, source_end);
    prefix[source_end] = '\0';
    struct stat source_info;
    if (stat(prefix, &source_info) == 0 && source_info.st_ino != 0 && target_info.st_ino != 0) {
        solar_os_memory_free(prefix);
        return source_info.st_dev == target_info.st_dev && source_info.st_ino == target_info.st_ino;
    }

    /* FAT can resolve a long name and an 8.3 alias to the same entry. */
    const size_t parent_len = (size_t)(source_name - source);
    prefix[parent_len > 1U ? parent_len - 1U : 1U] = '\0';
    DIR *dir = opendir(prefix);
    if (dir == NULL) {
        solar_os_memory_free(prefix);
        return true;
    }
    const bool same_casefold = source_len == target_len &&
        strncasecmp(source_name, target_name, source_len) == 0;
    bool found_source = false;
    bool found_target = false;
    char *name = prefix + scratch_bytes;
    while (!(found_source && found_target) &&
           solar_os_storage_read_dir(dir, name, SOLAR_OS_STORAGE_FILENAME_UTF8_MAX, NULL) > 0) {
        const size_t len = strlen(name);
        const int cmp_source = same_casefold ? strncmp(name, source_name, source_len) :
            strncasecmp(name, source_name, source_len);
        const int cmp_target = same_casefold ? strncmp(name, target_name, target_len) :
            strncasecmp(name, target_name, target_len);
        found_source |= len == source_len && cmp_source == 0;
        found_target |= len == target_len && cmp_target == 0;
    }
    closedir(dir);
    solar_os_memory_free(prefix);
    return !(found_source && found_target);
}

static bool shell_copy_target_overlaps(const char *source, const char *target)
{
    char source_mount[SOLAR_OS_STORAGE_MOUNT_POINT_MAX];
    char target_mount[SOLAR_OS_STORAGE_MOUNT_POINT_MAX];
    if (solar_os_storage_path_mount_point(source, source_mount, sizeof(source_mount)) == ESP_OK &&
        solar_os_storage_path_mount_point(target, target_mount, sizeof(target_mount)) == ESP_OK &&
        strcmp(source_mount, target_mount) != 0) {
        const size_t len = strlen(source);
        return len > 1U && strncasecmp(source, target, len) == 0 && target[len] == '/';
    }

    const char *source_name = source + 1U;
    const char *target_name = target + 1U;
    while (*source_name != '\0' && *target_name != '\0') {
        const size_t source_len = strcspn(source_name, "/");
        const size_t target_len = strcspn(target_name, "/");
        if (source_len != target_len || memcmp(source_name, target_name, source_len) != 0) {
            if (!shell_copy_names_may_alias(source, source_name, source_len,
                                            target, target_name, target_len)) {
                return false;
            }
            /* An ambiguous FAT name can span multiple components via '\\'. */
            if (memchr(source_name, '\\', source_len) || memchr(target_name, '\\', target_len)) {
                return true;
            }
        }
        source_name += source_len;
        target_name += target_len;
        if (*source_name == '/') source_name++;
        if (*target_name == '/') target_name++;
    }
    return *source_name == '\0';
}

static void shell_copy_or_move_path(shell_copy_move_action_t *action,
                                    const char *source_path,
                                    const char *source_display,
                                    const char *name)
{
    char final_dest[SOLAR_OS_STORAGE_LONG_PATH_MAX];
    const char *target_path = action->dest_path;

    if (action->dest_is_dir) {
        const char *target_name = name != NULL && name[0] != '\0' ? name : shell_path_basename(source_path);
        if (target_name[0] != '\0') {
            if (!solar_os_storage_join_child(final_dest, sizeof(final_dest), action->dest_path, target_name)) {
                solar_os_shell_io_printf(action->term, "%s: destination path too long: %s\n",
                    action->command, action->dest_path);
                return;
            }
            target_path = final_dest;
        }
    }

    esp_err_t err;
    if (action->move) {
        err = solar_os_storage_rename(source_path, target_path);
    } else {
        struct stat source_info;
        const bool source_is_dir = stat(source_path, &source_info) == 0 &&
            S_ISDIR(source_info.st_mode);
        if (source_is_dir) {
            if (!action->recursive) {
                solar_os_shell_io_printf(action->term,
                    "cp: %s is a directory; use cp -r\n", source_display);
                return;
            }
            if (shell_copy_target_overlaps(source_path, target_path)) {
                solar_os_shell_io_printf(action->term,
                    "cp: destination may be the source directory or inside it: %s\n", target_path);
                return;
            }
            err = shell_copy_directory(action, source_path, target_path);
        } else if (action->recursive) {
            if (shell_copy_target_overlaps(source_path, target_path)) {
                errno = EINVAL;
                err = ESP_ERR_INVALID_ARG;
            } else if (shell_copy_cancelled(action)) {
                errno = ECANCELED;
                err = ESP_ERR_INVALID_STATE;
            } else {
                err = solar_os_storage_copy_file_progress_cancel(source_path, target_path,
                    NULL, shell_copy_cancelled, action);
            }
        } else {
            err = solar_os_storage_copy_file(source_path, target_path);
        }
    }
    if (err != ESP_OK) {
        solar_os_shell_io_printf(action->term,
                                 "%s: cannot %s %s to %s: %s\n",
                                 action->command,
                                 action->move ? "move" : "copy",
                                 source_display,
                                 target_path,
                                 strerror(errno));
    }
}

static bool shell_copy_move_match(solar_os_context_t *ctx,
                                  const char *full_path,
                                  const char *display_path,
                                  const char *name,
                                  void *user)
{
    shell_copy_move_action_t *action = (shell_copy_move_action_t *)user;

    (void)ctx;

    shell_copy_or_move_path(action, full_path, display_path, name);
    return action->dest_is_dir && !action->cancelled;
}

static void shell_cmd_copy_move(solar_os_context_t *ctx, int argc, char **argv, bool move)
{
    solar_os_shell_io_t *term = terminal(ctx);
    const char *command = move ? "mv" : "cp";
    const char *usage = move ? "mv <source|pattern> <dest>" : "cp [-r] [--] <source|pattern> <dest>";
    int first_path = 1;
    const bool recursive = !move && first_path < argc && strcmp(argv[first_path], "-r") == 0;
    if (recursive) {
        first_path++;
    }
    if (!move && first_path < argc && strcmp(argv[first_path], "--") == 0) {
        first_path++;
    }

    if (argc - first_path != 2) {
        if (argc <= first_path) {
            solar_os_shell_diag_missing(term, command, "source or pattern", usage);
        } else if (argc == first_path + 1) {
            solar_os_shell_diag_missing(term, command, "destination", usage);
        } else {
            solar_os_shell_diag_unexpected(term, command, argv[first_path + 2], usage);
        }
        return;
    }
    const char *source_arg = argv[first_path];
    const char *dest_arg = argv[first_path + 1];
    if (shell_arg_has_wildcards(dest_arg)) {
        solar_os_shell_io_printf(term,
                                 "%s: destination wildcards are not supported\n",
                                 command);
        return;
    }

    char dest[SOLAR_OS_STORAGE_LONG_PATH_MAX];
    if (!solar_os_shell_resolve_path_for_command(ctx, term, command, dest_arg, dest, sizeof(dest))) {
        return;
    }
    shell_copy_move_action_t action = {
        .term = term,
        .dest_path = dest,
        .command = command,
        .dest_is_dir = shell_path_is_dir(dest),
        .move = move,
        .recursive = recursive,
    };

    if (shell_arg_has_wildcards(source_arg)) {
        bool had_error = false;
        const size_t match_count =
            shell_for_each_wildcard_match(ctx, command, source_arg, NULL, NULL, &had_error);
        shell_report_no_wildcard_matches(term, command, source_arg, match_count, had_error);
        if (match_count == 0 || had_error) {
            return;
        }
        if (match_count > 1 && !action.dest_is_dir) {
            solar_os_shell_io_printf(term,
                                     "%s: destination must be a directory for multiple sources: %s\n",
                                     command,
                                     dest);
            return;
        }

        (void)shell_for_each_wildcard_match(ctx,
                                            command,
                                            source_arg,
                                            shell_copy_move_match,
                                            &action,
                                            &had_error);
        return;
    }

    char source[SOLAR_OS_STORAGE_LONG_PATH_MAX];
    if (!solar_os_shell_resolve_path_for_command(ctx, term, command, source_arg, source, sizeof(source))) {
        return;
    }
    shell_copy_or_move_path(&action, source, source, NULL);
}

void solar_os_shell_cmd_mv(solar_os_context_t *ctx, int argc, char **argv)
{
    shell_cmd_copy_move(ctx, argc, argv, true);
}

void solar_os_shell_cmd_cp(solar_os_context_t *ctx, int argc, char **argv)
{
    shell_cmd_copy_move(ctx, argc, argv, false);
}

typedef struct {
    solar_os_shell_io_t *term;
    const char **sources;
    size_t count;
    size_t capacity;
    bool had_error;
} shell_zip_source_list_t;

static bool shell_zip_add_source(shell_zip_source_list_t *list,
                                 const char *command,
                                 const char *path,
                                 const char *display_path)
{
    if (list->count >= list->capacity) {
        solar_os_shell_io_printf(list->term,
                                 "%s: too many sources, limit is %u\n",
                                 command,
                                 (unsigned)list->capacity);
        list->had_error = true;
        return false;
    }

    const size_t bytes = strlen(path) + 1U;
    if (bytes > SHELL_PATH_MAX) {
        solar_os_shell_io_printf(list->term, "%s: path too long: %s\n", command,
                                 display_path != NULL ? display_path : path);
        list->had_error = true;
        return false;
    }
    char *copy = solar_os_memory_alloc(bytes, SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "shell.zip.path");
    if (copy == NULL) {
        solar_os_shell_io_printf(list->term, "%s: no memory for source path\n", command);
        list->had_error = true;
        return false;
    }
    memcpy(copy, path, bytes);
    list->sources[list->count++] = copy;
    return true;
}

static bool shell_zip_match(solar_os_context_t *ctx,
                            const char *full_path,
                            const char *display_path,
                            const char *name,
                            void *user)
{
    shell_zip_source_list_t *list = (shell_zip_source_list_t *)user;

    (void)ctx;
    (void)name;

    return shell_zip_add_source(list, "zip", full_path, display_path);
}

typedef struct {
    solar_os_shell_io_t *term;
    bool list;
} shell_zip_progress_t;

typedef struct {
    solar_os_shell_io_t *term;
    const char *archive;
    const char **sources;
    size_t source_count;
    bool store_only;
    volatile bool done;
    esp_err_t result;
} shell_zip_create_request_t;

static const char *shell_zip_method_name(uint16_t method)
{
    switch (method) {
    case 0:
        return "store";
    case 8:
        return "deflate";
    default:
        return "?";
    }
}

static void shell_zip_progress(const solar_os_zip_event_info_t *info, void *user)
{
    shell_zip_progress_t *progress = (shell_zip_progress_t *)user;
    solar_os_shell_io_t *term = progress != NULL ? progress->term : NULL;

    if (term == NULL || info == NULL) {
        return;
    }

    if (progress->list) {
        solar_os_shell_io_table_printf(term,
                                 "%10" PRIu32 "  %-7s  %s\n",
                                 info->uncompressed_size,
                                 shell_zip_method_name(info->method),
                                 info->archive_name);
        return;
    }

    switch (info->event) {
    case SOLAR_OS_ZIP_EVENT_ADD:
        solar_os_shell_io_printf(term, "adding: %s\n", info->archive_name);
        break;
    case SOLAR_OS_ZIP_EVENT_DIRECTORY:
        solar_os_shell_io_printf(term, "adding: %s\n", info->archive_name);
        break;
    case SOLAR_OS_ZIP_EVENT_EXTRACT:
        solar_os_shell_io_printf(term, "extracting: %s\n", info->archive_name);
        break;
    case SOLAR_OS_ZIP_EVENT_LIST:
        break;
    }
}

static void shell_zip_create_task(void *arg)
{
    shell_zip_create_request_t *request = (shell_zip_create_request_t *)arg;
    shell_zip_progress_t progress = {
        .term = request->term,
        .list = false,
    };
    const solar_os_zip_options_t options = {
        .store_only = request->store_only,
        .progress = shell_zip_progress,
        .user = &progress,
    };

    request->result = solar_os_zip_create(request->archive,
                                          request->sources,
                                          request->source_count,
                                          &options);
    request->done = true;
    solar_os_task_delete_internal(NULL);
}

static esp_err_t shell_zip_run_create_task(shell_zip_create_request_t *request)
{
    TaskHandle_t task = NULL;
    request->done = false;
    request->result = ESP_FAIL;

    const BaseType_t created = solar_os_task_create_pinned_internal(
        shell_zip_create_task,
        "solar_os_zip",
        SHELL_ZIP_TASK_STACK,
        request,
        SHELL_ZIP_TASK_PRIORITY,
        &task,
        tskNO_AFFINITY,
        SOLAR_OS_TASK_ROLE_FOREGROUND);
    if (created != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    TickType_t poll_ticks = pdMS_TO_TICKS(SHELL_ZIP_WAIT_POLL_MS);
    if (poll_ticks == 0) {
        poll_ticks = 1;
    }
    while (!request->done) {
        vTaskDelay(poll_ticks);
    }
    return request->result;
}

static const char *shell_zip_error_reason(esp_err_t err)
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
    case ESP_ERR_NOT_FOUND:
        return "not a ZIP archive";
    case ESP_ERR_INVALID_RESPONSE:
        return "corrupt ZIP archive";
    case ESP_ERR_INVALID_CRC:
        return "CRC mismatch";
    default:
        break;
    }

    return errno != 0 ? strerror(errno) : "I/O error";
}

static void shell_zip_print_error(solar_os_shell_io_t *term,
                                  const char *command,
                                  esp_err_t err)
{
    solar_os_shell_io_printf(term,
                             "%s: failed: %s\n",
                             command,
                             shell_zip_error_reason(err));
}

static bool shell_zip_alloc_sources(shell_zip_source_list_t *list, solar_os_shell_io_t *term)
{
    memset(list, 0, sizeof(*list));
    list->term = term;
    list->capacity = SHELL_ZIP_SOURCE_MAX;
    list->sources = solar_os_memory_calloc(list->capacity,
                                           sizeof(*list->sources),
                                           SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
                                           "shell.zip.src");
    if (list->sources == NULL) return false;
    return true;
}

static void shell_zip_free_sources(shell_zip_source_list_t *list)
{
    if (list == NULL) {
        return;
    }

    for (size_t i = 0; i < list->count; i++) solar_os_memory_free((void *)list->sources[i]);
    solar_os_memory_free(list->sources);
    memset(list, 0, sizeof(*list));
}

void solar_os_shell_cmd_zip(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *term = terminal(ctx);
    bool store_only = false;
    int first_arg = 1;

    while (first_arg < argc && argv[first_arg][0] == '-' && argv[first_arg][1] != '\0') {
        if (strcmp(argv[first_arg], "--") == 0) {
            first_arg++;
            break;
        }
        if (strcmp(argv[first_arg], "-0") == 0) {
            store_only = true;
            first_arg++;
            continue;
        }

        solar_os_shell_diag_invalid(term, "zip", "option", argv[first_arg], "-0",
                                    "zip [-0] <archive.zip> <path|pattern> [path|pattern...]", false);
        return;
    }

    if (argc - first_arg < 2) {
        solar_os_shell_diag_missing(term, "zip",
                                    argc - first_arg == 0 ? "archive path" : "source path or pattern",
                                    "zip [-0] <archive.zip> <path|pattern> [path|pattern...]");
        return;
    }
    if (shell_arg_has_wildcards(argv[first_arg])) {
        solar_os_shell_io_writeln(term, "zip: archive path cannot contain wildcards");
        return;
    }

    char archive[SHELL_PATH_MAX];
    if (!solar_os_shell_resolve_path_for_command(ctx, term, "zip", argv[first_arg], archive, sizeof(archive))) {
        return;
    }

    shell_zip_source_list_t source_list;
    if (!shell_zip_alloc_sources(&source_list, term)) {
        solar_os_shell_io_writeln(term, "zip: no memory");
        return;
    }

    for (int i = first_arg + 1; i < argc && !source_list.had_error; i++) {
        if (shell_arg_has_wildcards(argv[i])) {
            bool had_error = false;
            const size_t match_count =
                shell_for_each_wildcard_match(ctx, "zip", argv[i], shell_zip_match, &source_list, &had_error);
            shell_report_no_wildcard_matches(term,
                                             "zip",
                                             argv[i],
                                             match_count,
                                             had_error || source_list.had_error);
            continue;
        }

        char source[SHELL_PATH_MAX];
        if (!solar_os_shell_resolve_path_for_command(ctx, term, "zip", argv[i], source, sizeof(source))) {
            source_list.had_error = true;
            break;
        }
        (void)shell_zip_add_source(&source_list, "zip", source, argv[i]);
    }

    if (!source_list.had_error && source_list.count == 0) {
        solar_os_shell_io_writeln(term, "zip: no input files");
        source_list.had_error = true;
    }

    if (!source_list.had_error) {
        shell_zip_create_request_t request = {
            .term = term,
            .archive = archive,
            .sources = source_list.sources,
            .source_count = source_list.count,
            .store_only = store_only,
        };
        const esp_err_t err = shell_zip_run_create_task(&request);
        if (err != ESP_OK) {
            shell_zip_print_error(term, "zip", err);
        }
    }

    shell_zip_free_sources(&source_list);
}

void solar_os_shell_cmd_unzip(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *term = terminal(ctx);
    bool list_only = false;
    int first_arg = 1;

    while (first_arg < argc && argv[first_arg][0] == '-' && argv[first_arg][1] != '\0') {
        if (strcmp(argv[first_arg], "--") == 0) {
            first_arg++;
            break;
        }
        if (strcmp(argv[first_arg], "-l") == 0) {
            list_only = true;
            first_arg++;
            continue;
        }

        solar_os_shell_diag_invalid(term, "unzip", "option", argv[first_arg], "-l",
                                    "unzip [-l] <archive.zip> [dest]", false);
        return;
    }

    if ((list_only && argc - first_arg != 1) || (!list_only && (argc - first_arg < 1 || argc - first_arg > 2))) {
        if (argc - first_arg < 1) {
            solar_os_shell_diag_missing(term, "unzip", "archive path", "unzip [-l] <archive.zip> [dest]");
        } else {
            solar_os_shell_diag_unexpected(term, "unzip", argv[first_arg + (list_only ? 1 : 2)],
                                           "unzip [-l] <archive.zip> [dest]");
        }
        return;
    }

    char archive[SHELL_PATH_MAX];
    if (!solar_os_shell_resolve_path_for_command(ctx, term, "unzip", argv[first_arg], archive, sizeof(archive))) {
        return;
    }

    shell_zip_progress_t progress = {
        .term = term,
        .list = list_only,
    };

    esp_err_t err = ESP_OK;
    if (list_only) {
        solar_os_shell_io_table_writeln(term, "    Length  Method   Name");
        err = solar_os_zip_list(archive, shell_zip_progress, &progress);
    } else {
        char dest[SHELL_PATH_MAX];
        const char *dest_arg = argc - first_arg == 2 ? argv[first_arg + 1] : NULL;
        if (!solar_os_shell_resolve_path_for_command(ctx, term, "unzip", dest_arg, dest, sizeof(dest))) {
            return;
        }
        const solar_os_unzip_options_t options = {
            .progress = shell_zip_progress,
            .user = &progress,
        };
        err = solar_os_zip_extract(archive, dest, &options);
    }

    if (err != ESP_OK) {
        shell_zip_print_error(term, "unzip", err);
    }
}
