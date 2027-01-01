from pathlib import Path
import subprocess
import tempfile
import unittest

from test_foreground_presenter import production_functions
from host_cc import host_sanitizer_flags

ROOT = Path(__file__).resolve().parents[1]


class RemoteGraphicsTest(unittest.TestCase):
    def test_port_shell_hands_the_display_back(self):
        port_shell = (ROOT / "src/services/solar_os_port_shell.c").read_text()
        close = production_functions(port_shell, ("port_app_close",))
        start = close.index("    solar_os_app_stop(app, &state->ctx);")
        end = close.index("    int exit_code = 0;", start)
        cleanup = production_functions(port_shell, ("port_shell_cleanup",))
        self.assertLess(cleanup.index("solar_os_app_stop_checked("),
                        cleanup.index("port_app_end_graphics(state);"))
        with tempfile.TemporaryDirectory() as directory:
            tmp = Path(directory)
            (tmp / "hold.inc").write_text(production_functions(
                port_shell, ("port_shell_hold_display", "port_app_end_graphics")))
            (tmp / "close.inc").write_text(close[start:end])
            binary = tmp / "graphics"
            subprocess.run([
                "cc", *host_sanitizer_flags(), "-std=c11", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                "-I", str(tmp),
                str(ROOT / "tests/host/remote_graphics_test.c"),
                "-o", str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True, timeout=20)

    def test_scripts_leave_the_redraw_to_the_display_task(self):
        for runtime, prefix in (("lua", "solua"), ("python", "python")):
            source = (ROOT / f"src/apps/solar_os_{runtime}.c").read_text()
            handler = production_functions(source, (f"{prefix}_apply_gfx_event",))
            self.assertNotIn("solar_os_terminal_draw(", handler)
            self.assertIn(f"solar_os_port_shell_hold_display(ctx, {prefix}_current_gfx());", handler)
            self.assertIn("solar_os_port_shell_hold_display(ctx, NULL);", handler)


if __name__ == "__main__":
    unittest.main()
