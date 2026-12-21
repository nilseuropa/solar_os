#include "solar_os_plumb_service.h"

#include <stdio.h>
#include <string.h>

#include "esp_err.h"
#include "esp_random.h"

#include "solar_os_power.h"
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

/* The app registry is only used to reject unknown targets before dispatch. */

#define PLUMB_SNAPSHOT_MAX 24

/* Default routing shipped when the operator has not created the tables.
 * All targets are argv-only until they adopt the open-file convention
 * (phase 2). Written only when the file is missing; never overwritten. */
static const char plumb_default_routes[] =
    "# kind   token      target\n"
    "ext      .md        edit\n"
    "ext      .txt       edit\n"
    "ext      .log       less\n"
    "ext      .epub      reader\n";

static const char plumb_default_targets[] =
    "# name     open-dir ('-' = argv-only)\n"
    "less       -\n"
    "reader     -\n";

static const solar_os_native_fs_api_v1_t *plumb_fs;
static const solar_os_native_sessions_api_v1_t *plumb_sessions_api;
static solar_os_plumb_t plumb_service_instance;
<<<<<<< HEAD
||||||| parent of a2d33a85 (Wake the plumb dispatcher through a native post service)
static uint32_t plumb_last_poll_ms;
static uint32_t plumb_quiet_polls;

/* ------------------------------------------------------------------ */
/* fs adapter                                                          */
=======

/* ------------------------------------------------------------------ */
/* Native service surface: module producers signal the dispatcher       */
/*                                                                      */

static int plumb_native_post(const char *sender, const char *message,
    size_t length)
{
    solar_os_plumb_t *plumb = solar_os_plumb_service();
    if (plumb == NULL) {
        return SOLAR_OS_NATIVE_ERROR_NOT_FOUND;
    }
    return plumb_result(solar_os_plumb_post(plumb, sender, message, length));
}

static const solar_os_native_plumb_api_v1_t plumb_api = {
    .abi_version = SOLAR_OS_NATIVE_PLUMB_ABI, .struct_size = sizeof(plumb_api),
    .post = plumb_native_post,
};

const void *solar_os_native_plumb_get_service(const char *name, uint32_t abi,
    uint32_t minimum)
{
#include "generated/native_plumb_dispatch.inc"
    return NULL;
}

/* ------------------------------------------------------------------ */
/* fs adapter                                                          */
>>>>>>> a2d33a85 (Wake the plumb dispatcher through a native post service)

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
/* Native service surface: module producers signal the dispatcher       */
/*                                                                      */

static int plumb_native_post(const char *sender, const char *message,
    size_t length)
{
    solar_os_plumb_t *plumb = solar_os_plumb_service();
    if (plumb == NULL) {
        return SOLAR_OS_NATIVE_ERROR_NOT_FOUND;
    }
    return plumb_result(solar_os_plumb_post(plumb, sender, message, length));
}

static const solar_os_native_plumb_api_v1_t plumb_api = {
    .abi_version = SOLAR_OS_NATIVE_PLUMB_ABI, .struct_size = sizeof(plumb_api),
    .post = plumb_native_post,
};

const void *solar_os_native_plumb_get_service(const char *name, uint32_t abi,
    uint32_t minimum)
{
#include "generated/native_plumb_dispatch.inc"
    return NULL;
}

/* ------------------------------------------------------------------ */
/* fs adapter                                                          */

static int plumb_fs_exists(void *user, const char *path, bool *exists)
{
    (void)user;
    return plumb_result(plumb_fs->exists(path, exists));
}

static int plumb_fs_list(void *user, const char *dir, size_t cursor,
    char names[][SOLAR_OS_PLUMB_DROP_NAME_MAX], size_t capacity,
    size_t *count, bool *more)
{
    (void)user;
    if (plumb_fs == NULL || plumb_fs->abi_version < SOLAR_OS_NATIVE_FS_ABI) {
        return SOLAR_OS_PLUMB_ERR_IO;
    }
    solar_os_native_fs_entry_v1_t entries[SOLAR_OS_PLUMB_SCAN_MAX];
    uint32_t entry_count = 0;
    uint64_t next = 0;
    bool has_more = false;
    if (cursor > UINT32_MAX || capacity > SOLAR_OS_PLUMB_SCAN_MAX) {
        return SOLAR_OS_PLUMB_ERR_IO;
    }
    const int err = plumb_result(plumb_fs->scandir(dir, (uint64_t)cursor,
        (uint32_t)capacity, entries, &entry_count, &next, &has_more));
    if (err != SOLAR_OS_PLUMB_OK) {
        return err;
    }
    for (uint32_t i = 0; i < entry_count; i++) {
        snprintf(names[i], SOLAR_OS_PLUMB_DROP_NAME_MAX, "%s",
            entries[i].name);
    }
    *count = entry_count;
    *more = has_more;
    return SOLAR_OS_PLUMB_OK;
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
        if (strcmp(entries[i].app, target) != 0) {
            continue;
        }
        switch (entries[i].state) {
        case SOLAR_OS_NATIVE_SESSION_READY:
        case SOLAR_OS_NATIVE_SESSION_ACTIVE:
        case SOLAR_OS_NATIVE_SESSION_STARTING:
            return SOLAR_OS_PLUMB_SESSION_RUNNING;
        case SOLAR_OS_NATIVE_SESSION_SUSPENDED:
            return SOLAR_OS_PLUMB_SESSION_SUSPENDED;
        default:
            return SOLAR_OS_PLUMB_SESSION_NONE;
        }
    }
    return SOLAR_OS_PLUMB_SESSION_NONE;
}

