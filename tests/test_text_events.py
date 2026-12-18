from pathlib import Path
import subprocess
import tempfile
import unittest

from test_foreground_presenter import production_functions

ROOT = Path(__file__).resolve().parents[1]


def run_c(source, name):
    with tempfile.TemporaryDirectory() as tmp:
        Path(tmp, name + ".c").write_text(source)
        binary = Path(tmp, name)
        subprocess.run([
            "cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
            "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
            "-include", str(ROOT / "tests/host/compat.h"),
            "-I", str(ROOT / "tests/host"), "-I", str(ROOT / "src"),
            "-I", str(ROOT / "src/services"), "-idirafter", str(ROOT / "include"),
            str(Path(tmp, name + ".c")),
            "-o", str(binary),
        ], check=True)
        subprocess.run([str(binary)], check=True)


class TextEventsTest(unittest.TestCase):
    def test_local_text_reaches_text_event_apps_as_utf8(self):
        source = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "solar_os.h"
#define SOLAR_OS_DISPLAY_TARGET_NAME_MAX 16U
#include "solar_os_key_codes.h"

static bool alt_prefix_pending;
static solar_os_app_t input_app;
static solar_os_input_compose_t text_compose;
typedef struct {
    const solar_os_app_t *app;
    uint8_t session_id;
    char target[SOLAR_OS_DISPLAY_TARGET_NAME_MAX];
} text_compose_focus_t;
static text_compose_focus_t text_compose_focus;
static const char *focus_target;
static uint8_t focus_session;
static solar_os_event_t dispatched;
static int dispatch_count;
static int request_count;

static const solar_os_app_t *focused_app = &input_app;

static const solar_os_app_t *solar_os_sessions_input_app(void)
{
    return focused_app;
}

static bool solar_os_sessions_input_focus(char *target, size_t target_len)
{
    if (focus_target == NULL) {
        return false;
    }
    snprintf(target, target_len, "%s", focus_target);
    return true;
}

static bool solar_os_sessions_active_for_display(const char *target, uint8_t *session_id)
{
    assert(focus_target != NULL && strcmp(target, focus_target) == 0);
    *session_id = focus_session;
    return true;
}

static bool solar_os_sessions_dispatch_input_event(const solar_os_event_t *event)
{
    dispatched = *event;
    dispatch_count++;
    return true;
}

static void process_app_requests(void)
{
    request_count++;
}

/* solar_os_input.c is tested in tests/host/keyboard_layout_test.c; here the
 * dead key with index 1 composes with e into U+00EA. */
solar_os_input_text_t solar_os_input_key_text(uint8_t key)
{
    return (solar_os_input_text_t){
        .codepoint = ((key >= 0x20U && key < 0x7fU) || key >= 0xc0U) ? key : 0U,
    };
}

size_t solar_os_input_compose_feed(solar_os_input_compose_t *state,
                                   solar_os_input_text_t text, uint16_t out[2])
{
    if (text.dead != 0U) {
        state->dead = text.dead;
        return 0;
    }
    if (state->dead != 0U && text.codepoint == 'e') {
        state->dead = 0;
        out[0] = 0x00ea;
        return 1;
    }
    state->dead = 0;
    out[0] = text.codepoint;
    return text.codepoint != 0U;
}
'''
        source += production_functions((ROOT / "src/main.c").read_text(),
                                        ("clear_text_compose",
                                         "input_focus_accepts_text_events",
                                         "dispatch_codepoint_to_input_focus",
                                         "dispatch_layout_text_to_input_focus",
                                         "dispatch_text_to_input_focus"))
        source += r'''
static void expect_layout_text(uint16_t codepoint, const char *text)
{
    dispatch_count = 0;
    assert(dispatch_layout_text_to_input_focus((solar_os_input_text_t){.codepoint = codepoint}));
    assert(dispatch_count == 1);
    assert(dispatched.type == SOLAR_OS_EVENT_TEXT);
    assert(strcmp(dispatched.data.text, text) == 0);
}

