from pathlib import Path
import re
import subprocess
import tempfile
import unittest
from host_cc import host_sanitizer_flags, host_section_gc_flags

ROOT = Path(__file__).resolve().parents[1]


class NativeTuiTest(unittest.TestCase):
    def test_real_local_remote_widgets_ownership_failure_and_cleanup(self):
        component = ROOT / 'components/u8g2'
        cmake = (component / 'CMakeLists.txt').read_text().split('\n)', 1)[0]
        sources = [component / name for name in re.findall(r'"([^"]+\.c)"', cmake)]
        sources += sorted((ROOT / 'fonts/build/u8g2').glob('u8g2_font_solar_os_default_*_tf.c'))
        sources += [ROOT / 'src/services' / name for name in ('solar_os_display_geometry.c',
            'solar_os_terminal_geometry.c', 'solar_os_terminal_preferences.c',
            'solar_os_terminal.c', 'solar_os_tui.c', 'solar_os_tui_widgets.c', 'solar_os_utf8.c', 'solar_os_native_tui.c')]
        sources += [ROOT / 'src/services/solar_os_native_handles.c', ROOT / 'src/solar_os.c', ROOT / 'src/shell/solar_os_shell_io.c']
        sources += [ROOT / 'tests/host/application_delay.c']
        with tempfile.TemporaryDirectory() as directory:
            stage = Path(directory)
            compat = stage / 'compat.h'
            compat.write_text('#include <stddef.h>\nsize_t strlcpy(char *,const char *,size_t);\n'
                              'size_t strlcat(char *,const char *,size_t);\n')
            binary = stage / 'native-tui'
            subprocess.run(['cc', *host_sanitizer_flags(), '-std=c11', '-D_GNU_SOURCE', '-DSOLAR_OS_PACKAGE_CORE_RUNTIME=1',
                '-pthread', '-O1', '-g', '-ffunction-sections', '-fdata-sections', '-fsanitize=address,undefined',
                *host_sanitizer_flags(), '-include', str(compat),
                '-I', str(ROOT / 'tests/host'), '-I', str(ROOT / 'include'), '-I', str(ROOT / 'src'),
                '-I', str(ROOT / 'src/services'), '-I', str(ROOT / 'src/apps'), '-I', str(ROOT / 'src/shell'),
                '-I', str(component / 'src/clib'), str(ROOT / 'tests/host/native_tui_test.c'),
                *map(str, sources), *host_section_gc_flags(), '-o', str(binary)], check=True)
            subprocess.run([str(binary)], check=True, timeout=20)

    def test_core_gate_and_private_implementation(self):
        with tempfile.TemporaryDirectory() as directory:
            stage = Path(directory)
            (stage / 'absent.c').write_text('#include <assert.h>\n#include "solar_os_native_tui.h"\n'
                'int main(void){assert(!solar_os_native_tui_get_service("tui",1,8));return 0;}\n')
            subprocess.run(['cc', *host_sanitizer_flags(), '-std=c11', '-DSOLAR_OS_PACKAGE_CORE_RUNTIME=0', '-Wall', '-Wextra', '-Werror',
                '-I', str(ROOT / 'tests/host'), '-I', str(ROOT / 'include'), '-I', str(ROOT / 'src'),
                '-I', str(ROOT / 'src/services'), '-I', str(ROOT / 'src/shell'), str(stage / 'absent.c'),
                str(ROOT / 'src/services/solar_os_native_tui.c'), '-o', str(stage / 'absent')], check=True)
            subprocess.run([str(stage / 'absent')], check=True)
        public = (ROOT / 'include/solar_os_native_tui_abi.h').read_text()
        self.assertNotIn('solar_os_context_t', public)
        self.assertNotRegex(public, r'\bsolar_os_tui_t\b')
