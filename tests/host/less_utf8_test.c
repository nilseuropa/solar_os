#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../../src/apps/solar_os_less.c"

static size_t active_row;
static bool inverse;
static char output[8][64];
static char highlighted[64];

esp_err_t solar_os_shell_io_set_cursor(solar_os_shell_io_t *io, size_t row, size_t col)
{
    (void)io;
    assert(row < sizeof(output) / sizeof(output[0]) && col == 0);
    active_row = row;
    return ESP_OK;
}

esp_err_t solar_os_shell_io_set_inverse(solar_os_shell_io_t *io, bool enabled)
{
    (void)io;
    inverse = enabled;
    return ESP_OK;
}

esp_err_t solar_os_shell_io_write_len(solar_os_shell_io_t *io, const char *text, size_t len)
{
    (void)io;
    assert(strlen(output[active_row]) + len < sizeof(output[0]));
    strncat(output[active_row], text, len);
    if (inverse) {
        assert(strlen(highlighted) + len < sizeof(highlighted));
        strncat(highlighted, text, len);
    }
    return ESP_OK;
}

esp_err_t solar_os_shell_io_put_char(solar_os_shell_io_t *io, char ch)
{
    return solar_os_shell_io_write_len(io, &ch, 1);
}

static void set_text(const char *text, size_t length)
{
    static less_cold_state_t app;
    less_app_state = &app;
    memset(&app, 0, sizeof(app));
    memset(output, 0, sizeof(output));
    memset(highlighted, 0, sizeof(highlighted));
    inverse = false;
    less_state.buffer = text;
    less_state.len = length;
}

int main(void)
{
    solar_os_shell_io_t ansi = {
        .kind = SOLAR_OS_SHELL_IO_KIND_PORT,
        .terminal_profile = SOLAR_OS_SHELL_TERMINAL_PROFILE_ANSI,
    };
    const char wrapped[] = "abc中e\xcc\x81\tX\r\n\r\nŁ€";
    set_text(wrapped, sizeof(wrapped) - 1U);
    less_state.search.match_valid = true;
    less_state.search.match.offset = 7; /* A match starting at a combining mark. */
    less_state.search.match.length = 2;
    const size_t second = less_render_text_row(&ansi, 0, 0, 4);
    assert(second == 3 && strcmp(output[0], "abc") == 0);
    const size_t third = less_render_text_row(&ansi, 1, second, 4);
    assert(strcmp(output[1], "中e\xcc\x81") == 0 && wrapped[third] == 'X');
    assert(strcmp(highlighted, "e\xcc\x81") == 0);
    assert(less_previous_visual_start(&ansi, third, 4) == second);
    assert(less_visual_start_for_offset(&ansi, 7, 4) == second);

    const size_t blank = less_render_text_row(&ansi, 2, third, 4);
    const size_t last = less_render_text_row(&ansi, 3, blank, 4);
    assert(strcmp(output[2], "X") == 0 && output[3][0] == '\0');
    assert(less_render_text_row(&ansi, 4, last, 4) == less_state.len);
    assert(strcmp(output[4], "Ł€") == 0);
    assert(less_previous_visual_start(&ansi, last, 4) == blank);

    const char invalid[] = "é\x80\0\x1b\xc2\x85Z";
    set_text(invalid, sizeof(invalid) - 1U);
    assert(less_render_text_row(&ansi, 0, 0, 20) == less_state.len);
    assert(strcmp(output[0], "é....Z") == 0);

    const char narrow[] = "中é";
    set_text(narrow, sizeof(narrow) - 1U);
    assert(less_render_text_row(&ansi, 0, 0, 1) == 3);
    assert(strcmp(output[0], ".") == 0);
    assert(less_render_text_row(&ansi, 1, 3, 1) == less_state.len);
    assert(strcmp(output[1], "é") == 0);

    solar_os_shell_io_t display = {.kind = SOLAR_OS_SHELL_IO_KIND_TERMINAL};
    const char combining[] = "e\xcc\x81\té";
    set_text(combining, sizeof(combining) - 1U);
    assert(less_render_text_row(&display, 0, 0, 5) == less_state.len);
    assert(strcmp(output[0], "e\xcc\x81   é") == 0);

    puts("less UTF-8 rendering, wrapping, scrolling and highlighting passed");
    return 0;
}