static void expect_text(uint8_t key, const char *text)
{
    dispatch_count = 0;
    request_count = 0;
    assert(dispatch_text_to_input_focus(key));
    assert(dispatch_count == 1 && request_count == 1);
    assert(dispatched.type == SOLAR_OS_EVENT_TEXT);
    assert(strcmp(dispatched.data.text, text) == 0);
}

static void expect_legacy(uint8_t key)
{
    dispatch_count = 0;
    assert(!dispatch_text_to_input_focus(key));
    assert(dispatch_count == 0);
}

int main(void)
{
    input_app.flags = SOLAR_OS_APP_FLAG_RESUMABLE | SOLAR_OS_APP_FLAG_TEXT_EVENTS;
    expect_text(' ', " ");
    expect_text('a', "a");
    expect_text('~', "~");
    expect_text(0xc4, "\xc3\x84");
    expect_text(0xdf, "\xc3\x9f");
    expect_text(0xe4, "\xc3\xa4");
    expect_text(0xff, "\xc3\xbf");
    expect_legacy('\n');
    expect_legacy('\b');
    expect_legacy(0x13);
    expect_legacy(SOLAR_OS_KEY_ESCAPE);
    expect_legacy(0x7f);
    expect_legacy(SOLAR_OS_KEY_UP);
    expect_legacy(SOLAR_OS_KEY_APP_EXIT);
    expect_legacy(SOLAR_OS_KEY_ALT_PREFIX);
    expect_legacy(SOLAR_OS_KEY_AUDIO_MUTE_TOGGLE);
    expect_legacy(0xbf);

    alt_prefix_pending = true;
    expect_legacy('a');
    alt_prefix_pending = false;

    /* Layout text beyond a key byte: two- and three-byte UTF-8. */
    expect_layout_text(0x0444, "\xd1\x84");      /* ф */
    expect_layout_text(0x00a7, "\xc2\xa7");      /* § */
    expect_layout_text(0x20ac, "\xe2\x82\xac");  /* € */
    expect_layout_text(0x1e9e, "\xe1\xba\x9e");  /* ẞ */
    dispatch_count = 0;
    assert(!dispatch_layout_text_to_input_focus((solar_os_input_text_t){.codepoint = 0xd800}));
    assert(!dispatch_layout_text_to_input_focus((solar_os_input_text_t){.codepoint = '\n'}));
    assert(dispatch_count == 0);

    /* A dead key is consumed without text and composes with the next key. */
    request_count = 0;
    assert(dispatch_layout_text_to_input_focus((solar_os_input_text_t){.codepoint = '^', .dead = 1}));
    assert(dispatch_count == 0 && request_count == 1);
    expect_text('e', "\xc3\xaa");
    /* A pending dead key does not follow the input focus to another app. */
    assert(dispatch_layout_text_to_input_focus((solar_os_input_text_t){.codepoint = '^', .dead = 1}));
    static solar_os_app_t other_app;
    other_app.flags = input_app.flags;
    focused_app = &other_app;
    expect_text('e', "e");
    focused_app = &input_app;
    /* ... nor to another session of the same app, or another display. */
    focus_target = "main";
    focus_session = 1;
    assert(dispatch_layout_text_to_input_focus((solar_os_input_text_t){.codepoint = '^', .dead = 1}));
    focus_session = 2;
    expect_text('e', "e");
    assert(dispatch_layout_text_to_input_focus((solar_os_input_text_t){.codepoint = '^', .dead = 1}));
    focus_target = "tab5";
    expect_text('e', "e");
    assert(dispatch_layout_text_to_input_focus((solar_os_input_text_t){.codepoint = '^', .dead = 1}));
    expect_text('e', "\xc3\xaa");
    focus_target = NULL;

    input_app.flags = SOLAR_OS_APP_FLAG_RESUMABLE;
    expect_legacy('a');
    expect_legacy(0xe4);
    dispatch_count = 0;
    assert(!dispatch_layout_text_to_input_focus((solar_os_input_text_t){.codepoint = 0x0444}));
    assert(dispatch_count == 0);
    return 0;
}
'''
        run_c(source, "text_dispatch_test")

    def test_port_shell_emits_complete_utf8_and_preserves_terminal_keys(self):
        source = r'''
