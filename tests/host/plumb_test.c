/* Host tests for the plumb message grammar. See doc/design/plumb.md. */

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "solar_os_plumb.h"

static solar_os_plumb_parse_status_t parse(const char *text,
    solar_os_plumb_message_t *message)
{
    return solar_os_plumb_parse(text, strlen(text), message);
}

/* Bounded-name comparison for resolve() results. */
static bool name_is(const char *name, size_t length, const char *literal)
{
    return name != NULL && strlen(literal) == length &&
        strncmp(name, literal, length) == 0;
}

static void test_accepts_well_formed_message(void)
{
    solar_os_plumb_message_t message;
    const char *text = "to: edit\nsrc: shell\nid: k3f9\n"
        "wdir: /sdcard/notes\npath: todo.md\n\noptional free-form body\n";
    assert(parse(text, &message) == SOLAR_OS_PLUMB_PARSE_OK);
    assert(message.header_count == 5);
    size_t len = 0;
    const char *value = solar_os_plumb_find(&message, "to", &len);
    assert(value != NULL && len == 4 && strncmp(value, "edit", 4) == 0);
    value = solar_os_plumb_find(&message, "path", &len);
    assert(value != NULL && len == 7 && strncmp(value, "todo.md", 7) == 0);
    assert(message.body != NULL);
    assert(message.body_len == strlen("optional free-form body\n"));
    assert(strncmp(message.body, "optional free-form body\n", 24) == 0);
}

static void test_tolerates_space_tab_and_crlf(void)
{
    solar_os_plumb_message_t message;
    assert(parse("to:  edit\r\npath:\tthing.md\r\n\r\nbody\r\nlines",
                   &message) == SOLAR_OS_PLUMB_PARSE_OK);
    size_t len = 0;
    const char *value = solar_os_plumb_find(&message, "to", &len);
    assert(value != NULL && len == 4 && strncmp(value, "edit", 4) == 0);
    value = solar_os_plumb_find(&message, "path", &len);
    assert(value != NULL && len == 8 && strncmp(value, "thing.md", 8) == 0);
    /* Body is carried verbatim, CRLF included. */
    assert(message.body_len == strlen("body\r\nlines"));
}

static void test_no_body_when_no_blank_line(void)
{
    solar_os_plumb_message_t message;
    assert(parse("to: edit\npath: a.md", &message) ==
        SOLAR_OS_PLUMB_PARSE_OK);
    assert(message.body == NULL && message.body_len == 0);
    /* Trailing blank line: body present but empty. */
    assert(parse("to: edit\n\n", &message) == SOLAR_OS_PLUMB_PARSE_OK);
    assert(message.body != NULL && message.body_len == 0);
}

static void test_header_and_value_caps(void)
{
    solar_os_plumb_message_t message;
    char text[2400];

    /* 256-byte value is rejected. */
    memset(text, 0, sizeof(text));
    snprintf(text, sizeof(text), "to: %0256x\n", 0u);
    assert(parse(text, &message) == SOLAR_OS_PLUMB_PARSE_VALUE_LONG);

    /* 255-byte value passes. */
    snprintf(text, sizeof(text), "to: %0255x\n", 0u);
    assert(parse(text, &message) == SOLAR_OS_PLUMB_PARSE_OK);

    /* 256-byte key is rejected. */
    memset(text, 0, sizeof(text));
    snprintf(text, sizeof(text), "a%0255x: v\n", 0u);
    assert(parse(text, &message) == SOLAR_OS_PLUMB_PARSE_KEY_LONG);

    /* More than 32 header lines is rejected. */
    text[0] = '\0';
    for (int i = 0; i < 33; i++) {
        char line[16];
        snprintf(line, sizeof(line), "k%d: v\n", i);
        strcat(text, line);
    }
    assert(parse(text, &message) == SOLAR_OS_PLUMB_PARSE_TOO_MANY_HEADERS);

    /* Exactly 32 header lines pass. */
    text[0] = '\0';
    for (int i = 0; i < 32; i++) {
        char line[16];
        snprintf(line, sizeof(line), "k%d: v\n", i);
        strcat(text, line);
    }
    strcat(text, "\n");
    assert(parse(text, &message) == SOLAR_OS_PLUMB_PARSE_OK);
    assert(message.header_count == 32);
}

