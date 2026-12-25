from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class WifiTuiFooterTest(unittest.TestCase):
    @unittest.skipUnless(shutil.which("cc"), "requires C compiler")
    def test_footer_does_not_keep_progress_after_the_attempt_ends(self):
        with tempfile.TemporaryDirectory(prefix="solaros-wifi-tui-") as directory:
            stage = Path(directory)
            compat = stage / "compat.h"
            compat.write_text("#include <stddef.h>\n#include <string.h>\n"
                              "#ifndef strlcpy\n"
                              "size_t strlcpy(char *, const char *, size_t);\n"
                              "#endif\n")
            binary = stage / "wifi-tui-footer"
            subprocess.run([
                "cc", "-std=c11", "-D_GNU_SOURCE", "-DSOLAR_OS_PACKAGE_SERVICE_WIFI=1",
                "-Wall", "-Wextra", "-fsanitize=address,undefined",
                "-fno-sanitize-recover=all", "-include", str(compat),
                *(f"-I{ROOT / path}" for path in (
                    "tests/host", "include", "src", "src/services", "src/shell", "src/apps",
                    "tests/host/native_abi_stubs")),
                str(ROOT / "tests/host/wifi_tui_footer_test.c"), "-o", str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True, timeout=10)


if __name__ == "__main__":
    unittest.main()
