from pathlib import Path
import subprocess
import tempfile
import unittest

from tests.test_foreground_presenter import production_functions

ROOT = Path(__file__).resolve().parents[1]
PANEL = ROOT / "src/vendor/e0470a10/panel"
PMIC = ROOT / "src/vendor/e0470a10/pmic"


class E0470A10Test(unittest.TestCase):
    def test_scan_recovery_requires_safe_shutdown(self):
        source = (ROOT / "src/drivers/epd_e0470a10.cpp").read_text()
        functions = production_functions(source, ("epd_e0470a10_shutdown", "refresh_once",
                                                  "epd_e0470a10_refresh"))
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "test.cpp"
            path.write_text(r'''
#include <cassert>
#include "epd_e0470a10.h"
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
struct E0470A10AfCfPanel {
    enum class RefreshMode { Du, Gc16, Gl16 };
    struct FrameView { const uint8_t *data; size_t size, stride; };
    int init_calls = 0, power_calls = 0, clear_calls = 0, scan_calls = 0, shutdown_calls = 0;
    int scan_failures = 0, clear_failures = 0;
    esp_err_t power_error = ESP_OK, shutdown_error = ESP_OK;
    esp_err_t init(int) { ++init_calls; return ESP_OK; }
    esp_err_t power_on(int) { ++power_calls; return power_error; }
    esp_err_t clear_to_white() {
        ++clear_calls;
        if (clear_failures) { --clear_failures; return ESP_ERR_TIMEOUT; }
        return ESP_OK;
    }
    esp_err_t refresh(FrameView, RefreshMode, int) {
        ++scan_calls;
        if (scan_failures) { --scan_failures; return ESP_ERR_NOT_FINISHED; }
        return ESP_OK;
    }
    esp_err_t power_off() { return ESP_OK; }
    esp_err_t shutdown() { ++shutdown_calls; return shutdown_error; }
};
struct epd_e0470a10 {
    E0470A10AfCfPanel panel;
    int config = 0, vcom_mv = -1200;
    bool initialized = false, known_image = false, shutdown_pending = false;
};
''' + functions + r'''
int main() {
    uint8_t frame = 0;
    epd_e0470a10 device;
    device.panel.scan_failures = 1;
    assert(epd_e0470a10_refresh(&device, &frame, EPD_E0470A10_DU, 25) == ESP_OK);
    assert(device.panel.scan_calls == 2 && device.panel.shutdown_calls == 1);
    assert(device.panel.clear_calls == 2 && device.known_image);

    device = {};
    device.panel.clear_failures = 1;
    assert(epd_e0470a10_refresh(&device, &frame, EPD_E0470A10_DU, 25) == ESP_OK);
    assert(device.panel.clear_calls == 2 && device.panel.scan_calls == 1);

    device = {};
    device.panel.power_error = ESP_ERR_TIMEOUT;
    assert(epd_e0470a10_refresh(&device, &frame, EPD_E0470A10_DU, 25) == ESP_ERR_TIMEOUT);
    assert(device.panel.power_calls == 1 && device.panel.scan_calls == 0);

    device = {};
    device.panel.scan_failures = 1;
    device.panel.shutdown_error = ESP_FAIL;
    assert(epd_e0470a10_refresh(&device, &frame, EPD_E0470A10_DU, 25) == ESP_ERR_NOT_FINISHED);
    assert(device.panel.scan_calls == 1 && device.shutdown_pending);

    device = {};
    device.panel.scan_failures = 2;
    assert(epd_e0470a10_refresh(&device, &frame, EPD_E0470A10_DU, 25) == ESP_ERR_NOT_FINISHED);
    assert(device.panel.scan_calls == 2 && device.panel.shutdown_calls == 2 && !device.known_image);
}
''')
            binary = Path(directory) / "test"
            subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                            "-I", str(ROOT / "tests/host"), "-I", str(ROOT / "src/drivers"),
                            str(path), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)

    def test_padded_canvas_to_panel_frame(self):
        source = (ROOT / "src/services/solar_os_e0470a10.c").read_text()
        functions = production_functions(source, ("pack_canvas", "gray565", "frame_gray",
                                                  "quantize", "set_pixel"))
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "test.c"
            path.write_text(r'''
#include <assert.h>
#include <string.h>
#include "epd_e0470a10.h"
#include "solar_os_display_types_v1.h"
#define WIDTH EPD_E0470A10_WIDTH
#define HEIGHT EPD_E0470A10_HEIGHT
#define CANVAS_STRIDE ((WIDTH + 7U) & ~7U)
#define CANVAS_BYTES ((size_t)CANVAS_STRIDE * (HEIGHT / 8U))
#define U8G2_R1 1
#define U8G2_R2 2
#define U8G2_R3 3
typedef struct {
    uint8_t *canvas, *frame;
    epd_e0470a10_mode_t mode;
    struct { int cb; } u8g2;
} device_t;
static uint8_t canvas[CANVAS_BYTES], frame[EPD_E0470A10_FRAME_BYTES];
''' + functions + r'''
int main(void)
{
    device_t d = {.canvas = canvas, .frame = frame, .mode = EPD_E0470A10_GC16};
    memset(canvas, 0xff, sizeof(canvas));
    memset(frame, 0xff, sizeof(frame));
    set_pixel(&d, WIDTH - 1, HEIGHT - 1, 0);
    assert(canvas[CANVAS_BYTES - (CANVAS_STRIDE - WIDTH) - 1] == 0x7f);
    assert(frame[sizeof(frame) - 1] == 0xf0);
    memset(canvas + WIDTH, 0, CANVAS_STRIDE - WIDTH);
    pack_canvas(&d);
    assert(frame[EPD_E0470A10_STRIDE] == 0xff);
    assert(frame[sizeof(frame) - 1] == 0xf0);
    d.u8g2.cb = U8G2_R1;
    set_pixel(&d, 0, WIDTH - 1, 4);
    assert(frame[0] == 0x4f && canvas[0] == 0xfe);
    d.mode = EPD_E0470A10_DU;
    set_pixel(&d, 0, WIDTH - 1, 7);
    assert(frame[0] == 0x0f);
    set_pixel(&d, 0, WIDTH - 1, 8);
    assert(frame[0] == 0xff && canvas[0] == 0xff);
    assert(gray565(0) == 0 && gray565(0xffff) == 15);
    uint8_t pixels[] = {1};
    solar_os_display_raster_t raster = {.data = pixels, .source_stride = 1,
        .format = SOLAR_OS_DISPLAY_FORMAT_MONO1};
    assert(frame_gray(&raster, NULL, 0, 0) == 0);
    raster.palette_inverted = true;
    assert(frame_gray(&raster, NULL, 0, 0) == 15);
}
''')
            binary = Path(directory) / "test"
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                            "-I", str(ROOT / "tests/host"), "-I", str(ROOT / "src/drivers"),
                            "-I", str(ROOT / "include"), str(path), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)

    def test_calibrated_vcom_and_waveform_tables(self):
        with tempfile.TemporaryDirectory() as directory:
            directory = Path(directory)
            path = directory / "test.cpp"
            path.write_text(r'''
#include <cassert>
#include <cstdint>
#include "sy7696b.hpp"
#include "epdw.hpp"
struct Bus { uint8_t registers[9]{}; bool fail_high = false; bool ignore_low = false; };
static esp_err_t read(void *context, uint8_t reg, uint8_t *out)
{
    *out = static_cast<Bus *>(context)->registers[reg];
    return ESP_OK;
}
static esp_err_t write(void *context, uint8_t reg, uint8_t value)
{
    auto &bus = *static_cast<Bus *>(context);
    if (reg == 2 && bus.fail_high) return ESP_FAIL;
    if (reg == 1 && bus.ignore_low) return ESP_OK;
    bus.registers[reg] = value;
    return ESP_OK;
}
int main()
{
    Bus bus;
    Sy7696b pmic;
    bus.registers[2] = 0xff;
    assert(pmic.attach(&bus, read, write) == ESP_OK);
    assert(pmic.set_vcom_mv(-1200) == ESP_OK);
    assert(bus.registers[1] == 120 && bus.registers[2] == 0x7f);
    bus.fail_high = true;
    assert(pmic.set_vcom_mv(-1200) == ESP_FAIL);
    assert(pmic.set_rails_enabled(true) == ESP_ERR_INVALID_STATE);
    bus.fail_high = false;
    bus.ignore_low = true;
    assert(pmic.set_vcom_mv(-1210) == ESP_ERR_INVALID_RESPONSE);
    assert(pmic.set_rails_enabled(true) == ESP_ERR_INVALID_STATE);
    bus.ignore_low = false;
    assert(pmic.set_vcom_mv(-1200) == ESP_OK);
    assert(pmic.set_rails_enabled(true) == ESP_OK);
    assert(pmic.set_vcom_mv(-1200) == ESP_ERR_INVALID_STATE);
    using A10Waveforms::Mode;
    for (Mode mode : {Mode::Du, Mode::Gc16, Mode::Gl16}) {
        for (int temp = -10; temp <= 60; ++temp) {
            auto table = A10Waveforms::select(mode, temp);
            assert(table && table->phase_count > 0 && table->mode == mode);
        }
    }
}
''')
            # Embed the actual firmware waveform data, using the same linker symbols.
            assembly = directory / "waveform.S"
            assembly.write_text(f'.section .rodata\n.global _binary_E0470_epdw_bin_start\n'
                                f'_binary_E0470_epdw_bin_start:\n.incbin "{PANEL / "E0470_epdw.bin"}"\n'
                                '.global _binary_E0470_epdw_bin_end\n_binary_E0470_epdw_bin_end:\n'
                                '.section .note.GNU-stack,"",@progbits\n')
            binary = directory / "test"
            subprocess.run(["c++", "-std=c++20", "-pthread", "-I", str(ROOT / "tests/host"),
                            "-I", str(PANEL), "-I", str(PMIC), str(path), str(assembly),
                            str(PANEL / "epdw.cpp"), str(PMIC / "sy7696b.cpp"),
                            "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)
