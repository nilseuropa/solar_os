#include "solar_os_email_app.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "solar_os_jobs.h"
#include "solar_os_task.h"
#include "solar_os_email.h"
#include "solar_os_keys.h"
#include "solar_os_memory.h"
#include "solar_os_native_client_ui_utf8.h"
#include "solar_os_terminal.h"
#include "solar_os_tui.h"
#include "solar_os_tui_width.h"
#include "solar_os_tui_widgets.h"

#define EMAIL_APP_LINE_MAX (SOLAR_OS_TERMINAL_MAX_COLS * 4U + 1U)
#define EMAIL_APP_HEADER_MAX 420U
#define EMAIL_APP_RECIPIENTS_MAX 512U
#define EMAIL_APP_TASK_STACK 16384U
#define EMAIL_APP_CHECKPOINT_LINES 32U

typedef enum {
    EMAIL_APP_LIST,
    EMAIL_APP_DETAIL,
    EMAIL_APP_COMPOSE,
} email_app_view_t;

typedef struct {
    char recipients[EMAIL_APP_RECIPIENTS_MAX];
    char subject[SOLAR_OS_EMAIL_SUBJECT_MAX];
    char text[SOLAR_OS_EMAIL_DRAFT_MAX];
} email_app_draft_t;

typedef struct {
    atomic_uint refs;
    atomic_bool cancelled;
    atomic_bool done;
    uint32_t message_id;
    esp_err_t result;
    char status[SOLAR_OS_EMAIL_ERROR_MAX];
    solar_os_email_body_t body;
    email_app_draft_t *draft;
} email_app_request_t;

typedef struct {
    solar_os_tui_t tui;
    solar_os_email_message_t *messages;
    size_t count;
    size_t total;
    size_t cursor;
    size_t top;
    bool unread_only;
    email_app_view_t view;
    solar_os_email_message_t detail;
    solar_os_email_body_t body;
    char header[EMAIL_APP_HEADER_MAX];
    uint32_t *detail_checkpoints;
    size_t detail_rows;
    size_t detail_width;
    size_t detail_scroll;
    email_app_request_t *request;
    email_app_draft_t *draft;
    solar_os_tui_input_state_t edits[3];
    size_t compose_field;
    size_t compose_top;
    bool confirm_send;
    char notice[SOLAR_OS_EMAIL_ERROR_MAX];
    solar_os_email_status_t status;
} email_app_state_t;

static void *email_app_state;
#define email_app (*(email_app_state_t *)email_app_state)

static void email_app_request_release(email_app_request_t *request)
{
    if (atomic_fetch_sub(&request->refs, 1U) == 1U) {
        solar_os_memory_free(request->body.text);
        solar_os_memory_free(request->draft);
        solar_os_memory_free(request);
    }
}

static bool email_app_cancelled(void *user)
{
    email_app_request_t *request = user;
    return atomic_load(&request->cancelled);
}

static void email_app_worker(void *user)
{
    email_app_request_t *request = user;
    if (request->draft) {
        request->result = solar_os_email_send(request->draft->recipients, request->draft->subject,
            request->draft->text, request->status, sizeof(request->status), email_app_cancelled, request);
    } else {
        request->result = solar_os_email_get_body(request->message_id, &request->body,
            email_app_cancelled, request);
    }
    atomic_store(&request->done, true);
    email_app_request_release(request);
    solar_os_task_delete(NULL);
}

static void email_app_cancel(void)
{
    if (email_app.request) {
        atomic_store(&email_app.request->cancelled, true);
        email_app_request_release(email_app.request);
        email_app.request = NULL;
    }
}

static bool email_app_queue(uint32_t id, const email_app_draft_t *draft)
{
    email_app_request_t *request = solar_os_memory_calloc(1U, sizeof(*request),
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "app.email.request");
    if (!request) return false;
    atomic_init(&request->refs, 2U);
    atomic_init(&request->cancelled, false);
    atomic_init(&request->done, false);
    request->message_id = id;
    if (draft) {
        request->draft = solar_os_memory_alloc(sizeof(*draft),
            SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "app.email.send");
        if (request->draft) *request->draft = *draft;
    }
    if ((!draft || request->draft) &&
        solar_os_task_create_pinned(email_app_worker, "email_io", EMAIL_APP_TASK_STACK, request,
            tskIDLE_PRIORITY + 2U, NULL, tskNO_AFFINITY, SOLAR_OS_TASK_ROLE_FOREGROUND) == pdPASS) {
        email_app.request = request;
        return true;
    }
    email_app_request_release(request);
    email_app_request_release(request);
    return false;
}

static void email_app_reset_detail(void)
{
    solar_os_memory_free(email_app.body.text);
    solar_os_memory_free(email_app.detail_checkpoints);
    email_app.body = (solar_os_email_body_t){0};
    email_app.detail_checkpoints = NULL;
    email_app.detail_width = 0;
    email_app.detail_scroll = 0;
}

