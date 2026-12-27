from pathlib import Path
import subprocess
import tempfile
import unittest

from host_cc import host_sanitizer_flags
from tests.test_foreground_presenter import production_functions

ROOT = Path(__file__).resolve().parents[1]


class IdentityPasswordTest(unittest.TestCase):
    def test_password_record_lifecycle(self):
        with tempfile.TemporaryDirectory() as directory:
            stage = Path(directory)
            (stage / "esp_random.h").write_text(
                "#include <stddef.h>\nvoid esp_fill_random(void *, size_t);\n"
            )
            (stage / "mbedtls").mkdir()
            (stage / "mbedtls/pkcs5.h").write_text(
                "#include <openssl/evp.h>\n"
                "#define MBEDTLS_MD_SHA256 1\n"
                "static inline int mbedtls_pkcs5_pbkdf2_hmac_ext(int md, const unsigned char *password,\n"
                "    size_t password_len, const unsigned char *salt, size_t salt_len,\n"
                "    unsigned iterations, unsigned length, unsigned char *out)\n"
                "{ (void)md; return PKCS5_PBKDF2_HMAC((const char *)password, password_len, salt,\n"
                "     salt_len, iterations, EVP_sha256(), length, out) == 1 ? 0 : -1; }\n"
            )
            binary = stage / "test"
            subprocess.run([
                "cc", *host_sanitizer_flags(), "-std=c11", "-D_POSIX_C_SOURCE=200809L",
                "-Wall", "-Wextra", "-Werror", "-pthread", "-fsanitize=address,undefined",
                f"-I{stage}", f"-I{ROOT / 'tests/host/native_abi_stubs'}",
                f"-I{ROOT / 'tests/host'}", f"-I{ROOT / 'include'}",
                str(ROOT / "tests/host/identity_password_test.c"), "-lcrypto", "-o", str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True, timeout=15)

    def test_password_prompt_confirmation_and_cancellation(self):
        shell = (ROOT / "src/apps/solar_os_shell.c").read_text()
        type_end = shell.index("} shell_identity_password_t;") + len("} shell_identity_password_t;")
        password_type = shell[shell.rfind("typedef struct {", 0, type_end):type_end]
        source = '''#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "esp_err.h"
#define SOLAR_OS_IDENTITY_PASSWORD_MAX 64U
#define SOLAR_OS_KEY_ESCAPE 27U
#define SOLAR_OS_KEY_APP_EXIT 29U
#define SOLAR_OS_KEY_DELETE 127U
''' + password_type + '''
typedef struct {
    shell_identity_password_t identity_password;
    bool interactive_command, watch_executing, builtin_suppressed_prompt;
    unsigned script_depth;
    char input[128];
    size_t input_len, input_cursor, input_view_offset;
} solar_os_shell_session_t;
typedef solar_os_shell_session_t solar_os_context_t;
typedef int solar_os_shell_io_t;
static solar_os_shell_session_t *shell_session(solar_os_context_t *ctx) { return ctx; }
static solar_os_shell_io_t *shell_io(solar_os_context_t *ctx) { (void)ctx; return NULL; }
static void solar_os_shell_io_writeln(solar_os_shell_io_t *io, const char *s) { (void)io; (void)s; }
static void solar_os_shell_io_newline(solar_os_shell_io_t *io) { (void)io; }
static void solar_os_shell_io_printf(solar_os_shell_io_t *io, const char *fmt, ...) { (void)io; (void)fmt; }
static void solar_os_shell_cmd_identity(solar_os_context_t *ctx, int argc, char **argv)
{ (void)ctx; (void)argc; (void)argv; assert(0); }
static void shell_write_prompt(solar_os_context_t *ctx) { (void)ctx; }
static void shell_flush_port_prompt(solar_os_context_t *ctx) { (void)ctx; }
static void shell_insert_text(solar_os_context_t *ctx, const char *text, size_t len)
{ assert(len == 1 && text[0] == '*'); ctx->input[ctx->input_len++] = '*'; }
static void shell_backspace(solar_os_context_t *ctx) { assert(ctx->input_len); ctx->input[--ctx->input_len] = 0; }
static unsigned saved;
static esp_err_t solar_os_identity_set_password(const char *text)
{ assert(!strcmp(text, "sample value")); saved++; return ESP_OK; }
const char *esp_err_to_name(esp_err_t err) { (void)err; return "error"; }
'''
        source += production_functions(shell, ("shell_clear_identity_password",))
        source += '''
static void shell_prompt(solar_os_context_t *ctx)
{ shell_clear_identity_password(ctx); ctx->input[0] = 0; ctx->input_len = 0; }
'''
        source += production_functions(shell, ("cmd_identity", "shell_handle_identity_password_char"))
        source += '''
static void enter(solar_os_context_t *ctx, const char *text) {
    for (const char *p = text; *p; p++) shell_handle_identity_password_char(ctx, (uint8_t)*p);
    shell_handle_identity_password_char(ctx, '\\r');
}
int main(void) {
    solar_os_context_t ctx = {0};
    char *args[] = {"identity", "password"};
    cmd_identity(&ctx, 2, args);
    assert(!ctx.identity_password.active);
    ctx.interactive_command = true;
    cmd_identity(&ctx, 2, args);
    assert(ctx.identity_password.active && ctx.builtin_suppressed_prompt);
    enter(&ctx, "sample value");
    assert(ctx.identity_password.confirming && saved == 0);
    enter(&ctx, "sample value");
    assert(!ctx.identity_password.active && saved == 1 && ctx.input_len == 0);
    shell_identity_password_t empty = {0};
    assert(!memcmp(&ctx.identity_password, &empty, sizeof(empty)));
    cmd_identity(&ctx, 2, args);
    enter(&ctx, "sample value");
    enter(&ctx, "different");
    assert(!ctx.identity_password.active && saved == 1);
    cmd_identity(&ctx, 2, args);
    shell_handle_identity_password_char(&ctx, 'a');
    shell_handle_identity_password_char(&ctx, SOLAR_OS_KEY_ESCAPE);
    assert(!memcmp(&ctx.identity_password, &empty, sizeof(empty)) && saved == 1);
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as directory:
            stage = Path(directory)
            (stage / "test.c").write_text(source)
            binary = stage / "test"
            subprocess.run([
                "cc", *host_sanitizer_flags(), "-std=c11", "-Wall", "-Wextra", "-Werror",
                f"-I{ROOT / 'tests/host'}", str(stage / "test.c"), "-o", str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True)

    def test_job_identity_option_is_exclusive(self):
        telnetd = (ROOT / "src/jobs/solar_os_telnetd_job.c").read_text()
        ftpd = (ROOT / "src/jobs/solar_os_ftpd_job.c").read_text()
        source = '''#include <assert.h>
#include <stdbool.h>
#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "esp_err.h"
#define TELNETD_DEFAULT_PORT 23U
#define TELNETD_PASSWORD_MAX 64U
#define FTPD_DEFAULT_PORT 21U
#define FTPD_CREDENTIAL_MAX 64U
static const struct { const char *name; } solar_os_telnetd_job = {"telnetd"}, solar_os_ftpd_job = {"ftpd"};
'''
        source += production_functions(telnetd, (
            "telnetd_parse_port", "telnetd_password_valid", "telnetd_parse_args",
        ))
        source += production_functions(ftpd, (
            "ftpd_parse_port", "ftpd_credential_valid", "ftpd_parse_args",
        ))
        source += '''
int main(void) {
    uint16_t port;
    bool identity;
    const char *password, *user, *root;
    char *telnet[] = {"telnetd", "2323", "--identity"};
    assert(telnetd_parse_args(3, telnet, &port, &password, &identity) == ESP_OK);
    assert(identity && !password && port == 2323);
    char *telnet_conflict[] = {"telnetd", "--identity", "--password", "example"};
    assert(telnetd_parse_args(4, telnet_conflict, &port, &password, &identity) == ESP_ERR_INVALID_ARG);
    char *telnet_explicit[] = {"telnetd", "--password", "example"};
    assert(telnetd_parse_args(3, telnet_explicit, &port, &password, &identity) == ESP_OK && !identity);
    char *ftp[] = {"ftpd", "/shared", "--identity", "2121"};
    assert(ftpd_parse_args(4, ftp, &root, &port, &user, &password, &identity) == ESP_OK);
    assert(identity && !user && !password && port == 2121 && !strcmp(root, "/shared"));
    char *ftp_conflict[] = {"ftpd", "/shared", "--user", "user", "--identity"};
    assert(ftpd_parse_args(5, ftp_conflict, &root, &port, &user, &password, &identity) == ESP_ERR_INVALID_ARG);
    char *ftp_explicit[] = {"ftpd", "/shared", "--user", "user", "--password", "example"};
    assert(ftpd_parse_args(6, ftp_explicit, &root, &port, &user, &password, &identity) == ESP_OK && !identity);
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as directory:
            stage = Path(directory)
            (stage / "test.c").write_text(source)
            binary = stage / "test"
            subprocess.run([
                "cc", *host_sanitizer_flags(), "-std=c11", "-Wall", "-Wextra", "-Werror",
                f"-I{ROOT / 'tests/host'}", str(stage / "test.c"), "-o", str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True)
