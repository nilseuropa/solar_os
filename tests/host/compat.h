#pragma once

/* Apple's string.h fortifies strlcpy and memcpy into checked builtins,
 * which breaks the tests' local shims and declarations; the tests do not
 * rely on fortify. Defining this before any system header keeps the
 * macros out. macOS ships strlcpy in libc, so the tests that carry their
 * own Linux shims compile without them there via __APPLE__ guards; the
 * system declaration and libc definition serve both. */
#if defined(__APPLE__) && !defined(_FORTIFY_SOURCE)
#define _FORTIFY_SOURCE 0
#endif

#include <stddef.h>

size_t strlcpy(char *dst, const char *src, size_t size);
