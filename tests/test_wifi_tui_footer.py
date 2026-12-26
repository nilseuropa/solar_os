from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class WifiTuiFooterTest(unittest.TestCase):
    @unittest.skipUnless(shutil.which("cc"), "requires C compiler")
    def test_footer_reports_failures_and_keeps_no_stale_progress(self):
        with tempfile.TemporaryDirectory(prefix="solaros-wifi-tui-") as directory:
            stage = Path(directory)
            compat = stage / "compat.h"
            compat.write_text("#include <stddef.h>\n#include <string.h>\n"
                              "#ifndef strlcpy\n"
                              "size_t strlcpy(char *, const char *, size_t);\n"
                              "#endif\n")
            # Values from ESP-IDF esp_wifi_types_generic.h.
            (stage / "esp_wifi_types.h").write_text(
                "#pragma once\nenum {\n"
                "WIFI_REASON_ASSOC_TOOMANY = 5,\n"
                "WIFI_REASON_ASSOC_LEAVE = 8,\n"
                "WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT = 15,\n"
                "WIFI_REASON_STA_LEAVING = 36,\n"
                "WIFI_REASON_BEACON_TIMEOUT = 200,\n"
                "WIFI_REASON_NO_AP_FOUND = 201,\n"
                "WIFI_REASON_AUTH_FAIL = 202,\n"
                "WIFI_REASON_HANDSHAKE_TIMEOUT = 204,\n"
                "WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY = 210,\n"
                "WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD = 211,\n"
                "};\n")
            binary = stage / "wifi-tui-footer"
            subprocess.run([
                "cc", "-std=c11", "-D_GNU_SOURCE", "-DSOLAR_OS_PACKAGE_SERVICE_WIFI=1",
                "-Wall", "-Wextra", "-fsanitize=address,undefined",
                "-fno-sanitize-recover=all", "-include", str(compat), f"-I{stage}",
                *(f"-I{ROOT / path}" for path in (
                    "tests/host", "include", "src", "src/services", "src/shell", "src/apps",
                    "tests/host/native_abi_stubs")),
                str(ROOT / "tests/host/wifi_tui_footer_test.c"), "-o", str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True, timeout=10)


if __name__ == "__main__":
    unittest.main()
