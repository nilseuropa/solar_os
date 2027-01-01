#include "solar_os_shell_commands.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_partition.h"
#include "esp_sleep.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "solar_os_audio.h"
#include "solar_os_battery.h"
#include "solar_os_ble_keyboard.h"
#include "solar_os_board_caps.h"
#include "solar_os_cdc.h"
#include "solar_os_config.h"
#include "solar_os_engines.h"
#include "solar_os_i2c.h"
#include "solar_os_memory.h"
#include "solar_os_input.h"
#include "solar_os_shutdown.h"
#if SOLAR_OS_PACKAGE_SERVICE_NATIVE_MODULES
#include "solar_os_log.h"
#include "solar_os_module_packages.h"
#include "solar_os_native.h"
#endif
#include "solar_os_power.h"
#include "solar_os_ramfs.h"
#include "solar_os_shell.h"
#include "solar_os_shell_common.h"
#include "solar_os_shell_tui_apps.h"
#include "solar_os_terminal.h"
#include "solar_os_nvs_backup.h"

static const char * const power_commands[] = {
    "status", "profile", "idle", "key", "sleep", "suspend",
};
static const char * const nvs_commands[] = {
    "status", "list", "erase", "backup", "restore", "clear",
};
#if SOLAR_OS_PACKAGE_SERVICE_ENGINES
static const char * const engine_commands[] = {"status", "list", "reset"};
#endif
static const char * const ramfs_commands[] = {"status", "mount", "unmount"};
#include "solar_os_shell_io.h"
#include "solar_os_spi.h"
#include "solar_os_storage.h"
#include "solar_os_task.h"
#include "solar_os_time.h"
#include "solar_os_uart.h"
#include "solar_os_wifi.h"

#ifndef SOLAR_OS_VERSION
#define SOLAR_OS_VERSION "0.0.0"
#endif
#ifndef SOLAR_OS_PACKAGE_REQUIRED_CAPABILITIES
#define SOLAR_OS_PACKAGE_REQUIRED_CAPABILITIES ""
#endif

static solar_os_shell_io_t *terminal(solar_os_context_t *ctx)
{
    return solar_os_shell_command_io(ctx);
}

static bool report_is_narrow(solar_os_shell_io_t *io, size_t columns)
{
    const size_t width = solar_os_shell_io_cols(io);
    return solar_os_shell_io_kind(io) == SOLAR_OS_SHELL_IO_KIND_TERMINAL &&
        width > 0U && width < columns;
}

static void format_bytes(uint64_t bytes, char *buffer, size_t buffer_len)
{
    static const char *units[] = {"B", "KiB", "MiB", "GiB"};
    size_t unit_index = 0;
    uint64_t scale = 1;

    while (unit_index + 1 < sizeof(units) / sizeof(units[0]) &&
           bytes >= scale * 1024ULL) {
        scale *= 1024ULL;
        unit_index++;
    }

    if (unit_index == 0) {
        snprintf(buffer, buffer_len, "%" PRIu64 " %s", bytes, units[unit_index]);
        return;
    }

    const uint64_t tenths = (bytes / scale) * 10ULL +
        ((bytes % scale) * 10ULL + scale / 2ULL) / scale;
    char text[24];
    snprintf(text,
             sizeof(text),
             "%" PRIu64 ".%u %s",
             tenths / 10U,
             (unsigned)(tenths % 10ULL),
             units[unit_index]);
    strlcpy(buffer, text, buffer_len);
}

#if SOLAR_OS_PACKAGE_SERVICE_AUDIO
static void audio_print_gain(solar_os_shell_io_t *term, float gain_db)
{
    int tenths = (int)((gain_db * 10.0f) + (gain_db >= 0.0f ? 0.5f : -0.5f));
    const char *sign = "";

    if (tenths < 0) {
        sign = "-";
        tenths = -tenths;
    }

    solar_os_shell_io_printf(term, "%s%d.%u dB", sign, tenths / 10, (unsigned)(tenths % 10));
}
#endif

void solar_os_shell_cmd_board(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *term = terminal(ctx);
    char caps[SOLAR_OS_BOARD_CAPABILITIES_TEXT_MAX];

    (void)argv;

    if (argc != 1) {
        solar_os_shell_diag_unexpected(term, "board", argv[1], "board");
        return;
    }

    solar_os_board_capabilities_format(caps, sizeof(caps));
    solar_os_shell_io_printf(term, "Board: %s\n", SOLAR_OS_BOARD_NAME);
    solar_os_shell_io_printf(term, "ID: %s\n", SOLAR_OS_BOARD_ID);
#ifdef SOLAR_OS_BOARD_MODULE_NAME
    solar_os_shell_io_printf(term, "Module: %s\n", SOLAR_OS_BOARD_MODULE_NAME);
#endif
    solar_os_shell_io_printf(term, "Capabilities: %s\n", caps);
#if SOLAR_OS_BOARD_HAS_PSRAM
    solar_os_shell_io_printf(term,
                             "PSRAM: declared %u bytes, heap %u bytes\n",
                             (unsigned)SOLAR_OS_BOARD_PSRAM_BYTES,
                             (unsigned)heap_caps_get_total_size(MALLOC_CAP_SPIRAM));
#else
    solar_os_shell_io_printf(term,
                             "PSRAM: not declared, heap %u bytes\n",
                             (unsigned)heap_caps_get_total_size(MALLOC_CAP_SPIRAM));
#endif
}

void solar_os_shell_cmd_version(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *term = terminal(ctx);

    (void)argv;

    if (argc != 1) {
        solar_os_shell_diag_unexpected(term, "version", argv[1], "version");
        return;
    }

    solar_os_shell_io_printf(term, "SolarOS %s\n", SOLAR_OS_VERSION);
    solar_os_shell_io_printf(term, "Flavor: %s\n", SOLAR_OS_FLAVOR_NAME);
}

static void pkg_print_wrapped_list(solar_os_shell_io_t *term,
                                   const char *title,
                                   const char *text)
{
    enum { pkg_width = 76, pkg_indent = 2 };
    size_t col = pkg_indent;

    solar_os_shell_io_printf(term, "%s:\n", title);
    solar_os_shell_io_write(term, "  ");
    if (text == NULL || text[0] == '\0') {
        solar_os_shell_io_writeln(term, "none");
        return;
    }

    const char *cursor = text;
    while (*cursor != '\0') {
        while (*cursor == ' ') {
            cursor++;
        }
        if (*cursor == '\0') {
            break;
        }

        const char *word = cursor;
        while (*cursor != '\0' && *cursor != ' ') {
            cursor++;
        }

        const size_t len = (size_t)(cursor - word);
        const bool needs_space = col > pkg_indent;
        if (needs_space && col + 1U + len > pkg_width) {
            solar_os_shell_io_put_char(term, '\n');
            solar_os_shell_io_write(term, "  ");
            col = pkg_indent;
        } else if (needs_space) {
            solar_os_shell_io_put_char(term, ' ');
            col++;
        }

        solar_os_shell_io_write_len(term, word, len);
        col += len;
    }
    solar_os_shell_io_put_char(term, '\n');
}

static bool pkg_token_next(const char **cursor, const char **token, size_t *token_len)
{
    if (cursor == NULL || *cursor == NULL || token == NULL || token_len == NULL) {
        return false;
    }

    while (**cursor == ' ') {
        (*cursor)++;
    }
    if (**cursor == '\0') {
        return false;
    }

    *token = *cursor;
    while (**cursor != '\0' && **cursor != ' ') {
        (*cursor)++;
    }
    *token_len = (size_t)(*cursor - *token);
    return true;
}

static bool pkg_token_split(const char *token,
                            size_t token_len,
                            const char **prefix,
                            size_t *prefix_len,
                            const char **name,
                            size_t *name_len)
{
    if (token == NULL || token_len == 0 || prefix == NULL || prefix_len == NULL ||
        name == NULL || name_len == NULL) {
        return false;
    }

    for (size_t i = 0; i < token_len; i++) {
        if (token[i] != '.') {
            continue;
        }
        if (i == 0 || i + 1 >= token_len) {
            return false;
        }
        *prefix = token;
        *prefix_len = i;
        *name = token + i + 1;
        *name_len = token_len - i - 1;
        return true;
    }
    return false;
}

static bool pkg_token_prefix_is(const char *prefix,
                                size_t prefix_len,
                                const char *expected)
{
    const size_t expected_len = strlen(expected);
    return prefix_len == expected_len && strncmp(prefix, expected, expected_len) == 0;
}

static bool pkg_print_build_unit_group(solar_os_shell_io_t *term,
                                       const char *text,
                                       const char *group)
{
    const char *cursor = text;
    const char *token = NULL;
    size_t token_len = 0;
    bool printed = false;

    while (pkg_token_next(&cursor, &token, &token_len)) {
        const char *prefix = NULL;
        const char *name = NULL;
        size_t prefix_len = 0;
        size_t name_len = 0;

        if (!pkg_token_split(token, token_len, &prefix, &prefix_len, &name, &name_len) ||
            !pkg_token_prefix_is(prefix, prefix_len, group)) {
            continue;
        }

        if (!printed) {
            solar_os_shell_io_printf(term, "  %s\n", group);
            printed = true;
        }
        solar_os_shell_io_write(term, "    ");
        solar_os_shell_io_write_len(term, name, name_len);
        solar_os_shell_io_put_char(term, '\n');
    }
    return printed;
}

static bool pkg_prefix_is_known(const char *prefix, size_t prefix_len)
{
    static const char * const groups[] = {"core", "service", "app", "job"};

    for (size_t i = 0; i < sizeof(groups) / sizeof(groups[0]); i++) {
        if (pkg_token_prefix_is(prefix, prefix_len, groups[i])) {
            return true;
        }
    }
    return false;
}

static bool pkg_print_other_build_units(solar_os_shell_io_t *term, const char *text)
{
    const char *cursor = text;
    const char *token = NULL;
    size_t token_len = 0;
    bool printed = false;

    while (pkg_token_next(&cursor, &token, &token_len)) {
        const char *prefix = NULL;
        const char *name = NULL;
        size_t prefix_len = 0;
        size_t name_len = 0;

        if (pkg_token_split(token, token_len, &prefix, &prefix_len, &name, &name_len) &&
            pkg_prefix_is_known(prefix, prefix_len)) {
            continue;
        }

        if (!printed) {
            solar_os_shell_io_writeln(term, "  other");
            printed = true;
        }
        solar_os_shell_io_write(term, "    ");
        solar_os_shell_io_write_len(term, token, token_len);
        solar_os_shell_io_put_char(term, '\n');
    }
    return printed;
}

static void pkg_print_build_unit_tree(solar_os_shell_io_t *term,
                                      const char *title,
                                      const char *text)
{
    bool printed = false;

    solar_os_shell_io_printf(term, "%s:\n", title);
    if (text == NULL || text[0] == '\0') {
        solar_os_shell_io_writeln(term, "  none");
        return;
    }

    printed |= pkg_print_build_unit_group(term, text, "core");
    printed |= pkg_print_build_unit_group(term, text, "service");
    printed |= pkg_print_build_unit_group(term, text, "app");
    printed |= pkg_print_build_unit_group(term, text, "job");
    printed |= pkg_print_other_build_units(term, text);

    if (!printed) {
        solar_os_shell_io_writeln(term, "  none");
    }
}

#if SOLAR_OS_PACKAGE_SERVICE_NATIVE_MODULES
#define PKG_NETWORK_TASK_STACK (16U * 1024U)
#define PKG_NETWORK_WAIT_MS 50U
SOLAR_OS_TASK_REQUIRE_FOREGROUND_STACK(PKG_NETWORK_TASK_STACK);

typedef struct {
    solar_os_shell_io_t *term;
    uint32_t last_reported;
    bool cancelled;
    const solar_os_module_upgrade_plan_t *upgrade;
    size_t next_upgrade;
    unsigned progress_percent;
    bool progress_open;
} pkg_install_shell_state_t;

typedef enum {
    PKG_NETWORK_AVAILABLE = 0,
    PKG_NETWORK_INSTALL,
    PKG_NETWORK_UPDATE,
    PKG_NETWORK_UPGRADE,
    PKG_NETWORK_INSTALLED,
} pkg_network_action_t;

typedef struct {
    solar_os_shell_io_t *term;
    pkg_network_action_t action;
    const char *id;
    bool assume_yes;
    esp_err_t result;
    atomic_bool done;
} pkg_network_worker_t;

