#include "solar_os.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "solar_os_gfx_internal.h"
#include "solar_os_log.h"
#include "solar_os_memory.h"
#include "solar_os_native_handles.h"
#include "solar_os_native_support.h"
#include "solar_os_splash.h"
#include "solar_os_shell_io.h"
#include "apps/solar_os_shell.h"
#include "solar_os_shutdown.h"

static const char *TAG = "solar_os";

static _Thread_local solar_os_application_scope_t application_scope;

void solar_os_application_scope_enter(solar_os_application_scope_t *scope,
    const solar_os_app_t *app, solar_os_context_t *ctx)
{
    *scope = application_scope;
    application_scope = (solar_os_application_scope_t){.context = ctx, .app = app};
}

void solar_os_application_scope_leave(solar_os_application_scope_t *scope)
{
    application_scope = *scope;
    *scope = (solar_os_application_scope_t){0};
}

solar_os_context_t *solar_os_application_context(void)
{
    return application_scope.context;
}

const solar_os_app_t *solar_os_application_descriptor(void)
{
    return application_scope.app;
}

static solar_os_memory_class_t app_state_memory_class(
    solar_os_app_state_storage_t storage)
{
    switch (storage) {
    case SOLAR_OS_APP_STATE_EXTERNAL_PREFERRED:
        return SOLAR_OS_MEMORY_EXTERNAL_PREFERRED;
    case SOLAR_OS_APP_STATE_EXTERNAL_REQUIRED:
        return SOLAR_OS_MEMORY_EXTERNAL_REQUIRED;
    case SOLAR_OS_APP_STATE_INTERNAL_REQUIRED:
        return SOLAR_OS_MEMORY_INTERNAL_CRITICAL;
    case SOLAR_OS_APP_STATE_TRANSIENT:
    case SOLAR_OS_APP_STATE_NONE:
    default:
        return SOLAR_OS_MEMORY_TRANSIENT;
    }
}

static bool app_release_state(const solar_os_app_t *app, solar_os_context_t *ctx)
{
    if (app == NULL) return true;
    const bool has_state = app->state_slot != NULL && *app->state_slot != NULL;
    solar_os_application_scope_t scope;
    solar_os_application_scope_enter(&scope, app, ctx);
    if ((has_state && app->state_release_ready != NULL && !app->state_release_ready()) ||
        solar_os_native_handle_close_owner(app) != SOLAR_OS_NATIVE_OK) {
        solar_os_application_scope_leave(&scope);
        return false;
    }
    if (has_state) {
        if (app->state_release_cleanup != NULL) app->state_release_cleanup();
        solar_os_memory_free(*app->state_slot);
        *app->state_slot = NULL;
    }
    solar_os_application_scope_leave(&scope);
    return true;
}

static esp_err_t app_start_failure(const solar_os_app_t *app,
                                   solar_os_context_t *ctx,
                                   esp_err_t err)
{
    if (ctx != NULL && !ctx->exit_result_pending) {
        char message[SOLAR_OS_CONTEXT_STATUS_MESSAGE_MAX];
        snprintf(message,
                 sizeof(message),
                 "%s: start failed: %s",
                 app != NULL && app->name != NULL ? app->name : "app",
                 esp_err_to_name(err));
        solar_os_context_finish(ctx, 1, message);
    }
    return err;
}

