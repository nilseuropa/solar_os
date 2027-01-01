"""Exercise the production quick-search routing for local and network panes."""
from pathlib import Path
import subprocess
import tempfile
import unittest
from host_cc import host_sanitizer_flags, host_section_gc_flags


ROOT = Path(__file__).resolve().parents[1]


def block(source, start):
    begin = source.index(start)
    brace = source.index("{", begin)
    depth = 1
    end = brace + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[begin:end]


HARNESS = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "solar_os_file_search.h"
#include "solar_os_file_shortcuts.h"
#include "solar_os_tui_widgets.h"
void *solar_os_memory_realloc(void *ptr, size_t size, solar_os_memory_class_t kind, const char *tag)
{ (void)kind; (void)tag; return realloc(ptr, size); }
void solar_os_memory_free(void *ptr) { free(ptr); }
enum {FILES_INPUT_NONE, FILES_INPUT_SEARCH, FILES_INPUT_MKDIR, FILES_INPUT_ZIP, FILES_INPUT_CONNECT};
typedef struct {char name[128];} files_entry_t;
typedef struct {files_entry_t *entries; size_t count, cursor;} files_pane_t;
static struct {
    solar_os_tui_t tui;
    int input_mode;
    char input[32];
    solar_os_tui_input_state_t input_state;
    size_t active;
    bool alt_prefix_pending, suppress_shortcut_text, busy;
    files_pane_t panes[2];
    solar_os_file_search_state_t search[2];
    struct {bool running, cancel_requested;} worker;
    struct {bool cancelling;} transaction;
} files;
static int dispatched, finished;
solar_os_tui_screen_key_action_t solar_os_tui_screen_key(solar_os_tui_t *tui, uint8_t ch)
{ (void)tui; (void)ch; return SOLAR_OS_TUI_SCREEN_KEY_NONE; }
solar_os_tui_input_action_t solar_os_tui_input_text(char *text, size_t capacity,
    solar_os_tui_input_state_t *state, const char *input, size_t length, size_t cells)
{ (void)text; (void)capacity; (void)state; (void)input; (void)length; (void)cells; assert(false); }
solar_os_tui_input_action_t solar_os_tui_input_key(char *text, size_t capacity,
    solar_os_tui_input_state_t *state, uint32_t key, size_t cells)
{ (void)text; (void)capacity; (void)state; (void)key; (void)cells; assert(false); }
static void files_render() {}
static void files_set_message(const char *text) {(void)text;}
void solar_os_context_finish(solar_os_context_t *ctx, int result, const char *data)
{(void)ctx; (void)result; (void)data; finished++;}
/* STUBS */
/* SEARCH */
/* INPUT */
/* EVENT */
static void character(int ch)
{
    solar_os_event_t event = {.type = SOLAR_OS_EVENT_CHAR, .data.ch = ch};
    dispatched = -1;
    files_event(NULL, &event);
}
static void key(int ch, int modifiers, int action)
{
    solar_os_event_t event = {.type = SOLAR_OS_EVENT_KEY, .data.key = {
        .key = ch, .usage = SOLAR_OS_FILE_SHORTCUT_SEARCH_USAGE,
        .modifiers = modifiers, .action = action}};
    dispatched = -1;
    files_event(NULL, &event);
}
static void text(const char *text)
{
    solar_os_event_t event = {.type = SOLAR_OS_EVENT_TEXT};
    assert(strlen(text) < sizeof(event.data.text));
    strcpy(event.data.text, text);
    files_event(NULL, &event);
}

