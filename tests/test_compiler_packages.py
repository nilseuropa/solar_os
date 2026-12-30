from pathlib import Path
import subprocess
import tempfile
import tomllib
import unittest
from test_flavor_packages import generate_flavor_config
from solaros_tinycc import tinycc_manifests

ROOT=Path(__file__).resolve().parents[1]
CC=Path.home()/'.platformio/packages/toolchain-xtensa-esp-elf/bin/xtensa-esp32s3-elf-gcc'


class CompilerPackagesTest(unittest.TestCase):
    def test_builtin_compiler_is_opt_in_and_prunes_unsupported_boards(self):
        catalog = generate_flavor_config.load_catalog(ROOT/'packages/solar_os_packages.toml')
        for path in (ROOT/'flavors').glob('*.toml'):
            _, _, groups, packages = generate_flavor_config.load_flavor(path, catalog)
            self.assertFalse(groups['cc'], path.name)
            self.assertFalse(packages['app_cc'], path.name)
            components = generate_flavor_config.selected_components(catalog.components, packages)
            self.assertFalse({'cc', 'tinycc'} & {component.id for component in components})
        if not tinycc_manifests(ROOT):
            self.skipTest('optional solaros-tinycc checkout required for opt-in registry checks')
        with tempfile.TemporaryDirectory() as temporary:
            flavor = Path(temporary)/'cc.toml'
            flavor.write_text('[flavor]\nname="cc-only"\n[groups]\ncc=true\n')
            _, _, groups, packages = generate_flavor_config.load_flavor(flavor, catalog)
            self.assertTrue(packages['app_cc'] and packages['service_native_modules'])
            components = generate_flavor_config.selected_components(catalog.components, packages)
            self.assertTrue({'cc', 'tinycc'} <= {component.id for component in components})
            for target, capabilities, expected in (('esp32s3', {'psram', 'wifi'}, True),
                                                    ('esp32p4', {'psram', 'wifi'}, True),
                                                    ('esp32s31', {'psram', 'wifi'}, True),
                                                    ('esp32s3', {'wifi'}, False),
                                                    ('esp32p4', {'wifi'}, False),
                                                    ('esp32s31', {'wifi'}, False),
                                                    ('esp32', {'psram', 'wifi'}, False)):
                selected = generate_flavor_config.apply_target_pruning(catalog, packages, target)
                _, selected = generate_flavor_config.apply_board_capability_pruning(catalog, groups, selected, capabilities)
                self.assertEqual(selected['app_cc'], expected)

    @unittest.skipUnless(CC.is_file(),'ESP32-S3 toolchain required')
    def test_requirements_match_target_service_tables(self):
        headers=('service','thread','time','libc','storage','library')
        code=['#include "solar_os_native_'+h+'_abi.h"' for h in headers]
        for manifest in (*tinycc_manifests(ROOT), ROOT/'modules/jet/module.toml'):
            meta=tomllib.loads(manifest.read_text())
            module=meta['id']
            for service in meta['required_services']:
                name=service['name']
                typename='solar_os_native_'+('library_service' if name=='library' else name)+'_api_v1_t'
                if name == 'memory':
                    size = f'offsetof({typename},buffer_destroy)+sizeof((({typename} *)0)->buffer_destroy)'
                elif name == 'libc':
                    # Package requirements end before their first unused ABI method.
                    first_unused = 'parse_float' if module == 'cc' else 'explicit_bzero'
                    size = f'offsetof({typename},{first_unused})'
                elif name == 'storage':
                    size = f'offsetof({typename},directory_entry_name)'
                elif name == 'thread':
                    size = f'offsetof({typename},compare_exchange_32)'
                else:
                    size = f'sizeof({typename})'
                code.append(f'_Static_assert({size}=={service["minimum_struct_size"]},"{module}: {name} requirement drift");')
        with tempfile.TemporaryDirectory() as temp:
            source=Path(temp)/'services.c';source.write_text('\n'.join(code)+'\n')
            subprocess.run([str(CC),'-I'+str(ROOT/'include'),'-c',str(source),'-o',str(Path(temp)/'services.o')],check=True)


if __name__=='__main__':unittest.main()
