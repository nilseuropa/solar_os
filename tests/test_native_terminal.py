from pathlib import Path
import re
import subprocess
import tempfile
import unittest
from host_cc import host_sanitizer_flags, host_section_gc_flags

ROOT = Path(__file__).resolve().parents[1]


class NativeTerminalTest(unittest.TestCase):
    def test_real_terminal_rendering_scrollback_values_and_preferences(self):
        self.run_terminal_fixture('native_terminal_test')

    def test_ssh_ansi_scrolling(self):
        source = (ROOT / 'src/apps/solar_os_ssh.c').read_text(encoding='utf-8')
        # Compile the real parser and state without the network/application callbacks.
        parser = source.split('static solar_os_shell_io_t *ssh_io', 1)[0]
        parser += 'static void ssh_reset_csi' + source.split('static void ssh_reset_csi', 1)[1].split(
            'static void ssh_write_output', 1)[0]
        self.run_terminal_fixture('ssh_terminal_test', parser)

    def run_terminal_fixture(self, name, ssh_parser=None):
        component = ROOT / 'components/u8g2'
        cmake = (component / 'CMakeLists.txt').read_text().split('\n)', 1)[0]
        sources = [component / name for name in re.findall(r'"([^"]+\.c)"', cmake)]
        sources += sorted((ROOT / 'fonts/build/u8g2').glob('u8g2_font_solar_os_default_*_tf.c'))
        sources += [ROOT / 'src/services' / name for name in ('solar_os_display_geometry.c',
            'solar_os_terminal_geometry.c', 'solar_os_terminal_preferences.c',
            'solar_os_terminal.c', 'solar_os_native_terminal.c')]
        with tempfile.TemporaryDirectory() as directory:
            stage = Path(directory)
            if ssh_parser is not None:
                (stage / 'ssh_parser.inc').write_text(ssh_parser, encoding='utf-8')
            compat = stage / 'compat.h'
            compat.write_text('#include <stddef.h>\nsize_t strlcpy(char *,const char *,size_t);\n'
                              'size_t strlcat(char *,const char *,size_t);\n')
            binary = stage / 'terminal'
            subprocess.run(['cc', *host_sanitizer_flags(), '-std=c11', '-D_GNU_SOURCE', '-DSOLAR_OS_PACKAGE_CORE_RUNTIME=1',
                '-O1', '-g', '-ffunction-sections', '-fdata-sections', '-fsanitize=address,undefined',
                *host_sanitizer_flags(), '-include', str(compat),
                '-I', str(ROOT / 'tests/host'), '-I', str(ROOT / 'include'), '-I', str(ROOT / 'src'),
                '-I', str(ROOT / 'src/services'), '-I', str(ROOT / 'src/apps'), '-I', str(ROOT / 'src/shell'),
                '-I', str(stage), '-I', str(component / 'src/clib'), str(ROOT / 'tests/host' / (name + '.c')),
                *map(str, sources), *host_section_gc_flags(), '-o', str(binary)], check=True)
            subprocess.run([str(binary)], check=True, timeout=20)

    def test_core_gate_and_public_opaque_reference(self):
        with tempfile.TemporaryDirectory() as directory:
            stage = Path(directory)
            (stage / 'absent.c').write_text('#include <assert.h>\n#include "solar_os_native_terminal.h"\n'
                'int main(void){assert(!solar_os_native_terminal_get_service("terminal",1,8));return 0;}\n')
            subprocess.run(['cc', *host_sanitizer_flags(), '-std=c11', '-DSOLAR_OS_PACKAGE_CORE_RUNTIME=0', '-Wall', '-Wextra', '-Werror',
                '-I', str(ROOT / 'tests/host'), '-I', str(ROOT / 'include'), '-I', str(ROOT / 'src'),
                '-I', str(ROOT / 'src/services'), str(stage / 'absent.c'),
                str(ROOT / 'src/services/solar_os_native_terminal.c'), '-o', str(stage / 'absent')], check=True)
            subprocess.run([str(stage / 'absent')], check=True)
        public = (ROOT / 'include/solar_os_native_terminal_abi.h').read_text()
        self.assertNotIn('u8g2', public)
        self.assertNotIn('solar_os_context_t', public)
