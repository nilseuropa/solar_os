from pathlib import Path
import subprocess
import tempfile
import unittest

from test_foreground_presenter import production_functions
from host_cc import host_sanitizer_flags, host_section_gc_flags

ROOT = Path(__file__).resolve().parents[1]


class PackageTuiTest(unittest.TestCase):
    def compile_run(self, name, code, libraries=()):
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp, "test.c")
            source.write_text(code)
            binary = Path(tmp, name)
            subprocess.run([
                "cc", *host_sanitizer_flags(), "-std=c11", "-D_GNU_SOURCE", "-Wall", "-Wextra", "-Werror",
                "-Wno-unused-function", "-include", str(ROOT / "tests/host/compat.h"),
                "-I", str(ROOT / "tests/host"), "-I", str(ROOT / "src/services"),
                "-I", str(ROOT / "src"), "-I", str(ROOT / "include"), str(source), *libraries, "-o", str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True, cwd=tmp)

    def test_cached_catalog_and_modal_tree_workflow(self):
        tui = (ROOT / "src/shell/solar_os_shell_pkg_tui.c").read_text()
        tui = tui[tui.index("typedef enum {"):tui.index("static const solar_os_app_t pkg_tui_app")]
        widgets = production_functions((ROOT / "src/services/solar_os_tui_widgets.c").read_text(), (
            "solar_os_tui_draw_progress_popup", "solar_os_tui_viewport_reconcile",
            "solar_os_tui_viewport_key"))
        fixture = (ROOT / "tests/host/pkg_tui_test.inc").read_text()
        self.compile_run("pkg-tui", fixture.replace("/* WIDGETS */", widgets).replace("/* TUI */", tui))

    def test_signed_catalog_fetch_cache_reload_and_failure_preservation(self):
        fixture = (ROOT / "tests/host/module_catalog_cache_test.inc").read_text()
        repository = (ROOT / "src/services/solar_os_module_source.inc").read_text()
        cache = (ROOT / "src/services/solar_os_module_catalog_cache.inc").read_text()
        source = (ROOT / "src/services/solar_os_module_packages.c").read_text()
        limits = "\n".join(line for line in source.splitlines() if line.startswith((
            "#define MODULE_CATALOG_MAX_BYTES ", "#define MODULE_SIGNATURE_MAX_BYTES ",
            "#define MODULE_HTTP_TIMEOUT_MS ", "#define MODULE_HTTP_DEADLINE_MS ")))
        join_url = production_functions(source, ("module_join_url",))
        catalog_helpers = production_functions(source, (
            "module_release_url", "module_fetch_body",
            "module_catalog_decode", "solar_os_module_catalog_free"))
        fetch = production_functions(source, ("module_catalog_fetch",))
        code = fixture.replace("/* LIMITS */", limits).replace(
            "/* CACHE */", "\n".join((join_url, repository, catalog_helpers, cache, fetch)))
        self.compile_run("pkg-cache", code, ("-lcrypto",))
        self.compile_run("pkg-cache-p4", '#define CONFIG_IDF_TARGET "esp32p4"\n' + code, ("-lcrypto",))
