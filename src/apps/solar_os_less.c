#include "solar_os_less.h"

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "esp_attr.h"
#include "esp_err.h"
#include "solar_os_keys.h"
#include "solar_os_manual.h"
#include "solar_os_memory.h"
#include "solar_os_plumb.h"
#include "solar_os_plumb_service.h"
#include "solar_os_shell_io.h"
#include "solar_os_storage.h"
#include "solar_os_native_client_ui_utf8.h"
#include "solar_os_terminal_cells.h"
#include "solar_os_text_search.h"
#include "solar_os_tui_cells.h"
#include "solar_os_tui_widgets.h"
#include "solar_os_utf8.h"

#define LESS_MAX_BYTES (2U * 1024U * 1024U)
#define LESS_MESSAGE_MAX 72
#define LESS_TAB_WIDTH 4

typedef struct {
    const char *buffer;
    bool buffer_owned;
    size_t len;
    size_t top_offset;
    const char *app_name;
    const char *display_name;
    solar_os_text_search_state_t search;
    char message[LESS_MESSAGE_MAX];
} less_state_t;

typedef struct {
    less_state_t app;
    solar_os_shell_io_t fallback_io;
} less_cold_state_t;

static void *less_app_state;
#define less_state (((less_cold_state_t *)less_app_state)->app)
#define less_fallback_io (((less_cold_state_t *)less_app_state)->fallback_io)

static solar_os_shell_io_t *less_io(solar_os_context_t *ctx)
{
    return solar_os_shell_io_with_fallback(ctx, &less_fallback_io, true);
}

static const char *less_app_name(void)
{
    return less_state.app_name != NULL ? less_state.app_name : "less";
}

static void less_set_message(const char *message)
{
    strlcpy(less_state.message, message != NULL ? message : "", sizeof(less_state.message));
}

static size_t less_text_rows(solar_os_shell_io_t *io)
{
    const size_t rows = solar_os_shell_io_rows(io);
    return rows > 1 ? rows - 1 : 1;
}

static size_t less_cols_or_one(solar_os_shell_io_t *io)
{
    const size_t cols = solar_os_shell_io_cols(io);
    return cols > 0 ? cols : 1;
}

static size_t less_line_end(size_t offset)
{
    while (offset < less_state.len &&
           less_state.buffer[offset] != '\n' &&
           less_state.buffer[offset] != '\r') {
        offset++;
    }
    return offset;
}

static size_t less_next_line_start(size_t offset)
{
    size_t end = less_line_end(offset);
    if (end >= less_state.len) {
        return less_state.len;
    }
    if (less_state.buffer[end] == '\r' &&
        end + 1 < less_state.len &&
        less_state.buffer[end + 1] == '\n') {
        return end + 2;
    }
    return end + 1;
}

static size_t less_previous_line_start(size_t offset)
{
    if (offset > less_state.len) {
        offset = less_state.len;
    }
    if (offset == 0) {
        return 0;
    }

    if (less_state.buffer[offset - 1] == '\n') {
        offset--;
        if (offset > 0 && less_state.buffer[offset - 1] == '\r') {
            offset--;
        }
    } else if (less_state.buffer[offset - 1] == '\r') {
        offset--;
    } else {
        while (offset > 0 &&
               less_state.buffer[offset - 1] != '\n' &&
               less_state.buffer[offset - 1] != '\r') {
            offset--;
        }
        if (offset == 0) {
            return 0;
        }
        if (less_state.buffer[offset - 1] == '\n') {
            offset--;
            if (offset > 0 && less_state.buffer[offset - 1] == '\r') {
                offset--;
            }
        } else if (less_state.buffer[offset - 1] == '\r') {
            offset--;
        }
    }

    while (offset > 0 &&
           less_state.buffer[offset - 1] != '\n' &&
           less_state.buffer[offset - 1] != '\r') {
        offset--;
    }
    return offset;
}

