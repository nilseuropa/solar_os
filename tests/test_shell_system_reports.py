from pathlib import Path
import unittest

from test_foreground_presenter import production_functions
from test_shutdown_policy import run_c

ROOT = Path(__file__).resolve().parents[1]


class ShellSystemReportsTest(unittest.TestCase):
    def test_display_wraps_report_fields_and_port_receives_the_table(self):
        source = (ROOT / "src/shell/solar_os_shell_system.c").read_text()
        functions = production_functions(source, ("report_is_narrow", "report_printf"))
        run_c(r'''
#include <assert.h>
#include <stdbool.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

enum { SOLAR_OS_SHELL_IO_KIND_TERMINAL, SOLAR_OS_SHELL_IO_KIND_PORT };
typedef struct { size_t cols; int kind; } solar_os_shell_io_t;
static char output[256];
static size_t length;

static size_t solar_os_shell_io_cols(const solar_os_shell_io_t *io) { return io->cols; }
static int solar_os_shell_io_kind(const solar_os_shell_io_t *io) { return io->kind; }
static void solar_os_shell_io_write_len(solar_os_shell_io_t *io, const char *text, size_t count)
{
    (void)io;
    assert(length + count < sizeof(output));
    memcpy(output + length, text, count);
    length += count;
    output[length] = '\0';
}
static void solar_os_shell_io_newline(solar_os_shell_io_t *io)
{
    solar_os_shell_io_write_len(io, "\n", 1);
}
static void solar_os_shell_io_table_vprintf(solar_os_shell_io_t *io, const char *format, va_list args)
{
    assert(io->kind == SOLAR_OS_SHELL_IO_KIND_PORT);
    vsnprintf(output, sizeof(output), format, args);
}
''' + functions + r'''
int main(void)
{
    solar_os_shell_io_t io = {.cols = 22, .kind = SOLAR_OS_SHELL_IO_KIND_TERMINAL};
    assert(report_is_narrow(&io, 32));
    report_printf(&io, "PSRAM free: %u -> %u bytes\n", 12345U, 67890U);
    assert(!strcmp(output, "PSRAM free: 12345 ->\n67890 bytes\n"));

    io.cols = 4;
    length = 0;
    report_printf(&io, "ééééé\n");
    assert(!strcmp(output, "éééé\né\n"));

    io.kind = SOLAR_OS_SHELL_IO_KIND_PORT;
    assert(!report_is_narrow(&io, 32));
    report_printf(&io, "PSRAM free: %u -> %u bytes\n", 12345U, 67890U);
    assert(!strcmp(output, "PSRAM free: 12345 -> 67890 bytes\n"));
}
''')
