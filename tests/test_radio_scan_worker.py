from pathlib import Path
import subprocess
import tempfile
import unittest
from host_cc import host_sanitizer_flags, host_section_gc_flags

ROOT = Path(__file__).resolve().parents[1]


class RadioScanWorkerTest(unittest.TestCase):
    def test_channel_controls_and_pending_frequency(self):
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp, "rfscan-controls")
            subprocess.run([
                "cc", *host_sanitizer_flags(), "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=address,undefined", *host_sanitizer_flags(),
                "-ffunction-sections", "-fdata-sections", *host_section_gc_flags(),
                "-D_POSIX_C_SOURCE=200809L",
                "-include", str(ROOT / "tests/host/compat.h"),
                "-I", str(ROOT / "tests/host"), "-I", str(ROOT / "src/services"),
                "-I", str(ROOT / "src/shell"),
                "-I", str(ROOT / "src"), "-idirafter", str(ROOT / "include"),
                str(ROOT / "tests/host/rfscan_controls_test.c"),
                str(ROOT / "src/services/solar_os_tui_widgets.c"),
                str(ROOT / "src/services/solar_os_utf8.c"), "-o", str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True, timeout=15)

    def test_sampling_snapshot_and_shutdown_lifetime(self):
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp, "radio-scan-worker")
            subprocess.run([
                "cc", *host_sanitizer_flags(), "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                "-pthread", "-fsanitize=address,undefined", *host_sanitizer_flags(),
                "-DSOLAR_OS_PACKAGE_SERVICE_RADIO_SCAN=1",
                "-D_POSIX_C_SOURCE=200809L", "-include", str(ROOT / "tests/host/compat.h"),
                "-I", str(ROOT / "tests/host/radio_scan_stubs"),
                "-I", str(ROOT / "tests/host"),
                "-I", str(ROOT / "src/services"), "-I", str(ROOT / "src"),
                "-idirafter", str(ROOT / "include"),
                str(ROOT / "tests/host/radio_scan_worker_test.c"),
                str(ROOT / "src/services/solar_os_native_radio_scan.c"),
                str(ROOT / "src/services/solar_os_native_handles.c"), "-o", str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True, timeout=15)
