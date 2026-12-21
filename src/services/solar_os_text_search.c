#include "solar_os_text_search.h"

#include <stdint.h>
#include <string.h>

#include "solar_os_native_client_ui_utf8.h"

#define TEXT_FOLD_MAX 3U

typedef struct {
    uint32_t first;
    uint32_t last;
    int32_t delta;
    uint32_t stride;
} text_fold_range_t;

typedef struct {
    uint32_t source;
    uint32_t target[TEXT_FOLD_MAX];
} text_fold_mapping_t;

#include "solar_os_text_casefold.inc"

typedef struct {
    const char *text;
    size_t len;
    size_t offset;
    uint32_t folded[TEXT_FOLD_MAX];
    size_t index;
    size_t count;
} text_fold_stream_t;

static uint32_t text_search_fold_ascii(uint32_t codepoint)
{
    return codepoint >= 'A' && codepoint <= 'Z' ? codepoint + ('a' - 'A') : codepoint;
}

static size_t text_search_fold(uint32_t codepoint, uint32_t folded[TEXT_FOLD_MAX])
{
    folded[0] = codepoint;
    if (codepoint < 0x80U) {
        folded[0] = text_search_fold_ascii(codepoint);
        return 1;
    }
    if (codepoint > 0x10ffffU) {
        return 1;
    }

    size_t low = 0;
    size_t high = sizeof(text_fold_ranges) / sizeof(text_fold_ranges[0]);
    while (low < high) {
        const size_t mid = low + (high - low) / 2U;
        const text_fold_range_t *range = &text_fold_ranges[mid];
        if (codepoint < range->first) {
            high = mid;
        } else if (codepoint > range->last) {
            low = mid + 1U;
        } else {
            if (range->stride == 1U || ((codepoint - range->first) & 1U) == 0) {
                folded[0] = (uint32_t)((int32_t)codepoint + range->delta);
                return 1;
            }
            break;
        }
    }

    low = 0;
    high = sizeof(text_fold_mappings) / sizeof(text_fold_mappings[0]);
    while (low < high) {
        const size_t mid = low + (high - low) / 2U;
        const text_fold_mapping_t *mapping = &text_fold_mappings[mid];
        if (codepoint < mapping->source) {
            high = mid;
        } else if (codepoint > mapping->source) {
            low = mid + 1U;
        } else {
            size_t count = 0;
            while (count < TEXT_FOLD_MAX && mapping->target[count] != 0U) {
                folded[count] = mapping->target[count];
                count++;
            }
            return count;
        }
    }
    return 1;
}

static bool text_fold_next(text_fold_stream_t *stream, uint32_t *value)
{
    if (stream->index == stream->count) {
        if (stream->offset == stream->len) {
            return false;
        }
        const char *text = stream->text + stream->offset;
        const uint8_t byte = (uint8_t)*text;
        uint32_t codepoint = byte;
        size_t bytes = 1U;
        if (byte >= 0x80U) {
            bytes = solar_os_ui_utf8_decode_n(text, stream->len - stream->offset, &codepoint);
            if (bytes == 1U) {
                /* Compare malformed bytes literally, outside the Unicode range. */
                codepoint = 0x110000U + byte;
            }
        }
        stream->offset += bytes;
        stream->index = 0;
        stream->count = text_search_fold(codepoint, stream->folded);
    }
    *value = stream->folded[stream->index++];
    return true;
}

size_t solar_os_text_search_match_prefix(const char *text,
                                       size_t text_len,
                                       const char *query,
                                       size_t query_len)
{
    size_t offset = 0;
    while (offset < text_len && offset < query_len) {
        const uint8_t actual = (uint8_t)text[offset];
        const uint8_t wanted = (uint8_t)query[offset];
        if ((actual | wanted) >= 0x80U) {
            break;
        }
        if (text_search_fold_ascii(actual) != text_search_fold_ascii(wanted)) {
            return 0;
        }
        offset++;
    }
    if (offset == query_len) {
        return offset;
    }
    if (offset == text_len) {
        return 0;
    }

    text_fold_stream_t actual = {.text = text, .len = text_len, .offset = offset};
    text_fold_stream_t wanted = {.text = query, .len = query_len, .offset = offset};
    uint32_t expected;
    while (text_fold_next(&wanted, &expected)) {
        uint32_t value;
        if (!text_fold_next(&actual, &value) || value != expected) {
            return 0;
        }
    }
    /* A match ends on a source character boundary, including expansions. */
    return actual.index == actual.count ? actual.offset : 0U;
}

