from pathlib import Path
import subprocess
import tempfile
import unittest

from test_foreground_presenter import production_functions

ROOT = Path(__file__).resolve().parents[1]


class PortShellLineEditBytesTest(unittest.TestCase):
    def test_line_editing_retains_bytes_until_explicit_flush(self):
        source = (ROOT / "src/apps/solar_os_shell.c").read_text()
        functions = production_functions(source, (
            "shell_max_input_len",
            "shell_visible_input_cols",
            "shell_can_redraw_input",
            "shell_dumb_backspace",
            "shell_input_span_width",
            "shell_ensure_cursor_visible",
            "shell_render_input",
            "shell_replace_input",
            "shell_move_cursor_left",
            "shell_move_cursor_right",
            "shell_move_cursor_home",
            "shell_move_cursor_end",
            "shell_insert_text",
            "shell_paste_clipboard",
            "shell_backspace",
            "shell_delete_char",
        ))
        with tempfile.TemporaryDirectory() as directory:
            tmp = Path(directory)
            (tmp / "shell_echo.inc").write_text(functions)
            binary = tmp / "echo-edit"
            subprocess.run([
                "cc", "-std=c11", "-D_GNU_SOURCE", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                "-I", str(tmp), "-I", str(ROOT / "tests/host"),
                "-I", str(ROOT / "src/shell"), "-I", str(ROOT / "src/services"),
                "-I", str(ROOT / "src"),
                "-idirafter", str(ROOT / "include"),
                str(ROOT / "tests/host/port_shell_line_edit_bytes_test.c"),
                str(ROOT / "src/shell/solar_os_shell_line.c"),
                str(ROOT / "src/shell/solar_os_vt100.c"),
                str(ROOT / "src/services/solar_os_utf8.c"),
                "-o", str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True, timeout=20)


if __name__ == "__main__":
    unittest.main()