#include <assert.h>
#include <string.h>
#include "solar_os.h"
#include "solar_os_native_client_ui_utf8.h"
#include "shell/solar_os_vt100.c"

typedef struct {
    const solar_os_app_t *app;
    solar_os_vt100_input_t input;
    char utf8[4];
    uint8_t utf8_len;
    uint8_t utf8_expected;
    solar_os_event_t event;
    size_t events;
} port_shell_state_t;

static const solar_os_app_t *port_shell_foreground_app(port_shell_state_t *state)
{
    return state->app;
}

static bool port_shell_emit_event(port_shell_state_t *state, const solar_os_event_t *event)
{
    state->event = *event;
    state->events++;
    return true;
}
'''
        source += production_functions((ROOT / "src/services/solar_os_port_shell.c").read_text(),
                                        ("port_shell_emit_char", "port_shell_feed_byte"))
        source += r'''
static void feed(port_shell_state_t *state, const char *bytes)
{
    for (size_t i = 0; bytes[i] != '\0'; i++) {
        assert(port_shell_feed_byte(state, (uint8_t)bytes[i]));
    }
}

static void expect_text(port_shell_state_t *state, const char *text)
{
    const size_t before = state->events;
    feed(state, text);
    assert(state->events == before + 1U);
    assert(state->event.type == SOLAR_OS_EVENT_TEXT);
    assert(strcmp(state->event.data.text, text) == 0);
}

static void expect_key(port_shell_state_t *state, const char *bytes, uint8_t key)
{
    const size_t before = state->events;
    feed(state, bytes);
    assert(state->events == before + 1U);
    assert(state->event.type == SOLAR_OS_EVENT_CHAR);
    assert((uint8_t)state->event.data.ch == key);
}

int main(void)
{
    const solar_os_app_t app = {.flags = SOLAR_OS_APP_FLAG_TEXT_EVENTS};
    port_shell_state_t first = {.app = &app};
    port_shell_state_t second = {.app = &app};
    solar_os_vt100_input_init(&first.input);
    solar_os_vt100_input_init(&second.input);
    expect_text(&first, "ó");
    expect_text(&first, "Ł");
    expect_text(&first, "中");
    expect_text(&first, "😀");
    expect_key(&first, "\x06", 0x06U);
    expect_key(&first, "\x1b[A", SOLAR_OS_KEY_UP);
    expect_key(&first, "\x7f", '\b');

    first.events = 0;
    feed(&first, "\xc5");
    expect_text(&second, "é");
    assert(first.events == 0U);
    feed(&first, "\x81");
    assert(first.events == 1U && first.event.type == SOLAR_OS_EVENT_TEXT);
    assert(strcmp(first.event.data.text, "Ł") == 0);

    first.events = 0;
    feed(&first, "\xed\xa0\x80\xf4\x90\x80\x80\xc0\xaf\xc2");
    assert(first.events == 0U);
    expect_key(&first, "\x1b[A", SOLAR_OS_KEY_UP);
    expect_text(&first, "Ж");

    first.app = NULL;
    expect_text(&first, "ö");
    expect_text(&first, "Ł");
    expect_key(&first, "\x1b[D", SOLAR_OS_KEY_LEFT);
    expect_key(&first, "\x7f", '\b');

    const solar_os_app_t legacy_app = {0};
    first.app = &legacy_app;
    expect_key(&first, "\xc3", 0xc3U);
    expect_key(&first, "\xb3", 0xb3U);
    return 0;
}
'''
        run_c(source, "port_shell_utf8_test")

    def test_shell_edits_utf8_on_character_boundaries(self):
        source = r'''
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <string.h>
#include "solar_os_native_application_events_abi.h"
#include "solar_os_native_client_ui_utf8.h"

typedef struct {
    char input[32];
    size_t input_len, input_cursor, input_view_offset, input_row, input_col;
    bool history_browsing, previous_key_was_tab;
    int history_index;
} solar_os_shell_session_t;

typedef struct {
    bool addressable;
    size_t cols, cursor_col;
    char visible[32];
} solar_os_shell_io_t;

typedef struct {
    solar_os_shell_session_t session;
    solar_os_shell_io_t io;
} solar_os_context_t;

