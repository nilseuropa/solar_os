from pathlib import Path
import subprocess
import tempfile
import unittest
from host_cc import host_sanitizer_flags

ROOT = Path(__file__).resolve().parents[1]


class NativeFileIoTest(unittest.TestCase):
    def test_file_ownership_and_exclusive_creation(self):
        host = ROOT / "tests/host"
        services = ROOT / "src/services"
        with tempfile.TemporaryDirectory() as temporary:
            binary = Path(temporary) / "file_io"
            subprocess.run([
                "cc", *host_sanitizer_flags(), "-std=c11", "-D_POSIX_C_SOURCE=200809L",
                "-Wall", "-Wextra", "-Werror", "-pthread", "-fsanitize=address,undefined",
                f"-I{host / 'hid_stubs'}", f"-I{host}", f"-I{ROOT / 'include'}",
                f"-I{ROOT / 'src'}", f"-I{services}",
                str(services / "solar_os_native_file_io.c"),
                str(services / "solar_os_native_handles.c"),
                str(host / "native_file_io_test.c"), "-o", str(binary),
            ], check=True)
            subprocess.run([str(binary), temporary], check=True, timeout=20)
