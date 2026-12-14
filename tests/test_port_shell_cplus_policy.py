from pathlib import Path
import unittest

from test_foreground_presenter import production_functions

ROOT = Path(__file__).resolve().parents[1]


class PortShellCPlusPolicyTest(unittest.TestCase):
    def test_cycle_checkpoint_uses_batch_ownership_and_shell_tick_signal(self):
        source = (ROOT / "src/services/solar_os_port_shell.c").read_text()
        run = production_functions(source, ("port_shell_run",))

        # The checkpoint is owned by the final owner of the batch and must
        # not bypass the port service with a direct driver flush.
        self.assertIn("port_shell_foreground_app(state) == NULL", run)
        self.assertNotIn("solar_os_port_flush", run)

        # The ESC decoder return is a processing result, not an output signal.
        self.assertIn("escape_activity = true", run)
        self.assertNotIn("escape_activity = solar_os_vt100_input_flush", run)

    def test_editing_functions_do_not_flush(self):
        source = (ROOT / "src/apps/solar_os_shell.c").read_text()
        for name in ("shell_insert_text", "shell_render_input",
                     "shell_backspace", "shell_delete_char",
                     "shell_paste_clipboard"):
            body = production_functions(source, (name,))
            self.assertNotIn("solar_os_shell_io_flush", body)


if __name__ == "__main__":
    unittest.main()
