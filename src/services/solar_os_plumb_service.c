#include "solar_os_plumb_service.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "solar_os.h"
#include "solar_os_app_registry.h"
#include "solar_os_jobs.h"
#include "solar_os_memory.h"
#include "solar_os_native_fs.h"
#include "solar_os_native_fs_abi.h"
#include "solar_os_native_plumb.h"
#include "solar_os_native_plumb_abi.h"
#include "solar_os_native_sessions.h"
#include "solar_os_native_sessions_abi.h"
#include "solar_os_sessions.h"
#include "solar_os_shell.h"
#include "solar_os_shell_io.h"
#include "solar_os_storage.h"

/* The job allocates the configuration only when started. Dispatch and
 * lifecycle mutation run on the session owner, so no worker or idle tick
 * is necessary and session launches use the normal scheduler path. */
typedef struct {
    solar_os_plumb_table_t table;
    uint8_t key;
    bool dispatching;
    unsigned delivered;
    unsigned rejected;
    char config[SOLAR_OS_STORAGE_PATH_MAX];
} plumb_job_state_t;

static plumb_job_state_t *job_state;
static atomic_uchar active_key;
static const solar_os_native_fs_api_v1_t *plumb_fs;
static const solar_os_native_sessions_api_v1_t *plumb_sessions_api;

static int plumb_result(int native)
{
    if (native == SOLAR_OS_NATIVE_OK) {
        return SOLAR_OS_PLUMB_OK;
    }
    if (native == SOLAR_OS_NATIVE_ERROR_NOT_FOUND) {
        return SOLAR_OS_PLUMB_ERR_NOT_FOUND;
    }
    return SOLAR_OS_PLUMB_ERR_IO;
}

/* ------------------------------------------------------------------ */
/* fs adapter                                                          */

static int plumb_fs_write(void *user, const char *path, const char *data, size_t length)
{
    (void)user;
    return solar_os_storage_write_file_staged(path, data, length) == ESP_OK
        ? SOLAR_OS_PLUMB_OK : SOLAR_OS_PLUMB_ERR_IO;
}

static int plumb_fs_remove(void *user, const char *path)
{
    (void)user;
    return plumb_result(plumb_fs->remove(path, false));
}

static int plumb_fs_mkdir(void *user, const char *path)
{
    (void)user;
    return plumb_result(plumb_fs->mkdir(path, true, true));
}

/* ------------------------------------------------------------------ */
/* Sessions adapter                                                    */

static solar_os_plumb_session_state_t plumb_session_state(void *user, const char *target)
{
    (void)user;
    const solar_os_app_registry_entry_t *entry = solar_os_app_registry_find(target);
    char owner[SOLAR_OS_APP_OWNER_MAX];
    return entry && entry->app && solar_os_app_registry_owner(entry->app, owner, sizeof(owner))
        ? SOLAR_OS_PLUMB_SESSION_RUNNING : SOLAR_OS_PLUMB_SESSION_NONE;
}

