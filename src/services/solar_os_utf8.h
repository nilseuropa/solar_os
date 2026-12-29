#pragma once

#include <stdbool.h>
#include <stddef.h>

/* Cursor offsets are bytes. Invalid bytes form individual editing units. */
size_t solar_os_utf8_grapheme_next(const char *text, size_t length, size_t offset);
size_t solar_os_utf8_grapheme_previous(const char *text, size_t offset);

/* The document buffer can split a scalar or a grapheme across two spans. */
size_t solar_os_utf8_grapheme_next_split(const char *prefix, size_t prefix_length,
                                        const char *suffix, size_t suffix_length, size_t offset);
size_t solar_os_utf8_grapheme_previous_split(const char *prefix, size_t prefix_length,
                                            const char *suffix, size_t suffix_length, size_t offset);

/* Anchored, case-sensitive filename glob. A question mark spans one grapheme. */
bool solar_os_utf8_glob_match(const char *pattern, const char *text);
