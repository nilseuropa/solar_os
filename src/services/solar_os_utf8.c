#include "solar_os_utf8.h"
#include "solar_os_native_client_ui_utf8.h"

#include <string.h>

typedef enum {
    GB_OTHER, GB_CR, GB_LF, GB_CONTROL, GB_EXTEND, GB_ZWJ, GB_REGIONAL_INDICATOR,
    GB_PREPEND, GB_SPACINGMARK, GB_L, GB_V, GB_T, GB_LV, GB_LVT,
} grapheme_break_t;

typedef enum { INCB_NONE, INCB_CONSONANT, INCB_EXTEND, INCB_LINKER } indic_conjunct_t;

typedef struct {
    uint32_t first_property;
    uint32_t last;
} utf8_property_range_t;

#include "solar_os_utf8_grapheme.inc"

static unsigned utf8_property(uint32_t codepoint, const utf8_property_range_t *ranges, size_t count)
{
    size_t low = 0;
    while (low < count) {
        const size_t middle = low + (count - low) / 2U;
        const utf8_property_range_t range = ranges[middle];
        if (codepoint < (range.first_property >> 4)) count = middle;
        else if (codepoint > range.last) low = middle + 1U;
        else return range.first_property & 0xFU;
    }
    return 0;
}

#define UTF8_PROPERTY(codepoint, ranges) \
    utf8_property(codepoint, ranges, sizeof(ranges) / sizeof((ranges)[0]))

static grapheme_break_t grapheme_break(uint32_t codepoint)
{
    if (codepoint < 0x80U) {
        if (codepoint == '\r') return GB_CR;
        if (codepoint == '\n') return GB_LF;
        return codepoint < 0x20U || codepoint == 0x7FU ? GB_CONTROL : GB_OTHER;
    }
    if (codepoint >= 0xAC00U && codepoint <= 0xD7A3U)
        return (codepoint - 0xAC00U) % 28U ? GB_LVT : GB_LV;
    return UTF8_PROPERTY(codepoint, grapheme_break_ranges);
}

static bool grapheme_control(grapheme_break_t property)
{
    return property == GB_CONTROL || property == GB_CR || property == GB_LF;
}

typedef struct {
    grapheme_break_t previous;
    indic_conjunct_t conjunct;
    bool pictograph;
    bool pictograph_before_zwj;
    bool odd_regional_indicators;
} grapheme_state_t;

static void grapheme_feed(grapheme_state_t *state, grapheme_break_t property,
                          indic_conjunct_t indic, bool pictograph)
{
    state->previous = property;
    state->odd_regional_indicators = property == GB_REGIONAL_INDICATOR &&
        !state->odd_regional_indicators;
    state->pictograph_before_zwj = property == GB_ZWJ && state->pictograph;
    state->pictograph = pictograph || (property == GB_EXTEND && state->pictograph);
    if (indic == INCB_CONSONANT || indic == INCB_NONE) state->conjunct = indic;
    else if (indic == INCB_LINKER && state->conjunct != INCB_NONE) state->conjunct = INCB_LINKER;
}

static bool grapheme_join(const grapheme_state_t *state, grapheme_break_t next,
                          indic_conjunct_t indic, bool pictograph)
{
    /* UAX #29 extended grapheme cluster rules GB3 through GB13. */
    const grapheme_break_t previous = state->previous;
    if (previous == GB_CR && next == GB_LF) return true;
    if (grapheme_control(previous) || grapheme_control(next)) return false;
    if (previous == GB_L && (next == GB_L || next == GB_V || next == GB_LV || next == GB_LVT)) return true;
    if ((previous == GB_LV || previous == GB_V) && (next == GB_V || next == GB_T)) return true;
    if ((previous == GB_LVT || previous == GB_T) && next == GB_T) return true;
    if (next == GB_EXTEND || next == GB_ZWJ || next == GB_SPACINGMARK || previous == GB_PREPEND) return true;
    if (indic == INCB_CONSONANT && state->conjunct == INCB_LINKER) return true;
    if (pictograph && state->pictograph_before_zwj) return true;
    return next == GB_REGIONAL_INDICATOR && state->odd_regional_indicators;
}

typedef struct {
    const char *prefix;
    const char *suffix;
    size_t split;
    size_t length;
} utf8_span_t;

static unsigned char span_byte(const utf8_span_t *span, size_t offset)
{
    return offset < span->split ? span->prefix[offset] : span->suffix[offset - span->split];
}

static size_t span_decode(const utf8_span_t *span, size_t offset, uint32_t *codepoint)
{
    const size_t remaining = span->length - offset;
    if (offset >= span->split)
        return solar_os_ui_utf8_decode_checked(span->suffix + (offset - span->split), remaining, codepoint);
    const size_t available = span->split - offset;
    if (available >= 4U || available >= remaining || (unsigned char)span->prefix[offset] < 0x80U)
        return solar_os_ui_utf8_decode_checked(span->prefix + offset,
            available < remaining ? available : remaining, codepoint);

    char bytes[4];
    const size_t count = remaining < sizeof(bytes) ? remaining : sizeof(bytes);
    for (size_t i = 0; i < count; i++) bytes[i] = (char)span_byte(span, offset + i);
    return solar_os_ui_utf8_decode_checked(bytes, count, codepoint);
}