static solar_os_plumb_create_result_t plumb_session_create(void *user,
    const char *target, const char *rom_path, const char *const *argv,
    size_t argc)
{
    solar_os_context_t *caller = user;
    if (plumb_sessions_api == NULL) {
        return SOLAR_OS_PLUMB_CREATE_FAILED;
    }
    const char *app_name = target;
    const char *launch_argv[SOLAR_OS_PLUMB_ARGV_MAX + 1];
    const char *const *arguments = argv;
    size_t count = argc;
    if (rom_path != NULL) {
        /* A ROM slug launches the uxn app with the ROM image prepended;
         * the module's workspace fallback gives the ROM its own directory
         * as working root. */
        if (solar_os_app_registry_find("uxn") == NULL) {
            return SOLAR_OS_PLUMB_CREATE_REFUSED;
        }
        if (argc + 2U > sizeof(launch_argv) / sizeof(launch_argv[0])) {
            return SOLAR_OS_PLUMB_CREATE_REFUSED;
        }
        launch_argv[0] = rom_path;
        for (size_t i = 0; i < argc; i++) {
            launch_argv[i + 1U] = argv[i];
        }
        launch_argv[argc + 1U] = NULL;
        app_name = "uxn";
        arguments = launch_argv;
        count = argc + 1U;
    } else if (solar_os_app_registry_find(target) == NULL) {
        return SOLAR_OS_PLUMB_CREATE_REFUSED;
    }
    if (caller) {
        const solar_os_app_registry_entry_t *entry = solar_os_app_registry_find(app_name);
        if (!entry || !entry->app) return SOLAR_OS_PLUMB_CREATE_REFUSED;
        solar_os_shell_io_t *io = solar_os_context_shell_io(caller);
        const uint32_t capability = solar_os_shell_io_kind(io) == SOLAR_OS_SHELL_IO_KIND_PORT
            ? SOLAR_OS_APP_CAP_PORT : SOLAR_OS_APP_CAP_DISPLAY;
        if (!(entry->capabilities & capability)) return SOLAR_OS_PLUMB_CREATE_REFUSED;
        const esp_err_t err = solar_os_app_registry_request_launch(caller, app_name, count, arguments);
        if (err == ESP_OK) return SOLAR_OS_PLUMB_CREATE_OK;
        if (err == ESP_ERR_NOT_SUPPORTED || err == ESP_ERR_NOT_FOUND) return SOLAR_OS_PLUMB_CREATE_REFUSED;
        return SOLAR_OS_PLUMB_CREATE_FAILED;
    }
    char display[64];
    if (solar_os_sessions_get_display_focus(display, sizeof(display)) != ESP_OK) {
        return SOLAR_OS_PLUMB_CREATE_FAILED;
    }
    const solar_os_native_display_app_request_v1_t request = {
        .name = app_name,
        .display = display,
        .cwd = NULL,
        .arguments = arguments,
        .argument_count = count,
    };
    solar_os_native_display_app_result_v1_t result = {0};
    const int created = plumb_sessions_api->open_display_app(&request, &result);
    if (created == SOLAR_OS_NATIVE_OK) return SOLAR_OS_PLUMB_CREATE_OK;
    if (result.busy_owner[0]) return SOLAR_OS_PLUMB_CREATE_BUSY;
    if (created == SOLAR_OS_NATIVE_ERROR_NOT_FOUND || created == SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED)
        return SOLAR_OS_PLUMB_CREATE_REFUSED;
    return SOLAR_OS_PLUMB_CREATE_FAILED;
}

static int plumb_service_rom_slug(void *user, const char *slug,
    char *rom_path, size_t rom_capacity, char *workspace,
    size_t workspace_capacity)
{
    (void)user;
    if (solar_os_app_registry_find(slug) != NULL) return SOLAR_OS_PLUMB_ERR_NOT_FOUND;
    if (plumb_fs == NULL || plumb_fs->stat == NULL ||
        plumb_fs->default_path == NULL ||
        !solar_os_plumb_target_valid(slug, strlen(slug))) {
        return SOLAR_OS_PLUMB_ERR_IO;
    }
    char relative[48];
    if (snprintf(relative, sizeof(relative), "sys/app/%s/%s.rom", slug,
            slug) >= (int)sizeof(relative)) {
        return SOLAR_OS_PLUMB_ERR_IO;
    }
    char path[SOLAR_OS_STORAGE_PATH_MAX];
    if (solar_os_storage_default_path(relative, path, sizeof(path)) != ESP_OK) {
        return SOLAR_OS_PLUMB_ERR_IO;
    }
    solar_os_native_fs_metadata_v1_t metadata;
    if (plumb_fs->stat(path, &metadata) != SOLAR_OS_NATIVE_OK ||
        metadata.type != SOLAR_OS_NATIVE_FS_FILE) {
        return SOLAR_OS_PLUMB_ERR_NOT_FOUND;
    }
    if (strlen(path) + 1U > rom_capacity) {
        return SOLAR_OS_PLUMB_ERR_IO;
    }
    strcpy(rom_path, path);
    const char *slash = strrchr(path, '/');
    const size_t workspace_length = slash != NULL ? (size_t)(slash - path) : 0U;
    if (workspace_length + 1U > workspace_capacity) {
        return SOLAR_OS_PLUMB_ERR_IO;
    }
    memcpy(workspace, path, workspace_length);
    workspace[workspace_length] = '\0';
    return SOLAR_OS_PLUMB_OK;
}

