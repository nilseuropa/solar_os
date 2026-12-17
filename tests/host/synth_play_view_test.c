#include <assert.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include "solar_os_audio.h"
#include "solar_os_gfx.h"
#include "solar_os_synth_voice.h"
#define SYNTH_APP_PRESENT_REGIONS 3U
typedef void *TaskHandle_t;
#include "synth_types.inc"
#define SYNTH_APP_TWO_PI 6.28318530717958647692f
#define SYNTH_APP_FACTORY_PRESET_COUNT 8U
#define SYNTH_APP_USER_PRESET_COUNT 8U
#define SYNTH_APP_TOUCH_TARGETS_MAX 24U
#define SYNTH_APP_HEADER_HEIGHT 34
#define SYNTH_APP_TAB_SIDE_INSET 6
#define SYNTH_APP_STATUS_POLL_MS 250U
#define SYNTH_APP_COMPACT_VISUAL_QUIET_MS 250U
#define SYNTH_APP_ARP_BEATS_PER_BAR 4U
#define SYNTH_APP_ARP_BOXES_PER_BEAT 4U
#define SYNTH_APP_ARP_BOX_COUNT (SYNTH_APP_ARP_BEATS_PER_BAR * SYNTH_APP_ARP_BOXES_PER_BEAT)
#define SYNTH_APP_ARP_BOX_HEIGHT 10
static struct {
    synth_touch_target_t pointer_target, touch_targets[24];
    size_t touch_target_count;
    bool keyboard_visible, hold_mode;
    uint8_t volume, velocity, wave_brush;
    int octave;
    synth_tab_t tab;
    synth_control_t selected;
    synth_filter_control_t filter_selected;
    synth_oscillator2_control_t oscillator2_selected;
    synth_mode_control_t mode_selected;
    synth_touch_kind_t wave_selected;
    synth_harmony_t harmony;
    synth_arp_pattern_t arp_pattern;
    synth_arp_division_t arp_division;
    uint8_t arp_gate_percent;
    struct {
        uint8_t bar_position;
        bool running;
    } arp_step;
    uint16_t tempo_bpm;
    solar_os_synth_voice_config_t config;
    solar_os_synth_voice_performance_t performance;
    synth_wave_baseline_t baseline;
    int16_t wavetable[256];
    size_t wave_steps, wave_cursor, preset_selected;
    synth_preset_slot_state_t preset_slots[8];
    char preset_message[40];
    esp_err_t last_error;
    synth_view_t view;
    synth_presenter_t presenter;
    bool redraw_pending, full_redraw_pending;
    bool compact_parameter_valid, visual_dirty;
    uint32_t last_status_poll_ms, last_performance_ms;
} synth_app;
static const uint16_t synth_envelope_values[] = {0, 5, 80, 120, 10000};
static const uint16_t synth_filter_cutoff_values[] = {40, 1000, 18000};
static const char *const synth_factory_preset_names[8] = {
    "INIT SQUARE", "INIT TRIANGLE", "INIT SAW", "SOFT SINE",
    "ANALOG BASS", "POLY BRASS", "SYNTH STRINGS", "DIGI E.PIANO"};