static solar_os_shell_session_t *shell_session(solar_os_context_t *ctx) { return &ctx->session; }
static solar_os_shell_io_t *shell_io(solar_os_context_t *ctx) { return &ctx->io; }
static size_t solar_os_shell_io_cols(solar_os_shell_io_t *io) { return io->cols; }
static bool solar_os_shell_io_is_cursor_addressable(solar_os_shell_io_t *io)
{ return io->addressable; }
static void solar_os_shell_io_redraw_line(solar_os_shell_io_t *io, size_t row, size_t col,
                                         const char *text, size_t len, size_t cursor_col)
{
    (void)row;
    assert(len < sizeof(io->visible));
    memcpy(io->visible, text, len);
    io->visible[len] = '\0';
    io->cursor_col = col + cursor_col;
}
static void solar_os_shell_io_write_len(solar_os_shell_io_t *io, const char *text, size_t len)
{
    const size_t written = strlen(io->visible);
    assert(written + len < sizeof(io->visible));
    memcpy(io->visible + written, text, len);
    io->visible[written + len] = '\0';
}
static void solar_os_shell_io_put_char(solar_os_shell_io_t *io, char ch)
{
    if (ch != '\b') solar_os_shell_io_write_len(io, &ch, 1);
}
'''
        source += production_functions((ROOT / "src/apps/solar_os_shell.c").read_text(),
                                        ("shell_max_input_len", "shell_visible_input_cols",
                                         "shell_can_redraw_input", "shell_dumb_backspace",
                                         "shell_ensure_cursor_visible", "shell_render_input",
                                         "shell_move_cursor_left", "shell_move_cursor_right",
                                         "shell_insert_text", "shell_backspace",
                                         "shell_delete_char", "shell_handle_text"))
        source += r'''
int main(void)
{
    solar_os_context_t ctx = {.io = {.addressable = true, .cols = 5},
                              .session = {.input_col = 2}};
    assert(shell_handle_text(&ctx, "a"));
    assert(shell_handle_text(&ctx, "ö"));
    assert(shell_handle_text(&ctx, "Ł"));
    assert(strcmp(ctx.io.visible, "öŁ") == 0);
    assert(ctx.io.cursor_col == 4 && ctx.session.input_view_offset == 1);

    shell_move_cursor_left(&ctx);
    assert(ctx.session.input_cursor == 3 && ctx.io.cursor_col == 3);
    shell_backspace(&ctx);
    assert(strcmp(ctx.session.input, "aŁ") == 0);
    assert(strcmp(ctx.io.visible, "Ł") == 0 && ctx.io.cursor_col == 2);

    assert(shell_handle_text(&ctx, "ü"));
    assert(strcmp(ctx.io.visible, "üŁ") == 0 && ctx.io.cursor_col == 3);
    shell_delete_char(&ctx);
    assert(strcmp(ctx.session.input, "aü") == 0);
    shell_move_cursor_left(&ctx);
    shell_move_cursor_right(&ctx);
    assert(ctx.session.input_cursor == 3);
    shell_backspace(&ctx);
    assert(strcmp(ctx.session.input, "a") == 0);
    assert(strcmp(ctx.io.visible, "") == 0 && ctx.io.cursor_col == 2);

    assert(!shell_handle_text(&ctx, "\xc3"));
    assert(strcmp(ctx.session.input, "a") == 0);
    ctx = (solar_os_context_t){0};
    assert(shell_handle_text(&ctx, "ö"));
    shell_backspace(&ctx);
    assert(ctx.session.input_len == 0 && ctx.session.input_cursor == 0);
    assert(ctx.session.input[0] == '\0');
    return 0;
}
'''
        run_c(source, "shell_utf8_edit_test")

    def test_email_utf8_draft_and_shortcuts(self):
        app = (ROOT / "src/apps/solar_os_email_app.c").read_text()
        descriptor = app.split("const solar_os_app_t solar_os_email_app =")[1]
        self.assertIn("SOLAR_OS_APP_FLAG_TEXT_EVENTS", descriptor)
        source = r'''
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include "solar_os.h"
#include "solar_os_email.h"
#include "solar_os_native_client_ui.h"
#include "solar_os_terminal_types_v1.h"
#include "solar_os_shell_io_types_v1.h"
#include "solar_os_tui_width.h"
typedef struct { solar_os_shell_io_kind_t io; } solar_os_tui_t;
static solar_os_shell_charset_t charset = SOLAR_OS_SHELL_CHARSET_UTF8;
#define solar_os_shell_io_kind(io) (io)
#define solar_os_shell_io_charset(io) charset
'''
        source += app[app.index("#define EMAIL_APP_LINE_MAX"):app.index("static void email_app_request_release")]
        source += r'''