static const char *email_app_error(esp_err_t result)
{
    switch (result) {
    case ESP_ERR_NO_MEM: return "Out of memory";
    case ESP_ERR_NOT_FOUND: return "Message no longer in mailbox";
    case ESP_ERR_INVALID_SIZE: return "Message exceeds reading limit";
    case ESP_ERR_NOT_SUPPORTED: return "No supported text body";
    case ESP_ERR_TIMEOUT: return "Mail server timed out";
    case ESP_ERR_INVALID_STATE: return "Check connection and mail setup";
    default: return "Mail request failed";
    }
}

static bool email_app_complete(void)
{
    email_app_request_t *request = email_app.request;
    if (!request || !atomic_load(&request->done)) return false;
    email_app.request = NULL;
    strlcpy(email_app.notice, request->status, sizeof(email_app.notice));
    if (request->draft) {
        if (request->result == ESP_OK) {
            solar_os_memory_free(email_app.draft);
            email_app.draft = NULL;
            email_app.view = EMAIL_APP_LIST;
        } else if (!email_app.notice[0]) {
            strlcpy(email_app.notice, "Check recipient, subject, and message", sizeof(email_app.notice));
        }
    } else if (request->result == ESP_OK) {
        email_app_reset_detail();
        email_app.body = request->body;
        email_app.detail_width = 0;
        email_app.detail_scroll = 0;
        request->body.text = NULL;
    } else {
        strlcpy(email_app.notice, email_app_error(request->result), sizeof(email_app.notice));
    }
    email_app_request_release(request);
    return true;
}

static size_t email_app_char_len(const char *text)
{
    if (text == NULL || text[0] == '\0') {
        return 0;
    }
    const unsigned char ch = (unsigned char)text[0];
    if (ch < 0x80U) {
        return 1;
    }
    if ((ch & 0xe0U) == 0xc0U && text[1] != '\0' &&
        ((unsigned char)text[1] & 0xc0U) == 0x80U) {
        return 2;
    }
    if ((ch & 0xf0U) == 0xe0U && text[1] != '\0' && text[2] != '\0' &&
        ((unsigned char)text[1] & 0xc0U) == 0x80U &&
        ((unsigned char)text[2] & 0xc0U) == 0x80U) {
        return 3;
    }
    if ((ch & 0xf8U) == 0xf0U && text[1] != '\0' && text[2] != '\0' &&
        text[3] != '\0' &&
        ((unsigned char)text[1] & 0xc0U) == 0x80U &&
        ((unsigned char)text[2] & 0xc0U) == 0x80U &&
        ((unsigned char)text[3] & 0xc0U) == 0x80U) {
        return 4;
    }
    return 1;
}

static size_t email_app_content_rows(void)
{
    return solar_os_tui_screen_content_rows(&email_app.tui, 1U, 1U);
}

static void email_app_refresh(void)
{
    uint32_t selected = email_app.cursor < email_app.count ?
        email_app.messages[email_app.cursor].id : 0;
    email_app.count = solar_os_email_snapshot(email_app.messages,
                                              SOLAR_OS_EMAIL_CAPACITY,
                                              email_app.unread_only,
                                              &email_app.total);
    (void)solar_os_email_get_status(&email_app.status);
    if (email_app.count == 0) {
        email_app.cursor = 0;
        email_app.top = 0;
        return;
    }
    bool found = false;
    for (size_t i = 0; selected != 0 && i < email_app.count; i++) {
        if (email_app.messages[i].id == selected) {
            email_app.cursor = i;
            found = true;
            break;
        }
    }
    if (!found && email_app.cursor >= email_app.count) {
        email_app.cursor = email_app.count - 1U;
    }
}

static void email_app_ensure_visible(void)
{
    solar_os_tui_viewport_t viewport = {
        .cursor = email_app.cursor, .top = email_app.top,
    };
    solar_os_tui_viewport_reconcile(&viewport, email_app.count,
                                    email_app_content_rows());
    email_app.cursor = viewport.cursor;
    email_app.top = viewport.top;
}

static void email_app_flatten(char *text)
{
    for (size_t i = 0; text != NULL && text[i] != '\0'; i++) {
        if (text[i] == '\r' || text[i] == '\n' || text[i] == '\t') {
            text[i] = ' ';
        }
    }
}

