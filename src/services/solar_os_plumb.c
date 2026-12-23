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





/* Echo the id nonce as the final whitespace-free token. */
static bool plumb_focus_wanted(const solar_os_plumb_message_t *message)
{
    size_t length = 0;
    const char *value = solar_os_plumb_find(message, "focus", &length);
    return value != NULL && plumb_range_is(value, length, "yes");
}

/* ------------------------------------------------------------------ */
/* Handoff (the router "arranges" the target side)                     */

static solar_os_plumb_verdict_t plumb_deliver(solar_os_plumb_t *plumb,
    const solar_os_plumb_message_t *message,
    const solar_os_plumb_target_t *target)
{
    const bool focus = plumb_focus_wanted(message);
    const char *target_name = target->name;

    if (target->open_dir[0] != '\0') {
        /* Open-file delivery: stage <open-dir>/open atomically. */
        (void)plumb->io->mkdir(plumb->io->user, target->open_dir);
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

        char path[SOLAR_OS_PLUMB_OPEN_DIR_MAX + 16];
        snprintf(path, sizeof(path), "%s/open", target->open_dir);
        /* A pending open means the previous request was never consumed:
         * the newer request replaces it atomically (staged rename), which
         * is also what keeps valid requests from sticking. */

        char staged[SOLAR_OS_PLUMB_OPEN_DIR_MAX + 24];
        snprintf(staged, sizeof(staged), "%s/open.tmp", target->open_dir);
        if (plumb->io->write(plumb->io->user, staged, request, request_len) !=
                SOLAR_OS_PLUMB_OK ||
            plumb->io->rename(plumb->io->user, staged, path) !=
                SOLAR_OS_PLUMB_OK) {
            (void)plumb->io->remove(plumb->io->user, staged);
            return SOLAR_OS_PLUMB_DROPPED_FAILED;
        }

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

/* Deliver a resolved request to an installed ROM slug: argv-only delivery
 * whose workspace is the ROM's directory (its plumb working root). */
static solar_os_plumb_verdict_t plumb_deliver_rom(solar_os_plumb_t *plumb,
    const solar_os_plumb_message_t *message, const char *slug,
    const char *rom_path, const char *workspace)
{
    if (plumb->sessions == NULL) {
        return SOLAR_OS_PLUMB_DROPPED_FAILED;
    }
    const solar_os_plumb_session_state_t state =
        plumb->sessions->state_of(plumb->sessions->user, slug);
    if (state != SOLAR_OS_PLUMB_SESSION_NONE) {
        return SOLAR_OS_PLUMB_DROPPED_BUSY;
    }

    char resolved[SOLAR_OS_PLUMB_PATH_VALUE_MAX + 1];
    const solar_os_plumb_path_status_t path_status = solar_os_plumb_resolve_path(
        message, workspace, resolved, sizeof(resolved));
    if (path_status != SOLAR_OS_PLUMB_PATH_OK &&
        path_status != SOLAR_OS_PLUMB_PATH_ABSENT) {
        return SOLAR_OS_PLUMB_DROPPED_MALFORMED;
    }
    char storage[1024];
    const char *argv[SOLAR_OS_PLUMB_ARGV_MAX + 1];
    size_t argc = 0;
    if (solar_os_plumb_build_argv(message,
            path_status == SOLAR_OS_PLUMB_PATH_OK ? resolved : NULL, storage,
            sizeof(storage), argv, SOLAR_OS_PLUMB_ARGV_MAX + 1, &argc) !=
        SOLAR_OS_PLUMB_ENCODE_OK) {
        return SOLAR_OS_PLUMB_DROPPED_MALFORMED;
    }
    const solar_os_plumb_create_result_t created = plumb->sessions->create(
        plumb->sessions->user, "uxn", rom_path, argv, argc);
    if (created == SOLAR_OS_PLUMB_CREATE_REFUSED) {
        return SOLAR_OS_PLUMB_DROPPED_UNRESOLVABLE;
    }
    if (created == SOLAR_OS_PLUMB_CREATE_FAILED) {
        return SOLAR_OS_PLUMB_DROPPED_FAILED;
    }
    return SOLAR_OS_PLUMB_DELIVERED;
}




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

/* ------------------------------------------------------------------ */
/* On-demand dispatch                                                  */

static void plumb_seed_table(solar_os_plumb_t *plumb, const char *name,
    const char *content)
{
    char path[SOLAR_OS_PLUMB_ROOT_MAX + 16];
    if (!plumb_under_root(plumb, name, strlen(name), path, sizeof(path))) {
        return;
    }
#if defined(PLUMB_HAS_ESP_LOG)
    ESP_LOGI("plumb_dbg", "seed check %s exists...", path);
#endif
    bool exists = false;
    if (plumb->io->exists(plumb->io->user, path, &exists) != SOLAR_OS_PLUMB_OK ||
        exists) {
        return; /* never overwrite operator edits */
    }
    (void)plumb->io->write(plumb->io->user, path, content, strlen(content));
}

static const char plumb_default_routes[] =
    "# kind   token      target\n"
    "ext      .md        edit\n"
    "ext      .txt       edit\n"
    "ext      .log       less\n"
    "ext      .epub      reader\n";

static const char plumb_default_targets[] =
    "# name     open-dir ('-' = argv-only)\n"
    "edit       -\n"
    "less       -\n"
    "reader     -\n";

void solar_os_plumb_init(solar_os_plumb_t *plumb,
    const solar_os_plumb_io_t *io, const solar_os_plumb_sessions_t *sessions,
    const char *root)
{
    memset(plumb, 0, sizeof(*plumb));
    plumb->io = io;
    plumb->sessions = sessions;
    snprintf(plumb->root, sizeof(plumb->root), "%s",
        root != NULL && root[0] != '\0' ? root : SOLAR_OS_PLUMB_ROOT_DEFAULT);

    /* Announce the dispatcher on first use: the tree, the version marker
     * and the default tables, never overwriting operator edits. */
    char drop_dir[SOLAR_OS_PLUMB_ROOT_MAX + 8];
    (void)plumb->io->mkdir(plumb->io->user, plumb->root);
    if (plumb_under_root(plumb, "drop", 4, drop_dir, sizeof(drop_dir))) {
        (void)plumb->io->mkdir(plumb->io->user, drop_dir);
    }
    bool have_version = false;
    char version_path[SOLAR_OS_PLUMB_ROOT_MAX + 12];
    if (plumb_under_root(plumb, "version", 7, version_path,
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
    plumb_seed_table(plumb, "routes", plumb_default_routes);
    plumb_seed_table(plumb, "targets", plumb_default_targets);
}

/* Dispatch runs serialized in the runtime loop, so the scratch lives here
 * instead of the caller's stack: the message text, the table text and the
 * parsed tables together would overflow an 8-12 KiB task stack. */
static char plumb_dispatch_text[SOLAR_OS_PLUMB_MESSAGE_MAX + 1];
static char plumb_dispatch_tables[SOLAR_OS_PLUMB_TABLE_TEXT_MAX];
static solar_os_plumb_table_t plumb_dispatch_parsed;

int solar_os_plumb_dispatch(solar_os_plumb_t *plumb,
    const solar_os_plumb_request_v1_t *request,
    solar_os_plumb_result_v1_t *result)
{
    if (plumb == NULL || plumb->io == NULL || request == NULL ||
        result == NULL) {
        return SOLAR_OS_PLUMB_ERR_MALFORMED;
    }
    memset(result, 0, sizeof(*result));
    snprintf(result->target, sizeof(result->target), "-");

    /* Build the message text from the request fields: the same grammar a
     * drop file carries, resolved in memory. */
    char *text = plumb_dispatch_text;
    size_t used = 0;
#if defined(PLUMB_HAS_ESP_LOG)
    ESP_LOGI("plumb_dbg", "dispatch: to=%s url=%s path=%s wdir=%s pos=%s focus=%d",
        request->to ? request->to : "-",
        request->url ? request->url : "-",
        request->path ? request->path : "-",
        request->wdir ? request->wdir : "-",
        request->position ? request->position : "-",
        request->focus);
#endif
    bool focus = request->focus;
    if (request->to != NULL) {
        used += (size_t)snprintf(text + used, (size_t)(SOLAR_OS_PLUMB_MESSAGE_MAX + 1) - used,
            "to: %s\n", request->to);
    }
    if (request->url != NULL) {
        used += (size_t)snprintf(text + used, (size_t)(SOLAR_OS_PLUMB_MESSAGE_MAX + 1) - used,
            "url: %s\n", request->url);
    }
    if (request->path != NULL) {
        used += (size_t)snprintf(text + used, (size_t)(SOLAR_OS_PLUMB_MESSAGE_MAX + 1) - used,
            "path: %s\n", request->path);
    }
    if (request->wdir != NULL) {
        used += (size_t)snprintf(text + used, (size_t)(SOLAR_OS_PLUMB_MESSAGE_MAX + 1) - used,
            "wdir: %s\n", request->wdir);
    }
    if (request->position != NULL) {
        used += (size_t)snprintf(text + used, (size_t)(SOLAR_OS_PLUMB_MESSAGE_MAX + 1) - used,
            "position: %s\n", request->position);
    }
    if (focus) {
        used += (size_t)snprintf(text + used, (size_t)(SOLAR_OS_PLUMB_MESSAGE_MAX + 1) - used, "focus: yes\n");
    }
    if (request->body != NULL && request->body_length != 0) {
        used += (size_t)snprintf(text + used, (size_t)(SOLAR_OS_PLUMB_MESSAGE_MAX + 1) - used, "\n");
        if (used + request->body_length + 1 > sizeof(text)) {
            return SOLAR_OS_PLUMB_ERR_MALFORMED;
        }
        memcpy(text + used, request->body, request->body_length);
        used += request->body_length;
        text[used] = '\0';
    }
    if (used == 0 || used > SOLAR_OS_PLUMB_MESSAGE_MAX) {
        return SOLAR_OS_PLUMB_ERR_MALFORMED;
    }

    solar_os_plumb_message_t message;
#if defined(PLUMB_HAS_ESP_LOG)
    ESP_LOGI("plumb_dbg", "dispatch text: [%.*s] len=%zu", (int)used, text,
        used);
#endif
    const solar_os_plumb_parse_status_t parse_status =
        solar_os_plumb_parse(text, used, &message);
#if defined(PLUMB_HAS_ESP_LOG)
    ESP_LOGI("plumb_dbg", "dispatch parse: len=%zu status=%d ts=%d", used,
        (int)parse_status, (int)parse_status != SOLAR_OS_PLUMB_PARSE_OK
            ? (int)parse_status : 0);
#endif
    if (parse_status != SOLAR_OS_PLUMB_PARSE_OK) {
        return SOLAR_OS_PLUMB_ERR_MALFORMED;
    }

    /* Routing tables: read fresh per dispatch so operator edits apply at
     * the next handoff without any resident state. */
    solar_os_plumb_table_t *table = &plumb_dispatch_parsed;
    memset(table, 0, sizeof(*table));
    char table_path[SOLAR_OS_PLUMB_ROOT_MAX + 16];
    char *table_text = plumb_dispatch_tables;
    size_t table_len = 0;
    if (plumb_under_root(plumb, "routes", 6, table_path, sizeof(table_path)) &&
        plumb->io->read(plumb->io->user, table_path, table_text,
            (size_t)SOLAR_OS_PLUMB_TABLE_TEXT_MAX, &table_len) == SOLAR_OS_PLUMB_OK) {
        solar_os_plumb_parse_routes(table_text, table_len, table);
    }
    table_len = 0;
    if (plumb_under_root(plumb, "targets", 7, table_path, sizeof(table_path)) &&
        plumb->io->read(plumb->io->user, table_path, table_text,
            (size_t)SOLAR_OS_PLUMB_TABLE_TEXT_MAX, &table_len) == SOLAR_OS_PLUMB_OK) {
        solar_os_plumb_parse_targets(table_text, table_len, table);
    }

    solar_os_plumb_resolve_via_t via = SOLAR_OS_PLUMB_VIA_DIRECT;
    const char *resolved_name = NULL;
    size_t resolved_length = 0;
    if (!solar_os_plumb_resolve(&message, table, &via, &resolved_name,
            &resolved_length)) {
        return SOLAR_OS_PLUMB_ERR_REFUSED;
    }
    if (resolved_length == 0 || resolved_length > SOLAR_OS_PLUMB_TARGET_MAX) {
        return SOLAR_OS_PLUMB_ERR_REFUSED;
    }
    char target_name[SOLAR_OS_PLUMB_TARGET_MAX + 1];
    memcpy(target_name, resolved_name, resolved_length);
    target_name[resolved_length] = '\0';
    snprintf(result->target, sizeof(result->target), "%s", target_name);

    const solar_os_plumb_target_t *target =
        solar_os_plumb_find_target(table, target_name);
    if (target == NULL) {
        /* An unknown target name is checked at dispatch — including the
         * ROM install tree. */
        char rom_path[SOLAR_OS_PLUMB_ROOT_MAX];
        char rom_workspace[SOLAR_OS_PLUMB_ROOT_MAX];
        if (plumb->io->rom_slug != NULL &&
            plumb->io->rom_slug(plumb->io->user, target_name, rom_path,
                sizeof(rom_path), rom_workspace,
                sizeof(rom_workspace)) == SOLAR_OS_PLUMB_OK) {
            const solar_os_plumb_verdict_t verdict =
                plumb_deliver_rom(plumb, &message, target_name,
                    rom_path, rom_workspace);
            result->verdict = verdict;
            return verdict == SOLAR_OS_PLUMB_DELIVERED
                ? SOLAR_OS_PLUMB_OK : SOLAR_OS_PLUMB_ERR_FAILED;
        }
        return SOLAR_OS_PLUMB_ERR_REFUSED;
    }

    const solar_os_plumb_verdict_t verdict =
        plumb_deliver(plumb, &message, target);
    result->verdict = verdict;
    return verdict == SOLAR_OS_PLUMB_DELIVERED
        ? SOLAR_OS_PLUMB_OK : SOLAR_OS_PLUMB_ERR_FAILED;
}


/* ------------------------------------------------------------------ */
/* Shell plumb command                                                 */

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

static plumb_shell_token_kind_t plumb_shell_classify(const char *token,
    size_t length, const char **word, size_t *word_len, const char **value,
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
    if (*word_len == 4 && strncmp(token, "path", 4) == 0) {
        return PLUMB_SHELL_TOKEN_PATH;
    }
    if (plumb_word_is_key(token, *word_len)) {
        return PLUMB_SHELL_TOKEN_HEADER;
    }
    /* A scheme-shaped prefix on an otherwise URL token. */
    if (*word_len >= 3 && *value_len != 0) {
        return PLUMB_SHELL_TOKEN_URL;
    }
    return PLUMB_SHELL_TOKEN_ERROR;
}

int solar_os_plumb_shell_command(solar_os_plumb_t *plumb, int argc,
    char **argv, const char *cwd, solar_os_plumb_yield_fn yield,
    void *yield_user, solar_os_plumb_print_fn print, void *print_user)
{
    (void)yield;
    (void)yield_user;
    if (plumb == NULL || plumb->io == NULL) {
        print(print_user, "plumb: not available");
        return 1;
    }
    if (argc < 2) {
        print(print_user, "usage: plumb <path>");
        print(print_user, "       plumb <url>");
        print(print_user, "       plumb key:value ... [-- body]");
        print(print_user, "tables: edit /<volume>/.plumb/routes and /.plumb/targets");
        return 2;
    }

    solar_os_plumb_request_v1_t request = {0};
    char body[SOLAR_OS_PLUMB_MESSAGE_MAX];
    size_t body_len = 0;
    const char *position = NULL;
    char position_text[32];
    bool bare_seen = false;

    for (int i = 1; i < argc; i++) {
        const char *token = argv[i];
        const size_t length = strlen(token);
        if (strcmp(token, "--") == 0) {
            for (int j = i + 1; j < argc; j++) {
                const size_t token_length = strlen(argv[j]);
                if (body_len > 0 && body_len + 1 < sizeof(body)) {
                    body[body_len++] = ' ';
                }
                if (body_len + token_length + 1 > sizeof(body)) {
                    print(print_user, "plumb: body too long");
                    return 2;
                }
                memcpy(body + body_len, argv[j], token_length);
                body_len += token_length;
            }
            body[body_len] = '\0';
            request.body = body;
            request.body_length = body_len;
            break;
        }

        const char *word = NULL;
        size_t word_len = 0;
        const char *value = NULL;
        size_t value_len = 0;
        const plumb_shell_token_kind_t kind =
            plumb_shell_classify(token, length, &word, &word_len, &value,
                &value_len);
        if (kind == PLUMB_SHELL_TOKEN_PATH) {
            /* The classify paths a bare token or an explicit `path:...`
             * here; strip the prefix so the request carries the value. */
            if (word_len == 4 && strncmp(word, "path", 4) == 0) {
                while (*value == ' ') {
                    value++;
                    value_len--;
                }
                static char path_value[SOLAR_OS_PLUMB_PATH_VALUE_MAX + 1];
                snprintf(path_value, sizeof(path_value), "%.*s",
                    (int)value_len, value);
                request.path = path_value;
            } else {
                request.path = token;
            }
            bare_seen = true;
            continue;
        }
        if (kind == PLUMB_SHELL_TOKEN_URL) {
            request.url = token;
            continue;
        }
        if (kind == PLUMB_SHELL_TOKEN_HEADER) {
            if (word_len == 5 && strncmp(word, "focus", word_len) == 0) {
                request.focus = value_len != 0 && value[0] != '-';
                continue;
            }
            if (word_len == 4 && strncmp(word, "wdir", word_len) == 0) {
                request.wdir = value;
                continue;
            }
            if (word_len == 8 && strncmp(word, "position", word_len) == 0) {
                snprintf(position_text, sizeof(position_text), "%.*s",
                    (int)value_len, value);
                position = position_text;
                continue;
            }
            if (word_len == 4 && strncmp(word, "path", word_len) == 0) {
                request.path = value;
                continue;
            }
            if (word_len == 2 && strncmp(word, "to", word_len) == 0) {
                request.to = value;
                continue;
            }
        }
        print(print_user, "plumb: usage: unrecognized token");
        return 2;
    }
    if (!bare_seen && request.url == NULL && request.to == NULL) {
        print(print_user, "plumb: nothing to hand off");
        return 2;
    }
    if (cwd != NULL && request.wdir == NULL && request.path != NULL &&
        request.path[0] != '/') {
        request.wdir = cwd;
    }
    request.position = position;

    solar_os_plumb_result_v1_t result;
    const int status =
        solar_os_plumb_dispatch(plumb, &request, &result);
    if (status == SOLAR_OS_PLUMB_ERR_MALFORMED) {
        print(print_user, "plumb: message rejected");
        return 2;
    }
    if (status == SOLAR_OS_PLUMB_ERR_REFUSED) {
        print(print_user, "plumb: no handler");
        return 1;
    }
    if (status != SOLAR_OS_PLUMB_OK) {
        print(print_user, "plumb: failed");
        return 1;
    }
    print(print_user, "plumb: delivered");
    return 0;
}
