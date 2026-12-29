#pragma once

#include <stdbool.h>
#include <stdint.h>

/* The built-in terminal omits these marks from its fixed-cell display. */
static inline bool solar_os_terminal_ignores_combining_codepoint(uint32_t codepoint)
{
    return (codepoint >= 0x0300 && codepoint <= 0x036f) ||
        (codepoint >= 0x1ab0 && codepoint <= 0x1aff) ||
        (codepoint >= 0x1dc0 && codepoint <= 0x1dff) ||
        (codepoint >= 0x20d0 && codepoint <= 0x20ff) ||
        (codepoint >= 0xfe20 && codepoint <= 0xfe2f);
}