static void email_app_render_list(void)
{
    const size_t rows = solar_os_tui_rows(&email_app.tui);
    const size_t cols = solar_os_tui_cols(&email_app.tui);
    char line[EMAIL_APP_LINE_MAX];
    email_app_ensure_visible();
    snprintf(line,
             sizeof(line),
             "Email %u unread%s%s",
             (unsigned)email_app.status.unread,
             email_app.status.syncing ? "  syncing" : "",
             email_app.unread_only ? "  filtered" : "");
    solar_os_tui_draw_title(&email_app.tui, email_app.notice[0] ? email_app.notice : line, NULL);

    const size_t visible = email_app_content_rows();
    for (size_t row = 0; row < visible; row++) {
        const size_t index = email_app.top + row;
        if (index >= email_app.count) {
            const char *empty = "";
            if (row == 0) {
                if (!email_app.status.configured) {
                    empty = "Not configured";
                } else if (email_app.unread_only) {
                    empty = "No unread email";
                } else {
                    empty = "No synchronized email";
                }
            }
            solar_os_tui_write_cell(&email_app.tui, row + 1U, 0, cols, empty, SOLAR_OS_TUI_ATTR_NORMAL);
            continue;
        }
        const solar_os_email_message_t *message = &email_app.messages[index];
        char subject[SOLAR_OS_EMAIL_SUBJECT_MAX];
        strlcpy(subject, message->subject, sizeof(subject));
        email_app_flatten(subject);
        snprintf(line,
                 sizeof(line),
                 "%c %s%s%s",
                 message->unread ? '*' : ' ',
                 cols >= 32U && message->from[0] != '\0' ? message->from : "",
                 cols >= 32U && message->from[0] != '\0' ? ": " : "",
                 subject);
        solar_os_tui_write_cell(&email_app.tui, row + 1U,
                       0,
                       cols,
                       line,
                       index == email_app.cursor ? SOLAR_OS_TUI_ATTR_INVERSE
                                                 : SOLAR_OS_TUI_ATTR_NORMAL);
    }
    if (rows > 0) {
        solar_os_tui_draw_help(&email_app.tui,
                               "Enter open  c compose  u unread  m mark  r sync  q quit");
    }
}

static size_t email_app_next_line(const char *text,
                                  size_t offset,
                                  size_t width,
                                  char *line,
                                  size_t line_len)
{
    if (text[offset] == '\0') {
        return SIZE_MAX;
    }
    if (text[offset] == '\n') {
        if (line) line[0] = '\0';
        return offset + 1U;
    }
    size_t bytes = 0;
    size_t cols = 0;
    size_t space_bytes = 0;
    size_t space_next = 0;
    while (text[offset + bytes] != '\0' && text[offset + bytes] != '\n' && cols < width) {
        const size_t length = email_app_char_len(text + offset + bytes);
        if (text[offset + bytes] == ' ') {
            space_bytes = bytes;
            space_next = bytes + length;
        }
        bytes += length;
        cols++;
    }
    size_t copy = bytes;
    size_t next = offset + bytes;
    if (text[next] == '\n') {
        next++;
    } else if (text[next] != '\0' && text[next] != ' ' && space_bytes > 0) {
        copy = space_bytes;
        next = offset + space_next;
    }
    while (text[next] == ' ') {
        next++;
    }
    if (copy >= line_len) {
        copy = line_len - 1U;
    }
    if (line) {
        memcpy(line, text + offset, copy);
        line[copy] = '\0';
    }
    return next;
}

static const char *email_app_detail_text(void)
{
    return email_app.body.text ? email_app.body.text : email_app.detail.preview;
}

static void email_app_index_detail(size_t width)
{
    if (!width || width == email_app.detail_width) return;
    solar_os_memory_free(email_app.detail_checkpoints);
    email_app.detail_checkpoints = NULL;
    email_app.detail_width = width;
    email_app.detail_rows = 0;
    const char *text = email_app_detail_text();
    size_t offset = 0;
    while (text[offset]) {
        offset = email_app_next_line(text, offset, width, NULL, EMAIL_APP_LINE_MAX);
        email_app.detail_rows++;
    }
    const size_t checkpoints = (email_app.detail_rows + EMAIL_APP_CHECKPOINT_LINES - 1U) /
                               EMAIL_APP_CHECKPOINT_LINES;
    if (checkpoints > 1U) {
        email_app.detail_checkpoints = solar_os_memory_alloc(checkpoints * sizeof(uint32_t),
            SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "app.email.rows");
    }
    if (email_app.detail_checkpoints) {
        offset = 0;
        for (size_t row = 0; row < email_app.detail_rows; row++) {
            if (row % EMAIL_APP_CHECKPOINT_LINES == 0)
                email_app.detail_checkpoints[row / EMAIL_APP_CHECKPOINT_LINES] = (uint32_t)offset;
            offset = email_app_next_line(text, offset, width, NULL, EMAIL_APP_LINE_MAX);
        }
    }
}

static size_t email_app_detail_lines(size_t width)
{
    email_app_index_detail(width);
    if (!width) return 0;
    size_t count = email_app.detail_rows;
    for (size_t offset = 0; width && email_app.header[offset]; count++)
        offset = email_app_next_line(email_app.header, offset, width, NULL, EMAIL_APP_LINE_MAX);
    return count;
}

