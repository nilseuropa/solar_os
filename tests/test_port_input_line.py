from pathlib import Path
import subprocess
import tempfile
import unittest

from test_foreground_presenter import production_functions

ROOT = Path(__file__).resolve().parents[1]


class PortInputLineTest(unittest.TestCase):
    def test_input_line_is_redrawn_without_naming_a_row(self):
        source = (ROOT / "src/shell/solar_os_shell_io.c").read_text()
        functions = production_functions(source, (
            "shell_io_port_redraw_line",
            "solar_os_shell_io_redraw_line",
            "solar_os_shell_io_redraw_input_line",
            "solar_os_shell_io_clear_input_line",
        ))
        with tempfile.TemporaryDirectory() as directory:
            tmp = Path(directory)
            (tmp / "input_line.inc").write_text(functions)
            binary = tmp / "input-line"
            subprocess.run([
                "cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                "-I", str(tmp),
                str(ROOT / "tests/host/port_input_line_test.c"),
                "-o", str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True, timeout=20)


if __name__ == "__main__":
    unittest.main()