static size_t less_line_start_for(size_t offset)
{
    if (offset > less_state.len) {
        offset = less_state.len;
    }
    while (offset > 0 &&
           less_state.buffer[offset - 1] != '\n' &&
           less_state.buffer[offset - 1] != '\r') {
        offset--;
    }
    return offset;
}

static bool less_is_wrap_space(uint8_t ch)
{
    return ch == ' ' || ch == '\t';
}

typedef struct {
    size_t end;
    size_t width;
    char replacement;
} less_cell_t;

static less_cell_t less_cell(const solar_os_shell_io_t *io, const char *text,
                            size_t offset, size_t limit, size_t column)
{
    less_cell_t cell = {.end = solar_os_utf8_grapheme_next(text, limit, offset)};
    if (text[offset] == '\t') {
        cell.width = LESS_TAB_WIDTH - column % LESS_TAB_WIDTH;
        cell.replacement = ' ';
        return cell;
    }

    const bool wide = solar_os_tui_io_uses_unicode_cells(io);
    while (offset < cell.end) {
        uint32_t codepoint;
        const size_t bytes = solar_os_ui_utf8_decode_checked(text + offset, cell.end - offset, &codepoint);
        if (!bytes || codepoint < 0x20U || (codepoint >= 0x7fU && codepoint <= 0x9fU)) {
            cell.width = 1;
            cell.replacement = '.';
            return cell;
        }
        if (io->kind == SOLAR_OS_SHELL_IO_KIND_TERMINAL) {
            if (!solar_os_terminal_ignores_combining_codepoint(codepoint)) cell.width++;
        } else {
            cell.width += wide ? solar_os_tui_unicode_cell_width(codepoint) : 1U;
        }
        offset += bytes;
    }
    return cell;
}

static size_t less_visual_end(const solar_os_shell_io_t *io, size_t offset,
                              size_t cols, size_t *next_offset)
{
    const char *text = less_state.buffer;
    const size_t length = less_state.len;
    size_t col = 0;
    size_t end = offset;
    size_t last_space = SIZE_MAX;
    bool saw_nonspace = false;

    while (end < length && text[end] != '\n' && text[end] != '\r') {
        const less_cell_t cell = less_cell(io, text, end, length, col);
        if (end > offset && cell.width > cols - col) break;
        if (less_is_wrap_space((uint8_t)text[end])) {
            if (saw_nonspace) last_space = end;
        } else {
            saw_nonspace = true;
        }
        end = cell.end;
        col += cell.width < cols - col ? cell.width : cols - col;
    }

    if (end >= length || text[end] == '\n' || text[end] == '\r') {
        *next_offset = less_next_line_start(end);
        return end;
    }

    if (last_space != SIZE_MAX) end = last_space;
    size_t next = end;
    while (next < length && less_is_wrap_space((uint8_t)text[next])) next++;
    *next_offset = next;
    return end;
}

static size_t less_next_visual_start(const solar_os_shell_io_t *io, size_t offset, size_t cols)
{
    size_t next;
    (void)less_visual_end(io, offset, cols, &next);
    return next;
}

static size_t less_visual_start_for_offset(const solar_os_shell_io_t *io, size_t offset, size_t cols)
{
    if (offset > less_state.len) {
        offset = less_state.len;
    }

    size_t current = less_line_start_for(offset);
    while (current < offset) {
        const size_t next = less_next_visual_start(io, current, cols);
        if (next > offset || next <= current) {
            break;
        }
        current = next;
    }
    return current;
}

static size_t less_previous_visual_start(const solar_os_shell_io_t *io, size_t offset, size_t cols)
{
    if (offset == 0 || less_state.len == 0) {
        return 0;
    }
    if (offset > less_state.len) {
        offset = less_state.len;
    }
    size_t line_start = less_line_start_for(offset);
    if (line_start == offset) {
        const size_t previous_line = less_previous_line_start(offset);
        if (previous_line == offset) {
            return offset;
        }
        line_start = previous_line;
    }

    size_t current = line_start;
    while (current < offset) {
        const size_t next = less_next_visual_start(io, current, cols);
        if (next >= offset || next <= current) {
            break;
        }
        current = next;
    }
    return current;
}