struct solar_os_gfx {
    int width, height, bottom;
    int right;
    solar_os_gfx_font_t font;
    solar_os_gfx_color_t color;
    bool in_bottom;
    bool header_tabs, header_keys;
    bool header_status;
    unsigned preset_labels;
    solar_os_gfx_font_t preset_font, tab_font;
    int last_circle_x, last_circle_y, last_circle_radius;
    unsigned circles, selected_knobs, waveform_draws;
    unsigned full_clears, full_presents, partial_presents;
    int arp_y, filled_step_x;
    int first_outlined_step_x, last_outlined_step_right;
    unsigned outlined_steps, filled_steps;
    solar_os_display_rect_t damage[3];
    size_t damage_count;
};
size_t solar_os_gfx_width(const solar_os_gfx_t *g) { return g->width; }
size_t solar_os_gfx_height(const solar_os_gfx_t *g) { return g->height; }
static void record(solar_os_gfx_t *g, int x, int y, int w, int h) {
    if (!(x >= 0 && y >= 0 && w > 0 && h > 0 && x+w <= g->width && y+h <= g->height)) {
        fprintf(stderr,"tab=%d keys=%d %dx%d primitive=(%d,%d,%d,%d)\n",
            synth_app.tab,synth_app.keyboard_visible,g->width,g->height,x,y,w,h);
        assert(0);
    }
    if (!g->in_bottom && y + h - 1 > g->bottom) g->bottom = y + h - 1;
    if (x + w > g->right) g->right = x + w;
}
void solar_os_gfx_set_color(solar_os_gfx_t *g, solar_os_gfx_color_t color) { g->color = color; }
void solar_os_gfx_set_font(solar_os_gfx_t *g, solar_os_gfx_font_t font) { g->font = font; }
size_t solar_os_gfx_text_width(solar_os_gfx_t *g, const char *text) {
    unsigned width = g->font == SOLAR_OS_GFX_FONT_MONO_14 || g->font == SOLAR_OS_GFX_FONT_MONO_16 ||
        g->font == SOLAR_OS_GFX_FONT_BOLD_16 ? 8 : 6;
    return strlen(text) * width;
}
void solar_os_gfx_text(solar_os_gfx_t *g, int x, int y, const char *text) {
    assert(!strstr(text,"X keys") && !strstr(text,"Arrows") && !strstr(text,"PgUp"));
    if (!*text) return;
    if (!g->in_bottom && y < SYNTH_APP_HEADER_HEIGHT) {
        g->header_tabs |= strcmp(text, "Tabs") == 0;
        g->header_keys |= strcmp(text, "Keys") == 0;
        g->header_status |= text[0] == 'o' && strstr(text, " v") != NULL;
    }
    if (g->in_bottom && strcmp(text, "1 Play") == 0)
        g->tab_font = g->font;
    if (!g->in_bottom && synth_app.tab == SYNTH_TAB_PRESET) {
        bool preset_label = text[0] >= '1' && text[0] <= '8' && strncmp(text + 1, "  ", 2) == 0;
        for (size_t i = 0; i < SYNTH_APP_FACTORY_PRESET_COUNT; i++)
            preset_label |= strcmp(text, synth_factory_preset_names[i]) == 0;
        if (preset_label) {
            if (g->preset_labels != 0)
                assert(g->preset_font == g->font);
            g->preset_font = g->font;
            g->preset_labels++;
        }
    }
    record(g,x,y-10,(int)solar_os_gfx_text_width(g,text),13);
}
void solar_os_gfx_rect(solar_os_gfx_t *g, int x, int y, int w, int h) {
    record(g, x, y, w, h);
    if (y == g->arp_y && h == SYNTH_APP_ARP_BOX_HEIGHT) {
        if (g->outlined_steps == 0)
            g->first_outlined_step_x = x;
        g->last_outlined_step_right = x + w;
        g->outlined_steps++;
    }
}
void solar_os_gfx_fill_rect(solar_os_gfx_t *g, int x, int y, int w, int h) {
    record(g, x, y, w, h);
    if (g->color == SOLAR_OS_GFX_COLOR_BLACK && y == g->arp_y && h == SYNTH_APP_ARP_BOX_HEIGHT) {
        g->filled_steps++;
        g->filled_step_x = x;
    }
}
void solar_os_gfx_pixel(solar_os_gfx_t *g, int x, int y) { record(g,x,y,1,1); }
void solar_os_gfx_line(solar_os_gfx_t *g, int x, int y, int x1, int y1) {
    record(g,x,y,1,1); record(g,x1,y1,1,1);
}
void solar_os_gfx_circle(solar_os_gfx_t *g, int x, int y, int r) {
    record(g,x-r,y-r,2*r+1,2*r+1);
    g->circles++;
    if(x==g->last_circle_x && y==g->last_circle_y && r==g->last_circle_radius+3)g->selected_knobs++;
    g->last_circle_x=x;g->last_circle_y=y;g->last_circle_radius=r;
}
void solar_os_gfx_clear(solar_os_gfx_t *g, solar_os_gfx_color_t color) {
    assert(color == SOLAR_OS_GFX_COLOR_WHITE);
    g->full_clears++;
}
void solar_os_gfx_present(solar_os_gfx_t *g) { g->full_presents++; }
bool solar_os_gfx_needs_present(const solar_os_gfx_t *g) { (void)g; return false; }
void solar_os_gfx_present_regions(solar_os_gfx_t *g,
    const solar_os_display_rect_t *areas, size_t count) {
    assert(count <= sizeof(g->damage) / sizeof(g->damage[0]));
    memcpy(g->damage, areas, count * sizeof(*areas));
    g->damage_count = count;
    g->partial_presents++;
}
static bool delay_presentation;
static void finish_presentation(void) {
    synth_presenter_t *presenter = &synth_app.presenter;
    assert(atomic_load(&presenter->busy));
    if (presenter->region_count == 0)
        solar_os_gfx_present(presenter->gfx);
    else
        solar_os_gfx_present_regions(presenter->gfx, presenter->regions, presenter->region_count);
    atomic_store(&presenter->busy, false);
}
static void xTaskNotifyGive(TaskHandle_t task) {
    (void)task;
    if (!delay_presentation)
        finish_presentation();
}
static solar_os_synth_voice_status_t voice_status;
static uint16_t held_notes;
static uint8_t audio_volume = 50;
void solar_os_synth_voice_get_status(solar_os_synth_voice_status_t *status) { *status = voice_status; }
void solar_os_audio_get_status(solar_os_audio_status_t *status) { status->volume = audio_volume; }
static uint16_t synth_held_notes(void) { return held_notes; }
static void synth_draw_compact(solar_os_gfx_t *g, int width, int height,
    const solar_os_synth_voice_status_t *status);
