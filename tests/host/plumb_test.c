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
    test_log_append_and_trim();
    printf("plumb parser tests passed\n");
    return 0;
}