static size_t less_write_cell(solar_os_shell_io_t *io, const char *text, size_t offset,
                              less_cell_t cell, size_t column, size_t available)
{
    if (cell.replacement || cell.width > available) {
        const char fill = cell.replacement ? cell.replacement : '.';
        const size_t count = cell.width < available ? cell.width : available;
        for (size_t i = 0; i < count; i++) solar_os_shell_io_put_char(io, fill);
        return count;
    }
    if (cell.width || column) {
        solar_os_shell_io_write_len(io, text + offset, cell.end - offset);
    }
    return cell.width;
}

static void less_render_header(solar_os_shell_io_t *io)
{
    char detail[SOLAR_OS_TEXT_SEARCH_QUERY_MAX + LESS_MESSAGE_MAX + 32];
    const unsigned percent =
        less_state.len == 0 ? 100U : (unsigned)(((uint64_t)less_state.top_offset * 100ULL) /
                                                (uint64_t)less_state.len);
    if (less_state.search.input_active) {
        snprintf(detail, sizeof(detail), "  Find: %s_", less_state.search.input);
    } else if (less_state.message[0] != '\0') {
        snprintf(detail, sizeof(detail), "  %u%%  %s", percent, less_state.message);
    } else {
        snprintf(detail, sizeof(detail), "  %u%%", percent);
    }

    const char *parts[] = {less_app_name(), " ", less_state.display_name, detail};
    const size_t cols = solar_os_shell_io_cols(io);
    size_t written = 0;
    solar_os_shell_io_set_cursor(io, 0, 0);
    solar_os_shell_io_set_inverse(io, true);
    bool clipped = false;
    for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]) && !clipped && written < cols; i++) {
        const char *text = parts[i] != NULL ? parts[i] : "";
        const size_t length = strlen(text);
        for (size_t offset = 0; offset < length; ) {
            const less_cell_t cell = less_cell(io, text, offset, length, written);
            if (cell.width > cols - written) {
                clipped = true;
                break;
            }
            written += less_write_cell(io, text, offset, cell, written, cols - written);
            offset = cell.end;
        }
    }
    while (written < cols) {
        solar_os_shell_io_put_char(io, ' ');
        written++;
    }
    solar_os_shell_io_set_inverse(io, false);
}

static size_t less_render_text_row(solar_os_shell_io_t *io, size_t row, size_t offset, size_t cols)
{
    const char *text = less_state.buffer;
    const solar_os_text_search_match_t *match = &less_state.search.match;
    size_t next;
    const size_t end = less_visual_end(io, offset, cols, &next);
    size_t column = 0;
    bool inverse = false;

    solar_os_shell_io_set_cursor(io, row, 0);
    while (offset < end) {
        const less_cell_t cell = less_cell(io, text, offset, end, column);
        const bool highlighted = less_state.search.match_valid &&
            cell.end > match->offset && offset < match->offset + match->length;
        if (highlighted != inverse) {
            inverse = highlighted;
            solar_os_shell_io_set_inverse(io, inverse);
        }
        column += less_write_cell(io, text, offset, cell, column, cols - column);
        offset = cell.end;
    }
    if (inverse) solar_os_shell_io_set_inverse(io, false);
    return next;
}

static void less_render(solar_os_context_t *ctx)
{
    solar_os_shell_io_t *io = less_io(ctx);

    solar_os_shell_io_clear(io);
    less_render_header(io);

    size_t offset = less_state.top_offset;
    const size_t rows = less_text_rows(io);
    const size_t cols = less_cols_or_one(io);
    for (size_t row = 0; row < rows && offset < less_state.len; row++) {
        offset = less_render_text_row(io, row + 1U, offset, cols);
    }
    solar_os_shell_io_flush(io);
}

