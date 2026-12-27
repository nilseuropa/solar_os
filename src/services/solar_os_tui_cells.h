#pragma once

#include "solar_os_tui.h"

struct solar_os_tui_mark {
    size_t cell;
    uint32_t codepoint;
};

static inline bool solar_os_tui_io_uses_unicode_cells(const solar_os_shell_io_t *io)
{
    return io && io->kind == SOLAR_OS_SHELL_IO_KIND_PORT && !io->ascii_only &&
        (io->terminal_profile == SOLAR_OS_SHELL_TERMINAL_PROFILE_ANSI ||
         io->terminal_profile == SOLAR_OS_SHELL_TERMINAL_PROFILE_VT100);
}

static inline bool solar_os_tui_uses_unicode_cells(const solar_os_tui_t *tui)
{
    return tui && solar_os_tui_io_uses_unicode_cells(tui->io);
}

unsigned solar_os_tui_unicode_cell_width(uint32_t codepoint);