#define solar_os_tui_input_text solar_os_ui_input_text
#define solar_os_tui_input_key solar_os_ui_input_key
static size_t width = 12, cursor_row, cursor_col;
static uint32_t header[2][300], body[3][300];
static size_t solar_os_tui_cols(const solar_os_tui_t *tui) { (void)tui; return width; }
#define solar_os_tui_rows(tui) 8U
#define solar_os_tui_draw_too_small(...) ((void)0)
#define solar_os_tui_draw_title(tui, title, detail) ((void)(title))
#define solar_os_tui_draw_help(...) ((void)0)
#define solar_os_tui_set_cursor_visible(...) ((void)0)
static void solar_os_tui_move(solar_os_tui_t *tui, size_t row, size_t col)
{ (void)tui; cursor_row = row; cursor_col = col; }
#define solar_os_tui_write_cell(tui, row, ...) ((void)(row))
static void solar_os_tui_putch(solar_os_tui_t *tui, size_t row, size_t col,
                               uint32_t cp, uint8_t attr)
{
    (void)tui; (void)attr;
    assert(row >= 1 && row < 6 && col < width);
    if (row < 3) header[row - 1][col] = cp;
    else body[row - 3][col] = cp;
}
static unsigned queued;
static bool exited;
static bool email_app_queue(uint32_t id, const email_app_draft_t *draft)
{ assert(id == 0 && draft == email_app.draft); queued++; return true; }
static void email_app_compose(void) { email_app.view = EMAIL_APP_COMPOSE; }
static void email_app_render(void) {}
static bool email_app_complete(void) { return false; }
static void email_app_cancel(void) {}
static void email_app_reset_detail(void) {}
static void email_app_refresh(void) {}
static void email_app_page(bool down) { (void)down; }
static void email_app_open(void) {}
static void email_app_toggle_read(void) {}
static size_t email_app_detail_lines(size_t cols) { (void)cols; return 2; }
static size_t email_app_content_rows(void) { return 1; }
esp_err_t solar_os_email_get_status(solar_os_email_status_t *status)
{ (void)status; return ESP_FAIL; }
void solar_os_context_finish(solar_os_context_t *ctx, int code, const char *message)
{ (void)ctx; (void)message; assert(code == 0); exited = true; }
size_t strlcpy(char *dst, const char *src, size_t capacity)
{ return (size_t)snprintf(dst, capacity, "%s", src); }
'''
        source += production_functions(app, (
            "email_app_cell_width", "email_app_columns", "email_app_body_line", "email_app_body_last",
            "email_app_body_cursor", "email_app_compose_rows", "email_app_draw_span",
            "email_app_render_compose",
            "email_app_edit_body", "email_app_compose_event",
            "email_app_event",
        ))
        source += r'''
