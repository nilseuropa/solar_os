from pathlib import Path
import subprocess
import tempfile
import unittest

from test_foreground_presenter import production_functions

ROOT = Path(__file__).resolve().parents[1]


class PortShellProbeTest(unittest.TestCase):
    def test_probe_exchange_flushes_before_read_and_shares_deadline(self):
        source = (ROOT / "src/services/solar_os_port_shell.c").read_text()
        functions = production_functions(source, (
            "port_shell_parse_da_report",
            "port_shell_parse_size_report",
            "port_shell_probe_da_match",
            "port_shell_probe_size_match",
            "port_shell_probe_exchange",
            "port_shell_probe_terminal_identity",
            "port_shell_probe_terminal_size",
        ))
        with tempfile.TemporaryDirectory() as directory:
            tmp = Path(directory)
            (tmp / "probes.inc").write_text(functions)
            binary = tmp / "probes"
            subprocess.run([
                "cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                "-I", str(tmp), "-I", str(ROOT / "tests/host"),
                "-I", str(ROOT / "include"), "-I", str(ROOT / "src"),
                "-I", str(ROOT / "src/services"), "-I", str(ROOT / "src/shell"),
                str(ROOT / "tests/host/port_shell_probes_test.c"),
                "-o", str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True, timeout=20)


if __name__ == "__main__":
    unittest.main()
