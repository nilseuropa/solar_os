#include "tui_fixture.h"

static void reset_wire(void)
{
    wire_length = 0;
    wire[0] = '\0';
}

static void test_ansi_input_cells(void)
{
    const solar_os_port_handle_t port = {.index = 0, .token = 1};
    solar_os_shell_io_t io;
    solar_os_shell_io_init_port(&io, &port, 12, 8);
    solar_os_shell_io_set_terminal_profile(&io, SOLAR_OS_SHELL_TERMINAL_PROFILE_ANSI);
    solar_os_context_t ctx = {.shell_io = &io};
    solar_os_tui_t tui;
    fail_at = UINT_MAX;
    reset_wire();
    assert(solar_os_tui_screen_begin_minimum(&tui, &ctx, 12, 8) == ESP_OK);

    solar_os_tui_input_state_t state = {.cursor = strlen("中")};
    assert(!solar_os_tui_draw_input(&tui, 1, 0, 12, "Name: ", "中A", &state, 0));
    solar_os_tui_refresh(&tui);
    assert(strstr(wire, "Name: 中A") && io.cursor_row == 1 && io.cursor_col == 8);

    reset_wire();
    const char accent[] = "e\xcc\x81\xcc\xa3";
    state.cursor = strlen(accent);
    assert(!solar_os_tui_draw_input(&tui, 1, 0, 12, "Name: ", accent, &state, 0));
    solar_os_tui_refresh(&tui);
    assert(strstr(wire, accent) && io.cursor_col == 7);

    reset_wire();
    state.cursor = 1;
    assert(!solar_os_tui_draw_input(&tui, 1, 0, 12, "Name: ", "e", &state, 0));
    solar_os_tui_refresh(&tui);
    assert(strstr(wire, "\x1b[2;7He") && !strstr(wire, accent) && io.cursor_col == 7);

    reset_wire();
    state.cursor = strlen("A中B");
    assert(!solar_os_tui_draw_input(&tui, 2, 0, 4, "", "A中B", &state, 0));
    solar_os_tui_refresh(&tui);
    assert(state.view == 1 && strstr(wire, "中B") && io.cursor_col == 3);

    reset_wire();
    state.cursor = 1;
    assert(!solar_os_tui_putch(&tui, 3, 3, 'Z', 0));
    assert(!solar_os_tui_draw_input(&tui, 3, 0, 3, "", "A中中", &state, 0));
    solar_os_tui_refresh(&tui);
    assert(!state.view && strstr(wire, "A中Z") && io.cursor_col == 1);

    reset_wire();
    state.cursor = strlen(accent);
    assert(!solar_os_tui_draw_input_ex(&tui, 4, 0, 12, "", accent, &state, 0, true));
    solar_os_tui_refresh(&tui);
    assert(strstr(wire, "***") && !strstr(wire, accent) && io.cursor_col == 3);

    reset_wire();
    solar_os_shell_io_set_charset(&io, SOLAR_OS_SHELL_CHARSET_ASCII);
    state.cursor = strlen("中");
    assert(!solar_os_tui_draw_input(&tui, 5, 0, 12, "", "中", &state, 0));
    solar_os_tui_refresh(&tui);
    assert(io.cursor_col == 1 && !strstr(wire, "中"));

    reset_wire();
    solar_os_shell_io_set_charset(&io, SOLAR_OS_SHELL_CHARSET_UTF8);
    assert(!solar_os_tui_enable_diff(&tui, false));
    state.cursor = strlen(accent);
    assert(!solar_os_tui_draw_input(&tui, 5, 0, 12, "", accent, &state, 0));
    const char *marks = strstr(wire, accent + 1);
    assert(marks && io.cursor_col == 1);
    /* Direct output can reset attributes between the base and its marks. */
    while (marks > wire && marks[-1] != 'e' && marks[-1] != 'H') marks--;
    assert(marks > wire && marks[-1] == 'e');
    solar_os_tui_end(&tui);
    assert(!live_allocations);
}

