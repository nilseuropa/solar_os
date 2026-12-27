from pathlib import Path
import unittest

from test_foreground_presenter import production_functions
from test_shutdown_policy import run_c


ROOT = Path(__file__).resolve().parents[1]


class ShellLsTest(unittest.TestCase):
    def test_columns_use_the_output_devices_cell_widths(self):
        source = (ROOT / "src/shell/solar_os_shell_fs.c").read_text()
        options_start = source.index("typedef struct {\n    bool show_all;")
        options_end = source.index("} shell_ls_options_t;", options_start) + len("} shell_ls_options_t;")
        listing_start = source.index("typedef struct {\n    char *name;\n    size_t cells;")
        listing_end = source.index("} shell_ls_listing_t;", listing_start) + len("} shell_ls_listing_t;")
        functions = production_functions(source, (
            "shell_display_filename", "shell_ls_write_name", "shell_directory_compare_entry",
            "shell_directory_clear", "shell_directory_add",
            "shell_ls_flush", "shell_ls_collect",
        ))
        run_c(r'''
#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include "solar_os_memory.h"
#include "solar_os_native_client_ui_utf8.h"
#include "solar_os_terminal_cells.h"
#include "solar_os_tui_cells.h"

static char output[512];
static size_t length;

solar_os_shell_io_kind_t solar_os_shell_io_kind(const solar_os_shell_io_t *io) { return io->kind; }
solar_os_shell_charset_t solar_os_shell_io_charset(const solar_os_shell_io_t *io)
{ (void)io; return SOLAR_OS_SHELL_CHARSET_UTF8; }
uint16_t solar_os_shell_io_cols(const solar_os_shell_io_t *io) { return io->cols; }
esp_err_t solar_os_shell_io_set_bold(solar_os_shell_io_t *io, bool enabled)
{ io->bold = enabled; return ESP_OK; }
esp_err_t solar_os_shell_io_write_len(solar_os_shell_io_t *io, const char *text, size_t count)
{
    (void)io;
    assert(length + count < sizeof(output));
    memcpy(output + length, text, count);
    length += count;
    output[length] = '\0';
    return ESP_OK;
}
esp_err_t solar_os_shell_io_put_char(solar_os_shell_io_t *io, char ch)
{ return solar_os_shell_io_write_len(io, &ch, 1); }
esp_err_t solar_os_shell_io_newline(solar_os_shell_io_t *io)
{ return solar_os_shell_io_put_char(io, '\n'); }
void *solar_os_memory_alloc(size_t bytes, solar_os_memory_class_t kind, const char *owner)
{ (void)kind; (void)owner; return malloc(bytes); }
void *solar_os_memory_realloc(void *ptr, size_t bytes, solar_os_memory_class_t kind, const char *owner)
{ (void)kind; (void)owner; return realloc(ptr, bytes); }
void solar_os_memory_free(void *ptr) { free(ptr); }

/* LS IMPLEMENTATION */

static void check(solar_os_shell_io_kind_t kind, uint16_t cols, const char *expected)
{
    solar_os_shell_io_t io = {.kind = kind, .cols = cols};
    shell_ls_listing_t listing = {.term = &io};
    length = 0;
    assert(shell_ls_collect(&listing, "f", false));
    assert(shell_ls_collect(&listing, "a界", false));
    assert(shell_ls_collect(&listing, "e", false));
    assert(shell_ls_collect(&listing, "d", true));
    assert(shell_ls_collect(&listing, "bα", false));
    assert(shell_ls_collect(&listing, "cafe\xcc\x81", false));
    shell_ls_flush(&listing);
    assert(strcmp(output, expected) == 0);
    assert(listing.names.entries == NULL && listing.names.count == 0 && !io.bold);
}

int main(void)
{
    check(SOLAR_OS_SHELL_IO_KIND_PORT, 17, "a界   cafe\xcc\x81  e\nbα    d/    f\n");
    check(SOLAR_OS_SHELL_IO_KIND_TERMINAL, 17, "a界    cafe\xcc\x81  e\nbα    d/    f\n");
    check(SOLAR_OS_SHELL_IO_KIND_PORT, 5, "a界\nbα\ncafe\xcc\x81\nd/\ne\nf\n");

    solar_os_shell_io_t io = {.kind = SOLAR_OS_SHELL_IO_KIND_PORT};
    length = 0;
    assert(shell_display_filename("a\t\x1b\xff", &io, true) == 4);
    assert(strcmp(output, "a???") == 0);
    return 0;
}
'''.replace("/* LS IMPLEMENTATION */", source[options_start:options_end] + "\n" +
           source[listing_start:listing_end] + "\n" + functions),
            "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
            "-I", str(ROOT / "src"), "-I", str(ROOT / "src/shell"),
            "-I", str(ROOT / "src/services"),
            str(ROOT / "src/services/solar_os_tui_widgets.c"))