static void less_move_down(solar_os_context_t *ctx, size_t lines)
{
    solar_os_shell_io_t *io = less_io(ctx);
    const size_t cols = less_cols_or_one(io);

    for (size_t i = 0; i < lines; i++) {
        const size_t next = less_next_visual_start(io, less_state.top_offset, cols);
        if (next >= less_state.len) {
            break;
        }
        less_state.top_offset = next;
    }
    less_set_message("");
}

static void less_move_up(solar_os_context_t *ctx, size_t lines)
{
    solar_os_shell_io_t *io = less_io(ctx);
    const size_t cols = less_cols_or_one(io);

    for (size_t i = 0; i < lines; i++) {
        const size_t previous = less_previous_visual_start(io, less_state.top_offset, cols);
        if (previous == less_state.top_offset) {
            break;
        }
        less_state.top_offset = previous;
        if (less_state.top_offset == 0) {
            break;
        }
    }
    less_set_message("");
}

static void less_page_down(solar_os_context_t *ctx)
{
    const size_t rows = less_text_rows(less_io(ctx));
    less_move_down(ctx, rows > 1 ? rows - 1 : 1);
}

static void less_page_up(solar_os_context_t *ctx)
{
    const size_t rows = less_text_rows(less_io(ctx));
    less_move_up(ctx, rows > 1 ? rows - 1 : 1);
}

static void less_move_bottom(solar_os_context_t *ctx)
{
    size_t offset = less_state.len;
    solar_os_shell_io_t *io = less_io(ctx);
    const size_t rows = less_text_rows(io);
    const size_t cols = less_cols_or_one(io);

    for (size_t i = 0; i < rows; i++) {
        const size_t previous = less_previous_visual_start(io, offset, cols);
        offset = previous;
        if (offset == 0) {
            break;
        }
    }
    less_state.top_offset = offset;
    less_set_message("");
}

static void less_apply_match(solar_os_context_t *ctx, size_t offset)
{
    solar_os_shell_io_t *io = less_io(ctx);
    const size_t cols = less_cols_or_one(io);

    less_state.search.match.offset = offset;
    less_state.search.match_valid = true;
    less_state.top_offset = less_visual_start_for_offset(io, offset, cols);
}

static bool less_find_search(solar_os_context_t *ctx, bool forward, bool next)
{
    if (less_state.search.query_len == 0) {
        less_set_message("empty search");
        return false;
    }
    const bool continuing = next && less_state.search.match_valid;
    const size_t anchor = continuing ? less_state.search.match.offset : less_state.top_offset;
    solar_os_text_search_match_t match;
    if (!solar_os_text_search_find(less_state.buffer,
                                   less_state.len,
                                   less_state.search.query,
                                   anchor,
                                   continuing,
                                   forward ? SOLAR_OS_TEXT_SEARCH_FORWARD :
                                             SOLAR_OS_TEXT_SEARCH_BACKWARD,
                                   &match)) {
        less_state.search.match_valid = false;
        less_set_message("not found");
        return false;
    }

    less_state.search.match = match;
    less_apply_match(ctx, match.offset);
    less_set_message(match.wrapped ? "wrapped" : "");
    return true;
}

static void less_start_search(void)
{
    solar_os_text_search_begin_input(&less_state.search);
    less_set_message("");
}

static void less_submit_search(solar_os_context_t *ctx)
{
    if (solar_os_text_search_submit_input(&less_state.search)) {
        (void)less_find_search(ctx, true, false);
    } else {
        less_set_message("empty search");
    }
}

static void less_cancel_search(void)
{
    solar_os_text_search_cancel_input(&less_state.search);
    less_set_message("");
}

