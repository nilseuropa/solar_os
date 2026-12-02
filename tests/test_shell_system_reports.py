from pathlib import Path
import unittest

from test_foreground_presenter import production_functions
from test_shutdown_policy import run_c

ROOT = Path(__file__).resolve().parents[1]


class ShellSystemReportsTest(unittest.TestCase):
    def test_df_and_mem_keep_report_rows_on_one_line(self):
        source = (ROOT / "src/shell/solar_os_shell_system.c").read_text()
        functions = production_functions(source, (
            "report_is_narrow", "format_bytes", "mem_print_region",
            "solar_os_shell_cmd_mem", "solar_os_shell_cmd_df",
        ))
        run_c(r'''
#include <assert.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#include "solar_os_memory.h"
#include "solar_os_native_task_admission_abi.h"
#include "solar_os_shell_io.h"
#include "solar_os_storage.h"

static solar_os_shell_io_t io;
static char output[4096];
static size_t length, column;
static const char mount_path[] = "/removable-storage/volume";

static void reset(solar_os_shell_io_kind_t kind, uint16_t cols)
{
    io = (solar_os_shell_io_t){.kind = kind, .cols = cols, .rows = 100};
    length = column = 0;
    output[0] = '\0';
}

size_t solar_os_terminal_cols(const solar_os_terminal_t *term) { (void)term; return io.cols; }
size_t solar_os_terminal_cursor_col(const solar_os_terminal_t *term) { (void)term; return column; }
size_t solar_os_terminal_cursor_row(const solar_os_terminal_t *term) { (void)term; return 0; }

static void capture(const char *text, size_t count)
{
    assert(length + count < sizeof(output));
    memcpy(output + length, text, count);
    length += count;
    output[length] = '\0';
}

void solar_os_terminal_put_char(solar_os_terminal_t *term, char ch)
{
    (void)term;
    capture(&ch, 1);
    column = ch == '\n' ? 0 : column + 1;
    assert(column < io.cols);
}

void solar_os_terminal_put_utf8_byte(solar_os_terminal_t *term, uint8_t byte)
{
    solar_os_terminal_put_char(term, (char)byte);
}

bool solar_os_port_handle_valid(const solar_os_port_handle_t *port) { (void)port; return true; }
esp_err_t solar_os_port_write(const solar_os_port_handle_t *port,
                             const uint8_t *data, size_t count, size_t *written)
{
    (void)port;
    capture((const char *)data, count);
    *written = count;
    return ESP_OK;
}

static solar_os_shell_io_t *terminal(solar_os_context_t *ctx) { (void)ctx; return &io; }
#define solar_os_shell_diag_unexpected(io_, command, word, usage) ((void)(word), abort())
#define solar_os_shell_diag_unknown(io_, command, field, word, hint, usage) ((void)(hint), abort())
#define solar_os_shell_suggest(word, values, count) ((void)(values), NULL)

esp_err_t solar_os_storage_rescan(void) { return ESP_OK; }
size_t solar_os_storage_mount_count(void) { return 1; }
bool solar_os_storage_get_mount(size_t index, solar_os_storage_mount_info_t *mount)
{
    assert(index == 0);
    strcpy(mount->name, "usb0");
    strcpy(mount->mount_point, mount_path);
    return true;
}
esp_err_t solar_os_storage_get_usage_for_path(const char *path, solar_os_storage_usage_t *usage)
{
    assert(strcmp(path, mount_path) == 0);
    *usage = (solar_os_storage_usage_t){8U << 20, 2U << 20, 6U << 20};
    return ESP_OK;
}
static const char *solar_os_shell_error_text(esp_err_t err) { (void)err; return "test error"; }

void solar_os_memory_get_status(solar_os_memory_status_t *status)
{
    *status = (solar_os_memory_status_t){
        .internal = {512U << 10, 128U << 10, 64U << 10, 32U << 10},
        .external = {8U << 20, 6U << 20, 4U << 20, 3U << 20},
        .dma = {256U << 10, 32U << 10, 16U << 10, 8U << 10},
        .arena = {.total = 6U << 20, .free = 5U << 20},
    };
}
void solar_os_memory_get_pressure_stats(solar_os_memory_pressure_stats_t *stats) { *stats = (solar_os_memory_pressure_stats_t){0}; }
void solar_os_task_get_status(solar_os_task_status_t *status) { *status = (solar_os_task_status_t){0}; }
const char *solar_os_memory_class_name(solar_os_memory_class_t kind) { (void)kind; return "memory-class"; }
const char *solar_os_task_role_name(solar_os_task_role_t role) { (void)role; return "task-role"; }
size_t solar_os_memory_get_owners(solar_os_memory_owner_status_t *owners, size_t capacity)
{
    const solar_os_memory_owner_status_t sample[] = {
        {.owner = "sdk.pinned", .bytes = 8192000, .allocations = 20, .largest = 4096000},
        {.owner = "gfx.framebuffer.backing", .bytes = 51200, .allocations = 2,
         .movable_bytes = 8192, .largest = 32768},
    };
    const size_t count = sizeof(sample) / sizeof(sample[0]);
    assert(capacity >= count);
    memcpy(owners, sample, sizeof(sample));
    return count;
}
#define solar_os_memory_calloc(count, size, class, tag) calloc(count, size)
#define solar_os_memory_free free
#define solar_os_memory_compact() (0U)
#define solar_os_memory_reclaim() (0U)
''' + functions + r'''
int main(void)
{
    char *df[] = {"df"};
    char *mem[] = {"mem", "policy"};
    reset(SOLAR_OS_SHELL_IO_KIND_TERMINAL, 20);
    solar_os_shell_cmd_df(NULL, 1, df);
    assert(strcmp(output, "/removable-storage/\nFree  6.0 MiB\nTotal 8.0 MiB\n") == 0);
    reset(SOLAR_OS_SHELL_IO_KIND_TERMINAL, 50);
    solar_os_shell_cmd_df(NULL, 1, df);
    assert(strcmp(output, "Filesystem  Total    Used     Free     Use% Mount\n"
                          "usb0       8.0 MiB  2.0 MiB  6.0 MiB   25% /remov\n") == 0);
    reset(SOLAR_OS_SHELL_IO_KIND_PORT, 80);
    solar_os_shell_cmd_df(NULL, 1, df);
    assert(strstr(output, "25% /removable-storage/volume\r\n") != NULL);

    for (uint16_t cols = 20; cols < 48; cols++) {
        reset(SOLAR_OS_SHELL_IO_KIND_TERMINAL, cols);
        solar_os_shell_cmd_mem(NULL, 1, mem);
        assert(strcmp(output, "SRAM 128.0 KiB free\nPSRAM 6.0 MiB free\nDMA 32.0 KiB free\n") == 0);
    }
    reset(SOLAR_OS_SHELL_IO_KIND_TERMINAL, 48);
    solar_os_shell_cmd_mem(NULL, 1, mem);
    assert(strstr(output, "Internal: total 512.0 KiB free 128.0 KiB") == output);
    size_t rows = 0;
    for (const char *p = output; *p; p++) rows += *p == '\n';
    assert(rows == 4);

    reset(SOLAR_OS_SHELL_IO_KIND_TERMINAL, 20);
    solar_os_shell_cmd_mem(NULL, 2, mem);
    assert(strstr(output, "Internal: total 512\nPSRAM:") == output);
    assert(strstr(output, "Pressure: passes 0 \nRecovery:") != NULL);
    reset(SOLAR_OS_SHELL_IO_KIND_PORT, 80);
    solar_os_shell_cmd_mem(NULL, 1, mem);
    assert(strstr(output, "Internal: total 512.0 KiB free 128.0 KiB low 64.0 KiB max 32.0 KiB\r\n") == output);

    char *owners[] = {"mem", "owners"};
    reset(SOLAR_OS_SHELL_IO_KIND_TERMINAL, 20);
    solar_os_shell_cmd_mem(NULL, 2, owners);
    assert(strcmp(output, "   BYTES OWNER\n"
                          " 8192000 sdk.pinned\n"
                          "   51200 gfx.frameb\n") == 0);
    reset(SOLAR_OS_SHELL_IO_KIND_TERMINAL, 55);
    solar_os_shell_cmd_mem(NULL, 2, owners);
    assert(strstr(output, "   51200 gfx.framebuffer.backing\n") != NULL);

    reset(SOLAR_OS_SHELL_IO_KIND_TERMINAL, 56);
    solar_os_shell_cmd_mem(NULL, 2, owners);
    assert(strstr(output, "MANAGED OWNER") == output);
    assert(strstr(output, "gfx.framebuffer.backing   51200       2    8192   32768\n") != NULL);
    reset(SOLAR_OS_SHELL_IO_KIND_PORT, 80);
    solar_os_shell_cmd_mem(NULL, 2, owners);
    assert(strstr(output, "MANAGED OWNER            BYTES   OBJECTS MOVABLE  LARGEST\r\n") == output);
    assert(strstr(output, "gfx.framebuffer.backing   51200       2    8192   32768\r\n") != NULL);
}
''',
            "-include", str(ROOT / "tests/host/compat.h"),
            "-D_GNU_SOURCE", "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
            "-I", str(ROOT / "src"), "-I", str(ROOT / "src/services"), "-I", str(ROOT / "src/shell"),
            "-I", str(ROOT / "components/u8g2/src/clib"),
            str(ROOT / "src/shell/solar_os_shell_io.c"),
        )
