import hashlib
import json
from pathlib import Path
import subprocess
import tempfile
import unittest
from zipfile import ZipFile

from test_foreground_presenter import production_functions
from host_cc import host_sanitizer_flags, host_section_gc_flags


ROOT = Path(__file__).resolve().parents[1]
HOST = ROOT / "tests/host"


class PlaygroundInstallTest(unittest.TestCase):
    def test_compiler_phases_survive_fragmented_progress_output(self):
        build = (ROOT / "src/services/solar_os_playground_build.c").read_text()
        start = build.index("typedef struct {\n    const solar_os_playground_build_options_t")
        end = build.index("} compiler_output_t;", start) + len("} compiler_output_t;")
        helpers = production_functions(build, (
            "report_build", "report_compiler_line", "record_diagnostic", "compiler_write"))
        fixture = r'''
static solar_os_playground_progress_t latest;
static const char *phase;

static void record(const solar_os_playground_progress_t *progress, const char *label, void *user)
{
    (void)user;
    latest = *progress;
    phase = label;
}

int main(void)
{
    char detail[96] = {0};
    const solar_os_playground_build_options_t options = {
        .build_progress = record, .detail = detail, .detail_len = sizeof(detail),
    };
    compiler_output_t output = {.options = &options, .last_percent = 101U};
    const char reading[] = "\rcompiling game.sc...   0% reading   ";
    const char generating[] = "\rcompiling game.sc...  22% generating";
    const char first[] = "\rcompiling game.sc...  22% opti";
    const char second[] = "mizing";
    const char legacy[] = "\rcompiling game.sc...  95%";
    const char diagnostic[] = "\rgame.sc:12: expected expression\n";
    compiler_write(reading, strlen(reading), &output);
    assert(!strcmp(phase, "Reading source"));
    compiler_write(generating, strlen(generating), &output);
    assert(!strcmp(phase, "Generating code"));
    compiler_write(first, strlen(first), &output);
    assert(!strcmp(phase, "Generating code"));
    compiler_write(second, strlen(second), &output);
    assert(!strcmp(phase, "Optimizing"));
    assert(latest.stage == SOLAR_OS_PLAYGROUND_PROGRESS_BUILD);
    assert(latest.total_known && latest.bytes_read == 22 && latest.bytes_total == 100);
    compiler_write(legacy, strlen(legacy), &output);
    assert(phase == NULL && latest.bytes_read == 95);
    compiler_write(diagnostic, strlen(diagnostic), &output);
    assert(!strcmp(detail, "game.sc:12: expected expression"));
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as work:
            source = Path(work, "progress.c")
            source.write_text("\n".join((
                '#include <assert.h>\n#include <stdlib.h>\n#include <string.h>',
                '#include "solar_os_playground_build.h"', build[start:end], helpers, fixture,
            )))
            binary = Path(work, "progress")
            subprocess.run([
                "cc", *host_sanitizer_flags(), "-std=c11", "-Wall", "-Wextra", "-Werror", "-include", str(HOST / "compat.h"),
                "-I", str(HOST), "-I", str(ROOT / "include"), "-I", str(ROOT / "src/services"),
                str(source), "-o", str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True)

    def test_busy_cancellation_and_failed_publication_preserve_package(self):
        subprocess.run(["make", "-C", str(HOST), "playground_install_test"], check=True)
        with tempfile.TemporaryDirectory(prefix="playground-") as root:
            storage, server, flash = Path(root, "sd"), Path(root, "server"), Path(root, "flash")
            storage.mkdir()
            server.mkdir()
            flash.mkdir()
            fixture = server / "entries.zip"
            payload = b"stored ZIP entry"
            with ZipFile(fixture, "w") as entries:
                entries.writestr("example", payload)
                entries.writestr("empty", b"")
            data = fixture.read_bytes()
            (server / "bad-crc.zip").write_bytes(
                data.replace(payload, b"x" + payload[1:], 1)
            )
            archive = server / "tool.sopkg"
            with ZipFile(archive, "w") as package:
                package.writestr("manifest.json", json.dumps({
                    "id": "tool", "entry": "main.py", "runtime": "python", "version": "1.0.0",
                }))
                package.writestr("main.py", "print('fixture')\n")
            data = archive.read_bytes()
            digest = hashlib.sha256(data).hexdigest()
            tool = {"id": "tool", "entry": "main.py", "runtime": "python", "version": "1.0.0",
                    "name": "Tool", "category": "tools", "author": "SolarOS", "description": "Test tool",
                    "tags": [], "requires": [], "min_solaros": "0.0.0", "archive": archive.name,
                    "sha256": digest, "size": len(data)}
            (server / "catalog.json").write_text(json.dumps({
                "schema": "solaros.playground.catalog", "schema_version": 1,
                "categories": [{"id": "tools", "title": "Tools", "order": 0}],
                "apps": [tool, {**tool, "id": "lua-tool", "entry": "main.lua", "runtime": "lua",
                                "name": "Lua Tool", "archive": "lua-tool.sopkg"}],
            }))
            subprocess.run([str(HOST / "playground_install_test"), str(storage), str(server),
                            digest, str(len(data)), str(flash)], check=True)
