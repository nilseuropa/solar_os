"""Check the real target frame after configuring a T-Deck PlatformIO build."""

import importlib.util
import os
from pathlib import Path
import sys
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
SDK = Path(os.environ.get("SOLAROS_MESHCORE_SDK", ROOT / ".pio/build/t_deck_plus"))
DATABASE = SDK / "compile_commands.json"


class MeshcoreStackTest(unittest.TestCase):
    @unittest.skipUnless(DATABASE.exists(), "configure the t_deck_plus build first")
    def test_radio_outbound_leaves_stack_for_crypto_and_storage(self):
        sys.path.insert(0, str(ROOT / "scripts"))
        try:
            from build_sdk import service_commands
        finally:
            sys.path.pop(0)
        build = ROOT / "modules/meshcore/build.py"
        spec = importlib.util.spec_from_file_location("meshcore_build", build)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        _, _, entry = service_commands(SDK)
        source = build.parent / "engine/solar_os_meshcore.cpp"
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "meshcore.o"
            command = module.source_command(ROOT, ROOT / "src/vendor/meshcore", entry, source, output)
            command.append("-fstack-usage")
            subprocess.run(command, cwd=entry["directory"], check=True,
                           capture_output=True, text=True)
            frames = {}
            for line in output.with_suffix(".su").read_text().splitlines():
                location, size, _kind = line.split("\t")
                frames[location] = int(size)
            # With the large buffer removed the compiler can inline the send
            # path into loop_once. Budget both emitted forms.
            outbound = {location: size for location, size in frames.items()
                        if "SolarMesh::processOutbound()" in location or
                        "solar_os_meshcore_loop_once()" in location}
            self.assertTrue(outbound)
            # The worker has 7168 bytes total, including all nested crypto,
            # filesystem and driver frames. This frame used to consume 4624.
            for location, size in outbound.items():
                self.assertLessEqual(size, 1024, location)


if __name__ == "__main__":
    unittest.main()
