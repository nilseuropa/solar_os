from pathlib import Path
import json
import os
import shlex
import subprocess
import tempfile
import unittest

from test_foreground_presenter import production_functions
from host_cc import host_sanitizer_flags, host_section_gc_flags

ROOT=Path(__file__).resolve().parents[1]


class ShellCompletionStackTest(unittest.TestCase):
    def test_target_shell_stack_frames(self):
        build_dir = Path(os.environ.get('PLATFORMIO_BUILD_DIR', ROOT / '.pio/build'))
        targets = ('cl_32', 'solar_term', 'solar_writer', 'qemu_esp32s3_rgb')
        databases = [build_dir / target / 'compile_commands.json' for target in targets]
        databases = [path for path in databases if path.is_file()]
        if not databases:
            self.skipTest('Configured CL-32, SolarTerm, Solar Writer, or RGB QEMU target required')

        budgets = {
            'solar_os_shell.c': {
                'shell_complete_command': 256,
                'shell_completion_collect_matches': 1280,
                'shell_complete_argument_with_work': 256,
                'shell_complete_argument': 128,
                'shell_print_builtin_command_matches': 256,
                'shell_complete_builtin_command': 256,
                'shell_for_each_alias_file': 384,
                'shell_dispatch_line': 512,
                'shell_launch_registered_app': 512,
            },
            'solar_os_shell_fs.c': {
                'solar_os_shell_cmd_ls': 512,
                'solar_os_shell_cmd_tree': 512,
            },
            'solar_os_shell_io.c': {'solar_os_shell_io_redraw_line': 256},
            'solar_os_files.c': {'files_event': 512, 'files_pane_load': 512},
        }
        with tempfile.TemporaryDirectory() as temp:
            for database in databases:
                entries = {Path(c['file']).name: c for c in json.loads(database.read_text())}
                for source, limits in budgets.items():
                    if source == 'solar_os_files.c' and source not in entries:
                        continue
                    with self.subTest(target=database.parent.name, source=source):
                        entry = entries[source]
                        args = shlex.split(entry['command'])
                        if not Path(args[0]).is_file():
                            self.skipTest('ESP32-S3 compiler required')
                        obj = Path(temp) / Path(source).with_suffix('.o')
                        args[args.index('-o') + 1] = str(obj)
                        subprocess.run(args + ['-fno-lto', '-fstack-usage'],
                                       cwd=entry['directory'], check=True)
                        frames = {}
                        for row in obj.with_suffix('.su').read_text().splitlines():
                            location, size, _ = row.rsplit('\t', 2)
                            name = location.rsplit(':', 1)[-1].split('.')[0].split('$')[0]
                            frames[name] = max(frames.get(name, 0), int(size))
                        for name, budget in limits.items():
                            self.assertLessEqual(frames[name], budget, name)
                        if source == 'solar_os_shell.c':
                            self.assertLessEqual(
                                frames.get('shell_completion_emit_radio_profiles', 0), 128)
                            dispatch = frames['shell_dispatch_line']
                            dispatch += frames.get('shell_execute_line_step', 0)
                            self.assertLessEqual(dispatch, 640, 'command dispatch and parsing')
                        if source == 'solar_os_files.c':
                            # Large navigation helpers can also overflow below a small event frame.
                            self.assertLessEqual(frames.get('files_change_dir', 0), 384)
                            self.assertLessEqual(frames.get('files_open_selected', 0), 384)
                            self.assertLessEqual(frames.get('files_draw_compact', 0), 384)

    def test_completion_workspace_lifetime_and_low_memory(self):
        source=(ROOT/'src/apps/solar_os_shell.c').read_text()
        start=source.index('typedef struct {\n    const char *completed_tokens[SHELL_ARG_MAX];')
        end=source.index('} shell_argument_completion_work_t;',start)+len('} shell_argument_completion_work_t;')
        functions=production_functions(source,('shell_complete_argument_with_work','shell_complete_argument'))
        fixture=(ROOT/'tests/host/shell_completion_work_test.inc').read_text()
        code=fixture.replace('/* WORK TYPE */',source[start:end]).replace('/* FUNCTIONS */',functions)
        with tempfile.TemporaryDirectory() as temp:
            file=Path(temp)/'completion.c';file.write_text(code)
            binary=Path(temp)/'completion'
            subprocess.run(['cc', *host_sanitizer_flags(),'-std=c11','-Os','-g','-Wall','-Wextra','-Werror',
                '-Wno-format-truncation',  # Completion clamps output to the shell line capacity.
                '-fsanitize=address,undefined','-fno-omit-frame-pointer',
                '-I'+str(ROOT/'src/shell'),'-I'+str(ROOT/'src/services'),'-I'+str(ROOT/'include'),str(file),str(ROOT/'src/shell/solar_os_shell_completion.c'),
                '-o',str(binary)],check=True)
            subprocess.run([str(binary)],check=True)


if __name__=='__main__':unittest.main()
