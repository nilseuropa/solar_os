#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "solar_os_gfx.h"
#include "solar_os_input.h"
#include "solar_os_keys.h"
#include "solar_os_midi.h"
#include "solar_os_synth_voice.h"
#define SYNTH_APP_OWNER "app:synth"
#define SYNTH_APP_TOUCH_TARGETS_MAX 24U
#define SYNTH_APP_HEADER_HEIGHT 34
#define SYNTH_APP_TAB_SIDE_INSET 6
#define SYNTH_APP_FACTORY_PRESET_COUNT 8U
#define SYNTH_APP_HELD_MAX 16U
#define SYNTH_APP_PULSE_MS 220U
#define SYNTH_APP_OCTAVE_MIN 2
#define SYNTH_APP_OCTAVE_MAX 6
#define SYNTH_APP_VELOCITY_STEP 5
#define SYNTH_APP_TEMPO_MIN 40U
#define SYNTH_APP_TEMPO_MAX 300U
#define SYNTH_APP_TEMPO_STEP 5U
#define SYNTH_APP_ARP_GATE_MIN 10
#define SYNTH_APP_ARP_GATE_STEP 5
#define SYNTH_APP_ARP_BEATS_PER_BAR 4U
#define SYNTH_APP_ARP_BOXES_PER_BEAT 4U
#define SYNTH_APP_ARP_BOX_COUNT (SYNTH_APP_ARP_BEATS_PER_BAR * SYNTH_APP_ARP_BOXES_PER_BEAT)
/* TYPES */
static struct {
    bool headless, suspended, keyboard_visible, pointer_pressed, pointer_dragging;
    bool hold_mode, compact_parameter_valid;
    int pointer_x, pointer_y, pointer_drag_y, pointer_note, octave;
    uint8_t velocity, pointer_id, wave_brush;
    solar_os_input_source_t pointer_source;
    synth_tab_t tab;
    synth_control_t selected;
    synth_filter_control_t filter_selected;
    synth_oscillator2_control_t oscillator2_selected;
    synth_mode_control_t mode_selected;
    synth_touch_kind_t wave_selected;
    synth_wave_baseline_t baseline;
    solar_os_synth_voice_performance_t performance;
    synth_harmony_t harmony;
    synth_arp_pattern_t arp_pattern;
    synth_arp_division_t arp_division;
    uint8_t arp_gate_percent;
    uint16_t tempo_bpm;
    synth_arp_step_t arp_step;
    uint32_t note_order;
    bool midi_sustain[16];
    size_t preset_selected, touch_target_count, wave_steps, wave_cursor;
    synth_touch_target_t pointer_target, touch_targets[24];
    struct { int width, height; } view;
    synth_held_note_t held[16];
    int16_t wavetable[256];
    esp_err_t last_error;
} synth_app;
struct solar_os_gfx { int width, height; };
typedef struct { solar_os_gfx_t *gfx; } solar_os_context_t;
static solar_os_gfx_t *solar_os_context_gfx(solar_os_context_t *ctx) { return ctx->gfx; }
size_t solar_os_gfx_width(const solar_os_gfx_t *gfx) { return gfx->width; }
size_t solar_os_gfx_height(const solar_os_gfx_t *gfx) { return gfx->height; }
static uint32_t synth_now_ms(void) { return 1000; }
static unsigned render_count, on_count, off_count, snapshots, uploads, loads, saves, baselines, resolutions;
static uint32_t last_frequency;
static uint32_t last_glide_from;
static uint8_t last_velocity;
static uint32_t random_value;
uint32_t esp_random(void) { return random_value; }
static bool sounding[SOLAR_OS_SYNTH_VOICE_FREQUENCY_MAX_HZ + 1U];
static synth_touch_kind_t adjusted_kind;
static unsigned adjusted_control;
static int adjusted_steps;
static const uint16_t synth_glide_values[] = {0, 20, 40, 80};
static const uint16_t synth_note_usages[] = {4,26,22,8,7,9,23,10,28,11,24,13,14};
esp_err_t solar_os_synth_voice_note_on(const char *owner, uint32_t hz, uint8_t velocity) {
    assert(!strcmp(owner,SYNTH_APP_OWNER) && velocity && hz < sizeof(sounding));
    on_count++;
    last_frequency = hz;
    last_glide_from = 0;
    last_velocity = velocity;
    sounding[hz] = true;
    return ESP_OK;
}
esp_err_t solar_os_synth_voice_note_on_from(const char *owner, uint32_t hz,
                                           uint8_t velocity, uint32_t previous_hz) {
    const esp_err_t err = solar_os_synth_voice_note_on(owner, hz, velocity);
    last_glide_from = previous_hz;
    return err;
}
esp_err_t solar_os_synth_voice_note_off(const char *owner, uint32_t hz) {
    assert(!strcmp(owner,SYNTH_APP_OWNER) && hz < sizeof(sounding) && sounding[hz]);
    off_count++;
    sounding[hz] = false;
    return ESP_OK;
}
esp_err_t solar_os_synth_voice_all_notes_off(const char *owner) {
    assert(!strcmp(owner, SYNTH_APP_OWNER));
    memset(sounding, 0, sizeof(sounding));
    return ESP_OK;
}
esp_err_t solar_os_synth_voice_stop(const char *owner) {
    return solar_os_synth_voice_all_notes_off(owner);
}
esp_err_t solar_os_synth_voice_configure_performance(
    const char *owner, const solar_os_synth_voice_performance_t *performance) {
    assert(!strcmp(owner, SYNTH_APP_OWNER) && performance == &synth_app.performance);
    return ESP_OK;
}
static void synth_render_changed(solar_os_context_t *ctx, bool changed, bool performance, uint32_t now) {
    (void)ctx;(void)performance;(void)now;if(changed)render_count++;
}
static void synth_adjust_selected(int direction) {
    adjusted_kind=SYNTH_TOUCH_PLAY;adjusted_control=synth_app.selected;adjusted_steps+=direction;
}
static void synth_adjust_filter_selected(int direction) {
    adjusted_kind=SYNTH_TOUCH_FILTER;adjusted_control=synth_app.filter_selected;adjusted_steps+=direction;
}
static void synth_adjust_oscillator2_selected(int direction) {
    adjusted_kind=SYNTH_TOUCH_OSCILLATOR2;adjusted_control=synth_app.oscillator2_selected;adjusted_steps+=direction;
}
static void synth_preset_load_selected(void) { loads++; }
static void synth_preset_save_selected(void) { saves++; }
static void synth_wavetable_snapshot(void) { snapshots++; }
static void synth_wavetable_commit(void) { uploads++; }
static void synth_wavetable_seed(synth_wave_baseline_t baseline, bool remember) {
    assert(remember);
    synth_app.baseline = baseline;
    baselines++;
}
static void synth_wavetable_cycle_steps(int direction) {
    assert(direction == 1 || direction == -1);
    resolutions++;
}
/* FUNCTIONS */
static bool pointer(solar_os_context_t *ctx, solar_os_input_pointer_action_t action, int x, int y) {
    const solar_os_input_pointer_event_t e={.source=2,.mode=SOLAR_OS_INPUT_POINTER_ABSOLUTE,
        .action=action,.x=x,.y=y,.buttons=action==SOLAR_OS_INPUT_POINTER_RELEASE?0:1};
    return synth_pointer_event(ctx,&e);
}
static void target(synth_touch_kind_t kind, unsigned control) {
    synth_app.touch_target_count=0;
    synth_add_touch_target(50,50,100,100,kind,control);
}