static const solar_os_plumb_io_t plumb_fs_io = {
    .write = plumb_fs_write, .remove = plumb_fs_remove, .mkdir = plumb_fs_mkdir,
    .rom_slug = plumb_service_rom_slug,
};
static const solar_os_plumb_sessions_t plumb_sessions_adapter = {
    .state_of = plumb_session_state, .create = plumb_session_create,
};

static esp_err_t plumb_start_on_owner(void *context)
{
    if (job_state) return ESP_ERR_INVALID_STATE;
    plumb_fs = solar_os_native_fs_get_service(SOLAR_OS_NATIVE_FS_SERVICE, SOLAR_OS_NATIVE_FS_ABI, sizeof(*plumb_fs));
    plumb_sessions_api = solar_os_native_sessions_get_service(SOLAR_OS_NATIVE_SESSIONS_SERVICE, SOLAR_OS_NATIVE_SESSIONS_ABI, sizeof(*plumb_sessions_api));
    if (!plumb_fs || !plumb_sessions_api) return ESP_ERR_NOT_SUPPORTED;
    job_state = context;
    atomic_store(&active_key, job_state->key);
    return ESP_OK;
}

static esp_err_t plumb_job_start(solar_os_context_t *ctx, int argc, char **argv)
{
    if (argc != 1 && (argc != 3 || strcmp(argv[1], "--config") != 0)) return ESP_ERR_INVALID_ARG;
    plumb_job_state_t *state = solar_os_memory_calloc(1, sizeof(*state), SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "plumb.config");
    if (!state) return ESP_ERR_NO_MEM;
    const char *config = solar_os_plumb_default_config;
    size_t length = strlen(config);
    char *file = NULL;
    esp_err_t err = ESP_OK;
    if (argc == 3) {
        err = solar_os_shell_resolve_path(ctx, argv[2], state->config, sizeof(state->config));
        if (err == ESP_OK) {
            file = solar_os_memory_alloc(SOLAR_OS_PLUMB_CONFIG_MAX + 1, SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "plumb.config-file");
            if (!file) err = ESP_ERR_NO_MEM;
        }
        if (err == ESP_OK) {
            err = solar_os_storage_read_file(state->config, file, SOLAR_OS_PLUMB_CONFIG_MAX + 1, &length);
            config = file;
        }
    } else {
        snprintf(state->config, sizeof(state->config), "built-in defaults");
    }
    if (err == ESP_OK && !solar_os_plumb_configure(config, length, &state->table, &state->key)) err = ESP_ERR_INVALID_ARG;
    solar_os_memory_free(file);
    if (err == ESP_OK) err = solar_os_sessions_run_on_owner(plumb_start_on_owner, state);
    if (err != ESP_OK) solar_os_memory_free(state);
    return err;
}

static esp_err_t plumb_stop_on_owner(void *context)
{
    (void)context;
    atomic_store(&active_key, 0);
    plumb_job_state_t *state = job_state;
    job_state = NULL;
    if (state && !state->dispatching) solar_os_memory_free(state);
    return ESP_OK;
}

static void plumb_job_stop(solar_os_context_t *ctx)
{
    (void)ctx;
    (void)solar_os_sessions_run_on_owner(plumb_stop_on_owner, NULL);
}

typedef struct {
    const solar_os_plumb_request_v1_t *request;
    solar_os_plumb_result_v1_t *result;
    solar_os_context_t *caller;
    int status;
} plumb_dispatch_call_t;

