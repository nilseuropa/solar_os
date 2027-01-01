"""T-Deck Max board contracts: e-ink, 4x10 TCA8418 keyboard and XL9555 rails."""
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from solaros_board_manifest import (
    generate_header,
    load_board_manifest,
    load_driver_catalog,
    required_packages,
    validate_board,
)
from solaros_keymap import load_profile


class TdeckMaxBoardTest(unittest.TestCase):
    def setUp(self):
        self.drivers = load_driver_catalog(ROOT / "boards/expansion_drivers.toml")
        self.board = load_board_manifest(
            ROOT / "boards/manifests/t_deck_max.toml", ROOT / "boards/manifests")

    def test_manifest_validates_with_the_expected_devices(self):
        validate_board(self.board, self.drivers)
        devices = {device["name"]: device for device in self.board["devices"]}
        self.assertEqual(devices["display0"]["driver"], "uc8253")
        self.assertEqual(devices["keyboard0"]["driver"], "t-deck-max-keyboard")
        self.assertEqual(devices["touch0"]["driver"], "cst328")
        self.assertEqual(devices["imu0"]["driver"], "bhi260ap")
        self.assertEqual(devices["gpiox0"]["driver"], "xl9555")
        self.assertEqual(devices["battery0"]["driver"], "bq27220")
        self.assertEqual(devices["radio0"]["driver"], "sx1262")
        self.assertEqual(devices["gnss0"]["driver"], "ublox-mia-m10q")
        self.assertEqual(devices["storage0"]["driver"], "sdspi")
        self.assertEqual(devices["charger0"]["driver"], "sy6970")
        self.assertEqual(devices["modem0"]["driver"], "a7682e")
        self.assertEqual(devices["modem0"]["bindings"],
                         {"uart": "modem-uart", "power": "gpiox0:0",
                          "pwrkey": "gpiox0:8"})
        self.assertEqual(devices["charger0"]["bindings"],
                         {"i2c": "i2c0", "addr": 0x6a,
                          "charge_current": 704, "charge_voltage": 4208})
        self.assertEqual(self.board["defines"]["SOLAR_OS_BOARD_POWEROFF_PROVIDER"],
                         '"charger0"')
        self.assertIn("display_uc8253", self.board["build"]
                      ["drivers"])
        self.assertIn("pointer_cst328", self.board["build"]["drivers"])
        packages = required_packages(self.board, self.drivers)
        for package in ("expansion_uc8253", "expansion_tdeck_max_keyboard", "xl9555",
                        "bq27220", "sx1262", "ublox_mia_m10q",
                        "expansion_sdspi",
                        "driver_cst328", "bhi260ap", "sy6970", "sim7670"):
            self.assertIn(package, packages)

    def test_frontlight_and_keyboard_use_separate_controls(self):
        devices = {device["name"]: device for device in self.board["devices"]}
        self.assertEqual(devices["display0"]["bindings"]["frontlight"], 41)
        self.assertEqual(devices["keyboard0"]["bindings"]["backlight"], 42)
        self.assertNotIn("backlight0", devices)
        self.assertIn("display_brightness", self.board["build"]["capabilities"])
        header = generate_header(self.board, self.drivers)
        self.assertIn('.kind = SOLAR_OS_EXPANSION_BINDING_PWM, .role = "frontlight", .value = 41', header)

    def test_frontlight_preserves_brightness_across_suspend(self):
        from tests.test_shutdown_policy import function, run_c
        driver = "src/drivers/epd_uc8253.c"
        service = "src/services/solar_os_uc8253.c"
        source = r'''
#include <assert.h>
#include "esp_log.h"
#include "epd_stubs/freertos/task.h"
#include "drivers/epd_uc8253.h"
#include "board/solar_os_board_display.h"
#define UC8253_FRONTLIGHT_OWNER "uc8253"
static int level, fail_at = -1;
static esp_err_t sleep_error;
static esp_err_t pwm_port_write_percent(int pin, const char *owner, uint8_t percent)
{
    assert(pin == 41 && !strcmp(owner, "uc8253"));
    if (percent == fail_at) return ESP_FAIL;
    level = percent;
    return ESP_OK;
}
static esp_err_t sleep_panel(epd_uc8253_t *d)
{
    assert(level == 0);
    d->suspended = true;
    return sleep_error;
}
'''
        for name in ("epd_uc8253_set_brightness", "epd_uc8253_set_power_save"):
            source += function(driver, name) + "\n"
        for name in ("brightness_supported", "get_brightness", "set_brightness", "display_set_power_save"):
            source += function(service, name) + "\n"
        source += r'''
int main(void)
{
    uint8_t percent = 0;
    epd_uc8253_t d = {.spi = (void *)1, .buffer = &percent, .frontlight_pin = -1};
    d.lock = xSemaphoreCreateMutexStatic(&d.lock_storage);
    solar_os_board_display_t display = {.driver = &d};
    assert(!brightness_supported(&display));
    assert(set_brightness(&display, 20) == ESP_ERR_NOT_SUPPORTED);
    d.frontlight_pin = 41;
    assert(brightness_supported(&display));
    assert(set_brightness(&display, 20) == ESP_OK && level == 20);
    fail_at = 30;
    assert(set_brightness(&display, 30) == ESP_FAIL && level == 20);
    assert(get_brightness(&display, &percent) == ESP_OK && percent == 20);
    fail_at = 0;
    assert(display_set_power_save(&display, true) == ESP_FAIL && level == 20 && !d.suspended);
    fail_at = -1;
    sleep_error = ESP_FAIL;
    assert(display_set_power_save(&display, true) == ESP_FAIL && level == 20 && !d.suspended);
    sleep_error = ESP_OK;
    assert(display_set_power_save(&display, true) == ESP_OK && level == 0);
    assert(set_brightness(&display, 101) == ESP_ERR_INVALID_ARG);
    assert(set_brightness(&display, 30) == ESP_OK && level == 0);
    assert(display_set_power_save(&display, false) == ESP_OK && level == 30);
    assert(display_set_power_save(&display, true) == ESP_OK && level == 0);
    fail_at = 30;
    assert(display_set_power_save(&display, false) == ESP_OK && !d.suspended && level == 0);
    assert(get_brightness(&display, &percent) == ESP_OK && percent == 30);
    fail_at = -1;
    assert(set_brightness(&display, 30) == ESP_OK && level == 30);
    assert(set_brightness(&display, 0) == ESP_OK && level == 0);
    return 0;
}
'''
        run_c(source, "-I", str(ROOT / "tests/host/epd_stubs"), "-I", str(ROOT / "src"),
              "-I", str(ROOT / "src/services"), "-I", str(ROOT / "components/u8g2/src/clib"))

    def test_display_geometry_is_portrait_native(self):
        defines = self.board["defines"]
        self.assertEqual(defines["SOLAR_OS_BOARD_DISPLAY_CONTROLLER"], '"UC8253"')
        self.assertEqual(defines["SOLAR_OS_BOARD_DISPLAY_NATIVE_WIDTH"], "240")
        self.assertEqual(defines["SOLAR_OS_BOARD_DISPLAY_NATIVE_HEIGHT"], "320")
        # The glass is mounted portrait: no rotation between the canvas and
        # the controller RAM (verified on hardware).
        self.assertEqual(defines["SOLAR_OS_BOARD_DISPLAY_WIDTH"], "240")
        self.assertEqual(defines["SOLAR_OS_BOARD_DISPLAY_HEIGHT"], "320")
        self.assertEqual(defines["SOLAR_OS_BOARD_DISPLAY_U8G2_ROTATION"], "U8G2_R0")
        self.assertEqual(defines["SOLAR_OS_BOARD_DISPLAY_SPI_CLOCK_HZ"], "10000000")
        self.assertEqual(int(defines["SOLAR_OS_BOARD_DISPLAY_WIDTH"]) *
                         int(defines["SOLAR_OS_BOARD_DISPLAY_HEIGHT"]),
                         int(defines["SOLAR_OS_BOARD_DISPLAY_NATIVE_WIDTH"]) *
                         int(defines["SOLAR_OS_BOARD_DISPLAY_NATIVE_HEIGHT"]))

    def test_shared_spi_bus_carries_display_storage_and_radio(self):
        buses = {bus["name"]: bus for bus in self.board["buses"]}
        spi = buses["spi0"]
        self.assertEqual((spi["sclk"], spi["mosi"], spi["miso"]), (36, 33, 47))
        self.assertEqual(sorted(spi["cs"]), [3, 34, 48])
        header = generate_header(self.board, self.drivers)
        self.assertIn('.driver = "uc8253", .name = "display0"', header)
        self.assertIn('.role = "busy", .value = 37', header)

    def test_keyboard_sits_on_the_shared_i2c_bus(self):
        header = generate_header(self.board, self.drivers)
        self.assertIn('.driver = "t-deck-max-keyboard", .name = "keyboard0"', header)
        self.assertIn('.role = "irq", .value = 15', header)
        self.assertIn('.role = "backlight", .value = 42', header)

    def test_modem_owns_uart2_and_dedicated_power_lines(self):
        buses = {bus["name"]: bus for bus in self.board["buses"]}
        modem = buses["modem-uart"]
        self.assertEqual((modem["port"], modem["tx"], modem["rx"], modem["baud_rate"]),
                         ("UART_NUM_2", 10, 11, "115200"))
        self.assertEqual(modem["sharing"], "exclusive")
        self.assertNotIn("UART_NUM_2", self.board.get("runtime", {}).get("uart_ports", []))

    def test_xl9555_preloads_power_and_reset_lines(self):
        devices = {device["name"]: device for device in self.board["devices"]}
        bindings = devices["gpiox0"]["bindings"]
        output, direction = bindings["output"], bindings["direction"]
        # Output latches (1 = high): LORA_EN (1), LORA_SEL (4, internal
        # antenna), the IMU rail (3), TOUCH_RST (7) and KEY_RST (9, the
        # vendor's line map). 4G power, GPS, motor, amplifier, PWRKEY and
        # AUDIO_SEL start low.
        self.assertEqual(output, 0x29A)
        self.assertEqual(output | 0xE000, 0xE29A)
        # Direction (1 = input): only the three reserved lines stay inputs.
        self.assertEqual(direction, 0xE000)
        # Lines consumed by drivers use the controller:line form.
        self.assertEqual(devices["haptic0"]["bindings"]["power"], "gpiox0:5")
        self.assertEqual(devices["gnss0"]["bindings"]["power"], "gpiox0:2")
        self.assertEqual(devices["audio0"]["bindings"]["pa_line"], "gpiox0:6")

    def test_touch_uses_the_expander_reset_and_matches_the_panel_mount(self):
        devices = {device["name"]: device for device in self.board["devices"]}
        bindings = devices["touch0"]["bindings"]
        self.assertEqual(bindings["reset"], "gpiox0:7")
        self.assertEqual(bindings["irq"], 12)
        self.assertEqual(bindings["rotation"], 0)
        defines = self.board["defines"]
        self.assertEqual(defines["SOLAR_OS_BOARD_DISPLAY_U8G2_ROTATION"], "U8G2_R0")
        self.assertIn("pointer", self.board["build"]["capabilities"])

    def test_lora_pins_follow_the_vendor_pinmap(self):
        devices = {device["name"]: device for device in self.board["devices"]}
        self.assertEqual(devices["radio0"]["bindings"],
                         {"spi": "spi0", "cs": 3, "busy": 6, "reset": 4, "irq": 5})

    def test_keymap_profile_matches_the_vendor_matrix(self):
        profile = load_profile("t-deck-max-keyboard")
        self.assertEqual((profile.rows, profile.cols), (4, 10))
        # The vendor keypad example reverses the scan columns, so physical 1
        # is the rightmost key of the first row and physical 11 starts the
        # second row at the backspace key.
        self.assertEqual(profile.names[10], "Q")
        self.assertEqual(profile.names[11], "Backspace")
        self.assertEqual(profile.names[21], "Enter")
        self.assertEqual(profile.names[22], "Dollar")
        self.assertEqual(profile.names[30], "Alt")
        # The vendor demo labels both bottom-row modifiers "UP"; SolarOS
        # treats the left one as Shift and keeps the right edge as the Up
        # arrow until hardware-in-the-loop testing settles the assignment.
        self.assertEqual(profile.layers[0][35]["usage"], 225)
        self.assertEqual(profile.layers[0][31]["usage"], 82)
        # Sym is the hold-for-symbols layer selector; Space stays Space.
        self.assertEqual(profile.layers[0][32].get("layer_tap"), True)
        self.assertEqual(profile.layers[0][33]["usage"], 44)
        # Symbols layer keeps modifiers usable and maps digits and punctuation.
        self.assertEqual(profile.layers[1][10]["key"], 35)   # '#'
        self.assertEqual(profile.layers[1][9]["key"], 49)    # '1'
        self.assertEqual(profile.layers[1][22]["key"], 173)  # audio mute toggle

    def test_cst328_frame_parsers_decode_contacts_and_idle_frames(self):
        from tests.test_shutdown_policy import function, run_c
        source = r'''
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_NOT_FOUND 0x105
#define ESP_ERR_INVALID_RESPONSE 0x108
typedef struct {
    bool touched;
    uint16_t x, y;
    uint8_t id;
    uint8_t pressure;
} cst328_sample_t;
#define CST3530_HEADER_BYTES 9U
#define CST3530_MAX_POINTS 5U
#define CST226_FRAME_BYTES 28U
#define CST226_MAX_POINTS 5U
'''
        source += function("src/drivers/cst328.c", "cst328_parse_cst3530_frame")
        source += function("src/drivers/cst328.c", "cst328_parse_cst226_frame")
        source += r'''
static unsigned cleared_frames;
typedef void *i2c_master_dev_handle_t;
#define CST328_XFER_TIMEOUT_MS 100
static esp_err_t bus_command_read(i2c_master_dev_handle_t dev,
                                  const uint8_t *reg, size_t reg_length,
                                  uint8_t *data, size_t length) {
    (void)dev;
    (void)reg;
    (void)reg_length;
    memset(data, 0, length);
    data[3] = 6;
    return ESP_OK;
}
static esp_err_t command_write(i2c_master_dev_handle_t dev, const uint8_t *data, size_t length) {
    (void)dev;
    assert(length == 4 && data[3] == 0xAB);
    cleared_frames++;
    return ESP_OK;
}
static esp_err_t i2c_master_receive(i2c_master_dev_handle_t dev,
                                    uint8_t *data, size_t length, int timeout) {
    (void)dev; (void)data; (void)length; (void)timeout;
    assert(false);
    return ESP_ERR_INVALID_RESPONSE;
}
'''
        source += function("src/drivers/cst328.c", "read_cst3530")
        source += r'''
/* CST3530/CST66xx frame: nine-byte header, one finger record. The checksum
 * covers the record bytes with the 0x55 seed. */
static uint8_t contact_3530[9] = {
    0xBE, 0x00, 0xFF, 0x01, 0x0A, 0x0B, 0x01, 0x12, 0x41,
};
static uint8_t idle_3530[9] = {
    0x00, 0x00, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};
/* CST226 family frame: contact in the first seven-byte record. */
static uint8_t contact_226[28] = {
    0x10, 0x0C, 0x80, 0x42, 0x20, 0x01, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00
};

int main(void) {
    cst328_sample_t sample;
    /* CST3530: id 1, event 4, x = 0x20A, y = 0x120B, pressure 1. */
    memset(&sample, 0xAA, sizeof(sample));
    assert(cst328_parse_cst3530_frame(contact_3530, sizeof(contact_3530),
                                      &sample) == ESP_OK);
    assert(sample.touched);
    assert(sample.id == 1);
    assert(sample.pressure == 1);
    assert(sample.x == 0x0A + ((0x12 & 0x0F) << 8));
    assert(sample.y == 0x0B + ((0x12 & 0xF0) << 4));

    /* A zero finger count reports no contact. */
    memset(&sample, 0xAA, sizeof(sample));
    assert(cst328_parse_cst3530_frame(idle_3530, sizeof(idle_3530), &sample) ==
           ESP_ERR_NOT_FOUND);
    assert(!sample.touched);

    /* CST226: id 1, event 0, x = 0xC4, y = 0x802, pressure 0x20. */
    memset(&sample, 0xAA, sizeof(sample));
    assert(cst328_parse_cst226_frame(contact_226, sizeof(contact_226),
                                     &sample) == ESP_OK);
    assert(sample.touched);
    assert(sample.id == 1);
    assert(sample.pressure == 0x20);
    assert(sample.x == ((0x0C << 4) | ((0x42 >> 4) & 0x0F)));
    assert(sample.y == ((0x80 << 4) | (0x42 & 0x0F)));

    /* Short buffers and null pointers are argument errors. */
    assert(cst328_parse_cst3530_frame(contact_3530, 4, &sample) ==
           ESP_ERR_INVALID_ARG);
    assert(cst328_parse_cst3530_frame(NULL, sizeof(contact_3530), &sample) ==
           ESP_ERR_INVALID_ARG);
    assert(cst328_parse_cst226_frame(contact_226, 8, &sample) ==
           ESP_ERR_INVALID_ARG);
    assert(read_cst3530(NULL, &sample) == ESP_ERR_INVALID_RESPONSE);
    assert(cleared_frames == 1);
    return 0;
}
'''
        run_c(source)

    def test_alt_hjkl_chords_supply_arrow_navigation(self):
        defines = self.board["defines"]
        chords = defines["SOLAR_OS_BOARD_INPUT_CHORDS"]
        for letter, key in (("0x68", "SOLAR_OS_KEY_LEFT"), ("0x6a", "SOLAR_OS_KEY_DOWN"),
                            ("0x6b", "SOLAR_OS_KEY_UP"), ("0x6c", "SOLAR_OS_KEY_RIGHT")):
            self.assertIn(f".input_key = {letter}", chords)
            self.assertIn(f".output_key = {key}", chords)
        # The 320x240 canvas has no dedicated nav keys; Volvelle reserves
        # Alt+<letter> menu verbs for everything except h/j/k/l.
        self.assertIn("SOLAR_OS_INPUT_MOD_LEFT_ALT", chords)

    def test_tdeck_max_keyboard_navigation_chords(self):
        from tests.test_foreground_presenter import production_functions
        from tests.test_shutdown_policy import run_c
        for model in ("t_deck_max", "t_deck_plus"):
            board = load_board_manifest(ROOT / "boards/manifests" / f"{model}.toml",
                                        ROOT / "boards/manifests")
            chords = board["defines"]["SOLAR_OS_BOARD_INPUT_CHORDS"]
            source = r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include "solar_os_keys.h"