static bool midi(uint8_t status, uint8_t note, uint8_t value) {
    return synth_handle_midi_message(&(solar_os_midi_message_t){
        .status = status, .data1 = note, .data2 = value,
    });
}

static void test_performance(void) {
    const uint32_t c = synth_pitch_frequency(60);
    const uint32_t e = synth_pitch_frequency(64);
    const uint32_t g = synth_pitch_frequency(67);
    synth_release_all(true);
    synth_app.performance.mono = false;
    synth_app.harmony = SYNTH_HARMONY_MAJOR;
    synth_app.tempo_bpm = 120;
    synth_app.arp_division = SYNTH_DIVISION_EIGHTH;
    synth_app.arp_gate_percent = 75;
    assert(midi(0x90, 60, 75) && sounding[c] && sounding[e] && sounding[g]);
    assert(midi(0x91, 67, 90));
    assert(midi(0x90, 60, 0) && !sounding[c] && !sounding[e] && sounding[g]);
    assert(midi(0x81, 67, 0) && !sounding[g]);

    synth_app.performance.mono = true;
    assert(midi(0x90, 60, 75) && sounding[c] && !sounding[e] && !sounding[g]);
    assert(midi(0x80, 60, 0) && !sounding[c]);
    synth_app.performance.mono = false;
    synth_app.harmony = SYNTH_HARMONY_OFF;
    assert(midi(0x90, 67, 90) && midi(0x90, 60, 75) && midi(0x90, 64, 81));
    synth_app.mode_selected = SYNTH_MODE_CONTROL_ARP;
    synth_set_arp_pattern(SYNTH_ARP_UP_DOWN);
    assert(synth_app.arp_pattern == SYNTH_ARP_UP_DOWN && !sounding[c] && !sounding[e] && !sounding[g]);

    const uint32_t roots[] = {c, e, g, e, c, e, g, e, c};
    const uint8_t velocities[] = {75, 81, 90, 81, 75, 81, 90, 81, 75};
    const uint32_t start = UINT32_MAX - 100U;
    for (size_t i = 0; i < sizeof(roots) / sizeof(roots[0]); i++) {
        const uint32_t time = start + (uint32_t)i * 250U;
        const unsigned before = on_count;
        synth_arp_tick(time);
        assert(on_count == before + 1 && sounding[roots[i]] && last_velocity == velocities[i]);
        assert(synth_arp_bar_position() == (int)(i * 2U % 16U));
        synth_arp_tick(time + 186U);
        assert(sounding[roots[i]]);
        synth_arp_tick(time + 187U);
        assert(!sounding[roots[i]]);
        synth_arp_tick(time + 249U);
        assert(on_count == before + 1);
    }

    assert(midi(0xb0, 64, 127) && midi(0x80, 60, 0));
    synth_adjust_mode_selected(-1);
    assert(synth_app.arp_pattern == SYNTH_ARP_DOWN);
    synth_app.harmony = SYNTH_HARMONY_MAJOR;
    synth_arp_tick(2200U);
    assert(sounding[g] && sounding[synth_pitch_frequency(71)] && sounding[synth_pitch_frequency(74)]);
    assert(synth_arp_bar_position() == 0);
    assert(midi(0xb0, 64, 0));
    synth_arp_tick(2705U);
    assert(sounding[e]);
    assert(synth_arp_bar_position() == 4);
    assert(midi(0xb0, 123, 0));
    synth_arp_tick(2710U);
    assert(!sounding[e] && synth_arp_bar_position() == -1);

    synth_adjust_mode_selected(-1);
    assert(synth_app.arp_pattern == SYNTH_ARP_UP);
    assert(midi(0x90, 60, 80));
    synth_arp_tick(2750U);
    assert(sounding[c] && sounding[e] && sounding[g]);
    synth_adjust_mode_selected(-1);
    assert(synth_app.arp_pattern == SYNTH_ARP_OFF && sounding[c] && sounding[e] && sounding[g]);
    assert(midi(0x80, 60, 0) && !sounding[c] && !sounding[e] && !sounding[g]);

    synth_app.arp_pattern = SYNTH_ARP_UP;
    for (synth_arp_division_t division = 0; division < SYNTH_DIVISION_COUNT; division++) {
        synth_app.arp_division = division;
        assert(midi(0x90, 60, 80));
        const uint32_t bar_start = 3000U + (uint32_t)division * 2200U;
        const unsigned stride = 4U >> division;
        for (unsigned step = 0; step <= 16U / stride; step++) {
            synth_arp_tick(bar_start + step * (500U >> division));
            assert(synth_arp_bar_position() == (int)(step * stride % 16U));
        }
        assert(midi(0x80, 60, 0));
        synth_arp_tick(bar_start + 2100U);
        assert(synth_arp_bar_position() == -1);
    }
}