static int plumb_session_wake(void *user, const char *target)
{
    (void)user;
    (void)target;
    if (plumb_sessions_api == NULL) {
        return SOLAR_OS_PLUMB_ERR_IO;
    }
    /* The RESUME event is the delivery wake: the target re-checks its
     * open file in its next event callback. */
    const solar_os_event_t event = {.type = SOLAR_OS_EVENT_RESUME};
    solar_os_native_session_info_v1_t entries[PLUMB_SNAPSHOT_MAX];
    size_t total = 0;
    if (plumb_sessions_api->snapshot(
            SOLAR_OS_NATIVE_SESSION_DISPLAY_APP | SOLAR_OS_NATIVE_SESSION_PORT_APP,
            entries, PLUMB_SNAPSHOT_MAX, &total) != SOLAR_OS_NATIVE_OK) {
        return SOLAR_OS_PLUMB_ERR_IO;
    }
    const size_t count = total < PLUMB_SNAPSHOT_MAX ? total : PLUMB_SNAPSHOT_MAX;
    for (size_t i = 0; i < count; i++) {
        if (strcmp(entries[i].app, target) != 0) {
            continue;
        }
        bool delivered = false;
        if (plumb_sessions_api->dispatch_input(entries[i].id, &event,
                &delivered) != SOLAR_OS_NATIVE_OK) {
            return SOLAR_OS_PLUMB_ERR_IO;
        }
        return delivered ? SOLAR_OS_PLUMB_OK : SOLAR_OS_PLUMB_ERR_FAILED;
    }
    return SOLAR_OS_PLUMB_ERR_NOT_FOUND;
}

