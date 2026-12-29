"""Firmware build scripts must not depend on the host's text encoding.

Python on Windows reads and writes text as cp1252 unless told otherwise. The
sources are UTF-8, so a default encoding changes hashes and corrupts output.
"""
import ast
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
SCRIPTS = sorted([
    *(ROOT / "scripts").glob("patch_*.py"),
    *(ROOT / "scripts").glob("platformio_*.py"),
    *(ROOT / "scripts" / name for name in (
        "audit_native_system.py",
        "build_native_component.py",
        "check_memory_contracts.py",
        "compile_keyboard_layouts.py",
        "generate_board_profile.py",
        "generate_expansion_profiles.py",
        "generate_flavor_config.py",
        "generate_keyboard_layouts.py",
        "generate_keymaps.py",
        "generate_manual.py",
        "generate_native_api.py",
        "pack_display_page.py",
        "pack_flash_stubs.py",
        "pack_native_sdk.py",
        "solaros_board_manifest.py",
        "solaros_components.py",
        "solaros_expansion_manifest.py",
        "solaros_keymap.py",
        "solaros_keymap_build.py",
        "validate_board_metadata.py",
    )),
    ROOT / "components/solaros_git/patch_sources.py",
    ROOT / "components/solaros_imlib/pack_lab_table.py",
])
# GCC writes host paths to its dependency files in the host's own encoding.
HOST_ENCODED = {"dependencies.read_text"}


def implicit_encodings(source):
    for node in ast.walk(ast.parse(source)):
        if (isinstance(node, ast.Call) and isinstance(node.func, ast.Attribute) and
                node.func.attr in ("read_text", "write_text") and
                ast.unparse(node.func) not in HOST_ENCODED and
                not any(keyword.arg == "encoding" for keyword in node.keywords)):
            yield node.lineno


class BuildTextEncodingTest(unittest.TestCase):
    def test_build_scripts_name_the_text_encoding(self):
        for path in SCRIPTS:
            with self.subTest(script=path.relative_to(ROOT).as_posix()):
                self.assertEqual(list(implicit_encodings(path.read_text(encoding="utf-8"))), [])


if __name__ == "__main__":
    unittest.main()
