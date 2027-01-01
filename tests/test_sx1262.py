from pathlib import Path
import subprocess
import tempfile
import unittest
from host_cc import host_sanitizer_flags, host_section_gc_flags

ROOT = Path(__file__).resolve().parents[1]


class Sx1262Test(unittest.TestCase):
    def compile_run(self, source):
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp, "sx1262")
            subprocess.run([
                "cc", *host_sanitizer_flags(), "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                "-ffunction-sections", "-fdata-sections", *host_section_gc_flags(),
                "-D_POSIX_C_SOURCE=200809L", "-I", str(ROOT / "src"),
                "-include", str(ROOT / "tests/host/compat.h"),
                "-I", str(ROOT / "tests/host/gpio_controller_stubs"),
                "-I", str(ROOT / "tests/host/inputronic_stubs"),
                "-I", str(ROOT / "tests/host/expansion_stubs"),
                "-I", str(ROOT / "tests/host"),
                "-I", str(ROOT / "src/services"),
                "-I", str(ROOT / "src/drivers"),
                "-idirafter", str(ROOT / "include"),
                str(ROOT / "tests/host" / source),
                "-o", str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True)

    def test_sleep_wakes_before_waiting_on_busy(self):
        self.compile_run("sx1262_test.c")

    def test_antenna_route_and_tx_interlock(self):
        self.compile_run("radio_antenna_test.c")