static void key(uint8_t ch)
{
    const solar_os_event_t event = {.type = SOLAR_OS_EVENT_CHAR, .data.ch = (char)ch};
    assert(email_app_event(NULL, &event));
}
static void text(const char *s)
{
    solar_os_event_t event = {.type = SOLAR_OS_EVENT_TEXT};
    assert(strlen(s) < sizeof(event.data.text));
    strcpy(event.data.text, s);
    (void)email_app_event(NULL, &event);
}
int main(void)
{
    static email_app_draft_t draft;
    static email_app_state_t state;
    email_app_state = &state;
    email_app.draft = &draft;
    email_app.count = 2;
    text("j"); assert(email_app.cursor == 1);
    text("c"); assert(email_app.view == EMAIL_APP_COMPOSE);
    key('\t'); text("Ł"); text("ó"); key('d'); text("ź");
    key(SOLAR_OS_KEY_LEFT); key(SOLAR_OS_KEY_LEFT); key('\b'); text("ó");
    assert(!strcmp(draft.subject, "Łódź"));
    key('\r'); text("q"); text("y"); text("ї"); text("中"); text("😀");
    key(SOLAR_OS_KEY_LEFT); key(SOLAR_OS_KEY_DELETE);
    key('\r'); text("ż"); key(SOLAR_OS_KEY_UP);
    assert(email_app.edits[2].cursor == 1);
    key(SOLAR_OS_KEY_DOWN); key('\b'); text("ą");
    assert(!strcmp(draft.text, "qyї中\ną") && !exited && !queued);
    key(0x13); text("ź"); text("yes");
    assert(email_app.confirm_send && !queued);
    text("n"); assert(!email_app.confirm_send && !queued);
    key(SOLAR_OS_KEY_F2); text("Y");
    assert(queued == 1 && !email_app.confirm_send);
    assert(!strcmp(draft.text, "qyї中\ną"));
    key(SOLAR_OS_KEY_ESCAPE); text("c");
    /* A 12-column row wraps after 12 code points, even when each takes two bytes. */
    for (int i = 0; i < 12; i++) text("ł");
    key(SOLAR_OS_KEY_UP);
    assert(email_app.edits[2].cursor == strlen("qyї中\ną"));
    key(SOLAR_OS_KEY_DOWN);
    assert(email_app.edits[2].cursor == strlen(draft.text));
    /* Local glyphs and ASCII fallback use one cell, UTF-8 ports use two for 中. */
    draft.text[0] = '\0';
    email_app.edits[2].cursor = 0;
    email_app.tui.io = SOLAR_OS_SHELL_IO_KIND_TERMINAL;
    text("中"); text("A");
    email_app_render_compose();
    assert(cursor_col == 2 && body[0][1] == 'A');
    email_app.tui.io = SOLAR_OS_SHELL_IO_KIND_PORT;
    charset = SOLAR_OS_SHELL_CHARSET_ASCII;
    email_app_render_compose();
    assert(cursor_col == 2 && body[0][1] == 'A');
    charset = SOLAR_OS_SHELL_CHARSET_UTF8;
    email_app_render_compose();
    assert(cursor_col == 3 && body[0][0] == 0x4e2d && body[0][1] == SOLAR_OS_TUI_WIDE_TRAIL);
    assert(body[0][2] == 'A');
    key('\r'); text("2"); text("1"); text("4"); text(" "); text("€");
    email_app_render_compose();
    assert(cursor_row == 4 && cursor_col == 5);
    key(SOLAR_OS_KEY_UP); key(SOLAR_OS_KEY_END);
    email_app_render_compose();
    assert(cursor_row == 3 && cursor_col == 3 && email_app.edits[2].cursor == strlen("中A"));
    key(SOLAR_OS_KEY_DOWN);
    assert(email_app.edits[2].cursor == strlen("中A\n214"));
    key(SOLAR_OS_KEY_END);
    assert(email_app.edits[2].cursor == strlen("中A\n214 €"));
    key(SOLAR_OS_KEY_HOME); key(SOLAR_OS_KEY_RIGHT); key(SOLAR_OS_KEY_UP);
    assert(email_app.edits[2].cursor == 0); /* Column two is the second half of 中. */
    draft.text[0] = '\0';
    email_app.edits[2].cursor = 0;
    text("2"); text("1"); text("4"); text(" "); text("€");
    key(SOLAR_OS_KEY_UP); key(SOLAR_OS_KEY_END);
    email_app_render_compose();
    assert(!strcmp(draft.text, "214 €") && email_app.edits[2].cursor == strlen("214 €"));
    assert(cursor_row == 3 && cursor_col == 5);
    /* A soft wrap after a two-cell glyph must keep End on its leading cell. */
    strcpy(draft.text, "1234567890中214 €");
    email_app.edits[2].cursor = strlen(draft.text);
    key(SOLAR_OS_KEY_UP); key(SOLAR_OS_KEY_END);
    email_app_render_compose();
    assert(cursor_row == 3 && cursor_col == 10 && email_app.edits[2].cursor == 10);
    key(SOLAR_OS_KEY_RIGHT);
    email_app_render_compose();
    assert(cursor_row == 4 && cursor_col == 0 && email_app.edits[2].cursor == strlen("1234567890中"));
    /* With one cell remaining, wrap before the wide character. */
    strcpy(draft.text, "1234567890€中A");
    email_app.edits[2].cursor = strlen(draft.text);
    email_app_render_compose();
    assert(cursor_row == 4 && cursor_col == 3 && body[1][0] == 0x4e2d && body[1][2] == 'A');
    key(SOLAR_OS_KEY_UP); key(SOLAR_OS_KEY_END);
    email_app_render_compose();
    assert(cursor_row == 3 && cursor_col == 10 && email_app.edits[2].cursor == 10);
    /* A wide character in To must leave both cells intact on the next key. */
    key('\t'); text("😀"); text("A");
    email_app_render_compose();
    assert(cursor_row == 1 && cursor_col == 7 && header[0][6] == 'A');
    assert(header[0][4] == 0x1f600 && header[0][5] == SOLAR_OS_TUI_WIDE_TRAIL);
    key(SOLAR_OS_KEY_LEFT); key('\b');
    assert(!strcmp(draft.recipients, "A") && email_app.edits[0].cursor == 0);
    /* Active and inactive headers must both respect the right edge. */
    key('\t');
    draft.subject[0] = '\0';
    email_app.edits[1].cursor = 0;
    text("中"); text("A");
    email_app_render_compose();
    assert(cursor_row == 2 && cursor_col == 9);
    assert(header[1][6] == 0x4e2d && header[1][7] == SOLAR_OS_TUI_WIDE_TRAIL && header[1][8] == 'A');
    text("中"); text("中");
    email_app_render_compose();
    assert(cursor_row == 2 && cursor_col == 11 && header[1][6] == 'A');
    assert(header[1][9] == 0x4e2d && header[1][10] == SOLAR_OS_TUI_WIDE_TRAIL);
    /* Left must scroll enough to show the entire character under the cursor. */
    key(SOLAR_OS_KEY_LEFT);
    memset(header, 0, sizeof(header));
    email_app_render_compose();
    assert(cursor_col == 9 && header[1][9] == 0x4e2d && header[1][10] == SOLAR_OS_TUI_WIDE_TRAIL);
    key('\t');
    memset(header, 0, sizeof(header));
    email_app_render_compose();
    assert(header[1][6] == 0x4e2d && header[1][10] == SOLAR_OS_TUI_WIDE_TRAIL);
    assert(header[1][11] == 0); /* A two-cell glyph cannot fit in the last cell. */
    /* Four-byte, single-cell characters reach the byte limit before column 300. */
    width = 300;
    draft.text[0] = '\0';
    email_app.edits[2].cursor = 0;
    for (size_t i = 0; i < SOLAR_OS_TERMINAL_MAX_COLS; i++) text("𐍈");
    text("ż");
    email_app_render_compose();
    assert(body[0][SOLAR_OS_TERMINAL_MAX_COLS - 1U] == 0x10348 && body[1][0] == 0x17c);
    assert(cursor_row == 4 && cursor_col == 1);
    key(SOLAR_OS_KEY_UP);
    assert(email_app.edits[2].cursor == 4);
    key(SOLAR_OS_KEY_DOWN);
    assert(email_app.edits[2].cursor == strlen(draft.text));
    /* One byte left cannot fit a two-byte character. Preserve the hard break too. */
    key('\b'); key('\b'); text("€"); text("ż"); key('\r'); text("x");
    email_app_render_compose();
    assert(body[0][SOLAR_OS_TERMINAL_MAX_COLS - 1U] == 0x20ac);
    assert(body[1][0] == 0x17c && body[2][0] == 'x');
    assert(cursor_row == 5 && cursor_col == 1);
    /* Moving up past a byte-wrapped row's last column must still change rows. */
    draft.text[0] = '\0';
    email_app.edits[2].cursor = 0;
    for (size_t i = 0; i < SOLAR_OS_TERMINAL_MAX_COLS; i++) text("𐍈");
    for (size_t i = 0; i < 200; i++) key('a');
    key(SOLAR_OS_KEY_UP);
    email_app_render_compose();
    assert(cursor_row == 3 && cursor_col == SOLAR_OS_TERMINAL_MAX_COLS - 1U);
    assert(body[1][199] == 'a');
    key(SOLAR_OS_KEY_HOME); assert(email_app.edits[2].cursor == 0);
    key(SOLAR_OS_KEY_DOWN); assert(email_app.edits[2].cursor == EMAIL_APP_LINE_MAX - 1U);
    key(SOLAR_OS_KEY_END); assert(email_app.edits[2].cursor == strlen(draft.text));
    key('\t'); key('\t');
    memset(draft.subject, 'a', sizeof(draft.subject) - 2);
    draft.subject[sizeof(draft.subject) - 2] = '\0';
    key(SOLAR_OS_KEY_END); text("ż"); key('b');
    assert(draft.subject[sizeof(draft.subject) - 2] == 'b');
    key(0x13); key('n'); assert(!email_app.confirm_send && queued == 1);
    key(SOLAR_OS_KEY_APP_EXIT); assert(exited);
    exited = false;
    key(SOLAR_OS_KEY_ESCAPE); text("q"); assert(exited);
    return 0;
}
'''
        run_c(source, "email_text_test")

    def test_writer_routes_utf8_to_document_and_text_dialogs(self):
        source = r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "solar_os.h"

typedef enum {
    WRITER_DIALOG_NONE,
    WRITER_DIALOG_SAVE_AS,
    WRITER_DIALOG_FIND,
    WRITER_DIALOG_REPLACE_FIND,
    WRITER_DIALOG_REPLACE_WITH,
    WRITER_DIALOG_FORMAT,
} writer_dialog_t;

static struct {
    writer_dialog_t dialog;
    char dialog_input[8];
    size_t dialog_len;
    bool render_pending;
} writer;

static char inserted[16];
static size_t inserted_len;
static int insert_count;
static uint8_t dialog_keys[4];
static size_t dialog_key_count;

static void writer_wake_cursor(void)
{
}

static esp_err_t writer_insert(const char *text, size_t text_len)
{
    assert(inserted_len + text_len <= sizeof(inserted));
    memcpy(&inserted[inserted_len], text, text_len);
    inserted_len += text_len;
    insert_count++;
    return ESP_OK;
}

static bool writer_handle_dialog(solar_os_context_t *ctx, uint8_t ch)
{
    (void)ctx;
    assert(dialog_key_count < sizeof(dialog_keys));
    dialog_keys[dialog_key_count++] = ch;
    return true;
}
'''
        source += production_functions((ROOT / "src/apps/solar_os_writer.c").read_text(),
                                        ("writer_append_dialog_text", "writer_handle_text"))
        source += r'''
int main(void)
{
    solar_os_context_t ctx = {0};
    assert(writer_handle_text(&ctx, "a"));
    assert(writer_handle_text(&ctx, "\xc3\xa4"));
    assert(writer_handle_text(&ctx, ""));
    assert(insert_count == 2);
    assert(inserted_len == 3 && memcmp(inserted, "a\xc3\xa4", 3) == 0);

    writer.dialog = WRITER_DIALOG_FIND;
    assert(writer_handle_text(&ctx, "q"));
    assert(writer_handle_text(&ctx, "\xc3\xa4"));
    assert(dialog_key_count == 1 && dialog_keys[0] == 'q');
    assert(strcmp(writer.dialog_input, "ä") == 0 && writer.dialog_len == 2U);
    assert(writer.render_pending);
    assert(writer_handle_text(&ctx, "😀"));
    assert(writer_handle_text(&ctx, "中"));
    assert(strcmp(writer.dialog_input, "ä😀") == 0 && writer.dialog_len == 6U);
    writer.dialog = WRITER_DIALOG_FORMAT;
    assert(writer_handle_text(&ctx, "ó"));
    assert(strcmp(writer.dialog_input, "ä😀") == 0);
    assert(insert_count == 2);
    return 0;
}
'''
        run_c(source, "writer_text_test")


if __name__ == "__main__":
    unittest.main()
