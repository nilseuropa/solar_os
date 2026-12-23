#include "solar_os_plumb_service.h"

#include <stdio.h>
#include <string.h>


#include "solar_os.h"
#include "solar_os_app_registry.h"
#include "solar_os_native_fs.h"
#include "solar_os_native_fs_abi.h"
#include "solar_os_native_plumb_abi.h"
#include "solar_os_native_sessions.h"
#include "solar_os_native_sessions_abi.h"
#include "solar_os_sessions.h"
#include "solar_os_storage.h"
#include "solar_os_time.h"
#include "esp_log.h"

/* The on-demand dispatcher binding: no resident service, no polling. The
 * singleton below only holds the io/sessions bindings and the plumb root;
 * every dispatch runs in the caller's context. */

#define PLUMB_SNAPSHOT_MAX 24

static const solar_os_native_fs_api_v1_t *plumb_fs;
static const solar_os_native_sessions_api_v1_t *plumb_sessions_api;
static solar_os_plumb_t plumb_service_instance;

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

static int plumb_fs_exists(void *user, const char *path, bool *exists)
{
    (void)user;
    return plumb_result(plumb_fs->exists(path, exists));
}

static int plumb_fs_read(void *user, const char *path, char *out,
    size_t capacity, size_t *length)
{
    (void)user;
    return plumb_result(plumb_fs->read(path, out, capacity, length));
}

static int plumb_fs_write(void *user, const char *path, const char *data,
    size_t length)
{
    (void)user;
    return plumb_result(plumb_fs->write(path, data, length, false));
}

