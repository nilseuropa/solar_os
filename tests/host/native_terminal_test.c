#include "terminal_fixture.h"

int main(void)
{
    const solar_os_native_terminal_api_v1_t *api=solar_os_native_terminal_get_service("terminal",1,8);
    assert(api && api->struct_size==sizeof(*api));
    assert(!solar_os_native_terminal_get_service("terminal",2,8));
    assert(!solar_os_native_terminal_get_service("terminal",1,sizeof(*api)+1));
    assert(!solar_os_native_terminal_get_service("missing",1,8));
    assert(api->write_utf8==solar_os_terminal_write_utf8 && api->draw==solar_os_terminal_draw);
    solar_os_terminal_geometry_t grid;
    assert(api->columns_for_width(240,4,6,160)==38);
    assert(api->geometry_for_height(64,16,0,8,7,64,&grid));
    assert(grid.rows==6 && grid.baseline_offset==23);
    uint8_t buffer[52*52*8]; u8g2_t u={0};
    u8g2_SetupDisplay(&u,display,u8x8_dummy_cb,u8x8_dummy_cb,u8x8_dummy_cb);
    u8g2_SetupBuffer(&u,buffer,52,u8g2_ll_hvline_vertical_top_lsb,U8G2_R0);
    solar_os_display_geometry_t geometry;solar_os_display_geometry_init(&geometry,412,412,false);
    u8g2_SetUserPtr(&u,&geometry);
    solar_os_terminal_t *terminal=calloc(1,sizeof(*terminal));assert(terminal);
    solar_os_terminal_init(terminal,&u);
    assert(api->cols(terminal)>20 && api->rows(terminal)>10);
    const unsigned before=allocations;
    api->clear(terminal);api->set_status_bar_visible_transient(terminal,false);
    api->set_cursor_visible(terminal,false);
    api->write_utf8(terminal,"A\xc3\xa9");
    assert(terminal->lines[0][0]=='A' && terminal->lines[0][1]==0xe9);
    api->printf(terminal," %d %.1f %s",42,1.5,"ABI");
    assert(terminal->lines[0][3]=='4' && terminal->lines[0][4]=='2');
    api->set_cursor(terminal,1,2);api->printf_bold(terminal,"%s %d","B",7);
    assert(terminal->lines[1][2]=='B' && (terminal->bold[1][0]&(1U<<2)));
    assert(!api->bold(terminal));
    api->set_inverse(terminal,true);api->put_codepoint(terminal,'Z');
    assert(api->inverse(terminal));api->set_inverse(terminal,false);
    api->draw(terminal);assert(frames && !api->needs_draw(terminal));
    assert(memcmp(buffer,(uint8_t[sizeof(buffer)]){0},sizeof(buffer)));
    assert(allocations==before); /* Formatting/rendering adds no ABI allocations. */
    api->clear_line_from(terminal,0,0);assert(!terminal->lines[0][0]);
    for(unsigned i=0;i<api->rows(terminal)+3;++i) api->writeln(terminal,"scroll");
    api->page_up(terminal);assert(api->is_scrolled_back(terminal));
    api->scroll_to_live(terminal);assert(!api->is_scrolled_back(terminal));
    solar_os_terminal_profile_t profile;api->get_profile(terminal,&profile);
    profile.orientation_degrees=45;
    assert(!api->profile_valid(&profile));
    assert(api->apply_profile_transient(terminal,&profile)==SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT);
    profile.orientation_degrees=90;
    assert(api->profile_valid(&profile));
    assert(!api->apply_profile_transient(terminal,&profile) && api->orientation(terminal)==90 && !commits);
    assert(!api->set_font(terminal,SOLAR_OS_TERMINAL_FONT_MONO) && commits==1);
    assert(api->set_text_size(terminal,SOLAR_OS_TERMINAL_TEXT_SIZE_COUNT)==SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT);
    solar_os_terminal_cursor_shape_t shape;bool blink=true;
    api->cursor_preference_for_panel(false,&shape,&blink);
    assert(shape==SOLAR_OS_TERMINAL_CURSOR_BLOCK && blink);
    api->cursor_preference_for_panel(true,&shape,&blink);
    assert(shape==SOLAR_OS_TERMINAL_CURSOR_BLOCK && !blink);
    assert(!api->set_cursor_preference(SOLAR_OS_TERMINAL_CURSOR_UNDERSCORE,false));
    api->get_cursor_preference(&shape,&blink);assert(shape==SOLAR_OS_TERMINAL_CURSOR_UNDERSCORE && !blink);
    api->cursor_preference_for_panel(false,&shape,&blink);
    assert(shape==SOLAR_OS_TERMINAL_CURSOR_UNDERSCORE && !blink);

    solar_os_native_terminal_display_preferences_v1_t saved;
    assert(!api->load_display_preferences("lcd0",180,&saved));
    assert(saved.orientation_degrees==180 && saved.scale==1);
    assert(!api->save_preference("lcd0",SOLAR_OS_NATIVE_TERMINAL_PREFERENCE_ORIENTATION,270));
    assert(!api->save_preference("lcd0",SOLAR_OS_NATIVE_TERMINAL_PREFERENCE_SCALE,3));
    assert(!api->load_display_preferences("lcd0",180,&saved));
    assert(saved.orientation_degrees==270 && saved.scale==3);
    assert(!api->save_preference(NULL,SOLAR_OS_NATIVE_TERMINAL_PREFERENCE_ORIENTATION,180));
    assert(!api->save_preference(NULL,SOLAR_OS_NATIVE_TERMINAL_PREFERENCE_TEXT_SIZE,SOLAR_OS_TERMINAL_TEXT_SIZE_10));
    assert(!api->save_preference(NULL,SOLAR_OS_NATIVE_TERMINAL_PREFERENCE_PALETTE,1));
    assert(!api->save_preference(NULL,SOLAR_OS_NATIVE_TERMINAL_PREFERENCE_STATUS_BAR,0));
    api->load_saved_profile(&profile);
    assert(profile.orientation_degrees==180 && profile.text_size==SOLAR_OS_TERMINAL_TEXT_SIZE_10);
    assert(profile.palette_inverted && !profile.status_bar_visible && api->orientation(terminal)==90);
    const unsigned saved_count=commits;
    assert(api->load_display_preferences("lcd0",5,&saved)==SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT);
    assert(api->save_preference("lcd0",SOLAR_OS_NATIVE_TERMINAL_PREFERENCE_SCALE,257)==SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT);
    assert(api->save_preference("lcd0",SOLAR_OS_NATIVE_TERMINAL_PREFERENCE_FONT,0)==SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT);
    assert(api->save_preference(NULL,SOLAR_OS_NATIVE_TERMINAL_PREFERENCE_PALETTE,2)==SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT);
    assert(commits==saved_count);

    /* Exercise the tiny bitmap faces and their persisted selections at 120x32. */
    solar_os_display_geometry_init(&geometry,120,32,false);
    assert(!api->set_orientation_transient(terminal,0));
    const struct { const char *alias, *name; size_t cols, rows; unsigned width; } tiny_fonts[] = {
        {"5x3", "5", 28, 6, 3},
        {"7x5", "7", 22, 4, 5},
    };
    for (size_t i = 0; i < sizeof(tiny_fonts) / sizeof(tiny_fonts[0]); ++i) {
        solar_os_terminal_text_size_t size, alias;
        assert(api->parse_text_size(tiny_fonts[i].name,&size));
        assert(api->parse_text_size(tiny_fonts[i].alias,&alias) && alias==size);
        assert(!strcmp(api->text_size_name(size),tiny_fonts[i].name));
        assert(!api->set_text_size(terminal,size));
        assert(api->cols(terminal)==tiny_fonts[i].cols && api->rows(terminal)==tiny_fonts[i].rows);
        assert(u8g2_GetMaxCharWidth(&u)==tiny_fonts[i].width);
        for (uint16_t ch = 32; ch <= 126; ++ch) assert(u8g2_IsGlyph(&u,ch));
        api->load_saved_profile(&profile);
        assert(profile.text_size==size && api->profile_valid(&profile));
    }

    fail_commit=true;
    assert(api->set_cursor_preference(SOLAR_OS_TERMINAL_CURSOR_BLOCK,true)==SOLAR_OS_NATIVE_ERROR_FAILED);
    api->get_cursor_preference(&shape,&blink);assert(shape==SOLAR_OS_TERMINAL_CURSOR_UNDERSCORE && !blink);
    solar_os_terminal_deinit(terminal);free(terminal);
    return 0;
}