static int plumb_session_foreground(void *user, const char *target)
{
    (void)user;
    const solar_os_app_registry_entry_t *entry =
        solar_os_app_registry_find(target);
    if (entry == NULL) {
        return SOLAR_OS_PLUMB_ERR_REFUSED;
    }
    return solar_os_sessions_switch_to_app(entry->app)
        ? SOLAR_OS_PLUMB_OK : SOLAR_OS_PLUMB_ERR_FAILED;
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
         * as working root (Volvelle SPEC §2.5, §6.4). */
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
    /* The consumer runs outside any application scope, so the launch goes
     * through the session-create path on the display with keyboard focus. */
    char display[32] = {0};
    if (plumb_sessions_api->get_display_focus(display, sizeof(display)) !=
            SOLAR_OS_NATIVE_OK ||
        display[0] == '\0') {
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
    const int err = plumb_sessions_api->open_display_app(&request, &result);
    if (err == SOLAR_OS_NATIVE_OK) {
        return SOLAR_OS_PLUMB_CREATE_OK;
    }
    if (err == SOLAR_OS_NATIVE_ERROR_INVALID_STATE) {
        return SOLAR_OS_PLUMB_CREATE_BUSY;
    }
    if (err == SOLAR_OS_NATIVE_ERROR_NOT_FOUND ||
        err == SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT ||
        err == SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED ||
        err == SOLAR_OS_NATIVE_ERROR_INVALID_SIZE) {
        return SOLAR_OS_PLUMB_CREATE_REFUSED;
    }
    return SOLAR_OS_PLUMB_CREATE_FAILED;
}

/* Resolve a ROM slug against the install tree on the default volume:
 * <volume>/sys/app/<slug>/<slug>.rom (Volvelle SPEC §6.4); the workspace
 * is the ROM's directory. */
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

static const solar_os_plumb_io_t plumb_fs_io = {
    .user = NULL,
    .exists = plumb_fs_exists,
    .list = plumb_fs_list,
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

/* ------------------------------------------------------------------ */
/* Clock and entropy                                                   */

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

static uint32_t plumb_entropy(void)
{
    return esp_random();
}

/* ------------------------------------------------------------------ */
/* Service                                                             */

static const char *plumb_root(void);

static void plumb_seed_default_table(const char *name, const char *content)
{
    if (plumb_fs == NULL) {
        return;
    }
    char path[SOLAR_OS_PLUMB_ROOT_MAX + 16];
    snprintf(path, sizeof(path), "%s/%s", plumb_root(), name);
    bool exists = false;
    if (plumb_fs->exists(path, &exists) != SOLAR_OS_NATIVE_OK || exists) {
        return; /* never overwrite operator edits */
    }
    (void)plumb_fs->write(path, content, strlen(content), false);
}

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
        &plumb_sessions_adapter, plumb_now, plumb_entropy, plumb_root());
<<<<<<< HEAD
    /* Service start: announce the dispatcher — create the tree, seed the
     * default tables, and write the version marker so the first signalled
     * request dispatches (and the availability probes pass). */
    char root_dir[SOLAR_OS_STORAGE_PATH_MAX];
    if (solar_os_storage_default_path(".plumb", root_dir,
            sizeof(root_dir)) == ESP_OK) {
        (void)plumb_fs->mkdir(root_dir, true, true);
        char drop_dir[SOLAR_OS_STORAGE_PATH_MAX];
        snprintf(drop_dir, sizeof(drop_dir), "%s/drop", root_dir);
        (void)plumb_fs->mkdir(drop_dir, true, true);
        char version_path[SOLAR_OS_STORAGE_PATH_MAX + 8];
        snprintf(version_path, sizeof(version_path), "%s/version", root_dir);
        (void)plumb_fs->write(version_path, "1\n", 2, false);
    }
    plumb_seed_default_table(SOLAR_OS_PLUMB_ROUTES_FILE, plumb_default_routes);
||||||| parent of a2d33a85 (Wake the plumb dispatcher through a native post service)
    return &plumb_service_instance;
}

/* The idle pulse backs off by doubling per quiet observation, capped by
 * the effective power profile: flash traffic during idle stretches is
 * what plumb costs a sleeping board, and the cap is the bound on the FAT
 * two-second mtime granularity hiding a staged write. Compiled-in
 * producers nudge exactly; user input keeps the base cadence. */
static uint32_t plumb_idle_cap_ms(const solar_os_power_status_t *power)
{
    switch (power->effective_profile) {
    case SOLAR_OS_POWER_PROFILE_LOWPOWER:
        return 300000;
    case SOLAR_OS_POWER_PROFILE_BATTERY:
        return 150000;
    case SOLAR_OS_POWER_PROFILE_BALANCED:
        return 60000;
    case SOLAR_OS_POWER_PROFILE_PERFORMANCE:
    default:
        return PLUMB_PULSE_FALLBACK_MS;
    }
}