static void test_oversized_message_rejected(void)
{
    solar_os_plumb_message_t message;
    static char text[SOLAR_OS_PLUMB_MESSAGE_MAX + 16];
    memset(text, 'x', sizeof(text) - 1);
    text[sizeof(text) - 1] = '\0';
    assert(solar_os_plumb_parse(text, sizeof(text) - 1, &message) ==
        SOLAR_OS_PLUMB_PARSE_TOO_LONG);
}

static void test_control_characters_rejected(void)
{
    solar_os_plumb_message_t message;
    assert(parse("to: ed\tit\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_VALUE_CHAR);
    assert(parse("to: a\x7f\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_VALUE_CHAR);
    assert(parse("t\x01o: x\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_KEY_GRAMMAR);
}

static void test_invalid_utf8_rejected(void)
{
    solar_os_plumb_message_t message;
    const char bad[] = "to: \xc3\x28\n";
    assert(solar_os_plumb_parse(bad, sizeof(bad) - 1, &message) ==
        SOLAR_OS_PLUMB_PARSE_UTF8);
    const char nul[] = "to: a\0b\n";
    assert(solar_os_plumb_parse(nul, 7, &message) ==
        SOLAR_OS_PLUMB_PARSE_VALUE_CHAR); /* NUL is a control character */
    const char body_nul[] = "to: edit\n\na\0b";
    assert(solar_os_plumb_parse(body_nul, sizeof(body_nul) - 1, &message) ==
        SOLAR_OS_PLUMB_PARSE_BODY_NUL);
    const char overlong[] = "to: \xc0\xaf\n";
    assert(solar_os_plumb_parse(overlong, sizeof(overlong) - 1, &message) ==
        SOLAR_OS_PLUMB_PARSE_UTF8);
}

static void test_duplicate_keys_rejected(void)
{
    solar_os_plumb_message_t message;
    assert(parse("to: edit\nto: reader\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_DUPLICATE);
}

static void test_key_grammar_enforced(void)
{
    solar_os_plumb_message_t message;
    assert(parse("To: edit\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_KEY_GRAMMAR);
    assert(parse("1to: edit\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_KEY_GRAMMAR);
    assert(parse("to_x: edit\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_KEY_GRAMMAR);
    assert(parse(": edit\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_KEY_GRAMMAR);
    assert(parse("no colon line\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_NO_COLON);
}

static void test_id_nonce_grammar(void)
{
    solar_os_plumb_message_t message;
    assert(parse("id: k3f9_2.A-b\n", &message) == SOLAR_OS_PLUMB_PARSE_OK);
    assert(parse("id: has space\n", &message) == SOLAR_OS_PLUMB_PARSE_ID);
    assert(parse("id: seventeenchars\n", &message) == SOLAR_OS_PLUMB_PARSE_OK);
    assert(parse("id: 0123456789abcdef0\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_ID); /* 17 characters */
    assert(parse("id: \n", &message) == SOLAR_OS_PLUMB_PARSE_ID);
}

static void test_numeric_reserved_keys(void)
{
    solar_os_plumb_message_t message;
    assert(parse("line: 32\ncol: 5\n", &message) == SOLAR_OS_PLUMB_PARSE_OK);
    assert(parse("line: 0\n", &message) == SOLAR_OS_PLUMB_PARSE_NUMBER);
    assert(parse("col: 3\nline: 2\n", &message) == SOLAR_OS_PLUMB_PARSE_OK);
    assert(parse("col: 3\n", &message) == SOLAR_OS_PLUMB_PARSE_POSITION);
    assert(parse("cursor: 12\nline: 3\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_POSITION);
    assert(parse("cursor: 12\n", &message) == SOLAR_OS_PLUMB_PARSE_OK);
    assert(parse("page: 3\ncursor: 4\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_OK);
    assert(parse("line: 3x\n", &message) == SOLAR_OS_PLUMB_PARSE_NUMBER);
    assert(parse("line: -2\n", &message) == SOLAR_OS_PLUMB_PARSE_NUMBER);
    assert(parse("page: 12\n", &message) == SOLAR_OS_PLUMB_PARSE_OK);
}

static void test_focus_values(void)
{
    solar_os_plumb_message_t message;
    assert(parse("focus: yes\n", &message) == SOLAR_OS_PLUMB_PARSE_OK);
    assert(parse("focus: no\n", &message) == SOLAR_OS_PLUMB_PARSE_OK);
    assert(parse("focus: maybe\n", &message) == SOLAR_OS_PLUMB_PARSE_FOCUS);
}

static void test_body_may_contain_tabs_and_newlines(void)
{
    solar_os_plumb_message_t message;
    assert(parse("to: edit\n\nline1\n\ttabbed\r\n\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_OK);
    assert(message.body_len == strlen("line1\n\ttabbed\r\n\n"));
}

static void test_empty_and_null_inputs(void)
{
    solar_os_plumb_message_t message;
    assert(parse("", &message) == SOLAR_OS_PLUMB_PARSE_EMPTY);
    assert(solar_os_plumb_parse(NULL, 0, &message) ==
        SOLAR_OS_PLUMB_PARSE_EMPTY);
}

static void test_identifier_grammars(void)
{
    assert(solar_os_plumb_sender_valid("shell"));
    assert(solar_os_plumb_sender_valid("a"));
    assert(solar_os_plumb_sender_valid("012345678901234567890123")); /* 24 */
    assert(!solar_os_plumb_sender_valid("0123456789012345678901234"));
    assert(!solar_os_plumb_sender_valid(""));
    assert(!solar_os_plumb_sender_valid("Shell"));
    assert(!solar_os_plumb_sender_valid("sh ell"));
    assert(!solar_os_plumb_sender_valid(NULL));

    assert(solar_os_plumb_target_valid("reader", 6));
    assert(solar_os_plumb_target_valid("0123456789", 10));
    assert(!solar_os_plumb_target_valid("01234567891", 11));
    assert(!solar_os_plumb_target_valid("Reader", 6));
    assert(!solar_os_plumb_target_valid("", 0));

    assert(solar_os_plumb_nonce_valid("k3f9", 4));
    assert(solar_os_plumb_nonce_valid("A-b._0", 6));
    assert(!solar_os_plumb_nonce_valid("", 0));
    assert(!solar_os_plumb_nonce_valid("0123456789abcdef0", 17));
    assert(!solar_os_plumb_nonce_valid("a b", 3));
}

static void test_key_classes(void)
{
    assert(solar_os_plumb_key_is_transport("to", 2));
    assert(solar_os_plumb_key_is_transport("src", 3));
    assert(solar_os_plumb_key_is_transport("id", 2));
    assert(solar_os_plumb_key_is_transport("wdir", 4));
    assert(solar_os_plumb_key_is_transport("focus", 5));
    assert(!solar_os_plumb_key_is_transport("url", 3));
    assert(solar_os_plumb_key_is_reserved("path", 4));
    assert(solar_os_plumb_key_is_reserved("mode", 4));
    assert(!solar_os_plumb_key_is_reserved("url", 3));
    assert(!solar_os_plumb_key_is_reserved("to", 2));
}

static void test_log_append_and_trim(void)
{
    char log[SOLAR_OS_PLUMB_LOG_MAX + 1];
    size_t length = 0;
    solar_os_plumb_log_append(log, &length, "2025-01-01T00:00:00Z",
        "delivered", "shell", "edit", "id=k3f9");
    assert(strcmp(log,
        "2025-01-01T00:00:00Z delivered shell edit id=k3f9\n") == 0);

    /* Fill past the cap; oldest lines are trimmed, newest kept whole. */
    char big[SOLAR_OS_PLUMB_LOG_MAX / 4];
    memset(big, 'x', sizeof(big) - 2);
    big[sizeof(big) - 2] = '\n';
    big[sizeof(big) - 1] = '\0';
    for (int i = 0; i < 40; i++) {
        solar_os_plumb_log_append(log, &length, "-", "delivered", "s", "t",
            big);
    }
    assert(length <= SOLAR_OS_PLUMB_LOG_MAX);
    assert(length > 0 && log[length - 1] == '\n');
    /* Every line ends with a newline and lines are whole. */
    size_t lines = 0;
    for (size_t i = 0; i < length; i++) {
        if (log[i] == '\n') {
            lines++;
        }
    }
    assert(lines >= 2);
}

/* ------------------------------------------------------------------ */
/* Path resolution                                                     */

static void test_path_resolution(void)
{
    solar_os_plumb_message_t message;
    char out[SOLAR_OS_PLUMB_PATH_VALUE_MAX + 1];

    /* Absolute path passes through normalization. */
    assert(parse("path: /sdcard/notes/./todo.md\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_OK);
    assert(solar_os_plumb_resolve_path(&message, NULL, out, sizeof(out)) ==
        SOLAR_OS_PLUMB_PATH_OK);
    assert(strcmp(out, "/sdcard/notes/todo.md") == 0);

    /* Relative path joins against wdir; .. is applied within the join. */
    assert(parse("wdir: /sdcard/notes\npath: ../x.md\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_OK);
    assert(solar_os_plumb_resolve_path(&message, NULL, out, sizeof(out)) ==
        SOLAR_OS_PLUMB_PATH_OK);
    assert(strcmp(out, "/sdcard/x.md") == 0);

    /* wdir with spaces is fine. */
    assert(parse("wdir: /sdcard/My Notes\npath: todo.md\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_OK);
    assert(solar_os_plumb_resolve_path(&message, NULL, out, sizeof(out)) ==
        SOLAR_OS_PLUMB_PATH_OK);
    assert(strcmp(out, "/sdcard/My Notes/todo.md") == 0);

    /* No wdir: relative path joins against the open-dir fallback. */
    assert(parse("path: todo.md\n", &message) == SOLAR_OS_PLUMB_PARSE_OK);
    assert(solar_os_plumb_resolve_path(&message, "/sdcard/.apps/reader",
               out, sizeof(out)) == SOLAR_OS_PLUMB_PATH_OK);
    assert(strcmp(out, "/sdcard/.apps/reader/todo.md") == 0);

    /* ... and an argv-only target has no base: dropped-malformed. */
    assert(solar_os_plumb_resolve_path(&message, NULL, out, sizeof(out)) ==
        SOLAR_OS_PLUMB_PATH_NO_BASE);

    /* Non-absolute wdir is rejected. */
    assert(parse("wdir: notes\npath: todo.md\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_OK);
    assert(solar_os_plumb_resolve_path(&message, NULL, out, sizeof(out)) ==
        SOLAR_OS_PLUMB_PATH_WDIR_REL);

    /* Resolved path above the cap is dropped-malformed: the value cap
     * passes each piece, the join exceeds the cap. */
    char text[540];
    snprintf(text, sizeof(text), "wdir: /%0130x\npath: %0130x\n", 0u, 0u);
    assert(parse(text, &message) == SOLAR_OS_PLUMB_PARSE_OK);
    assert(solar_os_plumb_resolve_path(&message, NULL, out, sizeof(out)) ==
        SOLAR_OS_PLUMB_PATH_TOO_LONG);

    /* Missing path key reports absence rather than an error. */
    assert(parse("to: edit\n", &message) == SOLAR_OS_PLUMB_PARSE_OK);
    assert(solar_os_plumb_resolve_path(&message, NULL, out, sizeof(out)) ==
        SOLAR_OS_PLUMB_PATH_ABSENT);
}

/* ------------------------------------------------------------------ */
/* Open request serialization                                          */

static void test_serialize_open(void)
{
    solar_os_plumb_message_t message;
    char out[SOLAR_OS_PLUMB_OPEN_MAX + 1];
    size_t length = 0;

    /* Reserved keys first in canonical order, then first-appearance order;
     * transport keys stripped; body verbatim. */
    assert(parse("to: edit\nid: k3f9\npage: 3\nsrc: shell\npath: /a.md\n"
                 "url: mailto:x@y\nwdir: /notes\nfocus: yes\n\nbody\n",
                 &message) == SOLAR_OS_PLUMB_PARSE_OK);
    assert(solar_os_plumb_serialize_open(&message, "/resolved/a.md", out,
               sizeof(out), &length) == SOLAR_OS_PLUMB_ENCODE_OK);
    assert(strcmp(out, "path:/resolved/a.md\npage:3\nurl:mailto:x@y\n"
                       "\nbody\n") == 0);

    /* Path key passes through unresolved when no resolution is given. */
    assert(solar_os_plumb_serialize_open(&message, NULL, out, sizeof(out),
               &length) == SOLAR_OS_PLUMB_ENCODE_OK);
    assert(strncmp(out, "path:/a.md\n", 11) == 0);

    /* No body: no trailing blank line. */
    assert(parse("to: edit\npath: a.md\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_OK);
    assert(solar_os_plumb_serialize_open(&message, NULL, out, sizeof(out),
               &length) == SOLAR_OS_PLUMB_ENCODE_OK);
    assert(strcmp(out, "path:a.md\n") == 0);

    /* Cap: a request that would exceed the re-serialization cap is
     * rejected; a large body is valid input. */
    char text[SOLAR_OS_PLUMB_MESSAGE_MAX + 1];
    int used = snprintf(text, sizeof(text), "to: edit\n\n");
    while (used < (int)sizeof(text) - 1) {
        text[used++] = 'b';
    }
    text[used] = '\0';
    assert(parse(text, &message) == SOLAR_OS_PLUMB_PARSE_OK);
    assert(solar_os_plumb_serialize_open(&message, NULL, out, 512,
               &length) == SOLAR_OS_PLUMB_ENCODE_TOO_LONG);
    /* The same body fits when the buffer is large enough; the transport
     * key is stripped so only the blank line and body remain. */
    char big[SOLAR_OS_PLUMB_OPEN_MAX + 1];
    assert(solar_os_plumb_serialize_open(&message, NULL, big, sizeof(big),
               &length) == SOLAR_OS_PLUMB_ENCODE_OK);
    assert(length == strlen(big) && big[0] == '\n' &&
           length == 1 + (size_t)used - 10);
}

/* ------------------------------------------------------------------ */
/* Argv encoding                                                       */

static void test_build_argv(void)
{
    solar_os_plumb_message_t message;
    char storage[1024];
    const char *argv[SOLAR_OS_PLUMB_ARGV_MAX + 1];
    size_t argc = 0;

    assert(parse("to: edit\nsrc: shell\nid: k3f9\npage: 3\n"
                 "wdir: /notes\npath: /a.md\nline: 12\ncol: 5\n"
                 "mode: view\nurl: mailto:x@y\n\nbody\n",
                 &message) == SOLAR_OS_PLUMB_PARSE_OK);
    assert(solar_os_plumb_build_argv(&message, NULL, storage, sizeof(storage),
               argv, SOLAR_OS_PLUMB_ARGV_MAX + 1, &argc) ==
        SOLAR_OS_PLUMB_ENCODE_OK);
    assert(argc == 5);
    assert(strcmp(argv[0], "/a.md") == 0);
    assert(strcmp(argv[1], "+12:5") == 0);
    assert(strcmp(argv[2], "p3") == 0);
    assert(strcmp(argv[3], "mode=view") == 0);
    assert(strcmp(argv[4], "url=mailto:x@y") == 0);
    assert(argv[5] == NULL);

    /* A line without col encodes as +L:1. */
    assert(parse("path: /a.md\nline: 12\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_OK);
    assert(solar_os_plumb_build_argv(&message, NULL, storage, sizeof(storage),
               argv, SOLAR_OS_PLUMB_ARGV_MAX + 1, &argc) ==
        SOLAR_OS_PLUMB_ENCODE_OK);
    assert(strcmp(argv[1], "+12:1") == 0);
    size_t value = 0;
    size_t column = 0;
    assert(solar_os_plumb_parse_position(argv[1], &value, &column) ==
        SOLAR_OS_PLUMB_POSITION_LINE_COL);
    assert(value == 12 && column == 1);

    /* Cursor encodes as +N. */
    assert(parse("path: /a.md\ncursor: 42\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_OK);
    assert(solar_os_plumb_build_argv(&message, NULL, storage, sizeof(storage),
               argv, SOLAR_OS_PLUMB_ARGV_MAX + 1, &argc) ==
        SOLAR_OS_PLUMB_ENCODE_OK);
    assert(strcmp(argv[1], "+42") == 0);

    /* No path: not encodable. */
    assert(parse("to: edit\n", &message) == SOLAR_OS_PLUMB_PARSE_OK);
    assert(solar_os_plumb_build_argv(&message, NULL, storage, sizeof(storage),
               argv, SOLAR_OS_PLUMB_ARGV_MAX + 1, &argc) ==
        SOLAR_OS_PLUMB_ENCODE_NO_PATH);

    /* Leading-dash path: argument injection denied. */
    assert(parse("path: -evil\n", &message) == SOLAR_OS_PLUMB_PARSE_OK);
    assert(solar_os_plumb_build_argv(&message, NULL, storage, sizeof(storage),
               argv, SOLAR_OS_PLUMB_ARGV_MAX + 1, &argc) ==
        SOLAR_OS_PLUMB_ENCODE_BAD_VALUE);

    /* Whitespace in an app-facing value cannot be encoded. */
    assert(parse("path: /a.md\nmode: big view\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_OK);
    assert(solar_os_plumb_build_argv(&message, NULL, storage, sizeof(storage),
               argv, SOLAR_OS_PLUMB_ARGV_MAX + 1, &argc) ==
        SOLAR_OS_PLUMB_ENCODE_BAD_VALUE);

    /* A resolved path replaces the message path. */
    assert(parse("path: relative.md\n", &message) == SOLAR_OS_PLUMB_PARSE_OK);
    assert(solar_os_plumb_build_argv(&message, "/notes/relative.md", storage,
               sizeof(storage), argv, SOLAR_OS_PLUMB_ARGV_MAX + 1,
               &argc) == SOLAR_OS_PLUMB_ENCODE_OK);
    assert(strcmp(argv[0], "/notes/relative.md") == 0);
}

/* ------------------------------------------------------------------ */
/* Routes and targets tables                                           */

static void test_parse_routes(void)
{
    solar_os_plumb_table_t table;
    memset(&table, 0, sizeof(table));
    const char *text =
        "# kind   token      target\n"
        "scheme   mailto:    messages\n"
        "scheme   GEO:       maps\n"
        "ext      .md        reader\n"
        "ext      .txt       edit\n"
        "\n"
        "# trailing comment\n";
    assert(solar_os_plumb_parse_routes(text, strlen(text), &table));
    assert(table.routes_valid && table.route_count == 4);
    assert(strcmp(solar_os_plumb_route_scheme(&table, "mailto:", 7),
               "messages") == 0);
    assert(strcmp(solar_os_plumb_route_scheme(&table, "MAILTO:", 7),
               "messages") == 0);
    assert(strcmp(solar_os_plumb_route_scheme(&table, "geo:", 4),
               "maps") == 0);
    assert(solar_os_plumb_route_scheme(&table, "https:", 6) == NULL);
    assert(strcmp(solar_os_plumb_route_extension(&table, "/a/notes.md"),
               "reader") == 0);
    assert(strcmp(solar_os_plumb_route_extension(&table, "/a/NOTES.MD"),
               "reader") == 0);
    assert(solar_os_plumb_route_extension(&table, "notes.tar.gz") ==
        NULL); /* last dot only: .gz unrouted */
    assert(solar_os_plumb_route_extension(&table, "/a/noext") == NULL);
    assert(solar_os_plumb_route_extension(&table, "/a/dot.") == NULL);
    /* First match wins. */
    const char *dup = "ext .md one\next .md two\n";
    assert(solar_os_plumb_parse_routes(dup, strlen(dup), &table));
    assert(strcmp(solar_os_plumb_route_extension(&table, "a.md"), "one") ==
        0);
}

static void test_parse_routes_malformed(void)
{
    solar_os_plumb_table_t table;
    memset(&table, 0, sizeof(table));
    assert(!solar_os_plumb_parse_routes("scheme mailto\n", 13, &table));
    assert(!solar_os_plumb_parse_routes("ext md reader\n", 14, &table));
    assert(!solar_os_plumb_parse_routes("scheme mailto: BAD_NAME\n", 23,
               &table));
    assert(!solar_os_plumb_parse_routes("flurb mailto: x\n", 16, &table));
    assert(!solar_os_plumb_parse_routes("scheme mailto: x extra\n", 23,
               &table));
    /* CRLF tolerated. */
    assert(solar_os_plumb_parse_routes("ext .md reader\r\n", 16, &table));
}

static void test_parse_targets(void)
{
    solar_os_plumb_table_t table;
    memset(&table, 0, sizeof(table));
    const char *text =
        "# name     open-dir\n"
        "reader     /sdcard/.apps/reader\n"
        "edit       /sdcard/.apps/edit\n"
        "uxn        -\n";
    assert(solar_os_plumb_parse_targets(text, strlen(text), &table));
    assert(table.targets_valid && table.target_count == 3);
    const solar_os_plumb_target_t *reader =
        solar_os_plumb_find_target(&table, "reader");
    assert(reader != NULL);
    assert(strcmp(reader->open_dir, "/sdcard/.apps/reader") == 0);
    const solar_os_plumb_target_t *uxn =
        solar_os_plumb_find_target(&table, "uxn");
    assert(uxn != NULL && uxn->open_dir[0] == '\0'); /* argv-only */
    assert(solar_os_plumb_find_target(&table, "missing") == NULL);
    assert(!solar_os_plumb_parse_targets("reader relative\n", 15, &table));
    assert(!solar_os_plumb_parse_targets("bad reader\n", 10, &table));
}

/* ------------------------------------------------------------------ */
/* Resolver                                                            */

static void test_resolver(void)
{
    solar_os_plumb_table_t table;
    memset(&table, 0, sizeof(table));
    const char *routes = "scheme mailto: messages\next .md reader\n";
    const char *targets =
        "reader /sdcard/.apps/reader\nedit /sdcard/.apps/edit\n"
        "messages /sdcard/.apps/messages\n";
    assert(solar_os_plumb_parse_routes(routes, strlen(routes), &table));
    assert(solar_os_plumb_parse_targets(targets, strlen(targets), &table));

    solar_os_plumb_message_t message;
    solar_os_plumb_resolve_via_t via;
    const char *name = NULL;
    size_t name_length = 0;

    /* 1. Direct target. */
    assert(parse("to: edit\npath: a.md\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_OK);
    assert(solar_os_plumb_resolve(&message, &table, &via, &name, &name_length));
    assert(via == SOLAR_OS_PLUMB_VIA_DIRECT && name_is(name, name_length, "edit"));

    /* 2. to: scheme dispatch. */
    assert(parse("to: mailto:\nurl: mailto:x@y\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_OK);
    assert(solar_os_plumb_resolve(&message, &table, &via, &name, &name_length));
    assert(via == SOLAR_OS_PLUMB_VIA_SCHEME &&
        name_is(name, name_length, "messages"));

    /* 3. url-only scheme dispatch. */
    assert(parse("url: mailto:x@y\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_OK);
    assert(solar_os_plumb_resolve(&message, &table, &via, &name, &name_length));
    assert(via == SOLAR_OS_PLUMB_VIA_URL && name_is(name, name_length, "messages"));

    /* url beats path; an unrouted url is unresolvable even with a
     * routable path present. */
    assert(parse("url: https://x.test/\npath: a.md\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_OK);
    assert(!solar_os_plumb_resolve(&message, &table, &via, &name, &name_length));

    /* 4. Extension routing. */
    assert(parse("path: notes.md\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_OK);
    assert(solar_os_plumb_resolve(&message, &table, &via, &name, &name_length));
    assert(via == SOLAR_OS_PLUMB_VIA_EXTENSION &&
        name_is(name, name_length, "reader"));

    /* 5. Unresolvable. */
    assert(parse("path: notes.xyz\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_OK);
    assert(!solar_os_plumb_resolve(&message, &table, &via, &name, &name_length));
    assert(parse("nothing: here\n", &message) == SOLAR_OS_PLUMB_PARSE_OK);
    assert(!solar_os_plumb_resolve(&message, &table, &via, &name, &name_length));

    /* to: beats url. */
    assert(parse("to: edit\nurl: mailto:x@y\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_OK);
    assert(solar_os_plumb_resolve(&message, &table, &via, &name, &name_length));
    assert(via == SOLAR_OS_PLUMB_VIA_DIRECT && name_is(name, name_length, "edit"));

    /* to: that is neither target nor scheme does not fall through. */
    assert(parse("to: nope\npath: a.md\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_OK);
    assert(solar_os_plumb_resolve(&message, &table, &via, &name, &name_length));
    assert(via == SOLAR_OS_PLUMB_VIA_DIRECT && name_is(name, name_length, "nope"));
    /* Existence is checked at dispatch; a grammar-valid name resolves. */
    assert(parse("to: nowhere\n", &message) == SOLAR_OS_PLUMB_PARSE_OK);
    assert(solar_os_plumb_resolve(&message, &table, &via, &name, &name_length));
    assert(via == SOLAR_OS_PLUMB_VIA_DIRECT);

    /* A routed target missing from the registry resolves by name; the
     * existence check happens at dispatch. */
    const char *routes2 = "scheme geo: maps\n";
    assert(solar_os_plumb_parse_routes(routes2, strlen(routes2), &table));
    assert(parse("url: geo:52.5,13.4\n", &message) ==
        SOLAR_OS_PLUMB_PARSE_OK);
    assert(solar_os_plumb_resolve(&message, &table, &via, &name, &name_length));
    assert(name_is(name, name_length, "maps"));
    assert(solar_os_plumb_find_target(&table, "maps") == NULL);
}

/* ------------------------------------------------------------------ */
/* Position argument parsing                                           */

static void test_parse_position(void)
{
    size_t value = 0;
    size_t column = 0;

    /* +N is a byte offset. */
    assert(solar_os_plumb_parse_position("+42", &value, &column) ==
        SOLAR_OS_PLUMB_POSITION_OFFSET);
    assert(value == 42 && column == 0);
    assert(solar_os_plumb_parse_position("+0", &value, &column) ==
        SOLAR_OS_PLUMB_POSITION_OFFSET);
    assert(value == 0);

    /* +L:C is a one-based line and column. */
    assert(solar_os_plumb_parse_position("+12:5", &value, &column) ==
        SOLAR_OS_PLUMB_POSITION_LINE_COL);
    assert(value == 12 && column == 5);

    /* Line and column must be non-zero. */
    assert(solar_os_plumb_parse_position("+0:5", &value, &column) ==
        SOLAR_OS_PLUMB_POSITION_NONE);
    assert(solar_os_plumb_parse_position("+12:0", &value, &column) ==
        SOLAR_OS_PLUMB_POSITION_NONE);

    /* Malformed forms. */
    assert(solar_os_plumb_parse_position("42", &value, &column) ==
        SOLAR_OS_PLUMB_POSITION_NONE);
    assert(solar_os_plumb_parse_position("+", &value, &column) ==
        SOLAR_OS_PLUMB_POSITION_NONE);
    assert(solar_os_plumb_parse_position("+12:", &value, &column) ==
        SOLAR_OS_PLUMB_POSITION_NONE);
    assert(solar_os_plumb_parse_position("+12:5x", &value, &column) ==
        SOLAR_OS_PLUMB_POSITION_NONE);
    assert(solar_os_plumb_parse_position("+12x", &value, &column) ==
        SOLAR_OS_PLUMB_POSITION_NONE);
    assert(solar_os_plumb_parse_position("-12", &value, &column) ==
        SOLAR_OS_PLUMB_POSITION_NONE);
    assert(solar_os_plumb_parse_position(NULL, &value, &column) ==
        SOLAR_OS_PLUMB_POSITION_NONE);
}

int main(void)
{
    test_accepts_well_formed_message();
    test_tolerates_space_tab_and_crlf();
    test_no_body_when_no_blank_line();
    test_header_and_value_caps();
    test_oversized_message_rejected();
    test_control_characters_rejected();
    test_invalid_utf8_rejected();
    test_duplicate_keys_rejected();
    test_key_grammar_enforced();
    test_id_nonce_grammar();
    test_numeric_reserved_keys();
    test_focus_values();
    test_body_may_contain_tabs_and_newlines();
    test_empty_and_null_inputs();
    test_identifier_grammars();
    test_key_classes();
    test_parse_position();
    test_log_append_and_trim();
    test_path_resolution();
    test_serialize_open();
    test_build_argv();
    test_parse_routes();
    test_parse_routes_malformed();
    test_parse_targets();
    test_resolver();
    printf("plumb parser tests passed\n");
    return 0;
}
/* ------------------------------------------------------------------ */
/* Path resolution, open requests and argv (appended; see git history) */
