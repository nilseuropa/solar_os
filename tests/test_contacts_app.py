from pathlib import Path
import subprocess
import tempfile
import unittest
from host_cc import host_sanitizer_flags, host_section_gc_flags

ROOT = Path(__file__).resolve().parents[1]


class ContactsAppTest(unittest.TestCase):
    def test_actions_scope_confirmation_refresh_and_compact_layout(self):
        for chat_enabled in (0, 1):
            with self.subTest(chat_enabled=chat_enabled), tempfile.TemporaryDirectory() as directory:
                self.run_contacts_app(directory, chat_enabled)

    def run_contacts_app(self, directory, chat_enabled):
        binary = Path(directory) / "contacts"
        subprocess.run([
            "cc", *host_sanitizer_flags(), "-std=c11", "-D_GNU_SOURCE", "-Wall", "-Wextra", "-Werror",
            f"-DSOLAR_OS_PACKAGE_APP_CHAT={chat_enabled}",
            "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
            "-ffunction-sections", "-fdata-sections", "-include", "tests/host/compat.h",
            "-Itests/host", "-Isrc", "-Isrc/apps", "-Isrc/services", "-Isrc/shell",
            "-idirafter", "include", "tests/host/contacts_app_test.c",
            "src/services/solar_os_tui_widgets.c", "src/services/solar_os_utf8.c", "src/services/solar_os_text_search.c",
            *host_section_gc_flags(), "-o", str(binary),
        ], cwd=ROOT, check=True)
        subprocess.run([str(binary)], check=True)