void solar_os_text_search_reset(solar_os_text_search_state_t *state)
{
    if (state != NULL) {
        memset(state, 0, sizeof(*state));
    }
}

static void text_search_set_input_active(solar_os_text_search_state_t *state, bool active)
{
    if (state == NULL || state->query_len >= sizeof(state->query)) {
        return;
    }
    memcpy(state->input, state->query, state->query_len);
    state->input_len = state->query_len;
    state->input[state->input_len] = '\0';
    state->input_active = active;
}

void solar_os_text_search_begin_input(solar_os_text_search_state_t *state)
{
    text_search_set_input_active(state, true);
}

void solar_os_text_search_cancel_input(solar_os_text_search_state_t *state)
{
    text_search_set_input_active(state, false);
}

bool solar_os_text_search_input_append(solar_os_text_search_state_t *state, char ch)
{
    if (state == NULL || !state->input_active ||
        state->input_len >= sizeof(state->input) - 1U) {
        return false;
    }
    state->input[state->input_len++] = ch;
    state->input[state->input_len] = '\0';
    return true;
}

bool solar_os_text_search_input_backspace(solar_os_text_search_state_t *state)
{
    if (state == NULL || !state->input_active || state->input_len == 0U ||
        state->input_len >= sizeof(state->input)) {
        return false;
    }
    state->input[--state->input_len] = '\0';
    return true;
}

bool solar_os_text_search_set_query(solar_os_text_search_state_t *state,
                                    const char *query)
{
    if (state == NULL || query == NULL) {
        return false;
    }
    const size_t query_len = strlen(query);
    if (query_len == 0U || query_len >= sizeof(state->query)) {
        state->query_len = 0U;
        state->query[0] = '\0';
        state->match_valid = false;
        return false;
    }
    memmove(state->query, query, query_len + 1U);
    state->query_len = query_len;
    state->match_valid = false;
    return true;
}

bool solar_os_text_search_submit_input(solar_os_text_search_state_t *state)
{
    if (state == NULL || !state->input_active || state->input_len >= sizeof(state->input)) {
        return false;
    }
    state->input[state->input_len] = '\0';
    state->input_active = false;
    return solar_os_text_search_set_query(state, state->input);
}

static bool text_search_forward(size_t segment_count,
                                solar_os_text_search_segment_fn segment,
                                void *user,
                                const char *query,
                                size_t query_len,
                                size_t start_segment,
                                size_t start_offset,
                                solar_os_text_search_match_t *match)
{
    for (size_t segment_index = start_segment; segment_index < segment_count; segment_index++) {
        const char *text = NULL;
        size_t text_len = 0U;
        if (!segment(user, segment_index, &text, &text_len) || text == NULL) {
            continue;
        }
        const size_t first = segment_index == start_segment ? start_offset : 0U;
        for (size_t offset = first; offset < text_len; offset++) {
            const size_t length = solar_os_text_search_match_prefix(text + offset, text_len - offset,
                                                          query, query_len);
            if (length != 0U) {
                *match = (solar_os_text_search_match_t){
                    .segment_index = segment_index,
                    .offset = offset,
                    .length = length,
                };
                return true;
            }
        }
    }
    return false;
}

