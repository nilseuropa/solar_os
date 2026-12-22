/* Plumb core: message grammar, path resolution, encoding, routing tables,
 * resolver and log. See solar_os_plumb.h and doc/design/plumb.md. */

#include "solar_os_plumb.h"

#if defined(__has_include)
#if __has_include("esp_log.h")
#include "esp_log.h"
#define PLUMB_HAS_ESP_LOG 1
#endif
#endif


#include <stdio.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Shared helpers                                                      */

static bool plumb_char_is_lower_alnum_dash(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
}

static bool plumb_key_char_valid(char c, bool first)
{
    if (first) {
        return c >= 'a' && c <= 'z';
    }
    return plumb_char_is_lower_alnum_dash(c);
}

static bool plumb_range_is(const char *text, size_t length, const char *literal)
{
    const size_t literal_length = strlen(literal);
    return length == literal_length && memcmp(text, literal, length) == 0;
}

static bool plumb_key_is(const solar_os_plumb_header_t *header,
    const char *literal)
{
    return plumb_range_is(header->key, header->key_len, literal);
}

bool solar_os_plumb_key_is_transport(const char *key, size_t length)
{
    static const char *const transport[] = {
        "to", "src", "id", "wdir", "focus",
    };
    if (key == NULL) {
        return false;
    }
    for (size_t i = 0; i < sizeof(transport) / sizeof(transport[0]); i++) {
        if (plumb_range_is(key, length, transport[i])) {
            return true;
        }
    }
    return false;
}

bool solar_os_plumb_key_is_reserved(const char *key, size_t length)
{
    static const char *const reserved[] = {
        "path", "cursor", "line", "col", "page", "mode",
    };
    if (key == NULL) {
        return false;
    }
    for (size_t i = 0; i < sizeof(reserved) / sizeof(reserved[0]); i++) {
        if (plumb_range_is(key, length, reserved[i])) {
            return true;
        }
    }
    return false;
}

bool solar_os_plumb_sender_valid(const char *name)
{
    if (name == NULL) {
        return false;
    }
    const size_t length = strlen(name);
    if (length == 0 || length > SOLAR_OS_PLUMB_SENDER_MAX) {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        if (!plumb_char_is_lower_alnum_dash(name[i])) {
            return false;
        }
    }
    return true;
}

bool solar_os_plumb_target_valid(const char *name, size_t length)
{
    if (name == NULL || length == 0 || length > SOLAR_OS_PLUMB_TARGET_MAX) {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        if (!plumb_char_is_lower_alnum_dash(name[i])) {
            return false;
        }
    }
    return true;
}