static esp_err_t pkg_read_input(solar_os_shell_io_t *term, uint8_t *chars,
                                size_t capacity, size_t *count)
{
    if (term == NULL) {
        *count = 0;
        return ESP_ERR_INVALID_STATE;
    }
    const esp_err_t err = solar_os_shell_io_poll_input(term, chars, capacity, count);
    /* A nonblocking read can time out while the port is still connected. */
    return err == ESP_ERR_TIMEOUT ? ESP_OK : err;
}

static bool pkg_install_cancelled(void *user)
{
    pkg_install_shell_state_t *state = user;
    if (!state || state->cancelled) return true;
    uint8_t chars[8];
    size_t count;
    do {
        if (pkg_read_input(state->term, chars, sizeof(chars), &count) != ESP_OK) {
            state->cancelled = true;
            break;
        }
        for (size_t i = 0U; i < count; i++) {
            const uint8_t ch = chars[i];
            if (ch == 0x1dU || ch == SOLAR_OS_KEY_APP_EXIT ||
                ch == SOLAR_OS_KEY_ESCAPE || ch == 0x03U) state->cancelled = true;
        }
    } while (count > 0U);
    return state->cancelled;
}

static void pkg_install_progress(uint32_t bytes, uint32_t total, void *user)
{
    pkg_install_shell_state_t *state = (pkg_install_shell_state_t *)user;
    if (state == NULL || state->term == NULL) return;
    if (bytes < state->last_reported) state->last_reported = 0;
    if (bytes != total && bytes - state->last_reported < 16384U) return;
    state->last_reported = bytes;
    solar_os_shell_io_printf(state->term,
                             "pkg: downloaded %u/%u bytes\n",
                             (unsigned)bytes,
                             (unsigned)total);
    solar_os_shell_io_flush(state->term);
}

static void pkg_upgrade_progress(uint32_t bytes, uint32_t total, void *user)
{
    pkg_install_shell_state_t *state = user;
    solar_os_shell_io_t *term = state->term;
    if (total == 0U) return;
    if (bytes == 0U) {
        if (state->next_upgrade >= state->upgrade->count) return;
        if (state->progress_open) solar_os_shell_io_newline(term);
        state->progress_open = false;
        const solar_os_module_upgrade_entry_t *entry = &state->upgrade->entries[state->next_upgrade++];
        const solar_os_module_package_t *package = &state->upgrade->catalog->packages[entry->package_index];
        solar_os_shell_io_printf(term, "[%u/%u] %s %s %s\n", (unsigned)state->next_upgrade,
            (unsigned)state->upgrade->count, entry->installed ? "Upgrading" : "Installing",
            package->id, package->version);
    }

    const unsigned percent = bytes >= total ? 100U : (unsigned)((uint64_t)bytes * 100U / total);
    if (state->progress_open &&
        (percent == state->progress_percent || (percent < 100U && percent < state->progress_percent + 5U))) {
        return;
    }

    char bar[25];
    const size_t cols = solar_os_shell_io_cols(term);
    const char *label = cols == 0U || cols >= 22U ? "Download " : "";
    const size_t fixed = strlen(label) + sizeof("[] 100%");
    size_t width = cols == 0U ? sizeof(bar) - 1U : cols > fixed ? cols - fixed : 1U;
    if (width >= sizeof(bar)) width = sizeof(bar) - 1U;
    const size_t filled = width * percent / 100U;
    memset(bar, '#', filled);
    memset(bar + filled, '-', width - filled);
    bar[width] = '\0';

    if (state->progress_open) solar_os_shell_io_put_char(term, '\r');
    solar_os_shell_io_printf(term, "%s[%s] %3u%%", label, bar, percent);
    solar_os_shell_io_flush(term);
    state->progress_open = true;
    state->progress_percent = percent;
}

static esp_err_t pkg_print_available(solar_os_shell_io_t *term)
{
    solar_os_shell_io_table_writeln(term, "pkg: checking signed module catalog");
    solar_os_shell_io_flush(term);

    solar_os_module_catalog_t *catalog = NULL;
    char detail[128];
    const esp_err_t err =
        solar_os_module_catalog_fetch(&catalog, detail, sizeof(detail));
    if (err != ESP_OK) {
        solar_os_shell_diag_esp(term, "pkg available", err, detail, NULL);
        return err;
    }

    solar_os_shell_io_table_printf(term,
                             "Available modules: SolarOS %s, %s, ABI %u, signed\n",
                             catalog->host_version,
                             catalog->target,
                             (unsigned)catalog->native_abi);
    if (catalog->count == 0U) {
        solar_os_shell_io_table_writeln(term, "none");
    }
    for (size_t i = 0U; i < catalog->count; i++) {
        const solar_os_module_package_t *package = &catalog->packages[i];
        solar_os_shell_io_table_printf(term,
                                 "%s %s %s%s%s\n",
                                 solar_os_module_type_name(package->type),
                                 package->id,
                                 package->version,
                                 package->compiled ? " compiled" : (package->installed ? " installed" : ""),
                                 package->compatible ? "" : " incompatible");
        if (!package->compatible) {
            solar_os_shell_io_table_printf(term,
                                     "reason: %s\n",
                                     package->incompatibility);
        }
    }
    solar_os_module_catalog_free(catalog);
    return ESP_OK;
}

static esp_err_t pkg_install_module(solar_os_shell_io_t *term, const char *id)
{
    pkg_install_shell_state_t state = {
        .term = term,
    };
    const solar_os_module_install_options_t options = {
        .should_cancel = pkg_install_cancelled,
        .progress = pkg_install_progress,
        .user = &state,
    };
    solar_os_module_install_result_t result;
    char detail[128];

    solar_os_shell_io_printf(term,
                             "pkg: installing %s; Ctrl+C, Esc, or %s stops\n",
                             id,
                             solar_os_shell_io_app_exit_key(term));
    solar_os_shell_io_flush(term);
    const esp_err_t err = solar_os_module_package_install(id,
                                                          &options,
                                                          &result,
                                                          detail,
                                                          sizeof(detail));
    if (err != ESP_OK) {
        solar_os_shell_diag_esp(term, "pkg install", err, detail, NULL);
        return err;
    }
    if (result.compiled) {
        solar_os_shell_io_printf(term, "pkg: %s %s %s is compiled into firmware\n",
            solar_os_module_type_name(result.type), result.id, result.version);
        return ESP_OK;
    }
    solar_os_shell_io_printf(term,
                             "pkg: installed %s %s %s (%u bytes) -> %s\n",
                             solar_os_module_type_name(result.type),
                             result.id,
                             result.version,
                             (unsigned)result.bytes,
                             result.path);
    return ESP_OK;
}

static void pkg_print_upgrade_plan(solar_os_shell_io_t *term,
                                   const solar_os_module_upgrade_plan_t *plan)
{
    for (size_t i = 0; i < plan->count; ++i) {
        const solar_os_module_upgrade_entry_t *entry = &plan->entries[i];
        const solar_os_module_package_t *package = &plan->catalog->packages[entry->package_index];
        solar_os_shell_io_printf(term, "%s %s: %s -> %s (%s)\n",
            solar_os_module_type_name(package->type), package->id,
            entry->installed ? (entry->previous_version[0] ? entry->previous_version : "unknown") : "not installed",
            package->version, entry->installed ? "available for upgrade" : "required dependency");
    }
    solar_os_shell_io_printf(term, "pkg: %u to install or upgrade, %u held back; %u bytes\n",
        (unsigned)plan->count, (unsigned)plan->held_count, (unsigned)plan->download_bytes);
    if (plan->held_count) solar_os_shell_io_writeln(term,
        "pkg: held modules are absent, incompatible, newer, or have unordered versions");
    solar_os_shell_io_printf(term, "pkg: installed compatibility: %u verified for this OS, %u unverified, %u incompatible\n",
        (unsigned)plan->verified_count, (unsigned)plan->unverified_count, (unsigned)plan->incompatible_count);
    for (size_t i = 0; i < plan->catalog->count; ++i) {
        const solar_os_module_package_t *package = &plan->catalog->packages[i];
        if (package->installed && !package->compatible)
            solar_os_shell_io_table_printf(term, "%s: catalog incompatible: %s\n", package->id, package->incompatibility);
    }
}

static bool pkg_confirm_upgrade(solar_os_shell_io_t *term)
{
    if (solar_os_shell_io_write(term, "Apply these changes? [y/N] ") != ESP_OK ||
        solar_os_shell_io_flush(term) != ESP_OK) return false;
    for (;;) {
        uint8_t ch;
        size_t count;
        if (pkg_read_input(term, &ch, 1U, &count) != ESP_OK) return false;
        if (!count) { vTaskDelay(pdMS_TO_TICKS(PKG_NETWORK_WAIT_MS)); continue; }
        if (ch == 'y' || ch == 'Y') {
            return solar_os_shell_io_writeln(term, "y") == ESP_OK && solar_os_shell_io_flush(term) == ESP_OK;
        }
        if (ch == 'n' || ch == 'N' || ch == '\r' || ch == '\n' ||
            ch == 0x03U || ch == 0x1dU || ch == SOLAR_OS_KEY_APP_EXIT || ch == SOLAR_OS_KEY_ESCAPE) {
            solar_os_shell_io_writeln(term, "no"); return false;
        }
    }
}

static esp_err_t pkg_update_or_upgrade(pkg_network_worker_t *worker)
{
    solar_os_shell_io_t *term = worker->term;
    pkg_install_shell_state_t state = {.term = term};
    solar_os_module_install_options_t options = {
        .should_cancel = pkg_install_cancelled, .user = &state,
    };
    const bool update = worker->action == PKG_NETWORK_UPDATE;
    const char *command = update ? "pkg update" : "pkg upgrade";
    char detail[160] = {0};
    esp_err_t err;
    uint32_t source_generation = 0;
    if (update) {
        solar_os_shell_io_writeln(term, "pkg: refreshing signed module catalog");
        solar_os_shell_io_flush(term);
        solar_os_module_catalog_t *catalog = NULL;
        err = solar_os_module_catalog_fetch_ex(&catalog, pkg_install_cancelled, &state, detail, sizeof(detail));
        if (catalog) source_generation = catalog->source_generation;
        solar_os_module_catalog_free(catalog);
        /* update promises to refresh the saved catalog used by upgrade. */
        if (err == ESP_OK && detail[0]) err = ESP_FAIL;
        if (err != ESP_OK) { solar_os_shell_diag_esp(term, command, err, detail, NULL); return err; }
    }
    solar_os_module_upgrade_plan_t *plan = NULL;
    err = solar_os_module_upgrade_plan(worker->id, &options, &plan, detail, sizeof(detail));
    if (err != ESP_OK) { solar_os_shell_diag_esp(term, command, err, detail, NULL); return err; }
    if (update && source_generation != plan->catalog->source_generation) {
        solar_os_module_upgrade_plan_free(plan);
        solar_os_shell_diag_esp(term, command, ESP_ERR_INVALID_STATE,
                                 "package source changed. Run 'pkg update' again", NULL);
        return ESP_ERR_INVALID_STATE;
    }
    pkg_print_upgrade_plan(term, plan);
    if (!update && plan->count) {
        if (worker->assume_yes || pkg_confirm_upgrade(term)) {
            if (worker->assume_yes) solar_os_shell_io_writeln(term, "pkg: upgrade confirmed by -y");
            solar_os_shell_io_printf(term, "pkg: upgrading; Ctrl+C, Esc, or %s stops\n",
                                     solar_os_shell_io_app_exit_key(term));
            solar_os_shell_io_flush(term);
            state.upgrade = plan;
            options.progress = pkg_upgrade_progress;
            size_t completed = 0;
            err = solar_os_module_upgrade_apply(plan, &options, &completed, detail, sizeof(detail));
            if (state.progress_open) solar_os_shell_io_newline(term);
            solar_os_shell_io_printf(term, "pkg: %u module(s) upgraded\n", (unsigned)completed);
        } else {
            solar_os_shell_io_writeln(term, "pkg: upgrade cancelled");
        }
        if (err != ESP_OK) solar_os_shell_diag_esp(term, command, err, detail, NULL);
    }
    solar_os_module_upgrade_plan_free(plan);
    return err;
}

static esp_err_t pkg_print_installed(solar_os_shell_io_t *term);