static esp_err_t plumb_dispatch_on_owner(void *context)
{
    plumb_dispatch_call_t *call = context;
    plumb_job_state_t *state = job_state;
    if (!state) { call->status = SOLAR_OS_PLUMB_ERR_NOT_FOUND; return ESP_OK; }
    if (state->dispatching) { call->status = SOLAR_OS_PLUMB_ERR_FAILED; return ESP_OK; }
    state->dispatching = true;
    solar_os_plumb_sessions_t sessions = plumb_sessions_adapter;
    sessions.user = call->caller;
    solar_os_plumb_t dispatcher = {.io = &plumb_fs_io, .sessions = &sessions, .table = &state->table};
    solar_os_plumb_workspace_t *work = solar_os_memory_alloc(sizeof(*work), SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "plumb.request");
    call->status = solar_os_plumb_dispatch(&dispatcher, call->request, call->result, work);
    solar_os_memory_free(work);
    if (call->status == SOLAR_OS_PLUMB_OK) state->delivered++;
    else state->rejected++;
    state->dispatching = false;
    if (job_state != state) solar_os_memory_free(state);
    return ESP_OK;
}

bool solar_os_plumb_service_key(uint8_t key)
{
    const uint8_t configured = atomic_load(&active_key);
    return configured && configured == key;
}

bool solar_os_plumb_service_active(void)
{
    return atomic_load(&active_key) != 0;
}

int solar_os_plumb_service_dispatch(const solar_os_plumb_request_v1_t *request, solar_os_plumb_result_v1_t *result)
{
    if (!request || !result) return SOLAR_OS_PLUMB_ERR_MALFORMED;
    *result = (solar_os_plumb_result_v1_t){.target = "-", .verdict = SOLAR_OS_PLUMB_DROPPED_FAILED};
    if (!solar_os_plumb_service_active()) return SOLAR_OS_PLUMB_ERR_NOT_FOUND;
    plumb_dispatch_call_t call = {
        .request = request, .result = result, .caller = solar_os_application_context(),
        .status = SOLAR_OS_PLUMB_ERR_FAILED,
    };
    if (solar_os_sessions_run_on_owner(plumb_dispatch_on_owner, &call) != ESP_OK) return SOLAR_OS_PLUMB_ERR_FAILED;
    return call.status;
}

typedef struct {
    const char *target;
    solar_os_plumb_workspace_t *work;
} plumb_take_call_t;

static esp_err_t plumb_take_on_owner(void *context)
{
    plumb_take_call_t *call = context;
    if (!job_state) return ESP_ERR_INVALID_STATE;
    const solar_os_plumb_target_t *target = solar_os_plumb_find_target(&job_state->table, call->target);
    if (!target || !target->open_dir[0]) return ESP_ERR_NOT_FOUND;
    char path[SOLAR_OS_PLUMB_OPEN_DIR_MAX + 16];
    snprintf(path, sizeof(path), "%s/open", target->open_dir);
    bool exists = false;
    if (plumb_fs->exists(path, &exists) != SOLAR_OS_NATIVE_OK || !exists) return ESP_ERR_NOT_FOUND;
    solar_os_plumb_workspace_t *work = solar_os_memory_alloc(sizeof(*work), SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "plumb.open");
    if (!work) return ESP_ERR_NO_MEM;
    size_t length = 0;
    int read_status = plumb_fs->read(path, work->text, sizeof(work->text), &length);
    if (read_status != SOLAR_OS_NATIVE_OK) { solar_os_memory_free(work); return ESP_FAIL; }
    bool valid = solar_os_plumb_parse(work->text, length, &work->message) == SOLAR_OS_PLUMB_PARSE_OK;
    if (plumb_fs->remove(path, false) != SOLAR_OS_NATIVE_OK || !valid) {
        solar_os_memory_free(work);
        return ESP_FAIL;
    }
    call->work = work;
    return ESP_OK;
}

solar_os_plumb_workspace_t *solar_os_plumb_service_take_open(const char *target)
{
    if (!target || !solar_os_plumb_service_active()) return NULL;
    plumb_take_call_t call = {.target = target};
    if (solar_os_sessions_run_on_owner(plumb_take_on_owner, &call) != ESP_OK) return NULL;
    return call.work;
}

