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
    const char **name)
{
    if (message == NULL || table == NULL || via == NULL || name == NULL) {
        return false;
    }
    if (!table->targets_valid) {
        return false;
    }

    size_t length = 0;
    const char *value = solar_os_plumb_find(message, "to", &length);
    if (value != NULL && length > 0) {
        /* 1. Direct target name. */
        char name_buf[SOLAR_OS_PLUMB_TARGET_MAX + 1];
        if (length <= SOLAR_OS_PLUMB_TARGET_MAX) {
            memcpy(name_buf, value, length);
            name_buf[length] = '\0';
            const solar_os_plumb_target_t *target =
                solar_os_plumb_find_target(table, name_buf);
            if (target != NULL) {
                *via = SOLAR_OS_PLUMB_VIA_DIRECT;
                *name = target->name;
                return true;
            }
        }
        /* 2. Scheme token. */
        if (table->routes_valid) {
            const char *routed =
                solar_os_plumb_route_scheme(table, value, length);
            if (routed != NULL) {
                *via = SOLAR_OS_PLUMB_VIA_SCHEME;
                *name = routed;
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