esp_err_t solar_os_app_start(const solar_os_app_t *app,
                             solar_os_context_t *ctx)
{
    if (app == NULL || ctx == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    /* ABI zero is reserved for existing firmware callbacks while they move to
     * the public contract. Portable callbacks always declare ABI one. */
    if (app->abi_version && app->abi_version != SOLAR_OS_APPLICATION_LIFECYCLE_ABI)
        return app_start_failure(app, ctx, ESP_ERR_NOT_SUPPORTED);
    if (app->abi_version && app->struct_size < SOLAR_OS_APPLICATION_LIFECYCLE_V1_MIN_SIZE)
        return app_start_failure(app, ctx, ESP_ERR_INVALID_SIZE);
    if (app->abi_version && (app->app_class < SOLAR_OS_APP_CLASS_COMMAND ||
            app->app_class > SOLAR_OS_APP_CLASS_GUI || app->state_storage > SOLAR_OS_APP_STATE_INTERNAL_REQUIRED))
        return app_start_failure(app, ctx, ESP_ERR_INVALID_ARG);
    if (solar_os_shutdown_requested() &&
        (app->name == NULL || strcmp(app->name, "shell") != 0)) {
        return app_start_failure(app, ctx, ESP_ERR_INVALID_STATE);
    }
    if (app->app_class == SOLAR_OS_APP_CLASS_UNSPECIFIED) {
        SOLAR_OS_LOGE(TAG,
                      "%s has no foreground app class",
                      app->name != NULL ? app->name : "?");
        return app_start_failure(app, ctx, ESP_ERR_INVALID_STATE);
    }
    solar_os_context_set_app_class(ctx, app->app_class);
    ctx->app = app;
    if ((app->state_size == 0U) != (app->state_slot == NULL) ||
        (app->state_size > 0U &&
         app->state_storage == SOLAR_OS_APP_STATE_NONE) ||
        (app->state_release_ready != NULL && app->state_size == 0U) ||
        (app->state_release_cleanup != NULL && app->state_size == 0U)) {
        SOLAR_OS_LOGE(TAG, "%s has an invalid cold-state descriptor",
                      app->name != NULL ? app->name : "?");
        return app_start_failure(app, ctx, ESP_ERR_INVALID_STATE);
    }
    if (!app_release_state(app, ctx)) {
        return app_start_failure(app, ctx, ESP_ERR_INVALID_STATE);
    }
    if (app->state_size > 0U) {
        *app->state_slot = solar_os_memory_calloc(
            1U,
            app->state_size,
            app_state_memory_class(app->state_storage),
            app->name);
        if (*app->state_slot == NULL) {
            return app_start_failure(app, ctx, ESP_ERR_NO_MEM);
        }
    }
    solar_os_application_scope_t scope;
    solar_os_application_scope_enter(&scope, app, ctx);
    const int status = app->start != NULL ? app->start(ctx) : 0;
    const esp_err_t err = app->abi_version ? solar_os_native_callback_result(status) : (esp_err_t)status;
    solar_os_application_scope_leave(&scope);
    if (err != ESP_OK) {
        (void)app_start_failure(app, ctx, err);
    }
    if (err != ESP_OK && !app_release_state(app, ctx)) {
        SOLAR_OS_LOGW(TAG, "%s retained cold state after failed start",
                      app->name != NULL ? app->name : "?");
        /* The launcher cannot release its context, display or image while
         * partially started work still holds them. Signal stop and join here. */
        solar_os_app_stop(app, ctx);
    }
    return err;
}

bool solar_os_app_stop_checked(const solar_os_app_t *app, solar_os_context_t *ctx)
{
    if (app == NULL) {
        return true;
    }
    if (ctx != NULL) ctx->app = app;
    solar_os_application_scope_t scope;
    solar_os_application_scope_enter(&scope, app, ctx);
    if (app->stop != NULL) {
        app->stop(ctx);
    }
    solar_os_application_scope_leave(&scope);
    if (!app_release_state(app, ctx)) {
        SOLAR_OS_LOGW(TAG, "%s retained cold state while worker stops",
                      app->name != NULL ? app->name : "?");
        return false;
    }
    return true;
}

void solar_os_app_stop(const solar_os_app_t *app, solar_os_context_t *ctx)
{
    if (solar_os_app_stop_checked(app, ctx)) return;
    /* Compatibility callers need completed teardown. Cooperative hosts use
     * stop_checked and retain their session for retry instead. Invoke stop
     * once; retry readiness and resource destruction until they finish. */
    do {
        vTaskDelay(1);
    } while (!app_release_state(app, ctx));
}

bool solar_os_app_event(const solar_os_app_t *app, solar_os_context_t *ctx,
    const solar_os_event_t *event)
{
    if (!app || !app->event) return false;
    solar_os_application_scope_t scope;
    solar_os_application_scope_enter(&scope, app, ctx);
    const bool handled = app->event(ctx, event);
    solar_os_application_scope_leave(&scope);
    return handled;
}

void solar_os_app_suspend(const solar_os_app_t *app, solar_os_context_t *ctx)
{
    if (!app || !app->suspend) return;
    solar_os_application_scope_t scope;
    solar_os_application_scope_enter(&scope, app, ctx);
    app->suspend(ctx);
    solar_os_application_scope_leave(&scope);
}

void solar_os_app_resume(const solar_os_app_t *app, solar_os_context_t *ctx)
{
    if (!app || !app->resume) return;
    solar_os_application_scope_t scope;
    solar_os_application_scope_enter(&scope, app, ctx);
    app->resume(ctx);
    solar_os_application_scope_leave(&scope);
}

void solar_os_app_title(const solar_os_app_t *app, solar_os_context_t *ctx,
    char *buffer, size_t size)
{
    if (!app || !app->title) return;
    solar_os_application_scope_t scope;
    solar_os_application_scope_enter(&scope, app, ctx);
    app->title(ctx, buffer, size);
    solar_os_application_scope_leave(&scope);
}

void solar_os_context_init(solar_os_context_t *ctx,
                           solar_os_terminal_t *terminal,
                           solar_os_gfx_t *gfx)
{
    if (ctx == NULL) {
        return;
    }

    ctx->terminal = terminal;
    ctx->gfx = gfx;
    ctx->shell_io = NULL;
    ctx->shell_session = NULL;
    ctx->output_fn = NULL;
    ctx->output_user = NULL;
    ctx->requested_app = NULL;
    ctx->launch_policy = SOLAR_OS_LAUNCH_REPLACE;
    ctx->exit_requested = false;
    ctx->exit_result_pending = false;
    ctx->exit_code = 0;
    ctx->sleep_requested = false;
    ctx->deep_sleep_requested = false;
    ctx->suspend_requested = false;
    ctx->session_request = SOLAR_OS_SESSION_REQUEST_NONE;
    ctx->session_request_id = 0;
    ctx->session_list_fn = NULL;
    ctx->session_list_user = NULL;
    ctx->graphics_active = false;
    ctx->preserve_terminal = false;
    ctx->status_message_pending = false;
    ctx->status_message[0] = '\0';
    ctx->app_class = SOLAR_OS_APP_CLASS_UNSPECIFIED;
    ctx->argc = 0;
    ctx->launch_cwd[0] = '\0';
    ctx->app = NULL;
    ctx->argv_packed = false;
    memset(ctx->argv, 0, sizeof(ctx->argv));
}

solar_os_terminal_t *solar_os_context_terminal(solar_os_context_t *ctx)
{
    if (ctx == NULL) {
        return NULL;
    }

    return ctx->terminal;
}

solar_os_gfx_t *solar_os_context_gfx(solar_os_context_t *ctx)
{
    if (ctx == NULL) {
        return NULL;
    }

    return ctx->gfx;
}

void solar_os_context_set_gfx(solar_os_context_t *ctx, solar_os_gfx_t *gfx)
{
    if (ctx == NULL) {
        return;
    }

    ctx->gfx = gfx;
}

void solar_os_context_set_shell_io(solar_os_context_t *ctx, solar_os_shell_io_t *io)
{
    if (ctx == NULL) {
        return;
    }

    ctx->shell_io = io;
    solar_os_shell_io_capture_output(io, ctx);
}

solar_os_shell_io_t *solar_os_context_shell_io(solar_os_context_t *ctx)
{
    if (ctx == NULL) {
        return NULL;
    }

    return ctx->shell_io;
}

void solar_os_context_set_shell_session(solar_os_context_t *ctx, solar_os_shell_session_t *session)
{
    if (ctx == NULL) {
        return;
    }

    ctx->shell_session = session;
}

solar_os_shell_session_t *solar_os_context_shell_session(solar_os_context_t *ctx)
{
    if (ctx == NULL) {
        return NULL;
    }

    return ctx->shell_session;
}

void solar_os_context_detach_shell_session(solar_os_context_t *ctx,
                                           solar_os_shell_session_t *session)
{
    if (ctx == NULL || session == NULL || ctx->shell_session != session) {
        return;
    }

    ctx->shell_session = NULL;
    ctx->shell_io = NULL;
}

void solar_os_context_set_output_handler(solar_os_context_t *ctx,
                                         solar_os_context_output_fn fn,
                                         void *user)
{
    if (ctx == NULL) {
        return;
    }
    ctx->output_fn = fn;
    ctx->output_user = fn != NULL ? user : NULL;
    solar_os_shell_io_capture_output(ctx->shell_io, ctx);
}

solar_os_context_output_fn solar_os_context_output_handler(
    const solar_os_context_t *ctx,
    void **user)
{
    if (user != NULL) {
        *user = ctx != NULL ? ctx->output_user : NULL;
    }
    return ctx != NULL ? ctx->output_fn : NULL;
}

void solar_os_context_set_app_class(solar_os_context_t *ctx,
                                    solar_os_app_class_t app_class)
{
    if (ctx == NULL || app_class > SOLAR_OS_APP_CLASS_GUI) {
        return;
    }
    ctx->app_class = app_class;
    solar_os_shell_io_capture_output(ctx->shell_io, ctx);
}

solar_os_app_class_t solar_os_context_app_class(
    const solar_os_context_t *ctx)
{
    return ctx != NULL ? ctx->app_class : SOLAR_OS_APP_CLASS_UNSPECIFIED;
}

void solar_os_context_set_graphics_active(solar_os_context_t *ctx, bool active)
{
    if (ctx == NULL) {
        return;
    }

    if (active && ctx->gfx != NULL) {
        solar_os_gfx_prepare_surface(ctx->gfx);
        solar_os_gfx_clear(ctx->gfx, SOLAR_OS_GFX_COLOR_WHITE);
        solar_os_gfx_set_color(ctx->gfx, SOLAR_OS_GFX_COLOR_BLACK);
    } else if (!active && ctx->gfx != NULL) {
        solar_os_gfx_release_surface(ctx->gfx);
    }
    ctx->graphics_active = active;
}

void solar_os_context_set_streaming_graphics_active(solar_os_context_t *ctx,
                                                    bool active)
{
    if (ctx == NULL) {
        return;
    }
    if (ctx->gfx != NULL) {
        solar_os_gfx_release_surface(ctx->gfx);
    }
    ctx->graphics_active = active;
}

bool solar_os_context_graphics_active(const solar_os_context_t *ctx)
{
    return ctx != NULL && ctx->graphics_active;
}

void solar_os_context_request_terminal_preserve(solar_os_context_t *ctx)
{
    if (ctx != NULL) {
        ctx->preserve_terminal = true;
    }
}

bool solar_os_context_take_terminal_preserve(solar_os_context_t *ctx)
{
    if (ctx == NULL || !ctx->preserve_terminal) {
        return false;
    }

    ctx->preserve_terminal = false;
    return true;
}

static void context_set_status_message(solar_os_context_t *ctx,
                                       const char *message)
{
    if (ctx == NULL) {
        return;
    }

    if (message == NULL || message[0] == '\0') {
        ctx->status_message_pending = false;
        ctx->status_message[0] = '\0';
        return;
    }

    strlcpy(ctx->status_message, message, sizeof(ctx->status_message));
    ctx->status_message_pending = true;
}

bool solar_os_context_take_status_message(solar_os_context_t *ctx,
                                          char *buffer,
                                          size_t buffer_len)
{
    if (ctx == NULL || !ctx->status_message_pending) {
        return false;
    }

    if (buffer != NULL && buffer_len > 0) {
        strlcpy(buffer, ctx->status_message, buffer_len);
    }
    ctx->status_message_pending = false;
    ctx->status_message[0] = '\0';
    return true;
}

esp_err_t solar_os_context_set_arguments(solar_os_context_t *ctx, int argc, char **argv)
{
    if (!ctx || argc < 0 || argc > SOLAR_OS_APP_ARG_MAX || (argc && !argv))
        return ESP_ERR_INVALID_ARG;
    uint16_t offsets[SOLAR_OS_APP_ARG_MAX] = {0};
    size_t sizes[SOLAR_OS_APP_ARG_MAX];
    size_t used = 0;
    bool overlaps = false;
    for (int i = 0; i < argc; i++) {
        if (!argv[i]) return ESP_ERR_INVALID_ARG;
        sizes[i] = strlen(argv[i]) + 1U;
        if (sizes[i] > sizeof(ctx->packed_argv) - used) return ESP_ERR_INVALID_SIZE;
        offsets[i] = (uint16_t)used;
        used += sizes[i];
        const uintptr_t address = (uintptr_t)argv[i];
        const uintptr_t buffer = (uintptr_t)ctx->packed_argv;
        if (address >= buffer && address - buffer < sizeof(ctx->packed_argv)) overlaps = true;
    }
    char *packed = ctx->packed_argv;
    if (overlaps) {
        packed = solar_os_memory_alloc(used, SOLAR_OS_MEMORY_TRANSIENT, "app.arguments");
        if (!packed) return ESP_ERR_NO_MEM;
    }
    for (int i = 0; i < argc; i++) memcpy(packed + offsets[i], argv[i], sizes[i]);
    if (overlaps) {
        memcpy(ctx->packed_argv, packed, used);
        solar_os_memory_free(packed);
    }
    memcpy(ctx->argv_offsets, offsets, sizeof(offsets));
    ctx->argc = argc;
    ctx->argv_packed = true;
    return ESP_OK;
}

esp_err_t solar_os_context_request_launch(solar_os_context_t *ctx,
                                          const solar_os_app_t *app,
                                          int argc,
                                          char **argv)
{
    return solar_os_context_request_launch_ex(ctx,
                                              app,
                                              argc,
                                              argv,
                                              SOLAR_OS_LAUNCH_REPLACE);
}

esp_err_t solar_os_context_request_launch_ex(solar_os_context_t *ctx,
                                             const solar_os_app_t *app,
                                             int argc,
                                             char **argv,
                                             solar_os_launch_policy_t policy)
{
    if (ctx == NULL || app == NULL || argc < 0 || argc > SOLAR_OS_APP_ARG_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    if (policy != SOLAR_OS_LAUNCH_REPLACE &&
        policy != SOLAR_OS_LAUNCH_CHILD_RETURN) {
        return ESP_ERR_INVALID_ARG;
    }

    char launch_cwd[sizeof(ctx->launch_cwd)] = {0};
    if (ctx->shell_session != NULL) {
        const esp_err_t error = solar_os_shell_resolve_path(ctx, NULL, launch_cwd, sizeof(launch_cwd));
        if (error != ESP_OK) return error;
    }

    const esp_err_t args_error = solar_os_context_set_arguments(ctx, argc, argv);
    if (args_error != ESP_OK) return args_error;
    memcpy(ctx->launch_cwd, launch_cwd, sizeof(ctx->launch_cwd));
    ctx->requested_app = app;
    ctx->launch_policy = policy;
    ctx->exit_requested = false;
    ctx->exit_result_pending = false;
    ctx->exit_code = 0;
    ctx->preserve_terminal = false;
    ctx->status_message_pending = false;
    ctx->status_message[0] = '\0';
    ctx->sleep_requested = false;
    ctx->deep_sleep_requested = false;
    ctx->suspend_requested = false;
    ctx->graphics_active = false;
    return ESP_OK;
}

const solar_os_app_t *solar_os_context_take_launch_request(solar_os_context_t *ctx)
{
    if (ctx == NULL) {
        return NULL;
    }

    const solar_os_app_t *app = ctx->requested_app;
    ctx->requested_app = NULL;
    return app;
}

solar_os_launch_policy_t solar_os_context_take_launch_policy(solar_os_context_t *ctx)
{
    if (ctx == NULL) {
        return SOLAR_OS_LAUNCH_REPLACE;
    }

    const solar_os_launch_policy_t policy = ctx->launch_policy;
    ctx->launch_policy = SOLAR_OS_LAUNCH_REPLACE;
    return policy;
}

void solar_os_context_finish(solar_os_context_t *ctx,
                             int exit_code,
                             const char *message)
{
    if (ctx == NULL) {
        return;
    }
    if (ctx->exit_requested) {
        return;
    }
    ctx->exit_code = exit_code;
    ctx->exit_result_pending = true;
    context_set_status_message(ctx, message);
    if (ctx->app_class == SOLAR_OS_APP_CLASS_COMMAND) {
        ctx->preserve_terminal = true;
    }
    ctx->exit_requested = true;
}

bool solar_os_context_take_exit_request(solar_os_context_t *ctx)
{
    if (ctx == NULL || !ctx->exit_requested) {
        return false;
    }

    ctx->exit_requested = false;
    return true;
}

bool solar_os_context_take_exit_result(solar_os_context_t *ctx,
                                       int *exit_code)
{
    if (ctx == NULL || !ctx->exit_result_pending) {
        return false;
    }
    if (exit_code != NULL) {
        *exit_code = ctx->exit_code;
    }
    ctx->exit_result_pending = false;
    ctx->exit_code = 0;
    return true;
}

void solar_os_context_request_sleep(solar_os_context_t *ctx)
{
    if (ctx != NULL) {
        ctx->sleep_requested = true;
    }
}

bool solar_os_context_take_sleep_request(solar_os_context_t *ctx)
{
    if (ctx == NULL || !ctx->sleep_requested) {
        return false;
    }

    ctx->sleep_requested = false;
    return true;
}

void solar_os_context_request_deep_sleep(solar_os_context_t *ctx)
{
    if (ctx != NULL) {
        ctx->deep_sleep_requested = true;
    }
}

bool solar_os_context_take_deep_sleep_request(solar_os_context_t *ctx)
{
    if (ctx == NULL || !ctx->deep_sleep_requested) {
        return false;
    }

    ctx->deep_sleep_requested = false;
    return true;
}

void solar_os_context_request_suspend(solar_os_context_t *ctx)
{
    if (ctx != NULL) {
        ctx->suspend_requested = true;
    }
}

bool solar_os_context_take_suspend_request(solar_os_context_t *ctx)
{
    if (ctx == NULL || !ctx->suspend_requested) {
        return false;
    }

    ctx->suspend_requested = false;
    return true;
}

void solar_os_context_set_session_list_handler(solar_os_context_t *ctx,
                                               solar_os_session_list_fn fn,
                                               void *user)
{
    if (ctx == NULL) {
        return;
    }

    ctx->session_list_fn = fn;
    ctx->session_list_user = user;
}

void solar_os_context_copy_session_handlers(solar_os_context_t *dst,
                                            const solar_os_context_t *src)
{
    if (dst == NULL || src == NULL) {
        return;
    }

    dst->session_list_fn = src->session_list_fn;
    dst->session_list_user = src->session_list_user;
}

esp_err_t solar_os_context_print_session_list(solar_os_context_t *ctx)
{
    if (ctx == NULL || ctx->session_list_fn == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    ctx->session_list_fn(ctx->shell_io, ctx->session_list_user);
    return ESP_OK;
}

void solar_os_context_request_session_list(solar_os_context_t *ctx)
{
    if (ctx != NULL) {
        ctx->session_request = SOLAR_OS_SESSION_REQUEST_LIST;
        ctx->session_request_id = 0;
    }
}

void solar_os_context_request_session_fg(solar_os_context_t *ctx, uint8_t session_id)
{
    if (ctx != NULL) {
        ctx->session_request = SOLAR_OS_SESSION_REQUEST_FG;
        ctx->session_request_id = session_id;
    }
}

void solar_os_context_request_session_close(solar_os_context_t *ctx, uint8_t session_id)
{
    if (ctx != NULL) {
        ctx->session_request = SOLAR_OS_SESSION_REQUEST_CLOSE;
        ctx->session_request_id = session_id;
    }
}

bool solar_os_context_take_session_request(solar_os_context_t *ctx,
                                           solar_os_session_request_type_t *type,
                                           uint8_t *session_id)
{
    if (ctx == NULL || ctx->session_request == SOLAR_OS_SESSION_REQUEST_NONE) {
        return false;
    }

    if (type != NULL) {
        *type = ctx->session_request;
    }
    if (session_id != NULL) {
        *session_id = ctx->session_request_id;
    }
    ctx->session_request = SOLAR_OS_SESSION_REQUEST_NONE;
    ctx->session_request_id = 0;
    return true;
}

void solar_os_context_reboot(solar_os_context_t *ctx, const char *status)
{
    if (ctx != NULL && ctx->gfx != NULL) {
        solar_os_splash_draw_reboot(ctx->gfx, status);
        vTaskDelay(pdMS_TO_TICKS(150));
    }
    esp_restart();
}

int solar_os_context_argc(const solar_os_context_t *ctx)
{
    return ctx != NULL ? ctx->argc : 0;
}

const char *solar_os_context_argv(const solar_os_context_t *ctx, int index)
{
    if (ctx == NULL || index < 0 || index >= ctx->argc) {
        return NULL;
    }

    return ctx->argv_packed ? ctx->packed_argv + ctx->argv_offsets[index] : ctx->argv[index];
}

uint32_t solar_os_app_tick_interval_ms(const solar_os_app_t *app,
                                       uint32_t default_interval_ms)
{
    if (app == NULL) {
        return default_interval_ms;
    }

    uint32_t interval_ms = app->tick_interval_ms;
    if (app->requested_tick_interval_ms != NULL) {
        solar_os_application_scope_t scope;
        solar_os_application_scope_enter(&scope, app, NULL);
        const uint32_t requested_ms = app->requested_tick_interval_ms();
        solar_os_application_scope_leave(&scope);
        if (requested_ms != 0) {
            interval_ms = requested_ms;
        }
    }
    return interval_ms != 0 ? interval_ms : default_interval_ms;
}
