#!/usr/bin/env python3
"""Keep ELF virtual bounds exact and route resident images through host policy."""
import argparse
from pathlib import Path

OLD = "elf->sec[ELF_SEC_TEXT].size    = ELF_ALIGN(shdr[i].size, 4);"
NEW = "elf->sec[ELF_SEC_TEXT].size    = shdr[i].size; /* Virtual bounds exclude padding. */"


def patch(component: Path):
    source = component / "src/esp_elf.c"
    text = source.read_text(encoding="utf-8")
    if NEW not in text:
        if text.count(OLD) != 1:
            raise ValueError("ELF loader source changed; review the text-bound overlay")
        source.write_text(text.replace(OLD, NEW), encoding="utf-8")
    adapter = component / "src/esp_elf_adapter.c"
    if adapter.exists():
        text = adapter.read_text(encoding="utf-8")
        old = "    return heap_caps_malloc(n, caps);"
        new = """#ifdef CONFIG_ELF_LOADER_LOAD_PSRAM
    extern void *solar_os_memory_elf_alloc(size_t bytes);
    (void)caps;
    return solar_os_memory_elf_alloc(n);
#else
    return heap_caps_malloc(n, caps);
#endif"""
        if new not in text:
            if text.count(old) != 1:
                raise ValueError("ELF loader source changed; review the resident allocation overlay")
            text = text.replace(old, new)
        # P4 has a unified executable PSRAM address range and a different
        # Cache_WriteBack_All ROM signature than S3. Use IDF's ranged API.
        if 'int IRAM_ATTR esp_elf_arch_flush(esp_elf_t *elf)' in text:
            include_old = '#if CONFIG_IDF_TARGET_ESP32S3 && ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 2, 0)\n#include "esp_cache.h"'
            include_new = '#if CONFIG_IDF_TARGET_ESP32P4 || (CONFIG_IDF_TARGET_ESP32S3 && ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 2, 0))\n#include "esp_cache.h"'
            if include_new not in text:
                if text.count(include_old) != 1:
                    raise ValueError("ELF loader source changed; review the cache header overlay")
                text = text.replace(include_old, include_new)
            flush_old = '#if CONFIG_IDF_TARGET_ESP32S3 && ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 2, 0)\n    esp_elf_sec_t *text'
            flush_new = """#if CONFIG_IDF_TARGET_ESP32P4
    const uintptr_t start = (uintptr_t)elf->psegment;
    const size_t size = heap_caps_get_allocated_size(elf->psegment);
    const uintptr_t line_mask = CONFIG_CACHE_L2_CACHE_LINE_SIZE - 1U;
    const uintptr_t begin = start & ~line_mask;
    const uintptr_t end = ELF_ALIGN(start + size, line_mask + 1U);
    if (!size || esp_cache_msync((void *)begin, end - begin,
                                 ESP_CACHE_MSYNC_FLAG_DIR_C2M) != ESP_OK ||
        esp_cache_msync((void *)begin, end - begin, ESP_CACHE_MSYNC_FLAG_DIR_M2C |
                        ESP_CACHE_MSYNC_FLAG_TYPE_INST) != ESP_OK) {
        return -EIO;
    }
#elif CONFIG_IDF_TARGET_ESP32S3 && ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 2, 0)
    esp_elf_sec_t *text"""
            if flush_new not in text:
                if text.count(flush_old) != 1:
                    raise ValueError("ELF loader source changed; review the P4 cache overlay")
                text = text.replace(flush_old, flush_new)
        adapter.write_text(text, encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("component", type=Path)
    patch(parser.parse_args().component)
