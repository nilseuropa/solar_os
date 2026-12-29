from pathlib import Path
import subprocess
import tempfile
import unittest

from tests.test_foreground_presenter import production_functions
from host_cc import host_sanitizer_flags, host_section_gc_flags

ROOT = Path(__file__).resolve().parents[1]


class Ili9488Test(unittest.TestCase):
    def test_production_rgb666_bands_partial_updates_and_display_context(self):
        source = (ROOT / 'src/drivers/tft_ili9341.c').read_text()
        definitions = source[source.index('#define ILI9488_COMPARE_LINES'):
                             source.index('static const char *TAG')]
        presenters = source[source.index('static void ili9341_invalidate_shadow'):
                            source.index('static esp_err_t solar_os_gc9a01_init_registers')]
        functions = production_functions(source, (
            'ili9341_transport_ready', 'ili9341_begin_pixel_write',
            'ili9488_expand_rgb565', 'ili9341_wire_row_bytes', 'ili9341_fill_line',
            'ili9341_from_u8x8',
        ))
        fixture = (ROOT / 'tests/host/ili9488_test.inc').read_text()
        code = fixture.replace('/* FUNCTIONS */', definitions + functions + '\n' + presenters)
        with tempfile.TemporaryDirectory() as temp:
            path, binary = Path(temp, 'ili9488.c'), Path(temp, 'ili9488')
            path.write_text(code)
            Path(temp, 'esp_lcd_io_i80.h').write_text(
                'typedef void *esp_lcd_i80_bus_handle_t;\n'
                'typedef void *esp_lcd_panel_io_handle_t;\n'
            )
            subprocess.run([
                'cc', *host_sanitizer_flags(), '-std=c11', '-Wall', '-Wextra', '-Werror', '-O1', '-g',
                '-DSOLAR_OS_PACKAGE_DRIVER_DISPLAY_ST7789_I80=1', '-I' + temp,
                '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                '-I' + str(ROOT / 'tests/host/epd_stubs'),
                '-I' + str(ROOT / 'tests/host'), '-I' + str(ROOT / 'src/drivers'),
                '-I' + str(ROOT / 'include'), '-I' + str(ROOT / 'src'),
                '-I' + str(ROOT / 'src/services'),
                '-I' + str(ROOT / 'components/u8g2/src/clib'),
                str(path), '-o', str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True)


if __name__ == '__main__':
    unittest.main()