void solar_os_plumb_service_poll(uint32_t now_ms)
{
    solar_os_plumb_t *plumb = solar_os_plumb_service();
    if (plumb == NULL) {
        return;
    }
    solar_os_power_status_t power;
    solar_os_power_get_status(&power);
    if (power.suspend_active) {
        /* Nothing produces while suspended; the wake or the elapsed
         * backoff drains on resume. */
        return;
    }
    const bool wake = plumb->wake;
    plumb->wake = false;
    const bool user_active = power.last_activity_ms != 0 &&
        (uint32_t)(now_ms - power.last_activity_ms) < PLUMB_ACTIVE_WINDOW_MS;
    if (wake) {
        plumb_quiet_polls = 0;
    } else if (user_active) {
        plumb_quiet_polls = 0;
    }
    uint32_t interval = PLUMB_POLL_INTERVAL_MS;
    if (!wake && !user_active) {
        const uint32_t cap = plumb_idle_cap_ms(&power);
        const uint32_t shift = plumb_quiet_polls > 12U ? 12U : plumb_quiet_polls;
        interval = PLUMB_POLL_INTERVAL_MS << shift;
        if (interval > cap || interval == 0) {
            interval = cap;
        }
    }
    if ((uint32_t)(now_ms - plumb_last_poll_ms) < interval) {
        return;
    }
    plumb_last_poll_ms = now_ms;
    if (!wake && plumb->io->stat_file != NULL) {
        /* Pulse: three stats — the drop directory, whose mtime moves on
         * every staged message; and the two routing tables. A full drain
         * only when one of them moved or a producer nudged. A stat
         * failure counts as moved only when the entry was seen before
         * (a table deleted); the first observation always runs the
         * bootstrapping tick. When the adapter cannot stat, every
         * scheduled pulse runs, as before the pulse. */
        char drop_dir[SOLAR_OS_STORAGE_PATH_MAX];
        snprintf(drop_dir, sizeof(drop_dir), "%s/drop", plumb->root);
        bool moved = false;
        long long size = -1, modified = -1;
        const int drop_err = plumb->io->stat_file(plumb->io->user, drop_dir,
            &size, &modified);
        if (drop_err == SOLAR_OS_PLUMB_OK) {
            if (plumb->drop_seen_valid &&
                size == plumb->drop_seen_size &&
                modified == plumb->drop_seen_modified) {
                /* unchanged drop */
            } else {
                moved = true;
                plumb->drop_seen_size = size;
                plumb->drop_seen_modified = modified;
                plumb->drop_seen_valid = true;
            }
        } else if (plumb->drop_seen_valid) {
            moved = true; /* the drop vanished under us */
        }
        if (!moved) {
            plumb_quiet_polls++;
            long long tsize = -1, tmodified = -1;
            char path[SOLAR_OS_PLUMB_ROOT_MAX + 16];
            snprintf(path, sizeof(path), "%s/%s", plumb->root,
                SOLAR_OS_PLUMB_ROUTES_FILE);
            if (plumb->io->stat_file(plumb->io->user, path, &tsize,
                    &tmodified) == SOLAR_OS_PLUMB_OK &&
                tmodified != plumb->routes_seen_modified) {
                moved = true;
            }
            snprintf(path, sizeof(path), "%s/%s", plumb->root,
                SOLAR_OS_PLUMB_TARGETS_FILE);
            if (!moved &&
                plumb->io->stat_file(plumb->io->user, path, &tsize,
                    &tmodified) == SOLAR_OS_PLUMB_OK &&
                tmodified != plumb->targets_seen_modified) {
                moved = true;
            }
        }
        if (!moved) {
            return;
        }
    }
    plumb_quiet_polls = 0;
    plumb_seed_default_table(SOLAR_OS_PLUMB_ROUTES_FILE,
        plumb_default_routes);
=======
    return &plumb_service_instance;
}

void solar_os_plumb_service_poll(uint32_t now_ms)
{
    (void)now_ms;
    solar_os_plumb_t *plumb = solar_os_plumb_service();
    if (plumb == NULL) {
        return;
    }
    solar_os_power_status_t power;
    solar_os_power_get_status(&power);
    if (power.suspend_active) {
        /* Delivery launches and wakes targets; deferred until resume. A
         * nudge posted during suspend stays queued through the flag. */
        return;
    }
    if (!plumb->wake) {
        return; /* the dispatcher sleeps between signalled requests */
    }
    plumb->wake = false;
    plumb_seed_default_table(SOLAR_OS_PLUMB_ROUTES_FILE,
        plumb_default_routes);
>>>>>>> a2d33a85 (Wake the plumb dispatcher through a native post service)
    char targets[SOLAR_OS_STORAGE_PATH_MAX + 128];
    char edit_dir[SOLAR_OS_STORAGE_PATH_MAX];
    if (solar_os_storage_default_path(".edit", edit_dir,
            sizeof(edit_dir)) == ESP_OK) {
        snprintf(targets, sizeof(targets),
            "%s"
            "edit       %s\n",
            plumb_default_targets, edit_dir);
        plumb_seed_default_table(SOLAR_OS_PLUMB_TARGETS_FILE, targets);
    } else {
        plumb_seed_default_table(SOLAR_OS_PLUMB_TARGETS_FILE,
            plumb_default_targets);
    }
    return &plumb_service_instance;
}

void solar_os_plumb_service_poll(uint32_t now_ms)
{
    (void)now_ms;
    solar_os_plumb_t *plumb = solar_os_plumb_service();
    if (plumb == NULL) {
        return;
    }
    solar_os_power_status_t power;
    solar_os_power_get_status(&power);
    if (power.suspend_active) {
        /* Delivery launches and wakes targets; deferred until resume. A
         * nudge posted during suspend stays queued through the flag. */
        return;
    }
    if (!plumb->wake) {
        return; /* the dispatcher sleeps between signalled requests */
    }
    plumb->wake = false;
    char drop_dir[SOLAR_OS_STORAGE_PATH_MAX];
    if (solar_os_storage_default_path(".plumb", drop_dir,
            sizeof(drop_dir)) == ESP_OK) {
        (void)plumb_fs->mkdir(drop_dir, true, true);
    }
    solar_os_plumb_tick(plumb);
}