#include "solar_os_input_types_v1.h"
typedef struct { uint8_t modifiers, input_key, output_key; } solar_os_input_chord_t;
'''
            source += f"#define SOLAR_OS_BOARD_INPUT_CHORDS {chords}\n"
            source += "static const solar_os_input_chord_t board_chords[] = SOLAR_OS_BOARD_INPUT_CHORDS;\n"
            source += production_functions(
                (ROOT / "src/services/solar_os_input_composition.c").read_text(),
                ("solar_os_input_composition_apply_with_modifiers",))
            source += r'''
int main(void) {
    const uint8_t alt = SOLAR_OS_INPUT_MOD_LEFT_ALT;
    const uint8_t page = alt | SOLAR_OS_INPUT_MOD_LEFT_SHIFT;
'''
            if model == "t_deck_max":
                source += r'''
    assert(solar_os_input_composition_apply_with_modifiers('h', alt) == SOLAR_OS_KEY_LEFT);
    assert(solar_os_input_composition_apply_with_modifiers('j', alt) == SOLAR_OS_KEY_DOWN);
    assert(solar_os_input_composition_apply_with_modifiers('k', alt) == SOLAR_OS_KEY_UP);
    assert(solar_os_input_composition_apply_with_modifiers('l', alt) == SOLAR_OS_KEY_RIGHT);
    assert(solar_os_input_composition_apply_with_modifiers('K', page) == SOLAR_OS_KEY_PAGE_UP);
    assert(solar_os_input_composition_apply_with_modifiers('J', page) == SOLAR_OS_KEY_PAGE_DOWN);
    assert(solar_os_input_composition_apply_with_modifiers('k', page) == SOLAR_OS_KEY_PAGE_UP);
    assert(solar_os_input_composition_apply_with_modifiers('j', page) == SOLAR_OS_KEY_PAGE_DOWN);
'''
            else:
                source += r'''
    assert(solar_os_input_composition_apply_with_modifiers('h', alt) == 'h');
    assert(solar_os_input_composition_apply_with_modifiers('j', alt) == 'j');
    assert(solar_os_input_composition_apply_with_modifiers('k', alt) == 'k');
    assert(solar_os_input_composition_apply_with_modifiers('l', alt) == 'l');
    assert(solar_os_input_composition_apply_with_modifiers('K', page) == 'K');
    assert(solar_os_input_composition_apply_with_modifiers('J', page) == 'J');
    assert(solar_os_input_composition_apply_with_modifiers(SOLAR_OS_KEY_UP, alt) == SOLAR_OS_KEY_PAGE_UP);
    assert(solar_os_input_composition_apply_with_modifiers(SOLAR_OS_KEY_DOWN, alt) == SOLAR_OS_KEY_PAGE_DOWN);
'''
            source += r'''
    assert(solar_os_input_composition_apply_with_modifiers('h', 0) == 'h');
    return 0;
}
'''
            run_c(source, "-I", str(ROOT / "src/services"))

    def test_a7682e_power_supply_and_key_pulse(self):
        from tests.test_shutdown_policy import function, run_c
        source = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
typedef int esp_err_t;
typedef struct { int line; } solar_os_gpio_line_ref_t;
typedef struct {
    bool a7682e, powered;
    solar_os_gpio_line_ref_t power_line, powerkey_line;
} solar_os_sim7670_device_t;
#define ESP_OK 0
#define ESP_RETURN_ON_ERROR(expr, tag, msg) do { \
    esp_err_t result = (expr); if (result != ESP_OK) return result; \
} while (0)
#define pdMS_TO_TICKS(ms) (ms)
#define A7682E_POWER_STABILIZE_MS 100U
#define A7682E_POWERKEY_ON_MS 500U
#define A7682E_POWER_ON_SETTLE_MS 10000U
#define SIM7670_POWER_ON_SETTLE_MS 5000U
static unsigned events[16], event_count;
static esp_err_t solar_os_gpio_line_write(const solar_os_gpio_line_ref_t *line, bool high) {
    events[event_count++] = 100000U + (unsigned)line->line * 2U + high;
    return ESP_OK;
}
static void vTaskDelay(unsigned ms) { events[event_count++] = ms; }
static void clear_power_dependent_state_locked(solar_os_sim7670_device_t *device) {
    assert(!device->powered);
}
'''
        for name in ("pulse_powerkey", "enable_supply_locked", "disable_supply_locked"):
            source += function("src/services/solar_os_sim7670.c", name)
        source += r'''
int main(void) {
    solar_os_sim7670_device_t device = {
        .a7682e = true, .power_line = {0}, .powerkey_line = {8},
    };
    assert(enable_supply_locked(&device) == ESP_OK && device.powered);
    assert(event_count == 6);
    assert(events[0] == 100001 && events[1] == 100);
    assert(events[2] == 100017 && events[3] == 500);
    assert(events[4] == 100016 && events[5] == 10000);
    assert(disable_supply_locked(&device) == ESP_OK && !device.powered);
    assert(event_count == 8 && events[6] == 100016 && events[7] == 100000);

    device.a7682e = false;
    event_count = 0;
    assert(enable_supply_locked(&device) == ESP_OK && device.powered);
    assert(event_count == 2 && events[0] == 100001 && events[1] == 5000);
    assert(disable_supply_locked(&device) == ESP_OK && !device.powered);
    assert(event_count == 3 && events[2] == 100000);
    return 0;
}
'''
        run_c(source)

    def test_uc8253_driver_uses_the_vendor_command_sequence(self):
        source = (ROOT / "src/drivers/epd_uc8253.c").read_text()
        # Panel setting, power on, data planes, refresh, power off, deep sleep
        # and the partial window commands all follow the LilyGO GDEQ031T10
        # reference implementation.
        for constant in ("UC8253_PSR 0x00", "UC8253_PON 0x04", "UC8253_DTM1 0x10",
                         "UC8253_DTM2 0x13", "UC8253_DRF 0x12", "UC8253_POF 0x02",
                         "UC8253_DSLP 0x07", "UC8253_CDI 0x50", "UC8253_PTM 0x91",
                         "UC8253_IPC 0x90"):
            self.assertIn(constant, source)
        self.assertIn("EPD_UC8253_PANEL_GDEQ031T10", (ROOT / "src/drivers/epd_uc8253.h").read_text())


if __name__ == "__main__":
    unittest.main()
