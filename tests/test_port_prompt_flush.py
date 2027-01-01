from pathlib import Path
import subprocess
import tempfile
import unittest

from test_foreground_presenter import production_functions

ROOT = Path(__file__).resolve().parents[1]


class PortPromptFlushTest(unittest.TestCase):
    def test_initial_and_command_prompts_flush_ports_only(self):
        source = r'''
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef int esp_err_t;
#define ESP_OK 0
#define SOLAR_OS_CONTEXT_STATUS_MESSAGE_MAX 64
typedef enum {
    SOLAR_OS_SHELL_IO_KIND_PORT = 0,
    SOLAR_OS_SHELL_IO_KIND_TERMINAL = 1,
} solar_os_shell_io_kind_t;
typedef struct {
    bool history_browsing, previous_key_was_tab, prompt_on_resume, clear_on_resume;
    bool exit_message_pending;
    int history_index, last_exit_code;
    size_t input_len, input_cursor, input_view_offset;
    char input[8];
    char exit_message[64];
    struct { char entered[64]; } identity_password;
} solar_os_shell_session_t;
typedef struct {
    solar_os_shell_io_kind_t kind;
    unsigned writes, flushes, events;
} solar_os_shell_io_t;
typedef struct {
    solar_os_shell_session_t *session;
    solar_os_shell_io_t *io;
} solar_os_context_t;

#define shell_session(ctx) ((ctx)->session)
static solar_os_shell_io_t *shell_io(solar_os_context_t *ctx) { return ctx->io; }
static solar_os_shell_io_kind_t solar_os_shell_io_kind(const solar_os_shell_io_t *io)
{ return io->kind; }
static esp_err_t solar_os_shell_io_flush(solar_os_shell_io_t *io)
{ ++io->flushes; io->events = io->events * 10U + 2U; return ESP_OK; }
static size_t solar_os_shell_io_cursor_col(const solar_os_shell_io_t *io)
{ (void)io; return 0; }
static esp_err_t solar_os_shell_io_newline(solar_os_shell_io_t *io)
{ (void)io; return ESP_OK; }
static esp_err_t solar_os_shell_io_writeln(solar_os_shell_io_t *io, const char *text)
{ (void)io; (void)text; return ESP_OK; }
static bool solar_os_context_take_exit_result(solar_os_context_t *ctx, int *code)
{ (void)ctx; (void)code; return false; }
static bool solar_os_context_take_status_message(solar_os_context_t *ctx, char *text, size_t size)
{ (void)ctx; (void)text; (void)size; return false; }
static void shell_write_prompt(solar_os_context_t *ctx)
{ ++ctx->io->writes; ctx->io->events = ctx->io->events * 10U + 1U; }
'''
        source += production_functions((ROOT / "src/apps/solar_os_shell.c").read_text(),
                                        ("shell_flush_port_prompt", "shell_clear_identity_password", "shell_prompt"))
        source += r'''
int main(void)
{
    solar_os_shell_session_t session = {0};
    solar_os_shell_io_t io = {.kind = SOLAR_OS_SHELL_IO_KIND_PORT};
    solar_os_context_t ctx = {.session = &session, .io = &io};

    strcpy(session.identity_password.entered, "secret");
    shell_prompt(&ctx);
    for (size_t i = 0; i < sizeof(session.identity_password.entered); ++i)
        assert(!session.identity_password.entered[i]);
    assert(io.writes == 1 && io.flushes == 1 && io.events == 12);

    /* A prompt after a command has the same flush boundary. */
    shell_prompt(&ctx);
    assert(io.writes == 2 && io.flushes == 2 && io.events == 1212);

    /* Physical terminal rendering must not gain a port flush. */
    io.kind = SOLAR_OS_SHELL_IO_KIND_TERMINAL;
    shell_prompt(&ctx);
    assert(io.writes == 3 && io.flushes == 2);
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory, "prompt.c")
            binary = Path(directory, "prompt")
            path.write_text(source)
            subprocess.run([
                "cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                str(path), "-o", str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True, timeout=20)


if __name__ == "__main__":
    unittest.main()
