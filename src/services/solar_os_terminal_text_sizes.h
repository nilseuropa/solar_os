#pragma once

#include "solar_os_terminal_types_v1.h"

/* Preserve the v1 enum values and keep its COUNT sentinel invalid. */
#define SOLAR_OS_TERMINAL_TEXT_SIZE_5 ((solar_os_terminal_text_size_t)8)
#define SOLAR_OS_TERMINAL_TEXT_SIZE_7 ((solar_os_terminal_text_size_t)9)

static inline bool solar_os_terminal_text_size_is_valid(uint32_t value)
{
    return value < SOLAR_OS_TERMINAL_TEXT_SIZE_COUNT ||
        value == SOLAR_OS_TERMINAL_TEXT_SIZE_5 || value == SOLAR_OS_TERMINAL_TEXT_SIZE_7;
}