static void pkg_network_task(void *arg)
{
    pkg_network_worker_t *worker = (pkg_network_worker_t *)arg;
    if (worker != NULL) {
        if (worker->action == PKG_NETWORK_AVAILABLE) {
            worker->result = pkg_print_available(worker->term);
        } else if (worker->action == PKG_NETWORK_INSTALL) {
            worker->result = pkg_install_module(worker->term, worker->id);
        } else if (worker->action == PKG_NETWORK_INSTALLED) {
            worker->result = pkg_print_installed(worker->term);
        } else {
            worker->result = pkg_update_or_upgrade(worker);
        }
        SOLAR_OS_LOGI("solar_os_shell",
                      "pkg network task stopped stack_min_free=%u bytes",
                      (unsigned)uxTaskGetStackHighWaterMark(NULL));
        atomic_store(&worker->done, true);
    }
    solar_os_task_delete_internal(NULL);
}

static esp_err_t pkg_run_network_worker(solar_os_shell_io_t *term,
                                   pkg_network_action_t action,
                                   const char *id, bool assume_yes)
{
    pkg_network_worker_t worker = {
        .term = term,
        .action = action,
        .id = id,
        .assume_yes = assume_yes,
    };

    TaskHandle_t task = NULL;
    if (solar_os_task_create_pinned_internal(pkg_network_task,
                                             "pkg_network",
                                             PKG_NETWORK_TASK_STACK,
                                             &worker,
                                             tskIDLE_PRIORITY + 1U,
                                             &task,
                                             tskNO_AFFINITY,
                                             SOLAR_OS_TASK_ROLE_FOREGROUND) != pdPASS) {
        solar_os_shell_diag_esp(term,
                                "pkg",
                                ESP_ERR_NO_MEM,
                                "could not start the package network worker",
                                NULL);
        return ESP_ERR_NO_MEM;
    }

    TickType_t delay = pdMS_TO_TICKS(PKG_NETWORK_WAIT_MS);
    if (delay == 0U) {
        delay = 1U;
    }
    while (!atomic_load(&worker.done)) {
        vTaskDelay(delay);
    }
    return worker.result;
}

static void pkg_remove_module(solar_os_shell_io_t *term, const char *id)
{
    char detail[128] = {0};
    const esp_err_t err =
        solar_os_module_package_remove(id, detail, sizeof(detail));
    if (err != ESP_OK) {
        solar_os_shell_diag_esp(term, "pkg remove", err, detail, NULL);
        return;
    }
    solar_os_shell_io_printf(term, "pkg: removed %s\n", id);
}

typedef struct {
    solar_os_shell_io_t *term;
    solar_os_module_type_t type;
    size_t count;
    const solar_os_module_catalog_t *catalog;
    const solar_os_module_install_options_t *options;
    esp_err_t error;
} pkg_installed_print_t;

static bool pkg_print_installed_module(const char *id, void *user)
{
    pkg_installed_print_t *print = (pkg_installed_print_t *)user;
    solar_os_module_installed_info_t info;
    print->error = solar_os_module_package_inspect(print->catalog, print->type, id, print->options, &info);
    if (print->error != ESP_OK) return false;
    solar_os_shell_io_table_printf(print->term,
                             "%s %s%s %s (%s)\n",
                             solar_os_module_type_name(print->type),
                             id,
                             info.compiled ? " (compiled)" : print->type == SOLAR_OS_MODULE_TYPE_LIBRARY ?
                                 (solar_os_native_module_active(print->type, id) ?
                                     " (loaded)" : " (on storage)") : "",
                             info.version[0] ? info.version : "unknown",
                             info.compatibility == SOLAR_OS_MODULE_COMPATIBILITY_VERIFIED ? "compatible with this OS" :
                             info.compatibility == SOLAR_OS_MODULE_COMPATIBILITY_INCOMPATIBLE ? "incompatible with this OS" :
                                                                                                 "compatibility unverified");
    print->count++;
    return true;
}

static esp_err_t pkg_print_installed(solar_os_shell_io_t *term)
{
    static const solar_os_module_type_t types[] = {
        SOLAR_OS_MODULE_TYPE_APP,
        SOLAR_OS_MODULE_TYPE_JOB,
        SOLAR_OS_MODULE_TYPE_DRIVER,
        SOLAR_OS_MODULE_TYPE_LIBRARY,
    };
    pkg_install_shell_state_t state = {.term = term};
    const solar_os_module_install_options_t options = {
        .should_cancel = pkg_install_cancelled, .user = &state,
    };
    pkg_installed_print_t print = {.term = term, .options = &options};
    solar_os_module_catalog_t *catalog = NULL;
    char detail[128];
    (void)solar_os_module_catalog_load(&catalog, detail, sizeof(detail));
    print.catalog = catalog;
    solar_os_shell_io_writeln(term, "Installed modules:");
    for (size_t i = 0U; i < sizeof(types) / sizeof(types[0]); i++) {
        print.type = types[i];
        const esp_err_t err = solar_os_module_package_foreach_installed(
            types[i],
            pkg_print_installed_module,
            &print);
        if (err != ESP_OK || print.error != ESP_OK) {
            solar_os_shell_diag_esp(term,
                                    "pkg installed",
                                    err != ESP_OK ? err : print.error,
                                    "could not read installed modules",
                                    NULL);
            solar_os_module_catalog_free(catalog);
            return err != ESP_OK ? err : print.error;
        }
    }
    if (print.count == 0U) {
        solar_os_shell_io_writeln(term, "none");
    }
    solar_os_module_catalog_free(catalog);
    return ESP_OK;
}
#endif

static void pkg_print_system(solar_os_shell_io_t *term)
{
    solar_os_shell_io_printf(term, "Flavor: %s\n", SOLAR_OS_FLAVOR_NAME);
    if (SOLAR_OS_FLAVOR_DESCRIPTION[0] != '\0') {
        solar_os_shell_io_printf(term, "%s\n", SOLAR_OS_FLAVOR_DESCRIPTION);
    }
    pkg_print_wrapped_list(term, "Groups", SOLAR_OS_PACKAGE_GROUP_LIST);
    pkg_print_wrapped_list(term, "Required capabilities", SOLAR_OS_PACKAGE_REQUIRED_CAPABILITIES);
    pkg_print_build_unit_tree(term, "Build units", SOLAR_OS_PACKAGE_LIST);
}

#if SOLAR_OS_PACKAGE_SERVICE_NATIVE_MODULES
static esp_err_t pkg_source(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *term = terminal(ctx);
    char detail[128] = {0};
    esp_err_t err = ESP_OK;
    if (argc == 3 && !strcmp(argv[2], "reset")) {
        err = solar_os_module_source_reset();
    } else if (argc == 5 && !strcmp(argv[3], "--key") && strcmp(argv[2], "reset")) {
        char path[SOLAR_OS_STORAGE_PATH_MAX];
        err = solar_os_shell_resolve_path(ctx, argv[4], path, sizeof(path));
        if (err == ESP_OK) err = solar_os_module_source_set(argv[2], path, detail, sizeof(detail));
    } else if (argc != 2) {
        solar_os_shell_diag_problem(term, "pkg source", "a custom URL requires a public key file",
                                    "pkg source [reset | URL --key PUBLIC.pem]", NULL);
        return ESP_ERR_INVALID_ARG;
    }
    if (err == ESP_OK) {
        char url[SOLAR_OS_MODULE_PACKAGE_URL_MAX];
        bool custom;
        err = solar_os_module_source_get(url, sizeof(url), &custom);
        if (err == ESP_OK) {
            solar_os_shell_io_printf(term, "pkg source: %s (%s key)%s\n", url,
                                     custom ? "custom" : "built-in", argc > 2 ? " saved" : "");
            return ESP_OK;
        }
        strlcpy(detail, "use 'pkg source reset' to restore the built-in source", sizeof(detail));
    } else if (err == ESP_ERR_INVALID_STATE && !detail[0]) {
        strlcpy(detail, "another package operation is running", sizeof(detail));
    }
    solar_os_shell_diag_esp(term, "pkg source", err, detail, NULL);
    return err;
}
#endif

void solar_os_shell_cmd_pkg(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *term = terminal(ctx);

    if (argc == 1) {
#if SOLAR_OS_PACKAGE_SERVICE_NATIVE_MODULES
        const esp_err_t err = solar_os_shell_launch_pkg_tui(ctx);
        if (err != ESP_OK) {
            solar_os_shell_io_printf(term,
                                     "pkg: could not start TUI: %s\n",
                                     solar_os_shell_error_text(err));
        } else {
            solar_os_shell_session_prepare_foreground_launch(ctx, true);
        }
#else
        pkg_print_system(term);
#endif
        return;
    }
    if (argc == 2 && strcmp(argv[1], "system") == 0) {
        pkg_print_system(term);
        return;
    }
#if SOLAR_OS_PACKAGE_SERVICE_NATIVE_MODULES
    if (strcmp(argv[1], "source") == 0) {
        const esp_err_t err = pkg_source(ctx, argc, argv);
        solar_os_shell_session_set_exit_result(ctx->shell_session, err == ESP_OK ? 0 : 1, NULL);
        return;
    }
    if (argc == 2 && strcmp(argv[1], "available") == 0) {
        const esp_err_t err = pkg_run_network_worker(term, PKG_NETWORK_AVAILABLE, NULL, false);
        solar_os_shell_session_set_exit_result(ctx->shell_session, err == ESP_OK ? 0 : 1, NULL);
        return;
    }
    if (argc == 2 && strcmp(argv[1], "installed") == 0) {
        const esp_err_t err = pkg_run_network_worker(term, PKG_NETWORK_INSTALLED, NULL, false);
        solar_os_shell_session_set_exit_result(ctx->shell_session, err == ESP_OK ? 0 : 1, NULL);
        return;
    }
    if (argc == 3 && strcmp(argv[1], "install") == 0) {
        const esp_err_t err = pkg_run_network_worker(term, PKG_NETWORK_INSTALL, argv[2], false);
        solar_os_shell_session_set_exit_result(ctx->shell_session, err == ESP_OK ? 0 : 1, NULL);
        return;
    }
    if (argc == 2 && strcmp(argv[1], "update") == 0) {
        const esp_err_t err = pkg_run_network_worker(term, PKG_NETWORK_UPDATE, NULL, false);
        solar_os_shell_session_set_exit_result(ctx->shell_session, err == ESP_OK ? 0 : 1, NULL);
        return;
    }
    if (argc >= 2 && argc <= 4 && strcmp(argv[1], "upgrade") == 0) {
        const char *id = NULL;
        bool assume_yes = false, valid = true;
        for (int i = 2; i < argc; ++i) {
            if (!strcmp(argv[i], "-y") && !assume_yes) assume_yes = true;
            else if (argv[i][0] != '-' && !id) id = argv[i];
            else valid = false;
        }
        if (valid) {
            const esp_err_t err = pkg_run_network_worker(term, PKG_NETWORK_UPGRADE, id, assume_yes);
            solar_os_shell_session_set_exit_result(ctx->shell_session, err == ESP_OK ? 0 : 1, NULL);
            return;
        }
    }
    if (argc == 3 && strcmp(argv[1], "remove") == 0) {
        pkg_remove_module(term, argv[2]);
        return;
    }
    if (argc == 3 && strcmp(argv[1], "unload") == 0) {
        char detail[128] = {0};
        esp_err_t err = ESP_ERR_NOT_FOUND;
        solar_os_module_type_t unloaded_type = SOLAR_OS_MODULE_TYPE_INVALID;
        for (solar_os_module_type_t type = SOLAR_OS_MODULE_TYPE_JOB; type <= SOLAR_OS_MODULE_TYPE_LIBRARY; ++type) {
            if (!solar_os_native_module_active(type, argv[2])) continue;
            err = solar_os_native_module_deactivate(type, argv[2], detail, sizeof(detail));
            unloaded_type = type;
            break;
        }
        if (err != ESP_OK) solar_os_shell_diag_esp(term, "pkg unload", err, detail, NULL);
        else solar_os_shell_io_printf(term, "pkg: unloaded %s %s\n", solar_os_module_type_name(unloaded_type), argv[2]);
        return;
    }
    static const char * const subcommands[] = {
        "system", "source", "available", "installed", "install", "update", "upgrade", "remove", "unload",
    };
    solar_os_shell_diag_subcommand(term,
                                   "pkg",
                                   argc,
                                   argv,
                                   "pkg [system|source|available|installed|install <module>|update|upgrade [-y] [module]|remove <module>|unload <module>]",
                                   subcommands,
                                   sizeof(subcommands) / sizeof(subcommands[0]));
    solar_os_shell_session_set_exit_result(ctx->shell_session, 1, NULL);
#else
    solar_os_shell_diag_unexpected(term, "pkg", argv[1], "pkg [system]");
#endif
}

void solar_os_shell_cmd_clear(solar_os_context_t *ctx, int argc, char **argv)
{
    if (argc != 1) {
        solar_os_shell_diag_unexpected(terminal(ctx), "clear", argv[1], "clear");
        return;
    }
    solar_os_shell_io_clear(terminal(ctx));
}