static void email_app_render_detail(void)
{
    const size_t cols = solar_os_tui_cols(&email_app.tui);
    const size_t visible = email_app_content_rows();
    const size_t total = email_app_detail_lines(cols);
    const char *title = email_app.request ? "Loading message..." :
                        email_app.notice[0] ? email_app.notice :
                        email_app.body.partial ? "Message (reading limit reached)" :
                        email_app.body.html ? "Message (HTML)" :
                        email_app.body.text ? "Message" : "Message preview";
    solar_os_tui_draw_title(&email_app.tui, title, NULL);
    const size_t limit = total > visible ? total - visible : 0;
    if (email_app.detail_scroll > limit) email_app.detail_scroll = limit;
    char line[EMAIL_APP_LINE_MAX];
    size_t row = 0;
    size_t header_rows = 0;
    for (size_t offset = 0; email_app.header[offset]; header_rows++) {
        const size_t next = email_app_next_line(email_app.header, offset, cols, line, sizeof(line));
        if (header_rows >= email_app.detail_scroll && row < visible) {
            solar_os_tui_write_cell(&email_app.tui, ++row, 0, cols, line,
                header_rows == 0 ? SOLAR_OS_TUI_ATTR_BOLD : SOLAR_OS_TUI_ATTR_NORMAL);
        }
        offset = next;
    }
    const char *text = email_app_detail_text();
    const size_t top = email_app.detail_scroll > header_rows ? email_app.detail_scroll - header_rows : 0;
    size_t start = 0;
    size_t offset = 0;
    if (email_app.detail_checkpoints && top < email_app.detail_rows) {
        start = top - top % EMAIL_APP_CHECKPOINT_LINES;
        offset = email_app.detail_checkpoints[top / EMAIL_APP_CHECKPOINT_LINES];
    }
    for (size_t i = start; i < email_app.detail_rows && row < visible; i++) {
        offset = email_app_next_line(text, offset, cols, line, sizeof(line));
        if (i >= top) solar_os_tui_write_cell(&email_app.tui, ++row, 0, cols, line, SOLAR_OS_TUI_ATTR_NORMAL);
    }
    solar_os_tui_draw_help(&email_app.tui, "Left back  arrows scroll  m mark  r reload  q quit");
}

static size_t email_app_compose_rows(void)
{
    const size_t rows = solar_os_tui_rows(&email_app.tui);
    return rows > 5U ? rows - 5U : 0U;
}

static size_t email_app_cell_width(uint32_t cp)
{
    /* Local terminal glyphs and ASCII fallback occupy one cell. */
    return solar_os_tui_is_wide(cp) &&
           solar_os_shell_io_kind(email_app.tui.io) == SOLAR_OS_SHELL_IO_KIND_PORT &&
           solar_os_shell_io_charset(email_app.tui.io) == SOLAR_OS_SHELL_CHARSET_UTF8 ? 2U : 1U;
}

static size_t email_app_columns(const char *text, size_t begin, size_t end)
{
    size_t columns = 0;
    while (begin < end && text[begin]) {
        uint32_t cp;
        begin += solar_os_ui_utf8_decode(text + begin, &cp);
        columns += email_app_cell_width(cp);
    }
    return columns;
}

/* Rendering and cursor movement share both the byte limit and the cell limit. */
static size_t email_app_body_line(const char *text, size_t start, size_t cols, size_t *end)
{
    size_t limit = start;
    while (cols && text[limit] && text[limit] != '\n') {
        uint32_t cp;
        const size_t bytes = solar_os_ui_utf8_decode(text + limit, &cp);
        const size_t width = email_app_cell_width(cp);
        if (width > cols || limit - start + bytes >= EMAIL_APP_LINE_MAX) break;
        cols -= width;
        limit += bytes;
    }
    *end = limit;
    return limit + (text[limit] == '\n');
}

/* A soft wrap belongs to the following row. A newline or EOF belongs to this one. */
static size_t email_app_body_last(const char *text, size_t end)
{
    return text[end] && text[end] != '\n' ? solar_os_ui_utf8_previous(text, end) : end;
}

static size_t email_app_body_cursor(size_t cols, size_t *start, size_t *end, size_t *previous)
{
    const char *text = email_app.draft->text;
    const size_t cursor = email_app.edits[2].cursor;
    *start = 0;
    *previous = 0;
    for (size_t row = 0;; row++) {
        const size_t next = email_app_body_line(text, *start, cols, end);
        if (cursor < next || (!text[next] && next == *end)) return row;
        *previous = *start;
        *start = next;
    }
}

/* The screen was cleared before drawing. Never clip a wide character in half. */
static void email_app_draw_span(size_t row, size_t col, size_t cols,
                                const char *text, size_t length)
{
    while (length && col < cols) {
        uint32_t cp;
        const size_t bytes = solar_os_ui_utf8_decode_n(text, length, &cp);
        if (!bytes) break;
        const size_t width = email_app_cell_width(cp);
        if (width > cols - col) break;
        solar_os_tui_putch(&email_app.tui, row, col++, cp, SOLAR_OS_TUI_ATTR_NORMAL);
        if (width == 2U)
            solar_os_tui_putch(&email_app.tui, row, col++, SOLAR_OS_TUI_WIDE_TRAIL,
                               SOLAR_OS_TUI_ATTR_NORMAL);
        text += bytes;
        length -= bytes;
    }
}

