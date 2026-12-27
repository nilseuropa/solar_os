#pragma once

#include <string.h>

#include "solar_os_keys.h"
#include "solar_os_memory.h"
#include "solar_os_path_limits.h"
#include "solar_os_text_search.h"
#include "solar_os_native_client_ui_utf8.h"
#include "solar_os_utf8.h"

typedef struct {
    char *input;
    char *query;
    size_t input_len;
    size_t input_capacity;
    size_t query_len;
    size_t query_capacity;
    bool input_active;
} solar_os_file_search_state_t;

static inline const char *solar_os_file_search_input(const solar_os_file_search_state_t *state)
{
    return state->input_len != 0 ? state->input : "";
}

static inline bool solar_os_file_search_reserve(solar_os_file_search_state_t *state, size_t needed)
{
    if (needed <= state->input_capacity) return true;
    if (needed > SOLAR_OS_STORAGE_LONG_PATH_MAX) return false;
    size_t capacity = state->input_capacity != 0 ? state->input_capacity : 32U;
    while (capacity < needed) capacity *= 2U;
    char *input = solar_os_memory_realloc(state->input, capacity,
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "files.search");
    if (input == NULL) return false;
    state->input = input;
    state->input_capacity = capacity;
    return true;
}

static inline void solar_os_file_search_release(solar_os_file_search_state_t *state)
{
    solar_os_memory_free(state->input);
    solar_os_memory_free(state->query);
    memset(state, 0, sizeof(*state));
}

/* Panel quick search has an implicit trailing '*'. */
static inline bool solar_os_file_search_matches(const char *name, const char *pattern)
{
    const size_t length = strlen(name);
    size_t offset = 0, retry = 0;
    const char *star = NULL;
    while (*pattern) {
        if (*pattern == '*') {
            star = ++pattern;
            retry = offset;
            continue;
        }
        if (*pattern == '?' && offset < length) {
            pattern++;
            offset = solar_os_utf8_grapheme_next(name, length, offset);
            continue;
        }
        const size_t literal = strcspn(pattern, "*?");
        const size_t matched = literal && offset < length ?
            solar_os_text_search_match_prefix(name + offset, length - offset, pattern, literal) : 0;
        if (matched) {
            pattern += literal;
            offset += matched;
        } else if (star && retry < length) {
            retry = solar_os_utf8_grapheme_next(name, length, retry);
            offset = retry;
            pattern = star;
        } else {
            return false;
        }
    }
    return true;
}

static inline bool solar_os_file_search_find(solar_os_file_search_state_t *state,
                                             size_t count,
                                             solar_os_text_search_segment_fn segment,
                                             void *user,
                                             size_t *cursor,
                                             bool next)
{
    if (count == 0U) {
        return false;
    }
    size_t index = *cursor < count ? *cursor : 0U;
    if (next) {
        index = index + 1U < count ? index + 1U : 0U;
    }
    for (size_t remaining = count; remaining > 0U; remaining--) {
        const char *name = NULL;
        size_t length = 0U;
        if (segment(user, index, &name, &length) && name != NULL &&
            solar_os_file_search_matches(name, solar_os_file_search_input(state))) {
            *cursor = index;
            return true;
        }
        index = index + 1U < count ? index + 1U : 0U;
    }
    return false;
}

static inline void solar_os_file_search_begin(solar_os_file_search_state_t *state,
                                              size_t count,
                                              solar_os_text_search_segment_fn segment,
                                              void *user,
                                              size_t *cursor)
{
    if (!state->input_active) {
        if (count > 0U) {
            state->input_active = true;
            state->input_len = 0U;
            if (state->input != NULL) state->input[0] = '\0';
        }
        return;
    }
    /* A second search key recalls the previous pattern in this pane. */
    if (state->input_len == 0U && state->query_len != 0U &&
        solar_os_file_search_reserve(state, state->query_len + 1U)) {
        memcpy(state->input, state->query, state->query_len + 1U);
        state->input_len = state->query_len;
    }
    (void)solar_os_file_search_find(state, count, segment, user, cursor, true);
}

static inline void solar_os_file_search_stop(solar_os_file_search_state_t *state)
{
    if (state->input_active && state->input_len > 0U) {
        char *previous = state->query;
        const size_t previous_capacity = state->query_capacity;
        state->query = state->input;
        state->query_len = state->input_len;
        state->query_capacity = state->input_capacity;
        state->input = previous;
        state->input_capacity = previous_capacity;
        state->input_len = 0U;
    }
    state->input_active = false;
}

static inline void solar_os_file_search_text(solar_os_file_search_state_t *state,
                                             const char *text, size_t length, size_t count,
                                             solar_os_text_search_segment_fn segment,
                                             void *user, size_t *cursor)
{
    if (!length || length >= SOLAR_OS_STORAGE_LONG_PATH_MAX - state->input_len ||
        !solar_os_file_search_reserve(state, state->input_len + length + 1U)) return;
    const size_t previous = state->input_len;
    memcpy(state->input + previous, text, length);
    state->input_len += length;
    state->input[state->input_len] = '\0';
    if (!solar_os_file_search_find(state, count, segment, user, cursor, false)) {
        state->input_len = previous;
        state->input[previous] = '\0';
    }
}

/* Return false for commands so the app can navigate, open, or operate on the
 * selected entry with the same key that ends quick search. */
static inline bool solar_os_file_search_key(solar_os_file_search_state_t *state,
                                            uint8_t ch,
                                            size_t count,
                                            solar_os_text_search_segment_fn segment,
                                            void *user,
                                            size_t *cursor)
{
    /* Modifier-only key events must not interrupt a repeated Ctrl/Alt+S. */
    if (ch == 0U || ch == SOLAR_OS_KEY_CTRL) {
        return true;
    }
    if (ch == SOLAR_OS_KEY_ESCAPE || ch == 0x07U) {
        solar_os_file_search_stop(state);
        return true;
    }
    if (ch == '\b' || ch == 0x7fU || ch == SOLAR_OS_KEY_DELETE) {
        if (state->input_len != 0U) {
            state->input_len = solar_os_utf8_grapheme_previous(state->input, state->input_len);
            state->input[state->input_len] = '\0';
        }
        (void)solar_os_file_search_find(state, count, segment, user, cursor, false);
        return true;
    }
    /* 0x80..0xaf are normalized navigation/control keys, not text. */
    if ((ch >= ' ' && ch < 0x7fU) || ch >= 0xb0U) {
        char text[4];
        const size_t length = solar_os_ui_utf8_encode(ch, text);
        solar_os_file_search_text(state, text, length, count, segment, user, cursor);
        return true;
    }
    solar_os_file_search_stop(state);
    return false;
}