bool solar_os_plumb_nonce_valid(const char *value, size_t length)
{
    if (value == NULL || length == 0 || length > SOLAR_OS_PLUMB_ID_MAX) {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        const char c = value[i];
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

const char *solar_os_plumb_verdict_name(solar_os_plumb_verdict_t verdict)
{
    switch (verdict) {
    case SOLAR_OS_PLUMB_DELIVERED:
        return "delivered";
    case SOLAR_OS_PLUMB_SUPERSEDED:
        return "superseded";
    case SOLAR_OS_PLUMB_DROPPED_UNRESOLVABLE:
        return "dropped-unresolvable";
    case SOLAR_OS_PLUMB_DROPPED_MALFORMED:
        return "dropped-malformed";
    case SOLAR_OS_PLUMB_DROPPED_BUSY:
        return "dropped-busy";
    case SOLAR_OS_PLUMB_DROPPED_FAILED:
        return "dropped-failed";
    default:
        return "dropped-failed";
    }
}

/* ------------------------------------------------------------------ */
/* UTF-8 validation                                                    */

static bool plumb_utf8_valid(const char *data, size_t length)
{
    size_t i = 0;
    while (i < length) {
        const unsigned char c = (unsigned char)data[i];
        if (c < 0x80) {
            i++;
            continue;
        }
        size_t continuation = 0;
        uint32_t codepoint = 0;
        if (c >= 0xc2 && c <= 0xdf) {
            continuation = 1;
            codepoint = c & 0x1f;
        } else if (c >= 0xe0 && c <= 0xef) {
            continuation = 2;
            codepoint = c & 0x0f;
        } else if (c >= 0xf0 && c <= 0xf4) {
            continuation = 3;
            codepoint = c & 0x07;
        } else {
            return false; /* continuation byte, overlong, or surrogate */
        }
        if (i + continuation >= length) {
            return false;
        }
        for (size_t j = 1; j <= continuation; j++) {
            const unsigned char cc = (unsigned char)data[i + j];
            if ((cc & 0xc0) != 0x80) {
                return false;
            }
            codepoint = (codepoint << 6) | (cc & 0x3f);
        }
        if (codepoint > 0x10ffff ||
            (codepoint >= 0xd800 && codepoint <= 0xdfff) ||
            (continuation == 1 && codepoint < 0x80) ||
            (continuation == 2 && codepoint < 0x800) ||
            (continuation == 3 && codepoint < 0x10000)) {
            return false;
        }
        i += continuation + 1;
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* Message grammar                                                     */

static bool plumb_decimal_valid(const char *value, size_t length, bool allow_zero)
{
    if (length == 0 || length > 9) {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        if (value[i] < '0' || value[i] > '9') {
            return false;
        }
    }
    if (!allow_zero && length == 1 && value[0] == '0') {
        return false;
    }
    return true;
}

solar_os_plumb_parse_status_t solar_os_plumb_parse(const char *data,
    size_t length, solar_os_plumb_message_t *message)
{
    if (data == NULL || message == NULL) {
        return SOLAR_OS_PLUMB_PARSE_EMPTY;
    }
    memset(message, 0, sizeof(*message));
    if (length == 0) {
        return SOLAR_OS_PLUMB_PARSE_EMPTY;
    }
    if (length > SOLAR_OS_PLUMB_MESSAGE_MAX) {
        return SOLAR_OS_PLUMB_PARSE_TOO_LONG;
    }
    if (!plumb_utf8_valid(data, length)) {
        return SOLAR_OS_PLUMB_PARSE_UTF8;
    }

    memcpy(message->text, data, length);
    message->text[length] = '\0';
    message->length = length;

    const char *cursor = message->text;
    const char *end = message->text + length;
    bool header_done = false;
    bool seen_line = false;
    bool has_cursor = false;
    bool has_line = false;
    bool has_col = false;

    while (cursor < end && !header_done) {
        const char *newline = memchr(cursor, '\n', (size_t)(end - cursor));
        const char *line_end = newline != NULL ? newline : end;
        size_t line_length = (size_t)(line_end - cursor);
        if (line_length > 0 && line_end[-1] == '\r') {
            line_length--;
        }
        const char *content_end = cursor + line_length;
        seen_line = true;

        if (line_length == 0) {
            header_done = true;
            message->body = newline != NULL ? line_end + 1 : end;
            message->body_len = (size_t)(end - message->body);
            break;
        }

        const char *colon = memchr(cursor, ':', line_length);
        if (colon == NULL) {
            return SOLAR_OS_PLUMB_PARSE_NO_COLON;
        }
        const size_t key_len = (size_t)(colon - cursor);
        if (key_len == 0) {
            return SOLAR_OS_PLUMB_PARSE_KEY_GRAMMAR;
        }
        if (key_len > SOLAR_OS_PLUMB_KEY_MAX) {
            return SOLAR_OS_PLUMB_PARSE_KEY_LONG;
        }
        for (size_t i = 0; i < key_len; i++) {
            if (!plumb_key_char_valid(cursor[i], i == 0)) {
                return SOLAR_OS_PLUMB_PARSE_KEY_GRAMMAR;
            }
        }

        const char *value = colon + 1;
        size_t value_len = (size_t)(content_end - value);
        while (value_len > 0 &&
               (value[0] == ' ' || value[0] == '\t')) {
            value++;
            value_len--;
        }
        while (value_len > 0 &&
               (value[value_len - 1] == ' ' || value[value_len - 1] == '\t')) {
            value_len--;
        }
        if (value_len > SOLAR_OS_PLUMB_VALUE_MAX) {
            return SOLAR_OS_PLUMB_PARSE_VALUE_LONG;
        }
        for (size_t i = 0; i < value_len; i++) {
            const unsigned char c = (unsigned char)value[i];
            if (c <= 0x1f || c == 0x7f) {
                return SOLAR_OS_PLUMB_PARSE_VALUE_CHAR;
            }
        }

        for (size_t i = 0; i < message->header_count; i++) {
            if (message->headers[i].key_len == key_len &&
                memcmp(message->headers[i].key, cursor, key_len) == 0) {
                return SOLAR_OS_PLUMB_PARSE_DUPLICATE;
            }
        }
        if (message->header_count >= SOLAR_OS_PLUMB_HEADER_MAX) {
            return SOLAR_OS_PLUMB_PARSE_TOO_MANY_HEADERS;
        }

        /* Value-level semantics. */
        if (plumb_range_is(cursor, key_len, "id") &&
            !solar_os_plumb_nonce_valid(value, value_len)) {
            return SOLAR_OS_PLUMB_PARSE_ID;
        }
        if ((plumb_range_is(cursor, key_len, "cursor") ||
             plumb_range_is(cursor, key_len, "line") ||
             plumb_range_is(cursor, key_len, "col") ||
             plumb_range_is(cursor, key_len, "page")) &&
            !plumb_decimal_valid(value, value_len, true)) {
            return SOLAR_OS_PLUMB_PARSE_NUMBER;
        }
        if ((plumb_range_is(cursor, key_len, "line") ||
             plumb_range_is(cursor, key_len, "col")) &&
            value_len == 1 && value[0] == '0') {
            return SOLAR_OS_PLUMB_PARSE_NUMBER;
        }
        if (plumb_range_is(cursor, key_len, "focus") &&
            !plumb_range_is(value, value_len, "yes") &&
            !plumb_range_is(value, value_len, "no")) {
            return SOLAR_OS_PLUMB_PARSE_FOCUS;
        }
        if (plumb_range_is(cursor, key_len, "cursor")) {
            has_cursor = true;
        }
        if (plumb_range_is(cursor, key_len, "line")) {
            has_line = true;
        }
        if (plumb_range_is(cursor, key_len, "col")) {
            has_col = true;
        }

        solar_os_plumb_header_t *header =
            &message->headers[message->header_count++];
        header->key = cursor;
        header->key_len = key_len;
        header->value = value;
        header->value_len = value_len;

        if (newline == NULL) {
            break;
        }
        cursor = line_end + 1;
    }

    if (!seen_line) {
        return SOLAR_OS_PLUMB_PARSE_EMPTY;
    }
    if (!header_done) {
        /* The whole message was headers; there is no body. */
        message->body = NULL;
        message->body_len = 0;
    }
    if (message->body != NULL &&
        memchr(message->body, '\0', message->body_len) != NULL) {
        return SOLAR_OS_PLUMB_PARSE_BODY_NUL;
    }
    if (has_cursor && has_line) {
        return SOLAR_OS_PLUMB_PARSE_POSITION;
    }
    if (has_col && !has_line) {
        return SOLAR_OS_PLUMB_PARSE_POSITION;
    }
    return SOLAR_OS_PLUMB_PARSE_OK;
}

const char *solar_os_plumb_find(const solar_os_plumb_message_t *message,
    const char *key, size_t *length)
{
    if (message == NULL || key == NULL) {
        return NULL;
    }
    const size_t key_length = strlen(key);
    for (size_t i = 0; i < message->header_count; i++) {
        const solar_os_plumb_header_t *header = &message->headers[i];
        if (header->key_len == key_length &&
            memcmp(header->key, key, key_length) == 0) {
            if (length != NULL) {
                *length = header->value_len;
            }
            return header->value;
        }
    }
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Path resolution                                                     */

static bool plumb_path_is_absolute(const char *path)
{
    return path != NULL && path[0] == '/';
}

/* Lexically normalize an absolute path: drop "." segments, apply ".."
 * within the join (clamped at the root). Never rejects. */
static bool plumb_normalize_absolute(const char *path, char *out,
    size_t capacity)
{
    const char *segments[64];
    size_t lengths[64];
    size_t count = 0;

    const char *p = path;
    while (*p != '\0') {
        while (*p == '/') {
            p++;
        }
        if (*p == '\0') {
            break;
        }
        const char *start = p;
        while (*p != '\0' && *p != '/') {
            p++;
        }
        const size_t length = (size_t)(p - start);
        if (length == 1 && start[0] == '.') {
            continue;
        }
        if (length == 2 && start[0] == '.' && start[1] == '.') {
            if (count > 0) {
                count--;
            }
            continue;
        }
        if (count >= sizeof(segments) / sizeof(segments[0])) {
            return false;
        }
        segments[count] = start;
        lengths[count] = length;
        count++;
    }

    size_t used = 0;
    for (size_t i = 0; i < count; i++) {
        if (used + 1 + lengths[i] + 1 > capacity) {
            return false;
        }
        out[used++] = '/';
        memcpy(out + used, segments[i], lengths[i]);
        used += lengths[i];
    }
    if (used == 0) {
        if (capacity < 2) {
            return false;
        }
        out[used++] = '/';
    }
    out[used] = '\0';
    return true;
}

solar_os_plumb_path_status_t solar_os_plumb_resolve_path(
    const solar_os_plumb_message_t *message, const char *fallback_dir,
    char *out, size_t capacity)
{
    size_t path_len = 0;
    const char *path_value =
        solar_os_plumb_find(message, "path", &path_len);
    if (path_value == NULL || path_len == 0) {
        return SOLAR_OS_PLUMB_PATH_ABSENT;
    }
    if (capacity == 0 || out == NULL) {
        return SOLAR_OS_PLUMB_PATH_TOO_LONG;
    }

    char joined[SOLAR_OS_PLUMB_PATH_VALUE_MAX + 1];
    if (plumb_path_is_absolute(path_value)) {
        if (path_len >= sizeof(joined)) {
            return SOLAR_OS_PLUMB_PATH_TOO_LONG;
        }
        memcpy(joined, path_value, path_len);
        joined[path_len] = '\0';
    } else {
        size_t wdir_len = 0;
        const char *wdir = solar_os_plumb_find(message, "wdir", &wdir_len);
        const char *base = NULL;
        size_t base_len = 0;
        if (wdir != NULL && wdir_len > 0) {
            if (!plumb_path_is_absolute(wdir)) {
                return SOLAR_OS_PLUMB_PATH_WDIR_REL;
            }
            base = wdir;
            base_len = wdir_len;
        } else if (fallback_dir != NULL) {
            base = fallback_dir;
            base_len = strlen(fallback_dir);
        } else {
            return SOLAR_OS_PLUMB_PATH_NO_BASE;
        }
        if (base_len == 0 || base_len + 1 + path_len + 1 > sizeof(joined)) {
            return SOLAR_OS_PLUMB_PATH_TOO_LONG;
        }
        memcpy(joined, base, base_len);
        size_t used = base_len;
        if (joined[used - 1] != '/') {
            joined[used++] = '/';
        }
        memcpy(joined + used, path_value, path_len);
        used += path_len;
        joined[used] = '\0';
    }

    if (!plumb_normalize_absolute(joined, out, capacity)) {
        return SOLAR_OS_PLUMB_PATH_TOO_LONG;
    }
    if (strlen(out) > SOLAR_OS_PLUMB_PATH_VALUE_MAX) {
        return SOLAR_OS_PLUMB_PATH_TOO_LONG;
    }
    return SOLAR_OS_PLUMB_PATH_OK;
}

/* ------------------------------------------------------------------ */
/* Log                                                                 */

void solar_os_plumb_log_append(char *log, size_t *length,
    const char *timestamp, const char *verdict, const char *sender,
    const char *target, const char *detail)
{
    if (log == NULL || length == NULL) {
        return;
    }
    char detail_capped[257];
    size_t detail_len = detail != NULL ? strlen(detail) : 1;
    if (detail_len > 256) {
        detail_len = 256;
    }
    if (detail != NULL) {
        memcpy(detail_capped, detail, detail_len);
    }
    detail_capped[detail_len] = '\0';

    char line[512];
    int written = snprintf(line, sizeof(line), "%s %s %s %s %.*s\n",
        timestamp != NULL ? timestamp : "-",
        verdict != NULL ? verdict : "-",
        sender != NULL ? sender : "-",
        target != NULL && target[0] != '\0' ? target : "-",
        (int)detail_len, detail_capped);
    if (written <= 0) {
        return;
    }
    size_t line_length = (size_t)written;
    if (line_length >= sizeof(line) || !strchr(line, '\n')) {
        return; /* Cannot happen with the bounds above; never emit a
                 * partial line. */
    }

    /* Trim oldest lines while the append would exceed the cap. */
    while (*length + line_length > SOLAR_OS_PLUMB_LOG_MAX) {
        const char *newline = memchr(log, '\n', *length);
        if (newline == NULL) {
            *length = 0;
            break;
        }
        const size_t consumed = (size_t)(newline - log) + 1;
        memmove(log, log + consumed, *length - consumed);
        *length -= consumed;
    }
    if (*length + line_length > SOLAR_OS_PLUMB_LOG_MAX) {
        return; /* A single line larger than the cap is dropped. */
    }
    memcpy(log + *length, line, line_length);
    *length += line_length;
    log[*length] = '\0';
}

/* ------------------------------------------------------------------ */
/* Routes and targets                                                  */

static bool plumb_token_next(const char **cursor, const char *end,
    const char **start, size_t *length)
{
    const char *p = *cursor;
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r')) {
        p++;
    }
    if (p >= end) {
        return false;
    }
    *start = p;
    while (p < end && *p != ' ' && *p != '\t' && *p != '\r') {
        p++;
    }
    *length = (size_t)(p - *start);
    *cursor = p;
    return true;
}

static bool plumb_copy_token(char *out, size_t capacity, const char *data,
    size_t length)
{
    if (length == 0 || length + 1 > capacity) {
        return false;
    }
    memcpy(out, data, length);
    out[length] = '\0';
    return true;
}

static char plumb_lower(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

static bool plumb_token_ci_is(const char *token, size_t length,
    const char *literal)
{
    if (length != strlen(literal)) {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        if (plumb_lower(token[i]) != plumb_lower(literal[i])) {
            return false;
        }
    }
    return true;
}

static bool plumb_parse_table_line(const char *line, size_t length,
    solar_os_plumb_table_t *table, bool routes)
{
    const char *cursor = line;
    const char *end = line + length;
    const char *field;
    size_t field_len;

    if (!plumb_token_next(&cursor, end, &field, &field_len)) {
        return true; /* blank line */
    }
    if (field[0] == '#') {
        return true; /* comment */
    }

    if (routes) {
        char kind[8];
        char token[SOLAR_OS_PLUMB_ROUTE_TOKEN_MAX];
        char target[SOLAR_OS_PLUMB_TARGET_MAX + 1];
        if (!plumb_copy_token(kind, sizeof(kind), field, field_len) ||
            !plumb_token_next(&cursor, end, &field, &field_len) ||
            !plumb_copy_token(token, sizeof(token), field, field_len) ||
            !plumb_token_next(&cursor, end, &field, &field_len) ||
            !plumb_copy_token(target, sizeof(target), field, field_len)) {
            return false;
        }
        if (plumb_token_next(&cursor, end, &field, &field_len)) {
            return false; /* trailing fields */
        }
        if (!solar_os_plumb_target_valid(target, strlen(target))) {
            return false;
        }
        const size_t token_length = strlen(token);
        if (plumb_token_ci_is(kind, strlen(kind), "scheme")) {
            if (token_length < 2 || token[token_length - 1] != ':' ||
                token_length > SOLAR_OS_PLUMB_SCHEME_MAX) {
                return false;
            }
        } else if (plumb_token_ci_is(kind, strlen(kind), "ext")) {
            if (token_length < 2 || token[0] != '.') {
                return false;
            }
        } else {
            return false;
        }
        if (table->route_count >= SOLAR_OS_PLUMB_ROUTES_MAX) {
            return false;
        }
        solar_os_plumb_route_t *route = &table->routes[table->route_count++];
        strcpy(route->token, token);
        strcpy(route->target, target);
        return true;
    }

    char name[SOLAR_OS_PLUMB_TARGET_MAX + 1];
    if (!plumb_copy_token(name, sizeof(name), field, field_len) ||
        !solar_os_plumb_target_valid(name, strlen(name)) ||
        !plumb_token_next(&cursor, end, &field, &field_len)) {
        return false;
    }
    if (plumb_token_next(&cursor, end, &field, &field_len)) {
        return false; /* trailing fields */
    }
    if (table->target_count >= SOLAR_OS_PLUMB_TARGETS_MAX) {
        return false;
    }
    solar_os_plumb_target_t *target = &table->targets[table->target_count++];
    strcpy(target->name, name);
    if (field_len == 1 && field[0] == '-') {
        target->open_dir[0] = '\0'; /* argv-only */
    } else if (field_len == 0 ||
               field_len + 1 > SOLAR_OS_PLUMB_OPEN_DIR_MAX ||
               !plumb_path_is_absolute(field)) {
        return false;
    } else {
        memcpy(target->open_dir, field, field_len);
        target->open_dir[field_len] = '\0';
    }
    return true;
}

static bool plumb_parse_table(const char *text, size_t length,
    solar_os_plumb_table_t *table, bool routes)
{
    if (text == NULL || table == NULL) {
        return false;
    }
    if (routes) {
        table->route_count = 0;
    } else {
        table->target_count = 0;
    }
    const char *cursor = text;
    const char *end = text + length;
    while (cursor < end) {
        const char *newline = memchr(cursor, '\n', (size_t)(end - cursor));
        const char *line_end = newline != NULL ? newline : end;
        size_t line_length = (size_t)(line_end - cursor);
        if (line_length > 0 && line_end[-1] == '\r') {
            line_length--;
        }
        if (!plumb_parse_table_line(cursor, line_length, table, routes)) {
            return false;
        }
        if (newline == NULL) {
            break;
        }
        cursor = line_end + 1;
    }
    return true;
}

bool solar_os_plumb_parse_routes(const char *text, size_t length,
    solar_os_plumb_table_t *table)
{
    const bool ok = plumb_parse_table(text, length, table, true);
    if (table != NULL) {
        table->routes_valid = ok;
    }
    return ok;
}

bool solar_os_plumb_parse_targets(const char *text, size_t length,
    solar_os_plumb_table_t *table)
{
    const bool ok = plumb_parse_table(text, length, table, false);
    if (table != NULL) {
        table->targets_valid = ok;
    }
    return ok;
}

const solar_os_plumb_target_t *solar_os_plumb_find_target(
    const solar_os_plumb_table_t *table, const char *name)
{
    if (table == NULL || name == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < table->target_count; i++) {
        if (strcmp(table->targets[i].name, name) == 0) {
            return &table->targets[i];
        }
    }
    return NULL;
}

const char *solar_os_plumb_route_scheme(const solar_os_plumb_table_t *table,
    const char *scheme, size_t length)
{
    if (table == NULL || scheme == NULL || length == 0 ||
        scheme[length - 1] != ':') {
        return NULL;
    }
    for (size_t i = 0; i < table->route_count; i++) {
        const solar_os_plumb_route_t *route = &table->routes[i];
        if (route->token[strlen(route->token) - 1] != ':') {
            continue;
        }
        if (plumb_token_ci_is(scheme, length, route->token)) {
            return route->target;
        }
    }
    return NULL;
}

const char *solar_os_plumb_route_extension(
    const solar_os_plumb_table_t *table, const char *path)
{
    if (table == NULL || path == NULL) {
        return NULL;
    }
    const char *slash = strrchr(path, '/');
    const char *base = slash != NULL ? slash + 1 : path;
    const char *dot = strrchr(base, '.');
    if (dot == NULL || dot[1] == '\0') {
        return NULL; /* no extension */
    }
    const size_t length = strlen(dot);
    for (size_t i = 0; i < table->route_count; i++) {
        const solar_os_plumb_route_t *route = &table->routes[i];
        if (route->token[0] != '.') {
            continue;
        }
        if (plumb_token_ci_is(dot, length, route->token)) {
            return route->target;
        }
    }
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Resolver                                                            */

bool solar_os_plumb_resolve(const solar_os_plumb_message_t *message,
    const solar_os_plumb_table_t *table, solar_os_plumb_resolve_via_t *via,
    const char **name, size_t *name_length)
{
    if (message == NULL || table == NULL || via == NULL || name == NULL ||
        name_length == NULL) {
        return false;
    }
    if (!table->targets_valid) {
        return false;
    }

    size_t length = 0;
    const char *value = solar_os_plumb_find(message, "to", &length);
    if (value != NULL && length > 0) {
        /* 1. Direct target name. Existence is checked at dispatch, so a
         * grammar-valid name resolves here even when the registry does
         * not list it — the ROM install tree may own it. */
        if (length <= SOLAR_OS_PLUMB_TARGET_MAX &&
            solar_os_plumb_target_valid(value, length)) {
            *via = SOLAR_OS_PLUMB_VIA_DIRECT;
            *name = value;
            *name_length = length;
            return true;
        }
        /* 2. Scheme token. */
        if (table->routes_valid) {
            const char *routed =
                solar_os_plumb_route_scheme(table, value, length);
            if (routed != NULL) {
                *via = SOLAR_OS_PLUMB_VIA_SCHEME;
                *name = routed;
                *name_length = strlen(routed);
                return true;
            }
        }
        /* An explicit to: that matches nothing is unresolvable; the
         * documented fallbacks apply only when to: is absent. */
        return false;
    }

    /* 3. url scheme dispatch. A url whose scheme is not routed makes the
     * message unresolvable even when a routable path is also present. */
    value = solar_os_plumb_find(message, "url", &length);
    if (value != NULL && length > 0) {
        const char *colon =
            table->routes_valid ? memchr(value, ':', length) : NULL;
        if (colon != NULL) {
            const char *routed = solar_os_plumb_route_scheme(table, value,
                (size_t)(colon - value) + 1);
            if (routed != NULL) {
                *via = SOLAR_OS_PLUMB_VIA_URL;
                *name = routed;
                *name_length = strlen(routed);
                return true;
            }
        }
        return false;
    }

    /* 4. path extension dispatch. */
    value = solar_os_plumb_find(message, "path", &length);
    if (value != NULL && length > 0 && table->routes_valid &&
        length <= SOLAR_OS_PLUMB_PATH_VALUE_MAX) {
        char path_buf[SOLAR_OS_PLUMB_PATH_VALUE_MAX + 1];
        memcpy(path_buf, value, length);
        path_buf[length] = '\0';
        const char *routed = solar_os_plumb_route_extension(table, path_buf);
        if (routed != NULL) {
            *via = SOLAR_OS_PLUMB_VIA_EXTENSION;
            *name = routed;
            *name_length = strlen(routed);
            return true;
        }
    }

    /* 5. Unresolvable. */
    return false;
}

/* ------------------------------------------------------------------ */
/* Open request and argv encoding                                      */

static bool plumb_value_transport_safe(const char *value, size_t length)
{
    if (length == 0 || value[0] == '-') {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        if (value[i] == ' ' || value[i] == '\t') {
            return false;
        }
    }
    return true;
}

static bool plumb_append_token(char *storage, size_t storage_size,
    size_t *used, const char *data, size_t length, const char *argv[],
    size_t argv_capacity, size_t *argc)
{
    if (*argc + 2 > argv_capacity) {
        return false;
    }
    if (*used + length + 1 > storage_size) {
        return false;
    }
    memcpy(storage + *used, data, length);
    storage[*used + length] = '\0';
    argv[(*argc)++] = storage + *used;
    *used += length + 1;
    return true;
}

solar_os_plumb_encode_status_t solar_os_plumb_serialize_open(
    const solar_os_plumb_message_t *message, const char *resolved_path,
    char *out, size_t capacity, size_t *out_length)
{
    if (message == NULL || out == NULL) {
        return SOLAR_OS_PLUMB_ENCODE_TOO_LONG;
    }
    size_t used = 0;
    bool emitted[SOLAR_OS_PLUMB_HEADER_MAX];
    memset(emitted, 0, sizeof(emitted));

    static const char *const reserved_order[] = {
        "path", "cursor", "line", "col", "page", "mode",
    };
    for (size_t r = 0; r < sizeof(reserved_order) / sizeof(reserved_order[0]);
         r++) {
        for (size_t i = 0; i < message->header_count; i++) {
            const solar_os_plumb_header_t *header = &message->headers[i];
            if (!plumb_key_is(header, reserved_order[r])) {
                continue;
            }
            const char *value = header->value;
            size_t value_len = header->value_len;
            if (r == 0 && resolved_path != NULL) {
                value = resolved_path;
                value_len = strlen(resolved_path);
            }
            if (used + header->key_len + 1 + value_len + 2 > capacity) {
                return SOLAR_OS_PLUMB_ENCODE_TOO_LONG;
            }
            memcpy(out + used, header->key, header->key_len);
            used += header->key_len;
            out[used++] = ':';
            memcpy(out + used, value, value_len);
            used += value_len;
            out[used++] = '\n';
            emitted[i] = true;
            break;
        }
    }

    for (size_t i = 0; i < message->header_count; i++) {
        const solar_os_plumb_header_t *header = &message->headers[i];
        if (emitted[i] ||
            solar_os_plumb_key_is_transport(header->key, header->key_len)) {
            continue;
        }
        if (used + header->key_len + 1 + header->value_len + 2 > capacity) {
            return SOLAR_OS_PLUMB_ENCODE_TOO_LONG;
        }
        memcpy(out + used, header->key, header->key_len);
        used += header->key_len;
        out[used++] = ':';
        memcpy(out + used, header->value, header->value_len);
        used += header->value_len;
        out[used++] = '\n';
    }

    if (message->body != NULL) {
        if (used + 1 + message->body_len + 1 > capacity) {
            return SOLAR_OS_PLUMB_ENCODE_TOO_LONG;
        }
        out[used++] = '\n';
        memcpy(out + used, message->body, message->body_len);
        used += message->body_len;
    }

    out[used] = '\0';
    if (out_length != NULL) {
        *out_length = used;
    }
    return SOLAR_OS_PLUMB_ENCODE_OK;
}

solar_os_plumb_encode_status_t solar_os_plumb_build_argv(
    const solar_os_plumb_message_t *message, const char *resolved_path,
    char *storage, size_t storage_size, const char *argv[],
    size_t argv_capacity, size_t *argc)
{
    if (message == NULL || storage == NULL || argv == NULL || argc == NULL) {
        return SOLAR_OS_PLUMB_ENCODE_NO_PATH;
    }
    size_t used = 0;
    *argc = 0;

    size_t path_len = 0;
    const char *path_value = resolved_path;
    if (path_value == NULL) {
        path_value = solar_os_plumb_find(message, "path", &path_len);
        if (path_value == NULL) {
            return SOLAR_OS_PLUMB_ENCODE_NO_PATH;
        }
    } else {
        path_len = strlen(resolved_path);
    }
    if (!plumb_value_transport_safe(path_value, path_len)) {
        return SOLAR_OS_PLUMB_ENCODE_BAD_VALUE;
    }
    if (!plumb_append_token(storage, storage_size, &used, path_value,
            path_len, argv, argv_capacity, argc)) {
        return SOLAR_OS_PLUMB_ENCODE_TOO_LONG;
    }

    /* Positional encodings. */
    size_t length = 0;
    const char *value = solar_os_plumb_find(message, "cursor", &length);
    if (value != NULL) {
        char token[1 + 9 + 1];
        token[0] = '+';
        memcpy(token + 1, value, length);
        token[1 + length] = '\0';
        if (!plumb_append_token(storage, storage_size, &used, token,
                1 + length, argv, argv_capacity, argc)) {
            return SOLAR_OS_PLUMB_ENCODE_TOO_LONG;
        }
    }
    value = solar_os_plumb_find(message, "line", &length);
    if (value != NULL) {
        size_t col_len = 0;
        const char *col = solar_os_plumb_find(message, "col", &col_len);
        char token[1 + 9 + 1 + 9 + 1];
        size_t used_token = 0;
        token[used_token++] = '+';
        memcpy(token + used_token, value, length);
        used_token += length;
        token[used_token++] = ':';
        if (col != NULL) {
            memcpy(token + used_token, col, col_len);
            used_token += col_len;
        } else {
            token[used_token++] = '1';
        }
        if (!plumb_append_token(storage, storage_size, &used, token,
                used_token, argv, argv_capacity, argc)) {
            return SOLAR_OS_PLUMB_ENCODE_TOO_LONG;
        }
    }
    value = solar_os_plumb_find(message, "page", &length);
    if (value != NULL) {
        char token[1 + 9 + 1];
        token[0] = 'p';
        memcpy(token + 1, value, length);
        token[1 + length] = '\0';
        if (!plumb_append_token(storage, storage_size, &used, token,
                1 + length, argv, argv_capacity, argc)) {
            return SOLAR_OS_PLUMB_ENCODE_TOO_LONG;
        }
    }

    /* Remaining app-facing keys as key=value, first-appearance order.
     * Mode is reserved but not positionally encoded, so it appears here. */
    for (size_t i = 0; i < message->header_count; i++) {
        const solar_os_plumb_header_t *header = &message->headers[i];
        if (solar_os_plumb_key_is_transport(header->key, header->key_len) ||
            (solar_os_plumb_key_is_reserved(header->key, header->key_len) &&
             !plumb_key_is(header, "mode"))) {
            continue;
        }
        if (!plumb_value_transport_safe(header->value, header->value_len)) {
            return SOLAR_OS_PLUMB_ENCODE_BAD_VALUE;
        }
        char token[SOLAR_OS_PLUMB_KEY_MAX + 1 + SOLAR_OS_PLUMB_VALUE_MAX + 1];
        memcpy(token, header->key, header->key_len);
        token[header->key_len] = '=';
        memcpy(token + header->key_len + 1, header->value, header->value_len);
        if (!plumb_append_token(storage, storage_size, &used, token,
                header->key_len + 1 + header->value_len, argv,
                argv_capacity, argc)) {
            return SOLAR_OS_PLUMB_ENCODE_TOO_LONG;
        }
    }

    argv[*argc] = NULL;
    return SOLAR_OS_PLUMB_ENCODE_OK;
}

solar_os_plumb_position_kind_t solar_os_plumb_parse_position(const char *arg,
    size_t *value, size_t *column)
{
    if (arg == NULL || value == NULL || column == NULL || arg[0] != '+') {
        return SOLAR_OS_PLUMB_POSITION_NONE;
    }
    size_t i = 1;
    size_t first = 0;
    size_t digits = 0;
    while (arg[i] >= '0' && arg[i] <= '9') {
        if (digits < 9) {
            first = first * 10 + (size_t)(arg[i] - '0');
        }
        digits++;
        i++;
    }
    if (digits == 0 || digits > 9) {
        return SOLAR_OS_PLUMB_POSITION_NONE;
    }
    if (arg[i] == '\0') {
        *value = first;
        *column = 0;
        return SOLAR_OS_PLUMB_POSITION_OFFSET;
    }
    if (arg[i] != ':' || first == 0) {
        return SOLAR_OS_PLUMB_POSITION_NONE;
    }
    i++;
    size_t second = 0;
    digits = 0;
    while (arg[i] >= '0' && arg[i] <= '9') {
        if (digits < 9) {
            second = second * 10 + (size_t)(arg[i] - '0');
        }
        digits++;
        i++;
    }
    if (digits == 0 || digits > 9 || arg[i] != '\0' || second == 0) {
        return SOLAR_OS_PLUMB_POSITION_NONE;
    }
    *value = first;
    *column = second;
    return SOLAR_OS_PLUMB_POSITION_LINE_COL;
}

/* ------------------------------------------------------------------ */
/* Consumer and delivery engine                                        */

#define PLUMB_POLL_LIMIT 20

static uint32_t plumb_hash(const char *data, size_t length)
{
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < length; i++) {
        hash ^= (unsigned char)data[i];
        hash *= 16777619u;
    }
    return hash;
}

static const char *plumb_parse_reason(solar_os_plumb_parse_status_t status)
{
    switch (status) {
    case SOLAR_OS_PLUMB_PARSE_OK:
        return "ok";
    case SOLAR_OS_PLUMB_PARSE_EMPTY:
        return "empty";
    case SOLAR_OS_PLUMB_PARSE_UTF8:
        return "utf8";
    case SOLAR_OS_PLUMB_PARSE_TOO_LONG:
        return "size";
    case SOLAR_OS_PLUMB_PARSE_TOO_MANY_HEADERS:
        return "headers";
    case SOLAR_OS_PLUMB_PARSE_KEY_LONG:
    case SOLAR_OS_PLUMB_PARSE_KEY_CHAR:
    case SOLAR_OS_PLUMB_PARSE_KEY_GRAMMAR:
    case SOLAR_OS_PLUMB_PARSE_NO_COLON:
        return "key";
    case SOLAR_OS_PLUMB_PARSE_VALUE_LONG:
    case SOLAR_OS_PLUMB_PARSE_VALUE_CHAR:
        return "value";
    case SOLAR_OS_PLUMB_PARSE_DUPLICATE:
        return "duplicate";
    case SOLAR_OS_PLUMB_PARSE_ID:
        return "id";
    case SOLAR_OS_PLUMB_PARSE_NUMBER:
        return "number";
    case SOLAR_OS_PLUMB_PARSE_FOCUS:
        return "focus";
    case SOLAR_OS_PLUMB_PARSE_POSITION:
        return "position";
    case SOLAR_OS_PLUMB_PARSE_BODY_NUL:
        return "nul";
    default:
        return "parse";
    }
}

/* Echo the id nonce as the final whitespace-free token. */
static void plumb_finish_detail(char *detail, size_t capacity,
    const solar_os_plumb_message_t *message)
{
    size_t length = strlen(detail);
    size_t id_len = 0;
    const char *id =
        message != NULL ? solar_os_plumb_find(message, "id", &id_len) : NULL;
    if (id == NULL || id_len == 0) {
        return;
    }
    const size_t needed = 4 + id_len; /* " id=" */
    if (length + needed + 1 > capacity) {
        /* Make room by truncating the reason; the nonce must be last. */
        length = capacity > needed + 1 ? capacity - needed - 1 : 0;
        while (length > 0 && detail[length - 1] != ' ') {
            length--;
        }
        if (length > 0) {
            length--; /* drop the trailing space */
        }
    }
    if (length + needed + (length > 0 ? 1 : 0) + 1 > capacity) {
        return;
    }
    if (length > 0) {
        detail[length++] = ' ';
    }
    memcpy(detail + length, "id=", 3);
    length += 3;
    memcpy(detail + length, id, id_len);
    length += id_len;
    detail[length] = '\0';
}

/* ------------------------------------------------------------------ */
/* Root-relative paths                                                 */

/* Build a path under the plumb root. Returns the length, or 0 when the
 * root or the result does not fit. */
static size_t plumb_under_root(const solar_os_plumb_t *plumb, const char *name,
    size_t name_length, char *out, size_t capacity)
{
    const size_t root_length = plumb != NULL ? strlen(plumb->root) : 0;
    if (root_length == 0 || root_length + 1 + name_length + 1 > capacity) {
        return 0;
    }
    memcpy(out, plumb->root, root_length);
    size_t used = root_length;
    if (out[used - 1] != '/') {
        out[used++] = '/';
    }
    memcpy(out + used, name, name_length);
    used += name_length;
    out[used] = '\0';
    return used;
}

static void plumb_log(solar_os_plumb_t *plumb, solar_os_plumb_verdict_t verdict,
    const char *sender, const char *target, const char *detail)
{
    if (plumb == NULL || plumb->io == NULL) {
        return;
    }
    char timestamp[40];
    if (plumb->now != NULL) {
        plumb->now(timestamp, sizeof(timestamp));
    } else {
        strcpy(timestamp, "-");
    }
    solar_os_plumb_log_append(plumb->log, &plumb->log_len, timestamp,
        solar_os_plumb_verdict_name(verdict), sender, target,
        detail != NULL ? detail : "-");
    /* Log write failure is silent; routing never depends on the log. */
    char path[SOLAR_OS_PLUMB_ROOT_MAX + 8];
    if (plumb_under_root(plumb, SOLAR_OS_PLUMB_LOG_FILE,
            sizeof(SOLAR_OS_PLUMB_LOG_FILE) - 1, path, sizeof(path))) {
        const int werr = plumb->io->write(plumb->io->user, path, plumb->log,
            plumb->log_len);
        if (werr != SOLAR_OS_PLUMB_OK) {
#if defined(__has_include)
#if __has_include("esp_log.h")
            ESP_LOGE("plumb_log", "log write failed err=%d len=%zu", werr,
                plumb->log_len);
#endif
#endif
        }
    }
}

static void plumb_load_log(solar_os_plumb_t *plumb)
{
    if (plumb->log_loaded) {
        return;
    }
    plumb->log_len = 0;
    plumb->log[0] = '\0';
    plumb->log_loaded = true;
    size_t length = 0;
    char path[SOLAR_OS_PLUMB_ROOT_MAX + 8];
    if (plumb_under_root(plumb, SOLAR_OS_PLUMB_LOG_FILE,
            sizeof(SOLAR_OS_PLUMB_LOG_FILE) - 1, path, sizeof(path)) &&
        plumb->io->read(plumb->io->user, path, plumb->log,
            SOLAR_OS_PLUMB_LOG_MAX + 1, &length) == SOLAR_OS_PLUMB_OK) {
        if (length > SOLAR_OS_PLUMB_LOG_MAX) {
            length = SOLAR_OS_PLUMB_LOG_MAX;
        }
        plumb->log_len = length;
        plumb->log[length] = '\0';
    }
}

static void plumb_refresh_table(solar_os_plumb_t *plumb, const char *name,
    size_t name_length, bool routes)
{
    char path[SOLAR_OS_PLUMB_ROOT_MAX + 8];
    if (!plumb_under_root(plumb, name, name_length, path, sizeof(path))) {
        return;
    }
    size_t length = 0;
    const int err = plumb->io->read(plumb->io->user, path, plumb->drop,
        sizeof(plumb->drop), &length);
    if (err == SOLAR_OS_PLUMB_ERR_NOT_FOUND) {
        /* Missing tables: the affected lookup fails. Reset validity. */
        if (routes) {
            plumb->table.routes_valid = false;
            plumb->table.route_count = 0;
            plumb->routes_hash = 0;
        } else {
            plumb->table.targets_valid = false;
            plumb->table.target_count = 0;
        }
        return;
    }
    if (err != SOLAR_OS_PLUMB_OK) {
        return;
    }
    const uint32_t hash = plumb_hash(plumb->drop, length);
    if (routes && hash == plumb->routes_hash &&
        (plumb->table.routes_valid || plumb->routes_error_logged)) {
        return; /* unchanged revision */
    }
    const bool ok = routes
        ? solar_os_plumb_parse_routes(plumb->drop, length, &plumb->table)
        : solar_os_plumb_parse_targets(plumb->drop, length, &plumb->table);
    if (routes) {
        plumb->routes_hash = hash;
        plumb->routes_error_logged = false;
        if (!ok && !plumb->routes_error_logged) {
            plumb_log(plumb, SOLAR_OS_PLUMB_DROPPED_MALFORMED, "-", "-",
                "routes parse error");
            plumb->routes_error_logged = true;
        }
    } else {
        plumb->targets_error_logged = false;
        if (!ok && !plumb->targets_error_logged) {
            plumb_log(plumb, SOLAR_OS_PLUMB_DROPPED_MALFORMED, "-", "-",
                "targets parse error");
            plumb->targets_error_logged = true;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Delivery                                                            */

static bool plumb_focus_wanted(const solar_os_plumb_message_t *message)
{
    size_t length = 0;
    const char *value = solar_os_plumb_find(message, "focus", &length);
    return value != NULL && plumb_range_is(value, length, "yes");
}

static void plumb_origin_set(solar_os_plumb_t *plumb, const char *target,
    const char *sender, const solar_os_plumb_message_t *message)
{
    solar_os_plumb_origin_t *free_slot = NULL;
    solar_os_plumb_origin_t *match = NULL;
    for (size_t i = 0; i < SOLAR_OS_PLUMB_TARGETS_MAX; i++) {
        solar_os_plumb_origin_t *origin = &plumb->last[i];
        if (origin->target[0] != '\0' &&
            strcmp(origin->target, target) == 0) {
            match = origin;
            break;
        }
        if (origin->target[0] == '\0' && free_slot == NULL) {
            free_slot = origin;
        }
    }
    solar_os_plumb_origin_t *slot = match != NULL ? match : free_slot;
    if (slot == NULL) {
        slot = &plumb->last[0]; /* bounded table; overwrite one */
    }
    snprintf(slot->target, sizeof(slot->target), "%s", target);
    snprintf(slot->sender, sizeof(slot->sender), "%s", sender);
    size_t id_len = 0;
    const char *id = solar_os_plumb_find(message, "id", &id_len);
    if (id != NULL) {
        memcpy(slot->id, id, id_len);
        slot->id[id_len] = '\0';
    } else {
        strcpy(slot->id, "-");
    }
}

/* Detail naming the request replaced by a fresh staging, from the record
 * kept for that target; after a restart both fields log as "-". */
static void plumb_origin_detail(const solar_os_plumb_t *plumb,
    const char *target, char *out, size_t capacity)
{
    snprintf(out, capacity, "was - -");
    if (plumb == NULL) {
        return;
    }
    for (size_t i = 0; i < SOLAR_OS_PLUMB_TARGETS_MAX; i++) {
        const solar_os_plumb_origin_t *origin = &plumb->last[i];
        if (origin->target[0] == '\0' ||
            strcmp(origin->target, target) != 0) {
            continue;
        }
        snprintf(out, capacity, "was %s id=%s", origin->sender, origin->id);
        return;
    }
}

/* Deliver a resolved message to a target. Returns the verdict to log. */
static solar_os_plumb_verdict_t plumb_deliver(solar_os_plumb_t *plumb,
    const solar_os_plumb_message_t *message, const char *sender,
    const solar_os_plumb_target_t *target,
    solar_os_plumb_resolve_via_t via)
{
    const bool focus = plumb_focus_wanted(message);
    char detail[64];
    detail[0] = '\0';
    plumb_finish_detail(detail, sizeof(detail), message);
    const char *target_name = target->name;

    if (target->open_dir[0] != '\0') {
        /* Open-file delivery: stage <open-dir>/open atomically. */
        char resolved[SOLAR_OS_PLUMB_PATH_VALUE_MAX + 1];
        const solar_os_plumb_path_status_t path_status =
            solar_os_plumb_resolve_path(message, target->open_dir, resolved,
                sizeof(resolved));
        const char *resolved_path =
            path_status == SOLAR_OS_PLUMB_PATH_OK ? resolved : NULL;
        if (path_status != SOLAR_OS_PLUMB_PATH_OK &&
            path_status != SOLAR_OS_PLUMB_PATH_ABSENT) {
            return SOLAR_OS_PLUMB_DROPPED_MALFORMED;
        }
        char request[SOLAR_OS_PLUMB_OPEN_MAX + 1];
        size_t request_len = 0;
        if (solar_os_plumb_serialize_open(message, resolved_path, request,
                sizeof(request), &request_len) != SOLAR_OS_PLUMB_ENCODE_OK) {
            return SOLAR_OS_PLUMB_DROPPED_MALFORMED;
        }

        /* The target's data directory may not exist yet (a fresh volume,
         * or a directory only the dispatcher writes into). */
        (void)plumb->io->mkdir(plumb->io->user, target->open_dir);
        char path[SOLAR_OS_PLUMB_OPEN_DIR_MAX + 16];
        snprintf(path, sizeof(path), "%s/open", target->open_dir);
        bool have_pending = false;
        if (plumb->io->exists(plumb->io->user, path, &have_pending) ==
                SOLAR_OS_PLUMB_OK &&
            have_pending) {
            char superseded[96];
            plumb_origin_detail(plumb, target_name, superseded,
                sizeof(superseded));
            plumb_log(plumb, SOLAR_OS_PLUMB_SUPERSEDED, sender, target_name,
                superseded);
        }

        char staged[SOLAR_OS_PLUMB_OPEN_DIR_MAX + 24];
        snprintf(staged, sizeof(staged), "%s/open.tmp", target->open_dir);
        if (plumb->io->write(plumb->io->user, staged, request, request_len) !=
                SOLAR_OS_PLUMB_OK ||
            plumb->io->rename(plumb->io->user, staged, path) !=
                SOLAR_OS_PLUMB_OK) {
            (void)plumb->io->remove(plumb->io->user, staged);
            plumb_log(plumb, SOLAR_OS_PLUMB_DROPPED_FAILED, sender,
                target_name, "open stage failed");
            return SOLAR_OS_PLUMB_DROPPED_FAILED;
        }
        plumb_origin_set(plumb, target_name, sender, message);

        if (plumb->sessions == NULL) {
            return SOLAR_OS_PLUMB_DELIVERED;
        }
        const solar_os_plumb_session_state_t state =
            plumb->sessions->state_of(plumb->sessions->user, target_name);
        if (state == SOLAR_OS_PLUMB_SESSION_RUNNING) {
            if (plumb->sessions->wake(plumb->sessions->user, target_name) !=
                SOLAR_OS_PLUMB_OK) {
                return SOLAR_OS_PLUMB_DROPPED_FAILED;
            }
            if (focus) {
                (void)plumb->sessions->foreground(plumb->sessions->user,
                    target_name);
            }
        } else if (state == SOLAR_OS_PLUMB_SESSION_SUSPENDED) {
            if (focus) {
                if (plumb->sessions->foreground(plumb->sessions->user,
                        target_name) != SOLAR_OS_PLUMB_OK) {
                    return SOLAR_OS_PLUMB_DROPPED_FAILED;
                }
            }
        } else {
            const solar_os_plumb_create_result_t created =
                plumb->sessions->create(plumb->sessions->user, target_name,
                    NULL, NULL, 0);
            if (created == SOLAR_OS_PLUMB_CREATE_REFUSED) {
                (void)plumb->io->remove(plumb->io->user, path);
                return SOLAR_OS_PLUMB_DROPPED_UNRESOLVABLE;
            }
            if (created == SOLAR_OS_PLUMB_CREATE_FAILED) {
                (void)plumb->io->remove(plumb->io->user, path);
                return SOLAR_OS_PLUMB_DROPPED_FAILED;
            }
        }
        return SOLAR_OS_PLUMB_DELIVERED;
    }

    /* Argv-only target. */
    if (plumb->sessions == NULL) {
        return SOLAR_OS_PLUMB_DROPPED_FAILED;
    }
    const solar_os_plumb_session_state_t state =
        plumb->sessions->state_of(plumb->sessions->user, target_name);
    if (state != SOLAR_OS_PLUMB_SESSION_NONE) {
        return SOLAR_OS_PLUMB_DROPPED_BUSY;
    }

    char resolved[SOLAR_OS_PLUMB_PATH_VALUE_MAX + 1];
    const solar_os_plumb_path_status_t path_status = solar_os_plumb_resolve_path(
        message, NULL, resolved, sizeof(resolved));
    if (path_status != SOLAR_OS_PLUMB_PATH_OK) {
        return SOLAR_OS_PLUMB_DROPPED_MALFORMED;
    }
    char storage[1024];
    const char *argv[SOLAR_OS_PLUMB_ARGV_MAX + 1];
    size_t argc = 0;
    if (solar_os_plumb_build_argv(message, resolved, storage, sizeof(storage),
            argv, SOLAR_OS_PLUMB_ARGV_MAX + 1, &argc) !=
        SOLAR_OS_PLUMB_ENCODE_OK) {
        return SOLAR_OS_PLUMB_DROPPED_MALFORMED;
    }
    (void)via;
    const solar_os_plumb_create_result_t created = plumb->sessions->create(
        plumb->sessions->user, target_name, NULL, argv, argc);
    if (created == SOLAR_OS_PLUMB_CREATE_REFUSED) {
        return SOLAR_OS_PLUMB_DROPPED_UNRESOLVABLE;
    }
    if (created == SOLAR_OS_PLUMB_CREATE_FAILED) {
        return SOLAR_OS_PLUMB_DROPPED_FAILED;
    }
    return SOLAR_OS_PLUMB_DELIVERED;
}

/* Deliver a resolved message to an installed ROM slug: argv-only delivery
 * whose workspace is the ROM's directory (its plumb working root). The
 * argv path is workspace-relative when the request stays inside the
 * workspace; a host path from outside passes verbatim and the ROM's
 * File-device sandbox fails it exactly like any missing path. Session
 * single-instance ownership is delegated to the session-create path. */
static solar_os_plumb_verdict_t plumb_deliver_rom(solar_os_plumb_t *plumb,
    const solar_os_plumb_message_t *message, const char *sender,
    const char *slug, const char *rom_path, const char *workspace)
{
    (void)sender;
    char detail[64];
    detail[0] = '\0';
    plumb_finish_detail(detail, sizeof(detail), message);

    if (plumb->sessions == NULL) {
        return SOLAR_OS_PLUMB_DROPPED_FAILED;
    }
    char resolved[SOLAR_OS_PLUMB_PATH_VALUE_MAX + 1];
    const solar_os_plumb_path_status_t path_status = solar_os_plumb_resolve_path(
        message, workspace, resolved, sizeof(resolved));
    if (path_status != SOLAR_OS_PLUMB_PATH_OK) {
        return SOLAR_OS_PLUMB_DROPPED_MALFORMED;
    }

    /* Workspace-relative when the request stays inside the ROM's
     * workspace; verbatim host path otherwise. */
    char relative[SOLAR_OS_PLUMB_PATH_VALUE_MAX + 1];
    const char *arg_path = resolved;
    const size_t workspace_length = strlen(workspace);
    if (strncmp(resolved, workspace, workspace_length) == 0 &&
        (resolved[workspace_length] == '/' ||
         resolved[workspace_length] == '\0')) {
        const char *rest = resolved + workspace_length;
        rest += (*rest == '/') ? 1 : 0;
        if (*rest == '\0') {
            relative[0] = '.', relative[1] = '\0';
        } else {
            snprintf(relative, sizeof(relative), "%s", rest);
        }
        arg_path = relative;
    }

    char storage[1024];
    const char *argv[SOLAR_OS_PLUMB_ARGV_MAX + 1];
    size_t argc = 0;
    if (solar_os_plumb_build_argv(message, arg_path, storage, sizeof(storage),
            argv, SOLAR_OS_PLUMB_ARGV_MAX + 1, &argc) !=
        SOLAR_OS_PLUMB_ENCODE_OK) {
        return SOLAR_OS_PLUMB_DROPPED_MALFORMED;
    }
    const solar_os_plumb_create_result_t created = plumb->sessions->create(
        plumb->sessions->user, slug, rom_path, argv, argc);
    if (created == SOLAR_OS_PLUMB_CREATE_REFUSED) {
        return SOLAR_OS_PLUMB_DROPPED_UNRESOLVABLE;
    }
    if (created == SOLAR_OS_PLUMB_CREATE_BUSY) {
        return SOLAR_OS_PLUMB_DROPPED_BUSY;
    }
    if (created == SOLAR_OS_PLUMB_CREATE_FAILED) {
        return SOLAR_OS_PLUMB_DROPPED_FAILED;
    }
    return SOLAR_OS_PLUMB_DELIVERED;
}

/* ------------------------------------------------------------------ */
/* Startup sweep                                                       */

static void plumb_startup_sweep(solar_os_plumb_t *plumb)
{
    char names[SOLAR_OS_PLUMB_SCAN_MAX][SOLAR_OS_PLUMB_DROP_NAME_MAX];
    size_t count = 0;
    bool more = false;
    char detail[48];
    char drop_dir[SOLAR_OS_PLUMB_ROOT_MAX + 8];
    if (!plumb_under_root(plumb, SOLAR_OS_PLUMB_DROP_DIR,
            sizeof(SOLAR_OS_PLUMB_DROP_DIR) - 1, drop_dir, sizeof(drop_dir))) {
        return;
    }

    /* Remove strays page by page; every removal shifts the listing, so
     * each pass restarts from the top until a pass removes nothing. */
    size_t removed = 0;
    bool removed_this_pass;
    do {
        removed_this_pass = false;
        more = false;
        if (plumb->io->list(plumb->io->user, drop_dir, 0, names,
                SOLAR_OS_PLUMB_SCAN_MAX, &count, &more) != SOLAR_OS_PLUMB_OK) {
            break;
        }
        for (size_t i = 0; i < count; i++) {
            const size_t length = strlen(names[i]);
            const bool stray_tmp = length > 4 &&
                strcmp(names[i] + length - 4, ".tmp") == 0;
            const bool stray_claim = length > 6 &&
                strcmp(names[i] + length - 6, ".claim") == 0;
            if (!stray_tmp && !stray_claim) {
                continue;
            }
            char path[SOLAR_OS_PLUMB_ROOT_MAX + 48];
            snprintf(path, sizeof(path), "%s/%s", drop_dir, names[i]);
            if (plumb->io->remove(plumb->io->user, path) == SOLAR_OS_PLUMB_OK) {
                removed++;
                removed_this_pass = true;
            }
        }
    } while (removed_this_pass && more);
    snprintf(detail, sizeof(detail), "sweep drop removed=%zu", removed);
    plumb_log(plumb, SOLAR_OS_PLUMB_DROPPED_MALFORMED, "-", "-", detail);

    /* Undelivered open files in registered target directories. */
    size_t opens = 0;
    for (size_t i = 0; i < plumb->table.target_count; i++) {
        const solar_os_plumb_target_t *target = &plumb->table.targets[i];
        if (target->open_dir[0] == '\0') {
            continue;
        }
        bool pending = false;
        char path[SOLAR_OS_PLUMB_OPEN_DIR_MAX + 16];
        snprintf(path, sizeof(path), "%s/open", target->open_dir);
        if (plumb->io->exists(plumb->io->user, path, &pending) ==
                SOLAR_OS_PLUMB_OK &&
            pending) {
            /* open.tmp files are swept too. */
            char staged[SOLAR_OS_PLUMB_OPEN_DIR_MAX + 24];
            snprintf(staged, sizeof(staged), "%s/open.tmp", target->open_dir);
            bool staged_pending = false;
            if (plumb->io->exists(plumb->io->user, staged,
                    &staged_pending) == SOLAR_OS_PLUMB_OK &&
                staged_pending) {
                (void)plumb->io->remove(plumb->io->user, staged);
            }
            (void)plumb->io->remove(plumb->io->user, path);
            opens++;
        }
    }
    if (opens > 0) {
        plumb_log(plumb, SOLAR_OS_PLUMB_DROPPED_MALFORMED, "-", "-",
            "sweep opens");
    }
}

/* ------------------------------------------------------------------ */
/* Consumer tick                                                       */

void solar_os_plumb_init(solar_os_plumb_t *plumb,
    const solar_os_plumb_io_t *io, const solar_os_plumb_sessions_t *sessions,
    void (*now)(char *out, size_t capacity), uint32_t (*entropy)(void),
    const char *root)
{
    memset(plumb, 0, sizeof(*plumb));
    plumb->io = io;
    plumb->sessions = sessions;
    plumb->now = now;
    plumb->entropy = entropy;
    snprintf(plumb->root, sizeof(plumb->root), "%s",
        root != NULL && root[0] != '\0' ? root : SOLAR_OS_PLUMB_ROOT_DEFAULT);
}

bool solar_os_plumb_available(const solar_os_plumb_t *plumb)
{
    return plumb != NULL && plumb->available;
}

static bool plumb_drain_one(solar_os_plumb_t *plumb,
    const char *drop_dir, const char *name);

void solar_os_plumb_tick(solar_os_plumb_t *plumb)
{
    if (plumb == NULL || plumb->io == NULL) {
        return;
    }

    /* The consumer owns the layout: recreate any missing piece at
     * startup. Storage failures leave `available` false for this tick. */
    bool exists = false;
    if (plumb->io->exists(plumb->io->user, plumb->root, &exists) !=
        SOLAR_OS_PLUMB_OK) {
        plumb->available = false;
        return;
    }
    if (!exists) {
        char drop_dir[SOLAR_OS_PLUMB_ROOT_MAX + 8];
        if (plumb->io->mkdir(plumb->io->user, plumb->root) !=
                SOLAR_OS_PLUMB_OK ||
            !plumb_under_root(plumb, SOLAR_OS_PLUMB_DROP_DIR,
                sizeof(SOLAR_OS_PLUMB_DROP_DIR) - 1, drop_dir,
                sizeof(drop_dir)) ||
            plumb->io->mkdir(plumb->io->user, drop_dir) != SOLAR_OS_PLUMB_OK) {
            plumb->available = false;
            return;
        }
    }
    if (!plumb->available) {
        /* Service just appeared (or this is the first tick). */
        plumb->available = true;
        plumb->swept_done = false;
        plumb->log_loaded = false;
        plumb->log_len = 0;
        plumb->log[0] = '\0';
        memset(plumb->last, 0, sizeof(plumb->last));
        char drop_dir[SOLAR_OS_PLUMB_ROOT_MAX + 8];
        if (plumb_under_root(plumb, SOLAR_OS_PLUMB_DROP_DIR,
                sizeof(SOLAR_OS_PLUMB_DROP_DIR) - 1, drop_dir,
                sizeof(drop_dir))) {
            (void)plumb->io->mkdir(plumb->io->user, drop_dir);
        }
        bool have_version = false;
        char version_path[SOLAR_OS_PLUMB_ROOT_MAX + 8];
        if (plumb_under_root(plumb, SOLAR_OS_PLUMB_VERSION_FILE,
                sizeof(SOLAR_OS_PLUMB_VERSION_FILE) - 1, version_path,
                sizeof(version_path)) &&
            plumb->io->exists(plumb->io->user, version_path,
                &have_version) == SOLAR_OS_PLUMB_OK &&
            !have_version) {
            char version[8];
            const int written =
                snprintf(version, sizeof(version), "%u\n", SOLAR_OS_PLUMB_VERSION);
            (void)plumb->io->write(plumb->io->user, version_path, version,
                (size_t)written);
        }
    }
    plumb_refresh_table(plumb, SOLAR_OS_PLUMB_ROUTES_FILE,
        sizeof(SOLAR_OS_PLUMB_ROUTES_FILE) - 1, true);
    plumb_refresh_table(plumb, SOLAR_OS_PLUMB_TARGETS_FILE,
        sizeof(SOLAR_OS_PLUMB_TARGETS_FILE) - 1, false);
    if (!plumb->swept_done) {
        plumb_startup_sweep(plumb);
        plumb->swept_done = true;
    }
    plumb_load_log(plumb);

    /* Drain one page at a time: claim, deliver, remove, then rescan from
     * the top. Each claim turns a .msg into a .claim and each delivery
     * removes it, so every pass that delivers makes progress and the
     * drain ends when a full pass lists no pending message. */
    char names[SOLAR_OS_PLUMB_SCAN_MAX][SOLAR_OS_PLUMB_DROP_NAME_MAX];
    size_t count = 0;
    bool more = false;
    char drop_dir[SOLAR_OS_PLUMB_ROOT_MAX + 8];
    if (!plumb_under_root(plumb, SOLAR_OS_PLUMB_DROP_DIR,
            sizeof(SOLAR_OS_PLUMB_DROP_DIR) - 1, drop_dir, sizeof(drop_dir))) {
        return;
    }
    for (;;) {
        if (plumb->io->list(plumb->io->user, drop_dir, 0, names,
                SOLAR_OS_PLUMB_SCAN_MAX, &count, &more) != SOLAR_OS_PLUMB_OK) {
            return;
        }
        bool delivered = false;
        bool pending = false;
        for (size_t i = 0; i < count; i++) {
            const size_t name_length = strlen(names[i]);
            if (name_length <= 4 ||
                strcmp(names[i] + name_length - 4, ".msg") != 0) {
                continue; /* not a pending message */
            }
            pending = true;
            if (plumb_drain_one(plumb, drop_dir, names[i])) {
                delivered = true;
            }
        }
        if (!delivered || (!pending && !more)) {
            return;
        }
    }
}

/* Claim, parse, resolve, and deliver one pending drop file. Returns true
 * when the entry left the directory (delivered, rejected, or unclaimable
 * garbage); false when the rename failed and it stays pending for the
 * next pass. Every large buffer is the dispatcher's shared scratch, so
 * the consumer frame stays small. */
static bool plumb_drain_one(solar_os_plumb_t *plumb, const char *drop_dir,
    const char *name)
{
    const size_t name_length = strlen(name);
    if (name_length <= 4 || name_length - 4 > SOLAR_OS_PLUMB_SENDER_MAX) {
        /* An over-long sender id can never be claimed or routed: drop it
         * rather than block the queue behind it. */
        plumb_log(plumb, SOLAR_OS_PLUMB_DROPPED_MALFORMED, "-", "-",
            "sender id too long");
        char unclaimable[SOLAR_OS_PLUMB_ROOT_MAX + 48];
        snprintf(unclaimable, sizeof(unclaimable), "%s/%s", drop_dir, name);
        (void)plumb->io->remove(plumb->io->user, unclaimable);
        return true;
    }
    char sender[SOLAR_OS_PLUMB_SENDER_MAX + 1];
    memcpy(sender, name, name_length - 4);
    sender[name_length - 4] = '\0';

    char msg_path[SOLAR_OS_PLUMB_ROOT_MAX + 48];
    char claim_path[SOLAR_OS_PLUMB_ROOT_MAX + 48];
    snprintf(msg_path, sizeof(msg_path), "%s/%s", drop_dir, name);
    snprintf(claim_path, sizeof(claim_path), "%s/%s", drop_dir, name);
    memcpy(claim_path + strlen(claim_path) - 4, ".claim", 7); /* include NUL */

    /* Claim by renaming before reading: the rename is the commit point,
     * and a replacement renamed in afterwards survives. */
    if (plumb->io->rename(plumb->io->user, msg_path, claim_path) !=
        SOLAR_OS_PLUMB_OK) {
        return false;
    }

    size_t length = 0;
    const int read_err = plumb->io->read(plumb->io->user, claim_path,
        plumb->drop, sizeof(plumb->drop), &length);
    if (read_err != SOLAR_OS_PLUMB_OK) {
        (void)plumb->io->remove(plumb->io->user, claim_path);
        return true;
    }
    if (length == 0) {
        /* A zero-byte .msg is a protocol violation. */
        plumb_log(plumb, SOLAR_OS_PLUMB_DROPPED_MALFORMED, sender, "-",
            "empty");
        (void)plumb->io->remove(plumb->io->user, claim_path);
        return true;
    }

    const solar_os_plumb_parse_status_t parse_status = solar_os_plumb_parse(
        plumb->drop, length, &plumb->message);
    if (parse_status != SOLAR_OS_PLUMB_PARSE_OK) {
        char detail[48];
        snprintf(detail, sizeof(detail), "%s",
            plumb_parse_reason(parse_status));
        plumb_finish_detail(detail, sizeof(detail), &plumb->message);
        plumb_log(plumb, SOLAR_OS_PLUMB_DROPPED_MALFORMED, sender, "-",
            detail);
        (void)plumb->io->remove(plumb->io->user, claim_path);
        return true;
    }

    solar_os_plumb_resolve_via_t via = SOLAR_OS_PLUMB_VIA_DIRECT;
    const char *resolved_name = NULL;
    size_t resolved_length = 0;
    char resolved_target[SOLAR_OS_PLUMB_TARGET_MAX + 1];
    if (!solar_os_plumb_resolve(&plumb->message, &plumb->table, &via,
            &resolved_name, &resolved_length)) {
        char detail[64];
        snprintf(detail, sizeof(detail), "no route");
        plumb_finish_detail(detail, sizeof(detail), &plumb->message);
        plumb_log(plumb, SOLAR_OS_PLUMB_DROPPED_UNRESOLVABLE, sender, "-",
            detail);
        (void)plumb->io->remove(plumb->io->user, claim_path);
        return true;
    }
    if (resolved_length == 0 ||
        resolved_length > SOLAR_OS_PLUMB_TARGET_MAX) {
        plumb_log(plumb, SOLAR_OS_PLUMB_DROPPED_UNRESOLVABLE, sender, "-",
            "unknown target");
        (void)plumb->io->remove(plumb->io->user, claim_path);
        return true;
    }
    memcpy(resolved_target, resolved_name, resolved_length);
    resolved_target[resolved_length] = '\0';
    const solar_os_plumb_target_t *target =
        solar_os_plumb_find_target(&plumb->table, resolved_target);
    if (target == NULL) {
        /* An unknown target name is not an error at parse time;
         * existence is checked at dispatch — including the ROM
         * install tree. */
        char rom_path[SOLAR_OS_PLUMB_ROOT_MAX];
        char rom_workspace[SOLAR_OS_PLUMB_ROOT_MAX];
        if (plumb->io->rom_slug != NULL &&
            plumb->io->rom_slug(plumb->io->user, resolved_target,
                rom_path, sizeof(rom_path), rom_workspace,
                sizeof(rom_workspace)) == SOLAR_OS_PLUMB_OK) {
            char unresolvable_detail[64];
            size_t to_len = 0;
            const char *to_value =
                solar_os_plumb_find(&plumb->message, "to", &to_len);
            if (to_value != NULL &&
                to_len < sizeof(unresolvable_detail) - 16) {
                memcpy(unresolvable_detail, to_value, to_len);
                unresolvable_detail[to_len] = '\0';
            } else {
                strcpy(unresolvable_detail, resolved_target);
            }
            const solar_os_plumb_verdict_t verdict = plumb_deliver_rom(
                plumb, &plumb->message, sender, resolved_target, rom_path,
                rom_workspace);
            char detail[96];
            if (verdict == SOLAR_OS_PLUMB_DROPPED_UNRESOLVABLE) {
                snprintf(detail, sizeof(detail), "%s", unresolvable_detail);
            } else {
                detail[0] = '\0';
            }
            plumb_finish_detail(detail, sizeof(detail), &plumb->message);
            plumb_log(plumb, verdict, sender, resolved_target, detail);
            (void)plumb->io->remove(plumb->io->user, claim_path);
            return true;
        }
        plumb_log(plumb, SOLAR_OS_PLUMB_DROPPED_UNRESOLVABLE, sender, "-",
            "unknown target");
        (void)plumb->io->remove(plumb->io->user, claim_path);
        return true;
    }

    /* Build the unresolvable detail before delivery clobbers state. */
    char unresolvable_detail[64];
    size_t to_len = 0;
    const char *to_value = solar_os_plumb_find(&plumb->message, "to", &to_len);
    if (to_value != NULL && to_len < sizeof(unresolvable_detail) - 16) {
        memcpy(unresolvable_detail, to_value, to_len);
        unresolvable_detail[to_len] = '\0';
    } else {
        strcpy(unresolvable_detail, "no route");
    }

    const solar_os_plumb_verdict_t verdict = plumb_deliver(plumb,
        &plumb->message, sender, target, via);
    char detail[96];
    if (verdict == SOLAR_OS_PLUMB_DROPPED_UNRESOLVABLE) {
        snprintf(detail, sizeof(detail), "%s", unresolvable_detail);
    } else {
        detail[0] = '\0';
    }
    plumb_finish_detail(detail, sizeof(detail), &plumb->message);
    plumb_log(plumb, verdict, sender, target->name, detail);

    (void)plumb->io->remove(plumb->io->user, claim_path);
    return true;
}

/* ------------------------------------------------------------------ */
/* Shell plumb command                                                 */

#define PLUMB_SHELL_KEY_MAX 32
#define PLUMB_SHELL_PAIRS_MAX (SOLAR_OS_PLUMB_HEADER_MAX + 4)

typedef struct {
    const char *key;    /* points into the argv token */
    size_t key_len;
    const char *value;  /* points into the argv token */
    size_t value_len;
} plumb_shell_pair_t;

static bool plumb_word_is_key(const char *word, size_t length)
{
    if (length == 0 || length > SOLAR_OS_PLUMB_KEY_MAX) {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        if (!plumb_key_char_valid(word[i], i == 0)) {
            return false;
        }
    }
    return true;
}

typedef enum {
    PLUMB_SHELL_TOKEN_PATH = 0,
    PLUMB_SHELL_TOKEN_URL,
    PLUMB_SHELL_TOKEN_HEADER,
    PLUMB_SHELL_TOKEN_ERROR,
} plumb_shell_token_kind_t;

static plumb_shell_token_kind_t plumb_shell_classify(
    const solar_os_plumb_t *plumb, const char *token, size_t length,
    const char **word, size_t *word_len, const char **value,
    size_t *value_len)
{
    const char *colon = memchr(token, ':', length);
    if (colon == NULL) {
        return PLUMB_SHELL_TOKEN_PATH;
    }
    *word = token;
    *word_len = (size_t)(colon - token);
    *value = colon + 1;
    *value_len = length - *word_len - 1;

    if (solar_os_plumb_key_is_reserved(*word, *word_len) ||
        solar_os_plumb_key_is_transport(*word, *word_len)) {
        return PLUMB_SHELL_TOKEN_HEADER; /* keys cannot be shadowed */
    }
    if (*value_len >= 2 && (*value)[0] == '/' && (*value)[1] == '/') {
        return PLUMB_SHELL_TOKEN_URL;
    }
    char scheme[SOLAR_OS_PLUMB_SCHEME_MAX];
    if (*word_len + 1 < sizeof(scheme) && plumb->table.routes_valid) {
        memcpy(scheme, *word, *word_len);
        scheme[*word_len] = ':';
        scheme[*word_len + 1] = '\0';
        if (solar_os_plumb_route_scheme(&plumb->table, scheme,
                *word_len + 1) != NULL) {
            return PLUMB_SHELL_TOKEN_URL;
        }
    }
    if (plumb_word_is_key(*word, *word_len)) {
        return PLUMB_SHELL_TOKEN_HEADER;
    }
    return PLUMB_SHELL_TOKEN_ERROR;
}

static void plumb_shell_pairs_remove(plumb_shell_pair_t *pairs,
    size_t *count, const char *key)
{
    const size_t key_length = strlen(key);
    for (size_t i = 0; i < *count; i++) {
        if (pairs[i].key_len == key_length &&
            memcmp(pairs[i].key, key, key_length) == 0) {
            memmove(pairs + i, pairs + i + 1,
                (*count - i - 1) * sizeof(*pairs));
            (*count)--;
            return;
        }
    }
}

static void plumb_shell_pairs_append(plumb_shell_pair_t *pairs, size_t *count,
    const char *key, size_t key_len, const char *value, size_t value_len)
{
    if (*count >= PLUMB_SHELL_PAIRS_MAX) {
        return;
    }
    pairs[*count].key = key;
    pairs[*count].key_len = key_len;
    pairs[*count].value = value;
    pairs[*count].value_len = value_len;
    (*count)++;
}

static void plumb_shell_nonce(solar_os_plumb_t *plumb, char *out)
{
    static uint32_t counter;
    uint32_t value = plumb->entropy != NULL ? plumb->entropy() : ++counter;
    for (size_t i = 0; i < 8; i++) {
        const unsigned nibble = (value >> (i * 4)) & 0xfu;
        out[7 - i] = nibble < 10 ? (char)('0' + nibble) :
            (char)('a' + nibble - 10);
    }
    out[8] = '\0';
}

void solar_os_plumb_nonce_new(solar_os_plumb_t *plumb, char *out)
{
    if (out == NULL) {
        return;
    }
    plumb_shell_nonce(plumb, out);
}

static bool plumb_shell_line_fields(const char *line, size_t length,
    const char *fields[], size_t lengths[], size_t *field_count,
    size_t field_capacity)
{
    size_t count = 0;
    const char *cursor = line;
    const char *end = line + length;
    while (cursor < end && count < field_capacity) {
        while (cursor < end && (*cursor == ' ' || *cursor == '\t')) {
            cursor++;
        }
        if (cursor >= end) {
            break;
        }
        fields[count] = cursor;
        const char *start = cursor;
        while (cursor < end && *cursor != ' ' && *cursor != '\t') {
            cursor++;
        }
        lengths[count++] = (size_t)(cursor - start);
    }
    *field_count = count;
    return count >= 4;
}

static bool plumb_shell_log_match(const char *line, size_t length,
    const char *sender, const char *nonce)
{
    /* Fields: ts verdict sender target detail...; match the sender and
     * the final token id=<nonce>. */
    const char *fields[8];
    size_t lengths[8];
    size_t count = 0;
    if (!plumb_shell_line_fields(line, length, fields, lengths, &count, 8)) {
        return false;
    }
    const size_t sender_length = strlen(sender);
    if (!(lengths[2] == sender_length &&
          memcmp(fields[2], sender, sender_length) == 0)) {
        return false;
    }
    const size_t nonce_length = strlen(nonce);
    return lengths[count - 1] == nonce_length + 3 &&
        memcmp(fields[count - 1], "id=", 3) == 0 &&
        memcmp(fields[count - 1] + 3, nonce, nonce_length) == 0;
}

bool solar_os_plumb_check_outcome(const solar_os_plumb_t *plumb,
    const char *sender, const char *nonce, char *verdict,
    size_t verdict_size, char *target, size_t target_size)
{
    if (plumb == NULL || plumb->io == NULL || sender == NULL || nonce == NULL ||
        verdict == NULL || target == NULL || verdict_size == 0 ||
        target_size == 0) {
        return false;
    }
    char data[SOLAR_OS_PLUMB_LOG_MAX + 1];
    size_t length = 0;
    char path[SOLAR_OS_PLUMB_ROOT_MAX + 8];
    if (plumb_under_root(plumb, SOLAR_OS_PLUMB_LOG_FILE,
            sizeof(SOLAR_OS_PLUMB_LOG_FILE) - 1, path, sizeof(path))) {
        if (plumb->io->read(plumb->io->user, path, data,
                sizeof(data), &length) != SOLAR_OS_PLUMB_OK) {
            length = 0;
        }
        if (length > SOLAR_OS_PLUMB_LOG_MAX) {
            length = SOLAR_OS_PLUMB_LOG_MAX;
        }
    }
    /* The file is authoritative, but the RAM log may hold verdicts the file
     * write dropped (storage failures are silent). Merge any RAM tail the
     * file lacks so producers still correlate. */
    const char *ram = solar_os_plumb_log_buffer(plumb);
    if (ram != NULL && length > 0) {
        size_t ram_length = strlen(ram);
        if (ram_length > SOLAR_OS_PLUMB_LOG_MAX) {
            ram_length = SOLAR_OS_PLUMB_LOG_MAX;
        }
        size_t keep = ram_length < length ? ram_length : length;
        if (strncmp(ram + ram_length - keep, data + length - keep, keep) != 0) {
            const size_t space = sizeof(data) - 1 - length;
            const size_t extra = ram_length < space ? ram_length : space;
            memcpy(data + length, ram, extra);
            length += extra;
            data[length] = '\0';
        }
    }
    if (length == 0) {
        return false;
    }
    bool found = false;
    /* Lines are appended in order, so the last match is the newest. */
    const char *cursor = data;
    const char *end = data + length;
    while (cursor < end) {
        const char *newline = memchr(cursor, '\n', (size_t)(end - cursor));
        const char *line_end = newline != NULL ? newline : end;
        const size_t line_length = (size_t)(line_end - cursor);
        if (plumb_shell_log_match(cursor, line_length, sender, nonce)) {
            const char *fields[8];
            size_t lengths[8];
            size_t count = 0;
            if (plumb_shell_line_fields(cursor, line_length, fields, lengths,
                    &count, 8)) {
                size_t copy = lengths[1] < verdict_size - 1 ?
                    lengths[1] : verdict_size - 1;
                memcpy(verdict, fields[1], copy);
                verdict[copy] = '\0';
                copy = lengths[3] < target_size - 1 ?
                    lengths[3] : target_size - 1;
                memcpy(target, fields[3], copy);
                target[copy] = '\0';
                found = true;
            }
        }
        if (newline == NULL) {
            break;
        }
        cursor = line_end + 1;
    }
    return found;
}

static int plumb_shell_poll(solar_os_plumb_t *plumb, const char *nonce,
    char *verdict_out, size_t verdict_capacity, char *target_out,
    size_t target_capacity, solar_os_plumb_yield_fn yield, void *yield_user)
{
    for (size_t poll = 0; poll < PLUMB_POLL_LIMIT; poll++) {
        if (solar_os_plumb_check_outcome(plumb, SOLAR_OS_PLUMB_SHELL_SENDER,
                nonce, verdict_out, verdict_capacity, target_out,
                target_capacity)) {
            return (int)poll;
        }
        if (yield != NULL) {
            yield(yield_user);
        }
    }
    return -1;
}

int solar_os_plumb_shell_command(solar_os_plumb_t *plumb, int argc,
    char **argv, const char *cwd, solar_os_plumb_yield_fn yield,
    void *yield_user, solar_os_plumb_print_fn print, void *print_user)
{
    if (plumb == NULL || plumb->io == NULL) {
        return 1;
    }

    if (argc < 2) {
        print(print_user, "usage: plumb <path>");
        print(print_user, "       plumb <url>");
        print(print_user, "       plumb key:value ... [-- body]");
        return 2;
    }

    bool exists = false;
    if (plumb->io->exists(plumb->io->user, plumb->root, &exists) !=
            SOLAR_OS_PLUMB_OK ||
        !exists) {
        print(print_user, "plumb: not available");
        return 1;
    }

    plumb_shell_pair_t pairs[PLUMB_SHELL_PAIRS_MAX];
    size_t pair_count = 0;
    const char *body = NULL;
    char body_text[SOLAR_OS_PLUMB_MESSAGE_MAX];
    size_t body_len = 0;
    bool bare_seen = false;

    for (int i = 1; i < argc; i++) {
        const char *token = argv[i];
        const size_t length = strlen(token);
        if (strcmp(token, "--") == 0) {
            for (int j = i + 1; j < argc; j++) {
                const size_t token_length = strlen(argv[j]);
                if (body_len > 0 && body_len + 1 < sizeof(body_text)) {
                    body_text[body_len++] = ' ';
                }
                if (body_len + token_length + 1 > sizeof(body_text)) {
                    print(print_user, "plumb: body too long");
                    return 2;
                }
                memcpy(body_text + body_len, argv[j], token_length);
                body_len += token_length;
            }
            body_text[body_len] = '\0';
            body = body_text;
            break;
        }

        const char *word = NULL;
        size_t word_len = 0;
        const char *value = NULL;
        size_t value_len = 0;
        const plumb_shell_token_kind_t kind =
            plumb_shell_classify(plumb, token, length, &word, &word_len,
                &value, &value_len);
        if (kind == PLUMB_SHELL_TOKEN_PATH) {
            if (bare_seen) {
                print(print_user, "plumb: usage: one path token");
                return 2;
            }
            bare_seen = true;
            plumb_shell_pairs_append(pairs, &pair_count, "path", 4, token,
                length);
            continue;
        }
        if (kind == PLUMB_SHELL_TOKEN_URL) {
            plumb_shell_pairs_append(pairs, &pair_count, "url", 3, token,
                length);
            continue;
        }
        if (kind == PLUMB_SHELL_TOKEN_HEADER) {
            plumb_shell_pairs_append(pairs, &pair_count, word, word_len,
                value, value_len);
            continue;
        }
        print(print_user, "plumb: usage: unrecognized token");
        return 2;
    }

    /* The command always records src:shell, generates an id nonce, and
     * sets focus:yes; wdir records the composing directory. */
    plumb_shell_pairs_remove(pairs, &pair_count, "src");
    plumb_shell_pairs_remove(pairs, &pair_count, "id");
    plumb_shell_pairs_remove(pairs, &pair_count, "focus");
    if (cwd != NULL) {
        plumb_shell_pairs_remove(pairs, &pair_count, "wdir");
        plumb_shell_pairs_append(pairs, &pair_count, "wdir", 4, cwd,
            strlen(cwd));
    }
    plumb_shell_pairs_append(pairs, &pair_count, "src", 3,
        SOLAR_OS_PLUMB_SHELL_SENDER, 5);
    char nonce[9];
    plumb_shell_nonce(plumb, nonce);
    plumb_shell_pairs_append(pairs, &pair_count, "id", 2, nonce, 8);
    plumb_shell_pairs_append(pairs, &pair_count, "focus", 5, "yes", 3);

    /* Serialize the message. */
    char text[SOLAR_OS_PLUMB_MESSAGE_MAX + 1];
    size_t used = 0;
    for (size_t i = 0; i < pair_count; i++) {
        if (used + pairs[i].key_len + 1 + pairs[i].value_len + 1 >
                sizeof(text)) {
            print(print_user, "plumb: message too long");
            return 1;
        }
        memcpy(text + used, pairs[i].key, pairs[i].key_len);
        used += pairs[i].key_len;
        text[used++] = ':';
        memcpy(text + used, pairs[i].value, pairs[i].value_len);
        used += pairs[i].value_len;
        text[used++] = '\n';
    }
    if (body != NULL) {
        text[used++] = '\n';
        if (used + body_len + 1 > sizeof(text)) {
            print(print_user, "plumb: message too long");
            return 1;
        }
        memcpy(text + used, body, body_len);
        used += body_len;
    }

    /* Validate before dropping: a rejected message is never staged. */
    solar_os_plumb_message_t check;
    if (solar_os_plumb_parse(text, used, &check) !=
        SOLAR_OS_PLUMB_PARSE_OK) {
        print(print_user, "plumb: message rejected");
        return 1;
    }

    char staged[SOLAR_OS_PLUMB_ROOT_MAX + 48];
    char final_path[SOLAR_OS_PLUMB_ROOT_MAX + 48];
    snprintf(staged, sizeof(staged), "%s/%s/shell.tmp", plumb->root,
        SOLAR_OS_PLUMB_DROP_DIR);
    snprintf(final_path, sizeof(final_path), "%s/%s/shell.msg", plumb->root,
        SOLAR_OS_PLUMB_DROP_DIR);
    if (plumb->io->write(plumb->io->user, staged, text, used) !=
            SOLAR_OS_PLUMB_OK ||
        plumb->io->rename(plumb->io->user, staged, final_path) !=
            SOLAR_OS_PLUMB_OK) {
        (void)plumb->io->remove(plumb->io->user, staged);
        print(print_user, "plumb: failed");
        return 1;
    }

    char verdict[32];
    char target[32];
    const int poll = plumb_shell_poll(plumb, nonce, verdict, sizeof(verdict),
        target, sizeof(target), yield, yield_user);
    if (poll < 0) {
        print(print_user, "plumb: no response (message may be queued)");
        return 2;
    }
    if (strcmp(verdict, "delivered") == 0) {
        char line[64];
        snprintf(line, sizeof(line), "plumb: delivered to %s", target);
        print(print_user, line);
        return 0;
    }
    if (strcmp(verdict, "dropped-unresolvable") == 0) {
        size_t to_len = 0;
        const char *to = solar_os_plumb_find(&check, "to", &to_len);
        char token[64];
        if (to != NULL && to_len < sizeof(token)) {
            memcpy(token, to, to_len);
            token[to_len] = '\0';
        } else {
            snprintf(token, sizeof(token), "%s", argv[1]);
        }
        char line[96];
        snprintf(line, sizeof(line), "plumb: no handler for %s", token);
        print(print_user, line);
        return 1;
    }
    if (strcmp(verdict, "dropped-busy") == 0) {
        char line[96];
        snprintf(line, sizeof(line),
            "plumb: %s is running (open files unsupported)", target);
        print(print_user, line);
        return 1;
    }
    if (strcmp(verdict, "dropped-malformed") == 0) {
        print(print_user, "plumb: message rejected");
        return 1;
    }
    print(print_user, "plumb: failed");
    return 1;
}

const char *solar_os_plumb_log_buffer(const solar_os_plumb_t *plumb)
{
    return plumb != NULL ? plumb->log : NULL;
}

/* ------------------------------------------------------------------ */
/* Producer post                                                       */

int solar_os_plumb_post(solar_os_plumb_t *plumb, const char *sender,
    const char *message, size_t length)
{
    if (plumb == NULL || plumb->io == NULL || sender == NULL ||
        message == NULL || !solar_os_plumb_sender_valid(sender)) {
        return SOLAR_OS_PLUMB_ERR_MALFORMED;
    }
    solar_os_plumb_message_t check;
    if (solar_os_plumb_parse(message, length, &check) !=
        SOLAR_OS_PLUMB_PARSE_OK) {
        return SOLAR_OS_PLUMB_ERR_MALFORMED;
    }

    char staged[SOLAR_OS_PLUMB_ROOT_MAX + 48];
    char final_path[SOLAR_OS_PLUMB_ROOT_MAX + 48];
    if ((size_t)snprintf(staged, sizeof(staged), "%s/%s/%s.tmp",
            plumb->root, SOLAR_OS_PLUMB_DROP_DIR, sender) >= sizeof(staged) ||
        (size_t)snprintf(final_path, sizeof(final_path), "%s/%s/%s.msg",
            plumb->root, SOLAR_OS_PLUMB_DROP_DIR, sender) >=
            sizeof(final_path)) {
        return SOLAR_OS_PLUMB_ERR_MALFORMED;
    }
    for (int attempt = 0; attempt < 2; attempt++) {
        if (plumb->io->write(plumb->io->user, staged, message, length) !=
            SOLAR_OS_PLUMB_OK) {
            return SOLAR_OS_PLUMB_ERR_IO;
        }
        if (plumb->io->rename(plumb->io->user, staged, final_path) ==
            SOLAR_OS_PLUMB_OK) {
            /* Nudge the consumer so interactive producers see their
             * outcome on the next pass instead of waiting a full tick. */
            plumb->wake = true;
            return SOLAR_OS_PLUMB_OK;
        }
        /* The rename can race the startup sweep deleting the .tmp; rewrite
         * and retry once. */
    }
    (void)plumb->io->remove(plumb->io->user, staged);
    return SOLAR_OS_PLUMB_ERR_IO;
}