int main(void)
{
    files_entry_t entries[] = {{".."}, {"alpha"}, {"alpine"}, {"myalpha"}, {"beta"}, {"seed"}};
    files.panes[0] = (files_pane_t){.entries = entries, .count = 6};
    files.panes[1] = files.panes[0];
    key('s', SOLAR_OS_INPUT_MOD_RIGHT_ALT, SOLAR_OS_INPUT_KEY_PRESS);
    text("s"); /* Right Alt can generate layout text even for the shortcut. */
    assert(files.input_mode == FILES_INPUT_SEARCH && files.panes[0].cursor == 0);
    assert(solar_os_file_search_input(&files.search[0])[0] == 0);
    key('s', SOLAR_OS_INPUT_MOD_RIGHT_ALT, SOLAR_OS_INPUT_KEY_RELEASE);
    key('s', 0, SOLAR_OS_INPUT_KEY_PRESS);
    text("s");
    assert(files.panes[0].cursor == 5 && !strcmp(files.search[0].input, "s"));
    character(SOLAR_OS_KEY_ESCAPE);
    character(0x13); /* Port shell Ctrl+S. */
    assert(files.input_mode == FILES_INPUT_SEARCH);
    character('a'); character('l');
    assert(files.panes[0].cursor == 1);
    key('s', SOLAR_OS_INPUT_MOD_LEFT_ALT, SOLAR_OS_INPUT_KEY_PRESS);
    assert(files.panes[0].cursor == 2);
    assert(!strcmp(files.search[0].input, "al")); /* Alt+S is not typed as 's'. */
    key('s', SOLAR_OS_INPUT_MOD_LEFT_ALT, SOLAR_OS_INPUT_KEY_RELEASE);
    assert(files.panes[0].cursor == 2);
    key(SOLAR_OS_KEY_CTRL, 0, SOLAR_OS_INPUT_KEY_PRESS);
    key(0x13, SOLAR_OS_INPUT_MOD_LEFT_CTRL, SOLAR_OS_INPUT_KEY_PRESS);
    assert(files.panes[0].cursor == 1);
    key(0x13, SOLAR_OS_INPUT_MOD_LEFT_CTRL, SOLAR_OS_INPUT_KEY_REPEAT);
    assert(files.panes[0].cursor == 2);
    character(SOLAR_OS_KEY_ALT_PREFIX); character('s');
    assert(files.panes[0].cursor == 1 && !strcmp(files.search[0].input, "al"));
    character(SOLAR_OS_KEY_ENTER);
    assert(files.input_mode == FILES_INPUT_NONE && dispatched == SOLAR_OS_KEY_ENTER);
    assert(files.panes[0].cursor == 1 && !finished);
    character(0x13); character(0x13); /* Recall and advance. */
    assert(files.panes[0].cursor == 2 && !strcmp(files.search[0].input, "al"));
    character('\t');
    assert(dispatched == '\t' && files.input_mode == FILES_INPUT_NONE);
    files.active = 1; /* The app's normal Tab command switches panes. */
    character(0x13); character('b');
    assert(files.panes[1].cursor == 4 && !strcmp(files.search[1].input, "b"));
    character(SOLAR_OS_KEY_ESCAPE);
    assert(files.input_mode == FILES_INPUT_NONE && dispatched == -1 && !finished);
    assert(!strcmp(files.search[0].query, "al") && !strcmp(files.search[1].query, "b"));
    character(0x13); character('a');
    character(SOLAR_OS_KEY_F3);
    assert(dispatched == SOLAR_OS_KEY_F3 && files.input_mode == FILES_INPUT_NONE);
    files.input_mode = FILES_INPUT_MKDIR;
    key('s', SOLAR_OS_INPUT_MOD_LEFT_ALT, SOLAR_OS_INPUT_KEY_PRESS);
    assert(files.input_mode == FILES_INPUT_MKDIR); /* Don't replace another prompt. */
    char first[128], second[128];
    memset(first, 'x', sizeof(first) - 2U);
    memcpy(second, first, sizeof(first) - 2U);
    strcpy(first + sizeof(first) - 2U, "a");
    strcpy(second + sizeof(second) - 2U, "b");
    solar_os_file_search_state_t search = {0};
    strcpy(files.panes[0].entries[1].name, first);
    strcpy(files.panes[0].entries[2].name, second);
    size_t cursor = 1U;
    solar_os_file_search_begin(&search, 6U, files_search_segment, &files.panes[0], &cursor);
    solar_os_file_search_text(&search, second, strlen(second), 6U, files_search_segment,
                               &files.panes[0], &cursor);
    assert(cursor == 2U && !strcmp(solar_os_file_search_input(&search), second));
    solar_os_file_search_release(&search);
    solar_os_file_search_release(&files.search[0]);
    solar_os_file_search_release(&files.search[1]);
    return 0;
}
'''


class FileSearchTest(unittest.TestCase):
    def test_local_and_network_event_routing(self):
        for app in ("files", "ftp_app"):
            with self.subTest(app=app), tempfile.TemporaryDirectory() as directory:
                source = (ROOT / f"src/apps/solar_os_{app}.c").read_text()
                source = source.replace("ftp_app", "files").replace("FTP_APP_INPUT", "FILES_INPUT")
                search = block(source, "static bool files_search_segment")
                search += block(source, "static void files_begin_search")
                input_source = source[source.index("static bool files_input_event"):]
                search_branch = block(input_source, "if (files.input_mode == FILES_INPUT_SEARCH)")
                signature = "static bool files_input_event(" + (
                    "solar_os_context_t *ctx, uint8_t ch" if app == "files" else
                    "uint8_t ch, const solar_os_event_t *event"
                ) + ") {\n"
                input_handler = signature + ("(void)ctx;\n" if app == "files" else "")
                input_handler += search_branch + "\nreturn files.input_mode != FILES_INPUT_NONE;\n}"
                event = block(source, "static bool files_event")
                event = event.split("\n    switch (ch)", 1)[0]
                event = event.replace("solar_os_tui_cols(&files.tui)", "80")
                event += "\n(void)pane; dispatched = ch; return true;\n}"
                stubs = "static files_pane_t *files_active_pane(void) {return &files.panes[files.active];}\n" if app == "files" else ""
                stubs += "static void " + ("files_worker_poll" if app == "files" else "files_poll")
                stubs += "(solar_os_context_t *ctx) {(void)ctx;}\n"
                harness = HARNESS.replace("/* STUBS */", stubs).replace("/* SEARCH */", search)
                harness = harness.replace("/* INPUT */", input_handler).replace("/* EVENT */", event)
                path = Path(directory)
                (path / "test.c").write_text(harness)
                compiled = subprocess.run([
                    "cc", *host_sanitizer_flags(), "-std=c11", "-D_GNU_SOURCE", "-Wall", "-Wextra", "-Werror",
                    "-I", str(ROOT / "tests/host"), "-I", str(ROOT / "include"),
                    "-I", str(ROOT / "src"), "-I", str(ROOT / "src/shell"), "-I", str(ROOT / "src/apps"), "-I", str(ROOT / "src/services"),
                    str(path / "test.c"), str(ROOT / "src/services/solar_os_text_search.c"),
                    str(ROOT / "src/services/solar_os_utf8.c"),
                    "-o", str(path / "test"),
                ], capture_output=True, text=True)
                self.assertEqual(compiled.returncode, 0, compiled.stderr)
                subprocess.run([str(path / "test")], check=True)


if __name__ == "__main__":
    unittest.main()
