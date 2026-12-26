from pathlib import Path
import subprocess
import tempfile
import unittest

from tests.test_foreground_presenter import production_functions
from host_cc import host_sanitizer_flags, host_section_gc_flags


ROOT = Path(__file__).resolve().parents[1]


class ShellWorkTest(unittest.TestCase):
    def test_display_command_progress_cancellation_and_session_close(self):
        work = (ROOT / "src/shell/solar_os_shell_work.c").read_text()
        shell = (ROOT / "src/apps/solar_os_shell.c").read_text()
        network = (ROOT / "src/shell/solar_os_shell_network.c").read_text()
        ping_state = network[network.index("typedef struct {\n    char host["):
                             network.index("static void ping_finish")]
        python_work = shell[shell.index("#define SHELL_PYTHON_WORK_STACK"):
                            shell.index("#endif\n\nstatic bool shell_execute_line_step", shell.index(
                                "#define SHELL_PYTHON_WORK_STACK"))]
        source = "\n".join((
            work[work.index("#define SHELL_WORK_STACK"):],
            production_functions(shell, ("solar_os_shell_start_work", "shell_script_discard_rest_of_line",
                "shell_script_close_to", "shell_script_continue", "shell_script_push",
                "solar_os_shell_run_script", "shell_script_command", "cmd_sh", "shell_execute_line",
                "solar_os_shell_session_poll_work", "solar_os_shell_session_event")),
            python_work,
            ping_state,
            production_functions(network, ("ping_present", "ping_finish", "ping_send_event",
                "network_work_should_stop", "ping_run")),
        ))
        with tempfile.TemporaryDirectory() as tmp:
            startup = Path(tmp, "startup")
            nested = Path(tmp, "nested.sh")
            foreground = Path(tmp, "foreground.sh")
            startup.write_text(f"echo before\nsh {nested}\necho after\n")
            nested.write_text("python --headless setup.py argument\necho nested-after\n")
            foreground.write_text("echo before\npython setup.py\necho after\n")
            Path(tmp, "shell_work.inc").write_text(source)
            binary = Path(tmp, "shell-work")
            subprocess.run([
                "cc", *host_sanitizer_flags(), "-std=c11", "-Wall", "-Wextra", "-Werror",
                "-I", tmp, "-I", str(ROOT / "tests/host"),
                "-I", str(ROOT / "src"), "-I", str(ROOT / "src/shell"),
                "-I", str(ROOT / "src/apps"),
                "-I", str(ROOT / "src/services"), "-idirafter", str(ROOT / "include"),
                str(ROOT / "tests/host/shell_work_test.c"), "-o", str(binary),
            ], check=True)
            subprocess.run([str(binary), str(startup), str(foreground)], check=True)
