#include "solar_os_shell_line.h"
#include "solar_os_native_client_ui_utf8.h"

#include <string.h>

static size_t shell_line_read_character(const char *text, size_t index, size_t text_len,
                                          bool paste, char normalized[4], size_t *written)
{
    const uint8_t value = (uint8_t)text[index];
    *written = 0;

    if (paste && value == '\n' && index > 0 && text[index - 1] == '\r') {
        return 1;
    }
    if (paste && (value == '\r' || value == '\n' || value == '\t')) {
        normalized[0] = ' ';
        *written = 1;
        return 1;
    }
    uint32_t codepoint;
    const size_t bytes = solar_os_ui_utf8_decode_n(text + index, text_len - index, &codepoint);
    if (bytes > 1 || (value < 0x80U && (!paste || (value >= 0x20U && value <= 0x7eU)))) {
        memcpy(normalized, text + index, bytes);
        *written = bytes;
        return bytes;
    }
    if (value >= 0xa0U || (!paste && value >= 0x80U)) {
        /* Older shell history and clipboard entries can contain Latin-1. */
        *written = solar_os_ui_utf8_encode(value, normalized);
    }
    return 1;
}

size_t solar_os_shell_line_copy(char *line, size_t capacity, const char *text)
{
    const size_t text_len = text != NULL ? strlen(text) : 0;
    size_t written = 0;
    for (size_t i = 0; i < text_len;) {
        char normalized[4];
        size_t bytes;
        i += shell_line_read_character(text, i, text_len, false, normalized, &bytes);
        if (bytes >= capacity - written) {
            break;
        }
        memcpy(line + written, normalized, bytes);
        written += bytes;
    }
    if (capacity > 0) {
        line[written] = '\0';
    }
    return written;
}

size_t solar_os_shell_line_paste(char *line,
                                 size_t capacity,
                                 size_t *length,
                                 size_t *cursor,
                                 const char *text,
                                 size_t text_len)
{
    if (line == NULL || capacity == 0 || length == NULL || cursor == NULL ||
        text == NULL || *length >= capacity || *cursor > *length) {
        return 0;
    }

    const size_t available = capacity - *length - 1U;
    size_t insert_len = 0;
    size_t prefix_len = 0;
    while (prefix_len < text_len && insert_len < available) {
        char normalized[4];
        size_t bytes;
        const size_t consumed = shell_line_read_character(text, prefix_len, text_len, true, normalized, &bytes);
        if (bytes > available - insert_len) {
            break;
        }
        prefix_len += consumed;
        insert_len += bytes;
    }
    if (insert_len == 0) {
        return 0;
    }

    memmove(&line[*cursor + insert_len],
            &line[*cursor],
            *length - *cursor + 1U);

    size_t written = 0;
    for (size_t i = 0; i < prefix_len;) {
        char normalized[4];
        size_t bytes;
        i += shell_line_read_character(text, i, prefix_len, true, normalized, &bytes);
        memcpy(line + *cursor + written, normalized, bytes);
        written += bytes;
    }

    *cursor += written;
    *length += written;
    return written;
}