void solar_os_shell_cmd_sleep(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *term = terminal(ctx);

    (void)argv;

    if (argc != 1) {
        solar_os_shell_diag_unexpected(term, "sleep", argv[1], "sleep");
        return;
    }

    if (solar_os_shell_io_kind(term) == SOLAR_OS_SHELL_IO_KIND_PORT) {
        solar_os_shell_io_writeln(term, "sleep is only available from the display shell");
        return;
    }

    solar_os_shell_io_printf(term, "sleeping; press %s to wake\n",
                              SOLAR_OS_BOARD_SLEEP_WAKE_LABEL);
    solar_os_context_request_sleep(ctx);
}

void solar_os_shell_cmd_shutdown(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *io = terminal(ctx);
    if (argc != 1) {
        solar_os_shell_diag_unexpected(io, "shutdown", argv[1], "shutdown");
        return;
    }
    solar_os_shell_io_writeln(io, "shutting down; press power/KEY or RESET to boot");
    (void)solar_os_shell_io_flush(io);
    if (solar_os_shutdown_request() != ESP_OK) {
        solar_os_shell_io_writeln(io, "shutdown already requested");
    }
}

void solar_os_shell_cmd_deepsleep(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *term = terminal(ctx);

    (void)argv;

    if (argc != 1) {
        solar_os_shell_diag_unexpected(term, "deepsleep", argv[1], "deepsleep");
        return;
    }

    if (solar_os_shell_io_kind(term) == SOLAR_OS_SHELL_IO_KIND_PORT) {
        solar_os_shell_io_writeln(term,
                                  "deepsleep is only available from the display shell");
        return;
    }

    solar_os_shell_io_printf(term, "entering deep sleep; press %s or RESET to boot\n",
                              SOLAR_OS_BOARD_SLEEP_WAKE_LABEL);
    (void)solar_os_shell_io_flush(term);
    solar_os_context_request_deep_sleep(ctx);
}

void solar_os_shell_cmd_suspend(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *term = terminal(ctx);

    (void)argv;

    if (argc != 1) {
        solar_os_shell_diag_unexpected(term, "suspend", argv[1], "suspend");
        return;
    }

    if (solar_os_shell_io_kind(term) == SOLAR_OS_SHELL_IO_KIND_PORT) {
        solar_os_shell_io_writeln(term, "suspend is only available from the display shell");
        return;
    }

    solar_os_shell_io_writeln(term, "suspending; press a key to resume");
    solar_os_context_request_suspend(ctx);
}

static const char *power_wakeup_cause_name(int cause)
{
    switch ((esp_sleep_wakeup_cause_t)cause) {
    case ESP_SLEEP_WAKEUP_EXT0:
        return "ext0";
    case ESP_SLEEP_WAKEUP_EXT1:
        return "ext1";
    case ESP_SLEEP_WAKEUP_TIMER:
        return "timer";
    case ESP_SLEEP_WAKEUP_TOUCHPAD:
        return "touch";
    case ESP_SLEEP_WAKEUP_ULP:
        return "ulp";
    case ESP_SLEEP_WAKEUP_GPIO:
        return "gpio";
    case ESP_SLEEP_WAKEUP_UART:
        return "uart";
    case ESP_SLEEP_WAKEUP_WIFI:
        return "wifi";
    case ESP_SLEEP_WAKEUP_COCPU:
        return "coproc";
    case ESP_SLEEP_WAKEUP_COCPU_TRAP_TRIG:
        return "coproc-trap";
    case ESP_SLEEP_WAKEUP_BT:
        return "bt";
    case ESP_SLEEP_WAKEUP_UNDEFINED:
    default:
        return "undefined";
    }
}

static void power_print_usage(solar_os_shell_io_t *term)
{
    solar_os_shell_io_writeln(term, "usage:");
    solar_os_shell_io_writeln(term, "  power status");
    solar_os_shell_io_writeln(term, "  power profile [performance|balanced|battery|lowpower|auto]");
    solar_os_shell_io_writeln(term, "  power idle [off|seconds]");
    solar_os_shell_io_writeln(term, "  power key [short|long] [default|off|enter|app-exit|sleep|suspend|deepsleep|shutdown|ble-pair]");
    solar_os_shell_io_writeln(term, "  power sleep");
    solar_os_shell_io_writeln(term, "  power suspend");
}

static void power_print_status(solar_os_shell_io_t *term)
{
    solar_os_power_status_t status;
    solar_os_cdc_status_t cdc_status = {0};
    char last_sleep[32];
    char idle_text[32];

    solar_os_power_get_status(&status);
    solar_os_cdc_get_status(&cdc_status);
    solar_os_time_format_uptime(status.last_sleep_duration_ms, last_sleep, sizeof(last_sleep));
    if (status.idle_sleep_ms == 0) {
        strlcpy(idle_text, "off", sizeof(idle_text));
    } else {
        solar_os_time_format_uptime(status.idle_sleep_ms, idle_text, sizeof(idle_text));
    }

    solar_os_shell_io_printf(term,
                             "Profile: %s\n",
                             solar_os_power_profile_name(status.profile));
    solar_os_shell_io_printf(term,
                             "Effective profile: %s\n",
                             solar_os_power_profile_name(status.effective_profile));
    solar_os_shell_io_printf(term,
                             "Suspend: %s\n",
                             status.suspend_active ? "active" : "inactive");
    solar_os_shell_io_printf(term,
                             "CPU: %" PRIu32 "-%" PRIu32 " MHz\n",
                             status.cpu_min_mhz,
                             status.cpu_max_mhz);
    solar_os_shell_io_printf(term,
                             "Automatic light sleep: %s\n",
                             status.automatic_light_sleep ? "on" : "off");
    solar_os_shell_io_printf(term,
                             "USB host: %s\n",
                             cdc_status.connected ? "connected" : "no");
    solar_os_shell_io_printf(term,
                             "Explicit sleep transition: %s\n",
                             status.explicit_sleep_active ? "active" : "idle");
    if (status.automatic_light_sleep_holdoff_ms > 0) {
        char holdoff_text[32];
        solar_os_time_format_uptime(status.automatic_light_sleep_holdoff_ms,
                                    holdoff_text,
                                    sizeof(holdoff_text));
        solar_os_shell_io_printf(term, "Automatic sleep holdoff: %s\n", holdoff_text);
    }
    solar_os_shell_io_printf(term,
                             "PM: %s%s%s\n",
                             status.pm_configured ? "configured" : "not configured",
                             status.pm_last_error == ESP_OK ? "" : " ",
                             status.pm_last_error == ESP_OK ? "" : solar_os_shell_error_text(status.pm_last_error));
    solar_os_shell_io_printf(term,
                             "BT modem sleep: %s%s%s\n",
                             status.bt_sleep_enabled ? "on" : "off",
                             status.bt_sleep_last_error == ESP_OK ? "" : " ",
                             status.bt_sleep_last_error == ESP_OK ?
                                "" : solar_os_shell_error_text(status.bt_sleep_last_error));
    solar_os_shell_io_printf(term,
                             "KEY short press: %s\n",
                             solar_os_power_key_action_name(status.key_action));
    solar_os_shell_io_printf(term, "KEY long press: %s\n",
                             solar_os_power_key_action_name(status.key_long_action));
    solar_os_shell_io_printf(term, "Idle sleep: %s\n", idle_text);
    solar_os_shell_io_printf(term,
                             "Light sleep count: %" PRIu32 "\n",
                             status.light_sleep_count);
    solar_os_shell_io_printf(term, "Last sleep: %s\n", last_sleep);
    solar_os_shell_io_printf(term,
                             "Last wake: %s (%d) ext1=0x%016" PRIx64 "\n",
                             power_wakeup_cause_name(status.last_wakeup_cause),
                             status.last_wakeup_cause,
                             status.last_wakeup_ext1);
}

void solar_os_shell_cmd_power(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *term = terminal(ctx);

    if (argc == 1 || strcmp(argv[1], "status") == 0) {
        if (argc > 2) {
            solar_os_shell_diag_unexpected(term, "power status", argv[2], "power status");
            return;
        }
        power_print_status(term);
        return;
    }

    if (strcmp(argv[1], "profile") == 0) {
        if (argc == 2) {
            solar_os_power_status_t status;
            solar_os_power_get_status(&status);
            solar_os_shell_io_printf(term,
                                     "profile: %s\n",
                                     solar_os_power_profile_name(status.profile));
            solar_os_shell_io_writeln(term, "values: performance balanced battery lowpower auto");
            return;
        }
        if (argc != 3) {
            solar_os_shell_diag_unexpected(term, "power profile", argv[3],
                                           "power profile [performance|balanced|battery|lowpower|auto]");
            return;
        }

        solar_os_power_profile_t profile;
        if (!solar_os_power_parse_profile(argv[2], &profile)) {
            solar_os_shell_diag_invalid(term, "power profile", "profile", argv[2],
                                        "performance, balanced, battery, lowpower, or auto",
                                        "power profile [performance|balanced|battery|lowpower|auto]", false);
            return;
        }

        const esp_err_t err = solar_os_power_set_profile(profile);
        if (err == ESP_OK) {
            solar_os_shell_io_printf(term,
                                     "power profile: %s\n",
                                     solar_os_power_profile_name(profile));
        } else {
            solar_os_shell_io_printf(term,
                                     "power profile: save failed: %s\n",
                                     solar_os_shell_error_text(err));
        }
        return;
    }

    if (strcmp(argv[1], "idle") == 0) {
        if (argc == 2) {
            solar_os_power_status_t status;
            solar_os_power_get_status(&status);
            if (status.idle_sleep_ms == 0) {
                solar_os_shell_io_writeln(term, "idle: off");
            } else {
                solar_os_shell_io_printf(term,
                                         "idle: %" PRIu32 " seconds\n",
                                         status.idle_sleep_ms / 1000U);
            }
            return;
        }
        if (argc != 3) {
            solar_os_shell_diag_unexpected(term, "power idle", argv[3],
                                           "power idle [off|seconds]");
            return;
        }

        uint32_t idle_ms = 0;
        if (strcmp(argv[2], "off") != 0 && strcmp(argv[2], "0") != 0) {
            size_t seconds = 0;
            if (!solar_os_shell_parse_size_arg(argv[2], 1, 86400, &seconds)) {
                solar_os_shell_diag_invalid(term, "power idle", "seconds", argv[2],
                                            "off or an integer from 1 to 86400",
                                            "power idle [off|seconds]", false);
                return;
            }
            idle_ms = (uint32_t)seconds * 1000U;
        }

        const esp_err_t err = solar_os_power_set_idle_sleep_ms(idle_ms);
        if (err == ESP_OK) {
            if (idle_ms == 0) {
                solar_os_shell_io_writeln(term, "power idle: off");
            } else {
                solar_os_shell_io_printf(term,
                                         "power idle: %" PRIu32 " seconds\n",
                                         idle_ms / 1000U);
            }
        } else {
            solar_os_shell_io_printf(term,
                                     "power idle: save failed: %s\n",
                                     solar_os_shell_error_text(err));
        }
        return;
    }

    if (strcmp(argv[1], "key") == 0) {
        if (argc > 4) {
            solar_os_shell_diag_unexpected(term, "power key", argv[4],
                "power key [short|long] [action]");
            return;
        }
        char *args[4] = {"setterm", "powerkey", NULL, NULL};
        for (int i = 2; i < argc; i++) args[i] = argv[i];
        solar_os_shell_cmd_setterm(ctx, argc, args);
        return;
    }

    if (strcmp(argv[1], "sleep") == 0) {
        if (argc != 2) {
            solar_os_shell_diag_unexpected(term, "power sleep", argv[2], "power sleep");
            return;
        }
        if (solar_os_shell_io_kind(term) == SOLAR_OS_SHELL_IO_KIND_PORT) {
            solar_os_shell_io_writeln(term, "sleep is only available from the display shell");
            return;
        }
        solar_os_shell_io_printf(term, "sleeping; press %s to wake\n",
                                  SOLAR_OS_BOARD_SLEEP_WAKE_LABEL);
        solar_os_context_request_sleep(ctx);
        return;
    }

    if (strcmp(argv[1], "suspend") == 0) {
        if (argc != 2) {
            solar_os_shell_diag_unexpected(term, "power suspend", argv[2],
                                           "power suspend");
            return;
        }
        if (solar_os_shell_io_kind(term) == SOLAR_OS_SHELL_IO_KIND_PORT) {
            solar_os_shell_io_writeln(term,
                                      "suspend is only available from the display shell");
            return;
        }
        solar_os_shell_io_writeln(term, "suspending; press a key to resume");
        solar_os_context_request_suspend(ctx);
        return;
    }

    solar_os_shell_diag_subcommand(term,
                                   "power",
                                   argc,
                                   argv,
                                   "power status|profile|idle|key|sleep|suspend",
                                   power_commands,
                                   sizeof(power_commands) / sizeof(power_commands[0]));
}

