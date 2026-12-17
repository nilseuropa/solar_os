#include <assert.h>
#include "solar_os_notes.c"

size_t strlcpy(char *dst, const char *src, size_t capacity)
{
    return (size_t)snprintf(dst, capacity, "%s", src);
}

static bool exited;
void solar_os_context_finish(solar_os_context_t *ctx, int code, const char *message)
{ (void)ctx; (void)message; assert(code == 0); exited = true; }
size_t solar_os_tui_rows(const solar_os_tui_t *tui) { (void)tui; return 8; }
size_t solar_os_tui_cols(const solar_os_tui_t *tui) { (void)tui; return 20; }
void solar_os_tui_clear(solar_os_tui_t *tui) { (void)tui; }
void solar_os_tui_refresh(solar_os_tui_t *tui) { (void)tui; }
esp_err_t solar_os_tui_set_cursor_visible(solar_os_tui_t *tui, bool visible)
{ (void)tui; (void)visible; return ESP_OK; }
esp_err_t solar_os_tui_move(solar_os_tui_t *tui, size_t row, size_t col)
{ (void)tui; assert(row < 8 && col < 20); return ESP_OK; }
esp_err_t solar_os_tui_fill(solar_os_tui_t *tui, size_t row, size_t col,
                            size_t h, size_t w, uint32_t ch, uint8_t attr)
{ (void)tui; (void)ch; (void)attr; assert(row + h <= 8 && col + w <= 20); return ESP_OK; }
esp_err_t solar_os_tui_putch(solar_os_tui_t *tui, size_t row, size_t col, uint32_t ch, uint8_t attr)
{ (void)tui; (void)ch; (void)attr; assert(row < 8 && col < 20); return ESP_OK; }

static void key(uint8_t ch)
{
    const solar_os_event_t event = {.type = SOLAR_OS_EVENT_CHAR, .data.ch = (char)ch};
    assert(notes_event(NULL, &event));
}

static void text(const char *s)
{
    solar_os_event_t event = {.type = SOLAR_OS_EVENT_TEXT};
    assert(strlen(s) < sizeof(event.data.text));
    strcpy(event.data.text, s);
    assert(notes_event(NULL, &event));
}

static void edit_notes(void)
{
    assert(solar_os_notes_app.flags & SOLAR_OS_APP_FLAG_TEXT_EVENTS);
    /* Local ASCII is text, port ASCII and navigation are key events. */
    text("c"); text("Ł"); text("ó"); key('\r');
    key('\r'); text("d"); text("ź"); key('\r');
    text("a"); text("q"); key(' '); text("ї"); text("中"); text("😀");
    key(SOLAR_OS_KEY_LEFT); key('\b'); text("ż"); key(SOLAR_OS_KEY_DELETE);
    assert(!exited && !strcmp(notes.input, "q їż"));
    key('\r');
    key('\r'); text("😀"); key('\r');
    text(" "); assert(notes.items[0].checked);
    key('a');
    for (int i = 0; i < 63; i++) text("ż");
    text("ł");
    text("\xc5");
    assert(notes.input_len == 126 && notes.input_cursor == 126);
    key('a'); assert(notes.input_len == 127);
    key(SOLAR_OS_KEY_ESCAPE);
    text("q"); assert(exited);
}

int main(int argc, char **argv)
{
    static notes_state_t state;
    static notes_category_t categories[NOTES_MAX_CATEGORIES];
    static notes_item_t items[NOTES_MAX_ITEMS], scratch[NOTES_MAX_ITEMS];
    static notes_view_row_t view[NOTES_MAX_VIEW_ROWS];
    static char preamble[NOTES_MAX_PREAMBLE_LINES][NOTES_TEXT_MAX];
    notes_state = &state;
    notes.categories = categories;
    notes.items = items;
    notes.scratch = scratch;
    notes.view = view;
    notes.preamble = preamble;
    notes.next_id = 1;
    strcpy(notes.path, "note.md");
    const esp_err_t result = notes_load();
    if (result != ESP_OK) {
        assert(result == ESP_ERR_INVALID_SIZE || result == ESP_ERR_INVALID_ARG);
        assert(notes.message[0]);
        fprintf(stderr, "%s\n", notes.message);
        return 1;
    }
    if (argc > 1 && !strcmp(argv[1], "edit")) {
        edit_notes();
    } else if (notes.item_count == 1) {
        if (notes_current_row()->type == NOTES_VIEW_CATEGORY) {
            notes_move_down();
        }
        notes_toggle_selected();
    }
    return 0;
}