static void test_ansi_wide_viewport(void)
{
    const solar_os_port_handle_t port = {.index = 0, .token = 1};
    solar_os_shell_io_t io;
    solar_os_shell_io_init_port(&io, &port, 6, 4);
    solar_os_shell_io_set_terminal_profile(&io, SOLAR_OS_SHELL_TERMINAL_PROFILE_ANSI);
    solar_os_context_t ctx = {.shell_io = &io};
    solar_os_tui_t tui;
    reset_wire();
    assert(!solar_os_tui_screen_begin_minimum(&tui, &ctx, 6, 4));
    tui.minimum_cols = 14;
    tui.view_navigation = true;
    solar_os_tui_refresh(&tui);
    reset_wire();
    assert(!solar_os_tui_putch(&tui, 0, 5, 0x4e2dU, 0));
    assert(!solar_os_tui_putch(&tui, 0, 7, 'T', 0));
    solar_os_tui_refresh(&tui);
    assert(!strstr(wire, "中"));

    reset_wire();
    tui.view_col = 6;
    solar_os_tui_refresh(&tui);
    assert(strstr(wire, "\x1b[1;1H T") && !strstr(wire, "中"));

    reset_wire();
    tui.view_col = 5;
    solar_os_tui_refresh(&tui);
    assert(strstr(wire, "中T"));

    reset_wire();
    assert(!solar_os_tui_putch(&tui, 0, 6, 'X', 0));
    solar_os_tui_refresh(&tui);
    assert(strstr(wire, "\x1b[1;1H") && strstr(wire, " X") && !strstr(wire, "中"));
    solar_os_tui_end(&tui);
    assert(!live_allocations);
}

