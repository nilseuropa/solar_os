from pathlib import Path
import unittest

from test_foreground_presenter import production_functions

ROOT = Path(__file__).resolve().parents[1]


class PortShellCPlusPolicyTest(unittest.TestCase):
    def test_cycle_checkpoint_uses_batch_ownership_and_shell_tick_signal(self):
        source = (ROOT / "src/services/solar_os_port_shell.c").read_text()
        run = production_functions(source, ("port_shell_run",))
        tick = production_functions(source, ("port_shell_send_tick",))

        # One checkpoint for the whole iteration, after the batch.
        self.assertEqual(run.count("solar_os_shell_io_flush(io)"), 2)  # pre-read + end
        self.assertIn("const bool had_app", run)
        self.assertIn("!had_app && port_shell_foreground_app(state) == NULL", run)
        self.assertIn("input_activity || escape_activity || request_activity", run)
        self.assertIn("tick_activity", run)
        self.assertNotIn("solar_os_port_flush", run)

        # ESC decoder return is not used as an output signal.
        self.assertIn("escape_activity = true", run)
        self.assertNotIn("escape_activity = solar_os_vt100_input_flush", run)

        # Idle shell ticks return false; app ticks are not checkpoint signals.
        self.assertIn("return foreground_app == NULL && handled", tick)
        self.assertNotIn("return true;", tick)

    def test_editing_functions_do_not_flush(self):
        source = (ROOT / "src/apps/solar_os_shell.c").read_text()
        for name in ("shell_insert_char", "shell_render_input",
                     "shell_backspace", "shell_delete_char",
                     "shell_paste_clipboard"):
            body = production_functions(source, (name,))
            self.assertNotIn("solar_os_shell_io_flush", body)


if __name__ == "__main__":
    unittest.main()