static void email_app_render_compose(void)
{
    const size_t rows = solar_os_tui_rows(&email_app.tui);
    const size_t cols = solar_os_tui_cols(&email_app.tui);
    const size_t visible = email_app_compose_rows();
    if (!visible) {
        solar_os_tui_draw_too_small(&email_app.tui, "compose email");
        return;
    }
    const char *title = email_app.request ? "Submitting message..." : "Compose email";
    solar_os_tui_draw_title(&email_app.tui, title, NULL);
    solar_os_tui_write_cell(&email_app.tui, rows - 2U, 0, cols,
        email_app.confirm_send ? "Send this message? y/n" : email_app.notice, SOLAR_OS_TUI_ATTR_NORMAL);
    solar_os_tui_draw_help(&email_app.tui, "Tab field  Ctrl+S send  Esc back");
    email_app_draft_t *draft = email_app.draft;
    const char *text = draft->text;
    size_t start, end, previous;
    const size_t cursor_row = email_app_body_cursor(cols, &start, &end, &previous);
    size_t cursor_col = email_app_columns(text, start, email_app.edits[2].cursor);
    /* A full final row has no spare cursor cell. Stay on the last glyph. */
    if (cursor_col >= cols)
        cursor_col = email_app_columns(text, start, solar_os_ui_utf8_previous(text, end));
    if (cursor_row < email_app.compose_top) email_app.compose_top = cursor_row;
    if (cursor_row >= email_app.compose_top + visible) email_app.compose_top = cursor_row + 1U - visible;
    size_t offset = 0;
    for (size_t row = 0; row < email_app.compose_top + visible; row++) {
        size_t limit;
        const size_t next = email_app_body_line(text, offset, cols, &limit);
        if (row >= email_app.compose_top) {
            email_app_draw_span(3U + row - email_app.compose_top, 0, cols,
                                text + offset, limit - offset);
        }
        if (next == limit && !text[next]) break;
        offset = next;
    }
    const bool edit = !email_app.request && !email_app.confirm_send;
    const char *labels[] = {"To: ", "Subj: "};
    const char *fields[] = {draft->recipients, draft->subject};
    size_t cursor_y = 3U + cursor_row - email_app.compose_top;
    for (size_t field = 0; field < 2; field++) {
        const size_t label = strlen(labels[field]);
        const char *value = fields[field];
        size_t view = 0;
        if (edit && email_app.compose_field == field) {
            /* Keep the whole glyph under the cursor visible, or one blank cell at EOF. */
            cursor_y = field + 1U;
            cursor_col = label;
            view = email_app.edits[field].cursor;
            uint32_t cp;
            const size_t cursor_width = solar_os_ui_utf8_decode(value + view, &cp) ?
                email_app_cell_width(cp) : 1U;
            while (view) {
                const size_t prev = solar_os_ui_utf8_previous(value, view);
                const size_t width = email_app_columns(value, prev, view);
                if (cursor_col + width + cursor_width > cols) break;
                cursor_col += width;
                view = prev;
            }
        }
        email_app_draw_span(field + 1U, 0, cols, labels[field], label);
        email_app_draw_span(field + 1U, label, cols, value + view, strlen(value + view));
    }
    if (edit) {
        solar_os_tui_move(&email_app.tui, cursor_y, cursor_col);
        solar_os_tui_set_cursor_visible(&email_app.tui, true);
    }
}

static void email_app_render(void)
{
    const size_t rows = solar_os_tui_rows(&email_app.tui);
    const size_t cols = solar_os_tui_cols(&email_app.tui);
    solar_os_tui_set_cursor_visible(&email_app.tui, false);
    solar_os_tui_clear(&email_app.tui);
    if (rows < 3U || cols < 12U) {
        solar_os_tui_draw_too_small(&email_app.tui, "email");
    } else if (email_app.view == EMAIL_APP_DETAIL) {
        email_app_render_detail();
    } else if (email_app.view == EMAIL_APP_COMPOSE) {
        email_app_render_compose();
    } else {
        email_app_render_list();
    }
    solar_os_tui_refresh(&email_app.tui);
}

static void email_app_open(void)
{
    if (email_app.cursor >= email_app.count) {
        return;
    }
    if (solar_os_email_get(email_app.messages[email_app.cursor].id,
                           &email_app.detail,
                           true) == ESP_OK) {
        email_app.view = EMAIL_APP_DETAIL;
        email_app_reset_detail();
        snprintf(email_app.header, sizeof(email_app.header), "%s\nFrom: %s\nDate: %s\n\n",
                 email_app.detail.subject, email_app.detail.from, email_app.detail.date);
        if (!email_app_queue(email_app.detail.id, NULL)) {
            strlcpy(email_app.notice, "Unable to start message fetch", sizeof(email_app.notice));
        }
        (void)solar_os_email_get_status(&email_app.status);
    } else {
        email_app_refresh();
    }
}

