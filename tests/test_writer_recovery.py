from pathlib import Path
import subprocess
import tempfile
import unittest

from test_foreground_presenter import production_functions
from host_cc import host_sanitizer_flags, host_section_gc_flags

ROOT = Path(__file__).resolve().parents[1]


class WriterRecoveryTest(unittest.TestCase):
    def test_repeated_fatfs_snapshots_and_failed_replacement(self):
        source = (ROOT / "src/apps/solar_os_writer.c").read_text()
        names = ("writer_store_metadata", "writer_save_metadata", "writer_restore_offset",
                 "writer_read_metadata", "writer_load_metadata",
                 "writer_write_recovery")
        with tempfile.TemporaryDirectory() as tmp:
            Path(tmp, "writer_recovery.inc").write_text(production_functions(source, names))
            storage = (ROOT / "src/services/solar_os_storage.c").read_text()
            Path(tmp, "writer_stage.inc").write_text(production_functions(storage, (
                "solar_os_storage_alloc_sibling", "solar_os_storage_stage_file",
            )))
            binary = Path(tmp, "writer-recovery")
            subprocess.run([
                "cc", *host_sanitizer_flags(), "-std=c11", "-D_GNU_SOURCE", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
                "-DSOLAR_OS_WRITER_HOST_TEST", "-Drename=writer_test_rename",
                "-I", tmp, "-I", str(ROOT / "tests/host"),
                "-I", str(ROOT / "src"), "-I", str(ROOT / "src/apps"), "-I", str(ROOT / "src/services"),
                "-idirafter", str(ROOT / "include"),
                str(ROOT / "tests/host/writer_recovery_test.c"),
                str(ROOT / "src/apps/solar_os_writer_buffer.c"),
                str(ROOT / "src/apps/solar_os_writer_files.c"),
                str(ROOT / "src/services/solar_os_utf8.c"),
                "-o", str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    unittest.main()