const char *esp_err_to_name(esp_err_t err) { (void)err; return "ESP_FAIL"; }
static const char *synth_baseline_name(synth_wave_baseline_t b) { (void)b; return "SQUARE"; }
static const char *synth_wave_short_name(solar_os_synth_waveform_t w) { (void)w; return "SQR"; }
static void synth_draw_wave_icon(solar_os_gfx_t *g, int x, int y, int w, int h,
    solar_os_synth_waveform_t wave, const solar_os_synth_voice_status_t *status) {
    (void)wave; (void)status;
    g->waveform_draws++;
    record(g,x,y,w+1,h+1);
}
static void synth_format_wave_status(const solar_os_synth_voice_status_t *status, char *text, size_t size) {
    (void)status; snprintf(text,size,"SQR abcd");
}
#include "synth_play_view.inc"
static void synth_draw_compact(solar_os_gfx_t *g, int width, int height,
    const solar_os_synth_voice_status_t *status) {
    if (synth_app.tab == SYNTH_TAB_MODE) {
        synth_draw_compact_meter(g, width, height, "PERF", 5, SYNTH_MODE_CONTROL_COUNT,
                                 "Arp", "Up", 0, status);
        return;
    }
    assert(synth_app.tab == SYNTH_TAB_SCOPE);
    synth_draw_scope(g, width, height, status, true);
}

