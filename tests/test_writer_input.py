from pathlib import Path
import subprocess
import tempfile
import unittest

from test_foreground_presenter import production_functions
from host_cc import host_sanitizer_flags, host_section_gc_flags

ROOT = Path(__file__).resolve().parents[1]


class WriterInputTest(unittest.TestCase):
    def test_title_and_dialog_clipping_preserve_utf8(self):
        writer = (ROOT / "src/apps/solar_os_writer.c").read_text()
        metrics = (ROOT / "tests/host/gfx_text_metrics_fixture.h").read_text()
        widgets = (ROOT / "src/services/solar_os_gfx_widgets.c").read_text()
        source = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "solar_os_native_client_ui_utf8.h"

typedef int solar_os_gfx_t;
#define solar_os_gfx_width(g) (*(g))
#define solar_os_gfx_height(g) 240
#define solar_os_gfx_set_color(...) ((void)0)
#define solar_os_gfx_set_font(...) ((void)0)
#define solar_os_gfx_fill_rect(...) ((void)0)
#define solar_os_gfx_rect(...) ((void)0)
#define solar_os_gfx_clear(...) ((void)0)
#define solar_os_gfx_text_width(g, s) ((void)(g), solar_os_ui_utf8_width(s) * 7U)
#define strlcat(dst, src, size) strncat(dst, src, (size) - strlen(dst) - 1U)
#define WRITER_DIALOG_INPUT_MAX 160
static char drawn[3][192];
static size_t count;
static void solar_os_gfx_text(solar_os_gfx_t *gfx, int x, int y, const char *text)
{
    (void)gfx;
    (void)x;
    (void)y;
    assert(count < 3 && strlen(text) < sizeof(drawn[0]));
    strcpy(drawn[count++], text);
}
'''
        source += writer[writer.index("typedef enum {"):writer.index("typedef struct {")]
        source += r'''
static struct {
    writer_dialog_t dialog;
    bool dirty;
    int zoom;
    char display_name[160], message[96], dialog_input[WRITER_DIALOG_INPUT_MAX];
} writer;
'''
        source += production_functions(metrics, ("solar_os_gfx_text_advance", "solar_os_gfx_text_fit",
                                                 "solar_os_gfx_text_tail", "solar_os_gfx_text_span"))
        source += production_functions(widgets, ("solar_os_gfx_label",))
        source += writer[writer.index("static void writer_draw_header("):writer.index("static void writer_render(")]
        source += r'''
int main(void)
{
    solar_os_gfx_t width = 320;
    writer.zoom = 1;
    /* Forty bytes plus the cursor fit comfortably in a 320 pixel dialog. */
    strcpy(writer.dialog_input, "żżżżżżżżżżżżżżżżżżżż");
    const writer_dialog_t dialogs[] = {WRITER_DIALOG_FIND, WRITER_DIALOG_REPLACE_FIND,
                                       WRITER_DIALOG_REPLACE_WITH, WRITER_DIALOG_SAVE_AS};
    for (size_t i = 0; i < sizeof(dialogs) / sizeof(dialogs[0]); ++i) {
        writer.dialog = dialogs[i];
        count = 0;
        writer_draw_dialog(&width);
        assert(count == 2 && strcmp(drawn[1], "żżżżżżżżżżżżżżżżżżżż_") == 0);
    }

    width = 138;
    count = 0;
    strcpy(writer.display_name, "ŁódźŁódźŁódź.md");
    writer_draw_header(&width);
    assert(count == 1 && strcmp(drawn[0], "writer z1 ŁódźŁódź") == 0);
    width = 128;
    count = 0;
    strcpy(writer.dialog_input, "prefix-Łódź€𐍈XYZabc");
    writer_draw_dialog(&width);
    assert(count == 2 && strcmp(drawn[1], "Łódź€𐍈XYZabc_") == 0);
    width = 64;
    count = 0;
    writer_draw_dialog(&width);
    assert(count == 3 && strcmp(drawn[1], "€𐍈XYZabc_") == 0);
    return 0;
}
'''
        self.run_c(source)

    def test_layout_characters_are_inserted_as_utf8(self):
        source = r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "esp_err.h"
#include "solar_os_key_codes.h"

static char inserted[16];
static size_t inserted_len;

static esp_err_t writer_insert(const char *text, size_t text_len)
{
    assert(inserted_len + text_len <= sizeof(inserted));
    memcpy(&inserted[inserted_len], text, text_len);
    inserted_len += text_len;
    return ESP_OK;
}
'''
        source += production_functions((ROOT / "src/apps/solar_os_writer.c").read_text(),
                                        ("writer_insert_key",))
        source += r'''
static void expect(uint8_t key, const char *bytes, size_t len)
{
    inserted_len = 0;
    writer_insert_key(key);
    assert(inserted_len == len);
    assert(memcmp(inserted, bytes, len) == 0);
}

int main(void)
{
    expect('a', "a", 1);
    expect('~', "~", 1);
    expect(0xe4, "\xc3\xa4", 2);
    expect(0xc4, "\xc3\x84", 2);
    expect(0xdf, "\xc3\x9f", 2);
    expect(0xfc, "\xc3\xbc", 2);
    expect(0x7f, "", 0);
    expect(SOLAR_OS_KEY_F2, "", 0);
    expect(SOLAR_OS_KEY_ALT_PREFIX, "", 0);
    expect(SOLAR_OS_KEY_CTRL_DOWN, "", 0);
    expect(SOLAR_OS_KEY_CTRL_SHIFT_UP, "", 0);
    expect(SOLAR_OS_KEY_AUDIO_MUTE_TOGGLE, "", 0);
    return 0;
}
'''
        self.run_c(source)

    @staticmethod
    def run_c(source):
        with tempfile.TemporaryDirectory() as tmp:
            Path(tmp, "writer_input_test.c").write_text(source)
            binary = Path(tmp, "writer-input")
            subprocess.run([
                "cc", *host_sanitizer_flags(), "-std=c11", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
                "-I", str(ROOT / "tests/host"), "-I", str(ROOT / "include"),
                str(Path(tmp, "writer_input_test.c")),
                "-o", str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    unittest.main()
