import ast
import re
import runpy
import sys
import tempfile
import types
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import generate_flavor_config as flavors
from solaros_espdl import espdl_checkout

ESPDL = espdl_checkout(ROOT)


class InferenceIntegrationTest(unittest.TestCase):
    @unittest.skipUnless(ESPDL and (ESPDL / "scripts/patch_espdl.py").is_file(), "optional ESP-DL provider checkout required")
    def test_platformio_overlay_runs_for_cached_inference_builds(self):
        sys.path.insert(0, str(ESPDL / "scripts"))
        import patch_espdl as overlay

        class Environment:
            def subst(self, value):
                return str(component_root if value == "$PROJECT_DIR" else build_dir)

        with tempfile.TemporaryDirectory() as directory:
            component_root = Path(directory)
            build_dir = component_root / ".pio/build/fixture"
            config = build_dir / "generated/solar_os/solar_os_config.h"
            config.parent.mkdir(parents=True)
            config.write_text("#define SOLAR_OS_PACKAGE_BACKEND_INFERENCE_ESPDL 1\n")
            scons = types.ModuleType("SCons.Script")
            scons.GetOption = lambda name: False
            script = ROOT / "scripts/platformio_espdl.py"
            with patch.dict(sys.modules, {"SCons.Script": scons}), \
                 patch.dict("os.environ", {"SOLAROS_ESPDL_DIR": str(ESPDL)}), \
                 patch.object(overlay, "patch") as apply:
                for _ in range(2):
                    runpy.run_path(str(script), init_globals={"env": Environment(), "Import": lambda name: None})
                self.assertEqual(apply.call_count, 2)
                apply.assert_called_with(component_root / "managed_components/espressif__esp-dl")
                config.write_text("#define SOLAR_OS_PACKAGE_BACKEND_INFERENCE_ESPDL 0\n")
                runpy.run_path(str(script), init_globals={"env": Environment(), "Import": lambda name: None})
                self.assertEqual(apply.call_count, 2)
                config.unlink()
                scons.GetOption = lambda name: True
                runpy.run_path(str(script), init_globals={"env": Environment(), "Import": lambda name: None})
                self.assertEqual(apply.call_count, 2)

    def test_target_and_psram_gates_without_camera(self):
        catalog = flavors.load_catalog(ROOT / "packages/solar_os_packages.toml")
        groups = {group: group == "inference" for group in catalog.groups}
        selected = flavors.enable_required_packages(catalog,
            {name: False for name in catalog.packages}, {"service_inference"})
        for target in ("esp32", "esp32s3", "esp32c3", "esp32p4", "esp32s31"):
            for capabilities in (set(), {"psram", "wifi"}):
                _, packages = flavors.apply_board_capability_pruning(catalog, groups,
                    flavors.apply_target_pruning(catalog, selected, target), capabilities)
                self.assertEqual(packages["service_inference"], target in ("esp32s3", "esp32p4", "esp32s31") and bool(capabilities))
                for dependency in ("service_camera", "service_image", "service_vision"):
                    self.assertFalse(packages[dependency])
        for name in ("core", "classic", "writerdeck", "full"):
            with self.subTest(flavor=name):
                _, _, _, packages = flavors.load_flavor(ROOT / f"flavors/{name}.toml", catalog)
                self.assertEqual(packages["service_inference"], name == "full")
                self.assertFalse(packages["backend_inference_espdl"])

    def test_builtin_backend_remains_selectable_for_custom_profiles(self):
        catalog = flavors.load_catalog(ROOT / "packages/solar_os_packages.toml")
        groups = {name: name in ("inference", "inference_backend") for name in catalog.groups}
        selected = flavors.enable_required_packages(catalog,
            dict.fromkeys(catalog.packages, False), {"backend_inference_espdl"})
        for target in ("esp32s3", "esp32p4", "esp32s31"):
            with self.subTest(target=target):
                _, packages = flavors.apply_board_capability_pruning(catalog, groups,
                    flavors.apply_target_pruning(catalog, selected, target), {"psram", "wifi"})
                self.assertTrue(packages["backend_inference_espdl"])
                self.assertTrue(packages["service_inference"])
                self.assertIn("esp-dl", flavors.collect_requires(catalog, groups, packages))
                self.assertIn("espdl_schema", flavors.collect_requires(catalog, groups, packages))
                self.assertNotIn("services/solar_os_inference_espdl.cpp",
                                 flavors.collect_sources(catalog, groups, packages))

    def test_documented_python_examples_parse(self):
        for example in re.findall(r"```python\n(.*?)```", (ROOT / "doc/manual/inference.md").read_text(), re.S):
            ast.parse(example)



if __name__ == "__main__":
    unittest.main()
