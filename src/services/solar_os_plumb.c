/* Plumb core: message grammar, path resolution, encoding, routing tables,
 * resolver and log. See solar_os_plumb.h and doc/design/plumb.md. */

#include "solar_os_plumb.h"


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
               field[0] != '/') {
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
    if (text == NULL || table == NULL || memchr(text, '\0', length) != NULL) {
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
    bool positional_url = false;
    const char *path_value = resolved_path;
    if (path_value == NULL) {
        path_value = solar_os_plumb_find(message, "path", &path_len);
        if (path_value == NULL) {
            path_value = solar_os_plumb_find(message, "url", &path_len);
            positional_url = true;
        }
        if (path_value == NULL) {
            return SOLAR_OS_PLUMB_ENCODE_NO_PATH;
        }
    } else {
        path_len = strlen(resolved_path);
    }
    if (path_len == 0 || path_value[0] == '-') {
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
            (positional_url && plumb_key_is(header, "url")) ||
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
/* Job configuration and on-demand delivery                            */

const char solar_os_plumb_default_config[] =
    "key ctrl+p\n"
    "scheme http: web\n"
    "scheme https: web\n"
    "ext .md edit\n"
    "ext .txt edit\n"
    "ext .log less\n"
    "ext .epub reader\n";

bool solar_os_plumb_configure(const char *text, size_t length,
    solar_os_plumb_table_t *table, uint8_t *key)
{
    if (!text || !table || !key || length > SOLAR_OS_PLUMB_CONFIG_MAX ||
        !plumb_utf8_valid(text, length)) return false;
    for (size_t i = 0; i < length; i++) {
        const unsigned char ch = (unsigned char)text[i];
        if ((ch < 0x20 && ch != '\t' && ch != '\r' && ch != '\n') || ch == 0x7f) return false;
    }
    memset(table, 0, sizeof(*table));
    *key = SOLAR_OS_PLUMB_DEFAULT_KEY;
    const char *end = text + length;
    bool key_seen = false;
    while (text < end) {
        const char *newline = memchr(text, '\n', (size_t)(end - text));
        const char *line_end = newline ? newline : end;
        const char *cursor = text;
        const char *field;
        size_t field_len;
        if (plumb_token_next(&cursor, line_end, &field, &field_len) && field[0] != '#') {
            if (plumb_range_is(field, field_len, "key")) {
                if (key_seen || !plumb_token_next(&cursor, line_end, &field, &field_len) ||
                    field_len != 6 || !plumb_token_ci_is(field, 5, "ctrl+") ||
                    plumb_lower(field[5]) < 'a' || plumb_lower(field[5]) > 'z') return false;
                *key = (uint8_t)(plumb_lower(field[5]) - 'a' + 1);
                if (plumb_token_next(&cursor, line_end, &field, &field_len)) return false;
                key_seen = true;
            } else if (plumb_range_is(field, field_len, "target")) {
                if (!plumb_parse_table_line(cursor, (size_t)(line_end - cursor), table, false)) return false;
            } else if (!plumb_parse_table_line(text, (size_t)(line_end - text), table, true)) {
                return false;
            }
        }
        text = newline ? newline + 1 : end;
    }
    table->routes_valid = true;
    table->targets_valid = true;
    return true;
}

static bool plumb_append_header(char *out, size_t capacity, size_t *used,
    const char *key, const char *value)
{
    if (!value) return true;
    size_t length = 0;
    while (length <= SOLAR_OS_PLUMB_VALUE_MAX && value[length]) {
        const unsigned char ch = (unsigned char)value[length];
        if (ch < 0x20 || ch == 0x7f) return false;
        length++;
    }
    if (length > SOLAR_OS_PLUMB_VALUE_MAX || *used >= capacity) return false;
    const int written = snprintf(out + *used, capacity - *used, "%s:%s\n", key, value);
    if (written < 0 || (size_t)written >= capacity - *used) return false;
    *used += (size_t)written;
    return true;
}

static bool plumb_encode_request(const solar_os_plumb_request_v1_t *request, solar_os_plumb_workspace_t *work)
{
    size_t used = 0;
    char *text = work->text;
    const size_t capacity = sizeof(work->text);
    if (!plumb_append_header(text, capacity, &used, "to", request->to) ||
        !plumb_append_header(text, capacity, &used, "url", request->url) ||
        !plumb_append_header(text, capacity, &used, "path", request->path) ||
        !plumb_append_header(text, capacity, &used, "wdir", request->wdir) ||
        !plumb_append_header(text, capacity, &used, "focus", request->focus ? "yes" : "no")) return false;
    if (request->position) {
        size_t value = 0, column = 0;
        solar_os_plumb_position_kind_t kind = solar_os_plumb_parse_position(request->position, &value, &column);
        if (kind == SOLAR_OS_PLUMB_POSITION_NONE) return false;
        char number[16];
        snprintf(number, sizeof(number), "%zu", value);
        if (!plumb_append_header(text, capacity, &used,
                kind == SOLAR_OS_PLUMB_POSITION_OFFSET ? "cursor" : "line", number)) return false;
        if (kind == SOLAR_OS_PLUMB_POSITION_LINE_COL) {
            snprintf(number, sizeof(number), "%zu", column);
            if (!plumb_append_header(text, capacity, &used, "col", number)) return false;
        }
    }
    if (request->body_length) {
        if (!request->body || used >= capacity - 1 || request->body_length > capacity - used - 2) return false;
        text[used++] = '\n';
        memcpy(text + used, request->body, request->body_length);
        used += request->body_length;
        text[used] = '\0';
    }
    return solar_os_plumb_parse(text, used, &work->message) == SOLAR_OS_PLUMB_PARSE_OK;
}

static solar_os_plumb_verdict_t plumb_create(solar_os_plumb_t *plumb,
    const solar_os_plumb_message_t *message, const char *target,
    const char *rom_path, const char *workspace, solar_os_plumb_workspace_t *work)
{
    if (!plumb->sessions || plumb->sessions->state_of(plumb->sessions->user, target) != SOLAR_OS_PLUMB_SESSION_NONE)
        return SOLAR_OS_PLUMB_DROPPED_BUSY;
    if (message->body_len) return SOLAR_OS_PLUMB_DROPPED_MALFORMED;
    size_t focus_len;
    const char *focus = solar_os_plumb_find(message, "focus", &focus_len);
    if (!focus || !plumb_range_is(focus, focus_len, "yes")) return SOLAR_OS_PLUMB_DROPPED_BUSY;
    char resolved[SOLAR_OS_PLUMB_PATH_VALUE_MAX + 1];
    solar_os_plumb_path_status_t status = solar_os_plumb_resolve_path(message, workspace, resolved, sizeof(resolved));
    if (status != SOLAR_OS_PLUMB_PATH_OK && status != SOLAR_OS_PLUMB_PATH_ABSENT)
        return SOLAR_OS_PLUMB_DROPPED_MALFORMED;
    const char *argv[SOLAR_OS_PLUMB_ARGV_MAX + 1];
    size_t argc = 0;
    if (status == SOLAR_OS_PLUMB_PATH_OK || solar_os_plumb_find(message, "url", NULL)) {
        if (solar_os_plumb_build_argv(message, status == SOLAR_OS_PLUMB_PATH_OK ? resolved : NULL,
                work->delivery, sizeof(work->delivery), argv, SOLAR_OS_PLUMB_ARGV_MAX + 1, &argc) != SOLAR_OS_PLUMB_ENCODE_OK) {
            return SOLAR_OS_PLUMB_DROPPED_MALFORMED;
        }
    } else if (solar_os_plumb_find(message, "cursor", NULL) || solar_os_plumb_find(message, "line", NULL)) {
        return SOLAR_OS_PLUMB_DROPPED_MALFORMED;
    }
    argv[argc] = NULL;
    solar_os_plumb_create_result_t created = plumb->sessions->create(plumb->sessions->user, target, rom_path, argv, argc);
    if (created == SOLAR_OS_PLUMB_CREATE_OK) return SOLAR_OS_PLUMB_DELIVERED;
    if (created == SOLAR_OS_PLUMB_CREATE_REFUSED) return SOLAR_OS_PLUMB_DROPPED_UNRESOLVABLE;
    if (created == SOLAR_OS_PLUMB_CREATE_BUSY) return SOLAR_OS_PLUMB_DROPPED_BUSY;
    return SOLAR_OS_PLUMB_DROPPED_FAILED;
}

static solar_os_plumb_verdict_t plumb_stage(solar_os_plumb_t *plumb,
    const solar_os_plumb_message_t *message, const solar_os_plumb_target_t *target, solar_os_plumb_workspace_t *work)
{
    char resolved[SOLAR_OS_PLUMB_PATH_VALUE_MAX + 1];
    solar_os_plumb_path_status_t status = solar_os_plumb_resolve_path(message, target->open_dir, resolved, sizeof(resolved));
    if (status != SOLAR_OS_PLUMB_PATH_OK && status != SOLAR_OS_PLUMB_PATH_ABSENT)
        return SOLAR_OS_PLUMB_DROPPED_MALFORMED;
    size_t length = 0;
    if (solar_os_plumb_serialize_open(message, status == SOLAR_OS_PLUMB_PATH_OK ? resolved : NULL,
            work->delivery, sizeof(work->delivery), &length) != SOLAR_OS_PLUMB_ENCODE_OK)
        return SOLAR_OS_PLUMB_DROPPED_MALFORMED;
    size_t focus_len;
    const char *focus_value = solar_os_plumb_find(message, "focus", &focus_len);
    const bool focus = focus_value && plumb_range_is(focus_value, focus_len, "yes");
    if (focus && (!plumb->sessions || plumb->sessions->state_of(plumb->sessions->user, target->name) != SOLAR_OS_PLUMB_SESSION_NONE))
        return SOLAR_OS_PLUMB_DROPPED_BUSY;
    char path[SOLAR_OS_PLUMB_OPEN_DIR_MAX + 16];
    snprintf(path, sizeof(path), "%s/open", target->open_dir);
    if (plumb->io->mkdir(plumb->io->user, target->open_dir) != SOLAR_OS_PLUMB_OK ||
        plumb->io->write(plumb->io->user, path, work->delivery, length) != SOLAR_OS_PLUMB_OK) {
        return SOLAR_OS_PLUMB_DROPPED_FAILED;
    }
    if (focus && plumb->sessions->create(plumb->sessions->user, target->name, NULL, NULL, 0) != SOLAR_OS_PLUMB_CREATE_OK) {
        (void)plumb->io->remove(plumb->io->user, path);
        return SOLAR_OS_PLUMB_DROPPED_FAILED;
    }
    return SOLAR_OS_PLUMB_DELIVERED;
}

static solar_os_plumb_verdict_t plumb_route(solar_os_plumb_t *plumb,
    solar_os_plumb_workspace_t *work, solar_os_plumb_result_v1_t *result)
{
    solar_os_plumb_resolve_via_t via;
    const char *name = NULL;
    size_t length = 0;
    if (!solar_os_plumb_resolve(&work->message, plumb->table, &via, &name, &length) ||
        !solar_os_plumb_target_valid(name, length)) return SOLAR_OS_PLUMB_DROPPED_UNRESOLVABLE;
    memcpy(result->target, name, length);
    result->target[length] = '\0';
    const solar_os_plumb_target_t *target = solar_os_plumb_find_target(plumb->table, result->target);
    if (target && target->open_dir[0]) return plumb_stage(plumb, &work->message, target, work);
    if (!target && plumb->io->rom_slug) {
        char rom[SOLAR_OS_PLUMB_ROOT_MAX], workspace[SOLAR_OS_PLUMB_ROOT_MAX];
        if (plumb->io->rom_slug(plumb->io->user, result->target, rom, sizeof(rom), workspace, sizeof(workspace)) == SOLAR_OS_PLUMB_OK)
            return plumb_create(plumb, &work->message, "uxn", rom, workspace, work);
    }
    return plumb_create(plumb, &work->message, result->target, NULL, NULL, work);
}

int solar_os_plumb_dispatch(solar_os_plumb_t *plumb, const solar_os_plumb_request_v1_t *request,
    solar_os_plumb_result_v1_t *result, solar_os_plumb_workspace_t *work)
{
    if (!result) return SOLAR_OS_PLUMB_ERR_MALFORMED;
    *result = (solar_os_plumb_result_v1_t){.target = "-", .verdict = SOLAR_OS_PLUMB_DROPPED_MALFORMED};
    if (!plumb || !plumb->io || !plumb->table || !request) return SOLAR_OS_PLUMB_ERR_MALFORMED;
    if (!work) {
        result->verdict = SOLAR_OS_PLUMB_DROPPED_FAILED;
        return SOLAR_OS_PLUMB_ERR_NO_MEMORY;
    }
    if (plumb_encode_request(request, work)) result->verdict = plumb_route(plumb, work, result);
    switch (result->verdict) {
    case SOLAR_OS_PLUMB_DELIVERED: return SOLAR_OS_PLUMB_OK;
    case SOLAR_OS_PLUMB_DROPPED_MALFORMED: return SOLAR_OS_PLUMB_ERR_MALFORMED;
    case SOLAR_OS_PLUMB_DROPPED_UNRESOLVABLE: return SOLAR_OS_PLUMB_ERR_REFUSED;
    default: return SOLAR_OS_PLUMB_ERR_FAILED;
    }
}

static bool plumb_is_uri(const char *text)
{
    if (!text || !((text[0] >= 'a' && text[0] <= 'z') || (text[0] >= 'A' && text[0] <= 'Z'))) return false;
    for (const char *p = text + 1; *p; p++) {
        if (*p == ':') return p[1] != '\0';
        if (!(plumb_char_is_lower_alnum_dash(plumb_lower(*p)) || *p == '+' || *p == '.')) return false;
    }
    return false;
}

bool solar_os_plumb_text_request(const char *text, const char *cwd, solar_os_plumb_request_v1_t *request)
{
    if (!text || !*text || !request) return false;
    *request = (solar_os_plumb_request_v1_t){.focus = true};
    if (plumb_is_uri(text)) {
        request->url = text;
    } else {
        request->path = text;
        if (text[0] != '/') request->wdir = cwd;
    }
    return true;
}

bool solar_os_plumb_parse_command(int argc, char **argv, const char *cwd,
    char *body, size_t capacity, char position[32], solar_os_plumb_request_v1_t *request)
{
    if (argc < 2 || !argv || !request) return false;
    *request = (solar_os_plumb_request_v1_t){.focus = true, .wdir = cwd};
    bool focus_seen = false, cwd_seen = false;
    const char *line = NULL, *column = NULL, *cursor = NULL;
    for (int i = 1; i < argc; i++) {
        const char *token = argv[i];
        if (strcmp(token, "--") == 0) {
            size_t used = 0;
            for (int j = i + 1; j < argc; j++) {
                size_t length = strlen(argv[j]);
                size_t separator = j > i + 1 ? 1 : 0;
                if (!body || used >= capacity || separator > capacity - used - 1 || length > capacity - used - separator - 1) return false;
                if (separator) body[used++] = ' ';
                memcpy(body + used, argv[j], length);
                used += length;
            }
            request->body = body;
            request->body_length = used;
            break;
        }
        const char *colon = strchr(token, ':');
        size_t key_len = colon ? (size_t)(colon - token) : 0;
        const char *value = colon ? colon + 1 : NULL;
        const char **field = NULL;
        if (plumb_range_is(token, key_len, "path")) field = &request->path;
        else if (plumb_range_is(token, key_len, "url")) field = &request->url;
        else if (plumb_range_is(token, key_len, "to")) field = &request->to;
        else if (plumb_range_is(token, key_len, "position")) field = &request->position;
        else if (plumb_range_is(token, key_len, "line")) field = &line;
        else if (plumb_range_is(token, key_len, "col")) field = &column;
        else if (plumb_range_is(token, key_len, "cursor")) field = &cursor;
        else if (plumb_range_is(token, key_len, "wdir")) {
            if (cwd_seen) return false;
            cwd_seen = true;
            request->wdir = value;
            continue;
        } else if (plumb_range_is(token, key_len, "focus")) {
            if (focus_seen || (strcmp(value, "yes") && strcmp(value, "no"))) return false;
            request->focus = strcmp(value, "yes") == 0;
            focus_seen = true;
            continue;
        } else {
            if (request->path || request->url) return false;
            field = plumb_is_uri(token) ? &request->url : &request->path;
            value = token;
        }
        if (*field || !value || !*value) return false;
        *field = value;
    }
    if (line || column || cursor) {
        if (!position || request->position || (cursor && (line || column)) || (column && !line)) return false;
        const int written = cursor ? snprintf(position, 32, "+%s", cursor) :
            snprintf(position, 32, "+%s:%s", line, column ? column : "1");
        if (written < 0 || written >= 32) return false;
        size_t value, col;
        if (solar_os_plumb_parse_position(position, &value, &col) == SOLAR_OS_PLUMB_POSITION_NONE) return false;
        request->position = position;
    }
    if (!cwd_seen && (!request->path || request->path[0] == '/')) request->wdir = NULL;
    return request->path || request->url || request->to;
}
