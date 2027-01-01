#include "solar_os_config.h"

#if SOLAR_OS_PACKAGE_SERVICE_NATIVE_MODULES

#include "solar_os_shell_commands.h"

#include "solar_os_native.h"
#include "solar_os_native_foreground.h"
#include "solar_os_native_storage.h"
#include "solar_os_input.h"
#include <stdio.h>
#include <string.h>
#include "solar_os_module_packages.h"
#include "solar_os_components.h"
#include "solar_os_shell.h"
#include "solar_os_shell_common.h"
#include "solar_os_storage.h"
#include "solar_os_terminal.h"
#if SOLAR_OS_PACKAGE_SERVICE_PLAYGROUND
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "solar_os_playground_build.h"
#include "solar_os_task.h"
#endif

static esp_err_t native_shell_write(const char *text, size_t text_len, void *user)
{
    solar_os_shell_io_t *io = (solar_os_shell_io_t *)user;
    if (io == NULL || text == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    return solar_os_shell_io_write_len(io, text, text_len);
}

static esp_err_t native_shell_launch_foreground(solar_os_context_t *ctx,
                                        const char *command,
                                        const char *path,
                                        const solar_os_app_t *app,
                                        int argc, char **argv)
{
    solar_os_shell_io_t *io = solar_os_shell_command_io(ctx);
    esp_err_t err = ESP_ERR_INVALID_ARG;
    if (argc >= 1 && argc <= SOLAR_OS_APP_ARG_MAX) {
        char *module_argv[SOLAR_OS_APP_ARG_MAX] = { (char *)path };
        for (int i = 1; i < argc; ++i) module_argv[i] = argv[i];
        err = solar_os_native_foreground_launch(ctx, app, argc, module_argv);
    }
    if (err == ESP_OK) solar_os_shell_session_prepare_foreground_launch(ctx, true);
    else solar_os_shell_diag_esp(io, command, err,
        "foreground apps require a display shell and at most seven arguments", NULL);
    return err;
}

static esp_err_t native_shell_launch_livescript(solar_os_context_t *ctx,
    const char *path, int argc, char **argv)
{
    const solar_os_app_t *app = NULL;
    const esp_err_t err = solar_os_native_foreground_resolve_livescript(path, &app);
    if (err != ESP_OK) {
        solar_os_shell_diag_esp(solar_os_shell_command_io(ctx), "livescript",
            err, "could not prepare foreground session", NULL);
        return err;
    }
    return native_shell_launch_foreground(ctx, "livescript", path, app, argc, argv);
}

static bool native_shell_cancelled(void *user)
{
    solar_os_context_t *ctx = user;
    if (ctx->exit_requested || ctx->sleep_requested || ctx->deep_sleep_requested) return true;
    solar_os_shell_io_t *io = solar_os_shell_command_io(ctx);
    char keys[16]; size_t count = 0;
    const esp_err_t code = solar_os_shell_io_poll_input(io, (uint8_t *)keys, sizeof(keys), &count);
    if (code != ESP_OK && code != ESP_ERR_TIMEOUT) return true;
    for (size_t i = 0; i < count; ++i)
        if ((uint8_t)keys[i] == SOLAR_OS_KEY_APP_EXIT || keys[i] == 0x1d || keys[i] == 0x03) return true;

    /* The command is blocking the shell's regular redraw. */
    if (!solar_os_context_graphics_active(ctx) &&
        solar_os_shell_io_kind(io) == SOLAR_OS_SHELL_IO_KIND_TERMINAL &&
        solar_os_terminal_needs_draw(io->terminal)) {
        (void)solar_os_shell_io_flush(io);
    }
    return false;
}

static esp_err_t native_shell_run(solar_os_shell_io_t *io,
                                  const char *command,
                                  const char *path,
                                  int argc,
                                  char **argv,
                                  solar_os_native_run_result_t *result,
                                  solar_os_context_t *ctx,
                                  int (*builtin_entry)(int, char **))
{
    char cwd[SOLAR_OS_STORAGE_PATH_MAX];
    solar_os_native_storage_context_t storage;
    esp_err_t prepared = solar_os_shell_resolve_path(ctx, NULL, cwd, sizeof(cwd));
    if (prepared == ESP_OK) prepared = solar_os_native_storage_init(&storage, cwd, native_shell_cancelled, ctx);
    if (prepared != ESP_OK) {
        solar_os_shell_diag_esp(io, command, prepared, "could not resolve shell working directory", NULL);
        return prepared;
    }
    const solar_os_native_run_options_t options = {
        .write = native_shell_write,
        .write_user = io,
        .get_service = solar_os_native_storage_get_service,
        .service_user = &storage,
    };
    char detail[128];
    esp_err_t err;
    /* Port shells and command workers can run outside an application callback.
     * Bind native commands to the launching context for terminal services. */
    solar_os_application_scope_t scope;
    const solar_os_app_t *owner = solar_os_application_descriptor();
    if (!owner) owner = ctx->app;
    solar_os_application_scope_enter(&scope, owner ? owner : solar_os_shell_app(), ctx);
    if (builtin_entry) {
        int status = 0;
        err = solar_os_native_run_builtin(builtin_entry, argc, argv, &options, &status);
        if (err == ESP_OK && status) err = ESP_FAIL;
        snprintf(detail, sizeof(detail), "built-in command returned %d", status);
    } else err = solar_os_native_run(path,
                                              argc,
                                              argv,
                                              &options,
                                              result,
                                              detail,
                                              sizeof(detail));
    solar_os_application_scope_leave(&scope);
    if (err != ESP_OK) {
        solar_os_shell_diag_esp(io, command, err, detail, NULL);
    }
    return err;
}

esp_err_t solar_os_shell_run_native_builtin(solar_os_context_t *ctx,
    int (*entry)(int, char **), int argc, char **argv)
{
    return native_shell_run(solar_os_shell_command_io(ctx), "cc", NULL,
                            argc, argv, NULL, ctx, entry);
}

#if SOLAR_OS_PACKAGE_SERVICE_PLAYGROUND
#define PLAYGROUND_COMMAND_STACK (16U * 1024U)
SOLAR_OS_TASK_REQUIRE_FOREGROUND_STACK(PLAYGROUND_COMMAND_STACK);

typedef struct {
    solar_os_context_t *ctx;
    solar_os_shell_io_t *io;
    const char *path;
    int argc;
    char **argv;
    SemaphoreHandle_t done;
    esp_err_t result;
} playground_command_t;

static void native_shell_playground_worker(void *arg)
{
    playground_command_t *work = arg;
    work->result = native_shell_run(work->io, "playground", work->path,
        work->argc, work->argv, NULL, work->ctx, NULL);
    xSemaphoreGive(work->done);
    solar_os_task_delete_internal(NULL);
}

typedef struct {
    solar_os_shell_io_t *io;
    bool active;
} native_shell_build_t;

static void native_shell_build_progress(const solar_os_playground_progress_t *progress, void *user)
{
    native_shell_build_t *build = user;
    build->active = true;
    solar_os_shell_io_t *io = build->io;
    if (progress->total_known)
        solar_os_shell_io_printf(io, "\rBuilding %3u%% ", (unsigned)progress->bytes_read);
    else
        solar_os_shell_io_write(io, "\rBuilding...   ");
    solar_os_shell_io_flush(io);
}

esp_err_t solar_os_shell_run_livescript(solar_os_context_t *ctx, char *script)
{
    char path[SOLAR_OS_STORAGE_PATH_MAX];
    esp_err_t err = solar_os_module_package_path(
        SOLAR_OS_MODULE_TYPE_APP, "livescript", path, sizeof(path));
    if (err != ESP_OK) {
        return err;
    }

    solar_os_shell_io_t *io = solar_os_shell_command_io(ctx);
    char binary[SOLAR_OS_STORAGE_PATH_MAX], detail[96] = {0};
    native_shell_build_t build = {.io = io};
    const solar_os_playground_build_options_t options = {
        .cancel = native_shell_cancelled, .cancel_user = ctx,
        .progress = native_shell_build_progress, .progress_user = &build,
        .detail = detail, .detail_len = sizeof(detail),
    };
    err = solar_os_playground_prepare_livescript(script, binary, sizeof(binary), &options);
    if (build.active) {
        solar_os_shell_io_write(io, "\r              \r");
        solar_os_shell_io_flush(io);
    }
    if (err != ESP_OK) {
        solar_os_shell_diag_esp(io, "playground", err, detail[0] ? detail : "could not build LiveScript", NULL);
        return err;
    }
    if (ctx->gfx) {
        char *argv[] = {"livescript", binary};
        return native_shell_launch_livescript(ctx, path, 2, argv);
    }
    char *argv[] = {"livescript", "run", binary};
    return native_shell_run(io,
                            argv[0], path, 3, argv, NULL, ctx, NULL);
}

esp_err_t solar_os_shell_run_playground_elf(solar_os_context_t *ctx,
    const char *path, int argc, char **argv)
{
    solar_os_shell_io_t *io = solar_os_shell_command_io(ctx);
    const solar_os_app_t *app = NULL;
    char detail[160] = {0};
    const esp_err_t err = solar_os_native_foreground_resolve(path, &app, detail, sizeof(detail));
    if (err != ESP_OK) {
        solar_os_shell_diag_esp(io, "playground", err, detail, NULL);
        return err;
    }
    if (app) return native_shell_launch_foreground(ctx, "playground", path, app, argc, argv);
    if (solar_os_shell_io_kind(io) != SOLAR_OS_SHELL_IO_KIND_TERMINAL)
        return native_shell_run(io, "playground", path, argc, argv, NULL, ctx, NULL);

    /* A display command can run from a deeply nested input callback on app_main.
     * Wait for the worker so the launching context and its terminal stay owned
     * by this command until its ELF and services have been released. */
    SemaphoreHandle_t done = xSemaphoreCreateBinary();
    if (!done) {
        solar_os_shell_diag_esp(io, "playground", ESP_ERR_NO_MEM, "could not allocate command worker", NULL);
        return ESP_ERR_NO_MEM;
    }
    playground_command_t work = {
        .ctx = ctx, .io = io, .path = path, .argc = argc, .argv = argv, .done = done,
    };
    if (solar_os_task_create_pinned_internal(native_shell_playground_worker,
            "playground-c", PLAYGROUND_COMMAND_STACK, &work, tskIDLE_PRIORITY + 1U,
            NULL, tskNO_AFFINITY, SOLAR_OS_TASK_ROLE_FOREGROUND) != pdPASS) {
        vSemaphoreDelete(done);
        solar_os_shell_diag_esp(io, "playground", ESP_ERR_NO_MEM, "could not start command worker", NULL);
        return ESP_ERR_NO_MEM;
    }
    xSemaphoreTake(done, portMAX_DELAY);
    vSemaphoreDelete(done);
    return work.result;
}
#endif

void solar_os_shell_cmd_load(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *io = solar_os_shell_command_io(ctx);
    if (argc < 2) {
        solar_os_shell_diag_missing(io,
                                    "load",
                                    "ELF path",
                                    "load <file.elf> [args...]");
        return;
    }

    char path[SOLAR_OS_STORAGE_PATH_MAX];
    if (!solar_os_shell_resolve_path_for_command(ctx,
                                                 io,
                                                 "load",
                                                 argv[1],
                                                 path,
                                                 sizeof(path))) {
        return;
    }

    char *module_argv[16] = {0};
    const int module_argc = argc - 1;
    if ((size_t)module_argc > sizeof(module_argv) / sizeof(module_argv[0])) {
        solar_os_shell_diag_problem(io,
                                    "load",
                                    "too many module arguments",
                                    "load <file.elf> [args...]",
                                    NULL);
        return;
    }
    module_argv[0] = path;
    for (int i = 2; i < argc; i++) {
        module_argv[i - 1] = argv[i];
    }

    const solar_os_app_t *app = NULL;
    char detail[160] = {0};
    const esp_err_t inspected = solar_os_native_foreground_resolve(path,
        &app, detail, sizeof(detail));
    if (inspected != ESP_OK) {
        solar_os_shell_diag_esp(io, "load", inspected, detail, NULL);
        return;
    }
    if (app != NULL) {
        (void)native_shell_launch_foreground(ctx, "load", path, app, module_argc, module_argv);
        return;
    }

    solar_os_native_run_result_t result;
    const esp_err_t err = native_shell_run(io,
                                           "load",
                                           path,
                                           module_argc,
                                           module_argv,
                                           &result,
                                           ctx,
                                           NULL);
    if (err != ESP_OK) {
        return;
    }

    solar_os_shell_io_printf(io,
                             "load: completed %s (%u bytes, %s, ABI %u)\n",
                             argv[1],
                             (unsigned)result.elf.file_size,
                             solar_os_native_elf_machine_name(result.elf.machine),
                             (unsigned)SOLAR_OS_NATIVE_ABI_VERSION);
}

bool solar_os_shell_try_native_module(solar_os_context_t *ctx,
                                      int argc,
                                      char **argv,
                                      bool *matched)
{
    char path[SOLAR_OS_STORAGE_PATH_MAX];
    solar_os_storage_metadata_t metadata;

    if (matched != NULL) {
        *matched = false;
    }
    if (ctx == NULL || argc < 1 || argv == NULL || argv[0] == NULL) {
        return true;
    }
    const solar_os_component_t *component = solar_os_component_find(SOLAR_OS_MODULE_TYPE_APP, argv[0]);
    if (component && component->lifecycle_abi == 1) {
        if (matched != NULL) *matched = true;
        (void)native_shell_run(solar_os_shell_command_io(ctx), argv[0], NULL,
            argc, argv, NULL, ctx, component->entry);
        return true;
    }
    const bool found = solar_os_module_package_path(SOLAR_OS_MODULE_TYPE_APP,
        argv[0], path, sizeof(path)) == ESP_OK &&
        solar_os_storage_stat(path, &metadata) == ESP_OK &&
        metadata.type == SOLAR_OS_STORAGE_ENTRY_FILE;
    if (!found) return true;

    if (matched != NULL) {
        *matched = true;
    }
    const solar_os_app_t *app = NULL;
    char detail[160] = {0};
    const esp_err_t inspected = solar_os_native_foreground_resolve(path,
        &app, detail, sizeof(detail));
    if (inspected != ESP_OK) {
        solar_os_shell_diag_esp(solar_os_shell_command_io(ctx), argv[0], inspected, detail, NULL);
        return true;
    }
    if (app != NULL) {
        return native_shell_launch_foreground(ctx, argv[0], path, app, argc, argv) != ESP_OK;
    }
    if (ctx->gfx && !strcmp(argv[0], "livescript") && argc > 1) {
        const int file_index = !strcmp(argv[1], "run") ? 2 : 1;
        if (argc > file_index) {
            const char *filename = argv[file_index];
            const size_t length = strlen(filename);
            const bool script = (length >= 3U && !strcmp(filename + length - 3U, ".sc")) ||
                (length >= 4U && !strcmp(filename + length - 4U, ".bin"));
            const int launch_argc = argc - file_index + 1;
            if (script && launch_argc <= SOLAR_OS_APP_ARG_MAX) {
                char *launch_argv[SOLAR_OS_APP_ARG_MAX] = {argv[0]};
                bool fits = true;
                for (int i = 1; i < launch_argc; ++i) {
                    launch_argv[i] = argv[file_index + i - 1];
                    if (strlen(launch_argv[i]) >= SOLAR_OS_APP_ARG_LEN) fits = false;
                }
                if (fits) {
                    return native_shell_launch_livescript(ctx, path, launch_argc, launch_argv) != ESP_OK;
                }
            }
        }
    }
    (void)native_shell_run(solar_os_shell_command_io(ctx),
                           argv[0],
                           path,
                           argc,
                           argv,
                           NULL,
                           ctx,
                           NULL);
    return true;
}

#endif /* SOLAR_OS_PACKAGE_SERVICE_NATIVE_MODULES */