static size_t grapheme_next(const utf8_span_t *span, size_t offset)
{
    const size_t length = span->length;
    if (offset >= length) return length;
    uint32_t codepoint;
    size_t bytes = span_decode(span, offset, &codepoint);
    if (!bytes) return offset + 1U;

    grapheme_state_t state = {0};
    grapheme_feed(&state, grapheme_break(codepoint), UTF8_PROPERTY(codepoint, indic_conjunct_ranges),
                  UTF8_PROPERTY(codepoint, extended_pictographic_ranges) != 0);
    offset += bytes;
    while (offset < length) {
        bytes = span_decode(span, offset, &codepoint);
        if (!bytes) break;
        const grapheme_break_t next = grapheme_break(codepoint);
        const indic_conjunct_t indic = UTF8_PROPERTY(codepoint, indic_conjunct_ranges);
        const bool pictograph = UTF8_PROPERTY(codepoint, extended_pictographic_ranges) != 0;
        if (!grapheme_join(&state, next, indic, pictograph)) break;
        grapheme_feed(&state, next, indic, pictograph);
        offset += bytes;
    }
    return offset;
}

/* Find a restart point that is a break for every possible preceding state. */
static bool grapheme_boundary_before(const utf8_span_t *span, size_t offset)
{
    const unsigned char prev_byte = span_byte(span, offset - 1U);
    const unsigned char next_byte = span_byte(span, offset);
    if (prev_byte == '\n' || (prev_byte == '\r' && next_byte != '\n')) return true;
    if (prev_byte >= 0x20U && prev_byte <= 0x7EU &&
        next_byte >= 0x20U && next_byte <= 0x7EU) return true;
    if ((next_byte & 0xC0U) == 0x80U) return false;

    size_t previous = offset - 1U;
    while (previous > 0 && offset - previous < 4U &&
           (span_byte(span, previous) & 0xC0U) == 0x80U) previous--;
    uint32_t previous_codepoint, next_codepoint;
    if (span_decode(span, previous, &previous_codepoint) != offset - previous ||
        span_decode(span, offset, &next_codepoint) == 0) return false;

    const grapheme_break_t previous_property = grapheme_break(previous_codepoint);
    const grapheme_state_t may_join = {
        .previous = previous_property,
        .conjunct = INCB_LINKER,
        .pictograph_before_zwj = previous_property == GB_ZWJ,
        .odd_regional_indicators = true,
    };
    return !grapheme_join(&may_join, grapheme_break(next_codepoint),
        UTF8_PROPERTY(next_codepoint, indic_conjunct_ranges),
        UTF8_PROPERTY(next_codepoint, extended_pictographic_ranges) != 0);
}

static size_t grapheme_previous(const utf8_span_t *span, size_t offset)
{
    if (offset > span->length) offset = span->length;
    if (offset < 2U) return 0;

    size_t start = offset - 1U;
    while (start > 0 && !grapheme_boundary_before(span, start)) start--;
    size_t previous = start;
    while (start < offset) {
        previous = start;
        start = grapheme_next(span, start);
    }
    return previous;
}

size_t solar_os_utf8_grapheme_next(const char *text, size_t length, size_t offset)
{
    const utf8_span_t span = {.prefix = text, .split = length, .length = length};
    return grapheme_next(&span, offset);
}

size_t solar_os_utf8_grapheme_previous(const char *text, size_t offset)
{
    const utf8_span_t span = {.prefix = text, .split = offset, .length = offset};
    return grapheme_previous(&span, offset);
}

size_t solar_os_utf8_grapheme_next_split(const char *prefix, size_t prefix_length,
                                        const char *suffix, size_t suffix_length, size_t offset)
{
    const utf8_span_t span = {prefix, suffix, prefix_length, prefix_length + suffix_length};
    return grapheme_next(&span, offset);
}

size_t solar_os_utf8_grapheme_previous_split(const char *prefix, size_t prefix_length,
                                            const char *suffix, size_t suffix_length, size_t offset)
{
    const utf8_span_t span = {prefix, suffix, prefix_length, prefix_length + suffix_length};
    return grapheme_previous(&span, offset);
}

bool solar_os_utf8_glob_match(const char *pattern, const char *text)
{
    const size_t length = strlen(text);
    const char *star = NULL;
    size_t offset = 0, retry = 0;
    while (offset < length) {
        if (*pattern == '*') {
            star = ++pattern;
            retry = offset;
        } else if (*pattern == '?') {
            pattern++;
            offset = solar_os_utf8_grapheme_next(text, length, offset);
        } else if (*pattern == text[offset]) {
            pattern++;
            offset++;
        } else if (star && retry < length) {
            retry = solar_os_utf8_grapheme_next(text, length, retry);
            offset = retry;
            pattern = star;
        } else {
            return false;
        }
    }
    while (*pattern == '*') pattern++;
    return *pattern == '\0';
}