static bool less_handle_search_input(solar_os_context_t *ctx, uint8_t ch,
                                     const solar_os_event_t *event)
{
    switch (ch) {
    case SOLAR_OS_KEY_ESCAPE:
        less_cancel_search();
        break;
    case '\r':
    case '\n':
        less_submit_search(ctx);
        break;
    default:
        if (solar_os_tui_input_tail_event(less_state.search.input, sizeof(less_state.search.input), event)) {
            less_state.search.input_len = strlen(less_state.search.input);
        }
        break;
    }

    less_render(ctx);
    return true;
}

static esp_err_t less_load_file(const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        less_set_message("not a file");
        return ESP_ERR_NOT_FOUND;
    }
    if (st.st_size < 0 || (uint64_t)st.st_size > LESS_MAX_BYTES) {
        less_set_message("file too large");
        return ESP_ERR_INVALID_SIZE;
    }

    const size_t len = (size_t)st.st_size;
    char *buffer = solar_os_memory_alloc(len + 1,
                                         SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
                                         "less.file");
    if (buffer == NULL) {
        less_set_message("out of memory");
        return ESP_ERR_NO_MEM;
    }

    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        solar_os_memory_free(buffer);
        char message[sizeof(less_state.message)];
        snprintf(message, sizeof(message), "open failed: %s", strerror(errno));
        less_set_message(message);
        return ESP_FAIL;
    }

    const size_t read_len = len > 0 ? fread(buffer, 1, len, file) : 0;
    const bool read_error = ferror(file);
    fclose(file);
    if (read_error || read_len != len) {
        solar_os_memory_free(buffer);
        less_set_message("read failed");
        return ESP_FAIL;
    }

    buffer[len] = '\0';
    less_state.buffer = buffer;
    less_state.buffer_owned = true;
    less_state.len = len;
    return ESP_OK;
}

static esp_err_t less_load_manual(const char *id)
{
    const solar_os_manual_page_t *page = solar_os_manual_find(id);
    if (page == NULL || page->body == NULL) {
        less_set_message("manual entry not found");
        return ESP_ERR_NOT_FOUND;
    }
    less_state.app_name = "man";
    less_state.display_name = page->id;
    return solar_os_manual_load_body(page,
                                     &less_state.buffer,
                                     &less_state.len,
                                     &less_state.buffer_owned);
}

static esp_err_t less_start_common(solar_os_context_t *ctx, const char *app_name)
{
    memset(&less_state, 0, sizeof(less_state));
    less_state.app_name = app_name;

    const int argc = solar_os_context_argc(ctx);
    if (argc != 2) {
        char message[LESS_MESSAGE_MAX];
        snprintf(message, sizeof(message), "usage: %s <file>", less_app_name());
        solar_os_context_finish(ctx, 2, message);
        return ESP_OK;
    }

    const char *arg = solar_os_context_argv(ctx, 1);
    if (arg != NULL && strncmp(arg, "man:", 4) == 0) {
        const esp_err_t err = less_load_manual(arg + 4);
        if (err != ESP_OK) {
            solar_os_context_finish(ctx, 1, less_state.message);
            return ESP_OK;
        }
        less_render(ctx);
        return ESP_OK;
    }
    less_state.display_name = arg;
    char *path = solar_os_memory_alloc(SOLAR_OS_STORAGE_LONG_PATH_MAX,
                                      SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "less.path");
    if (path == NULL) {
        solar_os_context_finish(ctx, 1, "out of memory");
        return ESP_OK;
    }
    esp_err_t err = solar_os_storage_resolve_path(arg, path, SOLAR_OS_STORAGE_LONG_PATH_MAX);
    if (err == ESP_OK) {
        err = less_load_file(path);
    } else {
        less_set_message(err == ESP_ERR_INVALID_SIZE ? "path too long" : "invalid path");
    }
    solar_os_memory_free(path);
    if (err != ESP_OK) {
        solar_os_context_finish(ctx, 1, less_state.message);
        return ESP_OK;
    }

    less_state.top_offset = 0;
    less_render(ctx);
    return ESP_OK;
}