static void test_random_arp_and_gate(void) {
    synth_release_all(true);
    synth_app.harmony = SYNTH_HARMONY_OFF;
    synth_app.arp_division = SYNTH_DIVISION_EIGHTH;
    synth_app.arp_gate_percent = 20;
    synth_set_arp_pattern(SYNTH_ARP_RANDOM);
    const uint32_t c = synth_pitch_frequency(60);
    const uint32_t e = synth_pitch_frequency(64);
    const uint32_t g = synth_pitch_frequency(67);
    assert(midi(0x90, 60, 75) && midi(0x90, 64, 81));
    assert(midi(0x91, 60, 110) && midi(0x90, 67, 90));
    const uint32_t draws[] = {2, 0, 1, 3};
    const uint32_t frequencies[] = {g, c, e, c};
    const uint8_t velocities[] = {90, 110, 81, 110};
    for (size_t i = 0; i < sizeof(draws) / sizeof(draws[0]); i++) {
        const uint32_t now = 10000U + (uint32_t)i * 250U;
        random_value = draws[i];
        synth_arp_tick(now);
        assert(last_frequency == frequencies[i] && last_velocity == velocities[i]);
        synth_arp_tick(now + 49U);
        assert(sounding[frequencies[i]]);
        synth_arp_tick(now + 50U);
        assert(!sounding[frequencies[i]]);
    }

    assert(midi(0x81, 60, 0));
    synth_app.arp_gate_percent = 100;
    random_value = 0;
    synth_arp_tick(11000U);
    assert(sounding[c] && last_velocity == 75);
    synth_arp_tick(11249U);
    assert(sounding[c]);
    random_value = 1;
    synth_arp_tick(11250U);
    assert(!sounding[c] && sounding[e]);
    synth_release_all(true);
}

