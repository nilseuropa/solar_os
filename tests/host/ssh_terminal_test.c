#include "terminal_fixture.h"
#include "solar_os_native_client_ui_utf8.h"
#include "ssh_parser.inc"

esp_err_t solar_os_ssh_send(solar_os_ssh_session_t *session, const char *data, size_t len)
{
    (void)session;
    (void)data;
    (void)len;
    return ESP_OK;
}

static void feed(solar_os_terminal_t *term, const char *sequence)
{
    /* Each byte arrives independently, including CSI parameters and UTF-8. */
    for (const char *p = sequence; *p; p++) {
        ssh_feed_output_char(term, *p);
    }
}

static void assert_line(const solar_os_terminal_t *term, size_t row, const char *text)
{
    size_t col = 0;
    while (*text) {
        uint32_t codepoint;
        size_t length = solar_os_ui_utf8_decode_checked(text, strlen(text), &codepoint);
        assert(length > 0);
        assert(term->lines[row][col++] == codepoint);
        text += length;
    }
    assert(term->lines[row][col] == 0);
}

int main(void)
{
    static ssh_app_cold_state_t app;
    static solar_os_terminal_t term;
    ssh_app_state = &app;
    term.rows = 12;
    term.cols = 40;

    feed(&term, "\x1b[1;1H\x1b[7mNano\x1b[m"
                "\x1b[2;1H001 café"
                "\x1b[3;1H\x1b[1;3;4;7m002 café\x1b[m"
                "\x1b[4;1H003 café\x1b[5;1H004 café"
                "\x1b[6;1H005 café\x1b[7;1H006 café"
                "\x1b[8;1H007 café\x1b[9;1H008 café"
                "\x1b[11;1HHelp\x1b[12;1HExit");

    /* Nano's xterm-mono scrolling sequence when crossing the bottom edge. */
    term.dirty = false;
    feed(&term, "\x1b[2;9r\x1b[9;1H\n");
    assert(term.dirty && term.cursor_row == 8 && term.cursor_col == 0);
    assert_line(&term, 0, "Nano");
    assert_line(&term, 1, "002 café");
    assert(term.bold[1][0] == 0xff && term.italic[1][0] == 0xff);
    assert(term.underline[1][0] == 0xff && term.inverse[1][0] == 0xff);
    assert_line(&term, 7, "008 café");
    assert_line(&term, 8, "");
    assert(term.bold[8][0] == 0 && term.inverse[8][0] == 0);
    feed(&term, "\x1b[1;12r\x1b[9;1H009 café\r");
    assert_line(&term, 8, "009 café");

    /* The reverse-index sequence restores the previous window. */
    feed(&term, "\x1b[2;9r\x1b[2;1H\x1bM\x1b[1;12r\x1b[2;1H001 café\r");
    assert_line(&term, 1, "001 café");
    assert_line(&term, 2, "002 café");
    assert(term.bold[2][0] == 0xff && term.italic[2][0] == 0xff);
    assert(term.underline[2][0] == 0xff && term.inverse[2][0] == 0xff);
    assert_line(&term, 8, "008 café");
    assert_line(&term, 10, "Help");
    assert_line(&term, 11, "Exit");
    assert(term.inverse[0][0] == 0x0f && term.scrollback_count == 0);

    /* Insert/delete lines and multi-line scrolling respect the margins. */
    feed(&term, "\x1b[2;9r\x1b[4;3H\x1b[2L");
    assert(term.cursor_row == 3 && term.cursor_col == 2);
    assert_line(&term, 2, "002 café");
    assert_line(&term, 3, "");
    assert_line(&term, 4, "");
    assert_line(&term, 5, "003 café");
    feed(&term, "\x1b[2M");
    assert_line(&term, 3, "003 café");
    assert_line(&term, 6, "006 café");
    assert_line(&term, 7, "");
    feed(&term, "\x1b[2S\x1b[2T");
    assert_line(&term, 1, "");
    assert_line(&term, 3, "003 café");
    feed(&term, "\x1b[?2S");
    assert_line(&term, 3, "003 café");

    /* Flow at the bottom margin, including deferred wrap, retains the footer. */
    feed(&term, "\x1b[9;40HXé");
    assert(term.cursor_row == 8 && term.cursor_col == 1);
    assert(term.lines[7][39] == 'X' && term.lines[8][0] == 0xe9);
    assert_line(&term, 10, "Help");
    feed(&term, "\x1b[9;4H\x1b" "D");
    assert(term.cursor_row == 8 && term.cursor_col == 3);

    /* Invalid margins leave the region intact; resetting it restores full scrolling. */
    feed(&term, "\x1b[9;2r\x1b[2;1H\x1bM");
    assert(term.cursor_row == 1 && term.lines[1][0] == 0);
    assert_line(&term, 0, "Nano");
    feed(&term, "\x1b[9999999999999S");
    for (size_t row = 1; row <= 8; row++) {
        assert_line(&term, row, "");
    }
    assert_line(&term, 10, "Help");
    feed(&term, "\x1b[r\x1b[12;1H\n");
    assert(term.cursor_row == 11 && term.cursor_col == 0);
    assert_line(&term, 9, "Help");
    assert_line(&term, 10, "Exit");
    assert_line(&term, 11, "");

    /* Curses uses BS and HT as cursor movements over existing text. */
    feed(&term, "\x1b[1;1Habc\b\t");
    assert_line(&term, 0, "abc");
    assert(term.cursor_col == 8);
    return 0;
}
