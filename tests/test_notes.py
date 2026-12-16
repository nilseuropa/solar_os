from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class NotesTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.directory = Path(temporary.name)
        self.binary = self.directory / "notes"
        self.path = self.directory / "note.md"
        subprocess.run([
            "cc", "-std=c11", "-D_GNU_SOURCE", "-Wall", "-Wextra", "-Werror",
            "-ffunction-sections", "-fdata-sections", "-include", "tests/host/compat.h",
            "-Itests/host", "-Isrc", "-Isrc/apps", "-Isrc/services", "-Isrc/shell",
            "-idirafter", "include", "src/services/solar_os_tui_widgets.c",
            "tests/host/notes_app_test.c", "-Wl,--gc-sections", "-o", self.binary,
        ], cwd=ROOT, check=True)

    def test_utf8_editing_and_shortcuts(self):
        subprocess.run([self.binary, "edit"], cwd=self.directory, check=True)
        self.assertEqual(self.path.read_bytes(), "## Łódź\n- [x] q їż😀\n".encode())

    def test_import_limits(self):
        def reject(contents):
            original = contents.encode()
            self.path.write_bytes(original)
            result = subprocess.run([self.binary], cwd=self.directory)
            self.assertEqual(result.returncode, 1)
            self.assertEqual(self.path.read_bytes(), original)

        for char in ("a", "ż", "中", "😀"):
            title = "a" * (127 - len(char.encode())) + char
            for ending in ("\n", "\r\n", ""):
                with self.subTest(char=char, ending=ending):
                    self.path.write_bytes(f"- [ ] {title}{ending}".encode())
                    subprocess.run([self.binary], cwd=self.directory, check=True)
                    self.assertEqual(self.path.read_bytes(), f"- [x] {title}\n".encode())
                    reject(f"- [ ] a{title}{ending}")

        for prefix in ("- [ ] ", "## ", ""):
            with self.subTest(prefix=prefix):
                reject(prefix + "ż" * 64 + "\n- [ ] keep me\n")
        reject(" " * 200 + "- [ ] split\n")
        for line, limit in (("## h\n", 64), ("- [ ] x\n", 256), ("intro\n", 64)):
            with self.subTest(line=line):
                self.path.write_bytes((line * limit).encode())
                subprocess.run([self.binary], cwd=self.directory, check=True)
                reject(line * (limit + 1))
