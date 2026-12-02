#include "solar_os_email_mime.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "solar_os_memory.h"
#include "solar_os_xml.h"

#define MIME_MAX_DEPTH 12U
#define MIME_RENDER_LIMIT (256U * 1024U)

typedef struct {
    char *data;
    size_t length;
    bool html;
    bool partial;
    char charset[32];
    char encoding[24];
} mime_part_t;

static const char base64_alphabet[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

size_t solar_os_email_base64(const void *input, size_t length, char *output)
{
    const unsigned char *bytes = input;
    size_t used = 0;
    for (size_t i = 0; i < length; i += 3U) {
        const size_t left = length - i;
        unsigned bits = (unsigned)bytes[i] << 16;
        if (left > 1U) bits |= (unsigned)bytes[i + 1U] << 8;
        if (left > 2U) bits |= bytes[i + 2U];
        output[used++] = base64_alphabet[bits >> 18];
        output[used++] = base64_alphabet[(bits >> 12) & 63U];
        output[used++] = left > 1U ? base64_alphabet[(bits >> 6) & 63U] : '=';
        output[used++] = left > 2U ? base64_alphabet[bits & 63U] : '=';
    }
    output[used] = '\0';
    return used;
}

static size_t mime_base64_decode(char *data, size_t length)
{
    unsigned accumulator = 0;
    unsigned bits = 0;
    size_t used = 0;
    for (size_t i = 0; i < length && data[i] != '='; i++) {
        const char *digit = data[i] ? strchr(base64_alphabet, data[i]) : NULL;
        if (!digit) continue;
        accumulator = (accumulator << 6) | (unsigned)(digit - base64_alphabet);
        bits += 6U;
        if (bits >= 8U) {
            bits -= 8U;
            data[used++] = (char)(accumulator >> bits);
        }
    }
    return used;
}

static int mime_hex(unsigned char ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    ch = (unsigned char)tolower(ch);
    return ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : -1;
}

static size_t mime_quoted_decode(char *data, size_t length, bool header)
{
    size_t used = 0;
    for (size_t i = 0; i < length; i++) {
        char ch = data[i];
        if (ch == '=' && i + 1U < length) {
            if (!header && data[i + 1U] == '\n') {
                i++;
                continue;
            }
            if (!header && i + 2U < length && data[i + 1U] == '\r' && data[i + 2U] == '\n') {
                i += 2U;
                continue;
            }
            if (i + 2U < length) {
                const int hi = mime_hex((unsigned char)data[i + 1U]);
                const int lo = mime_hex((unsigned char)data[i + 2U]);
                if (hi >= 0 && lo >= 0) {
                    ch = (char)(hi * 16 + lo);
                    i += 2U;
                }
            }
        } else if (header && ch == '_') {
            ch = ' ';
        }
        data[used++] = ch;
    }
    return used;
}

static const char *mime_line_end(const char *line, const char *end)
{
    const char *newline = memchr(line, '\n', (size_t)(end - line));
    return newline ? newline : end;
}

static size_t mime_line_length(const char *line, const char *end)
{
    return (size_t)(end - line) - (end > line && end[-1] == '\r');
}

static void mime_header_raw(const char *headers, size_t length, const char *name,
                            char *out, size_t capacity)
{
    size_t used = 0;
    const size_t name_len = strlen(name);
    const char *end = headers + length;
    bool collecting = false;
    for (const char *line = headers; line < end;) {
        const char *newline = mime_line_end(line, end);
        const size_t len = mime_line_length(line, newline);
        if (!len) break;
        const char *value = line;
        const char *limit = line + len;
        if (*line != ' ' && *line != '\t') {
            if (collecting) break;
            collecting = len > name_len && line[name_len] == ':' &&
                         strncasecmp(line, name, name_len) == 0;
            value = collecting ? line + name_len + 1U : limit;
        }
        if (collecting) {
            while (value < limit && (*value == ' ' || *value == '\t')) value++;
            while (limit > value && (limit[-1] == ' ' || limit[-1] == '\t')) limit--;
            if (used && value < limit && used + 1U < capacity) out[used++] = ' ';
            while (value < limit && used + 1U < capacity) {
                const unsigned char ch = (unsigned char)*value++;
                out[used++] = ch < 32U || ch == 127U ? ' ' : (char)ch;
            }
        }
        line = newline + (newline < end);
    }
    out[used] = '\0';
}

static bool mime_single_byte(const char *charset)
{
    return !strcasecmp(charset, "iso-8859-1") || !strcasecmp(charset, "latin1") ||
           !strcasecmp(charset, "windows-1252") || !strcasecmp(charset, "cp1252");
}

static size_t mime_utf8(char *out, size_t capacity, const char *text, size_t length,
                        const char *charset, bool header)
{
    static const uint16_t windows1252[] = {
        0x20ac,0xfffd,0x201a,0x0192,0x201e,0x2026,0x2020,0x2021,
        0x02c6,0x2030,0x0160,0x2039,0x0152,0xfffd,0x017d,0xfffd,
        0xfffd,0x2018,0x2019,0x201c,0x201d,0x2022,0x2013,0x2014,
        0x02dc,0x2122,0x0161,0x203a,0x0153,0xfffd,0x017e,0x0178,
    };
    const bool legacy = mime_single_byte(charset);
    const bool windows = !strcasecmp(charset, "windows-1252") || !strcasecmp(charset, "cp1252");
    size_t used = 0;
    for (size_t i = 0; i < length && used + 1U < capacity;) {
        const unsigned char ch = (unsigned char)text[i++];
        if (ch < 0x20U || ch == 0x7fU) {
            if (!header && ch == '\r' && i < length && text[i] == '\n') continue;
            out[used++] = !header && (ch == '\n' || ch == '\r') ? '\n' : ' ';
        } else if (ch < 0x80U) {
            out[used++] = (char)ch;
        } else if (legacy) {
            unsigned code = ch;
            if (ch < 0xa0U) code = windows ? windows1252[ch - 0x80U] : ' ';
            if (code > 0x7ffU && used + 3U < capacity) {
                out[used++] = (char)(0xe0U | (code >> 12));
                out[used++] = (char)(0x80U | ((code >> 6) & 63U));
                out[used++] = (char)(0x80U | (code & 63U));
            } else if (code >= 0x80U && code <= 0x7ffU && used + 2U < capacity) {
                out[used++] = (char)(0xc0U | (code >> 6));
                out[used++] = (char)(0x80U | (code & 63U));
            } else if (code < 0x80U) {
                out[used++] = (char)code;
            } else {
                break;
            }
        } else {
            size_t count = ch >= 0xc2U && ch <= 0xdfU ? 2U :
                           ch >= 0xe0U && ch <= 0xefU ? 3U :
                           ch >= 0xf0U && ch <= 0xf4U ? 4U : 0U;
            bool valid = count && count - 1U <= length - i;
            for (size_t b = 0; valid && b + 1U < count; b++) {
                valid = ((unsigned char)text[i + b] & 0xc0U) == 0x80U;
            }
            if (valid) {
                const unsigned char next = (unsigned char)text[i];
                valid = !(ch == 0xe0U && next < 0xa0U) && !(ch == 0xedU && next >= 0xa0U) &&
                        !(ch == 0xf0U && next < 0x90U) && !(ch == 0xf4U && next >= 0x90U);
            }
            if (valid && ch == 0xc2U && (unsigned char)text[i] < 0xa0U) {
                out[used++] = ' ';
                i++;
            } else if (valid && used + count < capacity) {
                out[used++] = (char)ch;
                memcpy(out + used, text + i, count - 1U);
                used += count - 1U;
                i += count - 1U;
            } else if (!valid) {
                out[used++] = '?';
            } else {
                break;
            }
        }
    }
    out[used] = '\0';
    return used;
}

static const char *mime_encoded_word(const char *p, char out[80], char charset[32], size_t *length)
{
    if (strncmp(p, "=?", 2U)) return NULL;
    const char *separator = strchr(p + 2U, '?');
    if (!separator || separator == p + 2U || separator - p >= 33 ||
        !separator[1] || separator[2] != '?') return NULL;
    const char kind = (char)tolower((unsigned char)separator[1]);
    const char *start = separator + 3U;
    const char *end = strstr(start, "?=");
    if (!end || end - start >= 80 || (kind != 'b' && kind != 'q')) return NULL;
    const size_t charset_length = (size_t)(separator - p - 2);
    memcpy(charset, p + 2U, charset_length);
    charset[charset_length] = '\0';
    const size_t encoded_length = (size_t)(end - start);
    memcpy(out, start, encoded_length);
    *length = kind == 'b' ? mime_base64_decode(out, encoded_length) :
                           mime_quoted_decode(out, encoded_length, true);
    return end + 2U;
}

void solar_os_email_header(const char *headers, size_t length, const char *name,
                           char *out, size_t capacity)
{
    char raw[1024];
    mime_header_raw(headers, length, name, raw, sizeof(raw));
    size_t used = 0;
    bool previous_encoded = false;
    for (const char *p = raw; *p; ) {
        const char *word = p;
        if (previous_encoded) while (*word == ' ') word++;
        char decoded[80];
        char charset[32];
        size_t decoded_length;
        const char *next = mime_encoded_word(word, decoded, charset, &decoded_length);
        if (next) {
            used += mime_utf8(out + used, capacity - used, decoded, decoded_length, charset, true);
            previous_encoded = true;
        } else {
            next = *p == '=' ? strstr(p + 1U, "=?") : strstr(p, "=?");
            if (!next) next = p + strlen(p);
            used += mime_utf8(out + used, capacity - used, p, (size_t)(next - p), "", true);
            previous_encoded = false;
        }
        p = next;
    }
    out[used] = '\0';
}

static void mime_parameter(const char *header, const char *name, char *out, size_t capacity)
{
    const size_t name_len = strlen(name);
    out[0] = '\0';
    const char *p = strchr(header, ';');
    while (p && *p) {
        do { p++; } while (*p == ' ' || *p == '\t');
        const char *key = p;
        while (*p && *p != '=' && *p != ';' && !isspace((unsigned char)*p)) p++;
        const bool matches = (size_t)(p - key) == name_len && !strncasecmp(key, name, name_len);
        while (isspace((unsigned char)*p)) p++;
        if (*p != '=') {
            if (*p != ';') p = strchr(p, ';');
            continue;
        }
        do { p++; } while (isspace((unsigned char)*p));
        const bool quoted = *p == '"';
        if (quoted) p++;
        size_t used = 0;
        while (*p && (quoted ? *p != '"' : *p != ';' && !isspace((unsigned char)*p))) {
            if (quoted && *p == '\\' && p[1]) p++;
            if (matches && used + 1U < capacity) out[used++] = *p;
            p++;
        }
        if (matches) {
            out[used] = '\0';
            return;
        }
        p = strchr(p, ';');
    }
}

static bool mime_token(const char *text, const char *token)
{
    const size_t length = strlen(token);
    return !strncasecmp(text, token, length) &&
           (text[length] == '\0' || text[length] == ';' || isspace((unsigned char)text[length]));
}

static int mime_boundary(const char *line, size_t length, const char *boundary, size_t boundary_len)
{
    if (length < boundary_len + 2U || line[0] != '-' || line[1] != '-' ||
        memcmp(line + 2U, boundary, boundary_len)) return 0;
    size_t used = boundary_len + 2U;
    const bool closing = length - used >= 2U && line[used] == '-' && line[used + 1U] == '-';
    if (closing) used += 2U;
    while (used < length && (line[used] == ' ' || line[used] == '\t')) used++;
    return used == length ? (closing ? 2 : 1) : 0;
}

static mime_part_t mime_select(char *data, char *end, bool partial, unsigned depth);

static mime_part_t mime_multipart(char *data, char *end, bool partial, const char *type,
                                  const char *boundary, unsigned depth)
{
    const bool alternative = mime_token(type, "multipart/alternative");
    const size_t boundary_len = strlen(boundary);
    mime_part_t selected = {0};
    char *part = NULL;
    for (char *line = data; line <= end;) {
        char *newline = (char *)mime_line_end(line, end);
        const int delimiter = mime_boundary(line, mime_line_length(line, newline), boundary, boundary_len);
        if (part && (delimiter || line == end)) {
            char *limit = line;
            const bool incomplete = line == end && partial;
            if (delimiter && limit > part && limit[-1] == '\n') limit--;
            if (delimiter && limit > part && limit[-1] == '\r') limit--;
            const mime_part_t candidate = mime_select(part, limit, incomplete, depth + 1U);
            if (candidate.data && (!selected.data ||
                (alternative && (candidate.html || !selected.html) && !candidate.partial))) {
                selected = candidate;
            }
            if (selected.data && !alternative) return selected;
        }
        if (delimiter == 2 || line == end) break;
        char *next = newline + (newline < end);
        if (delimiter) part = next;
        line = next;
    }
    return selected;
}

static mime_part_t mime_select(char *data, char *end, bool partial, unsigned depth)
{
    mime_part_t result = {0};
    if (depth >= MIME_MAX_DEPTH) return result;
    char *body = data;
    bool blank = false;
    while (body < end && !blank) {
        char *newline = (char *)mime_line_end(body, end);
        blank = mime_line_length(body, newline) == 0;
        body = newline + (newline < end);
    }
    if (!blank) return result;
    const size_t headers = (size_t)(body - data);
    char type[320];
    char disposition[128];
    mime_header_raw(data, headers, "Content-Type", type, sizeof(type));
    mime_header_raw(data, headers, "Content-Disposition", disposition, sizeof(disposition));
    if (mime_token(disposition, "attachment")) return result;
    if (!strncasecmp(type, "multipart/", 10U)) {
        char boundary[72];
        mime_parameter(type, "boundary", boundary, sizeof(boundary));
        return *boundary ? mime_multipart(body, end, partial, type, boundary, depth) : result;
    }
    result.html = mime_token(type, "text/html");
    if (*type && !result.html && !mime_token(type, "text/plain")) return result;
    char filename[8];
    mime_parameter(disposition, "filename", filename, sizeof(filename));
    if (!*filename) mime_parameter(disposition, "filename*", filename, sizeof(filename));
    if (!*filename) mime_parameter(type, "name", filename, sizeof(filename));
    if (*filename) return result;
    result.data = body;
    result.length = (size_t)(end - body);
    result.partial = partial;
    mime_parameter(type, "charset", result.charset, sizeof(result.charset));
    mime_header_raw(data, headers, "Content-Transfer-Encoding", result.encoding, sizeof(result.encoding));
    return result;
}

typedef struct {
    char *text;
    size_t used;
    size_t capacity;
    bool limited;
    bool space;
} mime_html_t;

static void mime_html_add(mime_html_t *out, const char *text, size_t length)
{
    if (length >= out->capacity - out->used) {
        out->limited = true;
        return;
    }
    if (out->limited) return;
    memcpy(out->text + out->used, text, length);
    out->used += length;
}

static void mime_html_gap(mime_html_t *out, size_t lines)
{
    out->space = false;
    if (!out->used) return;
    size_t tail = 0;
    while (tail < out->used && out->text[out->used - 1U - tail] == '\n' && tail < lines) tail++;
    for (; tail < lines; tail++) mime_html_add(out, "\n", 1U);
}

static const char *mime_html_tag_end(const char *p, const char *end)
{
    char quote = '\0';
    for (; p < end; p++) {
        if (quote) {
            if (*p == quote) quote = '\0';
        } else if (*p == '\'' || *p == '"') {
            quote = *p;
        } else if (*p == '>') {
            return p + 1U;
        }
    }
    return end;
}

static const char *mime_html_skip(const char *p, const char *end, const char *tag)
{
    const size_t length = strlen(tag);
    for (; p < end; p++) {
        if ((size_t)(end - p) > length + 2U && p[0] == '<' && p[1] == '/' &&
            !strncasecmp(p + 2U, tag, length) &&
            (p[length + 2U] == '>' || isspace((unsigned char)p[length + 2U]))) {
            return mime_html_tag_end(p + 2U + length, end);
        }
    }
    return end;
}

static void mime_html_link(mime_html_t *out, const char *p, const char *end)
{
    while (p < end && *p != '>') {
        while (p < end && isspace((unsigned char)*p)) p++;
        const char *key = p;
        while (p < end && *p != '=' && *p != '>' && !isspace((unsigned char)*p)) p++;
        const bool href = p - key == 4 && !strncasecmp(key, "href", 4U);
        while (p < end && isspace((unsigned char)*p)) p++;
        if (p == end || *p != '=') continue;
        do { p++; } while (p < end && isspace((unsigned char)*p));
        if (p == end) return;
        const char quote = *p == '"' || *p == '\'' ? *p++ : '\0';
        const char *value = p;
        while (p < end && (quote ? *p != quote : *p != '>' && !isspace((unsigned char)*p))) p++;
        if (href) {
            const size_t length = (size_t)(p - value);
            char decoded[256];
            if (length < sizeof(decoded) &&
                solar_os_xml_decode_entities(value, length, decoded, sizeof(decoded)) == ESP_OK &&
                (!strncasecmp(decoded, "https://", 8U) || !strncasecmp(decoded, "http://", 7U) ||
                 !strncasecmp(decoded, "mailto:", 7U))) {
                char clean[sizeof(decoded)];
                mime_utf8(clean, sizeof(clean), decoded, strlen(decoded), "", true);
                mime_html_add(out, " <", 2U);
                mime_html_add(out, clean, strlen(clean));
                mime_html_add(out, "> ", 2U);
            }
            return;
        }
        if (quote && p < end) p++;
    }
}

static void mime_render_html(const char *source, mime_html_t *out)
{
    const char *end = source + strlen(source);
    bool pre = false;
    const char *link = NULL;
    const char *link_end = NULL;
    for (const char *p = source; p < end && !out->limited;) {
        if (*p == '<' && p + 1U < end &&
            (isalpha((unsigned char)p[1]) || p[1] == '/' || p[1] == '!')) {
            if (!strncmp(p, "<!--", 4U)) {
                const char *close = strstr(p + 4U, "-->");
                p = close ? close + 3U : end;
                continue;
            }
            const bool closing = p[1] == '/';
            const char *name = p + 1U + closing;
            const char *attributes = name;
            while (attributes < end && (isalnum((unsigned char)*attributes) || *attributes == '-')) attributes++;
            const size_t length = (size_t)(attributes - name);
            char tag[16] = {0};
            if (length < sizeof(tag)) {
                for (size_t i = 0; i < length; i++) tag[i] = (char)tolower((unsigned char)name[i]);
            }
            p = mime_html_tag_end(attributes, end);
            if (!closing && (!strcmp(tag, "head") || !strcmp(tag, "script") ||
                !strcmp(tag, "style") || !strcmp(tag, "template") || !strcmp(tag, "iframe"))) {
                p = mime_html_skip(p, end, tag);
            } else if (!strcmp(tag, "a")) {
                if (closing && link) mime_html_link(out, link, link_end);
                link = closing ? NULL : attributes;
                link_end = p;
            } else if (!strcmp(tag, "li")) {
                mime_html_gap(out, 1U);
                if (!closing) mime_html_add(out, "- ", 2U);
            } else if (!strcmp(tag, "td") || !strcmp(tag, "th")) {
                if (closing) out->space = true;
            } else if (!strcmp(tag, "br")) {
                if (out->used) mime_html_add(out, "\n", 1U);
                out->space = false;
            } else if (!strcmp(tag, "tr") || !strcmp(tag, "div")) {
                mime_html_gap(out, 1U);
            } else if (!strcmp(tag, "p") || !strcmp(tag, "section") || !strcmp(tag, "table") ||
                       !strcmp(tag, "ul") || !strcmp(tag, "ol") || !strcmp(tag, "blockquote") ||
                       !strcmp(tag, "pre") || (length == 2U && tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6')) {
                mime_html_gap(out, 2U);
                if (!strcmp(tag, "pre")) pre = !closing;
                if (!closing && !strcmp(tag, "blockquote")) mime_html_add(out, "> ", 2U);
            }
            continue;
        }

        char entity[20];
        const char *text = p++;
        size_t length = 1U;
        if (*text == '&') {
            const size_t available = (size_t)(end - text);
            const char *semi = memchr(text, ';', available < 18U ? available : 18U);
            if (semi && solar_os_xml_decode_entities(text, (size_t)(semi - text) + 1U,
                entity, sizeof(entity)) == ESP_OK) {
                p = semi + 1U;
                text = entity;
                length = strlen(entity);
            }
        } else {
            while (p < end && ((unsigned char)*p & 0xc0U) == 0x80U) p++;
            length = (size_t)(p - text);
        }
        const unsigned char ch = (unsigned char)*text;
        if (!pre && length == 1U && isspace(ch)) {
            out->space = out->used && out->text[out->used - 1U] != '\n';
        } else if (ch >= 32U || (pre && ch == '\n')) {
            if (out->space) mime_html_add(out, " ", 1U);
            out->space = false;
            if (!(length == 2U && ch == 0xc2U && (unsigned char)text[1] < 0xa0U)) {
                mime_html_add(out, text, length);
            }
        }
    }
    while (out->used && isspace((unsigned char)out->text[out->used - 1U])) out->used--;
    out->text[out->used] = '\0';
}

esp_err_t solar_os_email_mime_render(char *raw, size_t length, bool partial,
                                     solar_os_email_body_t *body)
{
    mime_part_t part = mime_select(raw, raw + length, partial, 0U);
    if (!part.data) return partial ? ESP_ERR_INVALID_SIZE : ESP_ERR_NOT_SUPPORTED;
    if (!strcasecmp(part.encoding, "base64")) part.length = mime_base64_decode(part.data, part.length);
    else if (!strcasecmp(part.encoding, "quoted-printable")) part.length = mime_quoted_decode(part.data, part.length, false);
    else if (*part.encoding && strcasecmp(part.encoding, "7bit") &&
             strcasecmp(part.encoding, "8bit") && strcasecmp(part.encoding, "binary")) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    const size_t capacity = part.length * (mime_single_byte(part.charset) ? 3U : 1U) + 1U;
    char *text = solar_os_memory_alloc(capacity, SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "email.text");
    if (!text) return ESP_ERR_NO_MEM;
    size_t used = mime_utf8(text, capacity, part.data, part.length, part.charset, false);
    if (part.html) {
        size_t output_capacity = used * 2U + 1U;
        if (output_capacity > MIME_RENDER_LIMIT + 1U) output_capacity = MIME_RENDER_LIMIT + 1U;
        mime_html_t output = {
            .text = solar_os_memory_alloc(output_capacity, SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "email.html"),
            .capacity = output_capacity,
        };
        if (!output.text) {
            solar_os_memory_free(text);
            return ESP_ERR_NO_MEM;
        }
        mime_render_html(text, &output);
        solar_os_memory_free(text);
        text = output.text;
        used = output.used;
        part.partial |= output.limited;
    }
    body->text = text;
    body->length = used;
    body->partial = part.partial;
    body->html = part.html;
    return ESP_OK;
}
