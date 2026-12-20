"""A native command runs in the task that draws its shell's screen. While it waits it asks whether to
stop; that is when the screen shows what it wrote so far, such as a pairing code."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SOURCE = (ROOT / "src/shell/solar_os_shell_native.c").read_text(encoding="utf-8")

HARNESS = r"""
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef int esp_err_t;
enum { ESP_OK, ESP_ERR_TIMEOUT, ESP_ERR_INVALID_STATE };
#define SOLAR_OS_KEY_APP_EXIT 0x1d
typedef enum { SOLAR_OS_SHELL_IO_KIND_TERMINAL, SOLAR_OS_SHELL_IO_KIND_PORT } solar_os_shell_io_kind_t;
typedef struct { bool dirty; } solar_os_terminal_t;
typedef struct { solar_os_shell_io_kind_t kind; solar_os_terminal_t *terminal; } solar_os_shell_io_t;
typedef struct {
    bool exit_requested, sleep_requested, deep_sleep_requested, graphics_active;
    solar_os_shell_io_t *io;
} solar_os_context_t;
static unsigned drawn; static char key;
static solar_os_shell_io_t *solar_os_shell_command_io(solar_os_context_t *ctx) { return ctx->io; }
static bool solar_os_context_graphics_active(const solar_os_context_t *ctx) { return ctx->graphics_active; }
static solar_os_shell_io_kind_t solar_os_shell_io_kind(const solar_os_shell_io_t *io) { return io->kind; }
static bool solar_os_terminal_needs_draw(const solar_os_terminal_t *t) { return t->dirty; }
static esp_err_t solar_os_shell_io_flush(solar_os_shell_io_t *io)
{ if (io->kind == SOLAR_OS_SHELL_IO_KIND_TERMINAL) { drawn++; io->terminal->dirty = false; } return ESP_OK; }
static esp_err_t solar_os_shell_io_poll_input(const solar_os_shell_io_t *io, uint8_t *b, size_t n, size_t *count)
{ (void)io; (void)n; *count = key != 0; if (key) b[0] = (uint8_t)key; return ESP_OK; }
/* SOURCE */
int main(void)
{
    solar_os_terminal_t terminal = {true};
    solar_os_shell_io_t screen = {SOLAR_OS_SHELL_IO_KIND_TERMINAL, &terminal}, port = {SOLAR_OS_SHELL_IO_KIND_PORT, NULL};
    solar_os_context_t ctx = {.io = &screen};
    assert(!native_shell_cancelled(&ctx) && drawn == 1); /* written text appears while the command waits */
    assert(!native_shell_cancelled(&ctx) && drawn == 1); /* nothing new: not drawn again */
    terminal.dirty = true;
    key = 0x03;
    assert(native_shell_cancelled(&ctx) && drawn == 1 && terminal.dirty);
    key = 0;
    ctx.graphics_active = true;
    assert(!native_shell_cancelled(&ctx) && drawn == 1 && terminal.dirty);
    ctx.graphics_active = false;
    assert(!native_shell_cancelled(&ctx) && drawn == 2 && !terminal.dirty);
    ctx.io = &port;
    assert(!native_shell_cancelled(&ctx) && drawn == 2); /* a serial shell has no screen */
    return 0;
}
"""


class NativeShellDrawTest(unittest.TestCase):
    def test_the_screen_shows_the_text_of_a_command_that_still_runs(self):
        start = SOURCE.index("static bool native_shell_cancelled(void *user)")
        function = SOURCE[start:SOURCE.index("\n}\n", start) + 3]
        with tempfile.TemporaryDirectory() as directory:
            source, binary = Path(directory, "test.c"), Path(directory, "test.exe")
            source.write_text(HARNESS.replace("/* SOURCE */", function), encoding="utf-8")
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                            str(source), "-o", str(binary)], check=True, timeout=60)
            done = subprocess.run([str(binary)], capture_output=True, text=True, timeout=20)
        self.assertEqual(done.returncode, 0, done.stderr)


if __name__ == "__main__":
    unittest.main()
