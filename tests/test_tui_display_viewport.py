from pathlib import Path
import subprocess
import tempfile
import unittest

from test_foreground_presenter import production_functions
from host_cc import host_sanitizer_flags, host_section_gc_flags


ROOT = Path(__file__).resolve().parents[1]


class TuiDisplayViewportTest(unittest.TestCase):
    def test_panning_focus_and_return_to_full_grid(self):
        source = (ROOT / "src/services/solar_os_tui.c").read_text()
        functions = production_functions(source, (
            "tui_rows", "tui_cols", "solar_os_tui_has_viewport", "tui_mark_shadow_invalid",
            "tui_reveal", "tui_follow_view_focus", "tui_pan_axis", "solar_os_tui_pan", "tui_refresh_diff",
        ))
        fixture = r'''
#include <assert.h>
#include <string.h>
#include "solar_os_tui.h"
#include "solar_os_tui_cells.h"

#define TUI_SHADOW_INVALID UINT32_MAX
static uint32_t panel[9][32];
static size_t row, col;
static size_t physical_rows = 4, physical_cols = 22;
static bool cursor_visible;
static uint32_t generation = 1;
static bool tui_valid(const solar_os_tui_t *tui) { return tui && tui->io; }
static bool tui_diff_active(const solar_os_tui_t *tui) { return tui->diff_ready; }
static esp_err_t tui_prepare_diff_buffers(solar_os_tui_t *tui) { (void)tui; return ESP_OK; }
uint16_t solar_os_shell_io_rows(const solar_os_shell_io_t *io) { (void)io; return physical_rows; }
uint16_t solar_os_shell_io_cols(const solar_os_shell_io_t *io) { (void)io; return physical_cols; }
uint32_t solar_os_shell_io_screen_generation(const solar_os_shell_io_t *io) { (void)io; return generation; }
bool solar_os_shell_io_cursor_visible(const solar_os_shell_io_t *io) { (void)io; return cursor_visible; }
esp_err_t solar_os_shell_io_set_cursor_visible(solar_os_shell_io_t *io, bool value)
{ (void)io; cursor_visible = value; return ESP_OK; }
esp_err_t solar_os_shell_io_set_cursor(solar_os_shell_io_t *io, size_t r, size_t c)
{
    (void)io;
    assert(r < physical_rows && c < physical_cols);
    row = r;
    col = c;
    return ESP_OK;
}
esp_err_t solar_os_shell_io_flush(solar_os_shell_io_t *io) { (void)io; return ESP_OK; }
static esp_err_t tui_emit_attr(solar_os_tui_t *tui, uint8_t attr) { (void)tui; (void)attr; return ESP_OK; }
static esp_err_t tui_emit_codepoint(solar_os_tui_t *tui, uint32_t cp)
{
    (void)tui;
    assert(row < physical_rows && col < physical_cols);
    panel[row][col++] = cp;
    return ESP_OK;
}
static esp_err_t tui_emit_cell(solar_os_tui_t *tui, size_t index, size_t remaining, size_t *span)
{
    (void)remaining;
    *span = 1;
    return tui_emit_codepoint(tui, tui->front_codepoints[index]);
}
''' + functions + r'''
void solar_os_tui_refresh(solar_os_tui_t *tui) { assert(tui_refresh_diff(tui) == ESP_OK); }

int main(void)
{
    solar_os_shell_io_t io = {0};
    uint32_t front[9 * 32], back[9 * 32];
    uint8_t attrs[9 * 32] = {0}, previous_attrs[9 * 32];
    for (size_t i = 0; i < 9 * 32; ++i) front[i] = 'a' + i / 32;
    solar_os_tui_t tui = {
        .io = &io, .minimum_rows = 9, .minimum_cols = 32, .diff_ready = true,
        .diff_rows = 9, .diff_cols = 32, .front_codepoints = front,
        .back_codepoints = back, .front_attrs = attrs, .back_attrs = previous_attrs,
    };
    front[7 * 32 + 25] = 'F';
    front[8 * 32 + 31] = 'Z';
    assert(solar_os_tui_has_viewport(&tui));
    solar_os_tui_refresh(&tui);
    assert(panel[0][0] == 'a' && panel[2][0] == 'c' && panel[3][0] == 'A');

    attrs[7 * 32 + 25] = SOLAR_OS_TUI_ATTR_INVERSE;
    solar_os_tui_refresh(&tui);
    assert(tui.view_row == 5 && tui.view_col == 4 && panel[2][21] == 'F');
    tui.view_navigation = true;
    solar_os_tui_pan(&tui, 1, 1);
    assert(tui.view_row == 6 && tui.view_col == 10);
    assert(panel[2][21] == 'Z' && panel[3][0] == 'A' && panel[3][1] == 'r');
    solar_os_tui_pan(&tui, 1, 1);
    assert(tui.view_row == 6 && tui.view_col == 10);
    memset(panel, 0, sizeof(panel));
    ++generation;
    solar_os_tui_refresh(&tui);
    assert(panel[2][21] == 'Z' && panel[3][1] == 'r');

    tui.view_navigation = false;
    tui.cursor_visible = true;
    tui.cursor_row = 4;
    tui.cursor_col = 2;
    solar_os_tui_refresh(&tui);
    assert(tui.view_row == 4 && tui.view_col == 2 && cursor_visible);
    assert(row == 0 && col == 0);
    physical_rows = 9;
    physical_cols = 32;
    assert(!solar_os_tui_has_viewport(&tui));
    solar_os_tui_refresh(&tui);
    assert(panel[8][31] == 'Z' && panel[3][0] == 'd' && row == 4 && col == 2);
}
'''
        with tempfile.TemporaryDirectory() as name:
            path = Path(name)
            source_path = path / "viewport.c"
            source_path.write_text(fixture)
            binary = path / "viewport"
            subprocess.run([
                "cc", *host_sanitizer_flags(), "-std=c11", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=address,undefined", "-fno-omit-frame-pointer", *host_sanitizer_flags(),
                "-I" + str(ROOT / "tests/host"), "-I" + str(ROOT / "src"),
                "-I" + str(ROOT / "src/services"), "-I" + str(ROOT / "src/shell"),
                "-idirafter", str(ROOT / "include"), str(source_path), "-o", str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True)
