from pathlib import Path
import unittest

from tests.test_shutdown_policy import function, run_c


ROOT = Path(__file__).resolve().parents[1]
COMMAND = (ROOT / "src/shell/solar_os_shell_hardware.c").read_text(
    encoding="utf-8"
)
TUI = (ROOT / "src/shell/solar_os_shell_ble_tui.c").read_text(
    encoding="utf-8"
)
PACKAGES = (ROOT / "packages/solar_os_packages.toml").read_text(
    encoding="utf-8"
)


class BleTuiTest(unittest.TestCase):
    def test_hid_open_completes_pairing_without_intermediate_security_event(self):
        source = r'''
#include <assert.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "solar_os_ble_keyboard.h"

#define BLE_KEYBOARD_PAIRING_HISTORY 16U
#define strlcpy(dst, src, size) snprintf(dst, size, "%s", src)
static portMUX_TYPE pairing_progress_lock;
static solar_os_ble_pairing_progress_t pairing_history[BLE_KEYBOARD_PAIRING_HISTORY];
static uint32_t pairing_sequence, pairing_history_count;
'''
        for name in ("solar_os_ble_pairing_stage_active", "record_pairing_progress_locked",
                     "solar_os_ble_keyboard_pairing_progress", "advance_pairing"):
            source += function("src/services/solar_os_ble_keyboard.c", name) + "\n"
        run_c(source + r'''
int main(void)
{
    solar_os_ble_pairing_progress_t progress = {.stage = SOLAR_OS_BLE_PAIR_PREPARING};
    record_pairing_progress_locked(&progress);
    advance_pairing(SOLAR_OS_BLE_PAIR_READY, NULL, 0, ESP_OK);
    assert(solar_os_ble_keyboard_pairing_progress(NULL, &progress));
    assert(progress.stage == SOLAR_OS_BLE_PAIR_PREPARING);
    advance_pairing(SOLAR_OS_BLE_PAIR_SCANNING, NULL, 0, ESP_OK);
    advance_pairing(SOLAR_OS_BLE_PAIR_CONNECTING, "Keyboard", 0, ESP_OK);
    advance_pairing(SOLAR_OS_BLE_PAIR_READY, NULL, 0, ESP_OK);
    assert(solar_os_ble_keyboard_pairing_progress(NULL, &progress));
    assert(progress.stage == SOLAR_OS_BLE_PAIR_READY);
    assert(!solar_os_ble_pairing_stage_active(progress.stage));
    assert(progress.keyboard[0] == 'K');
    advance_pairing(SOLAR_OS_BLE_PAIR_SETUP, NULL, 0, ESP_OK);
    assert(solar_os_ble_keyboard_pairing_progress(NULL, &progress));
    assert(progress.stage == SOLAR_OS_BLE_PAIR_READY);
    return 0;
}
''', "-I", str(ROOT / "src"), "-I", str(ROOT / "src/services"))

    def test_port_pairing_reports_results_even_when_input_is_idle(self):
        source = r'''
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "solar_os_ble_keyboard.h"
#include "solar_os.h"

#define pdMS_TO_TICKS(ms) (ms)
static unsigned waited;
static char output[512];
static const solar_os_ble_pairing_progress_t *events;
static size_t event_count;
static void vTaskDelay(unsigned ticks) { assert(ticks > 0 && waited < 20); waited++; }
static bool solar_os_shutdown_requested(void) { return false; }
bool solar_os_ble_keyboard_pairing_progress(uint32_t *cursor,
                                           solar_os_ble_pairing_progress_t *progress)
{
    if (*cursor >= event_count || *cursor > waited) return false;
    *progress = events[(*cursor)++];
    return true;
}
static esp_err_t solar_os_shell_io_poll_input(const solar_os_shell_io_t *io,
        uint8_t *input, size_t capacity, size_t *count)
{
    (void)io; (void)input; (void)capacity;
    *count = 0;
    return ESP_ERR_TIMEOUT;
}
static const char *solar_os_shell_error_text(esp_err_t error) { (void)error; return "error"; }
static esp_err_t solar_os_shell_io_printf(solar_os_shell_io_t *io, const char *format, ...)
{
    (void)io;
    size_t written = strlen(output);
    va_list args;
    va_start(args, format);
    vsnprintf(output + written, sizeof(output) - written, format, args);
    va_end(args);
    return ESP_OK;
}
static esp_err_t solar_os_shell_io_writeln(solar_os_shell_io_t *io, const char *text)
{
    return solar_os_shell_io_printf(io, "%s\n", text);
}
'''
        service = (ROOT / "src/services/solar_os_ble_keyboard.c").read_text()
        start = service.index("bool solar_os_ble_pairing_stage_active(")
        end = service.index("static void record_pairing_progress_locked", start)
        source += service[start:end]
        for name in ("ble_print_pairing_progress", "ble_wait_for_pairing"):
            source += function("src/shell/solar_os_shell_hardware.c", name) + "\n"
        run_c(source + r'''
int main(void)
{
    solar_os_context_t ctx = {0};
    const solar_os_ble_pairing_progress_t paired[] = {
        {.stage = SOLAR_OS_BLE_PAIR_SCANNING},
        {.stage = SOLAR_OS_BLE_PAIR_CONNECTING, .keyboard = "Test keyboard"},
        {.stage = SOLAR_OS_BLE_PAIR_PASSKEY, .passkey = 42},
        {.stage = SOLAR_OS_BLE_PAIR_READY, .keyboard = "Test keyboard"},
    };
    events = paired;
    event_count = 4;
    ble_wait_for_pairing(&ctx, NULL, 0);
    assert(strstr(output, "Scanning for keyboards"));
    assert(strstr(output, "Keyboard found: Test keyboard"));
    assert(strstr(output, "Type 000042 on the BLE keyboard, then press Enter"));
    assert(strstr(output, "Keyboard paired: Test keyboard"));

    const solar_os_ble_pairing_progress_t no_keyboard[] = {
        {.stage = SOLAR_OS_BLE_PAIR_SCANNING}, {.stage = SOLAR_OS_BLE_PAIR_NOT_FOUND},
    };
    events = no_keyboard;
    event_count = 2;
    waited = 0;
    output[0] = '\0';
    ble_wait_for_pairing(&ctx, NULL, 0);
    assert(strstr(output, "No keyboard found"));
    assert(!strstr(output, "Keyboard paired"));
    return 0;
}
''', "-I", str(ROOT / "src"), "-I", str(ROOT / "src/services"))

    def test_bare_command_launches_tui_and_status_remains_textual(self):
        start = COMMAND.index("void solar_os_shell_cmd_ble(")
        command = COMMAND[start:]
        self.assertIn("if (argc == 1)", command)
        self.assertIn("solar_os_shell_launch_ble_tui(ctx)", command)
        self.assertIn('strcmp(argv[1], "status") == 0', command)
        self.assertLess(
            command.index("solar_os_shell_launch_ble_tui(ctx)"),
            command.index('strcmp(argv[1], "status") == 0'),
        )
        launch_block = command.split('strcmp(argv[1], "status") == 0', 1)[0]
        self.assertNotIn("if (!current_boot_enabled)", launch_block)

    def test_tui_has_inspection_tabs_and_gatt_actions(self):
        for label in ('"Devices"', '"Services"', '"Chars"', '"Settings"'):
            self.assertIn(label, TUI)
        self.assertIn("solar_os_ble_scan", TUI)
        self.assertIn("solar_os_ble_peer_connect", TUI)
        self.assertIn("solar_os_ble_peer_services", TUI)
        self.assertIn("solar_os_ble_peer_characteristics", TUI)
        self.assertIn("solar_os_ble_peer_read", TUI)
        self.assertIn("solar_os_ble_peer_write", TUI)

    def test_scan_and_connect_show_progress_popups(self):
        begin_start = TUI.index("static void ble_tui_begin_connect_selected(void)")
        begin_end = TUI.index("static void ble_tui_run_connect(void)", begin_start)
        begin = TUI[begin_start:begin_end]
        run_end = TUI.index("static void ble_tui_disconnect(void)", begin_end)
        run = TUI[begin_end:run_end]
        self.assertIn("ble_tui.operation = BLE_TUI_OPERATION_CONNECT", begin)
        self.assertNotIn("solar_os_ble_peer_connect", begin)
        self.assertIn("solar_os_ble_peer_connect", run)
        self.assertLess(
            TUI.index("ble_tui.operation = BLE_TUI_OPERATION_CONNECT"),
            TUI.index("solar_os_ble_peer_connect"),
        )
        self.assertIn('"Scanning"', TUI)
        self.assertIn('"Connecting"', TUI)
        self.assertIn("Waiting for link and GATT discovery.", TUI)
        self.assertIn("ble_tui.timeout_ms / 1000U", TUI)
        self.assertIn("device->name", TUI)

    def test_ble_calls_start_on_tick_after_popup_frame(self):
        tick_start = TUI.index("if (event->type == SOLAR_OS_EVENT_TICK)")
        tick_end = TUI.index("solar_os_tui_event_key(event, &key)", tick_start)
        tick = TUI[tick_start:tick_end]
        self.assertIn("ble_tui_run_scan()", tick)
        self.assertIn("ble_tui_run_connect()", tick)
        self.assertIn("ble_tui_render()", tick)
        self.assertIn("BLE_TUI_PROGRESS_HOLD_MS", tick)

    def test_popups_use_common_renderer_without_local_restyling(self):
        popup_start = TUI.index("static void ble_tui_draw_popup(")
        popup_end = TUI.index("static void ble_tui_draw_connect_progress", popup_start)
        popup = TUI[popup_start:popup_end]
        self.assertIn("solar_os_tui_text_popup", popup)
        self.assertNotIn("SOLAR_OS_TUI_ATTR_INVERSE", popup)
        self.assertNotIn("solar_os_tui_write_cell", popup)

    def test_connect_failure_popup_reports_cause_until_dismissed(self):
        self.assertIn('ble_tui_set_popup("Connection failed", message)', TUI)
        self.assertIn("Cause: %s", TUI)
        self.assertIn("if (ble_tui.popup_active)", TUI)
        self.assertIn("ble_tui.popup_active = false", TUI)

    def test_footer_always_uses_key_mnemonics(self):
        self.assertIn("solar_os_tui_layout_compute(rows", TUI)
        self.assertIn("layout.help.row", TUI)
        self.assertIn("layout.status.row", TUI)

    def test_tui_exposes_ble_parameters(self):
        self.assertIn("solar_os_ble_keyboard_set_boot_setting", TUI)
        self.assertIn("solar_os_ble_keyboard_set_keepalive_enabled", TUI)
        self.assertIn("solar_os_ble_keyboard_set_layout", TUI)
        self.assertIn("solar_os_ble_keyboard_set_repeat", TUI)
        self.assertIn("BLE_TUI_SETTING_TIMEOUT", TUI)
        self.assertIn("BLE_TUI_SETTING_WRITE_MODE", TUI)
        self.assertIn("solar_os_ble_keyboard_start_pairing", TUI)
        self.assertIn("solar_os_ble_keyboard_forget", TUI)
        self.assertIn("BLE disabled this boot; use Settings", TUI)

    def test_tui_owns_and_closes_its_session(self):
        self.assertIn('solar_os_ble_session_create("ble.tui"', TUI)
        self.assertIn("solar_os_ble_peer_disconnect", TUI)
        self.assertIn("solar_os_ble_session_close", TUI)
        self.assertIn(".flags = SOLAR_OS_APP_FLAG_RESUMABLE", TUI)
        self.assertIn(".state_storage = SOLAR_OS_APP_STATE_EXTERNAL_PREFERRED", TUI)

    def test_shell_owns_tui_and_ble_service_stays_independent(self):
        package_start = PACKAGES.index("[packages.core_shell]")
        package_end = PACKAGES.index("\n[packages.", package_start + 1)
        package = PACKAGES[package_start:package_end]
        self.assertIn('"shell/solar_os_shell_ble_tui.c"', package)
        service_start = PACKAGES.index("[packages.service_ble]")
        service_end = PACKAGES.index("\n[packages.", service_start + 1)
        self.assertNotIn('"shell/solar_os_shell_ble_tui.c"', PACKAGES[service_start:service_end])
        self.assertIn("#if SOLAR_OS_PACKAGE_SERVICE_BLE", TUI)


if __name__ == "__main__":
    unittest.main()
