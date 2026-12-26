from pathlib import Path
import subprocess
import tempfile
import unittest
from test_foreground_presenter import production_functions
from host_cc import host_sanitizer_flags, host_section_gc_flags
ROOT=Path(__file__).resolve().parents[1]

class NativeFsApiTest(unittest.TestCase):
    def test_filesystem_io_metadata_topology_and_cancellation(self):
        with tempfile.TemporaryDirectory() as tmp:
            Path(tmp, 'storage_labels.inc').write_text(production_functions(
                (ROOT / 'src/services/solar_os_storage.c').read_text(), ('solar_os_storage_entry_type_name',)))
            binary=Path(tmp)/'fs'
            subprocess.run(['cc', *host_sanitizer_flags(),'-std=c11','-Wall','-Wextra','-Werror','-pthread',
                '-fsanitize=address,undefined',*host_sanitizer_flags(),'-Wl,--wrap=fopen',
                '-I',tmp,'-I',str(ROOT/'tests/host'),'-I',str(ROOT/'include'),
                '-I',str(ROOT/'src'),'-I',str(ROOT/'src/services'),
                str(ROOT/'tests/host/native_fs_api_test.c'),
                str(ROOT/'src/services/solar_os_native_fs.c'),'-o',str(binary)],check=True)
            subprocess.run([str(binary),tmp],check=True,timeout=20)