static void test_mono_arp_glide(void) {
    synth_app.performance.mono = true;
    synth_app.arp_division = SYNTH_DIVISION_EIGHTH;
    synth_app.arp_gate_percent = 75;
    synth_set_arp_pattern(SYNTH_ARP_UP);
    const uint32_t c = synth_pitch_frequency(60);
    const uint32_t e = synth_pitch_frequency(64);
    assert(midi(0x90, 60, 75) && midi(0x90, 64, 81));
    synth_arp_tick(12000U);
    assert(sounding[c] && last_glide_from == 0U);
    synth_arp_tick(12187U);
    assert(!sounding[c]);
    synth_arp_tick(12250U);
    assert(sounding[e] && last_glide_from == c);
    assert(midi(0xb0, 123, 0));
    synth_arp_tick(12255U);
    assert(synth_arp_bar_position() == -1 && !sounding[e]);
    assert(midi(0x90, 60, 75));
    synth_arp_tick(12600U);
    assert(sounding[c] && last_glide_from == 0U);
    synth_release_all(true);
}

int main(void) {
    solar_os_gfx_t gfx={480,320};solar_os_context_t ctx={&gfx};
    synth_app.view.width = gfx.width;
    synth_app.view.height = gfx.height;
    synth_app.octave=4;synth_app.velocity=100;synth_app.pointer_note=-1;synth_app.keyboard_visible=true;
    synth_app.wave_steps=16;synth_app.wave_brush=1;
    assert(pointer(&ctx,SOLAR_OS_INPUT_POINTER_PRESS,20,310));
    assert(on_count==1 && last_frequency==262 && synth_app.held[0].release_at_ms==0);
    solar_os_input_pointer_event_t other={.source=3,.action=SOLAR_OS_INPUT_POINTER_RELEASE};
    assert(!synth_pointer_event(&ctx,&other) && synth_app.pointer_pressed);
    assert(pointer(&ctx,SOLAR_OS_INPUT_POINTER_MOVE,90,310));
    assert(on_count==2 && off_count==1 && last_frequency==294);
    assert(pointer(&ctx,SOLAR_OS_INPUT_POINTER_RELEASE,90,310));
    assert(off_count==2 && synth_app.pointer_note==-1 && !synth_app.pointer_pressed);
    pointer(&ctx,SOLAR_OS_INPUT_POINTER_PRESS,20,310);
    pointer(&ctx,SOLAR_OS_INPUT_POINTER_MOVE,20,20);
    assert(off_count==3 && synth_app.pointer_note==-1);
    pointer(&ctx,SOLAR_OS_INPUT_POINTER_RELEASE,20,20);
    assert(synth_set_hold_mode(true));
    pointer(&ctx,SOLAR_OS_INPUT_POINTER_PRESS,20,310);
    pointer(&ctx,SOLAR_OS_INPUT_POINTER_RELEASE,20,310);
    assert(off_count==3 && synth_app.held[0].active);
    pointer(&ctx,SOLAR_OS_INPUT_POINTER_PRESS,20,310);
    pointer(&ctx,SOLAR_OS_INPUT_POINTER_RELEASE,20,310);
    assert(off_count==4 && !synth_app.held[0].active);
    assert(synth_set_hold_mode(false));
    target(SYNTH_TOUCH_MODE,SYNTH_MODE_CONTROL_VOICES);
    pointer(&ctx,SOLAR_OS_INPUT_POINTER_PRESS,75,75);
    pointer(&ctx,SOLAR_OS_INPUT_POINTER_RELEASE,75,75);
    assert(synth_app.mode_selected == SYNTH_MODE_CONTROL_VOICES && !synth_app.performance.mono);
    target(SYNTH_TOUCH_MODE,SYNTH_MODE_CONTROL_HOLD);
    pointer(&ctx,SOLAR_OS_INPUT_POINTER_PRESS,75,75);
    pointer(&ctx,SOLAR_OS_INPUT_POINTER_MOVE,75,71);
    assert(!synth_app.hold_mode);
    pointer(&ctx,SOLAR_OS_INPUT_POINTER_MOVE,75,67);
    pointer(&ctx,SOLAR_OS_INPUT_POINTER_RELEASE,75,75);
    assert(synth_app.hold_mode);
    pointer(&ctx,SOLAR_OS_INPUT_POINTER_PRESS,75,75);
    pointer(&ctx,SOLAR_OS_INPUT_POINTER_MOVE,75,83);
    pointer(&ctx,SOLAR_OS_INPUT_POINTER_RELEASE,75,75);
    assert(!synth_app.hold_mode);
    const synth_touch_kind_t kinds[]={SYNTH_TOUCH_PLAY,SYNTH_TOUCH_FILTER,SYNTH_TOUCH_OSCILLATOR2};
    const unsigned controls[]={SYNTH_CONTROL_ATTACK,SYNTH_FILTER_CONTROL_RESONANCE,
        SYNTH_OSCILLATOR2_CONTROL_DETUNE};
    for(unsigned i=0;i<3;i++) {
        target(kinds[i],controls[i]);adjusted_steps=0;
        pointer(&ctx,SOLAR_OS_INPUT_POINTER_PRESS,75,100);
        assert(adjusted_steps==0);
        pointer(&ctx,SOLAR_OS_INPUT_POINTER_MOVE,75,84);
        assert(adjusted_kind==kinds[i] && adjusted_control==controls[i] && adjusted_steps==3);
        pointer(&ctx,SOLAR_OS_INPUT_POINTER_RELEASE,75,84);
        pointer(&ctx,SOLAR_OS_INPUT_POINTER_MOVE,75,60);
        assert(adjusted_steps==3);
    }
    target(SYNTH_TOUCH_MODE, SYNTH_MODE_CONTROL_GLIDE);
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_PRESS, 75, 100);
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_MOVE, 75, 84);
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_RELEASE, 75, 84);
    assert(synth_app.performance.glide_ms == 80);
    synth_app.tempo_bpm = 120;
    target(SYNTH_TOUCH_MODE, SYNTH_MODE_CONTROL_TEMPO);
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_PRESS, 75, 100);
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_MOVE, 75, 84);
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_RELEASE, 75, 84);
    assert(synth_app.tempo_bpm == 135);
    target(SYNTH_TOUCH_MODE, SYNTH_MODE_CONTROL_ARP);
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_PRESS, 75, 100);
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_RELEASE, 75, 100);
    assert(synth_app.mode_selected == SYNTH_MODE_CONTROL_ARP && synth_app.arp_pattern == SYNTH_ARP_OFF);
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_PRESS, 75, 100);
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_MOVE, 75, 108);
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_RELEASE, 75, 108);
    assert(synth_app.arp_pattern == SYNTH_ARP_RANDOM);
    synth_set_arp_pattern(SYNTH_ARP_OFF);
    synth_app.arp_gate_percent = 75;
    target(SYNTH_TOUCH_MODE, SYNTH_MODE_CONTROL_GATE);
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_PRESS, 75, 100);
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_MOVE, 75, 84);
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_RELEASE, 75, 84);
    assert(synth_app.arp_gate_percent == 90);
    target(SYNTH_TOUCH_KEYBOARD,0);
    pointer(&ctx,SOLAR_OS_INPUT_POINTER_PRESS,75,75);
    assert(!synth_app.keyboard_visible && !synth_app.pointer_pressed);
    synth_app.touch_target_count=0;
    const solar_os_display_rect_t toggle = synth_panel_toggle_rect(gfx.width, gfx.height);
    synth_add_touch_target(toggle.x, toggle.y, toggle.width, toggle.height,
        SYNTH_TOUCH_KEYBOARD, 0);
    for(synth_tab_t tab=0;tab<SYNTH_TAB_COUNT;tab++) {
        solar_os_display_rect_t r;assert(synth_tab_button_rect(480,320,tab,&r));
        pointer(&ctx,SOLAR_OS_INPUT_POINTER_PRESS,r.x+r.width/2,r.y+r.height/2);
        assert(synth_app.tab==tab);
        pointer(&ctx,SOLAR_OS_INPUT_POINTER_RELEASE,r.x+r.width/2,r.y+r.height/2);
    }
    solar_os_display_rect_t keys;
    assert(synth_tab_button_rect(480,320,SYNTH_TAB_COUNT,&keys));
    pointer(&ctx,SOLAR_OS_INPUT_POINTER_PRESS,keys.x+keys.width/2,keys.y+keys.height/2);
    assert(synth_app.keyboard_visible && synth_app.tab==SYNTH_TAB_SCOPE);
    pointer(&ctx,SOLAR_OS_INPUT_POINTER_RELEASE,keys.x+keys.width/2,keys.y+keys.height/2);
    /* A corner touch reported by the Solar Synth XPT2046 with default calibration. */
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_PRESS, 415, 30);
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_RELEASE, 415, 30);
    assert(!synth_app.keyboard_visible && synth_app.tab == SYNTH_TAB_SCOPE);
    target(SYNTH_TOUCH_PRESET, 3);
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_PRESS, 75, 75);
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_RELEASE, 75, 75);
    assert(synth_app.preset_selected == 3 && !loads);
    assert(synth_handle_preset_control(SOLAR_OS_KEY_ENTER) && loads == 1);
    target(SYNTH_TOUCH_PRESET_BANK, 1);
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_PRESS, 75, 75);
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_RELEASE, 75, 75);
    assert(synth_app.preset_selected == 11 && loads == 1);
    target(SYNTH_TOUCH_PRESET,11);
    pointer(&ctx,SOLAR_OS_INPUT_POINTER_PRESS,75,75);pointer(&ctx,SOLAR_OS_INPUT_POINTER_RELEASE,75,75);
    assert(synth_app.preset_selected==11 && loads==1 && !saves);
    target(SYNTH_TOUCH_PRESET_LOAD,0);pointer(&ctx,SOLAR_OS_INPUT_POINTER_PRESS,75,75);
    pointer(&ctx,SOLAR_OS_INPUT_POINTER_RELEASE,75,75);assert(loads==2);
    target(SYNTH_TOUCH_PRESET_SAVE,0);pointer(&ctx,SOLAR_OS_INPUT_POINTER_PRESS,75,75);
    pointer(&ctx,SOLAR_OS_INPUT_POINTER_RELEASE,75,75);assert(saves==1);
    target(SYNTH_TOUCH_WAVE_BASELINE, 0);
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_PRESS, 75, 75);
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_RELEASE, 75, 75);
    assert(!baselines && synth_app.wave_selected == SYNTH_TOUCH_WAVE_BASELINE);
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_PRESS, 75, 75);
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_MOVE, 75, 67);
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_RELEASE, 75, 67);
    assert(baselines == 1 && synth_app.baseline == SYNTH_BASE_TRIANGLE);
    target(SYNTH_TOUCH_WAVE_STEPS, 0);
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_PRESS, 75, 75);
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_RELEASE, 75, 75);
    assert(!resolutions && synth_app.wave_selected == SYNTH_TOUCH_WAVE_STEPS);
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_PRESS, 75, 75);
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_MOVE, 75, 83);
    pointer(&ctx, SOLAR_OS_INPUT_POINTER_RELEASE, 75, 83);
    assert(resolutions == 1);
    target(SYNTH_TOUCH_WAVE_GRAPH,0);pointer(&ctx,SOLAR_OS_INPUT_POINTER_PRESS,75,50);
    assert(snapshots==1 && uploads==1);
    pointer(&ctx,SOLAR_OS_INPUT_POINTER_MOVE,120,-30000);
    assert(snapshots==1 && uploads==2);
    pointer(&ctx,SOLAR_OS_INPUT_POINTER_MOVE,30000,30000);
    assert(snapshots==1 && uploads==3 && synth_app.wave_cursor==15);
    pointer(&ctx,SOLAR_OS_INPUT_POINTER_RELEASE,30000,30000);
    synth_app.headless=true;unsigned before=render_count;
    assert(!pointer(&ctx,SOLAR_OS_INPUT_POINTER_PRESS,75,75) && render_count==before);
    test_performance();
    test_random_arp_and_gate();
    test_mono_arp_glide();
    puts("Synth pointer: selectable controls, drag routing, piano slide/release/hold, tabs, presets and wave strokes passed");
}