static void test_incremental_redraw(void) {
    solar_os_gfx_t gfx = {.width = 480, .height = 320};
    synth_app.tab = SYNTH_TAB_PLAY;
    synth_app.keyboard_visible = true;
    synth_render(&gfx, true, false, 0);
    assert(gfx.full_clears == 1 && gfx.full_presents == 1);
    const size_t play_targets = synth_app.touch_target_count;

    held_notes = 1U << 2;
    gfx.right = 0;
    synth_render_tick(&gfx, false, true, 5);
    assert(gfx.partial_presents == 1 && gfx.damage_count == 1);
    assert(gfx.damage[0].y == 320 - synth_bottom_height(320) - 6);
    assert(gfx.right > 6 && gfx.right < gfx.width / 2);
    assert(synth_app.touch_target_count == play_targets);

    voice_status.pcm_generation++;
    synth_render_tick(&gfx, false, false, 10);
    assert(gfx.partial_presents == 2 && gfx.damage_count == 1);
    assert(gfx.damage[0].width < gfx.width && gfx.damage[0].y == 35);
    synth_render_tick(&gfx, false, false, 15);
    assert(gfx.partial_presents == 2);

    audio_volume = 45;
    gfx.right = 0;
    synth_render_tick(&gfx, true, false, 20);
    assert(gfx.partial_presents == 3 && gfx.damage_count == 1);
    assert(gfx.right > 6 && gfx.right <= gfx.width / 4);
    assert(synth_app.touch_target_count == play_targets);

    const unsigned circles = gfx.circles;
    const unsigned waveform_draws = gfx.waveform_draws;
    synth_app.config.attack_ms = 80;
    synth_render_tick(&gfx, true, false, 25);
    assert(gfx.partial_presents == 4 && gfx.damage_count == 1);
    assert(gfx.circles == circles + 1 && gfx.waveform_draws == waveform_draws);

    synth_app.tab = SYNTH_TAB_SCOPE;
    synth_render_tick(&gfx, true, false, 30);
    assert(gfx.partial_presents == 5 && gfx.damage_count == 2);
    assert(synth_app.touch_target_count == 1);
    voice_status.pcm_generation++;
    synth_render_tick(&gfx, false, false, 35);
    assert(gfx.partial_presents == 6 && gfx.damage_count == 1);
    assert(gfx.damage[0].y == SYNTH_APP_HEADER_HEIGHT);
    assert(gfx.full_clears == 1 && gfx.full_presents == 1);

    gfx = (solar_os_gfx_t){.width = 128, .height = 64};
    synth_render(&gfx, true, false, 40);
    synth_app.last_performance_ms = 41;
    voice_status.pcm_generation++;
    synth_render_tick(&gfx, false, false, 45);
    assert(gfx.full_clears == 1 && gfx.partial_presents == 1);
    assert(gfx.damage_count == 1 && gfx.damage[0].y == 14);
}

static void test_arp_bar(void) {
    solar_os_gfx_t gfx = {.width = 480, .height = 320};
    gfx.arp_y = synth_mode_bar_y(gfx.height);
    solar_os_display_rect_t first_tab, last_tab;
    assert(synth_tab_button_rect(gfx.width, gfx.height, 0, &first_tab));
    assert(synth_tab_button_rect(gfx.width, gfx.height, SYNTH_TAB_COUNT, &last_tab));
    const int tab_right = last_tab.x + last_tab.width;
    synth_app.tab = SYNTH_TAB_MODE;
    synth_app.arp_pattern = SYNTH_ARP_OFF;
    synth_app.arp_division = SYNTH_DIVISION_EIGHTH;
    synth_render(&gfx, true, false, 300);
    assert(gfx.outlined_steps == 16 && gfx.filled_steps == 0);
    assert(gfx.first_outlined_step_x == first_tab.x && gfx.last_outlined_step_right == tab_right);

    synth_app.arp_pattern = SYNTH_ARP_UP;
    synth_app.arp_step.running = true;
    synth_render_tick(&gfx, false, false, 305);
    assert(gfx.full_presents == 1 && gfx.partial_presents == 1);
    assert(gfx.damage_count == 1 && gfx.damage[0].y == gfx.arp_y &&
           gfx.damage[0].height == SYNTH_APP_ARP_BOX_HEIGHT);
    assert(gfx.damage[0].x == first_tab.x && gfx.damage[0].x + gfx.damage[0].width == tab_right);
    const int first = gfx.filled_step_x;
    assert(gfx.filled_steps == 1 && first == gfx.damage[0].x);

    synth_app.arp_step.bar_position = 2;
    synth_render_tick(&gfx, false, false, 310);
    assert(gfx.partial_presents == 2 && gfx.filled_steps == 2 && gfx.filled_step_x > first);
    const int second = gfx.filled_step_x;
    synth_app.arp_step.bar_position = 4;
    synth_render_tick(&gfx, false, false, 315);
    assert(gfx.partial_presents == 3 && gfx.filled_steps == 3);
    assert(gfx.filled_step_x - second > second - first);

    synth_app.arp_step.running = false;
    synth_render_tick(&gfx, false, false, 320);
    assert(gfx.partial_presents == 4 && gfx.filled_steps == 3);
    assert(synth_app.view.arp_bar_position == -1);

    for (synth_arp_division_t division = 0; division < SYNTH_DIVISION_COUNT; division++) {
        synth_app.arp_division = division;
        gfx.outlined_steps = 0;
        (void)synth_draw_arp_bar(&gfx, gfx.width, gfx.arp_y, false);
        assert(gfx.outlined_steps == 16);
        assert(gfx.first_outlined_step_x == first_tab.x && gfx.last_outlined_step_right == tab_right);
        solar_os_gfx_t micro = {.width = 64, .height = 32};
        const solar_os_display_rect_t rect = synth_draw_arp_bar(&micro, 64, 25, true);
        assert(rect.x == 0 && rect.width == 64 && rect.y + rect.height <= 32);
    }

    solar_os_gfx_t compact = {.width = 128, .height = 64};
    synth_render(&compact, true, false, 325);
    synth_app.last_performance_ms = 326;
    synth_app.arp_step.running = true;
    synth_app.arp_step.bar_position = 0;
    voice_status.active_voices = 1;
    synth_render_tick(&compact, false, true, 330);
    assert(compact.full_presents == 1 && compact.partial_presents == 1);
    assert(compact.damage_count == 1 && compact.damage[0].y == 64 - 17);
    assert(compact.damage[0].height == 5 && synth_app.view.arp_bar_position == 0);
    assert(synth_app.visual_dirty);
}