static int plumb_fs_rename(void *user, const char *from, const char *to)
{
    (void)user;
    return plumb_result(plumb_fs->rename(from, to));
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

static solar_os_plumb_session_state_t plumb_session_state(void *user,
    const char *target)
{
    (void)user;
    if (plumb_sessions_api == NULL) {
        return SOLAR_OS_PLUMB_SESSION_NONE;
    }
    solar_os_native_session_info_v1_t entries[PLUMB_SNAPSHOT_MAX];
    size_t total = 0;
    const int err = plumb_sessions_api->snapshot(
        SOLAR_OS_NATIVE_SESSION_DISPLAY_APP | SOLAR_OS_NATIVE_SESSION_PORT_APP,
        entries, PLUMB_SNAPSHOT_MAX, &total);
    if (err != SOLAR_OS_NATIVE_OK) {
        return SOLAR_OS_PLUMB_SESSION_NONE;
    }
    const size_t count = total < PLUMB_SNAPSHOT_MAX ? total : PLUMB_SNAPSHOT_MAX;
    for (size_t i = 0; i < count; i++) {
        if (strcmp(entries[i].app, target) == 0) {
            return entries[i].state == SOLAR_OS_NATIVE_SESSION_SUSPENDED
                ? SOLAR_OS_PLUMB_SESSION_SUSPENDED
                : SOLAR_OS_PLUMB_SESSION_RUNNING;
        }
    }
    return SOLAR_OS_PLUMB_SESSION_NONE;
}

static int plumb_session_wake(void *user, const char *target)
{
    (void)user;
    (void)target;
    /* A running target re-reads its open file on its next pass; the staged
     * request is already in its data directory. */
    return SOLAR_OS_PLUMB_OK;
}

static int plumb_session_foreground(void *user, const char *target)
{
    (void)user;
    if (plumb_sessions_api == NULL) {
        return SOLAR_OS_PLUMB_ERR_IO;
    }
    solar_os_native_session_info_v1_t entries[PLUMB_SNAPSHOT_MAX];
    size_t total = 0;
    if (plumb_sessions_api->snapshot(SOLAR_OS_NATIVE_SESSION_PORT_APP,
            entries, PLUMB_SNAPSHOT_MAX, &total) != SOLAR_OS_NATIVE_OK) {
        return SOLAR_OS_PLUMB_ERR_IO;
    }
    const size_t count = total < PLUMB_SNAPSHOT_MAX ? total : PLUMB_SNAPSHOT_MAX;
    for (size_t i = 0; i < count; i++) {
        if (strcmp(entries[i].app, target) != 0) {
            continue;
        }
        return plumb_sessions_api->foreground_port_app(entries[i].id);
    }
    return SOLAR_OS_PLUMB_ERR_NOT_FOUND;
}

/* The display the input focus points at, for fresh launches. */
static const char *plumb_session_display(void)
{
    static char display[64];
    if (solar_os_sessions_get_display_focus(display, sizeof(display)) ==
        ESP_OK) {
        return display;
    }
    return NULL;
}

static solar_os_plumb_create_result_t plumb_session_create(void *user,
    const char *target, const char *rom_path, const char *const *argv,
    size_t argc)
{
    (void)user;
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
    const char *display = plumb_session_display();
    if (display == NULL) {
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
    if (created != SOLAR_OS_NATIVE_OK) {
        ESP_LOGW("plumb_dbg", "launch %s failed: err=%d busy=%s deferred=%d",
            app_name, created, result.busy_owner, result.deferred);
    }
    return created == SOLAR_OS_NATIVE_OK ? SOLAR_OS_PLUMB_CREATE_OK
                                         : SOLAR_OS_PLUMB_CREATE_FAILED;
}

static int plumb_service_rom_slug(void *user, const char *slug,
    char *rom_path, size_t rom_capacity, char *workspace,
    size_t workspace_capacity)
{
    (void)user;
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

/* ------------------------------------------------------------------ */
/* Clock                                                               */

static void plumb_now(char *out, size_t capacity)
{
    solar_os_datetime_t datetime;
    if (solar_os_time_get_utc_datetime(&datetime) == ESP_OK &&
        solar_os_time_datetime_is_valid(&datetime)) {
        snprintf(out, capacity, "%04u-%02u-%02uT%02u:%02u:%02uZ",
            (unsigned)datetime.year, (unsigned)datetime.month,
            (unsigned)datetime.day, (unsigned)datetime.hour,
            (unsigned)datetime.minute, (unsigned)datetime.second);
        return;
    }
    snprintf(out, capacity, "-");
}

/* ------------------------------------------------------------------ */
/* Service                                                             */

static const solar_os_plumb_io_t plumb_fs_io = {
    .user = NULL,
    .exists = plumb_fs_exists,
    .read = plumb_fs_read,
    .write = plumb_fs_write,
    .rename = plumb_fs_rename,
    .remove = plumb_fs_remove,
    .mkdir = plumb_fs_mkdir,
    .rom_slug = plumb_service_rom_slug,
};

static const solar_os_plumb_sessions_t plumb_sessions_adapter = {
    .user = NULL,
    .state_of = plumb_session_state,
    .wake = plumb_session_wake,
    .foreground = plumb_session_foreground,
    .create = plumb_session_create,
};

/* The plumb root on the default volume (the /.shell convention). */
static const char *plumb_root(void)
{
    static char root[160];
    if (root[0] == '\0') {
        if (solar_os_storage_default_path(".plumb", root, sizeof(root)) !=
            ESP_OK) {
            root[0] = '\0';
            return NULL;
        }
    }
    return root;
}

solar_os_plumb_t *solar_os_plumb_service(void)
{
    if (plumb_service_instance.io != NULL) {
        return &plumb_service_instance;
    }
    if (plumb_fs == NULL) {
        plumb_fs = solar_os_native_fs_get_service(SOLAR_OS_NATIVE_FS_SERVICE,
            SOLAR_OS_NATIVE_FS_ABI, 1);
    }
    if (plumb_fs == NULL) {
        return NULL; /* storage not up yet */
    }
    if (plumb_sessions_api == NULL) {
        plumb_sessions_api = solar_os_native_sessions_get_service(
            SOLAR_OS_NATIVE_SESSIONS_SERVICE, SOLAR_OS_NATIVE_SESSIONS_ABI, 1);
    }
    solar_os_plumb_init(&plumb_service_instance, &plumb_fs_io,
        &plumb_sessions_adapter, plumb_root());
    return &plumb_service_instance;
}

/* ------------------------------------------------------------------ */
/* Native service surface: module producers hand off on demand         */

static int plumb_native_dispatch(
    const solar_os_native_plumb_request_v1_t *request,
    solar_os_native_plumb_result_v1_t *result)
{
    if (request == NULL || result == NULL) {
        return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    }
    solar_os_plumb_t *plumb = solar_os_plumb_service();
    if (plumb == NULL) {
        return SOLAR_OS_NATIVE_ERROR_NOT_FOUND;
    }
    solar_os_plumb_request_v1_t inner = {
        .to = request->to,
        .url = request->url,
        .path = request->path,
        .wdir = request->wdir,
        .position = request->position,
        .body = request->body,
        .body_length = request->body_length,
        .focus = request->focus,
    };
    solar_os_plumb_result_v1_t inner_result;
    const int status = solar_os_plumb_dispatch(plumb, &inner, &inner_result);
    snprintf(result->target, sizeof(result->target), "%s", inner_result.target);
    result->verdict = (int)inner_result.verdict;
    return status == SOLAR_OS_PLUMB_OK ? SOLAR_OS_NATIVE_OK
                                       : SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
}

static const solar_os_native_plumb_api_v1_t plumb_api = {
    .abi_version = SOLAR_OS_NATIVE_PLUMB_ABI, .struct_size = sizeof(plumb_api),
    .dispatch = plumb_native_dispatch,
};

const void *solar_os_native_plumb_get_service(const char *name, uint32_t abi,
    uint32_t minimum)
{
#include "generated/native_plumb_dispatch.inc"
    return NULL;
}
