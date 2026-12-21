from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


class ShellRecursiveCopyTest(unittest.TestCase):
    def test_cp_copies_directory_trees_and_preserves_file_copy(self):
        with tempfile.TemporaryDirectory() as temporary:
            fixture = Path(temporary)
            source = fixture / "fixture.c"
            source.write_text(r'''
#include <assert.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "solar_os_shell.h"
#include "solar_os_shell_commands.h"
#include "solar_os_shell_common.h"
#include "solar_os_memory.h"
#include "solar_os_storage.h"

static solar_os_shell_io_t io;

size_t strlcpy(char *dst, const char *src, size_t size)
{
    const size_t len = strlen(src);
    if (size != 0) {
        const size_t n = len < size ? len : size - 1;
        memcpy(dst, src, n);
        dst[n] = '\0';
    }
    return len;
}

void *solar_os_memory_calloc(size_t count, size_t size, solar_os_memory_class_t kind, const char *tag)
{ (void)kind; (void)tag; return calloc(count, size); }
void *solar_os_memory_alloc(size_t size, solar_os_memory_class_t kind, const char *tag)
{ (void)kind; (void)tag; return malloc(size); }
void solar_os_memory_free(void *memory) { free(memory); }
bool solar_os_disk_image_path_busy(const char *path) { (void)path; return false; }

esp_err_t __wrap_solar_os_storage_path_mount_point(const char *path, char *mount, size_t len)
{ (void)path; strlcpy(mount, "/", len); return ESP_OK; }

solar_os_shell_io_t *solar_os_shell_context_io(solar_os_context_t *ctx)
{ (void)ctx; return &io; }
esp_err_t solar_os_shell_io_printf(solar_os_shell_io_t *term, const char *format, ...)
{
    (void)term;
    va_list args;
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
    return ESP_OK;
}
esp_err_t solar_os_shell_io_poll_input(const solar_os_shell_io_t *term,
    uint8_t *keys, size_t capacity, size_t *count)
{
    (void)term;
    *count = 0;
    if (capacity && getenv("CANCEL_COPY")) {
        keys[0] = 0x03;
        *count = 1;
    }
    return ESP_OK;
}

esp_err_t solar_os_shell_resolve_path(solar_os_context_t *ctx,
    const char *arg, char *path, size_t len)
{
    (void)ctx;
    char cwd[SOLAR_OS_STORAGE_PATH_MAX];
    assert(getcwd(cwd, sizeof(cwd)));
    return solar_os_storage_join_path(arg && *arg == '/' ? "/" : cwd, arg, path, len);
}
bool solar_os_shell_resolve_path_for_command(solar_os_context_t *ctx, solar_os_shell_io_t *term,
    const char *command, const char *arg, char *path, size_t len)
{
    if (solar_os_shell_resolve_path(ctx, arg, path, len) == ESP_OK) return true;
    solar_os_shell_io_printf(term, "%s: invalid path: %s\n", command, arg);
    return false;
}
void solar_os_shell_diag_missing(solar_os_shell_io_t *term, const char *command,
    const char *argument, const char *usage)
{ solar_os_shell_io_printf(term, "%s: missing %s\n%s\n", command, argument, usage); }
void solar_os_shell_diag_unexpected(solar_os_shell_io_t *term, const char *command,
    const char *argument, const char *usage)
{ solar_os_shell_io_printf(term, "%s: unexpected %s\n%s\n", command, argument, usage); }

int main(int argc, char **argv)
{
    solar_os_context_t ctx = {0};
    assert(argc >= 2);
    if (strcmp(argv[1], "mv") == 0) {
        solar_os_shell_cmd_mv(&ctx, argc - 1, argv + 1);
    } else {
        solar_os_shell_cmd_cp(&ctx, argc - 1, argv + 1);
    }
}
''')
            binary = fixture / "shell-copy"
            includes = (
                "tests/host/jobs_admission_stubs", "tests/host", "src", "src/apps",
                "src/shell", "src/services", "src/board", "src/drivers",
                "components/u8g2/src/clib",
            )
            subprocess.run([
                "cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-D_GNU_SOURCE",
                "-ffunction-sections", "-fdata-sections", "-include", str(ROOT / "tests/host/compat.h"),
                *(flag for folder in includes for flag in ("-I", str(ROOT / folder))),
                "-idirafter", str(ROOT / "include"),
                str(source), str(ROOT / "src/shell/solar_os_shell_fs.c"),
                str(ROOT / "src/services/solar_os_storage.c"),
                str(ROOT / "src/services/solar_os_storage_dir.c"),
                str(ROOT / "src/services/solar_os_utf8.c"),
                "-Wl,--gc-sections,--wrap=solar_os_storage_path_mount_point",
                "-o", str(binary),
            ], check=True)

            def shell(*args, env=None):
                return subprocess.run([binary, *args], cwd=fixture, env=env, check=True,
                                      capture_output=True, text=True).stdout

            tree = fixture / "tree"
            (tree / "nested" / "empty").mkdir(parents=True)
            payload = bytes(range(256)) * 9
            (tree / "nested" / "data.bin").write_bytes(payload)
            (tree / ".hidden").write_text("hidden")
            self.assertIn("use cp -r", shell("cp", "tree", "copy"))
            self.assertFalse((fixture / "copy").exists())
            self.assertEqual(shell("cp", "-r", "tree", "copy"), "")
            self.assertEqual((fixture / "copy/nested/data.bin").read_bytes(), payload)
            self.assertTrue((fixture / "copy/nested/empty").is_dir())
            self.assertEqual((fixture / "copy/.hidden").read_text(), "hidden")

            (fixture / "backup/tree/nested").mkdir(parents=True)
            (fixture / "backup/tree/nested/data.bin").write_bytes(b"old")
            (fixture / "backup/tree/keep").write_text("keep")
            self.assertEqual(shell("cp", "-r", "tree", "backup"), "")
            self.assertEqual((fixture / "backup/tree/nested/data.bin").read_bytes(), payload)
            self.assertEqual((fixture / "backup/tree/keep").read_text(), "keep")
            self.assertIn("inside it", shell("cp", "-r", "tree", "tree/nested/new"))
            self.assertIn("inside it", shell("cp", "-r", "tree", "."))
            deep = fixture / ("café" * 36) / ("東京" * 28) / "nested"
            deep.mkdir(parents=True)
            filename = "界" * 72 + ".bin"
            (deep / filename).write_bytes(payload)
            other = fixture / "copies" / ("über" * 42)
            other.parent.mkdir()
            self.assertEqual(shell("cp", "-r", str(deep), str(other)), "")
            self.assertEqual((other / filename).read_bytes(), payload)
            self.assertIn("inside it", shell("cp", "-r", str(deep), str(deep / "child")))

            (fixture / "tree_alias").symlink_to(tree, target_is_directory=True)
            self.assertIn("inside it", shell("cp", "-r", "tree", "tree_alias/nested/new"))
            self.assertFalse((tree / "nested/new").exists())
            self.assertIn("missing destination", shell("cp", "-r", "tree"))

            (fixture / "tree.txt").write_text("text")
            self.assertIn("destination must be a directory", shell("cp", "-r", "tree*", "new"))
            self.assertEqual(shell("cp", "-r", "tree*", "backup"), "")
            self.assertEqual((fixture / "backup/tree.txt").read_text(), "text")
            self.assertEqual(shell("cp", "tree.txt", "plain.txt"), "")
            self.assertEqual(shell("mv", "plain.txt", "renamed.txt"), "")
            self.assertEqual((fixture / "renamed.txt").read_text(), "text")
            self.assertIn("cannot copy", shell("cp", "-r", "tree", "renamed.txt"))
            self.assertEqual((fixture / "renamed.txt").read_text(), "text")
            self.assertIn("canceled", shell("cp", "-r", "tree", "stopped",
                                           env={"CANCEL_COPY": "1", "LC_ALL": "C"}).lower())
            self.assertFalse((fixture / "stopped").exists())

            parts = Path(*(["d"] * 55))
            (fixture / "deep" / parts).mkdir(parents=True)
            self.assertEqual(shell("cp", "-r", "deep", "deep-copy"), "")
            self.assertTrue((fixture / "deep-copy" / parts).is_dir())

            (fixture / "-r").write_text("literal")
            self.assertEqual(shell("cp", "--", "-r", "literal"), "")
            self.assertEqual((fixture / "literal").read_text(), "literal")