static void test_preset_grids(void) {
    const int sizes[][2] = {{240, 200}, {480, 320}, {800, 480}};
    synth_app.tab = SYNTH_TAB_PRESET;
    synth_app.keyboard_visible = false;
    for (size_t size = 0; size < sizeof(sizes) / sizeof(sizes[0]); size++) {
        for (unsigned bank = 0; bank < 2; bank++) {
            solar_os_gfx_t gfx = {.width = sizes[size][0], .height = sizes[size][1]};
            synth_app.preset_selected = bank * SYNTH_APP_FACTORY_PRESET_COUNT;
            synth_draw_editor(&gfx, gfx.width, gfx.height, &voice_status);
            assert(synth_app.touch_target_count == 11 + 2 * bank);
            for (unsigned i = 0; i < 2; i++) {
                const synth_touch_target_t *selector = &synth_app.touch_targets[1 + i];
                assert(selector->kind == SYNTH_TOUCH_PRESET_BANK && selector->control == i);
            }
            for (unsigned i = 0; i < 8; i++) {
                const synth_touch_target_t *slot = &synth_app.touch_targets[3 + i];
                const solar_os_display_rect_t column = synth_app.touch_targets[1 + i % 2].rect;
                assert(slot->kind == SYNTH_TOUCH_PRESET && slot->control == bank * 8 + i);
                assert(slot->rect.x == column.x && slot->rect.width == column.width);
                if (i % 2)
                    assert(slot->rect.y == synth_app.touch_targets[2 + i].rect.y);
                if (i >= 2)
                    assert(slot->rect.y > synth_app.touch_targets[1 + i].rect.y);
            }
            if (bank != 0) {
                assert(synth_app.touch_targets[11].kind == SYNTH_TOUCH_PRESET_LOAD);
                assert(synth_app.touch_targets[12].kind == SYNTH_TOUCH_PRESET_SAVE);
                for (unsigned i = 0; i < 2; i++) {
                    const solar_os_display_rect_t action = synth_app.touch_targets[11 + i].rect;
                    const solar_os_display_rect_t column = synth_app.touch_targets[3 + i].rect;
                    assert(action.x == column.x && action.width == column.width);
                    assert(action.y > synth_app.touch_targets[9 + i].rect.y);
                }
            }
            gfx.in_bottom = true;
            synth_draw_bottom(&gfx, gfx.width, gfx.height, 0, UINT16_MAX);
            assert(gfx.preset_labels == 8 && gfx.preset_font == gfx.tab_font);
        }
    }
}

