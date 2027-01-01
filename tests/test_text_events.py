from pathlib import Path
import subprocess
import tempfile
import unittest

from test_foreground_presenter import production_functions
from host_cc import host_sanitizer_flags, host_section_gc_flags

ROOT = Path(__file__).resolve().parents[1]


def run_c(source, name):
    with tempfile.TemporaryDirectory() as tmp:
        Path(tmp, name + ".c").write_text(source)
        binary = Path(tmp, name)
        subprocess.run([
            "cc", *host_sanitizer_flags(), "-std=c11", "-Wall", "-Wextra", "-Werror",
            "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
            "-include", str(ROOT / "tests/host/compat.h"),
            "-I", str(ROOT / "tests/host"), "-I", str(ROOT / "src"),
            "-I", str(ROOT / "src/services"), "-idirafter", str(ROOT / "include"),
            str(Path(tmp, name + ".c")),
            str(ROOT / "src/services/solar_os_utf8.c"),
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
#include "solar_os_utf8.h"

typedef struct {
    char input[32];
    size_t input_len, input_cursor, input_view_offset, input_row, input_col;
    bool history_browsing, previous_key_was_tab;
    int history_index;
    struct { bool active, invalid; } identity_password;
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
static void shell_handle_identity_password_char(solar_os_context_t *ctx, uint8_t ch)
{ (void)ctx; (void)ch; assert(false); }
static solar_os_shell_io_t *shell_io(solar_os_context_t *ctx) { return &ctx->io; }
static size_t solar_os_shell_io_cols(solar_os_shell_io_t *io) { return io->cols; }
static bool solar_os_shell_io_is_cursor_addressable(solar_os_shell_io_t *io)
{ return io->addressable; }
static bool solar_os_tui_io_uses_unicode_cells(const solar_os_shell_io_t *io)
{ return io->addressable; }
static unsigned solar_os_tui_unicode_cell_width(uint32_t codepoint)
{ return codepoint == 0x4e2dU ? 2 : 1; }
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
                                         "shell_can_redraw_input", "shell_dumb_backspace", "shell_input_span_width",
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
