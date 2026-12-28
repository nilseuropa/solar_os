#!/usr/bin/env python3
"""Extend FatFs UTF-8 listings while keeping ESP-IDF's POSIX dirent ABI."""

import argparse
import re
from pathlib import Path


def substitute(source, pattern, replacement, expected=1):
    result, count = re.subn(pattern, replacement, source)
    if count != expected:
        raise ValueError(f"ESP-IDF FatFs patch expected {expected} matches for {pattern}, found {count}")
    return result


def extended_config(config):
    config = substitute(config, r"(?m)^#define FF_LFN_BUF\s+255$", "#define FF_LFN_BUF 765")
    return substitute(config, r"(?m)^#define FF_SFN_BUF\s+12$", "#define FF_SFN_BUF 34")


def extended_vfs(source, paths):
    source = substitute(source, r"(?m)^(    char tmp_path_buf2\[.*\n)",
                        r"\g<1>    char *long_path, *long_path2;\n    size_t long_path_size, long_path_size2;\n")
    source = substitute(source, r"(?ms)^static void prepend_drive_to_path\(.*?^\}\n", paths)
    source = substitute(source, r"(?m)^    free\(fat_ctx->flags\);\n    free\(fat_ctx\);$",
                        "    free(fat_ctx->long_path);\n    free(fat_ctx->long_path2);\n"
                        "    free(fat_ctx->flags);\n    free(fat_ctx);")

    def checked_prepend(match):
        args, tail = match.groups()
        cleanup, error = "", "-1"
        if tail.lstrip().startswith("FRESULT res = f_opendir"):
            cleanup, error = "        free(fat_dir);\n", "NULL"
        elif "&file_path" in args:
            error = "errno == ENOMEM ? ESP_ERR_NO_MEM : ESP_ERR_INVALID_SIZE"
        return (f"    if (!prepend_drive_to_path({args})) {{\n"
                "        _lock_release(&fat_ctx->lock);\n"
                f"{cleanup}        return {error};\n    }}\n{tail}")

    prepend_calls = r"(?m)^    prepend_drive_to_path\(([^\n]+)\);\n([\s\S]{1,60})"
    calls = len(re.findall(prepend_calls, source))
    if calls < 10:
        raise ValueError(f"Unexpected ESP-IDF path-prepending implementation ({calls} calls)")
    source = substitute(source, prepend_calls, checked_prepend, calls)
    return substitute(source, r"    strlcpy\(entry->d_name, fat_dir->filinfo.fname,\n\s+sizeof\(entry->d_name\)\);", """    const char *name = fat_dir->filinfo.fname;
    if (strlen(name) >= sizeof(entry->d_name)) {
        /* The storage iterator has already received the complete name. POSIX
         * callers get the usable short alias or an explicit length error. */
        name = fat_dir->filinfo.altname;
        if (!*name) {
            *out_dirent = NULL;
            return ENAMETOOLONG;
        }
    }
    strlcpy(entry->d_name, name, sizeof(entry->d_name));""")


def write_changed(path, text):
    if not path.exists() or path.read_text(encoding="utf-8") != text:
        path.write_text(text, encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fatfs", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    paths = (Path(__file__).resolve().parents[1] / "patches/fatfs/vfs_paths.inc").read_text(encoding="utf-8")
    write_changed(args.output / "ffconf.h", extended_config((args.fatfs / "src/ffconf.h").read_text(encoding="utf-8")))
    write_changed(args.output / "vfs_fat.c", extended_vfs((args.fatfs / "vfs/vfs_fat.c").read_text(encoding="utf-8"), paths))


if __name__ == "__main__":
    main()