const char *solar_os_plumb_service_message(int status, const solar_os_plumb_result_v1_t *result)
{
    if (status == SOLAR_OS_PLUMB_ERR_NOT_FOUND) return "plumb: job stopped";
    if (status == SOLAR_OS_PLUMB_ERR_NO_MEMORY) return "plumb: out of memory";
    return solar_os_plumb_verdict_name(result->verdict);
}

typedef struct {
    unsigned delivered, rejected, routes;
    uint8_t key;
    char config[SOLAR_OS_STORAGE_PATH_MAX];
} plumb_detail_t;

static esp_err_t plumb_detail_on_owner(void *context)
{
    plumb_detail_t *detail = context;
    if (!job_state) return ESP_ERR_INVALID_STATE;
    detail->delivered = job_state->delivered;
    detail->rejected = job_state->rejected;
    detail->routes = job_state->table.route_count;
    detail->key = job_state->key;
    snprintf(detail->config, sizeof(detail->config), "%s", job_state->config);
    return ESP_OK;
}

static void plumb_job_detail(solar_os_context_t *ctx)
{
    plumb_detail_t detail;
    if (solar_os_sessions_run_on_owner(plumb_detail_on_owner, &detail) != ESP_OK) return;
    solar_os_shell_io_t *io = solar_os_context_shell_io(ctx);
    if (io) solar_os_shell_io_printf(io, "  config: %s\n  key: Ctrl+%c; routes: %u; delivered: %u; rejected: %u\n",
        detail.config, 'A' + detail.key - 1, detail.routes, detail.delivered, detail.rejected);
}

const solar_os_job_t solar_os_plumb_job = {
    .name = "plumb", .summary = "route files and URLs between apps",
    .kind = SOLAR_OS_JOB_KIND_BACKGROUND, .start = plumb_job_start,
    .stop = plumb_job_stop, .detail = plumb_job_detail,
};

static int plumb_native_dispatch(const solar_os_native_plumb_request_v1_t *request, solar_os_native_plumb_result_v1_t *result)
{
    if (!request || !result) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    const solar_os_plumb_request_v1_t inner = {
        .to = request->to, .url = request->url, .path = request->path,
        .wdir = request->wdir, .position = request->position, .body = request->body,
        .body_length = request->body_length, .focus = request->focus,
    };
    solar_os_plumb_result_v1_t outcome;
    const int status = solar_os_plumb_service_dispatch(&inner, &outcome);
    snprintf(result->target, sizeof(result->target), "%s", outcome.target);
    result->verdict = outcome.verdict;
    switch (status) {
    case SOLAR_OS_PLUMB_OK: return SOLAR_OS_NATIVE_OK;
    case SOLAR_OS_PLUMB_ERR_NOT_FOUND: return SOLAR_OS_NATIVE_ERROR_INVALID_STATE;
    case SOLAR_OS_PLUMB_ERR_REFUSED: return SOLAR_OS_NATIVE_ERROR_NOT_FOUND;
    case SOLAR_OS_PLUMB_ERR_NO_MEMORY: return SOLAR_OS_NATIVE_ERROR_NO_MEMORY;
    case SOLAR_OS_PLUMB_ERR_MALFORMED: return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    default: return outcome.verdict == SOLAR_OS_PLUMB_DROPPED_BUSY ? SOLAR_OS_NATIVE_ERROR_BUSY : SOLAR_OS_NATIVE_ERROR_FAILED;
    }
}

static const solar_os_native_plumb_api_v1_t plumb_api = {
    .abi_version = SOLAR_OS_NATIVE_PLUMB_ABI, .struct_size = sizeof(plumb_api), .dispatch = plumb_native_dispatch,
};

const void *solar_os_native_plumb_get_service(const char *name, uint32_t abi, uint32_t minimum)
{
    if (!solar_os_plumb_service_active()) return NULL;
#include "generated/native_plumb_dispatch.inc"
    return NULL;
}
