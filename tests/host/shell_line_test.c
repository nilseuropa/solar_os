#include <assert.h>
#include <stddef.h>
#include <string.h>

#include "solar_os_shell_line.h"

static void test_paste_at_cursor(void)
{
    char line[16] = "ac";
    size_t length = 2;
    size_t cursor = 1;

    assert(solar_os_shell_line_paste(line,
                                     sizeof(line),
                                     &length,
                                     &cursor,
                                     "b",
                                     1) == 1);
    assert(strcmp(line, "abc") == 0);
    assert(length == 3);
    assert(cursor == 2);
}

static void test_paste_normalizes_lines_and_ignores_controls(void)
{
    char line[32] = "run ";
    size_t length = 4;
    size_t cursor = 4;
    const char clipboard[] = "one\r\ntwo\tthree\x01";

    assert(solar_os_shell_line_paste(line,
                                     sizeof(line),
                                     &length,
                                     &cursor,
                                     clipboard,
                                     sizeof(clipboard) - 1U) == 13);
    assert(strcmp(line, "run one two three") == 0);
    assert(length == strlen(line));
    assert(cursor == length);
}

static void test_paste_stops_at_line_capacity(void)
{
    char line[8] = "12";
    size_t length = 2;
    size_t cursor = 1;

    assert(solar_os_shell_line_paste(line,
                                     sizeof(line),
                                     &length,
                                     &cursor,
                                     "abcdefghi",
                                     9) == 5);
    assert(strcmp(line, "1abcde2") == 0);
    assert(length == 7);
    assert(cursor == 6);
}

static void test_paste_keeps_utf8_characters_whole(void)
{
    char line[12] = "ac";
    size_t length = 2;
    size_t cursor = 1;
    const char clipboard[] = "öŁż😀";

    assert(solar_os_shell_line_paste(line, sizeof(line), &length, &cursor,
                                    clipboard, sizeof(clipboard) - 1U) == 6);
    assert(strcmp(line, "aöŁżc") == 0);
    assert(cursor == 7 && length == 8);

    assert(solar_os_shell_line_copy(line, sizeof(line), "echo \xf6") == 7);
    assert(strcmp(line, "echo ö") == 0);
    assert(solar_os_shell_line_copy(line, sizeof(line), "echo 'a\tb'ö") == 10);
    assert(strcmp(line, "echo 'a\tb'") == 0);
}

int main(void)
{
    test_paste_at_cursor();
    test_paste_normalizes_lines_and_ignores_controls();
    test_paste_stops_at_line_capacity();
    test_paste_keeps_utf8_characters_whole();
    return 0;
}