static void test_in_flight_presentation(void) {
    solar_os_gfx_t gfx = {.width = 480, .height = 320};
    synth_app.tab = SYNTH_TAB_MODE;
    synth_app.arp_step.running = true;
    synth_app.arp_step.bar_position = 0;
    synth_app.mode_selected = SYNTH_MODE_CONTROL_VOICES;
    delay_presentation = true;
    synth_render(&gfx, true, false, 600);
    assert(synth_present_busy() && gfx.full_clears == 1 && gfx.full_presents == 0);

    synth_app.arp_step.bar_position = 2;
    synth_app.mode_selected = SYNTH_MODE_CONTROL_GATE;
    synth_render_tick(&gfx, true, true, 605);
    synth_render(&gfx, true, false, 610);
    assert(synth_present_busy() && gfx.full_clears == 1 && gfx.full_presents == 0);
    assert(synth_app.view.arp_bar_position == 0 && synth_app.redraw_pending);

    finish_presentation();
    delay_presentation = false;
    synth_render_tick(&gfx, false, false, 615);
    assert(!synth_present_busy() && gfx.full_clears == 2 && gfx.full_presents == 2);
    assert(synth_app.view.arp_bar_position == 2 && !synth_app.redraw_pending);
}

int main(void) {
    const int sizes[][2] = {{240,200},{300,400},{480,320},{400,240},{320,240},{400,280},{400,300},{800,480}};
    synth_app.volume=50; synth_app.velocity=100; synth_app.octave=4;
    synth_app.wave_steps=16; synth_app.wave_cursor=8; synth_app.wave_brush=1;
    synth_app.config.attack_ms=synth_app.config.decay_ms=synth_app.config.release_ms=10000;
    synth_app.config.sustain_percent=100;
    synth_app.config.filter=(solar_os_synth_filter_config_t){18000,100,100,10000,10000,100,10000};
    synth_app.performance.glide_ms = 2500;
    synth_app.performance.mono = true;
    synth_app.arp_pattern = SYNTH_ARP_RANDOM;
    synth_app.arp_division = SYNTH_DIVISION_SIXTEENTH;
    synth_app.arp_gate_percent = 100;
    synth_app.tempo_bpm = 300;
    solar_os_synth_voice_status_t status={.running=true,.sample_rate=48000,
        .pcm_sample_count=64,.pcm_peak=32768,.pcm_rms=18000};
    for (unsigned i=0;i<64;i++) status.pcm_samples[i]=(i&1) ? -32768 : 32767;
    for (size_t size=0;size<sizeof(sizes)/sizeof(sizes[0]);size++) {
        const int width=sizes[size][0],height=sizes[size][1];
        assert(!synth_use_compact_layout(width,height));
        for (unsigned keys=0;keys<2;keys++) for (synth_tab_t tab=0;tab<SYNTH_TAB_COUNT;tab++) {
            synth_app.keyboard_visible=keys; synth_app.tab=tab; synth_app.touch_target_count=0;
            solar_os_gfx_t gfx={.width=width,.height=height};
            synth_draw_header(&gfx,&status);
            assert(gfx.header_tabs == !!keys && gfx.header_keys == !keys && !gfx.header_status);
            synth_draw_editor(&gfx,width,height,&status);
            assert(gfx.bottom < height - synth_bottom_height(height) - 6);
            gfx.in_bottom = true;
            synth_draw_bottom(&gfx,width,height,3U,UINT16_MAX);
            synth_touch_target_t target;
            assert(synth_touch_target_at(width-24,12,&target) && target.kind==SYNTH_TOUCH_KEYBOARD);
            solar_os_display_rect_t last_tab;
            assert(synth_tab_button_rect(width, height, SYNTH_TAB_COUNT, &last_tab));
            assert(target.rect.x == last_tab.x && target.rect.width == last_tab.width);
            if (width == 480)
                assert(synth_touch_target_at(415, 30, &target) && target.kind == SYNTH_TOUCH_KEYBOARD);
            if (tab == SYNTH_TAB_MODE) {
                assert(synth_app.touch_target_count == 1 + SYNTH_MODE_CONTROL_COUNT);
                const int bar_y = synth_mode_bar_y(height);
                for (unsigned control = 0; control < SYNTH_MODE_CONTROL_COUNT; control++) {
                    const solar_os_display_rect_t rect = synth_app.touch_targets[control + 1U].rect;
                    assert(synth_touch_target_at(rect.x + rect.width / 2,
                        rect.y + rect.height / 2, &target));
                    assert(target.kind == SYNTH_TOUCH_MODE && target.control == control);
                    if (control < SYNTH_MODE_CONTROL_ARP) {
                        assert(rect.y + rect.height <= bar_y);
                    } else {
                        const solar_os_display_rect_t above =
                            synth_app.touch_targets[control - SYNTH_MODE_CONTROL_ARP + 1U].rect;
                        assert(rect.y >= bar_y + SYNTH_APP_ARP_BOX_HEIGHT);
                        assert(rect.x == above.x && rect.width == above.width);
                    }
                }
            }
            for (size_t i=0; i<synth_app.touch_target_count; i++) {
                const solar_os_display_rect_t *r=&synth_app.touch_targets[i].rect;
                assert(r->x>=0 && r->y>=0 && r->width>0 && r->height>0);
                assert(r->x+r->width<=width && r->y+r->height<=height);
            }
            const int white[]={0,2,4,5,7,9,11,12};
            for (unsigned i=0;i<8;i++)
                assert(synth_piano_note_at(width,height,6+(2*i+1)*(width-12)/16,height-8)==white[i]);
            assert(synth_piano_note_at(width,height,0,height-8)==-1);
            assert(synth_piano_note_at(width,height,20,height-1)==-1);
            const int black[]={1,3,-1,6,8,10,-1};
            for(unsigned i=0;i<7;i++) if(black[i]>=0)
                assert(synth_piano_note_at(width,height,6+(i+1)*(width-12)/8,
                    height-synth_bottom_height(height)-4)==black[i]);
            for (unsigned button=0;button<SYNTH_APP_TAB_BUTTON_COUNT;button++) {
                solar_os_display_rect_t rect;
                assert(synth_tab_button_rect(width,height,button,&rect));
                assert(synth_tab_at(width,height,rect.x+rect.width/2,rect.y+rect.height/2)==(int)button);
                assert(synth_tab_at(width,height,rect.x,rect.y)==(int)button);
                assert(synth_tab_at(width,height,rect.x+rect.width-1,rect.y+rect.height-1)==(int)button);
            }
            if(width<560) {
                solar_os_display_rect_t first,last;
                assert(synth_tab_button_rect(width,height,0,&first));
                assert(synth_tab_button_rect(width,height,4,&last));
                assert(first.x==last.x && first.width==last.width);
            }
            assert(synth_tab_at(width,height,0,0)==-1);
            assert(synth_tab_at(width,height,width-1,height-1)==-1);
        }
    }
    for (unsigned running=0;running<2;running++) for (unsigned count=0;count<=65;count++) {
        status.running=running;status.pcm_sample_count=count;
        solar_os_gfx_t gfx={.width=128,.height=64};
        synth_draw_scope(&gfx,128,64,&status,true);
        assert(synth_use_micro_layout(64,32));
        assert(synth_piano_note_at(128,64,32,60)==-1);
    }
    for(unsigned first_oscillator=0;first_oscillator<2;first_oscillator++) {
        synth_app.tab=SYNTH_TAB_OSCILLATOR2;
        synth_app.pointer_target.kind=first_oscillator ? SYNTH_TOUCH_PLAY : SYNTH_TOUCH_NONE;
        synth_app.touch_target_count=0;
        synth_app.oscillator2_selected=SYNTH_OSCILLATOR2_CONTROL_WAVE;
        solar_os_gfx_t gfx={.width=480,.height=320};
        synth_draw_oscillator2_editor(&gfx,480,320);
        assert(gfx.selected_knobs==!first_oscillator);
    }
    test_incremental_redraw();
    test_arp_bar();
    test_preset_grids();
    test_in_flight_presentation();
    puts("Synth: tab geometry, touch targets, incremental keys and PCM redraws passed");
}