static void email_app_compose(void)
{
    if (!solar_os_email_smtp_status(NULL, 0, NULL, 0)) {
        strlcpy(email_app.notice, "Use email configure smtp", sizeof(email_app.notice));
        return;
    }
    if (!email_app.draft) {
        email_app.draft = solar_os_memory_calloc(1U, sizeof(*email_app.draft),
            SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "app.email.draft");
        if (!email_app.draft) {
            strlcpy(email_app.notice, "Out of memory", sizeof(email_app.notice));
            return;
        }
        memset(email_app.edits, 0, sizeof(email_app.edits));
        email_app.compose_field = 0;
        email_app.compose_top = 0;
    }
    email_app.view = EMAIL_APP_COMPOSE;
}

static void email_app_edit_body(uint8_t key, size_t cols)
{
    char *text = email_app.draft->text;
    solar_os_tui_input_state_t *input = &email_app.edits[2];
    if (key == '\r' || key == '\n') {
        const size_t length = strlen(text);
        if (length + 1U < SOLAR_OS_EMAIL_DRAFT_MAX) {
            memmove(text + input->cursor + 1U, text + input->cursor, length - input->cursor + 1U);
            text[input->cursor++] = '\n';
        }
    } else if (key == SOLAR_OS_KEY_UP || key == SOLAR_OS_KEY_DOWN ||
               key == SOLAR_OS_KEY_HOME || key == SOLAR_OS_KEY_END) {
        size_t start, end, previous;
        const size_t row = email_app_body_cursor(cols, &start, &end, &previous);
        if (key == SOLAR_OS_KEY_HOME || key == SOLAR_OS_KEY_END) {
            input->cursor = key == SOLAR_OS_KEY_HOME ? start : email_app_body_last(text, end);
            return;
        }
        size_t column = email_app_columns(text, start, input->cursor);
        size_t target = end + (text[end] == '\n');
        if (key == SOLAR_OS_KEY_UP) {
            if (!row) return;
            target = previous;
        } else if (!text[target] && target == end) {
            return;
        }
        email_app_body_line(text, target, cols, &end);
        const size_t last = email_app_body_last(text, end);
        while (column && target < last) {
            uint32_t cp;
            const size_t bytes = solar_os_ui_utf8_decode(text + target, &cp);
            const size_t width = email_app_cell_width(cp);
            if (width > column) break;
            column -= width;
            target += bytes;
        }
        input->cursor = target;
    } else {
        (void)solar_os_tui_input_key(text, SOLAR_OS_EMAIL_DRAFT_MAX, input, key, SOLAR_OS_EMAIL_DRAFT_MAX);
    }
}

static void email_app_compose_event(const solar_os_event_t *event)
{
    if (email_app.request) return;
    const bool is_text = event->type == SOLAR_OS_EVENT_TEXT;
    const uint8_t key = is_text ? 0 : (uint8_t)event->data.ch;
    if (email_app.confirm_send) {
        if (key == 'y' || key == 'Y') {
            if (!email_app_queue(0, email_app.draft)) {
                strlcpy(email_app.notice, "Unable to start SMTP", sizeof(email_app.notice));
            }
        } else if (key != 'n' && key != 'N' && key != SOLAR_OS_KEY_ESCAPE) {
            return;
        }
        email_app.confirm_send = false;
        return;
    }
    if (key == SOLAR_OS_KEY_ESCAPE) {
        email_app.view = EMAIL_APP_LIST;
        strlcpy(email_app.notice, "Draft kept. c to continue", sizeof(email_app.notice));
        return;
    }
    email_app.notice[0] = '\0';
    if (key == 0x13U || key == SOLAR_OS_KEY_F2) {
        email_app.confirm_send = true;
        return;
    }
    if (key == '\t' || (email_app.compose_field < 2U && (key == '\r' || key == '\n'))) {
        email_app.compose_field = (email_app.compose_field + 1U) % 3U;
        return;
    }
    const size_t cols = solar_os_tui_cols(&email_app.tui);
    if (cols < 12U) return;
    const size_t field = email_app.compose_field;
    email_app_draft_t *draft = email_app.draft;
    char *text = field == 0U ? draft->recipients : field == 1U ? draft->subject : draft->text;
    const size_t capacity = field == 0U ? sizeof(draft->recipients) :
                            field == 1U ? sizeof(draft->subject) : sizeof(draft->text);
    const size_t width = field == 2U ? sizeof(draft->text) : cols - (field == 0U ? 4U : 6U);
    if (is_text) {
        (void)solar_os_tui_input_text(text, capacity, &email_app.edits[field], event->data.text,
                                    strnlen(event->data.text, sizeof(event->data.text)), width);
    } else if (field == 2U) {
        email_app_edit_body(key, cols);
    } else {
        (void)solar_os_tui_input_key(text, capacity, &email_app.edits[field], key, width);
    }
}

