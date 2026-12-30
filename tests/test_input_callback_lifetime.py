from pathlib import Path
import subprocess
import tempfile
import unittest

from test_keyboard_layouts import write_keyboard_layouts
from host_cc import host_sanitizer_flags, host_section_gc_flags

ROOT = Path(__file__).resolve().parents[1]


class InputCallbackLifetimeTest(unittest.TestCase):
    def test_inflight_gestures_filters_self_retirement_and_timed_touch(self):
        with tempfile.TemporaryDirectory() as directory:
            write_keyboard_layouts(directory)
            binary = Path(directory, 'input')
            subprocess.run(['cc', *host_sanitizer_flags(), '-std=c11', '-D_GNU_SOURCE', '-Wall', '-Wextra', '-Werror',
                '-pthread', '-fsanitize=address,undefined', '-fno-omit-frame-pointer',
                '-include', str(ROOT / 'tests/host/compat.h'),
                '-I' + directory, '-I' + str(ROOT / 'tests/host/registry_stubs'), '-I' + str(ROOT / 'tests/host'),
                '-I' + str(ROOT / 'src'), '-I' + str(ROOT / 'src/services'),
                '-idirafter', str(ROOT / 'include'), str(ROOT / 'tests/host/input_callback_lifetime_test.c'),
                str(ROOT / 'src/services/solar_os_input.c'), str(ROOT / 'src/services/solar_os_keys.c'),
                '-o', str(binary)], check=True)
            subprocess.run([str(binary)], check=True, timeout=10)