static esp_err_t less_start(solar_os_context_t *ctx)
{
    return less_start_common(ctx, "less");
}

static void less_stop(solar_os_context_t *ctx)
{
    (void)ctx;
    if (less_state.buffer_owned) {
        solar_os_manual_release_text(less_state.buffer, true);
    }
    memset(&less_state, 0, sizeof(less_state));
}

static size_t less_current_line(void)
{
    /* The top of the viewport, counted in logical lines; close enough for
     * an editor handoff even when long lines wrap. */
    size_t line = 1;
    const size_t limit = less_state.top_offset < less_state.len ?
        less_state.top_offset : less_state.len;
    for (size_t i = 0; i < limit; i++) {
        if (less_state.buffer[i] == '\n') {
            line++;
        }
    }
    return line;
}

#if SOLAR_OS_PACKAGE_SERVICE_PLUMB
static char less_plumb_nonce[9];
static int less_plumb_pending;

static void less_plumb_poll(void)
{
    if (less_plumb_pending == 0) {
        return;
    }
    solar_os_plumb_t *plumb = solar_os_plumb_service();
    char verdict[32];
    char target[32];
    if (plumb != NULL &&
        solar_os_plumb_check_outcome(plumb, "less", less_plumb_nonce,
            verdict, sizeof(verdict), target, sizeof(target))) {
        less_plumb_pending = 0;
        if (strcmp(verdict, "delivered") == 0) {
            less_set_message("opened in editor");
        } else if (strcmp(verdict, "dropped-busy") == 0) {
            less_set_message("editor is already open");
        } else if (strcmp(verdict, "dropped-unresolvable") == 0) {
            less_set_message("no editor for file");
        } else {
            less_set_message("plumb failed");
        }
        return;
    }
    if (++less_plumb_pending > 24) {
        less_plumb_pending = 0;
        less_set_message("plumb: no response");
    }
}

static void less_edit_current(solar_os_context_t *ctx)
{
    (void)ctx;
    if (less_state.display_name[0] == '\0') {
        less_set_message("not a file");
        return;
    }
    solar_os_plumb_t *plumb = solar_os_plumb_service();
    if (plumb == NULL) {
        less_set_message("[ NO PLUMB ]");
        return;
    }
    bool available = false;
    if (plumb->io->exists(plumb->io->user, SOLAR_OS_PLUMB_ROOT, &available) !=
            SOLAR_OS_PLUMB_OK ||
        !available) {
        less_set_message("[ NO PLUMB ]");
        return;
    }
    char message[SOLAR_OS_PLUMB_MESSAGE_MAX];
    solar_os_plumb_nonce_new(plumb, less_plumb_nonce);
    const int written = snprintf(message, sizeof(message),
        "to: edit\npath: %s\nline: %u\nfocus: yes\nid: %s\n",
        less_state.display_name, (unsigned)less_current_line(), less_plumb_nonce);
    if (written <= 0 || (size_t)written >= sizeof(message) ||
        solar_os_plumb_post(plumb, "less", message,
            (size_t)written) != SOLAR_OS_PLUMB_OK) {
        less_set_message("plumb rejected");
        return;
    }
    less_plumb_pending = 1;
    less_set_message("handed to editor");
}

#else
/* Without the dispatcher package the handoff rides the open-file
 * contract alone: the request is staged straight into the editor's
 * data directory, with the viewed line for the position handoff. */
static void less_plumb_poll(void)
{
}