static void email_app_toggle_read(void)
{
    solar_os_email_message_t *message = email_app.view == EMAIL_APP_DETAIL ?
        &email_app.detail :
        (email_app.cursor < email_app.count ? &email_app.messages[email_app.cursor] : NULL);
    if (message != NULL && solar_os_email_mark_read(message->id, message->unread) == ESP_OK) {
        message->unread = !message->unread;
        email_app_refresh();
    }
}

static void email_app_page(bool down)
{
    const size_t visible = email_app_content_rows();
    const size_t step = visible > 1U ? visible - 1U : 1U;
    if (email_app.view == EMAIL_APP_DETAIL) {
        const size_t total = email_app_detail_lines(solar_os_tui_cols(&email_app.tui));
        const size_t limit = total > visible ? total - visible : 0;
        if (down) {
            email_app.detail_scroll = email_app.detail_scroll + step < limit ?
                email_app.detail_scroll + step : limit;
        } else {
            email_app.detail_scroll = email_app.detail_scroll > step ?
                email_app.detail_scroll - step : 0;
        }
    } else if (email_app.count > 0) {
        if (down) {
            email_app.cursor = email_app.cursor + step < email_app.count ?
                email_app.cursor + step : email_app.count - 1U;
        } else {
            email_app.cursor = email_app.cursor > step ? email_app.cursor - step : 0;
        }
    }
}