int main(void)
{
    const solar_os_port_handle_t port={.index=0,.token=1};
    solar_os_shell_io_t io;solar_os_shell_io_init_port(&io,&port,12,8);
    solar_os_context_t ctx={.shell_io=&io};solar_os_tui_t tui;
    solar_os_shell_io_set_terminal_profile(&io,SOLAR_OS_SHELL_TERMINAL_PROFILE_DUMB);
    io.bold=true;io.cursor_visible=false;
    assert(solar_os_tui_screen_begin(&tui,&ctx)==ESP_ERR_NOT_SUPPORTED);
    assert(io.bold && !io.cursor_visible && !live_allocations && !attaches);
    solar_os_shell_io_set_terminal_profile(&io,SOLAR_OS_SHELL_TERMINAL_PROFILE_ANSI);
    for(unsigned stage=0;stage<4;++stage) {
        fail_at=allocations+stage;
        assert(solar_os_tui_screen_begin(&tui,&ctx)==ESP_ERR_NO_MEM);
        assert(!live_allocations && !attached_tui && io.bold && !io.cursor_visible);
    }
    fail_at=UINT_MAX;
    assert(!solar_os_tui_screen_begin(&tui,&ctx) && attached_tui==&tui && live_allocations==4);
    const unsigned flushes_before = port_flush_calls;
    assert(!solar_os_tui_addstr(&tui,0,0,"test",SOLAR_OS_TUI_ATTR_BOLD));
    assert(!solar_os_tui_box(&tui, 2, 1, 3, 4, SOLAR_OS_TUI_ATTR_NORMAL));
    assert(port_flush_calls == flushes_before);
    solar_os_tui_refresh(&tui);
    assert(port_flush_calls == flushes_before + 1);
    assert(port_write_calls > 0);
    assert(port_flush_write_calls == port_write_calls);
    assert(port_flush_wire_length == wire_length);
    solar_os_tui_refresh(&tui);
    assert(port_flush_calls == flushes_before + 2);
    assert(strstr(wire,"test"));
    assert(strstr(wire, "\xe2\x94\x8c\xe2\x94\x80\xe2\x94\x80\xe2\x94\x90"));
    solar_os_tui_end(&tui);assert(!attached_tui && !live_allocations && io.bold && !io.cursor_visible);

    uint8_t buffer[52*52*8];u8g2_t u={0};
    u8g2_SetupDisplay(&u,display,u8x8_dummy_cb,u8x8_dummy_cb,u8x8_dummy_cb);
    u8g2_SetupBuffer(&u,buffer,52,u8g2_ll_hvline_vertical_top_lsb,U8G2_R0);
    solar_os_display_geometry_t geometry;solar_os_display_geometry_init(&geometry,412,412,false);u8g2_SetUserPtr(&u,&geometry);
    const solar_os_display_rect_t compact={0,0,412,180};
    assert(solar_os_display_geometry_set_canvas(&geometry,&compact));
    solar_os_terminal_t *terminal=calloc(1,sizeof(*terminal));assert(terminal);solar_os_terminal_init(terminal,&u);
    solar_os_shell_io_init_terminal(&io,terminal);ctx.terminal=terminal;
    const unsigned baseline=live_allocations;
    for(unsigned stage=0;stage<4;++stage) {
        fail_at=allocations+stage;
        assert(solar_os_tui_screen_begin(&tui,&ctx)==ESP_ERR_NO_MEM);
        assert(live_allocations==baseline && solar_os_terminal_status_bar_visible(terminal) && !attached_tui);
    }
    fail_at=UINT_MAX;frames=0;solar_os_terminal_clear(terminal);
    const unsigned before=allocations,live_before=live_allocations;
    /* Local frames stay private until refresh, just like remote frames. */
    assert(!solar_os_tui_screen_begin(&tui,&ctx));
    assert(allocations==before+4 && live_allocations==live_before+4);
    assert(!solar_os_terminal_status_bar_visible(terminal));
    assert(!solar_os_tui_has_viewport(&tui));
    fail_at=allocations;
    assert(!solar_os_tui_addstr(&tui,0,0,"Local",SOLAR_OS_TUI_ATTR_NORMAL));
    assert(!solar_os_tui_box(&tui, 1, 1, 3, 8, SOLAR_OS_TUI_ATTR_NORMAL));
    assert(!solar_os_tui_addstr(&tui, 2, 2, "\xc3\xa5.txt", SOLAR_OS_TUI_ATTR_NORMAL));
    const size_t last_row=solar_os_tui_rows(&tui)-1,last_col=solar_os_tui_cols(&tui)-1;
    assert(!solar_os_tui_putch(&tui,last_row,last_col,'Z',SOLAR_OS_TUI_ATTR_INVERSE));
    assert(!terminal->lines[0][0] && !frames);
    solar_os_tui_refresh(&tui);
    assert(terminal->lines[0][0]=='L' && frames && allocations==before+4 && live_allocations==live_before+4);
    assert(terminal->lines[last_row][last_col]=='Z');
    assert(terminal->lines[1][1] == 0x250c && terminal->lines[1][8] == 0x2510);
    assert(terminal->lines[3][1] == 0x2514 && terminal->lines[3][8] == 0x2518);
    assert(terminal->lines[1][2] == 0x2500 && terminal->lines[2][1] == 0x2502);
    assert(terminal->lines[2][2] == 0x00e5 && terminal->lines[2][3] == '.');

    solar_os_tui_rect_t popup;
    assert(!solar_os_tui_text_popup(&tui, NULL, "Copy", "Overwrite?", &popup));
    solar_os_tui_refresh(&tui);
    assert(terminal->lines[popup.row][popup.col] == 0x250c);
    assert(terminal->lines[popup.row][popup.col + 1] == 0x2500);
    assert(terminal->lines[popup.row + 1][popup.col] == 0x2502);

    /* A divider drawn by a previous view is cleared with its cells. */
    assert(!solar_os_tui_vrule(&tui, 0, last_col, last_row + 1, 1, SOLAR_OS_TUI_ATTR_NORMAL));
    solar_os_tui_refresh(&tui);
    assert(terminal->vrule_count == 1);
    solar_os_tui_clear(&tui);
    solar_os_tui_refresh(&tui);
    assert(terminal->vrule_count == 0);

    solar_os_tui_end(&tui);assert(live_allocations==live_before && !attached_tui);
    solar_os_terminal_deinit(terminal);free(terminal);assert(!live_allocations);
    assert(attaches==2 && detaches==2);
    test_ansi_input_cells();
    test_ansi_wide_viewport();
    return 0;
}
