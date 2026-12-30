from pathlib import Path
import subprocess
import tempfile
import unittest
from host_cc import host_sanitizer_flags, host_section_gc_flags


ROOT = Path(__file__).resolve().parents[1]


class ShellRecursiveCopyTest(unittest.TestCase):
    def test_recursive_copy_and_tree_listing(self):
        with tempfile.TemporaryDirectory() as temporary:
            fixture = Path(temporary)
            source = fixture / "fixture.c"
            source.write_text(r'''
#include <assert.h>
#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "solar_os_shell.h"
#include "solar_os_shell_commands.h"
#include "solar_os_shell_common.h"
#include "solar_os_memory.h"
#include "solar_os_storage.h"
#include "solar_os_board_storage.h"
#include "solar_os_disk_image.h"
#include "solar_os_ramfs.h"
#include "flash_storage.h"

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
void *solar_os_memory_realloc(void *ptr, size_t size, solar_os_memory_class_t kind, const char *tag)
{ (void)kind; (void)tag; return realloc(ptr, size); }
void solar_os_memory_free(void *memory) { free(memory); }
bool solar_os_disk_image_path_busy(const char *path) { (void)path; return false; }
uint32_t esp_random(void) { return 42U; }

static void copy_progress(uint64_t done, uint64_t total, void *user)
{
    assert(done <= total);
    *(uint64_t *)user = done;
}

static bool copy_cancel(void *user) { return *(uint64_t *)user != 0U; }

bool solar_os_board_storage_available(void) { return false; }
bool solar_os_board_storage_is_mounted(void) { return false; }
const char *solar_os_board_storage_mount_point(void) { return "/sdcard"; }
size_t solar_os_board_storage_block_count(void) { return 0; }
bool solar_os_board_storage_get_block(size_t i, solar_os_board_storage_block_t *block)
{ (void)i; (void)block; return false; }
size_t solar_os_disk_image_mount_count(void) { return 0; }
bool solar_os_disk_image_get_block(size_t i, solar_os_storage_block_t *block)
{ (void)i; (void)block; return false; }
bool solar_os_disk_image_get_mount(size_t i, solar_os_storage_mount_info_t *mount)
{ (void)i; (void)mount; return false; }
bool flash_storage_is_mounted(void) { return false; }
bool flash_storage_is_unrecognized(void) { return false; }
uint8_t flash_storage_logical_volume(void) { return 0; }
const char *flash_storage_mount_point(void) { return "/flash"; }
uint64_t flash_storage_size_bytes(void) { return 0; }
size_t solar_os_ramfs_mount_count(void) { return 0; }
bool solar_os_ramfs_get_info(size_t i, solar_os_ramfs_info_t *info)
{ (void)i; (void)info; return false; }
esp_err_t solar_os_ramfs_path_mount_point(const char *path, char *mount, size_t len)
{ (void)path; (void)mount; (void)len; return ESP_ERR_NOT_FOUND; }

solar_os_shell_io_t *solar_os_shell_context_io(solar_os_context_t *ctx)
{ (void)ctx; return &io; }
solar_os_shell_io_kind_t solar_os_shell_io_kind(const solar_os_shell_io_t *term)
{ return term->kind; }
solar_os_shell_charset_t solar_os_shell_io_charset(const solar_os_shell_io_t *term)
{ (void)term; return SOLAR_OS_SHELL_CHARSET_UTF8; }
esp_err_t solar_os_shell_io_write_len(solar_os_shell_io_t *term, const char *text, size_t count)
{ (void)term; return fwrite(text, 1, count, stdout) == count ? ESP_OK : ESP_FAIL; }
esp_err_t solar_os_shell_io_write(solar_os_shell_io_t *term, const char *text)
{ return solar_os_shell_io_write_len(term, text, strlen(text)); }
esp_err_t solar_os_shell_io_put_char(solar_os_shell_io_t *term, char ch)
{ return solar_os_shell_io_write_len(term, &ch, 1); }
esp_err_t solar_os_shell_io_newline(solar_os_shell_io_t *term)
{ return solar_os_shell_io_put_char(term, '\n'); }
esp_err_t solar_os_shell_io_writeln(solar_os_shell_io_t *term, const char *text)
{
    esp_err_t err = solar_os_shell_io_write(term, text);
    return err == ESP_OK ? solar_os_shell_io_newline(term) : err;
}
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
void solar_os_shell_diag_esp(solar_os_shell_io_t *term, const char *command,
    esp_err_t error, const char *detail, const char *usage)
{ (void)detail; (void)usage; solar_os_shell_io_printf(term, "%s: error %d\n", command, error); }

int main(int argc, char **argv)
{
    solar_os_context_t ctx = {0};
    assert(argc >= 2);
    if (strcmp(argv[1], "cancel-overwrite") == 0) {
        uint64_t done = 0;
        assert(argc == 4);
        assert(solar_os_storage_copy_file_progress_cancel(argv[2], argv[3],
            copy_progress, copy_cancel, &done) == ESP_ERR_INVALID_STATE);
        assert(errno == ECANCELED && done > 0U);
    } else if (strcmp(argv[1], "mv") == 0) {
        solar_os_shell_cmd_mv(&ctx, argc - 1, argv + 1);
    } else if (strcmp(argv[1], "tree") == 0) {
        solar_os_shell_cmd_tree(&ctx, argc - 1, argv + 1);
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
                "cc", *host_sanitizer_flags(), "-std=c11", "-Wall", "-Wextra", "-Werror", "-D_GNU_SOURCE",
                "-ffunction-sections", "-fdata-sections", "-include", str(ROOT / "tests/host/compat.h"),
                *(flag for folder in includes for flag in ("-I", str(ROOT / folder))),
                "-idirafter", str(ROOT / "include"),
                str(source), str(ROOT / "src/shell/solar_os_shell_fs.c"),
                str(ROOT / "src/services/solar_os_storage.c"),
                str(ROOT / "src/services/solar_os_storage_dir.c"),
                str(ROOT / "src/services/solar_os_storage_walk.c"),
                str(ROOT / "src/services/solar_os_utf8.c"),
                str(ROOT / "src/services/solar_os_tui_widgets.c"),
                "-Wl,--gc-sections",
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
            self.assertEqual(shell("tree", "tree"),
                             "tree\n└── nested\n    ├── data.bin\n    └── empty\n\n3 directories, 1 file\n")
            self.assertEqual(shell("tree", "-af", "-L", "1", "--charset=ASCII", "tree", "tree/nested"),
                             "tree\n|-- tree/.hidden\n`-- tree/nested\n"
                             "tree/nested\n|-- tree/nested/data.bin\n`-- tree/nested/empty\n\n"
                             "4 directories, 2 files\n")
            self.assertEqual(shell("tree", "-di", "--noreport", "tree"), "tree\nnested\nempty\n")
            self.assertIn("usage: tree", shell("tree", "-L", "0"))
            link = tree / "parent"
            link.symlink_to(fixture, target_is_directory=True)
            self.assertEqual(shell("tree", "-L", "2", "tree").count("parent"), 1)
            link.unlink()
            original = fixture / "original.bin"
            original.write_bytes(b"keep this destination")
            self.assertEqual(shell("cancel-overwrite", tree / "nested/data.bin", original), "")
            self.assertEqual(original.read_bytes(), b"keep this destination")
            self.assertEqual(sorted(p.name for p in fixture.glob(".*")), [])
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
            self.assertIn("56 directories, 0 files", shell("tree", "deep"))
            self.assertEqual(shell("cp", "-r", "deep", "deep-copy"), "")
            self.assertTrue((fixture / "deep-copy" / parts).is_dir())

            (fixture / "-r").write_text("literal")
            self.assertEqual(shell("cp", "--", "-r", "literal"), "")
            self.assertEqual((fixture / "literal").read_text(), "literal")