static esp_err_t email_app_start(solar_os_context_t *ctx)
{
    memset(&email_app, 0, sizeof(email_app));
    email_app.messages = solar_os_memory_calloc(SOLAR_OS_EMAIL_CAPACITY,
                                                sizeof(email_app.messages[0]),
                                                SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
                                                "app.email");
    if (email_app.messages == NULL) {
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = solar_os_tui_screen_begin_minimum(&email_app.tui, ctx, 12U, 3U);
    if (err != ESP_OK) {
        solar_os_memory_free(email_app.messages);
        memset(&email_app, 0, sizeof(email_app));
        return err;
    }
    email_app_refresh();
    email_app_render();
    return ESP_OK;
}

static void email_app_stop(solar_os_context_t *ctx)
{
    (void)ctx;
    solar_os_tui_set_cursor_visible(&email_app.tui, true);
    solar_os_tui_refresh(&email_app.tui);
    solar_os_tui_end(&email_app.tui);
    email_app_cancel();
    email_app_reset_detail();
    solar_os_memory_free(email_app.draft);
    solar_os_memory_free(email_app.messages);
    memset(&email_app, 0, sizeof(email_app));
}

static void email_app_resume(solar_os_context_t *ctx)
{
    (void)ctx;
    email_app_refresh();
    email_app_render();
}

static bool email_app_event(solar_os_context_t *ctx, const solar_os_event_t *event)
{
    if (event == NULL) {
        return false;
    }
    if (event->type == SOLAR_OS_EVENT_TICK) {
        bool redraw = email_app_complete();
        solar_os_email_status_t status;
        if (solar_os_email_get_status(&status) == ESP_OK &&
            (status.count != email_app.status.count ||
             status.unread != email_app.status.unread ||
             status.syncing != email_app.status.syncing ||
             status.sync_count != email_app.status.sync_count)) {
            if (status.sync_count != email_app.status.sync_count && email_app.view == EMAIL_APP_LIST) {
                strlcpy(email_app.notice, status.last_error_text, sizeof(email_app.notice));
            }
            email_app_refresh();
            redraw = true;
        }
        if (redraw) email_app_render();
        return true;
    }
    /* Local keyboards deliver printable shortcuts and send confirmations as text. */
    solar_os_event_t shortcut;
    if (event->type == SOLAR_OS_EVENT_TEXT &&
        (email_app.view != EMAIL_APP_COMPOSE || email_app.confirm_send)) {
        const uint8_t ch = (uint8_t)event->data.text[0];
        if (ch < 0x20U || ch >= 0x7fU || event->data.text[1] != '\0') return false;
        shortcut = (solar_os_event_t){.type = SOLAR_OS_EVENT_CHAR, .data.ch = (char)ch};
        event = &shortcut;
    }
    if (email_app.view == EMAIL_APP_COMPOSE &&
        (event->type == SOLAR_OS_EVENT_TEXT ||
         (event->type == SOLAR_OS_EVENT_CHAR && (uint8_t)event->data.ch != SOLAR_OS_KEY_APP_EXIT))) {
        email_app_compose_event(event);
        email_app_render();
        return true;
    }
    if (event->type != SOLAR_OS_EVENT_CHAR) {
        return false;
    }
    const uint8_t ch = (uint8_t)event->data.ch;
    if (ch == SOLAR_OS_KEY_APP_EXIT || ch == 'q' || ch == 'Q') {
        solar_os_context_finish(ctx, 0, NULL);
        return true;
    }
    if (email_app.view == EMAIL_APP_DETAIL &&
        (ch == SOLAR_OS_KEY_ESCAPE || ch == SOLAR_OS_KEY_LEFT || ch == '\b' || ch == 0x7fU)) {
        email_app_cancel();
        email_app_reset_detail();
        email_app.notice[0] = '\0';
        email_app.view = EMAIL_APP_LIST;
        email_app_refresh();
        email_app_render();
        return true;
    }
    if (email_app.view == EMAIL_APP_LIST && ch == SOLAR_OS_KEY_ESCAPE) {
        solar_os_context_finish(ctx, 0, NULL);
        return true;
    }

    if (email_app.view == EMAIL_APP_LIST) email_app.notice[0] = '\0';
    switch (ch) {
    case 'c':
    case 'C':
        if (email_app.view == EMAIL_APP_LIST) email_app_compose();
        break;
    case SOLAR_OS_KEY_UP:
    case 'k':
        if (email_app.view == EMAIL_APP_DETAIL) {
            if (email_app.detail_scroll > 0) {
                email_app.detail_scroll--;
            }
        } else if (email_app.cursor > 0) {
            email_app.cursor--;
        }
        break;
    case SOLAR_OS_KEY_DOWN:
    case 'j':
        if (email_app.view == EMAIL_APP_DETAIL) {
            const size_t total = email_app_detail_lines(solar_os_tui_cols(&email_app.tui));
            if (email_app.detail_scroll + email_app_content_rows() < total) {
                email_app.detail_scroll++;
            }
        } else if (email_app.cursor + 1U < email_app.count) {
            email_app.cursor++;
        }
        break;
    case SOLAR_OS_KEY_PAGE_UP:
        email_app_page(false);
        break;
    case SOLAR_OS_KEY_PAGE_DOWN:
        email_app_page(true);
        break;
    case SOLAR_OS_KEY_HOME:
        if (email_app.view == EMAIL_APP_DETAIL) {
            email_app.detail_scroll = 0;
        } else {
            email_app.cursor = 0;
        }
        break;
    case SOLAR_OS_KEY_END:
        if (email_app.view == EMAIL_APP_DETAIL) {
            const size_t total = email_app_detail_lines(solar_os_tui_cols(&email_app.tui));
            const size_t visible = email_app_content_rows();
            email_app.detail_scroll = total > visible ? total - visible : 0;
        } else if (email_app.count > 0) {
            email_app.cursor = email_app.count - 1U;
        }
        break;
    case '\r':
    case '\n':
    case SOLAR_OS_KEY_RIGHT:
        if (email_app.view == EMAIL_APP_LIST) {
            email_app_open();
        }
        break;
    case 'u':
    case 'U':
        if (email_app.view == EMAIL_APP_LIST) {
            email_app.unread_only = !email_app.unread_only;
            email_app.cursor = 0;
            email_app.top = 0;
            email_app_refresh();
        }
        break;
    case 'm':
    case 'M':
        email_app_toggle_read();
        break;
    case 'r':
    case 'R':
        if (email_app.view == EMAIL_APP_DETAIL && !email_app.request) {
            email_app.notice[0] = '\0';
            if (!email_app_queue(email_app.detail.id, NULL))
                strlcpy(email_app.notice, "Unable to start message fetch", sizeof(email_app.notice));
        } else if (email_app.view == EMAIL_APP_LIST) {
#if SOLAR_OS_PACKAGE_JOB_EMAIL_SYNC
            if (!email_app.status.syncing && email_app.status.configured) {
                char *args[] = {"email-sync", "once"};
                if (solar_os_jobs_start(ctx, "email-sync", 2, args) == ESP_OK)
                    strlcpy(email_app.notice, "Sync started", sizeof(email_app.notice));
            }
#endif
            email_app_refresh();
        }
        break;
    default:
        return true;
    }
    email_app_render();
    return true;
}

static void email_app_title(solar_os_context_t *ctx, char *buffer, size_t buffer_len)
{
    (void)ctx;
    if (buffer != NULL && buffer_len > 0) {
        strlcpy(buffer, email_app.view == EMAIL_APP_DETAIL ? "email: message" :
                email_app.view == EMAIL_APP_COMPOSE ? "email: compose" : "email", buffer_len);
    }
}

const solar_os_app_t solar_os_email_app = {
    .name = "email",
    .summary = "IMAP and SMTP email client",
    .app_class = SOLAR_OS_APP_CLASS_TUI,
    .flags = SOLAR_OS_APP_FLAG_RESUMABLE | SOLAR_OS_APP_FLAG_TEXT_EVENTS,
    .start = email_app_start,
    .resume = email_app_resume,
    .stop = email_app_stop,
    .event = email_app_event,
    .title = email_app_title,
    .state_slot = &email_app_state,
    .state_size = sizeof(email_app_state_t),
    .state_storage = SOLAR_OS_APP_STATE_EXTERNAL_PREFERRED,
};
