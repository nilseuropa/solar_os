#include <string.h>

#include "solar_os_memory.h"
#include "solar_os_zip.h"

/* In-memory EPUB archive members exercise the production EPUB, XML, HTML
 * and document parsers without requiring the ESP ROM ZIP decompressor. */
esp_err_t solar_os_zip_read_file(const char *archive, const char *entry, size_t max_len,
                                 uint8_t **data, size_t *bytes)
{
    *data = NULL;
    *bytes = 0;
    if (strcmp(archive, "/test-book.epub")) return ESP_ERR_NOT_FOUND;
    const char *source = NULL;
    if (!strcmp(entry, "META-INF/container.xml")) {
        source = "<container><rootfiles><rootfile full-path=\"book/content.opf\"/></rootfiles></container>";
    } else if (!strcmp(entry, "book/content.opf")) {
        source = "<package><metadata><title>Test book</title></metadata><manifest>"
            "<item id=\"one\" href=\"one.xhtml\" media-type=\"application/xhtml+xml\"/>"
            "<item id=\"two\" href=\"two.xhtml\" media-type=\"application/xhtml+xml\"/>"
            "</manifest><spine><itemref idref=\"two\"/><itemref idref=\"one\"/></spine></package>";
    } else if (!strcmp(entry, "book/one.xhtml")) {
        source = "<html><body><p>Second chapter.</p></body></html>";
    } else if (!strcmp(entry, "book/two.xhtml")) {
        source = "<html><body><p>First <b>chapter.</b></p></body></html>";
    }
    if (!source) return ESP_ERR_NOT_FOUND;
    size_t size = strlen(source);
    if (size > max_len) return ESP_ERR_INVALID_SIZE;
    *data = solar_os_memory_alloc(size + 1, SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "test.epub");
    if (!*data) return ESP_ERR_NO_MEM;
    memcpy(*data, source, size + 1);
    *bytes = size;
    return ESP_OK;
}

void solar_os_zip_free(uint8_t *data)
{
    solar_os_memory_free(data);
}