static void status_print_brief(solar_os_shell_io_t *io)
{
    solar_os_terminal_t *display = solar_os_shell_io_terminal(io);
    if (display == NULL) {
        solar_os_shell_io_writeln(io, "status --brief requires a display shell");
        return;
    }

    solar_os_status_bar_t status = {0};
    solar_os_terminal_get_status_bar(display, &status);
    if (status.time_valid) {
        solar_os_shell_io_table_printf(io, "%02u:%02u",
            (unsigned)status.hour, (unsigned)status.minute);
    } else {
        solar_os_shell_io_table_write(io, "--:--");
    }
    solar_os_shell_io_newline(io);
    solar_os_shell_io_table_printf(io, "WiFi %s",
        status.wifi_has_ip ? "online" : status.wifi_connected ? "link" :
        status.wifi_started ? "idle" : "off");
    solar_os_shell_io_newline(io);
    if (status.battery_valid) {
        solar_os_shell_io_table_printf(io, "Bat %u%%%s",
            (unsigned)status.battery_percent, status.battery_external_power ? " +" : "");
    } else {
        solar_os_shell_io_table_write(io, "Bat --");
    }
    solar_os_shell_io_newline(io);
}

void solar_os_shell_cmd_status(solar_os_context_t *ctx, int argc, char **argv)
{
#if SOLAR_OS_PACKAGE_SERVICE_BLE
    char ble_status[64];
#endif
    char storage_status[64];
#if SOLAR_OS_PACKAGE_SERVICE_WIFI
    char wifi_status[64];
#endif
    char uptime[32];
#if SOLAR_OS_PACKAGE_SERVICE_BATTERY
    solar_os_battery_status_t battery_status;
#endif
#if SOLAR_OS_PACKAGE_SERVICE_AUDIO
    solar_os_audio_status_t audio_status;
#endif
#if SOLAR_OS_PACKAGE_SERVICE_UART
    solar_os_uart_status_t uart_status;
#endif
#if SOLAR_OS_PACKAGE_SERVICE_SPI
    solar_os_spi_status_t spi_status;
#endif
    solar_os_shell_io_t *term = terminal(ctx);

    if (argc == 2 && strcmp(argv[1], "--brief") == 0) {
        status_print_brief(term);
        return;
    }
    if (argc == 1 && report_is_narrow(term, 32U)) {
        status_print_brief(term);
        return;
    }
    if (argc != 1 && !(argc == 2 && strcmp(argv[1], "--full") == 0)) {
        solar_os_shell_diag_unexpected(term, "status", argv[1], "status [--brief|--full]");
        return;
    }

    solar_os_storage_get_status(storage_status, sizeof(storage_status));
#if SOLAR_OS_PACKAGE_SERVICE_BLE
    solar_os_ble_keyboard_get_status(ble_status, sizeof(ble_status));
#endif
#if SOLAR_OS_PACKAGE_SERVICE_WIFI
    solar_os_wifi_get_status_text(wifi_status, sizeof(wifi_status));
#endif
    solar_os_time_format_uptime(solar_os_time_uptime_ms(), uptime, sizeof(uptime));

#if SOLAR_OS_PACKAGE_SERVICE_BLE
    solar_os_shell_io_printf(term, "BLE: %s\n", ble_status);
#endif
    solar_os_shell_io_printf(term, "Storage: %s\n", storage_status);
#if SOLAR_OS_PACKAGE_SERVICE_WIFI
    solar_os_shell_io_printf(term, "WiFi: %s\n", wifi_status);
#endif
    solar_os_shell_io_printf(term, "Uptime: %s\n", uptime);
    solar_os_shell_session_t *shell_session =
        solar_os_context_shell_session(ctx);
    if (shell_session != NULL) {
        solar_os_shell_io_printf(
            term,
            "Last exit: %d\n",
            solar_os_shell_session_last_exit_code(shell_session));
    }
#if SOLAR_OS_PACKAGE_SERVICE_BATTERY
    const esp_err_t battery_err = solar_os_battery_get_status(&battery_status);
    if (battery_err == ESP_OK) {
        solar_os_shell_io_printf(term,
                                 "Battery: %u.%03u V, %u%% est.\n",
                                 (unsigned)(battery_status.voltage_mv / 1000U),
                                 (unsigned)(battery_status.voltage_mv % 1000U),
                                 (unsigned)battery_status.percent);
    } else if (battery_err == ESP_ERR_NOT_SUPPORTED) {
        solar_os_shell_io_writeln(term, "Battery: not available on this board");
    } else {
        solar_os_shell_io_printf(term, "Battery: unavailable (%s)\n", solar_os_shell_error_text(battery_err));
    }
#endif
    solar_os_shell_io_printf(term,
                             "Heap: internal %u, PSRAM %u\n",
                             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
#if SOLAR_OS_PACKAGE_SERVICE_I2C
    if (solar_os_board_has(SOLAR_OS_BOARD_CAP_I2C)) {
        solar_os_shell_io_printf(term,
                                 "I2C: SDA %d, SCL %d, %" PRIu32 " Hz\n",
                                 solar_os_i2c_get_sda_pin(),
                                 solar_os_i2c_get_scl_pin(),
                                 solar_os_i2c_get_speed_hz());
    } else {
        solar_os_shell_io_writeln(term, "I2C: not available on this board");
    }
#endif
#if SOLAR_OS_PACKAGE_SERVICE_SPI
    if (solar_os_spi_get_status(&spi_status) == ESP_OK && spi_status.available) {
        solar_os_shell_io_printf(term,
                                 "%s: SCK %d, MISO %d, MOSI %d, CS",
                                 spi_status.name[0] != '\0' ? spi_status.name : "SPI",
                                 spi_status.sclk_pin,
                                 spi_status.miso_pin,
                                 spi_status.mosi_pin);
        for (size_t i = 0; i < spi_status.cs_count; i++) {
            solar_os_shell_io_printf(term,
                                     " %s(GPIO%d)",
                                     spi_status.cs[i].name,
                                     spi_status.cs[i].pin);
        }
        solar_os_shell_io_put_char(term, '\n');
    } else {
        solar_os_shell_io_writeln(term, "SPI: not available on this board");
    }
#endif
#if SOLAR_OS_PACKAGE_SERVICE_AUDIO
    solar_os_audio_get_status(&audio_status);
    if (solar_os_audio_output_available()) {
        solar_os_shell_io_printf(term,
                                 "Audio: %s, %" PRIu32 " Hz %uch %ubit, vol %u, mic ",
                                 audio_status.initialized ? "on" : "off",
                                 audio_status.sample_rate,
                                 (unsigned)audio_status.channels,
                                 (unsigned)audio_status.bits_per_sample,
                                 (unsigned)audio_status.volume);
        audio_print_gain(term, audio_status.mic_gain_db);
        solar_os_shell_io_put_char(term, '\n');
    } else {
        solar_os_shell_io_writeln(term, "Audio: not available on this board");
    }
#endif
#if SOLAR_OS_PACKAGE_SERVICE_UART
    solar_os_uart_get_status(&uart_status);
    if (uart_status.initialized) {
        if (uart_status.rx_buffered_valid) {
            solar_os_shell_io_printf(term,
                                     "UART: UART%d TX %d RX %d, %" PRIu32 " baud, %s mode, %u buffered\n",
                                     uart_status.port_num,
                                     uart_status.tx_pin,
                                     uart_status.rx_pin,
                                     uart_status.baud_rate,
                                     solar_os_uart_mode_name(uart_status.mode),
                                     (unsigned)uart_status.rx_buffered);
        } else {
            solar_os_shell_io_printf(term,
                                     "UART: UART%d TX %d RX %d, %" PRIu32 " baud, %s mode, buffered busy\n",
                                     uart_status.port_num,
                                     uart_status.tx_pin,
                                     uart_status.rx_pin,
                                     uart_status.baud_rate,
                                     solar_os_uart_mode_name(uart_status.mode));
        }
    } else {
        if (uart_status.port_num >= 0) {
            solar_os_shell_io_printf(term,
                                     "UART: unavailable (UART%d TX %d RX %d)\n",
                                     uart_status.port_num,
                                     uart_status.tx_pin,
                                     uart_status.rx_pin);
        } else {
            solar_os_shell_io_writeln(term, "UART: not available on this board");
        }
    }
#endif
}

void solar_os_shell_cmd_uptime(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *term = terminal(ctx);
    char uptime[32];

    (void)argv;

    if (argc != 1) {
        solar_os_shell_diag_unexpected(term, "uptime", argv[1], "uptime");
        return;
    }

    solar_os_time_format_uptime(solar_os_time_uptime_ms(), uptime, sizeof(uptime));
    solar_os_shell_io_printf(term, "up %s\n", uptime);
}

typedef struct {
    char name[NVS_NS_NAME_MAX_SIZE];
    size_t key_count;
    size_t used_entries;
    bool usage_valid;
} nvs_namespace_summary_t;

static const char *nvs_type_name(nvs_type_t type)
{
    switch (type) {
    case NVS_TYPE_U8: return "u8";
    case NVS_TYPE_I8: return "i8";
    case NVS_TYPE_U16: return "u16";
    case NVS_TYPE_I16: return "i16";
    case NVS_TYPE_U32: return "u32";
    case NVS_TYPE_I32: return "i32";
    case NVS_TYPE_U64: return "u64";
    case NVS_TYPE_I64: return "i64";
    case NVS_TYPE_STR: return "string";
    case NVS_TYPE_BLOB: return "blob";
    default: return "unknown";
    }
}

static size_t nvs_scalar_size(nvs_type_t type)
{
    switch (type) {
    case NVS_TYPE_U8:
    case NVS_TYPE_I8:
        return 1U;
    case NVS_TYPE_U16:
    case NVS_TYPE_I16:
        return 2U;
    case NVS_TYPE_U32:
    case NVS_TYPE_I32:
        return 4U;
    case NVS_TYPE_U64:
    case NVS_TYPE_I64:
        return 8U;
    default:
        return 0U;
    }
}

static esp_err_t nvs_value_size(nvs_handle_t handle,
                                const nvs_entry_info_t *info,
                                size_t *size)
{
    *size = nvs_scalar_size(info->type);
    if (*size != 0U) {
        return ESP_OK;
    }
    if (info->type == NVS_TYPE_STR) {
        return nvs_get_str(handle, info->key, NULL, size);
    }
    if (info->type == NVS_TYPE_BLOB) {
        return nvs_get_blob(handle, info->key, NULL, size);
    }
    return ESP_ERR_NOT_SUPPORTED;
}

static size_t nvs_value_entries(nvs_type_t type, size_t size)
{
    if (type == NVS_TYPE_BLOB) {
        return 2U + (size + 31U) / 32U;
    }
    if (type == NVS_TYPE_STR) {
        return 1U + (size + 31U) / 32U;
    }
    return nvs_scalar_size(type) != 0U ? 1U : 0U;
}

static int nvs_namespace_compare(const void *left, const void *right)
{
    const nvs_namespace_summary_t *a = left;
    const nvs_namespace_summary_t *b = right;
    return strcmp(a->name, b->name);
}

static void nvs_list_namespaces(solar_os_shell_io_t *term)
{
    nvs_stats_t stats;
    esp_err_t error = nvs_get_stats(NULL, &stats);
    if (error != ESP_OK) {
        solar_os_shell_io_table_printf(term, "nvs list: %s\n",
                                 solar_os_shell_error_text(error));
        return;
    }
    if (stats.namespace_count == 0U) {
        solar_os_shell_io_table_writeln(term, "nvs: no namespaces");
        return;
    }

    nvs_namespace_summary_t *summaries = solar_os_memory_calloc(
        stats.namespace_count,
        sizeof(*summaries),
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
        "nvs.list");
    if (summaries == NULL) {
        solar_os_shell_io_table_writeln(term, "nvs list: out of memory");
        return;
    }

    size_t count = 0;
    nvs_iterator_t iterator = NULL;
    error = nvs_entry_find(NVS_DEFAULT_PART_NAME, NULL, NVS_TYPE_ANY,
                           &iterator);
    while (error == ESP_OK) {
        nvs_entry_info_t info;
        error = nvs_entry_info(iterator, &info);
        if (error != ESP_OK) {
            break;
        }
        size_t index = 0;
        while (index < count &&
               strcmp(summaries[index].name, info.namespace_name) != 0) {
            index++;
        }
        if (index == count && count < stats.namespace_count) {
            strlcpy(summaries[count].name,
                    info.namespace_name,
                    sizeof(summaries[count].name));
            count++;
        }
        if (index < count) {
            summaries[index].key_count++;
        }
        error = nvs_entry_next(&iterator);
    }
    nvs_release_iterator(iterator);
    if (error != ESP_ERR_NVS_NOT_FOUND) {
        solar_os_memory_free(summaries);
        solar_os_shell_io_table_printf(term, "nvs list: %s\n",
                                 solar_os_shell_error_text(error));
        return;
    }

    for (size_t i = 0; i < count; i++) {
        nvs_handle_t handle = 0;
        if (nvs_open(summaries[i].name, NVS_READONLY, &handle) == ESP_OK) {
            size_t used = 0;
            if (nvs_get_used_entry_count(handle, &used) == ESP_OK) {
                summaries[i].used_entries = used + 1U;
                summaries[i].usage_valid = true;
            }
            nvs_close(handle);
        }
    }
    qsort(summaries, count, sizeof(*summaries), nvs_namespace_compare);

    solar_os_shell_io_table_writeln(term, "Namespace        Keys Entries");
    for (size_t i = 0; i < count; i++) {
        if (summaries[i].usage_valid) {
            solar_os_shell_io_table_printf(term, "%-15s %4u %7u\n",
                                     summaries[i].name,
                                     (unsigned)summaries[i].key_count,
                                     (unsigned)summaries[i].used_entries);
        } else {
            solar_os_shell_io_table_printf(term, "%-15s %4u       ?\n",
                                     summaries[i].name,
                                     (unsigned)summaries[i].key_count);
        }
    }
    solar_os_shell_io_table_printf(term,
                             "%u non-empty namespaces listed; NVS reports %u total\n",
                             (unsigned)count,
                             (unsigned)stats.namespace_count);
    solar_os_memory_free(summaries);
}

static void nvs_list_namespace(solar_os_shell_io_t *term,
                               const char *namespace_name)
{
    nvs_handle_t handle = 0;
    esp_err_t error = nvs_open(namespace_name, NVS_READONLY, &handle);
    if (error != ESP_OK) {
        solar_os_shell_io_table_printf(term, "nvs list: %s: %s\n",
                                 namespace_name,
                                 solar_os_shell_error_text(error));
        return;
    }

    size_t used = 0;
    const bool usage_valid = nvs_get_used_entry_count(handle, &used) == ESP_OK;
    solar_os_shell_io_table_writeln(term, "Key             Type      Bytes Entries");
    size_t key_count = 0;
    nvs_iterator_t iterator = NULL;
    error = nvs_entry_find(NVS_DEFAULT_PART_NAME,
                           namespace_name,
                           NVS_TYPE_ANY,
                           &iterator);
    while (error == ESP_OK) {
        nvs_entry_info_t info;
        error = nvs_entry_info(iterator, &info);
        if (error != ESP_OK) {
            break;
        }
        size_t size = 0;
        const esp_err_t size_error = nvs_value_size(handle, &info, &size);
        const size_t entries = size_error == ESP_OK ?
            nvs_value_entries(info.type, size) : 0U;
        if (size_error == ESP_OK) {
            solar_os_shell_io_table_printf(term, "%-15s %-8s %6u %7u\n",
                                     info.key,
                                     nvs_type_name(info.type),
                                     (unsigned)size,
                                     (unsigned)entries);
        } else {
            solar_os_shell_io_table_printf(term, "%-15s %-8s      ?       ?\n",
                                     info.key,
                                     nvs_type_name(info.type));
        }
        key_count++;
        error = nvs_entry_next(&iterator);
    }
    nvs_release_iterator(iterator);
    nvs_close(handle);

    if (error != ESP_ERR_NVS_NOT_FOUND) {
        solar_os_shell_io_table_printf(term, "nvs list: %s: %s\n",
                                 namespace_name,
                                 solar_os_shell_error_text(error));
        return;
    }
    if (usage_valid) {
        solar_os_shell_io_table_printf(term,
                                 "%s: %u keys, %u entries including namespace\n",
                                 namespace_name,
                                 (unsigned)key_count,
                                 (unsigned)(used + 1U));
    } else {
        solar_os_shell_io_table_printf(term, "%s: %u keys\n",
                                 namespace_name, (unsigned)key_count);
    }
}

static void nvs_erase_selection(solar_os_context_t *ctx,
                                solar_os_shell_io_t *term,
                                const char *namespace_name,
                                const char *key)
{
    nvs_handle_t handle = 0;
    esp_err_t error = nvs_open(namespace_name, NVS_READONLY, &handle);
    if (error != ESP_OK) {
        solar_os_shell_io_printf(term, "nvs erase: %s: %s\n",
                                 namespace_name,
                                 solar_os_shell_error_text(error));
        return;
    }
    if (key != NULL) {
        nvs_type_t type;
        error = nvs_find_key(handle, key, &type);
    }
    nvs_close(handle);
    if (error != ESP_OK) {
        solar_os_shell_io_printf(term, "nvs erase: %s%s%s: %s\n",
                                 namespace_name,
                                 key != NULL ? "/" : "",
                                 key != NULL ? key : "",
                                 solar_os_shell_error_text(error));
        return;
    }

    error = nvs_open(namespace_name, NVS_READWRITE, &handle);
    if (error == ESP_OK) {
        error = key != NULL ? nvs_erase_key(handle, key) : nvs_erase_all(handle);
    }
    if (error == ESP_OK) {
        error = nvs_commit(handle);
    }
    if (handle != 0) {
        nvs_close(handle);
    }
    if (error != ESP_OK) {
        solar_os_shell_io_printf(term, "nvs erase: %s%s%s: %s\n",
                                 namespace_name,
                                 key != NULL ? "/" : "",
                                 key != NULL ? key : "",
                                 solar_os_shell_error_text(error));
        return;
    }

    if (key != NULL) {
        solar_os_shell_io_printf(term,
                                 "NVS key %s/%s erased; rebooting\n",
                                 namespace_name, key);
    } else {
        solar_os_shell_io_printf(
            term,
            "NVS namespace %s cleared; its namespace record remains; rebooting\n",
            namespace_name);
    }
    solar_os_shell_io_flush(term);
    vTaskDelay(pdMS_TO_TICKS(100));
    solar_os_context_reboot(ctx, "NVS selection erased");
}

void solar_os_shell_cmd_nvs(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *term = terminal(ctx);

    if (argc < 2) {
        solar_os_shell_diag_subcommand(
            term,
            "nvs",
            argc,
            argv,
            "nvs status|list [namespace]|erase <namespace> [key]|backup [file]|restore [file]|clear",
            nvs_commands,
            sizeof(nvs_commands) / sizeof(nvs_commands[0]));
        return;
    }

    if (strcmp(argv[1], "list") == 0) {
        if (argc > 3) {
            solar_os_shell_diag_unexpected(term,
                                           "nvs list",
                                           argv[3],
                                           "nvs list [namespace]");
            return;
        }
        if (argc == 3) {
            nvs_list_namespace(term, argv[2]);
        } else {
            nvs_list_namespaces(term);
        }
        return;
    }

    if (strcmp(argv[1], "erase") == 0) {
        if (argc < 3) {
            solar_os_shell_io_writeln(
                term, "usage: nvs erase <namespace> [key]");
            return;
        }
        if (argc > 4) {
            solar_os_shell_diag_unexpected(
                term, "nvs erase", argv[4],
                "nvs erase <namespace> [key]");
            return;
        }
        nvs_erase_selection(ctx, term, argv[2], argc == 4 ? argv[3] : NULL);
        return;
    }

    if (strcmp(argv[1], "status") == 0) {
        if (argc != 2) {
            solar_os_shell_diag_unexpected(term,
                                           "nvs status",
                                           argv[2],
                                           "nvs status");
            return;
        }
        nvs_stats_t stats;
        const esp_err_t error = nvs_get_stats(NULL, &stats);
        if (error != ESP_OK) {
            solar_os_shell_io_printf(
                term, "nvs status: %s\n", solar_os_shell_error_text(error));
            return;
        }

        const esp_partition_t *partition = esp_partition_find_first(
            ESP_PARTITION_TYPE_DATA,
            ESP_PARTITION_SUBTYPE_DATA_NVS,
            "nvs");
        if (partition != NULL) {
            solar_os_shell_io_printf(
                term, "NVS partition: %u bytes\n", (unsigned)partition->size);
        } else {
            solar_os_shell_io_writeln(term, "NVS partition: unknown");
        }
        solar_os_shell_io_printf(
            term,
            "Entries: used %u, free %u, available %u, total %u\n",
            (unsigned)stats.used_entries,
            (unsigned)stats.free_entries,
            (unsigned)stats.available_entries,
            (unsigned)stats.total_entries);
        solar_os_shell_io_printf(
            term, "Namespaces: %u\n", (unsigned)stats.namespace_count);
        return;
    }

    if (strcmp(argv[1], "backup") == 0 ||
        strcmp(argv[1], "restore") == 0) {
        const bool restore = strcmp(argv[1], "restore") == 0;
        const char *operation = restore ? "nvs restore" : "nvs backup";
        if (argc > 3) {
            solar_os_shell_diag_unexpected(
                term,
                operation,
                argv[3],
                restore ? "nvs restore [file]" : "nvs backup [file]");
            return;
        }

        const char *path_arg = argc == 3 ?
            argv[2] : SOLAR_OS_NVS_BACKUP_DEFAULT_PATH;
        char path[SOLAR_OS_STORAGE_PATH_MAX];
        if (!solar_os_shell_resolve_path_for_command(ctx,
                                                     term,
                                                     operation,
                                                     path_arg,
                                                     path,
                                                     sizeof(path))) {
            return;
        }
        if (!restore && argc == 2) {
            char directory[SOLAR_OS_STORAGE_PATH_MAX];
            if (!solar_os_shell_resolve_path_for_command(ctx,
                                                         term,
                                                         operation,
                                                         "/.solar",
                                                         directory,
                                                         sizeof(directory))) {
                return;
            }
            if (solar_os_storage_mkdir(directory) != ESP_OK &&
                errno != EEXIST) {
                solar_os_shell_io_printf(term,
                                         "nvs backup: %s: cannot create directory\n",
                                         directory);
                return;
            }
        }

        solar_os_nvs_backup_result_t result;
        const esp_err_t error = restore ?
            solar_os_nvs_backup_restore(path, &result) :
            solar_os_nvs_backup_create(path, &result);
        if (error == ESP_OK) {
            solar_os_shell_io_printf(
                term,
                restore ?
                    "NVS restored from %s (%u bytes, CRC32 %08" PRIx32 "); rebooting\n" :
                    "NVS backed up to %s (%u bytes, CRC32 %08" PRIx32 ")\n",
                path,
                (unsigned)result.partition_size,
                result.crc32);
            if (!restore) {
                solar_os_shell_io_writeln(
                    term,
                    "Warning: the backup contains unencrypted credentials and settings");
            }
        } else {
            solar_os_shell_io_printf(term,
                                     "%s: %s: %s\n",
                                     operation,
                                     path,
                                     solar_os_shell_error_text(error));
        }
        if (result.reboot_required) {
            solar_os_shell_io_flush(term);
            vTaskDelay(pdMS_TO_TICKS(100));
            solar_os_context_reboot(ctx,
                                    error == ESP_OK ?
                                        "NVS restored" :
                                        (restore ?
                                             "NVS restore recovery" :
                                             "NVS backup recovery"));
        }
        return;
    }

    if (strcmp(argv[1], "clear") != 0) {
        solar_os_shell_diag_subcommand(
            term,
            "nvs",
            argc,
            argv,
            "nvs status|list [namespace]|erase <namespace> [key]|backup [file]|restore [file]|clear",
            nvs_commands,
            sizeof(nvs_commands) / sizeof(nvs_commands[0]));
        return;
    }
    if (argc != 2) {
        solar_os_shell_diag_unexpected(term,
                                       "nvs clear",
                                       argv[2],
                                       "nvs clear");
        return;
    }

    const esp_err_t error = nvs_flash_erase();
    if (error != ESP_OK) {
        (void)nvs_flash_init();
        solar_os_shell_io_printf(
            term, "nvs clear: %s\n", solar_os_shell_error_text(error));
        return;
    }

    solar_os_shell_io_writeln(
        term, "NVS cleared; all saved settings removed; rebooting");
    solar_os_shell_io_flush(term);
    vTaskDelay(pdMS_TO_TICKS(100));
    solar_os_context_reboot(ctx, "NVS cleared");
}

static void mem_print_region(solar_os_shell_io_t *term,
                             const char *label,
                             const solar_os_memory_region_status_t *region)
{
    char total[16];
    char free_now[16];
    char low[16];
    char largest[16];

    format_bytes(region->total, total, sizeof(total));
    format_bytes(region->free, free_now, sizeof(free_now));
    format_bytes(region->minimum_free, low, sizeof(low));
    format_bytes(region->largest_free, largest, sizeof(largest));
    solar_os_shell_io_table_printf(term,
                             "%s: total %s free %s low %s max %s\n",
                             label,
                             total,
                             free_now,
                             low,
                             largest);
}

#if SOLAR_OS_PACKAGE_SERVICE_ENGINES
static uint64_t engine_us_to_ms(uint64_t us)
{
    return (us + 500ULL) / 1000ULL;
}

static uint64_t engine_util_tenths(const solar_os_engine_stats_t *stats)
{
    if (stats == NULL || stats->since_us == 0) {
        return 0;
    }
    return (stats->busy_us * 1000ULL) / stats->since_us;
}

static void engine_print_stats(solar_os_shell_io_t *term,
                               const solar_os_engine_stats_t *stats)
{
    const uint64_t util = engine_util_tenths(stats);

    solar_os_shell_io_table_printf(term,
                             "%-8s %-8s %s ops=%" PRIu64
                             " work=%" PRIu64 "ms busy=%" PRIu64
                             "ms util=%" PRIu64 ".%u%% units=%" PRIu64,
                             stats->name,
                             stats->class_name[0] != '\0' ? stats->class_name : "-",
                             stats->active ? "active" : "idle",
                             stats->op_count,
                             engine_us_to_ms(stats->work_us),
                             engine_us_to_ms(stats->busy_us),
                             util / 10ULL,
                             (unsigned)(util % 10ULL),
                             stats->unit_count);
    if (stats->op_count > 0) {
        solar_os_shell_io_table_printf(term,
                                 " last=%" PRIu64 "us max=%" PRIu64 "us",
                                 stats->last_us,
                                 stats->max_us);
    }
    if (stats->owner[0] != '\0') {
        solar_os_shell_io_table_printf(term, " owner=%s", stats->owner);
    }
    if (stats->label[0] != '\0') {
        solar_os_shell_io_table_printf(term, " label=%s", stats->label);
    }
    solar_os_shell_io_table_put_char(term, '\n');
}

void solar_os_shell_cmd_engine(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *term = terminal(ctx);

    if (argc > 2) {
        solar_os_shell_diag_unexpected(term, "engine", argv[2],
                                       "engine [status|list|reset]");
        return;
    }

    const char *action = argc == 2 ? argv[1] : "status";
    if (strcmp(action, "reset") == 0) {
        solar_os_engine_reset_all();
        solar_os_shell_io_writeln(term, "engine counters reset");
        return;
    }
    if (strcmp(action, "status") != 0 && strcmp(action, "list") != 0) {
        solar_os_shell_diag_subcommand(term,
                                       "engine",
                                       argc,
                                       argv,
                                       "engine [status|list|reset]",
                                       engine_commands,
                                       sizeof(engine_commands) / sizeof(engine_commands[0]));
        return;
    }

    const size_t count = solar_os_engine_count();
    if (count == 0) {
        solar_os_shell_io_writeln(term, "no engines registered");
        return;
    }

    for (size_t i = 0; i < count; i++) {
        solar_os_engine_stats_t stats;
        if (solar_os_engine_get(i, &stats)) {
            engine_print_stats(term, &stats);
        }
    }
}
#endif

void solar_os_shell_cmd_mem(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *term = terminal(ctx);
    solar_os_memory_status_t status;

    if (argc == 2 && strcmp(argv[1], "owners") == 0) {
        const size_t capacity = 513U;
        solar_os_memory_owner_status_t *owners = solar_os_memory_calloc(capacity,
            sizeof(*owners), SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "mem.diagnostics");
        if (!owners) {
            solar_os_shell_io_table_writeln(term, "Not enough memory for owner snapshot");
            return;
        }
        size_t count = solar_os_memory_get_owners(owners, capacity);
        const bool narrow = report_is_narrow(term, 56U);
        solar_os_shell_io_table_writeln(term, narrow ? "   BYTES OWNER" :
            "MANAGED OWNER            BYTES   OBJECTS MOVABLE  LARGEST");
        for (size_t i = 0; i < count; ++i) {
            const solar_os_memory_owner_status_t *owner = &owners[i];
            if (narrow) {
                solar_os_shell_io_table_printf(term, "%8u %s\n",
                    (unsigned)owner->bytes, owner->owner);
                continue;
            }
            solar_os_shell_io_table_printf(term, "%-23s %7u %7u %7u %7u\n",
                owner->owner, (unsigned)owner->bytes, (unsigned)owner->allocations,
                (unsigned)owner->movable_bytes, (unsigned)owner->largest);
        }
        solar_os_memory_free(owners);
        return;
    }
    if (argc == 2 && (strcmp(argv[1], "reclaim") == 0 || strcmp(argv[1], "compact") == 0)) {
        solar_os_memory_status_t before;
        solar_os_memory_get_status(&before);
        const bool compact = strcmp(argv[1], "compact") == 0;
        const size_t changed = compact ? solar_os_memory_compact() : solar_os_memory_reclaim();
        solar_os_memory_get_status(&status);
        solar_os_shell_io_table_printf(term,
            "%s %u bytes\nPSRAM free: %u -> %u bytes\n"
            "Largest free block: %u -> %u bytes\n",
            compact ? "Moved" : "Released", (unsigned)changed, (unsigned)before.external.free,
            (unsigned)status.external.free, (unsigned)before.external.largest_free,
            (unsigned)status.external.largest_free);
        return;
    }
    if (argc > 2 || (argc == 2 && strcmp(argv[1], "policy") != 0)) {
        if (argc > 2) {
            solar_os_shell_diag_unexpected(term, "mem", argv[2], "mem [policy|reclaim|compact|owners]");
        } else {
            static const char * const values[] = {"policy", "reclaim", "compact", "owners"};
            solar_os_shell_diag_unknown(term,
                                        "mem",
                                        "argument",
                                        argv[1],
                                        solar_os_shell_suggest(argv[1], values, 4),
                                        "mem [policy|reclaim|compact|owners]");
        }
        return;
    }

    solar_os_memory_get_status(&status);
    if (argc == 1 && report_is_narrow(term, 48U)) {
        char internal[16], external[16], dma[16];
        format_bytes(status.internal.free, internal, sizeof(internal));
        format_bytes(status.external.free, external, sizeof(external));
        format_bytes(status.dma.free, dma, sizeof(dma));
        solar_os_shell_io_table_printf(term, "SRAM %s free\nPSRAM %s free\nDMA %s free\n",
            internal, external, dma);
        return;
    }
    mem_print_region(term, "Internal", &status.internal);
    mem_print_region(term, "PSRAM", &status.external);
    mem_print_region(term, "DMA", &status.dma);
    if (status.arena.total) {
        solar_os_shell_io_table_printf(term,
            "Managed PSRAM: total %u free %u largest %u resident %u bytes, %u allocations\n",
            (unsigned)status.arena.total, (unsigned)status.arena.free,
            (unsigned)status.arena.largest, (unsigned)status.arena.resident,
            (unsigned)status.arena.allocations);
    }

    if (argc == 1) {
        return;
    }

    solar_os_shell_io_table_printf(term, "SDK PSRAM: free %u largest %u bytes\n",
        (unsigned)status.external_sdk.free, (unsigned)status.external_sdk.largest_free);
    solar_os_memory_pressure_stats_t pressure;
    solar_os_memory_get_pressure_stats(&pressure);
    solar_os_shell_io_table_printf(term,
        "Pressure: passes %u callbacks %u busy %u low-stack %u released %u moved %u bytes\n",
        (unsigned)pressure.requests, (unsigned)pressure.callbacks, (unsigned)pressure.busy,
        (unsigned)pressure.low_stack,
        (unsigned)pressure.released_bytes, (unsigned)pressure.moved_bytes);
    solar_os_shell_io_table_printf(term,
        "Recovery: last %u us max %u us; compactions last %u total %u\n",
        (unsigned)pressure.last_duration_us, (unsigned)pressure.max_duration_us,
        (unsigned)pressure.last_compactions, (unsigned)pressure.compactions);

    char reserve[16];
    char fallback_max[16];
    format_bytes(status.internal_reserve, reserve, sizeof(reserve));
    format_bytes(status.internal_fallback_max, fallback_max, sizeof(fallback_max));
    solar_os_shell_io_table_printf(term,
                             "Policy: internal reserve %s, fallback max %s\n",
                             reserve,
                             fallback_max);

    for (size_t i = 0; i < SOLAR_OS_MEMORY_CLASS_COUNT; i++) {
        const solar_os_memory_class_stats_t *stats = &status.classes[i];
        char requested[16];
        format_bytes(stats->requested_bytes, requested, sizeof(requested));
        solar_os_shell_io_table_printf(term,
                                 "%-18s req=%" PRIu32 " ok=%" PRIu32
                                 " fail=%" PRIu32 " fallback=%" PRIu32
                                 " bytes=%s\n",
                                 solar_os_memory_class_name((solar_os_memory_class_t)i),
                                 stats->requests,
                                 stats->successes,
                                 stats->failures,
                                 stats->fallbacks,
                                 requested);
    }

    solar_os_task_status_t task_status;
    solar_os_task_get_status(&task_status);
    for (size_t i = 0; i < SOLAR_OS_TASK_ROLE_COUNT; i++) {
        const solar_os_task_role_stats_t *stats = &task_status.roles[i];
        char requested[16];
        format_bytes(stats->requested_stack_bytes, requested, sizeof(requested));
        solar_os_shell_io_table_printf(term,
                                 "task %-12s req=%" PRIu32 " ok=%" PRIu32
                                 " deny=%" PRIu32 " fail=%" PRIu32 " stack=%s\n",
                                 solar_os_task_role_name((solar_os_task_role_t)i),
                                 stats->requests,
                                 stats->successes,
                                 stats->denied,
                                 stats->failures,
                                 requested);
    }
    solar_os_shell_io_table_printf(term,
                             "task wait         now=%" PRIu32 " ok=%" PRIu32
                             " cancel=%" PRIu32 "\n",
                             task_status.waiting,
                             task_status.wait_successes,
                             task_status.wait_cancellations);

    if (status.last_failure_valid) {
        char failed_size[16];
        format_bytes(status.last_failure_size, failed_size, sizeof(failed_size));
        solar_os_shell_io_table_printf(term,
                                 "Last failure: %s tag=%s size=%s\n",
                                 solar_os_memory_class_name(status.last_failure_class),
                                 status.last_failure_tag,
                                 failed_size);
    }
    if (task_status.last_failure_valid) {
        char failed_stack[16];
        char failed_internal_free[16];
        char failed_internal_largest[16];
        char failed_external_free[16];
        char failed_external_largest[16];
        format_bytes(task_status.last_failure_stack_bytes,
                     failed_stack,
                     sizeof(failed_stack));
        format_bytes(task_status.last_failure_internal_free_bytes,
                     failed_internal_free,
                     sizeof(failed_internal_free));
        format_bytes(task_status.last_failure_internal_largest_block_bytes,
                     failed_internal_largest,
                     sizeof(failed_internal_largest));
        format_bytes(task_status.last_failure_external_free_bytes,
                     failed_external_free,
                     sizeof(failed_external_free));
        format_bytes(task_status.last_failure_external_largest_block_bytes,
                     failed_external_largest,
                     sizeof(failed_external_largest));
        solar_os_shell_io_table_printf(term,
                                 "Last task %s: %s role=%s stack=%s placement=%s\n",
                                 task_status.last_failure_denied ? "denial" : "failure",
                                 task_status.last_failure_name,
                                 solar_os_task_role_name(task_status.last_failure_role),
                                 failed_stack,
                                 task_status.last_failure_external_stack ?
                                     "PSRAM" : "internal");
        solar_os_shell_io_table_printf(term,
                                 "  at failure: internal free %s max %s; "
                                 "PSRAM free %s max %s\n",
                                 failed_internal_free,
                                 failed_internal_largest,
                                 failed_external_free,
                                 failed_external_largest);
    }
}

static bool ramfs_parse_size(const char *text, size_t *bytes)
{
    if (text == NULL || text[0] == '\0' || bytes == NULL) {
        return false;
    }

    char *end = NULL;
    errno = 0;
    unsigned long long value = strtoull(text, &end, 0);
    if (errno != 0 || end == text || value == 0) {
        return false;
    }

    uint64_t scale = 1;
    char suffix[4] = {0};
    size_t suffix_len = 0;
    while (*end != '\0' && suffix_len + 1 < sizeof(suffix)) {
        suffix[suffix_len++] = (char)tolower((unsigned char)*end++);
    }
    if (*end != '\0') {
        return false;
    }

    if (suffix[0] == '\0' || strcmp(suffix, "b") == 0) {
        scale = 1;
    } else if (strcmp(suffix, "k") == 0 ||
               strcmp(suffix, "kb") == 0 ||
               strcmp(suffix, "ki") == 0 ||
               strcmp(suffix, "kib") == 0) {
        scale = 1024ULL;
    } else if (strcmp(suffix, "m") == 0 ||
               strcmp(suffix, "mb") == 0 ||
               strcmp(suffix, "mi") == 0 ||
               strcmp(suffix, "mib") == 0) {
        scale = 1024ULL * 1024ULL;
    } else if (strcmp(suffix, "g") == 0 ||
               strcmp(suffix, "gb") == 0 ||
               strcmp(suffix, "gi") == 0 ||
               strcmp(suffix, "gib") == 0) {
        scale = 1024ULL * 1024ULL * 1024ULL;
    } else {
        return false;
    }

    if (value > UINT64_MAX / scale || value * scale > SIZE_MAX) {
        return false;
    }
    *bytes = (size_t)(value * scale);
    return true;
}

static void ramfs_print_usage(solar_os_shell_io_t *term)
{
    solar_os_shell_io_writeln(term, "usage:");
    solar_os_shell_io_writeln(term, "  ramfs [status]");
    solar_os_shell_io_writeln(term, "  ramfs mount /path size");
    solar_os_shell_io_writeln(term, "  ramfs unmount /path");
}

static void ramfs_print_status(solar_os_shell_io_t *term)
{
    const size_t count = solar_os_ramfs_mount_count();
    if (count == 0) {
        solar_os_shell_io_table_writeln(term, "ramfs: no mounts");
        return;
    }

    solar_os_shell_io_table_writeln(term, "PATH       TOTAL    USED     FREE     FILES DIRS OPEN");
    for (size_t i = 0; i < count; i++) {
        solar_os_ramfs_info_t info;
        char total[12];
        char used[12];
        char free_space[12];

        if (!solar_os_ramfs_get_info(i, &info)) {
            continue;
        }
        format_bytes(info.total_bytes, total, sizeof(total));
        format_bytes(info.used_bytes, used, sizeof(used));
        format_bytes(info.free_bytes, free_space, sizeof(free_space));
        solar_os_shell_io_table_printf(term,
                                 "%-10s %-8s %-8s %-8s %5u %4u %4u\n",
                                 info.mount_point,
                                 total,
                                 used,
                                 free_space,
                                 (unsigned)info.file_count,
                                 (unsigned)info.dir_count,
                                 (unsigned)info.open_count);
    }
}

void solar_os_shell_cmd_ramfs(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *term = terminal(ctx);

    if (argc == 1 || strcmp(argv[1], "status") == 0) {
        if (argc > 2) {
            solar_os_shell_diag_unexpected(term, "ramfs status", argv[2], "ramfs [status]");
            return;
        }
        ramfs_print_status(term);
        return;
    }

    if (strcmp(argv[1], "mount") == 0) {
        size_t quota = 0;
        if (argc < 3) {
            solar_os_shell_diag_missing(term, "ramfs mount", "<path>",
                                        "ramfs mount <path> <size>");
            return;
        }
        if (argc < 4) {
            solar_os_shell_diag_missing(term, "ramfs mount", "<size>",
                                        "ramfs mount <path> <size>");
            return;
        }
        if (argc > 4) {
            solar_os_shell_diag_unexpected(term, "ramfs mount", argv[4],
                                           "ramfs mount <path> <size>");
            return;
        }
        if (!ramfs_parse_size(argv[3], &quota)) {
            solar_os_shell_diag_invalid(term, "ramfs mount", "size", argv[3],
                                        "a byte count, optionally suffixed K or M",
                                        "ramfs mount <path> <size>", false);
            return;
        }

        const esp_err_t err = solar_os_ramfs_mount(argv[2], quota);
        if (err == ESP_OK) {
            ramfs_print_status(term);
        } else if (err == ESP_ERR_NOT_SUPPORTED) {
            solar_os_shell_io_writeln(term, "ramfs: PSRAM not available on this board");
        } else if (err == ESP_ERR_INVALID_STATE) {
            solar_os_shell_io_printf(term, "ramfs: mount point already in use: %s\n", argv[2]);
        } else if (err == ESP_ERR_INVALID_SIZE) {
            solar_os_shell_io_writeln(term, "ramfs: invalid size or mount path too long");
        } else {
            solar_os_shell_io_printf(term, "ramfs mount failed: %s\n", solar_os_shell_error_text(err));
        }
        return;
    }

    if (strcmp(argv[1], "unmount") == 0) {
        if (argc != 3) {
            if (argc < 3) {
                solar_os_shell_diag_missing(term, "ramfs unmount", "<path>",
                                            "ramfs unmount <path>");
            } else {
                solar_os_shell_diag_unexpected(term, "ramfs unmount", argv[3],
                                               "ramfs unmount <path>");
            }
            return;
        }

        const esp_err_t err = solar_os_ramfs_unmount(argv[2]);
        if (err == ESP_OK) {
            ramfs_print_status(term);
        } else if (err == ESP_ERR_NOT_SUPPORTED) {
            solar_os_shell_io_writeln(term, "ramfs: PSRAM not available on this board");
        } else if (err == ESP_ERR_NOT_FOUND) {
            solar_os_shell_io_printf(term, "ramfs: not mounted: %s\n", argv[2]);
        } else if (err == ESP_ERR_INVALID_STATE) {
            solar_os_shell_io_printf(term, "ramfs: mount is busy: %s\n", argv[2]);
        } else {
            solar_os_shell_io_printf(term, "ramfs unmount failed: %s\n", solar_os_shell_error_text(err));
        }
        return;
    }

    solar_os_shell_diag_subcommand(term,
                                   "ramfs",
                                   argc,
                                   argv,
                                   "ramfs status|mount|unmount",
                                   ramfs_commands,
                                   sizeof(ramfs_commands) / sizeof(ramfs_commands[0]));
}

void solar_os_shell_cmd_df(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *term = terminal(ctx);

    if (argc != 1) {
        solar_os_shell_diag_unexpected(term, "df", argv[1], "df");
        return;
    }

    const bool narrow = report_is_narrow(term, 50U);
    bool any = false;
    if (!narrow) {
        solar_os_shell_io_table_writeln(term, "Filesystem  Total    Used     Free     Use% Mount");
    }

    const esp_err_t scan_err = solar_os_storage_rescan();
    if (scan_err != ESP_OK && scan_err != ESP_ERR_NOT_SUPPORTED) {
        solar_os_shell_io_table_printf(term, "sd         read failed: %s\n",
            solar_os_shell_error_text(scan_err));
        any = true;
    }

    const size_t count = solar_os_storage_mount_count();
    for (size_t i = 0; i < count; i++) {
        solar_os_storage_mount_info_t mount;
        solar_os_storage_usage_t usage;
        char total[12];
        char used[12];
        char free_space[12];

        if (!solar_os_storage_get_mount(i, &mount)) {
            continue;
        }

        const esp_err_t err = solar_os_storage_get_usage_for_path(mount.mount_point, &usage);
        if (err != ESP_OK) {
            solar_os_shell_io_table_printf(term, "%-10s read failed: %s\n",
                mount.name, solar_os_shell_error_text(err));
            any = true;
            continue;
        }

        format_bytes(usage.total_bytes, total, sizeof(total));
        format_bytes(usage.free_bytes, free_space, sizeof(free_space));
        any = true;
        if (narrow) {
            solar_os_shell_io_table_printf(term, "%s\nFree  %s\nTotal %s\n",
                mount.mount_point, free_space, total);
            continue;
        }

        format_bytes(usage.used_bytes, used, sizeof(used));
        const uint32_t used_percent = usage.total_bytes > 0 ?
            (uint32_t)((usage.used_bytes * 100ULL) / usage.total_bytes) :
            0U;

        solar_os_shell_io_table_printf(term, "%-10s %-8s %-8s %-8s %3u%% %s\n",
            mount.name, total, used, free_space, (unsigned)used_percent, mount.mount_point);
    }

    if (!any) {
        solar_os_shell_io_table_writeln(term, "df: no mounted filesystems");
    }
}

static char task_state_char(eTaskState state)
{
    switch (state) {
    case eRunning:
        return 'R';
    case eReady:
        return 'r';
    case eBlocked:
        return 'B';
    case eSuspended:
        return 'S';
    case eDeleted:
        return 'D';
    case eInvalid:
    default:
        return '?';
    }
}

void solar_os_shell_cmd_top(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *term = terminal(ctx);

    (void)argv;

    if (argc != 1) {
        solar_os_shell_diag_unexpected(term, "top", argv[1], "top");
        return;
    }

#if (configUSE_TRACE_FACILITY == 1)
    const UBaseType_t task_capacity = uxTaskGetNumberOfTasks() + 4;
    TaskStatus_t *tasks = solar_os_memory_calloc(task_capacity,
                                                 sizeof(TaskStatus_t),
                                                 SOLAR_OS_MEMORY_TRANSIENT,
                                                 "shell.top");
    if (tasks == NULL) {
        solar_os_shell_io_table_writeln(term, "top: out of memory");
        return;
    }

#if (configGENERATE_RUN_TIME_STATS == 1)
    configRUN_TIME_COUNTER_TYPE total_runtime = 0;
    UBaseType_t task_count = uxTaskGetSystemState(tasks, task_capacity, &total_runtime);
#else
    UBaseType_t task_count = uxTaskGetSystemState(tasks, task_capacity, NULL);
#endif
    if (task_count == 0) {
        solar_os_memory_free(tasks);
        solar_os_shell_io_table_writeln(term, "top: task snapshot failed");
        return;
    }

    for (UBaseType_t i = 0; i < task_count; i++) {
        for (UBaseType_t j = i + 1; j < task_count; j++) {
            if (tasks[j].ulRunTimeCounter > tasks[i].ulRunTimeCounter) {
                const TaskStatus_t temp = tasks[i];
                tasks[i] = tasks[j];
                tasks[j] = temp;
            }
        }
    }

    const bool narrow = report_is_narrow(term, 32U);
    solar_os_shell_io_table_writeln(term, narrow ? "Task / S Pri CPU Stack" :
                                                 "TASK         S PRI CPU% STACK");
    for (UBaseType_t i = 0; i < task_count; i++) {
        char stack_free[16];
        const char *name = tasks[i].pcTaskName != NULL ? tasks[i].pcTaskName : "?";
        const uint64_t stack_bytes = (uint64_t)tasks[i].usStackHighWaterMark * sizeof(StackType_t);
        format_bytes(stack_bytes, stack_free, sizeof(stack_free));

#if (configGENERATE_RUN_TIME_STATS == 1)
        const uint64_t cpu_tenths = total_runtime > 0 ?
            (((uint64_t)tasks[i].ulRunTimeCounter * 1000ULL) + ((uint64_t)total_runtime / 2ULL)) /
                (uint64_t)total_runtime :
            0ULL;
#else
        const uint64_t cpu_tenths = 0ULL;
#endif
        if (narrow) {
            solar_os_shell_io_table_printf(term, "%s\n  %c p%u %" PRIu64 ".%u%% %s\n",
                name, task_state_char(tasks[i].eCurrentState),
                (unsigned)tasks[i].uxCurrentPriority, cpu_tenths / 10U,
                (unsigned)(cpu_tenths % 10U), stack_free);
            continue;
        }
        solar_os_shell_io_table_printf(term, "%-12.12s %c %3u %3" PRIu64 ".%u %s\n",
            name, task_state_char(tasks[i].eCurrentState),
            (unsigned)tasks[i].uxCurrentPriority, cpu_tenths / 10U,
            (unsigned)(cpu_tenths % 10U), stack_free);
    }

    solar_os_memory_free(tasks);
#else
    solar_os_shell_io_table_writeln(term, "top: FreeRTOS trace facility disabled");
#endif
}
