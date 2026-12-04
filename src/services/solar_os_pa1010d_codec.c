#include "solar_os_pa1010d_codec.h"

#include <stdio.h>
#include <string.h>

uint8_t solar_os_pa1010d_checksum(const char *body)
{
    uint8_t sum = 0;
    for (const char *p = body; p != NULL && *p != '\0'; p++) {
        sum ^= (uint8_t)*p;
    }
    return sum;
}

size_t solar_os_pa1010d_sentence(char *out, size_t out_len, const char *body)
{
    if (out == NULL || body == NULL || body[0] == '\0' ||
        strchr(body, '$') != NULL || strchr(body, '*') != NULL) {
        return 0;
    }
    const size_t body_len = strlen(body);
    /* '$' + body + '*' + 2 hex digits + CR LF + NUL */
    if (body_len > out_len || out_len - body_len < 7U) {
        return 0;
    }
    const int written = snprintf(out, out_len, "$%s*%02X\r\n", body, solar_os_pa1010d_checksum(body));
    return written > 0 && (size_t)written < out_len ? (size_t)written : 0U;
}

size_t solar_os_pa1010d_strip_filler(uint8_t *data, size_t len, uint8_t *last_byte)
{
    uint8_t last = last_byte != NULL ? *last_byte : 0U;
    size_t count = 0;
    for (size_t i = 0; data != NULL && i < len; i++) {
        const uint8_t byte = data[i];
        if (byte != 0x0aU || last == 0x0dU) {
            data[count++] = byte;
        }
        last = byte;
    }
    if (last_byte != NULL) {
        *last_byte = last;
    }
    return count;
}
