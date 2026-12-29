from pathlib import Path
import subprocess
import tempfile
import unittest

from test_foreground_presenter import production_functions

ROOT = Path(__file__).resolve().parents[1]


class PortShellTickTest(unittest.TestCase):
    def test_idle_shell_tick_and_app_tick_are_not_checkpoint_signals(self):
        source = (ROOT / "src/services/solar_os_port_shell.c").read_text()
        functions = production_functions(source, (
            "port_shell_foreground_app", "port_shell_send_tick"))
        with tempfile.TemporaryDirectory() as directory:
            tmp = Path(directory)
            (tmp / "tick.inc").write_text(functions)
            binary = tmp / "tick"
            subprocess.run([
                "cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                "-I", str(tmp), "-I", str(ROOT / "tests/host"),
                "-I", str(ROOT / "src"), "-I", str(ROOT / "src/services"),
                "-idirafter", str(ROOT / "include"),
                str(ROOT / "tests/host/port_shell_tick_test.c"),
                "-o", str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True, timeout=20)


if __name__ == "__main__":
    unittest.main()
