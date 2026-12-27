from pathlib import Path
import subprocess
import tempfile
import unittest
from host_cc import host_sanitizer_flags, host_section_gc_flags

ROOT = Path(__file__).resolve().parents[1]


class MemoryPolicyTest(unittest.TestCase):
    def test_mixed_heaps_reallocation_and_reclamation(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "freertos").mkdir()
            (root / "freertos/idf_additions.h").write_text(
                '#include <stdint.h>\nextern int test_low_stack;\n'
                'static inline uint8_t *pxTaskGetStackStart(void *task) { (void)task; return test_low_stack ? 0 : (uint8_t *)1; }\n')
            (root / "esp_private").mkdir()
            (root / "esp_private/cache_utils.h").write_text(
                '#include <stdbool.h>\nextern int test_cache_disabled;\n'
                'static inline bool spi_flash_cache_enabled(void) { return !test_cache_disabled; }\n')
            (root / "freertos/portmacro.h").write_text(
                '#include "freertos/FreeRTOS.h"\nextern int test_isr;\n#define xPortInIsrContext() test_isr\n')
            (root / "esp_attr.h").write_text("#define IRAM_ATTR\n")
            (root / "sdkconfig.h").write_text(
                '#define CONFIG_SPIRAM_USE_MALLOC 1\n'
                '#ifndef CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL\n'
                '#define CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL 0\n#endif\n')
            (root / "esp_memory_utils.h").write_text(
                "#include <stdbool.h>\nbool esp_ptr_external_ram(const void *);\n")
            (root / "solar_os_log.h").write_text(
                "void test_log(const char *, const char *, ...);\n"
                "#define SOLAR_OS_LOGW(tag, ...) test_log(tag, __VA_ARGS__)\n")
            (root / "esp_heap_caps.h").write_text("""
#pragma once
#include <stddef.h>
#include <stdint.h>
#define MALLOC_CAP_SPIRAM 1U
#define MALLOC_CAP_8BIT 2U
#define MALLOC_CAP_INTERNAL 4U
#define MALLOC_CAP_DMA 8U
void *heap_caps_malloc(size_t, uint32_t);
void *heap_caps_calloc(size_t, size_t, uint32_t);
void *heap_caps_aligned_alloc(size_t, size_t, uint32_t);
void *heap_caps_realloc(void *, size_t, uint32_t);
void heap_caps_free(void *);
size_t heap_caps_get_allocated_size(const void *);
size_t heap_caps_get_total_size(uint32_t);
size_t heap_caps_get_free_size(uint32_t);
size_t heap_caps_get_largest_free_block(uint32_t);
size_t heap_caps_get_minimum_free_size(uint32_t);
size_t strlcpy(char *, const char *, size_t);
""")
            # Compile the production service against the mock SDK headers.
            # Relocating its text lets quoted SDK/log includes resolve here.
            (root / "memory.c").write_text(
                (ROOT / "src/services/solar_os_memory.c").read_text())
            binary = root / "policy"
            compile_command = [
                "cc", *host_sanitizer_flags(), "-std=c11", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
                "-DSOLAR_OS_PACKAGE_CORE_RUNTIME=1",
                "-I" + tmp, "-I" + str(ROOT / "tests/host"),
                "-I" + str(ROOT / "include"),
                "-I" + str(ROOT / "src"), "-I" + str(ROOT / "src/services"),
                str(ROOT / "tests/host/memory_policy_test.c"),
                str(root / "memory.c"),
                str(ROOT / "src/services/solar_os_memory_arena.c"),
                str(ROOT / "src/services/solar_os_native_handles.c"),
                str(ROOT / "src/services/solar_os_native_memory_reclaimer.c"),
                str(ROOT / "src/services/solar_os_native_media.c"),
                "-o", str(binary),
            ]
            for internal_limit in (0, 256):
                subprocess.run(compile_command + [
                    f"-DCONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL={internal_limit}",
                ], check=True)
                subprocess.run([str(binary)], check=True)
                subprocess.run([str(binary), "no-psram"], check=True)
