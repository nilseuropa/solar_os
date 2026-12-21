from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


class LessUtf8Test(unittest.TestCase):
    def test_pager_renders_and_wraps_complete_utf8(self):
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / "less-utf8"
            subprocess.run([
                "cc", "-std=c11", "-D_GNU_SOURCE", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=undefined", "-fno-sanitize-recover=all",
                "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                "-include", "tests/host/compat.h", "-Itests/host", "-Isrc",
                "-Isrc/apps", "-Isrc/services", "-Isrc/shell", "-idirafter", "include",
                "tests/host/less_utf8_test.c", "src/services/solar_os_tui_widgets.c",
                "src/services/solar_os_utf8.c", "-o", str(binary),
            ], cwd=ROOT, check=True)
            subprocess.run([str(binary)], check=True)
