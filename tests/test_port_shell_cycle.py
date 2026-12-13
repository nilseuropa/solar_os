from pathlib import Path
import subprocess
import tempfile
import unittest

from test_foreground_presenter import production_functions

ROOT = Path(__file__).resolve().parents[1]


class PortShellCycleTest(unittest.TestCase):
    def test_real_cycle_flushes_shell_owned_batches_and_respects_apps(self):
        source = (ROOT / "src/services/solar_os_port_shell.c").read_text()
        run = production_functions(source, ("port_shell_run",))
        with tempfile.TemporaryDirectory() as directory:
            tmp = Path(directory)
            (tmp / "cycle.inc").write_text(run)
            binary = tmp / "cycle"
            subprocess.run([
                "cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                "-I", str(tmp), "-I", str(ROOT / "tests/host"),
                "-I", str(ROOT / "src/shell"), "-I", str(ROOT / "src/services"),
                "-I", str(ROOT / "src"), "-idirafter", str(ROOT / "include"),
                str(ROOT / "tests/host/port_shell_cycle_test.c"),
                str(ROOT / "src/shell/solar_os_vt100.c"),
                "-o", str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True, timeout=20)

            # Mutation proof: removing the production checkpoint must make
            # the same behavioral fixture fail.
            checkpoint = (
                "        if (shell_owns_output &&\n"
                "            (input_activity || escape_activity || request_activity ||\n"
                "             app_activity || tick_activity)) {\n"
                "            (void)solar_os_shell_io_flush(io);\n"
                "        }\n"
            )
            if checkpoint not in run:
                raise AssertionError("checkpoint block not found")
            mutated = run.replace(checkpoint, (
                "        (void)shell_owns_output;\n"
                "        (void)input_activity;\n"
                "        (void)escape_activity;\n"
                "        (void)request_activity;\n"
                "        (void)app_activity;\n"
                "        (void)tick_activity;\n"
            ))
            (tmp / "cycle_no_flush.inc").write_text(mutated)
            no_flush = tmp / "cycle-no-flush"
            subprocess.run([
                "cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                "-I", str(tmp), "-I", str(ROOT / "tests/host"),
                "-I", str(ROOT / "src/shell"), "-I", str(ROOT / "src/services"),
                "-I", str(ROOT / "src"), "-idirafter", str(ROOT / "include"),
                "-DCYCLE_INC=\"cycle_no_flush.inc\"",
                str(ROOT / "tests/host/port_shell_cycle_test.c"),
                str(ROOT / "src/shell/solar_os_vt100.c"),
                "-o", str(no_flush),
            ], check=True)
            result = subprocess.run([str(no_flush)], stdout=subprocess.DEVNULL,
                                    stderr=subprocess.DEVNULL, timeout=20)
            self.assertNotEqual(result.returncode, 0)


if __name__ == "__main__":
    unittest.main()
