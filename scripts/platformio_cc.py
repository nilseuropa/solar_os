"""Build the optional isolated compiler archive in PlatformIO's SCons graph."""
from pathlib import Path
import os
import shlex
import sys

Import('env')


def configure_builtin_cc():
    project = Path(env.subst('$PROJECT_DIR'))
    build = Path(env.subst('$BUILD_DIR'))
    config = build / 'generated/solar_os/solar_os_config.h'
    # The standalone emulator has no SolarOS flavor header.
    enabled = env.GetProjectOption('custom_solaros_builtin_cc', '') == 'true'
    if not enabled and (not config.is_file() or
                        '#define SOLAR_OS_PACKAGE_APP_CC 1' not in config.read_text(encoding='utf-8')):
        return
    root = Path(os.environ.get('SOLAROS_FIRMWARE_PROJECT_DIR') or
                env.GetProjectOption('custom_solaros_firmware_project', str(project)))
    if not root.is_absolute(): root = project / root
    root = root.resolve()
    sys.path.insert(0, str(root / 'scripts'))
    from solaros_tinycc import tinycc_checkout, tinycc_manifests
    checkout = tinycc_checkout(root)
    source = checkout / 'compiler'
    manifests = tinycc_manifests(root)
    if len(manifests) != 2 or not (source / 'native_build.py').is_file():
        raise SystemExit('The cc group requires the solaros-tinycc checkout; set SOLAROS_TINYCC_DIR')
    inputs = [path for pattern in ('*.c', '*.h', '*.py', '*.json') for path in source.glob(pattern)]
    for directory, pattern in (('include', '*.h'), ('sdk', '*.h'), ('examples', '*.c')):
        inputs.extend((source / directory).rglob(pattern))
    inputs.extend((root / 'include').glob('solar_os_native*.h'))
    inputs.extend((root / 'include').glob('solar_os_*_types_v1.h'))
    inputs.append(root / 'include/solar_os_key_codes.h')
    inputs.extend(manifests)
    inputs.extend(root / path for path in (
        'modules/examples/hello-library/main/hello_library_api.h',
        'src/services/solar_os_native_elf.c', 'src/services/solar_os_native_elf.h',
        'protocol/display_link/include/sdlp_lz4_block.h', 'scripts/pack_lz4.py',
        'scripts/generate_native_api.py',
        'scripts/platformio_cc.py', 'scripts/solaros_tinycc.py',
        'scripts/native_module/layout.ld', 'scripts/native_riscv_runtime.c',
        'scripts/build_riscv_module_runtime.py'))
    output = build / 'tinycc'
    archive = output / 'libsolar_os_cc.a'
    command = [sys.executable, str(source / 'native_build.py'),
               '--target', env.BoardConfig().get('build.mcu'), '--builtin-output', str(output)]
    node = env.Command(str(archive), [str(path) for path in inputs],
        env.VerboseAction(' '.join(shlex.quote(arg) for arg in command),
                          'Building isolated built-in C compiler'),
        ENV={**env['ENV'], 'SOLAROS_FIRMWARE_PROJECT_DIR': str(root)})
    env.Depends('$BUILD_DIR/${PROGNAME}.elf', node)
    env.Append(LIBS=[env.File(str(archive))])


configure_builtin_cc()