static bool text_search_backward(solar_os_text_search_segment_fn segment,
                                 void *user,
                                 const char *query,
                                 size_t query_len,
                                 size_t start_segment,
                                 size_t start_offset,
                                 solar_os_text_search_match_t *match)
{
    for (size_t segment_count = start_segment + 1U; segment_count > 0U; segment_count--) {
        const size_t segment_index = segment_count - 1U;
        const char *text = NULL;
        size_t text_len = 0U;
        if (!segment(user, segment_index, &text, &text_len) || text == NULL || text_len == 0U) {
            continue;
        }
        size_t last = text_len - 1U;
        if (segment_index == start_segment && start_offset < last) {
            last = start_offset;
        }
        for (size_t offset_count = last + 1U; offset_count > 0U; offset_count--) {
            const size_t offset = offset_count - 1U;
            const size_t length = solar_os_text_search_match_prefix(text + offset, text_len - offset,
                                                          query, query_len);
            if (length != 0U) {
                *match = (solar_os_text_search_match_t){
                    .segment_index = segment_index,
                    .offset = offset,
                    .length = length,
                };
                return true;
            }
        }
    }
    return false;
}

bool solar_os_text_search_find_segments(size_t segment_count,
                                        solar_os_text_search_segment_fn segment,
                                        void *user,
                                        const char *query,
                                        size_t anchor_segment,
                                        size_t anchor_offset,
                                        bool skip_anchor,
                                        solar_os_text_search_direction_t direction,
                                        solar_os_text_search_match_t *match)
{
    if (segment_count == 0U || segment == NULL || query == NULL || match == NULL ||
        (direction != SOLAR_OS_TEXT_SEARCH_FORWARD && direction != SOLAR_OS_TEXT_SEARCH_BACKWARD)) {
        return false;
    }
    const size_t query_len = strlen(query);
    if (query_len == 0U) {
        return false;
    }
    if (anchor_segment >= segment_count) {
        anchor_segment = direction == SOLAR_OS_TEXT_SEARCH_FORWARD ? 0U : segment_count - 1U;
        anchor_offset = direction == SOLAR_OS_TEXT_SEARCH_FORWARD ? 0U : SIZE_MAX;
        skip_anchor = false;
    }

    if (direction == SOLAR_OS_TEXT_SEARCH_FORWARD) {
        if (skip_anchor && anchor_offset < SIZE_MAX) {
            anchor_offset++;
        }
        if (text_search_forward(segment_count, segment, user, query, query_len,
                                anchor_segment, anchor_offset, match)) {
            return true;
        }
        if (text_search_forward(segment_count, segment, user, query, query_len,
                                0U, 0U, match)) {
            match->wrapped = true;
            return true;
        }
    } else {
        if (skip_anchor) {
            if (anchor_offset > 0U) {
                anchor_offset--;
            } else if (anchor_segment > 0U) {
                anchor_segment--;
                anchor_offset = SIZE_MAX;
            } else {
                anchor_segment = segment_count - 1U;
                anchor_offset = SIZE_MAX;
                if (text_search_backward(segment, user, query, query_len,
                                         anchor_segment, anchor_offset, match)) {
                    match->wrapped = true;
                    return true;
                }
                return false;
            }
        }
        if (text_search_backward(segment, user, query, query_len,
                                 anchor_segment, anchor_offset, match)) {
            return true;
        }
        if (text_search_backward(segment, user, query, query_len,
                                 segment_count - 1U, SIZE_MAX, match)) {
            match->wrapped = true;
            return true;
        }
    }
    return false;
}

typedef struct {
    const char *text;
    size_t text_len;
} text_search_single_segment_t;

static bool text_search_single_segment(void *user,
                                       size_t segment_index,
                                       const char **text,
                                       size_t *text_len)
{
    text_search_single_segment_t *single = (text_search_single_segment_t *)user;
    if (single == NULL || segment_index != 0U || text == NULL || text_len == NULL) {
        return false;
    }
    *text = single->text;
    *text_len = single->text_len;
    return true;
}

bool solar_os_text_search_find(const char *text,
                               size_t text_len,
                               const char *query,
                               size_t anchor_offset,
                               bool skip_anchor,
                               solar_os_text_search_direction_t direction,
                               solar_os_text_search_match_t *match)
{
    text_search_single_segment_t single = {
        .text = text,
        .text_len = text_len,
    };
    return solar_os_text_search_find_segments(1U,
                                              text_search_single_segment,
                                              &single,
                                              query,
                                              0U,
                                              anchor_offset,
                                              skip_anchor,
                                              direction,
                                              match);
}