static void less_edit_current(solar_os_context_t *ctx)
{
    (void)ctx;
    if (less_state.display_name[0] == '\0') {
        less_set_message("not a file");
        return;
    }
    char edit_dir[SOLAR_OS_STORAGE_PATH_MAX];
    char open_path[SOLAR_OS_STORAGE_PATH_MAX + 8];
    char staged[SOLAR_OS_STORAGE_PATH_MAX + 16];
    if (solar_os_storage_default_path(".edit", edit_dir, sizeof(edit_dir)) !=
            ESP_OK ||
        solar_os_storage_makedirs(edit_dir, true) != ESP_OK) {
        less_set_message("handoff failed");
        return;
    }
    snprintf(open_path, sizeof(open_path), "%s/open", edit_dir);
    snprintf(staged, sizeof(staged), "%s/open.tmp", edit_dir);
    char request[SOLAR_OS_STORAGE_PATH_MAX + 96];
    const int written = snprintf(request, sizeof(request),
        "to: edit\npath: %s\nline: %u\nfocus: yes\n",
        less_state.display_name, (unsigned)less_current_line());
    if (written <= 0 || (size_t)written >= sizeof(request) ||
        solar_os_storage_write_file(staged, request, (size_t)written,
            false) != ESP_OK ||
        solar_os_storage_rename(staged, open_path) != ESP_OK) {
        (void)solar_os_storage_remove(staged);
        less_set_message("handoff failed");
        return;
    }
    less_set_message("staged; open edit to continue");
}
#endif

static bool less_event(solar_os_context_t *ctx, const solar_os_event_t *event)
{
    if (event == NULL) return false;
    if (event->type == SOLAR_OS_EVENT_TICK) {
        less_plumb_poll();
        return true;
    }
    uint8_t ch;
    const bool key = solar_os_tui_event_key(event, &ch);
    if (!key && (event->type != SOLAR_OS_EVENT_TEXT || !less_state.search.input_active)) return false;
    if (ch == SOLAR_OS_KEY_APP_EXIT) {
        solar_os_context_finish(ctx, 0, NULL);
        return true;
    }

    if (less_state.search.input_active) {
        return less_handle_search_input(ctx, ch, event);
    }

    switch (ch) {
    case 'v':
    case 'V':
        /* Hand the current file to the editor through plumb. */
        less_edit_current(ctx);
        return true;
    case SOLAR_OS_KEY_ESCAPE:
    case 'q':
    case 'Q':
        solar_os_context_finish(ctx, 0, NULL);
        return true;
    case SOLAR_OS_KEY_DOWN:
    case 'j':
        less_move_down(ctx, 1);
        break;
    case SOLAR_OS_KEY_UP:
    case 'k':
        less_move_up(ctx, 1);
        break;
    case SOLAR_OS_KEY_PAGE_DOWN:
    case ' ':
        less_page_down(ctx);
        break;
    case SOLAR_OS_KEY_PAGE_UP:
    case 'b':
    case 'B':
    case 0x02:
        less_page_up(ctx);
        break;
    case SOLAR_OS_KEY_HOME:
    case 'g':
        less_state.top_offset = 0;
        less_set_message("");
        break;
    case SOLAR_OS_KEY_END:
    case 'G':
        less_move_bottom(ctx);
        break;
    case '/':
    case 0x06:
        less_start_search();
        break;
    case SOLAR_OS_KEY_F3:
    case 'n':
        (void)less_find_search(ctx, true, true);
        break;
    case 'N':
        (void)less_find_search(ctx, false, true);
        break;
    default:
        return true;
    }

    less_render(ctx);
    return true;
}

const solar_os_app_t solar_os_less_app = {
    .name = "less",
    .summary = "text file pager",
    .app_class = SOLAR_OS_APP_CLASS_TUI,
    .flags = SOLAR_OS_APP_FLAG_TEXT_EVENTS,
    .start = less_start,
    .stop = less_stop,
    .event = less_event,
    .state_slot = &less_app_state,
    .state_size = sizeof(less_cold_state_t),
    .state_storage = SOLAR_OS_APP_STATE_EXTERNAL_PREFERRED,
};
