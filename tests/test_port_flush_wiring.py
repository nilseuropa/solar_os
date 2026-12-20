from pathlib import Path
import unittest

from test_foreground_presenter import production_functions

ROOT = Path(__file__).resolve().parents[1]


class PortFlushWiringTest(unittest.TestCase):
    def test_probe_exchange_flushes_between_write_and_read(self):
        source = (ROOT / "src/services/solar_os_port_shell.c").read_text()
        exchange = production_functions(source, ("port_shell_probe_exchange",))
        write = exchange.index("solar_os_shell_io_write_raw")
        flush = exchange.index("solar_os_port_flush")
        read = exchange.index("solar_os_port_read")
        self.assertLess(write, flush)
        self.assertLess(flush, read)
        identity = production_functions(source, ("port_shell_probe_terminal_identity",))
        size = production_functions(source, ("port_shell_probe_terminal_size",))
        self.assertIn("port_shell_probe_exchange", identity)
        self.assertIn("port_shell_probe_exchange", size)
        self.assertNotIn("solar_os_port_read", identity)
        self.assertNotIn("solar_os_port_read", size)

    def test_prompt_and_redraw_flush_only_port_kinds(self):
        source = (ROOT / "src/apps/solar_os_shell.c").read_text()
        helper = production_functions(source, ("shell_flush_port_prompt",))
        self.assertIn("SOLAR_OS_SHELL_IO_KIND_PORT", helper)
        prompt = production_functions(source, ("shell_prompt",))
        self.assertLess(prompt.index("shell_write_prompt"),
                        prompt.index("shell_flush_port_prompt"))
        redraw = production_functions(
            source, ("solar_os_shell_session_redraw_prompt",))
        self.assertLess(redraw.index("shell_render_input"),
                        redraw.index("shell_flush_port_prompt"))


if __name__ == "__main__":
    unittest.main()
