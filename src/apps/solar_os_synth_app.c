#include "solar_os_synth_app.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <errno.h>
#include <math.h>
#include <stddef.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "esp_attr.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "solar_os_audio.h"
#include "solar_os_gfx.h"
#include "solar_os_input.h"
#include "solar_os_keys.h"
#include "solar_os_midi.h"
#include "solar_os_parameters.h"
#include "solar_os_shell_io.h"
#include "solar_os_storage.h"
#include "solar_os_synth_voice.h"
#include "solar_os_task.h"

#define SYNTH_APP_OWNER "app:synth"
#define SYNTH_APP_PULSE_MS 220U
#define SYNTH_APP_STATUS_POLL_MS 250U
#define SYNTH_APP_COMPACT_VISUAL_QUIET_MS 250U
#define SYNTH_APP_HEADER_HEIGHT 34
#define SYNTH_APP_PRESENT_STACK 8192U
#define SYNTH_APP_PRESENT_REGIONS 3U
#define SYNTH_APP_TAB_SIDE_INSET 6
#define SYNTH_APP_HELD_MAX 16U
#define SYNTH_APP_TEMPO_MIN 40U
#define SYNTH_APP_TEMPO_MAX 300U
#define SYNTH_APP_TEMPO_STEP 5U
#define SYNTH_APP_ARP_GATE_MIN 10
#define SYNTH_APP_ARP_GATE_STEP 5
#define SYNTH_APP_ARP_GATE_DEFAULT 75U
#define SYNTH_APP_ARP_BEATS_PER_BAR 4U
#define SYNTH_APP_ARP_BOXES_PER_BEAT 4U
#define SYNTH_APP_ARP_BOX_COUNT (SYNTH_APP_ARP_BEATS_PER_BAR * SYNTH_APP_ARP_BOXES_PER_BEAT)
#define SYNTH_APP_ARP_BOX_HEIGHT 10
#define SYNTH_APP_OCTAVE_MIN 2
#define SYNTH_APP_OCTAVE_MAX 6
#define SYNTH_APP_VELOCITY_STEP 5
#define SYNTH_APP_VOLUME_STEP 5
#define SYNTH_APP_WAVE_STEP 1024
#define SYNTH_APP_WAVE_STEP_LARGE 4096
#define SYNTH_APP_BRUSH_MAX 16U
#define SYNTH_APP_DEFAULT_WAVE_STEPS 16U
#define SYNTH_APP_TWO_PI 6.28318530717958647692f
#define SYNTH_APP_FACTORY_PRESET_COUNT 8U
#define SYNTH_APP_USER_PRESET_COUNT 8U
#define SYNTH_APP_TOUCH_TARGETS_MAX 24U
#define SYNTH_APP_PRESET_WAVE_STEPS_MAX 64U
#define SYNTH_APP_PRESET_MAGIC 0x53595052UL
#define SYNTH_APP_PRESET_VERSION 1U
#define SYNTH_APP_PRESET_DIRECTORY ".solar/synth/presets"
#define SYNTH_APP_PRESET_MONO_FLAG 0x8000U
#define SYNTH_APP_PRESET_GLIDE_MASK 0x7fffU

typedef enum {
  SYNTH_TAB_PLAY = 0,
  SYNTH_TAB_FILTER,
  SYNTH_TAB_WAVE,
  SYNTH_TAB_OSCILLATOR2,
  SYNTH_TAB_MODE,
  SYNTH_TAB_PRESET,
  SYNTH_TAB_SCOPE,
  SYNTH_TAB_COUNT,
} synth_tab_t;

enum { SYNTH_APP_TAB_BUTTON_COUNT = SYNTH_TAB_COUNT + 1 };

typedef enum {
  SYNTH_BASE_SQUARE = 0,
  SYNTH_BASE_TRIANGLE,
  SYNTH_BASE_SAW,
  SYNTH_BASE_SUPERSAW,
  SYNTH_BASE_SINE,
  SYNTH_BASE_FLAT,
  SYNTH_BASE_COUNT,
} synth_wave_baseline_t;

typedef enum {
  SYNTH_CONTROL_WAVE = 0,
  SYNTH_CONTROL_VOLUME,
  SYNTH_CONTROL_ATTACK,
  SYNTH_CONTROL_DECAY,
  SYNTH_CONTROL_SUSTAIN,
  SYNTH_CONTROL_RELEASE,
  SYNTH_CONTROL_COUNT,
} synth_control_t;

enum { SYNTH_PLAY_ENVELOPE = 1U << SYNTH_CONTROL_COUNT };

typedef enum {
  SYNTH_FILTER_CONTROL_CUTOFF = 0,
  SYNTH_FILTER_CONTROL_RESONANCE,
  SYNTH_FILTER_CONTROL_AMOUNT,
  SYNTH_FILTER_CONTROL_ATTACK,
  SYNTH_FILTER_CONTROL_DECAY,
  SYNTH_FILTER_CONTROL_SUSTAIN,
  SYNTH_FILTER_CONTROL_RELEASE,
  SYNTH_FILTER_CONTROL_COUNT,
} synth_filter_control_t;

typedef enum {
  SYNTH_OSCILLATOR2_CONTROL_WAVE = 0,
  SYNTH_OSCILLATOR2_CONTROL_OCTAVE,
  SYNTH_OSCILLATOR2_CONTROL_DETUNE,
  SYNTH_OSCILLATOR2_CONTROL_MIX,
  SYNTH_OSCILLATOR2_CONTROL_COUNT,
} synth_oscillator2_control_t;

typedef enum {
  SYNTH_MODE_CONTROL_VOICES = 0,
  SYNTH_MODE_CONTROL_HOLD,
  SYNTH_MODE_CONTROL_GLIDE,
  SYNTH_MODE_CONTROL_HARMONY,
  SYNTH_MODE_CONTROL_ARP,
  SYNTH_MODE_CONTROL_TEMPO,
  SYNTH_MODE_CONTROL_DIVISION,
  SYNTH_MODE_CONTROL_GATE,
  SYNTH_MODE_CONTROL_COUNT,
} synth_mode_control_t;

typedef enum {
  SYNTH_HARMONY_OFF = 0,
  SYNTH_HARMONY_FIFTH,
  SYNTH_HARMONY_OCTAVE,
  SYNTH_HARMONY_MAJOR,
  SYNTH_HARMONY_MINOR,
  SYNTH_HARMONY_COUNT,
} synth_harmony_t;

typedef enum {
  SYNTH_ARP_OFF = 0,
  SYNTH_ARP_UP,
  SYNTH_ARP_DOWN,
  SYNTH_ARP_UP_DOWN,
  SYNTH_ARP_RANDOM,
  SYNTH_ARP_COUNT,
} synth_arp_pattern_t;

typedef enum {
  SYNTH_DIVISION_QUARTER = 0,
  SYNTH_DIVISION_EIGHTH,
  SYNTH_DIVISION_SIXTEENTH,
  SYNTH_DIVISION_COUNT,
} synth_arp_division_t;

typedef enum {
  SYNTH_PRESET_SLOT_EMPTY = 0,
  SYNTH_PRESET_SLOT_SAVED,
  SYNTH_PRESET_SLOT_INVALID,
} synth_preset_slot_state_t;

typedef enum {
  SYNTH_PARAMETER_VOLUME = 0,
  SYNTH_PARAMETER_ATTACK,
  SYNTH_PARAMETER_DECAY,
  SYNTH_PARAMETER_SUSTAIN,
  SYNTH_PARAMETER_RELEASE,
  SYNTH_PARAMETER_FILTER_CUTOFF,
  SYNTH_PARAMETER_FILTER_RESONANCE,
  SYNTH_PARAMETER_FILTER_AMOUNT,
  SYNTH_PARAMETER_FILTER_ATTACK,
  SYNTH_PARAMETER_FILTER_DECAY,
  SYNTH_PARAMETER_FILTER_SUSTAIN,
  SYNTH_PARAMETER_FILTER_RELEASE,
  SYNTH_PARAMETER_OSC2_OCTAVE,
  SYNTH_PARAMETER_OSC2_DETUNE,
  SYNTH_PARAMETER_OSC2_MIX,
  SYNTH_PARAMETER_GLIDE,
  SYNTH_PARAMETER_COUNT,
} synth_parameter_t;

typedef enum {
  SYNTH_TOUCH_NONE = 0,
  SYNTH_TOUCH_KEYBOARD,
  SYNTH_TOUCH_PLAY,
  SYNTH_TOUCH_FILTER,
  SYNTH_TOUCH_OSCILLATOR2,
  SYNTH_TOUCH_MODE,
  SYNTH_TOUCH_PRESET_BANK,
  SYNTH_TOUCH_PRESET,
  SYNTH_TOUCH_PRESET_LOAD,
  SYNTH_TOUCH_PRESET_SAVE,
  SYNTH_TOUCH_WAVE_GRAPH,
  SYNTH_TOUCH_WAVE_BASELINE,
  SYNTH_TOUCH_WAVE_STEPS,
} synth_touch_kind_t;

typedef struct {
  solar_os_display_rect_t rect;
  synth_touch_kind_t kind;
  unsigned control;
} synth_touch_target_t;

typedef struct {
  uint32_t frequencies[3];
} synth_chord_t;

typedef struct {
  bool active;
  bool midi;
  bool release_pending;
  solar_os_input_source_t source;
  uint16_t physical_key;
  uint16_t usage;
  synth_chord_t chord;
  uint32_t order;
  uint32_t release_at_ms;
  uint8_t semitone;
  uint8_t velocity;
  uint8_t pitch;
  uint8_t midi_channel;
} synth_held_note_t;

typedef struct {
  synth_chord_t chord;
  uint32_t next_step_ms;
  uint32_t gate_end_ms;
  uint32_t previous_frequency_hz;
  uint8_t bar_position;
  uint8_t pitch;
  bool running;
  bool descending;
} synth_arp_step_t;

typedef struct {
  uint32_t magic;
  uint16_t version;
  uint16_t size;
  solar_os_synth_voice_config_t config;
  uint8_t baseline;
  uint8_t wave_steps;
  uint16_t performance_flags;
  int16_t wavetable[SYNTH_APP_PRESET_WAVE_STEPS_MAX];
  uint32_t crc32;
} synth_preset_file_t;

typedef struct {
  int width;
  int height;
  synth_tab_t tab;
  bool keyboard_visible;
  int8_t arp_bar_position;
  uint16_t notes;
  int octave;
  uint8_t velocity;
  uint8_t volume;
  synth_control_t selected;
  solar_os_synth_waveform_t waveform;
  uint32_t envelope[4];
  size_t active_voices;
  uint32_t sample_rate;
  uint32_t deadline_misses;
  esp_err_t error;
  uint32_t pcm_generation;
  uint32_t pcm_peak;
  uint32_t pcm_rms;
  size_t pcm_sample_count;
  bool running;
} synth_view_t;

typedef struct {
  solar_os_gfx_t *gfx;
  TaskHandle_t task;
  atomic_bool busy;
  atomic_bool stopping;
  volatile bool done;
  solar_os_display_rect_t regions[SYNTH_APP_PRESENT_REGIONS];
  size_t region_count;
} synth_presenter_t;

typedef struct {
  solar_os_synth_voice_config_t config;
  solar_os_synth_voice_performance_t performance;
  synth_control_t selected;
  synth_filter_control_t filter_selected;
  synth_oscillator2_control_t oscillator2_selected;
  synth_mode_control_t mode_selected;
  synth_harmony_t harmony;
  synth_arp_pattern_t arp_pattern;
  synth_arp_division_t arp_division;
  uint8_t arp_gate_percent;
  uint16_t tempo_bpm;
  synth_arp_step_t arp_step;
  uint32_t note_order;
  synth_held_note_t held[SYNTH_APP_HELD_MAX];
  solar_os_midi_subscription_t midi_subscription;
  solar_os_parameter_registration_t parameter_registration;
  bool midi_subscribed;
  bool midi_sustain[16];
  int octave;
  uint8_t velocity;
  uint8_t volume;
  synth_tab_t tab;
  synth_wave_baseline_t baseline;
  synth_wave_baseline_t baseline_undo;
  size_t wave_cursor;
  uint8_t wave_brush;
  size_t wave_steps;
  size_t wave_steps_undo;
  synth_touch_kind_t wave_selected;
  int16_t wavetable[SOLAR_OS_SYNTH_VOICE_WAVETABLE_SAMPLES];
  int16_t wavetable_undo[SOLAR_OS_SYNTH_VOICE_WAVETABLE_SAMPLES];
  bool wavetable_undo_valid;
  size_t preset_selected;
  synth_preset_slot_state_t preset_slots[SYNTH_APP_USER_PRESET_COUNT];
  char preset_message[40];
  esp_err_t last_error;
  synth_view_t view;
  synth_presenter_t presenter;
  bool redraw_pending;
  bool full_redraw_pending;
  uint32_t last_status_poll_ms;
  bool keyboard_visible;
  int pointer_x;
  int pointer_y;
  bool pointer_pressed;
  bool pointer_dragging;
  solar_os_input_source_t pointer_source;
  uint8_t pointer_id;
  int pointer_drag_y;
  int pointer_note;
  synth_touch_target_t pointer_target;
  synth_touch_target_t touch_targets[SYNTH_APP_TOUCH_TARGETS_MAX];
  size_t touch_target_count;
  bool hold_mode;
  bool headless;
  bool suspended;
  bool parameter_dirty;
  bool visual_dirty;
  uint32_t last_performance_ms;
  synth_parameter_t compact_parameter;
  bool compact_parameter_valid;
} synth_app_state_t;

static void *synth_app_state;
#define synth_app (*(synth_app_state_t *)synth_app_state)

static void synth_release_all(bool stop);

static void synth_add_touch_target(int x, int y, int width, int height,
                                   synth_touch_kind_t kind, unsigned control) {
  if (width <= 0 || height <= 0 ||
      synth_app.touch_target_count >= SYNTH_APP_TOUCH_TARGETS_MAX)
    return;
  synth_app.touch_targets[synth_app.touch_target_count++] =
      (synth_touch_target_t){
          .rect = {x, y, width, height}, .kind = kind, .control = control};
}

static bool synth_touch_target_at(int x, int y, synth_touch_target_t *target) {
  for (size_t i = synth_app.touch_target_count; i > 0; i--) {
    const synth_touch_target_t *candidate = &synth_app.touch_targets[i - 1U];
    const solar_os_display_rect_t *rect = &candidate->rect;
    if (x >= rect->x && x < rect->x + rect->width && y >= rect->y &&
        y < rect->y + rect->height) {
      *target = *candidate;
      return true;
    }
  }
  return false;
}

static esp_err_t synth_parameter_get(void *user, float *value) {
  if (value == NULL) {
    return ESP_ERR_INVALID_ARG;
  }
  switch ((synth_parameter_t)(uintptr_t)user) {
  case SYNTH_PARAMETER_VOLUME:
    *value = (float)synth_app.volume;
    break;
  case SYNTH_PARAMETER_ATTACK:
    *value = (float)synth_app.config.attack_ms;
    break;
  case SYNTH_PARAMETER_DECAY:
    *value = (float)synth_app.config.decay_ms;
    break;
  case SYNTH_PARAMETER_SUSTAIN:
    *value = (float)synth_app.config.sustain_percent;
    break;
  case SYNTH_PARAMETER_RELEASE:
    *value = (float)synth_app.config.release_ms;
    break;
  case SYNTH_PARAMETER_FILTER_CUTOFF:
    *value = (float)synth_app.config.filter.cutoff_hz;
    break;
  case SYNTH_PARAMETER_FILTER_RESONANCE:
    *value = (float)synth_app.config.filter.resonance_percent;
    break;
  case SYNTH_PARAMETER_FILTER_AMOUNT:
    *value = (float)synth_app.config.filter.envelope_amount_percent;
    break;
  case SYNTH_PARAMETER_FILTER_ATTACK:
    *value = (float)synth_app.config.filter.attack_ms;
    break;
  case SYNTH_PARAMETER_FILTER_DECAY:
    *value = (float)synth_app.config.filter.decay_ms;
    break;
  case SYNTH_PARAMETER_FILTER_SUSTAIN:
    *value = (float)synth_app.config.filter.sustain_percent;
    break;
  case SYNTH_PARAMETER_FILTER_RELEASE:
    *value = (float)synth_app.config.filter.release_ms;
    break;
  case SYNTH_PARAMETER_OSC2_OCTAVE:
    *value = (float)synth_app.config.oscillator2.octave;
    break;
  case SYNTH_PARAMETER_OSC2_DETUNE:
    *value = (float)synth_app.config.oscillator2.detune_cents;
    break;
  case SYNTH_PARAMETER_OSC2_MIX:
    *value = (float)synth_app.config.oscillator2.mix_percent;
    break;
  case SYNTH_PARAMETER_GLIDE:
    *value = (float)synth_app.performance.glide_ms;
    break;
  default:
    return ESP_ERR_NOT_FOUND;
  }
  return ESP_OK;
}

static esp_err_t synth_parameter_set(void *user, float value) {
  const synth_parameter_t parameter = (synth_parameter_t)(uintptr_t)user;
  bool performance = false;
  switch (parameter) {
  case SYNTH_PARAMETER_VOLUME:
    synth_app.last_error = solar_os_audio_set_volume((uint8_t)lroundf(value));
    if (synth_app.last_error == ESP_OK) {
      synth_app.volume = (uint8_t)lroundf(value);
    }
    break;
  case SYNTH_PARAMETER_ATTACK:
    synth_app.config.attack_ms = (uint32_t)lroundf(value);
    break;
  case SYNTH_PARAMETER_DECAY:
    synth_app.config.decay_ms = (uint32_t)lroundf(value);
    break;
  case SYNTH_PARAMETER_SUSTAIN:
    synth_app.config.sustain_percent = (uint8_t)lroundf(value);
    break;
  case SYNTH_PARAMETER_RELEASE:
    synth_app.config.release_ms = (uint32_t)lroundf(value);
    break;
  case SYNTH_PARAMETER_FILTER_CUTOFF:
    synth_app.config.filter.cutoff_hz = (uint32_t)lroundf(value);
    break;
  case SYNTH_PARAMETER_FILTER_RESONANCE:
    synth_app.config.filter.resonance_percent = (uint8_t)lroundf(value);
    break;
  case SYNTH_PARAMETER_FILTER_AMOUNT:
    synth_app.config.filter.envelope_amount_percent = (uint8_t)lroundf(value);
    break;
  case SYNTH_PARAMETER_FILTER_ATTACK:
    synth_app.config.filter.attack_ms = (uint32_t)lroundf(value);
    break;
  case SYNTH_PARAMETER_FILTER_DECAY:
    synth_app.config.filter.decay_ms = (uint32_t)lroundf(value);
    break;
  case SYNTH_PARAMETER_FILTER_SUSTAIN:
    synth_app.config.filter.sustain_percent = (uint8_t)lroundf(value);
    break;
  case SYNTH_PARAMETER_FILTER_RELEASE:
    synth_app.config.filter.release_ms = (uint32_t)lroundf(value);
    break;
  case SYNTH_PARAMETER_OSC2_OCTAVE:
    synth_app.config.oscillator2.octave = (int8_t)lroundf(value);
    break;
  case SYNTH_PARAMETER_OSC2_DETUNE:
    synth_app.config.oscillator2.detune_cents = (int16_t)lroundf(value);
    break;
  case SYNTH_PARAMETER_OSC2_MIX:
    synth_app.config.oscillator2.mix_percent = (uint8_t)lroundf(value);
    break;
  case SYNTH_PARAMETER_GLIDE:
    synth_app.performance.glide_ms = (uint16_t)lroundf(value);
    performance = true;
    break;
  default:
    return ESP_ERR_NOT_FOUND;
  }
  if (parameter != SYNTH_PARAMETER_VOLUME) {
    synth_app.last_error = performance ?
        solar_os_synth_voice_configure_performance(SYNTH_APP_OWNER,
                                                   &synth_app.performance) :
        solar_os_synth_voice_configure(SYNTH_APP_OWNER, &synth_app.config);
  }
  if (synth_app.last_error == ESP_OK) {
    synth_app.compact_parameter = parameter;
    synth_app.compact_parameter_valid = true;
    synth_app.parameter_dirty = true;
  }
  return synth_app.last_error;
}

#define SYNTH_PARAMETER(name_, label_, unit_, min_, max_, step_, curve_, id_) \
  {                                                                            \
    .name = name_, .label = label_, .unit = unit_, .minimum = min_,            \
    .maximum = max_, .step = step_, .curve = curve_,                           \
    .get = synth_parameter_get, .set = synth_parameter_set,                    \
    .user = (void *)(uintptr_t)(id_),                                           \
  }

static const solar_os_parameter_definition_t synth_parameters[] = {
    SYNTH_PARAMETER("volume", "Volume", "%", 0.0f, 100.0f, 1.0f,
                    SOLAR_OS_PARAMETER_CURVE_LINEAR, SYNTH_PARAMETER_VOLUME),
    SYNTH_PARAMETER("envelope.attack", "Amp attack", "ms", 0.0f, 10000.0f,
                    1.0f, SOLAR_OS_PARAMETER_CURVE_LINEAR,
                    SYNTH_PARAMETER_ATTACK),
    SYNTH_PARAMETER("envelope.decay", "Amp decay", "ms", 0.0f, 10000.0f,
                    1.0f, SOLAR_OS_PARAMETER_CURVE_LINEAR,
                    SYNTH_PARAMETER_DECAY),
    SYNTH_PARAMETER("envelope.sustain", "Amp sustain", "%", 0.0f, 100.0f,
                    1.0f, SOLAR_OS_PARAMETER_CURVE_LINEAR,
                    SYNTH_PARAMETER_SUSTAIN),
    SYNTH_PARAMETER("envelope.release", "Amp release", "ms", 0.0f, 10000.0f,
                    1.0f, SOLAR_OS_PARAMETER_CURVE_LINEAR,
                    SYNTH_PARAMETER_RELEASE),
    SYNTH_PARAMETER("filter.cutoff", "Filter cutoff", "Hz", 40.0f, 18000.0f,
                    1.0f, SOLAR_OS_PARAMETER_CURVE_LOGARITHMIC,
                    SYNTH_PARAMETER_FILTER_CUTOFF),
    SYNTH_PARAMETER("filter.resonance", "Filter resonance", "%", 0.0f,
                    100.0f, 1.0f, SOLAR_OS_PARAMETER_CURVE_LINEAR,
                    SYNTH_PARAMETER_FILTER_RESONANCE),
    SYNTH_PARAMETER("filter.envelope.amount", "Filter envelope", "%", 0.0f,
                    100.0f, 1.0f, SOLAR_OS_PARAMETER_CURVE_LINEAR,
                    SYNTH_PARAMETER_FILTER_AMOUNT),
    SYNTH_PARAMETER("filter.envelope.attack", "Filter attack", "ms", 0.0f,
                    10000.0f, 1.0f, SOLAR_OS_PARAMETER_CURVE_LINEAR,
                    SYNTH_PARAMETER_FILTER_ATTACK),
    SYNTH_PARAMETER("filter.envelope.decay", "Filter decay", "ms", 0.0f,
                    10000.0f, 1.0f, SOLAR_OS_PARAMETER_CURVE_LINEAR,
                    SYNTH_PARAMETER_FILTER_DECAY),
    SYNTH_PARAMETER("filter.envelope.sustain", "Filter sustain", "%", 0.0f,
                    100.0f, 1.0f, SOLAR_OS_PARAMETER_CURVE_LINEAR,
                    SYNTH_PARAMETER_FILTER_SUSTAIN),
    SYNTH_PARAMETER("filter.envelope.release", "Filter release", "ms", 0.0f,
                    10000.0f, 1.0f, SOLAR_OS_PARAMETER_CURVE_LINEAR,
                    SYNTH_PARAMETER_FILTER_RELEASE),
    SYNTH_PARAMETER("osc2.octave", "Oscillator 2 octave", "oct", -2.0f, 2.0f,
                    1.0f, SOLAR_OS_PARAMETER_CURVE_LINEAR,
                    SYNTH_PARAMETER_OSC2_OCTAVE),
    SYNTH_PARAMETER("osc2.detune", "Oscillator 2 detune", "cent", -100.0f,
                    100.0f, 1.0f, SOLAR_OS_PARAMETER_CURVE_LINEAR,
                    SYNTH_PARAMETER_OSC2_DETUNE),
    SYNTH_PARAMETER("osc2.mix", "Oscillator 2 mix", "%", 0.0f, 100.0f,
                    1.0f, SOLAR_OS_PARAMETER_CURVE_LINEAR,
                    SYNTH_PARAMETER_OSC2_MIX),
    SYNTH_PARAMETER("glide", "Glide", "ms", 0.0f, 2500.0f, 1.0f,
                    SOLAR_OS_PARAMETER_CURVE_LINEAR, SYNTH_PARAMETER_GLIDE),
};

#undef SYNTH_PARAMETER

static void synth_parameters_register(void) {
  synth_app.parameter_registration =
      (solar_os_parameter_registration_t)SOLAR_OS_PARAMETER_REGISTRATION_INIT;
  const esp_err_t err = solar_os_parameters_register(
      "synth", synth_parameters,
      sizeof(synth_parameters) / sizeof(synth_parameters[0]),
      &synth_app.parameter_registration);
  if (err != ESP_OK && synth_app.last_error == ESP_OK) {
    synth_app.last_error = err;
  }
}

static void synth_parameters_unregister(void) {
  if (synth_app.parameter_registration.token != 0U) {
    while (solar_os_parameters_unregister(&synth_app.parameter_registration) ==
           ESP_ERR_INVALID_STATE) vTaskDelay(1);
  }
}

static const uint16_t synth_envelope_values[] = {
    0,   5,   10,   20,   40,   80,   120,  180,  250,   350,
    500, 750, 1000, 1500, 2000, 3000, 5000, 7500, 10000,
};

static const uint16_t synth_filter_cutoff_values[] = {
    40,   60,   80,   120,  180,  250,  350,   500,   700,
    1000, 1500, 2200, 3200, 4800, 7000, 10000, 14000, 18000,
};

static const uint16_t synth_glide_values[] = {
    0, 20, 40, 80, 120, 180, 250, 350, 500, 750, 1000, 1500, 2000, 2500,
};

static const uint16_t synth_note_usages[] = {
    0x04U, /* A */
    0x1aU, /* W */
    0x16U, /* S */
    0x08U, /* E */
    0x07U, /* D */
    0x09U, /* F */
    0x17U, /* T */
    0x0aU, /* G */
    0x1cU, /* Y physical position; Z on a German keyboard */
    0x0bU, /* H */
    0x18U, /* U */
    0x0dU, /* J */
    0x0eU, /* K */
};

static const uint16_t synth_wavetable_step_counts[] = {16U, 32U, 64U};

static const char *const synth_factory_preset_names[] = {
    "ANALOG BASS",  "POLY BRASS", "SYNTH STRINGS", "DIGI E.PIANO",
    "DIGITAL BELL", "MONO LEAD",  "SEQ PLUCK",     "DREAM PAD",
};

static solar_os_synth_voice_config_t synth_default_config(void) {
  return (solar_os_synth_voice_config_t){
      .waveform = SOLAR_OS_SYNTH_WAVE_SQUARE,
      .attack_ms = SOLAR_OS_SYNTH_VOICE_DEFAULT_ATTACK_MS,
      .decay_ms = SOLAR_OS_SYNTH_VOICE_DEFAULT_DECAY_MS,
      .sustain_percent = SOLAR_OS_SYNTH_VOICE_DEFAULT_SUSTAIN_PERCENT,
      .release_ms = SOLAR_OS_SYNTH_VOICE_DEFAULT_RELEASE_MS,
      .oscillator2 =
          {
              .waveform = SOLAR_OS_SYNTH_WAVE_SQUARE,
              .octave = SOLAR_OS_SYNTH_VOICE_DEFAULT_OSCILLATOR2_OCTAVE,
              .detune_cents =
                  SOLAR_OS_SYNTH_VOICE_DEFAULT_OSCILLATOR2_DETUNE_CENTS,
              .mix_percent =
                  SOLAR_OS_SYNTH_VOICE_DEFAULT_OSCILLATOR2_MIX_PERCENT,
          },
      .filter =
          {
              .cutoff_hz = SOLAR_OS_SYNTH_VOICE_DEFAULT_FILTER_CUTOFF_HZ,
              .resonance_percent =
                  SOLAR_OS_SYNTH_VOICE_DEFAULT_FILTER_RESONANCE_PERCENT,
              .envelope_amount_percent =
                  SOLAR_OS_SYNTH_VOICE_DEFAULT_FILTER_ENVELOPE_AMOUNT_PERCENT,
              .attack_ms = SOLAR_OS_SYNTH_VOICE_DEFAULT_FILTER_ATTACK_MS,
              .decay_ms = SOLAR_OS_SYNTH_VOICE_DEFAULT_FILTER_DECAY_MS,
              .sustain_percent =
                  SOLAR_OS_SYNTH_VOICE_DEFAULT_FILTER_SUSTAIN_PERCENT,
              .release_ms = SOLAR_OS_SYNTH_VOICE_DEFAULT_FILTER_RELEASE_MS,
          },
  };
}

static solar_os_synth_voice_performance_t synth_default_performance(void) {
  return (solar_os_synth_voice_performance_t){
      .mono = SOLAR_OS_SYNTH_VOICE_DEFAULT_MONO,
      .glide_ms = SOLAR_OS_SYNTH_VOICE_DEFAULT_GLIDE_MS,
  };
}

static solar_os_synth_voice_config_t
synth_factory_preset_config(size_t index, synth_wave_baseline_t *baseline,
                            size_t *wave_steps,
                            solar_os_synth_voice_performance_t *performance) {
  solar_os_synth_voice_config_t config = synth_default_config();
  *performance = synth_default_performance();
  *baseline = SYNTH_BASE_SQUARE;
  *wave_steps = SYNTH_APP_DEFAULT_WAVE_STEPS;
  switch (index) {
  case 0:
    performance->mono = true;
    performance->glide_ms = 40U;
    config.waveform = SOLAR_OS_SYNTH_WAVE_SAW;
    config.attack_ms = 5U;
    config.decay_ms = 120U;
    config.sustain_percent = 65U;
    config.release_ms = 180U;
    config.oscillator2.waveform = SOLAR_OS_SYNTH_WAVE_SQUARE;
    config.oscillator2.octave = -1;
    config.oscillator2.mix_percent = 40U;
    config.filter.cutoff_hz = 500U;
    config.filter.resonance_percent = 20U;
    config.filter.envelope_amount_percent = 70U;
    config.filter.attack_ms = 5U;
    config.filter.decay_ms = 250U;
    config.filter.sustain_percent = 15U;
    config.filter.release_ms = 180U;
    *baseline = SYNTH_BASE_SAW;
    break;
  case 1:
    config.waveform = SOLAR_OS_SYNTH_WAVE_SAW;
    config.attack_ms = 20U;
    config.decay_ms = 350U;
    config.sustain_percent = 75U;
    config.release_ms = 350U;
    config.oscillator2.waveform = SOLAR_OS_SYNTH_WAVE_SQUARE;
    config.oscillator2.detune_cents = 7;
    config.oscillator2.mix_percent = 30U;
    config.filter.cutoff_hz = 1200U;
    config.filter.resonance_percent = 15U;
    config.filter.envelope_amount_percent = 70U;
    config.filter.attack_ms = 20U;
    config.filter.decay_ms = 500U;
    config.filter.sustain_percent = 50U;
    config.filter.release_ms = 350U;
    *baseline = SYNTH_BASE_SAW;
    break;
  case 2:
    config.waveform = SOLAR_OS_SYNTH_WAVE_SAW;
    config.attack_ms = 250U;
    config.decay_ms = 750U;
    config.sustain_percent = 85U;
    config.release_ms = 1500U;
    config.oscillator2.waveform = SOLAR_OS_SYNTH_WAVE_SAW;
    config.oscillator2.detune_cents = 12;
    config.oscillator2.mix_percent = 45U;
    config.filter.cutoff_hz = 3200U;
    config.filter.resonance_percent = 10U;
    config.filter.envelope_amount_percent = 20U;
    config.filter.attack_ms = 500U;
    config.filter.decay_ms = 1000U;
    config.filter.sustain_percent = 70U;
    config.filter.release_ms = 1500U;
    *baseline = SYNTH_BASE_SAW;
    break;
  case 3:
    config.waveform = SOLAR_OS_SYNTH_WAVE_TRIANGLE;
    config.attack_ms = 5U;
    config.decay_ms = 750U;
    config.sustain_percent = 25U;
    config.release_ms = 500U;
    config.oscillator2.waveform = SOLAR_OS_SYNTH_WAVE_SINE;
    config.oscillator2.octave = 1;
    config.oscillator2.detune_cents = 5;
    config.oscillator2.mix_percent = 30U;
    config.filter.cutoff_hz = 4800U;
    config.filter.resonance_percent = 10U;
    config.filter.envelope_amount_percent = 25U;
    config.filter.attack_ms = 5U;
    config.filter.decay_ms = 500U;
    config.filter.sustain_percent = 10U;
    config.filter.release_ms = 500U;
    *baseline = SYNTH_BASE_TRIANGLE;
    break;
  case 4:
    config.waveform = SOLAR_OS_SYNTH_WAVE_SINE;
    config.attack_ms = 0U;
    config.decay_ms = 1500U;
    config.sustain_percent = 0U;
    config.release_ms = 2000U;
    config.oscillator2.waveform = SOLAR_OS_SYNTH_WAVE_TRIANGLE;
    config.oscillator2.octave = 2;
    config.oscillator2.detune_cents = 7;
    config.oscillator2.mix_percent = 45U;
    config.filter.cutoff_hz = 10000U;
    config.filter.resonance_percent = 25U;
    config.filter.envelope_amount_percent = 10U;
    config.filter.attack_ms = 0U;
    config.filter.decay_ms = 1000U;
    config.filter.sustain_percent = 0U;
    config.filter.release_ms = 2000U;
    *baseline = SYNTH_BASE_SINE;
    break;
  case 5:
    performance->mono = true;
    performance->glide_ms = 80U;
    config.waveform = SOLAR_OS_SYNTH_WAVE_SAW;
    config.attack_ms = 5U;
    config.decay_ms = 120U;
    config.sustain_percent = 70U;
    config.release_ms = 180U;
    config.oscillator2.waveform = SOLAR_OS_SYNTH_WAVE_SQUARE;
    config.oscillator2.detune_cents = -12;
    config.oscillator2.mix_percent = 35U;
    config.filter.cutoff_hz = 2200U;
    config.filter.resonance_percent = 35U;
    config.filter.envelope_amount_percent = 40U;
    config.filter.attack_ms = 5U;
    config.filter.decay_ms = 250U;
    config.filter.sustain_percent = 30U;
    config.filter.release_ms = 180U;
    *baseline = SYNTH_BASE_SAW;
    break;
  case 6:
    config.waveform = SOLAR_OS_SYNTH_WAVE_SAW;
    config.attack_ms = 0U;
    config.decay_ms = 120U;
    config.sustain_percent = 0U;
    config.release_ms = 80U;
    config.oscillator2.waveform = SOLAR_OS_SYNTH_WAVE_SQUARE;
    config.oscillator2.octave = 1;
    config.oscillator2.mix_percent = 20U;
    config.filter.cutoff_hz = 1500U;
    config.filter.resonance_percent = 25U;
    config.filter.envelope_amount_percent = 85U;
    config.filter.attack_ms = 0U;
    config.filter.decay_ms = 180U;
    config.filter.sustain_percent = 0U;
    config.filter.release_ms = 80U;
    *baseline = SYNTH_BASE_SAW;
    break;
  case 7:
    config.waveform = SOLAR_OS_SYNTH_WAVE_SINE;
    config.attack_ms = 1000U;
    config.decay_ms = 1500U;
    config.sustain_percent = 80U;
    config.release_ms = 3000U;
    config.oscillator2.waveform = SOLAR_OS_SYNTH_WAVE_TRIANGLE;
    config.oscillator2.detune_cents = 7;
    config.oscillator2.mix_percent = 45U;
    config.filter.cutoff_hz = 2200U;
    config.filter.resonance_percent = 15U;
    config.filter.envelope_amount_percent = 30U;
    config.filter.attack_ms = 1000U;
    config.filter.decay_ms = 2000U;
    config.filter.sustain_percent = 65U;
    config.filter.release_ms = 3000U;
    *baseline = SYNTH_BASE_SINE;
    break;
  default:
    break;
  }
  return config;
}

static uint32_t synth_preset_crc32(const void *data, size_t length) {
  const uint8_t *bytes = data;
  uint32_t crc = 0xffffffffUL;
  for (size_t i = 0; i < length; i++) {
    crc ^= bytes[i];
    for (unsigned bit = 0; bit < 8U; bit++) {
      crc = (crc & 1U) != 0U ? (crc >> 1) ^ 0xedb88320UL : crc >> 1;
    }
  }
  return ~crc;
}

static bool synth_wave_steps_valid(size_t wave_steps) {
  for (size_t i = 0; i < sizeof(synth_wavetable_step_counts) /
                             sizeof(synth_wavetable_step_counts[0]);
       i++) {
    if (wave_steps == synth_wavetable_step_counts[i]) {
      return true;
    }
  }
  return false;
}

static bool
synth_preset_config_valid(const solar_os_synth_voice_config_t *config) {
  return config != NULL && config->waveform >= SOLAR_OS_SYNTH_WAVE_SQUARE &&
         config->waveform <= SOLAR_OS_SYNTH_WAVE_CUSTOM &&
         config->attack_ms <= SOLAR_OS_SYNTH_VOICE_ENVELOPE_MAX_MS &&
         config->decay_ms <= SOLAR_OS_SYNTH_VOICE_ENVELOPE_MAX_MS &&
         config->sustain_percent <= 100U &&
         config->release_ms <= SOLAR_OS_SYNTH_VOICE_ENVELOPE_MAX_MS &&
         config->oscillator2.waveform >= SOLAR_OS_SYNTH_WAVE_SQUARE &&
         config->oscillator2.waveform <= SOLAR_OS_SYNTH_WAVE_CUSTOM &&
         config->oscillator2.octave >=
             SOLAR_OS_SYNTH_VOICE_OSCILLATOR2_OCTAVE_MIN &&
         config->oscillator2.octave <=
             SOLAR_OS_SYNTH_VOICE_OSCILLATOR2_OCTAVE_MAX &&
         config->oscillator2.detune_cents >=
             SOLAR_OS_SYNTH_VOICE_OSCILLATOR2_DETUNE_MIN_CENTS &&
         config->oscillator2.detune_cents <=
             SOLAR_OS_SYNTH_VOICE_OSCILLATOR2_DETUNE_MAX_CENTS &&
         config->oscillator2.mix_percent <= 100U &&
         config->filter.cutoff_hz >=
             SOLAR_OS_SYNTH_VOICE_FILTER_CUTOFF_MIN_HZ &&
         config->filter.cutoff_hz <=
             SOLAR_OS_SYNTH_VOICE_FILTER_CUTOFF_MAX_HZ &&
         config->filter.resonance_percent <= 100U &&
         config->filter.envelope_amount_percent <= 100U &&
         config->filter.attack_ms <= SOLAR_OS_SYNTH_VOICE_ENVELOPE_MAX_MS &&
         config->filter.decay_ms <= SOLAR_OS_SYNTH_VOICE_ENVELOPE_MAX_MS &&
         config->filter.sustain_percent <= 100U &&
         config->filter.release_ms <= SOLAR_OS_SYNTH_VOICE_ENVELOPE_MAX_MS;
}

static uint16_t synth_preset_pack_performance(
    const solar_os_synth_voice_performance_t *performance) {
  return (performance->mono ? SYNTH_APP_PRESET_MONO_FLAG : 0U) |
         (performance->glide_ms & SYNTH_APP_PRESET_GLIDE_MASK);
}

static solar_os_synth_voice_performance_t
synth_preset_unpack_performance(uint16_t flags) {
  return (solar_os_synth_voice_performance_t){
      .mono = (flags & SYNTH_APP_PRESET_MONO_FLAG) != 0U,
      .glide_ms = flags & SYNTH_APP_PRESET_GLIDE_MASK,
  };
}

static bool synth_preset_performance_valid(uint16_t flags) {
  return (flags & SYNTH_APP_PRESET_GLIDE_MASK) <=
         SOLAR_OS_SYNTH_VOICE_GLIDE_MAX_MS;
}

static bool synth_preset_record_valid(const synth_preset_file_t *preset) {
  return preset != NULL && preset->magic == SYNTH_APP_PRESET_MAGIC &&
         preset->version == SYNTH_APP_PRESET_VERSION &&
         preset->size == sizeof(*preset) &&
         preset->baseline < SYNTH_BASE_COUNT &&
         synth_wave_steps_valid(preset->wave_steps) &&
         synth_preset_config_valid(&preset->config) &&
         synth_preset_performance_valid(preset->performance_flags) &&
         preset->crc32 ==
             synth_preset_crc32(preset, offsetof(synth_preset_file_t, crc32));
}

static esp_err_t synth_preset_slot_path(size_t slot, const char *suffix,
                                        char *path, size_t path_len) {
  if (slot >= SYNTH_APP_USER_PRESET_COUNT || suffix == NULL) {
    return ESP_ERR_INVALID_ARG;
  }
  char relative[SOLAR_OS_STORAGE_PATH_MAX];
  const int written =
      snprintf(relative, sizeof(relative), "%s/slot%02u.syp%s",
               SYNTH_APP_PRESET_DIRECTORY, (unsigned)(slot + 1U), suffix);
  if (written < 0 || (size_t)written >= sizeof(relative)) {
    return ESP_ERR_INVALID_SIZE;
  }
  return solar_os_storage_default_path(relative, path, path_len);
}

static esp_err_t synth_preset_read_slot(size_t slot,
                                        synth_preset_file_t *preset) {
  if (preset == NULL) {
    return ESP_ERR_INVALID_ARG;
  }
  char path[SOLAR_OS_STORAGE_PATH_MAX];
  esp_err_t err = synth_preset_slot_path(slot, "", path, sizeof(path));
  if (err != ESP_OK) {
    return err;
  }
  FILE *file = fopen(path, "rb");
  if (file == NULL) {
    return errno == ENOENT ? ESP_ERR_NOT_FOUND : ESP_FAIL;
  }
  const bool valid_size = fread(preset, sizeof(*preset), 1, file) == 1 &&
                          fgetc(file) == EOF && !ferror(file);
  if (fclose(file) != 0 || !valid_size) {
    return ESP_ERR_INVALID_SIZE;
  }
  return synth_preset_record_valid(preset) ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

static void synth_preset_scan_slots(void) {
  for (size_t slot = 0; slot < SYNTH_APP_USER_PRESET_COUNT; slot++) {
    synth_preset_file_t preset;
    const esp_err_t err = synth_preset_read_slot(slot, &preset);
    synth_app.preset_slots[slot] = err == ESP_OK ? SYNTH_PRESET_SLOT_SAVED
                                   : err == ESP_ERR_NOT_FOUND
                                       ? SYNTH_PRESET_SLOT_EMPTY
                                       : SYNTH_PRESET_SLOT_INVALID;
  }
}

static esp_err_t synth_preset_ensure_directory(void) {
  static const char *const directories[] = {
      ".solar",
      ".solar/synth",
      SYNTH_APP_PRESET_DIRECTORY,
  };
  char path[SOLAR_OS_STORAGE_PATH_MAX];
  for (size_t i = 0; i < sizeof(directories) / sizeof(directories[0]); i++) {
    esp_err_t err =
        solar_os_storage_default_path(directories[i], path, sizeof(path));
    if (err != ESP_OK) {
      return err;
    }
    if (solar_os_storage_mkdir(path) != ESP_OK && errno != EEXIST) {
      return ESP_FAIL;
    }
  }
  return ESP_OK;
}

static uint32_t synth_now_ms(void) {
  return (uint32_t)(esp_timer_get_time() / 1000ULL);
}

static const char *synth_baseline_name(synth_wave_baseline_t baseline) {
  switch (baseline) {
  case SYNTH_BASE_SQUARE:
    return "SQUARE";
  case SYNTH_BASE_TRIANGLE:
    return "TRIANGLE";
  case SYNTH_BASE_SAW:
    return "SAW";
  case SYNTH_BASE_SUPERSAW:
    return "SUPERSAW";
  case SYNTH_BASE_SINE:
    return "SINE";
  case SYNTH_BASE_FLAT:
    return "FLAT";
  default:
    return "?";
  }
}

static const char *synth_wave_short_name(solar_os_synth_waveform_t waveform) {
  switch (waveform) {
  case SOLAR_OS_SYNTH_WAVE_SQUARE:
    return "SQR";
  case SOLAR_OS_SYNTH_WAVE_TRIANGLE:
    return "TRI";
  case SOLAR_OS_SYNTH_WAVE_SAW:
    return "SAW";
  case SOLAR_OS_SYNTH_WAVE_SINE:
    return "SINE";
  case SOLAR_OS_SYNTH_WAVE_NOISE:
    return "NOISE";
  case SOLAR_OS_SYNTH_WAVE_CUSTOM:
    return "USER";
  default:
    return "?";
  }
}

static int16_t synth_baseline_sample(synth_wave_baseline_t baseline,
                                     size_t index, size_t sample_count) {
  const uint32_t phase = (uint32_t)(((uint64_t)index << 32) / sample_count);
  switch (baseline) {
  case SYNTH_BASE_SQUARE:
    return index < sample_count / 2U ? -32767 : 32767;
  case SYNTH_BASE_TRIANGLE:
    return phase < 0x80000000U
               ? (int16_t)(-32767 + (int32_t)(phase >> 15))
               : (int16_t)(32767 - (int32_t)((phase - 0x80000000U) >> 15));
  case SYNTH_BASE_SAW:
    return (int16_t)((int32_t)(phase >> 16) - 32768);
  case SYNTH_BASE_SUPERSAW: {
    static const int32_t phase_offsets[] = {
        -0x0c000000, -0x08000000, -0x04000000, 0,
        0x04000000,  0x08000000,  0x0c000000,
    };
    int32_t accumulated = 0;
    for (size_t i = 0; i < sizeof(phase_offsets) / sizeof(phase_offsets[0]);
         i++) {
      const uint32_t shifted = phase + (uint32_t)phase_offsets[i];
      accumulated += (int32_t)(shifted >> 16) - 32768;
    }
    return (int16_t)(accumulated / (int32_t)(sizeof(phase_offsets) /
                                             sizeof(phase_offsets[0])));
  }
  case SYNTH_BASE_SINE:
    return (
        int16_t)(sinf(SYNTH_APP_TWO_PI * (float)index / (float)sample_count) *
                 32767.0f);
  case SYNTH_BASE_FLAT:
  default:
    return 0;
  }
}

static int16_t synth_wavetable_interpolate(const int16_t *table,
                                           size_t sample_count,
                                           size_t phase_numerator,
                                           size_t phase_denominator) {
  const size_t scaled = phase_numerator;
  const size_t index = (scaled / phase_denominator) % sample_count;
  const size_t next = (index + 1U) % sample_count;
  const int32_t fraction = (int32_t)(scaled % phase_denominator);
  const int32_t denominator = (int32_t)phase_denominator;
  return (int16_t)(((int32_t)table[index] * (denominator - fraction) +
                    (int32_t)table[next] * fraction) /
                   denominator);
}

static uint8_t synth_wavetable_brush_max(void) {
  size_t maximum = (synth_app.wave_steps - 1U) / 2U;
  if (maximum > SYNTH_APP_BRUSH_MAX) {
    maximum = SYNTH_APP_BRUSH_MAX;
  }
  return (uint8_t)maximum;
}

static void synth_wavetable_snapshot(void) {
  memcpy(synth_app.wavetable_undo, synth_app.wavetable,
         sizeof(synth_app.wavetable));
  synth_app.baseline_undo = synth_app.baseline;
  synth_app.wave_steps_undo = synth_app.wave_steps;
  synth_app.wavetable_undo_valid = true;
}

static esp_err_t synth_wavetable_upload_values(const int16_t *wavetable,
                                               size_t wave_steps) {
  int16_t playback_table[SOLAR_OS_SYNTH_VOICE_WAVETABLE_SAMPLES];
  for (size_t i = 0; i < SOLAR_OS_SYNTH_VOICE_WAVETABLE_SAMPLES; i++) {
    playback_table[i] =
        synth_wavetable_interpolate(wavetable, wave_steps, i * wave_steps,
                                    SOLAR_OS_SYNTH_VOICE_WAVETABLE_SAMPLES);
  }
  return solar_os_synth_voice_set_wavetable(
      SYNTH_APP_OWNER, playback_table, SOLAR_OS_SYNTH_VOICE_WAVETABLE_SAMPLES);
}

static esp_err_t synth_wavetable_upload(void) {
  return synth_wavetable_upload_values(synth_app.wavetable,
                                       synth_app.wave_steps);
}

static void synth_wavetable_commit(void) {
  esp_err_t err = synth_wavetable_upload();
  if (err == ESP_OK) {
    synth_app.config.waveform = SOLAR_OS_SYNTH_WAVE_CUSTOM;
    err = solar_os_synth_voice_configure(SYNTH_APP_OWNER, &synth_app.config);
  }
  synth_app.last_error = err;
}

static void synth_wavetable_fill_values(int16_t *wavetable, size_t wave_steps,
                                        synth_wave_baseline_t baseline) {
  memset(wavetable, 0, sizeof(*wavetable) * SYNTH_APP_PRESET_WAVE_STEPS_MAX);
  int32_t peak = 0;
  for (size_t i = 0; i < wave_steps; i++) {
    wavetable[i] = synth_baseline_sample(baseline, i, wave_steps);
    int32_t magnitude = wavetable[i];
    if (magnitude < 0) {
      magnitude = -magnitude;
    }
    if (magnitude > peak) {
      peak = magnitude;
    }
  }
  if (baseline == SYNTH_BASE_SUPERSAW && peak > 0 && peak < 32767) {
    for (size_t i = 0; i < wave_steps; i++) {
      wavetable[i] = (int16_t)(((int32_t)wavetable[i] * 32767) / peak);
    }
  }
}

static void synth_wavetable_fill(synth_wave_baseline_t baseline) {
  synth_app.baseline = baseline;
  synth_wavetable_fill_values(synth_app.wavetable, synth_app.wave_steps,
                              baseline);
}

static void synth_wavetable_seed(synth_wave_baseline_t baseline,
                                 bool remember) {
  if (remember) {
    synth_wavetable_snapshot();
  }
  synth_wavetable_fill(baseline);
  synth_wavetable_commit();
}

static esp_err_t
synth_preset_apply(const solar_os_synth_voice_config_t *config,
                   const solar_os_synth_voice_performance_t *performance,
                   synth_wave_baseline_t baseline, size_t wave_steps,
                   const int16_t *wavetable) {
  if (!synth_preset_config_valid(config) || performance == NULL ||
      performance->glide_ms > SOLAR_OS_SYNTH_VOICE_GLIDE_MAX_MS ||
      baseline >= SYNTH_BASE_COUNT || !synth_wave_steps_valid(wave_steps) ||
      wavetable == NULL) {
    return ESP_ERR_INVALID_ARG;
  }
  if (synth_app.performance.mono != performance->mono) {
    synth_release_all(false);
  }
  esp_err_t err = synth_wavetable_upload_values(wavetable, wave_steps);
  if (err == ESP_OK) {
    err = solar_os_synth_voice_configure(SYNTH_APP_OWNER, config);
  }
  if (err == ESP_OK) {
    err = solar_os_synth_voice_configure_performance(SYNTH_APP_OWNER,
                                                     performance);
  }
  if (err != ESP_OK) {
    return err;
  }
  synth_app.config = *config;
  synth_app.performance = *performance;
  synth_app.baseline = baseline;
  synth_app.wave_steps = wave_steps;
  memset(synth_app.wavetable, 0, sizeof(synth_app.wavetable));
  memcpy(synth_app.wavetable, wavetable,
         wave_steps * sizeof(synth_app.wavetable[0]));
  synth_app.wave_cursor = wave_steps / 4U;
  if (synth_app.wave_brush > synth_wavetable_brush_max()) {
    synth_app.wave_brush = synth_wavetable_brush_max();
  }
  synth_app.wavetable_undo_valid = false;
  synth_app.last_error = ESP_OK;
  return ESP_OK;
}

static esp_err_t synth_preset_load_factory(size_t index) {
  if (index >= SYNTH_APP_FACTORY_PRESET_COUNT) {
    return ESP_ERR_INVALID_ARG;
  }
  synth_wave_baseline_t baseline;
  size_t wave_steps;
  solar_os_synth_voice_performance_t performance;
  const solar_os_synth_voice_config_t config =
      synth_factory_preset_config(index, &baseline, &wave_steps, &performance);
  int16_t wavetable[SYNTH_APP_PRESET_WAVE_STEPS_MAX];
  synth_wavetable_fill_values(wavetable, wave_steps, baseline);
  const esp_err_t err = synth_preset_apply(&config, &performance, baseline,
                                           wave_steps, wavetable);
  snprintf(synth_app.preset_message, sizeof(synth_app.preset_message),
           err == ESP_OK ? "loaded %s" : "load failed: %s",
           err == ESP_OK ? synth_factory_preset_names[index]
                         : esp_err_to_name(err));
  return err;
}

static esp_err_t synth_preset_load_user(size_t slot) {
  synth_preset_file_t preset;
  esp_err_t err = synth_preset_read_slot(slot, &preset);
  if (err == ESP_OK) {
    const solar_os_synth_voice_performance_t performance =
        synth_preset_unpack_performance(preset.performance_flags);
    err = synth_preset_apply(&preset.config, &performance,
                             (synth_wave_baseline_t)preset.baseline,
                             preset.wave_steps, preset.wavetable);
  }
  if (err == ESP_ERR_NOT_FOUND) {
    snprintf(synth_app.preset_message, sizeof(synth_app.preset_message),
             "user %u is empty", (unsigned)(slot + 1U));
  } else if (err == ESP_OK) {
    snprintf(synth_app.preset_message, sizeof(synth_app.preset_message),
             "loaded user %u", (unsigned)(slot + 1U));
  } else {
    snprintf(synth_app.preset_message, sizeof(synth_app.preset_message),
             "load failed: %s", esp_err_to_name(err));
  }
  synth_app.preset_slots[slot] = err == ESP_OK ? SYNTH_PRESET_SLOT_SAVED
                                 : err == ESP_ERR_NOT_FOUND
                                     ? SYNTH_PRESET_SLOT_EMPTY
                                     : SYNTH_PRESET_SLOT_INVALID;
  return err;
}

static esp_err_t synth_preset_write_user(size_t slot) {
  if (slot >= SYNTH_APP_USER_PRESET_COUNT) {
    return ESP_ERR_INVALID_ARG;
  }
  esp_err_t err = synth_preset_ensure_directory();
  if (err != ESP_OK) {
    return err;
  }
  synth_preset_file_t preset;
  memset(&preset, 0, sizeof(preset));
  preset.magic = SYNTH_APP_PRESET_MAGIC;
  preset.version = SYNTH_APP_PRESET_VERSION;
  preset.size = sizeof(preset);
  preset.config = synth_app.config;
  preset.baseline = (uint8_t)synth_app.baseline;
  preset.wave_steps = (uint8_t)synth_app.wave_steps;
  preset.performance_flags =
      synth_preset_pack_performance(&synth_app.performance);
  memcpy(preset.wavetable, synth_app.wavetable,
         synth_app.wave_steps * sizeof(preset.wavetable[0]));
  preset.crc32 =
      synth_preset_crc32(&preset, offsetof(synth_preset_file_t, crc32));

  char path[SOLAR_OS_STORAGE_PATH_MAX];
  char temporary[SOLAR_OS_STORAGE_PATH_MAX];
  char backup[SOLAR_OS_STORAGE_PATH_MAX];
  if (synth_preset_slot_path(slot, "", path, sizeof(path)) != ESP_OK ||
      synth_preset_slot_path(slot, ".tmp", temporary, sizeof(temporary)) !=
          ESP_OK ||
      synth_preset_slot_path(slot, ".bak", backup, sizeof(backup)) != ESP_OK) {
    return ESP_ERR_INVALID_SIZE;
  }
  (void)solar_os_storage_remove(temporary);
  FILE *file = fopen(temporary, "wb");
  if (file == NULL) {
    return ESP_FAIL;
  }
  const bool write_failed = fwrite(&preset, sizeof(preset), 1, file) != 1 ||
                            fflush(file) != 0 || fsync(fileno(file)) != 0;
  if (fclose(file) != 0 || write_failed) {
    (void)solar_os_storage_remove(temporary);
    return ESP_FAIL;
  }

  (void)solar_os_storage_remove(backup);
  bool had_previous = false;
  if (solar_os_storage_rename(path, backup) == ESP_OK) {
    had_previous = true;
  } else if (errno != ENOENT) {
    (void)solar_os_storage_remove(temporary);
    return ESP_FAIL;
  }
  err = solar_os_storage_rename(temporary, path);
  if (err != ESP_OK) {
    if (had_previous) {
      (void)solar_os_storage_rename(backup, path);
    }
    (void)solar_os_storage_remove(temporary);
    return err;
  }
  (void)solar_os_storage_remove(backup);
  return ESP_OK;
}

static void synth_preset_load_selected(void) {
  if (synth_app.preset_selected < SYNTH_APP_FACTORY_PRESET_COUNT) {
    (void)synth_preset_load_factory(synth_app.preset_selected);
  } else {
    (void)synth_preset_load_user(synth_app.preset_selected -
                                 SYNTH_APP_FACTORY_PRESET_COUNT);
  }
}

static void synth_select_preset_bank(bool user) {
  const size_t slot = synth_app.preset_selected % SYNTH_APP_FACTORY_PRESET_COUNT;
  synth_app.preset_selected = slot + (user ? SYNTH_APP_FACTORY_PRESET_COUNT : 0U);
}

static void synth_preset_save_selected(void) {
  if (synth_app.preset_selected < SYNTH_APP_FACTORY_PRESET_COUNT) {
    snprintf(synth_app.preset_message, sizeof(synth_app.preset_message),
             "factory presets are read-only");
    return;
  }
  const size_t slot =
      synth_app.preset_selected - SYNTH_APP_FACTORY_PRESET_COUNT;
  const esp_err_t err = synth_preset_write_user(slot);
  if (err == ESP_OK) {
    synth_app.preset_slots[slot] = SYNTH_PRESET_SLOT_SAVED;
    snprintf(synth_app.preset_message, sizeof(synth_app.preset_message),
             "saved user %u", (unsigned)(slot + 1U));
  } else {
    synth_preset_file_t existing;
    const esp_err_t read_error = synth_preset_read_slot(slot, &existing);
    synth_app.preset_slots[slot] =
        read_error == ESP_OK              ? SYNTH_PRESET_SLOT_SAVED
        : read_error == ESP_ERR_NOT_FOUND ? SYNTH_PRESET_SLOT_EMPTY
                                          : SYNTH_PRESET_SLOT_INVALID;
    snprintf(synth_app.preset_message, sizeof(synth_app.preset_message),
             "save failed: %s", esp_err_to_name(err));
  }
}

static void synth_wavetable_draw(int direction, bool large_step) {
  synth_wavetable_snapshot();
  const int32_t delta = direction * (large_step ? SYNTH_APP_WAVE_STEP_LARGE
                                                : SYNTH_APP_WAVE_STEP);
  const int radius = synth_app.wave_brush;
  const int divisor = radius + 1;
  for (int offset = -radius; offset <= radius; offset++) {
    int index = (int)synth_app.wave_cursor + offset;
    while (index < 0) {
      index += (int)synth_app.wave_steps;
    }
    index %= (int)synth_app.wave_steps;
    const int weight = divisor - (offset < 0 ? -offset : offset);
    int32_t sample = synth_app.wavetable[index] + delta * weight / divisor;
    if (sample > 32767) {
      sample = 32767;
    } else if (sample < -32767) {
      sample = -32767;
    }
    synth_app.wavetable[index] = (int16_t)sample;
  }
  synth_wavetable_commit();
}

static void synth_wavetable_smooth(void) {
  synth_wavetable_snapshot();
  for (size_t i = 0; i < synth_app.wave_steps; i++) {
    const size_t previous =
        (i + synth_app.wave_steps - 1U) % synth_app.wave_steps;
    const size_t next = (i + 1U) % synth_app.wave_steps;
    synth_app.wavetable[i] =
        (int16_t)(((int32_t)synth_app.wavetable_undo[previous] +
                   synth_app.wavetable_undo[i] +
                   synth_app.wavetable_undo[next]) /
                  3);
  }
  synth_wavetable_commit();
}

static void synth_wavetable_normalize(void) {
  int32_t peak = 0;
  for (size_t i = 0; i < synth_app.wave_steps; i++) {
    int32_t magnitude = synth_app.wavetable[i];
    if (magnitude < 0) {
      magnitude = -magnitude;
    }
    if (magnitude > peak) {
      peak = magnitude;
    }
  }
  if (peak == 0 || peak == 32767) {
    return;
  }
  synth_wavetable_snapshot();
  for (size_t i = 0; i < synth_app.wave_steps; i++) {
    synth_app.wavetable[i] =
        (int16_t)(((int32_t)synth_app.wavetable[i] * 32767) / peak);
  }
  synth_wavetable_commit();
}

static void synth_wavetable_undo(void) {
  if (!synth_app.wavetable_undo_valid) {
    return;
  }
  for (size_t i = 0; i < SOLAR_OS_SYNTH_VOICE_WAVETABLE_SAMPLES; i++) {
    const int16_t sample = synth_app.wavetable[i];
    synth_app.wavetable[i] = synth_app.wavetable_undo[i];
    synth_app.wavetable_undo[i] = sample;
  }
  const synth_wave_baseline_t baseline = synth_app.baseline;
  synth_app.baseline = synth_app.baseline_undo;
  synth_app.baseline_undo = baseline;
  const size_t old_steps = synth_app.wave_steps;
  synth_app.wave_steps = synth_app.wave_steps_undo;
  synth_app.wave_steps_undo = old_steps;
  synth_app.wave_cursor =
      synth_app.wave_cursor * synth_app.wave_steps / old_steps;
  if (synth_app.wave_cursor >= synth_app.wave_steps) {
    synth_app.wave_cursor = synth_app.wave_steps - 1U;
  }
  const uint8_t brush_max = synth_wavetable_brush_max();
  if (synth_app.wave_brush > brush_max) {
    synth_app.wave_brush = brush_max;
  }
  synth_wavetable_commit();
}

static void synth_wavetable_cycle_steps(int direction) {
  synth_wavetable_snapshot();
  const size_t old_steps = synth_app.wave_steps_undo;
  const size_t step_count = sizeof(synth_wavetable_step_counts) /
                            sizeof(synth_wavetable_step_counts[0]);
  size_t selected = 0;
  while (selected < step_count &&
         synth_wavetable_step_counts[selected] != old_steps) {
    selected++;
  }
  if (selected == step_count) {
    selected = step_count - 1U;
  }
  const size_t new_steps =
      synth_wavetable_step_counts[(selected + (direction > 0 ? 1U : step_count - 1U)) %
                                 step_count];
  memset(synth_app.wavetable, 0, sizeof(synth_app.wavetable));
  for (size_t i = 0; i < new_steps; i++) {
    synth_app.wavetable[i] = synth_wavetable_interpolate(
        synth_app.wavetable_undo, old_steps, i * old_steps, new_steps);
  }
  synth_app.wave_steps = new_steps;
  synth_app.wave_cursor = synth_app.wave_cursor * new_steps / old_steps;
  if (synth_app.wave_cursor >= new_steps) {
    synth_app.wave_cursor = new_steps - 1U;
  }
  const uint8_t brush_max = synth_wavetable_brush_max();
  if (synth_app.wave_brush > brush_max) {
    synth_app.wave_brush = brush_max;
  }
  synth_wavetable_commit();
}

static bool synth_adjust_wave_control(synth_touch_kind_t control, int direction) {
  switch (control) {
  case SYNTH_TOUCH_WAVE_BASELINE:
    synth_wavetable_seed(
        (synth_wave_baseline_t)((synth_app.baseline + SYNTH_BASE_COUNT + direction) %
                                SYNTH_BASE_COUNT),
        true);
    return true;
  case SYNTH_TOUCH_WAVE_STEPS:
    synth_wavetable_cycle_steps(direction);
    return true;
  default:
    return false;
  }
}

static int synth_semitone_for_usage(uint16_t usage) {
  for (size_t i = 0;
       i < sizeof(synth_note_usages) / sizeof(synth_note_usages[0]); i++) {
    if (synth_note_usages[i] == usage) {
      return (int)i;
    }
  }
  return -1;
}

static int synth_semitone_for_char(uint8_t key) {
  if (key >= 'A' && key <= 'Z') {
    key = (uint8_t)(key - 'A' + 'a');
  }
  switch (key) {
  case 'a':
    return 0;
  case 'w':
    return 1;
  case 's':
    return 2;
  case 'e':
    return 3;
  case 'd':
    return 4;
  case 'f':
    return 5;
  case 't':
    return 6;
  case 'g':
    return 7;
  case 'y':
  case 'z':
    return 8;
  case 'h':
    return 9;
  case 'u':
    return 10;
  case 'j':
    return 11;
  case 'k':
    return 12;
  default:
    return -1;
  }
}

static int synth_semitone_for_key(const solar_os_input_key_event_t *key) {
  const int by_usage = synth_semitone_for_usage(key->usage);
  return by_usage >= 0 ? by_usage : synth_semitone_for_char(key->key);
}

static uint16_t synth_held_notes(void) {
  uint16_t notes = 0;
  for (size_t i = 0; i < SYNTH_APP_HELD_MAX; i++) {
    if (synth_app.held[i].active) {
      notes |= (uint16_t)(1U << synth_app.held[i].semitone);
    }
  }
  return notes;
}

static void synth_draw_wave_icon(solar_os_gfx_t *gfx, int x, int y, int width,
                                 int height, solar_os_synth_waveform_t waveform,
                                 const solar_os_synth_voice_status_t *status) {
  const int left = x;
  const int right = x + width;
  const int top = y;
  const int middle = y + height / 2;
  const int bottom = y + height;

  if (status != NULL && status->pcm_sample_count > 1U &&
      status->pcm_waveform == waveform) {
    int32_t scope_peak = (int32_t)status->pcm_peak;
    if (scope_peak < 1) {
      scope_peak = 1;
    }
    const int scope_amplitude = height > 3 ? (height / 2) - 1 : 1;
    for (size_t i = 1; i < status->pcm_sample_count; i++) {
      const int x0 = left + (int)((i - 1U) * (size_t)width /
                                  (status->pcm_sample_count - 1U));
      const int x1 =
          left + (int)(i * (size_t)width / (status->pcm_sample_count - 1U));
      const int y0 =
          middle -
          ((int32_t)status->pcm_samples[i - 1U] * scope_amplitude) / scope_peak;
      const int y1 =
          middle -
          ((int32_t)status->pcm_samples[i] * scope_amplitude) / scope_peak;
      solar_os_gfx_line(gfx, x0, y0, x1, y1);
    }
    return;
  }

  switch (waveform) {
  case SOLAR_OS_SYNTH_WAVE_SQUARE:
    solar_os_gfx_line(gfx, left, bottom, left + width / 4, bottom);
    solar_os_gfx_line(gfx, left + width / 4, bottom, left + width / 4, top);
    solar_os_gfx_line(gfx, left + width / 4, top, left + (3 * width) / 4, top);
    solar_os_gfx_line(gfx, left + (3 * width) / 4, top, left + (3 * width) / 4,
                      bottom);
    solar_os_gfx_line(gfx, left + (3 * width) / 4, bottom, right, bottom);
    break;
  case SOLAR_OS_SYNTH_WAVE_TRIANGLE:
    solar_os_gfx_line(gfx, left, middle, left + width / 4, top);
    solar_os_gfx_line(gfx, left + width / 4, top, left + (3 * width) / 4,
                      bottom);
    solar_os_gfx_line(gfx, left + (3 * width) / 4, bottom, right, middle);
    break;
  case SOLAR_OS_SYNTH_WAVE_SAW:
    solar_os_gfx_line(gfx, left, bottom, right - 1, top);
    solar_os_gfx_line(gfx, right - 1, top, right - 1, bottom);
    break;
  case SOLAR_OS_SYNTH_WAVE_SINE: {
    int previous_x = left;
    int previous_y = middle;
    for (int column = 1; column <= width; column++) {
      const int point_x = left + column;
      const int point_y =
          middle - (int)(sinf(SYNTH_APP_TWO_PI * (float)column / (float)width) *
                         (float)(height / 2));
      solar_os_gfx_line(gfx, previous_x, previous_y, point_x, point_y);
      previous_x = point_x;
      previous_y = point_y;
    }
    break;
  }
  case SOLAR_OS_SYNTH_WAVE_CUSTOM:
    for (int column = 1; column <= width; column++) {
      const int16_t previous = synth_wavetable_interpolate(
          synth_app.wavetable, synth_app.wave_steps,
          (size_t)(column - 1) * synth_app.wave_steps, (size_t)width);
      const int16_t current = synth_wavetable_interpolate(
          synth_app.wavetable, synth_app.wave_steps,
          (size_t)column * synth_app.wave_steps, (size_t)width);
      const int y0 = middle - (int32_t)previous * height / (2 * 32767);
      const int y1 = middle - (int32_t)current * height / (2 * 32767);
      solar_os_gfx_line(gfx, left + column - 1, y0, left + column, y1);
    }
    break;
  case SOLAR_OS_SYNTH_WAVE_NOISE: {
    const int points[] = {middle,  top,        bottom, middle - 4, bottom,
                          top + 3, middle + 2, top,    bottom};
    const size_t count = sizeof(points) / sizeof(points[0]);
    for (size_t i = 1; i < count; i++) {
      const int x0 = left + (int)((i - 1) * (size_t)width / (count - 1));
      const int x1 = left + (int)(i * (size_t)width / (count - 1));
      solar_os_gfx_line(gfx, x0, points[i - 1], x1, points[i]);
    }
    break;
  }
  default:
    break;
  }
}

static size_t synth_envelope_value_index(uint32_t value) {
  size_t best = 0;
  uint32_t best_distance = UINT32_MAX;
  for (size_t i = 0;
       i < sizeof(synth_envelope_values) / sizeof(synth_envelope_values[0]);
       i++) {
    const uint32_t candidate = synth_envelope_values[i];
    const uint32_t distance =
        candidate > value ? candidate - value : value - candidate;
    if (distance < best_distance) {
      best = i;
      best_distance = distance;
    }
  }
  return best;
}

static size_t synth_filter_cutoff_value_index(uint32_t value) {
  size_t best = 0;
  uint32_t best_distance = UINT32_MAX;
  for (size_t i = 0; i < sizeof(synth_filter_cutoff_values) /
                             sizeof(synth_filter_cutoff_values[0]);
       i++) {
    const uint32_t candidate = synth_filter_cutoff_values[i];
    const uint32_t distance =
        candidate > value ? candidate - value : value - candidate;
    if (distance < best_distance) {
      best = i;
      best_distance = distance;
    }
  }
  return best;
}

static void synth_draw_knob(solar_os_gfx_t *gfx, int center_x, int center_y,
                            int radius, const char *label, const char *value,
                            unsigned position, bool selected) {
  static const int8_t indicator_x[] = {-7, -10, -10, -8, -4, 0,
                                       4,  8,   10,  10, 7};
  static const int8_t indicator_y[] = {7, 4, 0, -5, -9, -10, -9, -5, 0, 4, 7};
  if (position > 10U) {
    position = 10U;
  }

  solar_os_gfx_circle(gfx, center_x, center_y, radius);
  if (selected) {
    solar_os_gfx_circle(gfx, center_x, center_y, radius + 3);
  }
  const int scale = radius > 18 ? radius - 7 : radius / 2;
  solar_os_gfx_line(gfx, center_x, center_y,
                    center_x + indicator_x[position] * scale / 10,
                    center_y + indicator_y[position] * scale / 10);

  solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_BOLD_12);
  const int label_x = center_x - (int)solar_os_gfx_text_width(gfx, label) / 2;
  solar_os_gfx_text(gfx, label_x, center_y + radius + 15, label);
  solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_MONO_12);
  const int value_x = center_x - (int)solar_os_gfx_text_width(gfx, value) / 2;
  solar_os_gfx_text(gfx, value_x, center_y + radius + 29, value);
}

static void synth_draw_envelope(solar_os_gfx_t *gfx, int x, int y, int width,
                                int height, const char *title,
                                uint32_t attack_ms, uint32_t decay_ms,
                                uint8_t sustain_percent, uint32_t release_ms) {
  const int left = x + 10;
  const int right = x + width - 10;
  const int top = y + 23;
  const int bottom = y + height - 8;
  const int graph_width = right - left;
  const int graph_height = bottom - top;
  const uint32_t attack_weight =
      (uint32_t)synth_envelope_value_index(attack_ms) + 1U;
  const uint32_t decay_weight =
      (uint32_t)synth_envelope_value_index(decay_ms) + 1U;
  const uint32_t sustain_weight = 8U;
  const uint32_t release_weight =
      (uint32_t)synth_envelope_value_index(release_ms) + 1U;
  const uint32_t total_weight =
      attack_weight + decay_weight + sustain_weight + release_weight;
  const int attack_x =
      left + (int)((uint32_t)graph_width * attack_weight / total_weight);
  const int decay_x =
      left + (int)((uint32_t)graph_width * (attack_weight + decay_weight) /
                   total_weight);
  const int sustain_x =
      left +
      (int)((uint32_t)graph_width *
            (attack_weight + decay_weight + sustain_weight) / total_weight);
  const int sustain_y = bottom - graph_height * (int)sustain_percent / 100;

  solar_os_gfx_rect(gfx, x, y, width, height);
  solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_BOLD_12);
  solar_os_gfx_text(gfx, x + 8, y + 16, title);
  solar_os_gfx_line(gfx, left, bottom, attack_x, top);
  solar_os_gfx_line(gfx, attack_x, top, decay_x, sustain_y);
  solar_os_gfx_line(gfx, decay_x, sustain_y, sustain_x, sustain_y);
  solar_os_gfx_line(gfx, sustain_x, sustain_y, right, bottom);
}

static void synth_draw_volume_button(solar_os_gfx_t *gfx, int x, int y,
                                     int width, int height, bool selected) {
  char value[12];
  snprintf(value, sizeof(value), "%u%%", (unsigned)synth_app.volume);
  solar_os_gfx_rect(gfx, x, y, width, height);
  if (selected) {
    solar_os_gfx_rect(gfx, x + 3, y + 3, width - 6, height - 6);
  }
  solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_BOLD_12);
  int text_x = x + (width - (int)solar_os_gfx_text_width(gfx, "VOLUME")) / 2;
  solar_os_gfx_text(gfx, text_x, y + height / 2 - 6, "VOLUME");
  solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_MONO_12);
  text_x = x + (width - (int)solar_os_gfx_text_width(gfx, value)) / 2;
  solar_os_gfx_text(gfx, text_x, y + height / 2 + 12, value);
}

static void synth_draw_piano(solar_os_gfx_t *gfx, int x, int y, int width,
                             int height, uint16_t notes, uint16_t dirty_notes) {
  static const uint8_t white_semitones[] = {0, 2, 4, 5, 7, 9, 11, 12};
  static const char *const white_labels[] = {"A", "S", "D", "F",
                                             "G", "H", "J", "K"};
  static const int8_t black_after_white[] = {0, 1, -1, 2, 3, 4, -1};
  static const uint8_t black_semitones[] = {1, 3, 6, 8, 10};
  static const char *const black_labels[] = {"W", "E", "T", "Y/Z", "U"};
  const int white_width = width / 8;

  solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_MONO_12);
  for (size_t i = 0; i < 8; i++) {
    const unsigned note = 1U << white_semitones[i];
    if ((dirty_notes & note) == 0U)
      continue;
    const int key_x = x + (int)i * width / 8;
    const int key_width = x + (int)(i + 1U) * width / 8 - key_x;
    solar_os_gfx_set_color(gfx, (notes & note) ? SOLAR_OS_GFX_COLOR_LIGHT
                                               : SOLAR_OS_GFX_COLOR_WHITE);
    solar_os_gfx_fill_rect(gfx, key_x + 1, y + 1, key_width - 1, height - 1);
    solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_BLACK);
    solar_os_gfx_rect(gfx, key_x, y, key_width, height);
  }

  for (size_t i = 0; i < sizeof(black_after_white); i++) {
    if (black_after_white[i] < 0) {
      continue;
    }
    const int black_index = black_after_white[i];
    const unsigned note = 1U << black_semitones[black_index];
    /* A white key redraw can overwrite the black key that overlaps it. */
    const unsigned overlapping = (1U << white_semitones[i]) |
                                 (1U << white_semitones[i + 1U]);
    if ((dirty_notes & (note | overlapping)) == 0U)
      continue;
    const int key_x = x + ((int)i + 1) * width / 8 - white_width / 4;
    const int key_width = white_width / 2;
    const int key_height = (height * 3) / 5;
    const bool held = (notes & note) != 0U;
    solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_BLACK);
    solar_os_gfx_fill_rect(gfx, key_x, y, key_width, key_height);
    if (held) {
      solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_WHITE);
      solar_os_gfx_fill_rect(gfx, key_x + 3, y + 3, key_width - 6,
                             key_height - 6);
      solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_BLACK);
      solar_os_gfx_rect(gfx, key_x + 3, y + 3, key_width - 6, key_height - 6);
    }
    solar_os_gfx_set_color(gfx, held ? SOLAR_OS_GFX_COLOR_BLACK
                                     : SOLAR_OS_GFX_COLOR_WHITE);
    const char *label = black_labels[black_index];
    const int label_x =
        key_x + (key_width - (int)solar_os_gfx_text_width(gfx, label)) / 2;
    solar_os_gfx_text(gfx, label_x, y + key_height - 5, label);
  }

  solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_BLACK);
  solar_os_gfx_set_font(
      gfx, height >= 90 && white_width >= 40   ? SOLAR_OS_GFX_FONT_MONO_16
           : height >= 70 && white_width >= 32 ? SOLAR_OS_GFX_FONT_MONO_14
                                               : SOLAR_OS_GFX_FONT_MONO_12);
  for (size_t i = 0; i < 8; i++) {
    if ((dirty_notes & (1U << white_semitones[i])) == 0U)
      continue;
    const int key_x = x + (int)i * width / 8;
    const int key_width = x + (int)(i + 1U) * width / 8 - key_x;
    const char *label = white_labels[i];
    const int label_x =
        key_x + (key_width - (int)solar_os_gfx_text_width(gfx, label)) / 2;
    solar_os_gfx_text(gfx, label_x, y + height - 5, label);
  }
}

static int synth_bottom_height(int height) {
  const int preferred = height < 220 ? 36 : height / 4;
  return preferred > 144 ? 144 : preferred;
}

static int synth_editor_bottom(int height) {
  return height - synth_bottom_height(height) - 12;
}

static int synth_play_graph_height(int height) {
  const int preferred = (synth_editor_bottom(height) - 35) * 9 / 20;
  const int control_height = 2 * 10 + 30 + 4;
  const int available = synth_editor_bottom(height) - 35 - 8 - control_height;
  return available < preferred ? (available < 44 ? 44 : available) : preferred;
}

static bool synth_tab_button_rect(int width, int height, unsigned tab,
                                  solar_os_display_rect_t *rect) {
  if (tab >= SYNTH_APP_TAB_BUTTON_COUNT || width < 240 || height < 200 || rect == NULL) {
    return false;
  }
  const int columns = width >= 560 ? SYNTH_APP_TAB_BUTTON_COUNT : 4;
  const int rows = (SYNTH_APP_TAB_BUTTON_COUNT + columns - 1) / columns;
  const int row = (int)tab / columns;
  const int column = (int)tab % columns;
  const int count = SYNTH_APP_TAB_BUTTON_COUNT - row * columns < columns
                        ? SYNTH_APP_TAB_BUTTON_COUNT - row * columns
                        : columns;
  const int top = height - synth_bottom_height(height) - 6;
  const int span = width - 2 * SYNTH_APP_TAB_SIDE_INSET;
  const int left = SYNTH_APP_TAB_SIDE_INSET + column * span / count;
  const int right = SYNTH_APP_TAB_SIDE_INSET + (column + 1) * span / count;
  const int y = top + row * synth_bottom_height(height) / rows;
  const int bottom = top + (row + 1) * synth_bottom_height(height) / rows;
  *rect = (solar_os_display_rect_t){left, y, right - left - 3, bottom - y - 3};
  /* The last column and row reach the same edges as the piano. */
  if (column == count - 1)
    rect->width += 3;
  if (row == rows - 1)
    rect->height += 3;
  return true;
}

static int synth_tab_at(int width, int height, int x, int y) {
  for (unsigned tab = 0; tab < SYNTH_APP_TAB_BUTTON_COUNT; tab++) {
    solar_os_display_rect_t rect;
    if (synth_tab_button_rect(width, height, tab, &rect) && x >= rect.x &&
        x < rect.x + rect.width && y >= rect.y && y < rect.y + rect.height)
      return (int)tab;
  }
  return -1;
}

static int synth_piano_note_at(int width, int height, int x, int y) {
  if (width < 240 || height < 200)
    return -1;
  const int span = width - 12;
  const int top = height - synth_bottom_height(height) - 6;
  if (x < 6 || x >= width - 6 || y < top || y >= height - 6)
    return -1;
  if (y < top + synth_bottom_height(height) * 3 / 5) {
    static const int8_t black_after[] = {1, 3, -1, 6, 8, 10, -1};
    for (int i = 0; i < 7; i++) {
      const int left = 6 + (i + 1) * span / 8 - (span / 8) / 4;
      if (black_after[i] >= 0 && x >= left && x < left + (span / 8) / 2)
        return black_after[i];
    }
  }
  static const uint8_t white[] = {0, 2, 4, 5, 7, 9, 11, 12};
  for (int i = 0; i < 8; i++)
    if (x < 6 + (i + 1) * span / 8)
      return white[i];
  return -1;
}

static const char *synth_tab_name(synth_tab_t tab) {
  static const char *const names[] = {"Play",  "Filter",  "Wave", "Osc 2",
                                      "Perform", "Presets", "Scope"};
  return tab < SYNTH_TAB_COUNT ? names[tab] : "";
}

static solar_os_gfx_font_t synth_tab_button_font(int width) {
  return width >= 400 ? SOLAR_OS_GFX_FONT_BOLD_16 : SOLAR_OS_GFX_FONT_MONO_12;
}

static void synth_draw_button(solar_os_gfx_t *gfx, solar_os_display_rect_t rect,
                              const char *label, bool selected) {
  solar_os_gfx_set_color(gfx, selected ? SOLAR_OS_GFX_COLOR_BLACK
                                       : SOLAR_OS_GFX_COLOR_WHITE);
  solar_os_gfx_fill_rect(gfx, rect.x, rect.y, rect.width, rect.height);
  solar_os_gfx_set_color(gfx, selected ? SOLAR_OS_GFX_COLOR_WHITE
                                       : SOLAR_OS_GFX_COLOR_BLACK);
  solar_os_gfx_rect(gfx, rect.x, rect.y, rect.width, rect.height);
  solar_os_gfx_text(
      gfx, rect.x + (rect.width - (int)solar_os_gfx_text_width(gfx, label)) / 2,
      rect.y + rect.height / 2 + 4, label);
  solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_BLACK);
}

static void synth_draw_bottom(solar_os_gfx_t *gfx, int width, int height,
                              uint16_t notes, uint16_t dirty_notes) {
  if (synth_app.keyboard_visible) {
    synth_draw_piano(gfx, 6, height - synth_bottom_height(height) - 6,
                     width - 12, synth_bottom_height(height), notes, dirty_notes);
    return;
  }
  for (unsigned tab = 0; tab < SYNTH_APP_TAB_BUTTON_COUNT; tab++) {
    solar_os_display_rect_t rect;
    if (!synth_tab_button_rect(width, height, tab, &rect))
      continue;
    solar_os_gfx_set_font(gfx, synth_tab_button_font(width));
    char label[24];
    snprintf(label, sizeof(label), "%u %s", (unsigned)tab + 1U,
             tab == SYNTH_TAB_COUNT ? "Keys" : synth_tab_name((synth_tab_t)tab));
    if ((int)solar_os_gfx_text_width(gfx, label) > rect.width - 8) {
      static const char *const short_names[] = {"Play", "Filt", "Wave", "Osc2",
                                                "Perf", "Pres", "Scope", "Keys"};
      solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_MONO_12);
      snprintf(label, sizeof(label), "%u %s", (unsigned)tab + 1U,
               short_names[tab]);
    }
    synth_draw_button(gfx, rect, label, tab < SYNTH_TAB_COUNT && synth_app.tab == tab);
  }
}

static solar_os_display_rect_t synth_panel_toggle_rect(int width, int height) {
  solar_os_display_rect_t rect = {0};
  if (synth_tab_button_rect(width, height, SYNTH_TAB_COUNT, &rect)) {
    rect.y = 1;
    rect.height = SYNTH_APP_HEADER_HEIGHT - 2;
  }
  return rect;
}

static void synth_draw_header(solar_os_gfx_t *gfx,
                              const solar_os_synth_voice_status_t *status) {
  const int width = (int)solar_os_gfx_width(gfx);
  solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_BLACK);
  solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_BOLD_16);
  solar_os_gfx_text(gfx, 6, 18, "SYNTH");

  solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_MONO_12);
  char title[24];
  snprintf(title, sizeof(title), "%u %s", (unsigned)synth_app.tab + 1U,
           synth_tab_name(synth_app.tab));
  solar_os_gfx_text(gfx, 62, 17, title);

  const esp_err_t display_error = synth_app.last_error != ESP_OK
                                      ? synth_app.last_error
                                      : status->last_error;
  const solar_os_display_rect_t toggle = synth_panel_toggle_rect(
      width, (int)solar_os_gfx_height(gfx));
  if (display_error != ESP_OK) {
    char header[64];
    snprintf(header, sizeof(header), "audio: %s",
             esp_err_to_name(display_error));
    const int available = toggle.x - 12;
    size_t length = strlen(header);
    while ((int)solar_os_gfx_text_width(gfx, header) > available && length > 0)
      header[--length] = '\0';
    solar_os_gfx_text(gfx, 6, 31, header);
  }
  solar_os_gfx_set_font(gfx, synth_tab_button_font(width));
  const char *label = synth_app.keyboard_visible ? "Tabs" : "Keys";
  synth_draw_button(gfx, toggle, label, synth_app.keyboard_visible);
}

static void synth_draw_wave_editor(solar_os_gfx_t *gfx, int width, int height) {
  const int graph_x = 6;
  const int graph_y = 34;
  const int graph_width = width - 12;
  const int editor_bottom = synth_editor_bottom(height);
  int graph_height = editor_bottom - graph_y - 22;
  if (graph_height < 80) {
    graph_height = 80;
  }
  const int left = graph_x + 8;
  const int right = graph_x + graph_width - 8;
  const int top = graph_y + 27;
  const int bottom = graph_y + graph_height - 10;
  const int middle = (top + bottom) / 2;
  const int amplitude = (bottom - top) / 2;

  solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_BLACK);
  solar_os_gfx_rect(gfx, graph_x, graph_y, graph_width, graph_height);
  solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_BOLD_12);
  solar_os_gfx_text(gfx, graph_x + 8, graph_y + 17, "WAVETABLE");
  solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_MONO_12);
  char graph_status[48];
  const int base_x = graph_x + graph_width - 162;
  const int steps_x = graph_x + graph_width - 68;
  const solar_os_display_rect_t baseline = {base_x, graph_y + 4, 90, 21};
  const solar_os_display_rect_t steps = {steps_x, graph_y + 4, 62, 21};
  synth_draw_button(gfx, baseline, synth_baseline_name(synth_app.baseline),
                    synth_app.wave_selected == SYNTH_TOUCH_WAVE_BASELINE);
  snprintf(graph_status, sizeof(graph_status), "%u pts",
           (unsigned)synth_app.wave_steps);
  synth_draw_button(gfx, steps, graph_status,
                    synth_app.wave_selected == SYNTH_TOUCH_WAVE_STEPS);
  synth_add_touch_target(baseline.x, baseline.y, baseline.width, baseline.height,
                         SYNTH_TOUCH_WAVE_BASELINE, 0);
  synth_add_touch_target(steps.x, steps.y, steps.width, steps.height,
                         SYNTH_TOUCH_WAVE_STEPS, 0);
  synth_add_touch_target(left, top, right - left + 1, bottom - top + 1,
                         SYNTH_TOUCH_WAVE_GRAPH, 0);
  solar_os_gfx_line(gfx, left, middle, right, middle);

  int previous_x = left;
  int previous_y = middle - (int32_t)synth_app.wavetable[0] * amplitude / 32767;
  for (size_t i = 1; i <= synth_app.wave_steps; i++) {
    const int x =
        left + (int)(i * (size_t)(right - left) / synth_app.wave_steps);
    const int y =
        middle - (int32_t)synth_app.wavetable[i % synth_app.wave_steps] *
                     amplitude / 32767;
    solar_os_gfx_line(gfx, previous_x, previous_y, x, y);
    previous_x = x;
    previous_y = y;
  }
  if (synth_app.wave_steps <= 64U) {
    for (size_t i = 0; i < synth_app.wave_steps; i++) {
      const int x =
          left + (int)(i * (size_t)(right - left) / synth_app.wave_steps);
      const int y =
          middle - (int32_t)synth_app.wavetable[i] * amplitude / 32767;
      solar_os_gfx_fill_rect(gfx, x - 1, y - 1, 3, 3);
    }
  }

  const int cursor_x =
      left + (int)(synth_app.wave_cursor * (size_t)(right - left) /
                   synth_app.wave_steps);
  const int cursor_y =
      middle -
      (int32_t)synth_app.wavetable[synth_app.wave_cursor] * amplitude / 32767;
  solar_os_gfx_line(gfx, cursor_x, top, cursor_x, bottom);
  solar_os_gfx_fill_rect(gfx, cursor_x - 2, cursor_y - 2, 5, 5);

  solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_MONO_12);
  char editor_status[64];
  snprintf(editor_status, sizeof(editor_status), "%03u/%u %+6d b%u",
           (unsigned)synth_app.wave_cursor, (unsigned)synth_app.wave_steps,
           (int)synth_app.wavetable[synth_app.wave_cursor],
           (unsigned)synth_app.wave_brush);
  solar_os_gfx_text(gfx, 6, editor_bottom - 8, editor_status);
}

static void synth_draw_filter_response(solar_os_gfx_t *gfx, int x, int y,
                                       int width, int height) {
  const int left = x + 8;
  const int right = x + width - 8;
  const int top = y + 23;
  const int bottom = y + height - 8;
  const float cutoff = (float)synth_app.config.filter.cutoff_hz;
  const float resonance =
      (float)synth_app.config.filter.resonance_percent / 100.0f;
  const float quality = 0.5f + 9.5f * resonance * resonance;
  const float minimum_log =
      log10f((float)SOLAR_OS_SYNTH_VOICE_FILTER_CUTOFF_MIN_HZ);
  const float maximum_log =
      log10f((float)SOLAR_OS_SYNTH_VOICE_FILTER_CUTOFF_MAX_HZ);

  solar_os_gfx_rect(gfx, x, y, width, height);
  solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_BOLD_12);
  solar_os_gfx_text(gfx, x + 8, y + 16, "LOW-PASS");
  solar_os_gfx_line(gfx, left, bottom, right, bottom);

  int previous_x = left;
  int previous_y = top;
  for (int column = 0; column <= right - left; column++) {
    const float position = (float)column / (float)(right - left);
    const float frequency =
        powf(10.0f, minimum_log + position * (maximum_log - minimum_log));
    const float ratio = frequency / cutoff;
    const float squared = ratio * ratio;
    const float denominator = sqrtf((1.0f - squared) * (1.0f - squared) +
                                    squared / (quality * quality));
    const float magnitude = denominator > 0.0001f ? 1.0f / denominator : 10.0f;
    float db = 20.0f * log10f(magnitude);
    if (db > 12.0f) {
      db = 12.0f;
    } else if (db < -48.0f) {
      db = -48.0f;
    }
    const int point_x = left + column;
    const int point_y =
        top + (int)((12.0f - db) * (float)(bottom - top) / 60.0f);
    if (column > 0) {
      solar_os_gfx_line(gfx, previous_x, previous_y, point_x, point_y);
    }
    previous_x = point_x;
    previous_y = point_y;
  }
}

static void synth_format_frequency(char *value, size_t value_size,
                                   uint32_t frequency_hz) {
  if (frequency_hz >= 1000U && frequency_hz % 1000U == 0U) {
    snprintf(value, value_size, "%uk", (unsigned)(frequency_hz / 1000U));
  } else if (frequency_hz >= 1000U) {
    snprintf(value, value_size, "%.1fk", (double)frequency_hz / 1000.0);
  } else {
    snprintf(value, value_size, "%u", (unsigned)frequency_hz);
  }
}

static void synth_draw_filter_editor(solar_os_gfx_t *gfx, int width,
                                     int height) {
  const int graphs_top = 35;
  const int graphs_height = synth_play_graph_height(height);
  const int gap = 6;
  const int graph_width = (width - 18) / 2;
  synth_draw_filter_response(gfx, 6, graphs_top, graph_width, graphs_height);
  synth_add_touch_target(6, graphs_top, graph_width, graphs_height,
                         SYNTH_TOUCH_FILTER, SYNTH_FILTER_CONTROL_CUTOFF);
  synth_draw_envelope(
      gfx, 12 + graph_width, graphs_top, width - graph_width - 18,
      graphs_height, "FILTER ENV", synth_app.config.filter.attack_ms,
      synth_app.config.filter.decay_ms, synth_app.config.filter.sustain_percent,
      synth_app.config.filter.release_ms);
  for (unsigned i = 0; i < 4; i++) {
    const int x = 12 + graph_width + (int)i * (width - graph_width - 18) / 4;
    synth_add_touch_target(x, graphs_top, (width - graph_width - 18) / 4,
                           graphs_height, SYNTH_TOUCH_FILTER,
                           SYNTH_FILTER_CONTROL_ATTACK + i);
  }

  const int editor_bottom = synth_editor_bottom(height);
  const int controls_top = graphs_top + graphs_height + gap;
  const int knob_cell = (width - 12) / SYNTH_FILTER_CONTROL_COUNT;
  int knob_radius = knob_cell / 3;
  const int maximum_radius = (editor_bottom - controls_top - 32) / 2;
  if (knob_radius > maximum_radius) {
    knob_radius = maximum_radius;
  } else if (knob_radius < 10) {
    knob_radius = 10;
  }
  const int knob_y = controls_top + (editor_bottom - controls_top - 29) / 2;
  const char *const labels[] = {"CUT", "RES", "ENV", "A", "D", "S", "R"};
  const uint32_t values[] = {
      synth_app.config.filter.cutoff_hz,
      synth_app.config.filter.resonance_percent,
      synth_app.config.filter.envelope_amount_percent,
      synth_app.config.filter.attack_ms,
      synth_app.config.filter.decay_ms,
      synth_app.config.filter.sustain_percent,
      synth_app.config.filter.release_ms,
  };
  for (size_t i = 0; i < SYNTH_FILTER_CONTROL_COUNT; i++) {
    char value[12];
    unsigned position;
    if (i == SYNTH_FILTER_CONTROL_CUTOFF) {
      synth_format_frequency(value, sizeof(value), values[i]);
      const size_t index = synth_filter_cutoff_value_index(values[i]);
      position = (unsigned)(index * 10U /
                            ((sizeof(synth_filter_cutoff_values) /
                              sizeof(synth_filter_cutoff_values[0])) -
                             1U));
    } else if (i == SYNTH_FILTER_CONTROL_RESONANCE ||
               i == SYNTH_FILTER_CONTROL_AMOUNT ||
               i == SYNTH_FILTER_CONTROL_SUSTAIN) {
      snprintf(value, sizeof(value), "%u%%", (unsigned)values[i]);
      position = (unsigned)values[i] / 10U;
    } else {
      snprintf(value, sizeof(value), "%ums", (unsigned)values[i]);
      const size_t index = synth_envelope_value_index(values[i]);
      position = (unsigned)(index * 10U /
                            ((sizeof(synth_envelope_values) /
                              sizeof(synth_envelope_values[0])) -
                             1U));
    }
    synth_draw_knob(gfx, 6 + (int)i * knob_cell + knob_cell / 2, knob_y,
                    knob_radius, labels[i], value, position,
                    synth_app.filter_selected == (synth_filter_control_t)i);
    synth_add_touch_target(6 + (int)i * knob_cell, controls_top, knob_cell,
                           editor_bottom - controls_top, SYNTH_TOUCH_FILTER, i);
  }
}

static void synth_draw_oscillator_panel(solar_os_gfx_t *gfx, int x, int y,
                                        int width, int height,
                                        const char *title,
                                        solar_os_synth_waveform_t waveform,
                                        bool selected) {
  solar_os_gfx_rect(gfx, x, y, width, height);
  if (selected) {
    solar_os_gfx_rect(gfx, x + 3, y + 3, width - 6, height - 6);
  }
  solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_BOLD_12);
  solar_os_gfx_text(gfx, x + 8, y + 16, title);
  synth_draw_wave_icon(gfx, x + 10, y + 24, width - 20, height - 43, waveform,
                       NULL);
  solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_MONO_12);
  solar_os_gfx_text(gfx, x + 8, y + height - 6,
                    synth_wave_short_name(waveform));
}

static void synth_draw_oscillator2_editor(solar_os_gfx_t *gfx, int width,
                                          int height) {
  const bool compact = height < 280;
  const int graphs_top = 35;
  const int graphs_height = synth_play_graph_height(height);
  const int graph_gap = 6;
  const int graph_width = (width - 18) / 2;
  synth_draw_oscillator_panel(gfx, 6, graphs_top, graph_width, graphs_height,
                              "OSC1", synth_app.config.waveform,
                              synth_app.pointer_target.kind ==
                                  SYNTH_TOUCH_PLAY);
  synth_add_touch_target(6, graphs_top, graph_width, graphs_height,
                         SYNTH_TOUCH_PLAY, SYNTH_CONTROL_WAVE);
  synth_draw_oscillator_panel(
      gfx, 12 + graph_width, graphs_top, width - graph_width - 18,
      graphs_height, "OSC2", synth_app.config.oscillator2.waveform,
      synth_app.pointer_target.kind != SYNTH_TOUCH_PLAY &&
          synth_app.oscillator2_selected == SYNTH_OSCILLATOR2_CONTROL_WAVE);
  synth_add_touch_target(12 + graph_width, graphs_top, width - graph_width - 18,
                         graphs_height, SYNTH_TOUCH_OSCILLATOR2,
                         SYNTH_OSCILLATOR2_CONTROL_WAVE);

  const int editor_bottom = synth_editor_bottom(height);
  const int controls_top = graphs_top + graphs_height + graph_gap;
  const int knob_cell = (width - 12) / SYNTH_OSCILLATOR2_CONTROL_COUNT;
  int knob_radius = knob_cell / 4;
  const int maximum_radius = (editor_bottom - controls_top - 32) / 2;
  const int minimum_radius = compact ? 10 : 11;
  if (knob_radius > maximum_radius) {
    knob_radius = maximum_radius;
  } else if (knob_radius < minimum_radius) {
    knob_radius = minimum_radius;
  }
  const int knob_y = controls_top + (editor_bottom - controls_top - 29) / 2;
  const char *const labels[] = {"WAVE", "OCT", "FINE", "MIX"};
  char values[SYNTH_OSCILLATOR2_CONTROL_COUNT][12];
  snprintf(values[SYNTH_OSCILLATOR2_CONTROL_WAVE],
           sizeof(values[SYNTH_OSCILLATOR2_CONTROL_WAVE]), "%s",
           synth_wave_short_name(synth_app.config.oscillator2.waveform));
  snprintf(values[SYNTH_OSCILLATOR2_CONTROL_OCTAVE],
           sizeof(values[SYNTH_OSCILLATOR2_CONTROL_OCTAVE]), "%+d",
           (int)synth_app.config.oscillator2.octave);
  snprintf(values[SYNTH_OSCILLATOR2_CONTROL_DETUNE],
           sizeof(values[SYNTH_OSCILLATOR2_CONTROL_DETUNE]), "%+dc",
           (int)synth_app.config.oscillator2.detune_cents);
  snprintf(values[SYNTH_OSCILLATOR2_CONTROL_MIX],
           sizeof(values[SYNTH_OSCILLATOR2_CONTROL_MIX]), "%u%%",
           (unsigned)synth_app.config.oscillator2.mix_percent);
  const unsigned positions[] = {
      (unsigned)synth_app.config.oscillator2.waveform * 10U /
          SOLAR_OS_SYNTH_WAVE_CUSTOM,
      (unsigned)(synth_app.config.oscillator2.octave -
                 SOLAR_OS_SYNTH_VOICE_OSCILLATOR2_OCTAVE_MIN) *
          10U /
          (SOLAR_OS_SYNTH_VOICE_OSCILLATOR2_OCTAVE_MAX -
           SOLAR_OS_SYNTH_VOICE_OSCILLATOR2_OCTAVE_MIN),
      (unsigned)(synth_app.config.oscillator2.detune_cents -
                 SOLAR_OS_SYNTH_VOICE_OSCILLATOR2_DETUNE_MIN_CENTS) *
          10U /
          (SOLAR_OS_SYNTH_VOICE_OSCILLATOR2_DETUNE_MAX_CENTS -
           SOLAR_OS_SYNTH_VOICE_OSCILLATOR2_DETUNE_MIN_CENTS),
      synth_app.config.oscillator2.mix_percent / 10U,
  };
  for (size_t i = 0; i < SYNTH_OSCILLATOR2_CONTROL_COUNT; i++) {
    synth_draw_knob(gfx, 6 + (int)i * knob_cell + knob_cell / 2, knob_y,
                    knob_radius, labels[i], values[i], positions[i],
                    synth_app.pointer_target.kind != SYNTH_TOUCH_PLAY &&
                        synth_app.oscillator2_selected ==
                            (synth_oscillator2_control_t)i);
    synth_add_touch_target(6 + (int)i * knob_cell, controls_top, knob_cell,
                           editor_bottom - controls_top,
                           SYNTH_TOUCH_OSCILLATOR2, i);
  }
}

static solar_os_display_rect_t synth_preset_button_rect(
    int width, int height, int row, int column) {
  const int gap = 3;
  const int inset = SYNTH_APP_TAB_SIDE_INSET;
  const int top = SYNTH_APP_HEADER_HEIGHT + 2;
  const int bottom = synth_editor_bottom(height) - 15;
  const int rows = 2 + SYNTH_APP_FACTORY_PRESET_COUNT / 2;
  const int span_x = width - 2 * inset + gap;
  const int span_y = bottom - top + gap;
  const int x = inset + column * span_x / 2;
  const int y = top + row * span_y / rows;
  return (solar_os_display_rect_t){
      x, y, inset + (column + 1) * span_x / 2 - gap - x,
      top + (row + 1) * span_y / rows - gap - y};
}

static void synth_draw_preset_editor(solar_os_gfx_t *gfx, int width, int height) {
  const bool user = synth_app.preset_selected >= SYNTH_APP_FACTORY_PRESET_COUNT;
  const size_t bank_start = user ? SYNTH_APP_FACTORY_PRESET_COUNT : 0U;
  const size_t count = user ? SYNTH_APP_USER_PRESET_COUNT
                            : SYNTH_APP_FACTORY_PRESET_COUNT;
  solar_os_gfx_set_font(gfx, synth_tab_button_font(width));
  for (int bank = 0; bank < 2; bank++) {
    const solar_os_display_rect_t rect = synth_preset_button_rect(width, height, 0, bank);
    synth_draw_button(gfx, rect, bank == 0 ? "Factory" : "User", bank == (int)user);
    synth_add_touch_target(rect.x, rect.y, rect.width, rect.height,
                           SYNTH_TOUCH_PRESET_BANK, (unsigned)bank);
  }

  for (size_t slot = 0; slot < count; slot++) {
    const solar_os_display_rect_t rect =
        synth_preset_button_rect(width, height, 1 + (int)(slot / 2U), (int)(slot % 2U));
    char user_label[20];
    const char *label;
    if (user) {
      const char *state =
          synth_app.preset_slots[slot] == SYNTH_PRESET_SLOT_SAVED ? "Saved"
          : synth_app.preset_slots[slot] == SYNTH_PRESET_SLOT_INVALID ? "Invalid"
                                                                     : "Empty";
      snprintf(user_label, sizeof(user_label), "%u  %s", (unsigned)(slot + 1U), state);
      label = user_label;
    } else {
      label = synth_factory_preset_names[slot];
    }
    const size_t index = bank_start + slot;
    synth_draw_button(gfx, rect, label, index == synth_app.preset_selected);
    synth_add_touch_target(rect.x, rect.y, rect.width, rect.height,
                           SYNTH_TOUCH_PRESET, index);
  }

  if (user) {
    for (int column = 0; column < 2; column++) {
      const solar_os_display_rect_t rect =
          synth_preset_button_rect(width, height, 1 + SYNTH_APP_USER_PRESET_COUNT / 2, column);
      synth_draw_button(gfx, rect, column == 0 ? "Load" : "Save", false);
      synth_add_touch_target(rect.x, rect.y, rect.width, rect.height,
                             column == 0 ? SYNTH_TOUCH_PRESET_LOAD
                                         : SYNTH_TOUCH_PRESET_SAVE, 0);
    }
  }

  if (synth_app.preset_message[0] != '\0') {
    char message[sizeof(synth_app.preset_message)];
    snprintf(message, sizeof(message), "%s", synth_app.preset_message);
    solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_MONO_12);
    const int available = width - 2 * SYNTH_APP_TAB_SIDE_INSET;
    size_t length = strlen(message);
    while ((int)solar_os_gfx_text_width(gfx, message) > available && length > 0)
      message[--length] = '\0';
    solar_os_gfx_text(gfx, SYNTH_APP_TAB_SIDE_INSET,
                      synth_editor_bottom(height) - 3, message);
  }
}

static const char *synth_mode_label(synth_mode_control_t control) {
  static const char *const labels[] = {
      "Voices", "Hold", "Glide", "Harmony", "Arp", "Tempo", "Division", "Gate",
  };
  return labels[control];
}

static const char *synth_arp_pattern_label(synth_arp_pattern_t pattern) {
  static const char *const labels[] = {"Off", "Up", "Down", "Up/Down", "Random"};
  return labels[pattern];
}

static void synth_mode_value(synth_mode_control_t control, char *value,
                             size_t size) {
  static const char *const harmonies[] = {"Off", "Fifth", "Octave", "Major", "Minor"};
  static const char *const divisions[] = {"1/4", "1/8", "1/16"};
  const char *text;
  switch (control) {
  case SYNTH_MODE_CONTROL_VOICES:
    text = synth_app.performance.mono ? "Mono" : "Poly";
    break;
  case SYNTH_MODE_CONTROL_HOLD:
    text = synth_app.hold_mode ? "On" : "Off";
    break;
  case SYNTH_MODE_CONTROL_GLIDE:
    snprintf(value, size, "%u ms", (unsigned)synth_app.performance.glide_ms);
    return;
  case SYNTH_MODE_CONTROL_HARMONY:
    text = synth_app.performance.mono ? "Poly only" : harmonies[synth_app.harmony];
    break;
  case SYNTH_MODE_CONTROL_ARP:
    text = synth_arp_pattern_label(synth_app.arp_pattern);
    break;
  case SYNTH_MODE_CONTROL_TEMPO:
    snprintf(value, size, "%u BPM", (unsigned)synth_app.tempo_bpm);
    return;
  case SYNTH_MODE_CONTROL_DIVISION:
    text = divisions[synth_app.arp_division];
    break;
  case SYNTH_MODE_CONTROL_GATE:
    snprintf(value, size, "%u%%", (unsigned)synth_app.arp_gate_percent);
    return;
  default:
    text = "";
    break;
  }
  snprintf(value, size, "%s", text);
}

static int8_t synth_arp_bar_position(void) {
  return synth_app.arp_step.running ? (int8_t)synth_app.arp_step.bar_position : -1;
}

static solar_os_display_rect_t synth_draw_arp_bar(solar_os_gfx_t *gfx, int width,
                                                 int y, bool compact) {
  const int steps = SYNTH_APP_ARP_BOX_COUNT;
  const int beats = SYNTH_APP_ARP_BEATS_PER_BAR;
  const int step_gap = !compact ? 3 : (width >= 72 ? 1 : 0);
  const int beat_gap = compact ? 2 : 6;
  const int gaps = (steps - beats) * step_gap + (beats - 1) * beat_gap;
  const int inset = compact ? 0 : SYNTH_APP_TAB_SIDE_INSET;
  const int span = width - 2 * inset;
  const int box_span = span - gaps;
  const int box_height = compact ? 5 : SYNTH_APP_ARP_BOX_HEIGHT;
  if (box_span < steps)
    return (solar_os_display_rect_t){0};

  const solar_os_display_rect_t rect = {inset, y, span, box_height};
  solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_WHITE);
  solar_os_gfx_fill_rect(gfx, rect.x, rect.y, rect.width, rect.height);
  solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_BLACK);

  const int current = synth_arp_bar_position();
  int x = rect.x;
  for (int step = 0; step < steps; step++) {
    const int box_width = (step + 1) * box_span / steps - step * box_span / steps;
    if (step == current) {
      solar_os_gfx_fill_rect(gfx, x, y, box_width, box_height);
    } else if (box_width < 3) {
      solar_os_gfx_fill_rect(gfx, x, y + box_height / 2, box_width, 1);
    } else {
      solar_os_gfx_rect(gfx, x, y, box_width, box_height);
    }
    x += box_width + ((step + 1) % SYNTH_APP_ARP_BOXES_PER_BEAT == 0 ? beat_gap : step_gap);
  }
  return rect;
}

static int synth_mode_bar_y(int height) {
  return (SYNTH_APP_HEADER_HEIGHT + 4 + synth_editor_bottom(height) -
          SYNTH_APP_ARP_BOX_HEIGHT) / 2;
}

static void synth_draw_mode_editor(solar_os_gfx_t *gfx, int width, int height) {
  const int gap = 4;
  const int bar_y = synth_mode_bar_y(height);
  const int inset = SYNTH_APP_TAB_SIDE_INSET;
  const int span = width - 2 * inset + gap;
  for (synth_mode_control_t control = 0; control < SYNTH_MODE_CONTROL_COUNT;
       control++) {
    const bool bottom_row = control >= SYNTH_MODE_CONTROL_ARP;
    const int y = bottom_row ? bar_y + SYNTH_APP_ARP_BOX_HEIGHT + gap
                             : SYNTH_APP_HEADER_HEIGHT + 4;
    const int bottom = bottom_row ? synth_editor_bottom(height) : bar_y - gap;
    const int row_height = bottom - y;
    const int column = bottom_row ? control - SYNTH_MODE_CONTROL_ARP : control;
    const int x = inset + column * span / 4;
    const int cell_width = inset + (column + 1) * span / 4 - gap - x;
    const int center = y + row_height / 2;
    const bool selected = synth_app.mode_selected == control;
    if (selected) {
      solar_os_gfx_fill_rect(gfx, x, y, cell_width, row_height);
      solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_WHITE);
    } else {
      solar_os_gfx_rect(gfx, x, y, cell_width, row_height);
    }

    const char *label = synth_mode_label(control);
    solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_BOLD_12);
    solar_os_gfx_text(
        gfx, x + (cell_width - (int)solar_os_gfx_text_width(gfx, label)) / 2,
        center - 3, label);

    char value[20];
    synth_mode_value(control, value, sizeof(value));
    solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_BOLD_16);
    if ((int)solar_os_gfx_text_width(gfx, value) > cell_width - 4)
      solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_MONO_12);
    solar_os_gfx_text(
        gfx, x + (cell_width - (int)solar_os_gfx_text_width(gfx, value)) / 2,
        center + 15, value);
    solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_BLACK);

    synth_add_touch_target(x, y, cell_width, row_height, SYNTH_TOUCH_MODE,
                           control);
  }
  (void)synth_draw_arp_bar(gfx, width, bar_y, false);
}

static bool synth_use_compact_layout(int width, int height) {
  return width < 240 || height < 200;
}

static bool synth_use_micro_layout(int width, int height) {
  return width < 112 || height < 56;
}

static void synth_clear_region(solar_os_gfx_t *gfx, solar_os_display_rect_t rect) {
  solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_WHITE);
  solar_os_gfx_fill_rect(gfx, rect.x, rect.y, rect.width, rect.height);
  solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_BLACK);
}

static void synth_draw_scope_trace(
    solar_os_gfx_t *gfx, int x, int y, int width, int height,
    const solar_os_synth_voice_status_t *status) {
  const int middle = y + height / 2;
  const int amplitude = height / 2 - 1;
  const size_t count =
      status->pcm_sample_count > SOLAR_OS_SYNTH_VOICE_SCOPE_SAMPLES
          ? SOLAR_OS_SYNTH_VOICE_SCOPE_SAMPLES
          : status->pcm_sample_count;
  if (!status->running || count < 2U || status->pcm_peak == 0U) {
    solar_os_gfx_line(gfx, x, middle, x + width - 1, middle);
    return;
  }
  const int32_t peak = status->pcm_peak;
  int previous_x = x, previous_y = middle;
  for (size_t i = 0; i < count; i++) {
    int32_t sample = status->pcm_samples[i];
    if (sample > peak)
      sample = peak;
    if (sample < -peak)
      sample = -peak;
    const int px = x + (int)(i * (size_t)(width - 1) / (count - 1U));
    const int py = middle - sample * amplitude / peak;
    if (i > 0U)
      solar_os_gfx_line(gfx, previous_x, previous_y, px, py);
    previous_x = px;
    previous_y = py;
  }
}

static void synth_draw_scope(solar_os_gfx_t *gfx, int width, int height,
                             const solar_os_synth_voice_status_t *status,
                             bool full) {
  const bool compact = synth_use_compact_layout(width, height);
  const int x = compact ? 2 : 6;
  const int y = compact ? 14 : 34;
  const int bottom = compact ? height - 2 : synth_editor_bottom(height) - 6;
  solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_BLACK);
  solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_MONO_12);
  if (full) {
    if (compact) {
      solar_os_gfx_text(gfx, 2, 10, "SCOPE");
    }
    solar_os_gfx_rect(gfx, x, y, width - 2 * x, bottom - y);
  }
  const int left = x + 5;
  const int right = width - x - 6;
  const int top = y + (compact ? 4 : 26);
  const int trace_bottom = bottom - (compact ? 4 : 25);
  if (!full) {
    synth_clear_region(gfx, (solar_os_display_rect_t){
        left, top, right - left + 1, trace_bottom - top + 1});
  }
  for (int column = 1; column < 4; column++) {
    const int gx = left + column * (right - left) / 4;
    for (int gy = top; gy <= trace_bottom; gy += 4) {
      solar_os_gfx_pixel(gfx, gx, gy);
    }
  }
  solar_os_gfx_line(gfx, left, (top + trace_bottom) / 2, right,
                    (top + trace_bottom) / 2);
  synth_draw_scope_trace(gfx, left, top, right - left + 1,
                         trace_bottom - top + 1, status);
  if (!compact) {
    char text[64];
    if (full || status->pcm_peak != synth_app.view.pcm_peak ||
        status->pcm_rms != synth_app.view.pcm_rms) {
      if (!full) {
        synth_clear_region(gfx, (solar_os_display_rect_t){
            left, y + 1, right - left + 1, top - y - 1});
      }
      snprintf(text, sizeof(text), "PEAK %u   RMS %u", (unsigned)status->pcm_peak,
               (unsigned)status->pcm_rms);
      solar_os_gfx_text(gfx, left + 2, y + 17, text);
    }
    if (full || status->sample_rate != synth_app.view.sample_rate ||
        status->pcm_sample_count != synth_app.view.pcm_sample_count) {
      if (!full) {
        synth_clear_region(gfx, (solar_os_display_rect_t){
            left, trace_bottom + 1, right - left + 1, bottom - trace_bottom - 2});
      }
      const uint32_t rate = status->sample_rate;
      const uint32_t duration_us =
          rate ? (uint32_t)(status->pcm_sample_count * 1000000U / rate) : 0U;
      snprintf(text, sizeof(text), "%uHz  %u samples  %u.%02ums", (unsigned)rate,
               (unsigned)status->pcm_sample_count,
               (unsigned)(duration_us / 1000U),
               (unsigned)((duration_us % 1000U) / 10U));
      solar_os_gfx_text(gfx, left + 2, bottom - 8, text);
    }
  }
}

static int synth_centered_text_x(solar_os_gfx_t *gfx, int width,
                                 const char *text) {
  const int text_width = (int)solar_os_gfx_text_width(gfx, text);
  return text_width < width ? (width - text_width) / 2 : 0;
}

static void synth_draw_compact_header(
    solar_os_gfx_t *gfx, int width, const char *group, unsigned selected,
    unsigned count, const solar_os_synth_voice_status_t *status) {
  char heading[20];
  snprintf(heading, sizeof(heading), "%s %u/%u", group, selected, count);
  solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_BLACK);
  solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_MONO_12);
  solar_os_gfx_text(gfx, 2, 10, heading);
  if (width >= 112) {
    char voices[8];
    snprintf(voices, sizeof(voices), "%uv", (unsigned)status->active_voices);
    solar_os_gfx_text(
        gfx, width - 2 - (int)solar_os_gfx_text_width(gfx, voices), 10, voices);
  }
}

static unsigned synth_compact_parameter_position(synth_parameter_t parameter,
                                                 float value) {
  const solar_os_parameter_definition_t *definition =
      &synth_parameters[(size_t)parameter];
  float position;
  if (definition->curve == SOLAR_OS_PARAMETER_CURVE_LOGARITHMIC &&
      definition->minimum > 0.0f && value > 0.0f) {
    position = logf(value / definition->minimum) /
               logf(definition->maximum / definition->minimum);
  } else {
    position = (value - definition->minimum) /
               (definition->maximum - definition->minimum);
  }
  if (position < 0.0f) {
    position = 0.0f;
  } else if (position > 1.0f) {
    position = 1.0f;
  }
  return (unsigned)lroundf(position * 1000.0f);
}

static void synth_format_compact_parameter(synth_parameter_t parameter,
                                           float raw_value, char *value,
                                           size_t value_size) {
  const solar_os_parameter_definition_t *definition =
      &synth_parameters[(size_t)parameter];
  const long rounded = lroundf(raw_value);
  if (strcmp(definition->unit, "%") == 0) {
    snprintf(value, value_size, "%ld%%", rounded);
  } else if (strcmp(definition->unit, "Hz") == 0) {
    char frequency[12];
    synth_format_frequency(frequency, sizeof(frequency), (uint32_t)rounded);
    snprintf(value, value_size, "%sHz", frequency);
  } else if (strcmp(definition->unit, "ms") == 0 && rounded >= 1000) {
    snprintf(value, value_size, "%.1fs", (double)raw_value / 1000.0);
  } else if (strcmp(definition->unit, "oct") == 0) {
    snprintf(value, value_size, "%+ld oct", rounded);
  } else if (strcmp(definition->unit, "cent") == 0) {
    snprintf(value, value_size, "%+ld cent", rounded);
  } else {
    snprintf(value, value_size, "%ld%s", rounded, definition->unit);
  }
}

static void synth_compact_parameter_location(synth_parameter_t parameter,
                                             const char **group,
                                             unsigned *selected,
                                             unsigned *count) {
  if (parameter <= SYNTH_PARAMETER_RELEASE) {
    *group = "PLAY";
    *selected = (unsigned)parameter + 2U;
    *count = SYNTH_CONTROL_COUNT;
  } else if (parameter <= SYNTH_PARAMETER_FILTER_RELEASE) {
    *group = "FILT";
    *selected = (unsigned)(parameter - SYNTH_PARAMETER_FILTER_CUTOFF) + 1U;
    *count = SYNTH_FILTER_CONTROL_COUNT;
  } else if (parameter <= SYNTH_PARAMETER_OSC2_MIX) {
    *group = "OSC2";
    *selected = (unsigned)(parameter - SYNTH_PARAMETER_OSC2_OCTAVE) + 2U;
    *count = SYNTH_OSCILLATOR2_CONTROL_COUNT;
  } else {
    *group = "PERF";
    *selected = 3U;
    *count = SYNTH_MODE_CONTROL_COUNT;
  }
}

static void synth_draw_compact_meter(
    solar_os_gfx_t *gfx, int width, int height, const char *group,
    unsigned selected, unsigned count, const char *label, const char *value,
    unsigned position, const solar_os_synth_voice_status_t *status) {
  const bool micro = synth_use_micro_layout(width, height);
  synth_draw_compact_header(gfx, width, group, selected, count, status);

  solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_BOLD_12);
  solar_os_gfx_text(gfx, synth_centered_text_x(gfx, width, label),
                    micro ? 21 : 24, label);
  solar_os_gfx_set_font(gfx, micro ? SOLAR_OS_GFX_FONT_BOLD_14
                                   : SOLAR_OS_GFX_FONT_BOLD_16);
  if ((int)solar_os_gfx_text_width(gfx, value) > width)
    solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_MONO_12);
  solar_os_gfx_text(gfx, synth_centered_text_x(gfx, width, value),
                    micro ? 36 : 43, value);

  const int bar_x = 4;
  const int bar_y = height - (micro ? 7 : 17);
  const int bar_width = width - 8;
  if (synth_app.tab == SYNTH_TAB_MODE) {
    (void)synth_draw_arp_bar(gfx, width, bar_y, true);
  } else {
    solar_os_gfx_rect(gfx, bar_x, bar_y, bar_width, 5);
    const int fill_width = (int)((uint32_t)(bar_width - 2) * position / 1000U);
    if (fill_width > 0)
      solar_os_gfx_fill_rect(gfx, bar_x + 1, bar_y + 1, fill_width, 3);
  }

  if (!micro) {
    char footer[24];
    snprintf(footer, sizeof(footer), "O%d  V%u", synth_app.octave,
             (unsigned)synth_app.velocity);
    solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_MONO_12);
    solar_os_gfx_text(gfx, synth_centered_text_x(gfx, width, footer),
                      height - 4, footer);
  }
}

static void
synth_draw_compact_parameter(solar_os_gfx_t *gfx, int width, int height,
                             synth_parameter_t parameter,
                             const solar_os_synth_voice_status_t *status) {
  static const char *const labels[SYNTH_PARAMETER_COUNT] = {
      "VOLUME",   "ATTACK",    "DECAY",     "SUSTAIN",
      "RELEASE",  "CUTOFF",    "RESONANCE", "FILTER ENV",
      "F ATTACK", "F DECAY",   "F SUSTAIN", "F RELEASE",
      "OSC2 OCT", "OSC2 FINE", "OSC2 MIX",  "GLIDE",
  };
  float raw_value = 0.0f;
  (void)synth_parameter_get((void *)(uintptr_t)parameter, &raw_value);
  char value[24];
  synth_format_compact_parameter(parameter, raw_value, value, sizeof(value));
  const char *group;
  unsigned selected;
  unsigned count;
  synth_compact_parameter_location(parameter, &group, &selected, &count);
  synth_draw_compact_meter(
      gfx, width, height, group, selected, count, labels[(size_t)parameter],
      value, synth_compact_parameter_position(parameter, raw_value), status);
}

static void synth_draw_compact_waveform(
    solar_os_gfx_t *gfx, int width, int height, const char *group,
    unsigned selected, unsigned count, const char *label,
    solar_os_synth_waveform_t waveform,
    const solar_os_synth_voice_status_t *status, bool live) {
  const bool micro = synth_use_micro_layout(width, height);
  synth_draw_compact_header(gfx, width, group, selected, count, status);
  solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_BOLD_12);
  solar_os_gfx_text(gfx, 4, 23, label);
  const int graph_y = micro ? 25 : 27;
  const int graph_height = height - graph_y - (micro ? 3 : 15);
  synth_draw_wave_icon(gfx, 4, graph_y, width - 8, graph_height, waveform,
                       live ? status : NULL);
  if (!micro) {
    const char *name = synth_wave_short_name(waveform);
    solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_MONO_12);
    solar_os_gfx_text(gfx, synth_centered_text_x(gfx, width, name), height - 4,
                      name);
  }
}

static void
synth_draw_compact_wave_editor(solar_os_gfx_t *gfx, int width, int height,
                               const solar_os_synth_voice_status_t *status) {
  const bool micro = synth_use_micro_layout(width, height);
  synth_draw_compact_header(gfx, width, "WAVE", 1U, 1U, status);
  const int left = 3;
  const int right = width - 4;
  const int top = 14;
  const int bottom = height - (micro ? 3 : 15);
  const int middle = (top + bottom) / 2;
  const int amplitude = (bottom - top) / 2;
  solar_os_gfx_line(gfx, left, middle, right, middle);
  int previous_x = left;
  int previous_y = middle - (int32_t)synth_app.wavetable[0] * amplitude / 32767;
  for (size_t i = 1; i <= synth_app.wave_steps; i++) {
    const int x =
        left + (int)(i * (size_t)(right - left) / synth_app.wave_steps);
    const int y =
        middle - (int32_t)synth_app.wavetable[i % synth_app.wave_steps] *
                     amplitude / 32767;
    solar_os_gfx_line(gfx, previous_x, previous_y, x, y);
    previous_x = x;
    previous_y = y;
  }
  const int cursor_x =
      left + (int)(synth_app.wave_cursor * (size_t)(right - left) /
                   synth_app.wave_steps);
  solar_os_gfx_line(gfx, cursor_x, top, cursor_x, bottom);
  if (!micro) {
    char footer[24];
    snprintf(footer, sizeof(footer), "%02u/%u %+d b%u",
             (unsigned)synth_app.wave_cursor, (unsigned)synth_app.wave_steps,
             (int)synth_app.wavetable[synth_app.wave_cursor],
             (unsigned)synth_app.wave_brush);
    solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_MONO_12);
    solar_os_gfx_text(gfx, synth_centered_text_x(gfx, width, footer),
                      height - 4, footer);
  }
}

static void
synth_draw_compact_preset(solar_os_gfx_t *gfx, int width, int height,
                          const solar_os_synth_voice_status_t *status) {
  const bool factory =
      synth_app.preset_selected < SYNTH_APP_FACTORY_PRESET_COUNT;
  const size_t row = synth_app.preset_selected % SYNTH_APP_FACTORY_PRESET_COUNT;
  const char *value;
  if (factory) {
    value = synth_factory_preset_names[row];
  } else {
    value = synth_app.preset_slots[row] == SYNTH_PRESET_SLOT_SAVED ? "SAVED"
            : synth_app.preset_slots[row] == SYNTH_PRESET_SLOT_INVALID
                ? "INVALID"
                : "EMPTY";
  }
  char label[16];
  snprintf(label, sizeof(label), "%s %u", factory ? "FACTORY" : "USER",
           (unsigned)(row + 1U));
  synth_draw_compact_meter(
      gfx, width, height, "PRE", (unsigned)(row + 1U),
      SYNTH_APP_FACTORY_PRESET_COUNT, label, value,
      (unsigned)(row * 1000U / (SYNTH_APP_FACTORY_PRESET_COUNT - 1U)), status);
}

static void synth_draw_compact(solar_os_gfx_t *gfx, int width, int height,
                               const solar_os_synth_voice_status_t *status) {
  const esp_err_t display_error = synth_app.last_error != ESP_OK
                                      ? synth_app.last_error
                                      : status->last_error;
  if (display_error != ESP_OK) {
    synth_draw_compact_meter(gfx, width, height, "SYNTH", 1U, 1U, "AUDIO",
                             esp_err_to_name(display_error), 0U, status);
    return;
  }
  if (synth_app.compact_parameter_valid) {
    synth_draw_compact_parameter(gfx, width, height,
                                 synth_app.compact_parameter, status);
    return;
  }
  if (synth_app.tab == SYNTH_TAB_SCOPE) {
    synth_draw_scope(gfx, width, height, status, true);
  } else if (synth_app.tab == SYNTH_TAB_WAVE) {
    synth_draw_compact_wave_editor(gfx, width, height, status);
  } else if (synth_app.tab == SYNTH_TAB_PRESET) {
    synth_draw_compact_preset(gfx, width, height, status);
  } else if (synth_app.tab == SYNTH_TAB_MODE) {
    const synth_mode_control_t control = synth_app.mode_selected;
    if (control == SYNTH_MODE_CONTROL_GLIDE) {
      synth_draw_compact_parameter(gfx, width, height, SYNTH_PARAMETER_GLIDE,
                                   status);
    } else {
      char value[20];
      synth_mode_value(control, value, sizeof(value));
      synth_draw_compact_meter(gfx, width, height, "PERF", control + 1U,
                               SYNTH_MODE_CONTROL_COUNT, synth_mode_label(control),
                               value, 0U, status);
    }
  } else if (synth_app.tab == SYNTH_TAB_FILTER) {
    synth_draw_compact_parameter(
        gfx, width, height,
        (synth_parameter_t)(SYNTH_PARAMETER_FILTER_CUTOFF +
                            synth_app.filter_selected),
        status);
  } else if (synth_app.tab == SYNTH_TAB_OSCILLATOR2 &&
             synth_app.oscillator2_selected == SYNTH_OSCILLATOR2_CONTROL_WAVE) {
    synth_draw_compact_waveform(
        gfx, width, height, "OSC2", 1U, SYNTH_OSCILLATOR2_CONTROL_COUNT,
        "OSC2 WAVE", synth_app.config.oscillator2.waveform, status, false);
  } else if (synth_app.tab == SYNTH_TAB_OSCILLATOR2) {
    synth_draw_compact_parameter(
        gfx, width, height,
        (synth_parameter_t)(SYNTH_PARAMETER_OSC2_OCTAVE +
                            synth_app.oscillator2_selected - 1),
        status);
  } else if (synth_app.selected == SYNTH_CONTROL_WAVE) {
    synth_draw_compact_waveform(gfx, width, height, "PLAY", 1U,
                                SYNTH_CONTROL_COUNT, "WAVE",
                                synth_app.config.waveform, status, true);
  } else {
    synth_draw_compact_parameter(
        gfx, width, height,
        (synth_parameter_t)(synth_app.selected - SYNTH_CONTROL_VOLUME), status);
  }
}

static void synth_format_wave_status(
    const solar_os_synth_voice_status_t *status, char *wave_status,
    size_t wave_status_size) {
  const char *wave_name = synth_wave_short_name(synth_app.config.waveform);
  if (status->pcm_generation > 0U &&
      status->pcm_waveform == synth_app.config.waveform) {
    snprintf(wave_status, wave_status_size, "%s %04lx", wave_name,
             (unsigned long)(status->pcm_hash & 0xffffU));
  } else {
    snprintf(wave_status, wave_status_size, "%s", wave_name);
  }
}

static solar_os_display_rect_t synth_play_wave_panel(int width, int height) {
  return (solar_os_display_rect_t){6, 35, width / 4 - 10, synth_play_graph_height(height)};
}

static solar_os_display_rect_t synth_draw_play_waveform(
    solar_os_gfx_t *gfx, int width, int height,
    const solar_os_synth_voice_status_t *status, bool clear) {
  const solar_os_display_rect_t panel = synth_play_wave_panel(width, height);
  const int graph_width = panel.width - 20;
  const int graph_height = panel.height - 43;
  const int baseline = panel.y + panel.height - 7;
  if (clear) {
    synth_clear_region(gfx, (solar_os_display_rect_t){
        panel.x + 10, panel.y + 25, graph_width + 1, graph_height + 1});
    synth_clear_region(gfx, (solar_os_display_rect_t){
        panel.x + 5, baseline - 11, panel.width - 10, 14});
  }
  synth_draw_wave_icon(gfx, panel.x + 10, panel.y + 25, graph_width, graph_height,
                       synth_app.config.waveform, status);
  solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_MONO_12);
  char wave_status[24];
  synth_format_wave_status(status, wave_status, sizeof(wave_status));
  solar_os_gfx_text(gfx, panel.x + 8, baseline, wave_status);
  return panel;
}

static void synth_draw_play(solar_os_gfx_t *gfx, int width, int height,
                            const solar_os_synth_voice_status_t *status,
                            bool full, unsigned dirty) {
  const solar_os_display_rect_t wave = synth_play_wave_panel(width, height);
  const int graphs_top = wave.y;
  const int graphs_height = wave.height;
  const int editor_bottom = synth_editor_bottom(height);
  const int wave_width = width / 4;
  const int wave_x = wave.x;
  const int wave_panel_width = wave.width;
  if (full || (dirty & (1U << SYNTH_CONTROL_WAVE))) {
    if (!full)
      synth_clear_region(gfx, wave);
    solar_os_gfx_rect(gfx, wave_x, graphs_top, wave_panel_width, graphs_height);
    if (synth_app.selected == SYNTH_CONTROL_WAVE) {
      solar_os_gfx_rect(gfx, wave_x + 3, graphs_top + 3, wave_panel_width - 6,
                        graphs_height - 6);
    }
    solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_BOLD_12);
    solar_os_gfx_text(gfx, wave_x + 8, graphs_top + 16, "WAVE");
    (void)synth_draw_play_waveform(gfx, width, height, status, false);
  }

  const int knob_area_x = wave_width;
  if (full || (dirty & SYNTH_PLAY_ENVELOPE)) {
    if (!full) {
      synth_clear_region(gfx, (solar_os_display_rect_t){
          knob_area_x, graphs_top, width - knob_area_x - 6, graphs_height});
    }
    synth_draw_envelope(
        gfx, knob_area_x, graphs_top, width - knob_area_x - 6, graphs_height,
        "ENVELOPE", synth_app.config.attack_ms, synth_app.config.decay_ms,
        synth_app.config.sustain_percent, synth_app.config.release_ms);
  }

  const int controls_top = graphs_top + graphs_height + 8;
  const int volume_y = controls_top + 7;
  const int volume_height = editor_bottom - volume_y - 4;
  if (full || (dirty & (1U << SYNTH_CONTROL_VOLUME))) {
    if (!full) {
      synth_clear_region(gfx, (solar_os_display_rect_t){
          wave_x, volume_y, wave_panel_width, volume_height});
    }
    synth_draw_volume_button(gfx, wave_x, volume_y, wave_panel_width,
                             volume_height, synth_app.selected == SYNTH_CONTROL_VOLUME);
  }
  if (full) {
    synth_add_touch_target(wave_x, graphs_top, wave_panel_width, graphs_height,
                           SYNTH_TOUCH_PLAY, SYNTH_CONTROL_WAVE);
    for (unsigned i = 0; i < 4; i++) {
      const int x = knob_area_x + (int)i * (width - knob_area_x - 6) / 4;
      synth_add_touch_target(x, graphs_top, (width - knob_area_x - 6) / 4,
                             graphs_height, SYNTH_TOUCH_PLAY,
                             SYNTH_CONTROL_ATTACK + i);
    }
    synth_add_touch_target(wave_x, volume_y, wave_panel_width, volume_height,
                           SYNTH_TOUCH_PLAY, SYNTH_CONTROL_VOLUME);
  }

  const int knob_cell = (width - knob_area_x) / 4;
  int knob_radius = knob_cell / 3;
  int maximum_radius = (editor_bottom - controls_top - 34) / 2;
  if (knob_radius > maximum_radius) {
    knob_radius = maximum_radius;
  }
  if (knob_radius < 6) knob_radius = 6;
  const int knob_y = controls_top + (editor_bottom - controls_top - 29) / 2;
  const uint32_t knob_values[] = {
      synth_app.config.attack_ms,
      synth_app.config.decay_ms,
      synth_app.config.sustain_percent,
      synth_app.config.release_ms,
  };
  const char *const knob_labels[] = {"A", "D", "S", "R"};
  for (size_t i = 0; i < 4; i++) {
    const unsigned control = SYNTH_CONTROL_ATTACK + i;
    if (!full && (dirty & (1U << control)) == 0U)
      continue;
    const int cell_x = knob_area_x + (int)i * knob_cell;
    if (!full) {
      const int top = knob_y - knob_radius - 3;
      const int bottom = knob_y + knob_radius + 33;
      synth_clear_region(gfx, (solar_os_display_rect_t){
          cell_x, top, knob_cell, bottom - top});
    }
    char value[16];
    unsigned position;
    if (i == 2) {
      snprintf(value, sizeof(value), "%u%%", (unsigned)knob_values[i]);
      position = (unsigned)knob_values[i] / 10U;
    } else {
      snprintf(value, sizeof(value), "%ums", (unsigned)knob_values[i]);
      const size_t index = synth_envelope_value_index(knob_values[i]);
      position =
          (unsigned)((index * 10U) / ((sizeof(synth_envelope_values) /
                                       sizeof(synth_envelope_values[0])) -
                                      1U));
    }
    synth_draw_knob(gfx, cell_x + knob_cell / 2,
                    knob_y, knob_radius, knob_labels[i], value, position,
                    synth_app.selected == (synth_control_t)control);
    if (full) {
      synth_add_touch_target(cell_x, controls_top, knob_cell,
                             editor_bottom - controls_top, SYNTH_TOUCH_PLAY, control);
    }
  }
}

static void synth_draw_editor(solar_os_gfx_t *gfx, int width, int height,
                              const solar_os_synth_voice_status_t *status) {
  synth_app.touch_target_count = 0;
  const solar_os_display_rect_t toggle = synth_panel_toggle_rect(width, height);
  synth_add_touch_target(toggle.x, toggle.y, toggle.width, toggle.height,
                         SYNTH_TOUCH_KEYBOARD, 0);
  switch (synth_app.tab) {
  case SYNTH_TAB_SCOPE:
    synth_draw_scope(gfx, width, height, status, true);
    break;
  case SYNTH_TAB_WAVE:
    synth_draw_wave_editor(gfx, width, height);
    break;
  case SYNTH_TAB_FILTER:
    synth_draw_filter_editor(gfx, width, height);
    break;
  case SYNTH_TAB_OSCILLATOR2:
    synth_draw_oscillator2_editor(gfx, width, height);
    break;
  case SYNTH_TAB_PRESET:
    synth_draw_preset_editor(gfx, width, height);
    break;
  case SYNTH_TAB_MODE:
    synth_draw_mode_editor(gfx, width, height);
    break;
  default:
    synth_draw_play(gfx, width, height, status, true, 0U);
    break;
  }
}

static bool synth_scope_visible(bool compact) {
  if (compact && synth_app.compact_parameter_valid)
    return false;
  return synth_app.tab == SYNTH_TAB_SCOPE ||
         (synth_app.tab == SYNTH_TAB_PLAY &&
          (!compact || synth_app.selected == SYNTH_CONTROL_WAVE));
}

static void synth_presenter_worker(void *arg) {
  synth_presenter_t *presenter = arg;
  for (;;) {
    (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    if (atomic_load_explicit(&presenter->stopping, memory_order_acquire))
      break;
    if (atomic_load_explicit(&presenter->busy, memory_order_acquire)) {
      solar_os_gfx_present_regions(presenter->gfx, presenter->regions,
                                   presenter->region_count);
      atomic_store_explicit(&presenter->busy, false, memory_order_release);
    }
  }
  presenter->done = true;
  solar_os_task_delete_internal(NULL);
}

static bool synth_present_busy(void) {
  return atomic_load_explicit(&synth_app.presenter.busy, memory_order_acquire);
}

static void synth_present(solar_os_gfx_t *gfx, const solar_os_display_rect_t *regions,
                          size_t count) {
  synth_presenter_t *presenter = &synth_app.presenter;
  presenter->gfx = gfx;
  if (count != 0U)
    memcpy(presenter->regions, regions, count * sizeof(*regions));
  presenter->region_count = count;
  /* The foreground leaves the canvas untouched until presentation finishes. */
  atomic_store_explicit(&presenter->busy, true, memory_order_release);
  xTaskNotifyGive(presenter->task);
}

static void synth_stop_presenter(void) {
  synth_presenter_t *presenter = &synth_app.presenter;
  if (presenter->task == NULL)
    return;
  atomic_store_explicit(&presenter->stopping, true, memory_order_release);
  xTaskNotifyGive(presenter->task);
  /* A session cannot release its canvas while a transfer can still read it. */
  while (!solar_os_task_wait_done(presenter->task, &presenter->done,
                                 SOLAR_OS_TASK_STOP_WAIT_MS)) {
  }
  presenter->task = NULL;
}

static unsigned synth_play_damage(const synth_view_t *view,
                                   const synth_view_t *previous) {
  unsigned dirty = 0;
  if (view->selected != previous->selected)
    dirty |= (1U << view->selected) | (1U << previous->selected);
  if (view->waveform != previous->waveform)
    dirty |= 1U << SYNTH_CONTROL_WAVE;
  if (view->volume != previous->volume)
    dirty |= 1U << SYNTH_CONTROL_VOLUME;
  for (size_t i = 0; i < sizeof(view->envelope) / sizeof(view->envelope[0]); i++) {
    if (view->envelope[i] != previous->envelope[i])
      dirty |= SYNTH_PLAY_ENVELOPE | (1U << (SYNTH_CONTROL_ATTACK + i));
  }
  return dirty;
}

static solar_os_display_rect_t synth_draw_live_scope(
    solar_os_gfx_t *gfx, int width, int height, bool compact,
    const solar_os_synth_voice_status_t *status) {
  if (synth_app.tab == SYNTH_TAB_SCOPE) {
    synth_draw_scope(gfx, width, height, status, false);
    const int top = compact ? 14 : SYNTH_APP_HEADER_HEIGHT;
    const int bottom = compact ? height : synth_editor_bottom(height);
    return (solar_os_display_rect_t){0, top, width, bottom - top};
  }
  if (!compact) {
    return synth_draw_play_waveform(gfx, width, height, status, true);
  }
  const bool micro = synth_use_micro_layout(width, height);
  const int graph_y = micro ? 25 : 27;
  const int graph_height = height - graph_y - (micro ? 3 : 15);
  const solar_os_display_rect_t rect = {4, graph_y, width - 7, graph_height + 1};
  synth_clear_region(gfx, rect);
  synth_draw_wave_icon(gfx, 4, graph_y, width - 8, graph_height,
                       synth_app.config.waveform, status);
  return rect;
}

static void synth_render(solar_os_gfx_t *gfx, bool force, bool editor_changed,
                         uint32_t now_ms) {
  if (synth_present_busy()) {
    synth_app.redraw_pending = true;
    synth_app.full_redraw_pending |= force;
    synth_app.visual_dirty |= editor_changed;
    return;
  }
  force |= synth_app.full_redraw_pending;
  synth_app.full_redraw_pending = false;
  synth_app.redraw_pending = false;
  const int width = (int)solar_os_gfx_width(gfx);
  const int height = (int)solar_os_gfx_height(gfx);
  const bool compact = synth_use_compact_layout(width, height);
  const synth_view_t *previous = &synth_app.view;
  force |= previous->width != width || previous->height != height;
  editor_changed |= synth_app.visual_dirty;

  if (force || editor_changed ||
      (uint32_t)(now_ms - synth_app.last_status_poll_ms) >= SYNTH_APP_STATUS_POLL_MS) {
    solar_os_audio_status_t audio_status;
    solar_os_audio_get_status(&audio_status);
    synth_app.volume = audio_status.volume;
    synth_app.last_status_poll_ms = now_ms;
  }
  solar_os_synth_voice_status_t status;
  solar_os_synth_voice_get_status(&status);
  const synth_view_t view = {
      .width = width, .height = height,
      .tab = synth_app.tab, .keyboard_visible = synth_app.keyboard_visible,
      .arp_bar_position = synth_arp_bar_position(),
      .notes = compact ? 0U : synth_held_notes(),
      .octave = synth_app.octave, .velocity = synth_app.velocity,
      .volume = synth_app.volume, .selected = synth_app.selected,
      .waveform = synth_app.config.waveform,
      .envelope = {synth_app.config.attack_ms, synth_app.config.decay_ms,
                   synth_app.config.sustain_percent, synth_app.config.release_ms},
      .active_voices = status.active_voices, .sample_rate = status.sample_rate,
      .deadline_misses = status.render_deadline_misses,
      .error = synth_app.last_error != ESP_OK ? synth_app.last_error : status.last_error,
      .pcm_generation = status.pcm_generation, .pcm_peak = status.pcm_peak,
      .pcm_rms = status.pcm_rms, .pcm_sample_count = status.pcm_sample_count,
      .running = status.running,
  };
  const bool tab_changed = view.tab != previous->tab;
  const bool arp_bar_changed = view.tab == SYNTH_TAB_MODE &&
      view.arp_bar_position != previous->arp_bar_position;
  const bool keyboard_changed = view.keyboard_visible != previous->keyboard_visible;
  const bool header_changed = tab_changed || keyboard_changed || view.error != previous->error ||
      (compact && (view.octave != previous->octave || view.velocity != previous->velocity ||
                   view.active_voices != previous->active_voices ||
                   view.sample_rate != previous->sample_rate ||
                   view.deadline_misses != previous->deadline_misses));
  const bool scope_visible = synth_scope_visible(compact) &&
      (!compact || view.error == ESP_OK);
  const bool new_scope = scope_visible &&
      (view.pcm_generation != previous->pcm_generation || view.running != previous->running ||
       view.sample_rate != previous->sample_rate || view.pcm_sample_count != previous->pcm_sample_count);

  if (compact) {
    const bool status_changed = view.tab == SYNTH_TAB_SCOPE && scope_visible
        ? tab_changed || view.error != previous->error
        : header_changed || view.volume != previous->volume;
    const bool redraw = force || editor_changed || status_changed;
    const bool deferred = redraw && !scope_visible && !force &&
        (uint32_t)(now_ms - synth_app.last_performance_ms) < SYNTH_APP_COMPACT_VISUAL_QUIET_MS;
    if (redraw && !deferred) {
      synth_app.touch_target_count = 0;
      solar_os_gfx_clear(gfx, SOLAR_OS_GFX_COLOR_WHITE);
      synth_draw_compact(gfx, width, height, &status);
      synth_present(gfx, NULL, 0);
    } else if (new_scope) {
      const solar_os_display_rect_t rect =
          synth_draw_live_scope(gfx, width, height, compact, &status);
      synth_present(gfx, &rect, 1);
    } else if (arp_bar_changed && !tab_changed) {
      const int y = height - (synth_use_micro_layout(width, height) ? 7 : 17);
      const solar_os_display_rect_t rect = synth_draw_arp_bar(gfx, width, y, true);
      if (rect.width > 0)
        synth_present(gfx, &rect, 1);
      if (deferred)
        synth_app.view.arp_bar_position = view.arp_bar_position;
    } else if (!deferred && solar_os_gfx_needs_present(gfx)) {
      synth_present(gfx, NULL, 0);
    }
    if (deferred) {
      synth_app.visual_dirty = true;
      return;
    }
  } else {
    solar_os_display_rect_t damage[SYNTH_APP_PRESENT_REGIONS];
    size_t count = 0;
    const int bottom = height - synth_bottom_height(height) - 6;
    if (force) {
      solar_os_gfx_clear(gfx, SOLAR_OS_GFX_COLOR_WHITE);
    }
    solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_BLACK);
    if (force || header_changed) {
      const solar_os_display_rect_t header = {0, 0, width, SYNTH_APP_HEADER_HEIGHT};
      if (!force)
        synth_clear_region(gfx, header);
      synth_draw_header(gfx, &status);
      damage[count++] = header;
    }
    const solar_os_display_rect_t editor = {
        0, SYNTH_APP_HEADER_HEIGHT, width, bottom - SYNTH_APP_HEADER_HEIGHT};
    const bool redraw_editor = editor_changed && view.tab != SYNTH_TAB_PLAY &&
        view.tab != SYNTH_TAB_SCOPE &&
        (!keyboard_changed || view.tab == SYNTH_TAB_OSCILLATOR2);
    if (force || tab_changed || redraw_editor) {
      if (!force)
        synth_clear_region(gfx, editor);
      synth_draw_editor(gfx, width, height, &status);
      damage[count++] = editor;
    } else {
      const unsigned play_damage = view.tab == SYNTH_TAB_PLAY
          ? synth_play_damage(&view, previous) : 0U;
      if (play_damage != 0U) {
        synth_draw_play(gfx, width, height, &status, false, play_damage);
        if (new_scope && (play_damage & (1U << SYNTH_CONTROL_WAVE)) == 0U)
          (void)synth_draw_play_waveform(gfx, width, height, &status, true);
        damage[count++] = editor;
      } else if (new_scope) {
        damage[count++] = synth_draw_live_scope(gfx, width, height, compact, &status);
      } else if (arp_bar_changed) {
        damage[count++] = synth_draw_arp_bar(
            gfx, width, synth_mode_bar_y(height), false);
      }
    }
    const bool redraw_bottom = force || keyboard_changed ||
        (!view.keyboard_visible && tab_changed);
    const uint16_t dirty_notes = view.notes ^ previous->notes;
    if (redraw_bottom || (view.keyboard_visible && dirty_notes != 0U)) {
      const solar_os_display_rect_t footer = {0, bottom, width, height - bottom};
      if (redraw_bottom && !force)
        synth_clear_region(gfx, footer);
      synth_draw_bottom(gfx, width, height, view.notes,
                        redraw_bottom ? UINT16_MAX : dirty_notes);
      damage[count++] = footer;
    }
    if (force || (count == 0U && solar_os_gfx_needs_present(gfx))) {
      synth_present(gfx, NULL, 0);
    } else if (count != 0U) {
      synth_present(gfx, damage, count);
    }
  }
  synth_app.view = view;
  synth_app.visual_dirty = false;
}

static void synth_render_changed(solar_os_context_t *ctx, bool changed,
                                 bool performance_activity,
                                 uint32_t now_ms) {
  if (performance_activity)
    synth_app.last_performance_ms = now_ms;
  solar_os_gfx_t *gfx = solar_os_context_gfx(ctx);
  if (changed && gfx != NULL && !synth_app.headless && !synth_app.suspended) {
    synth_render(gfx, false, !performance_activity, now_ms);
  }
}

static void synth_render_tick(solar_os_gfx_t *gfx, bool editor_changed,
                              bool notes_changed, uint32_t now_ms) {
  if (synth_present_busy()) {
    synth_app.visual_dirty |= editor_changed;
    synth_app.redraw_pending |= editor_changed || notes_changed;
    return;
  }
  const bool compact = synth_use_compact_layout((int)solar_os_gfx_width(gfx),
                                                 (int)solar_os_gfx_height(gfx));
  const bool status_due = (uint32_t)(now_ms - synth_app.last_status_poll_ms) >=
                          SYNTH_APP_STATUS_POLL_MS;
  const bool pending = synth_app.visual_dirty &&
      (uint32_t)(now_ms - synth_app.last_performance_ms) >=
          SYNTH_APP_COMPACT_VISUAL_QUIET_MS;
  const bool arp_bar_changed = synth_app.tab == SYNTH_TAB_MODE &&
      synth_app.view.arp_bar_position != synth_arp_bar_position();
  if (editor_changed || notes_changed || pending || status_due || arp_bar_changed ||
      synth_app.redraw_pending ||
      synth_scope_visible(compact) || solar_os_gfx_needs_present(gfx)) {
    synth_render(gfx, false, editor_changed, now_ms);
  }
}

static synth_held_note_t *synth_find_held(const solar_os_input_key_event_t *key,
                                          int semitone) {
  for (size_t i = 0; i < SYNTH_APP_HELD_MAX; i++) {
    synth_held_note_t *held = &synth_app.held[i];
    if (!held->active) {
      continue;
    }
    if (held->midi) {
      continue;
    }
    if (key->physical_key != SOLAR_OS_INPUT_PHYSICAL_NONE) {
      if (held->source == key->source &&
          held->physical_key == key->physical_key) {
        return held;
      }
    } else if (held->physical_key == SOLAR_OS_INPUT_PHYSICAL_NONE &&
               held->semitone == semitone) {
      return held;
    }
  }
  return NULL;
}

static synth_held_note_t *synth_allocate_held(void) {
  for (size_t i = 0; i < SYNTH_APP_HELD_MAX; i++) {
    if (!synth_app.held[i].active) {
      return &synth_app.held[i];
    }
  }
  return NULL;
}

static uint32_t synth_pitch_frequency(unsigned pitch) {
  if (pitch > 127U)
    return 0U;
  const float frequency = 440.0f * powf(2.0f, ((float)pitch - 69.0f) / 12.0f);
  if (frequency < (float)SOLAR_OS_SYNTH_VOICE_FREQUENCY_MIN_HZ ||
      frequency > (float)SOLAR_OS_SYNTH_VOICE_FREQUENCY_MAX_HZ) {
    return 0U;
  }
  return (uint32_t)(frequency + 0.5f);
}

static bool synth_play_chord(synth_chord_t *chord, unsigned pitch,
                             uint8_t velocity, uint32_t previous_frequency_hz) {
  static const uint8_t intervals[SYNTH_HARMONY_COUNT][2] = {
      [SYNTH_HARMONY_FIFTH] = {7},
      [SYNTH_HARMONY_OCTAVE] = {12},
      [SYNTH_HARMONY_MAJOR] = {4, 7},
      [SYNTH_HARMONY_MINOR] = {3, 7},
  };
  const synth_harmony_t harmony = synth_app.performance.mono
                                      ? SYNTH_HARMONY_OFF : synth_app.harmony;
  const uint32_t root = synth_pitch_frequency(pitch);
  if (root == 0U)
    return false;
  synth_app.last_error = synth_app.performance.mono && previous_frequency_hz != 0U
      ? solar_os_synth_voice_note_on_from(SYNTH_APP_OWNER, root, velocity,
                                         previous_frequency_hz)
      : solar_os_synth_voice_note_on(SYNTH_APP_OWNER, root, velocity);
  if (synth_app.last_error != ESP_OK)
    return false;
  chord->frequencies[0] = root;
  for (size_t i = 0; i < 2; i++) {
    if (intervals[harmony][i] == 0U)
      break;
    const uint32_t frequency = synth_pitch_frequency(pitch + intervals[harmony][i]);
    if (frequency == 0U)
      continue;
    const esp_err_t err = solar_os_synth_voice_note_on(SYNTH_APP_OWNER,
                                                       frequency, velocity);
    if (err == ESP_OK)
      chord->frequencies[i + 1U] = frequency;
    else
      synth_app.last_error = err;
  }
  return true;
}

static bool synth_frequency_held(uint32_t frequency) {
  for (size_t i = 0; i < SYNTH_APP_HELD_MAX; i++) {
    const synth_held_note_t *held = &synth_app.held[i];
    if (held->active && (held->chord.frequencies[0] == frequency ||
                         held->chord.frequencies[1] == frequency ||
                         held->chord.frequencies[2] == frequency))
      return true;
  }
  return false;
}

static void synth_release_chord(synth_chord_t *chord) {
  for (size_t i = 0; i < 3; i++) {
    const uint32_t frequency = chord->frequencies[i];
    chord->frequencies[i] = 0U;
    /* A root or harmony tone can belong to more than one held input. */
    if (frequency == 0U || synth_frequency_held(frequency))
      continue;
    const esp_err_t err = solar_os_synth_voice_note_off(SYNTH_APP_OWNER, frequency);
    if (err != ESP_OK)
      synth_app.last_error = err;
  }
}

static bool synth_press_held(synth_held_note_t *held, synth_held_note_t note) {
  if (held == NULL || synth_pitch_frequency(note.pitch) == 0U)
    return false;
  if (held->active && held->pitch != note.pitch) {
    synth_release_chord(&held->chord);
    held->active = false;
  }
  if (synth_app.arp_pattern == SYNTH_ARP_OFF) {
    note.chord = held->chord;
    if (!synth_play_chord(&note.chord, note.pitch, note.velocity, 0U))
      return true;
  }
  note.order = ++synth_app.note_order;
  *held = note;
  return true;
}

static bool synth_note_on(const solar_os_input_key_event_t *key, int semitone) {
  synth_held_note_t *held = synth_find_held(key, semitone);
  if (held != NULL && key->physical_key != SOLAR_OS_INPUT_PHYSICAL_NONE) {
    return false;
  }
  if (held == NULL) {
    held = synth_allocate_held();
  }
  return synth_press_held(held, (synth_held_note_t){
      .active = true,
      .source = key->source,
      .physical_key = key->physical_key,
      .usage = key->usage,
      .release_at_ms = !synth_app.hold_mode &&
                               key->physical_key == SOLAR_OS_INPUT_PHYSICAL_NONE
                           ? synth_now_ms() + SYNTH_APP_PULSE_MS
                           : 0U,
      .semitone = (uint8_t)semitone,
      .velocity = synth_app.velocity,
      .pitch = (uint8_t)((synth_app.octave + 1) * 12 + semitone),
  });
}

static bool synth_release_held(synth_held_note_t *held) {
  if (held == NULL || !held->active) {
    return false;
  }
  synth_release_chord(&held->chord);
  memset(held, 0, sizeof(*held));
  return true;
}

static bool synth_note_off(const solar_os_input_key_event_t *key,
                           int semitone) {
  return synth_release_held(synth_find_held(key, semitone));
}

static solar_os_input_key_event_t synth_pointer_key(int semitone) {
  return (solar_os_input_key_event_t){
      .source = synth_app.pointer_source,
      .physical_key = (uint16_t)(0x100U + semitone),
      .usage = synth_note_usages[semitone],
  };
}

static bool synth_pointer_release_note(void) {
  if (synth_app.pointer_note < 0)
    return false;
  const int note = synth_app.pointer_note;
  const solar_os_input_key_event_t key = synth_pointer_key(note);
  synth_app.pointer_note = -1;
  return !synth_app.hold_mode && synth_note_off(&key, note);
}

static void synth_pointer_cancel(void) {
  (void)synth_pointer_release_note();
  synth_app.pointer_pressed = false;
  synth_app.pointer_target.kind = SYNTH_TOUCH_NONE;
}

static bool synth_toggle_note(const solar_os_input_key_event_t *key,
                              int semitone) {
  synth_held_note_t *held = synth_find_held(key, semitone);
  return held != NULL ? synth_release_held(held)
                      : synth_note_on(key, semitone);
}

static bool synth_set_hold_mode(bool enabled) {
  if (synth_app.hold_mode == enabled) {
    return false;
  }
  synth_app.hold_mode = enabled;
  bool changed = true;
  for (size_t i = 0; i < SYNTH_APP_HELD_MAX; i++) {
    synth_held_note_t *held = &synth_app.held[i];
    if (!held->active || held->midi) {
      continue;
    }
    if (enabled) {
      held->release_at_ms = 0U;
    } else {
      changed |= synth_release_held(held);
    }
  }
  return changed;
}

static synth_held_note_t *synth_find_midi_held(uint8_t channel, uint8_t note) {
  for (size_t i = 0; i < SYNTH_APP_HELD_MAX; i++) {
    synth_held_note_t *held = &synth_app.held[i];
    if (held->active && held->midi && held->midi_channel == channel &&
        held->pitch == note) {
      return held;
    }
  }
  return NULL;
}

static bool synth_midi_note_off(uint8_t channel, uint8_t note) {
  synth_held_note_t *held = synth_find_midi_held(channel, note);
  if (held == NULL) {
    return false;
  }
  if (synth_app.midi_sustain[channel]) {
    held->release_pending = true;
    return true;
  }
  return synth_release_held(held);
}

static bool synth_midi_note_on(uint8_t channel, uint8_t note, uint8_t velocity) {
  if (velocity == 0U)
    return synth_midi_note_off(channel, note);
  synth_held_note_t *held = synth_find_midi_held(channel, note);
  if (held == NULL)
    held = synth_allocate_held();
  return synth_press_held(held, (synth_held_note_t){
      .active = true,
      .midi = true,
      .source = SOLAR_OS_INPUT_SOURCE_INVALID,
      .physical_key = SOLAR_OS_INPUT_PHYSICAL_NONE,
      .semitone = note % 12U,
      .velocity = velocity,
      .pitch = note,
      .midi_channel = channel,
  });
}

static bool synth_midi_release_channel(uint8_t channel, bool pending_only) {
  bool changed = false;
  for (size_t i = 0; i < SYNTH_APP_HELD_MAX; i++) {
    synth_held_note_t *held = &synth_app.held[i];
    if (held->active && held->midi && held->midi_channel == channel &&
        (!pending_only || held->release_pending)) {
      changed |= synth_release_held(held);
    }
  }
  return changed;
}

static bool synth_handle_midi_message(const solar_os_midi_message_t *message) {
  if (message == NULL || message->status < 0x80U || message->status >= 0xf0U) {
    return false;
  }
  const uint8_t kind = message->status & 0xf0U;
  const uint8_t channel = message->status & 0x0fU;
  if (kind == 0x90U) {
    return synth_midi_note_on(channel, message->data1, message->data2);
  }
  if (kind == 0x80U) {
    return synth_midi_note_off(channel, message->data1);
  }
  if (kind == 0xb0U && message->data1 == 64U) {
    const bool sustain = message->data2 >= 64U;
    if (synth_app.midi_sustain[channel] == sustain) {
      return false;
    }
    synth_app.midi_sustain[channel] = sustain;
    return sustain ? true : synth_midi_release_channel(channel, true);
  }
  if (kind == 0xb0U && (message->data1 == 120U || message->data1 == 123U)) {
    synth_app.midi_sustain[channel] = false;
    return synth_midi_release_channel(channel, false);
  }
  return false;
}

static void synth_reset_arp(void) {
  synth_release_chord(&synth_app.arp_step.chord);
  synth_app.arp_step = (synth_arp_step_t){0};
}

static const synth_held_note_t *synth_arp_random_note(void) {
  const synth_held_note_t *notes[SYNTH_APP_HELD_MAX];
  size_t count = 0;
  for (size_t i = 0; i < SYNTH_APP_HELD_MAX; i++) {
    const synth_held_note_t *note = &synth_app.held[i];
    if (!note->active)
      continue;
    size_t index = 0;
    while (index < count && notes[index]->pitch != note->pitch)
      index++;
    if (index == count)
      notes[count++] = note;
    else if (note->order > notes[index]->order)
      notes[index] = note;
  }
  return notes[esp_random() % count];
}

static void synth_arp_tick(uint32_t now_ms) {
  if (synth_app.arp_pattern == SYNTH_ARP_OFF)
    return;

  synth_arp_step_t *step = &synth_app.arp_step;
  const synth_held_note_t *lowest = NULL, *highest = NULL;
  const synth_held_note_t *lower = NULL, *higher = NULL;
  bool pitch_held = false;
  for (size_t i = 0; i < SYNTH_APP_HELD_MAX; i++) {
    const synth_held_note_t *note = &synth_app.held[i];
    if (!note->active)
      continue;
    if (lowest == NULL || note->pitch < lowest->pitch ||
        (note->pitch == lowest->pitch && note->order > lowest->order))
      lowest = note;
    if (highest == NULL || note->pitch > highest->pitch ||
        (note->pitch == highest->pitch && note->order > highest->order))
      highest = note;
    if (note->pitch < step->pitch &&
        (lower == NULL || note->pitch > lower->pitch ||
         (note->pitch == lower->pitch && note->order > lower->order)))
      lower = note;
    if (note->pitch > step->pitch &&
        (higher == NULL || note->pitch < higher->pitch ||
         (note->pitch == higher->pitch && note->order > higher->order)))
      higher = note;
    pitch_held |= note->pitch == step->pitch;
  }
  if (lowest == NULL) {
    synth_reset_arp();
    return;
  }
  if (!pitch_held || (int32_t)(now_ms - step->gate_end_ms) >= 0)
    synth_release_chord(&step->chord);
  if (step->running && (int32_t)(now_ms - step->next_step_ms) < 0)
    return;

  const bool starting = !step->running;
  if (starting) {
    step->descending = synth_app.arp_pattern == SYNTH_ARP_DOWN;
    step->next_step_ms = now_ms;
    step->running = true;
  }
  const synth_held_note_t *next;
  if (synth_app.arp_pattern == SYNTH_ARP_RANDOM) {
    next = synth_arp_random_note();
  } else if (starting) {
    next = step->descending ? highest : lowest;
  } else {
    next = step->descending ? lower : higher;
    if (next == NULL && synth_app.arp_pattern == SYNTH_ARP_UP_DOWN &&
        lowest->pitch != highest->pitch) {
      step->descending = !step->descending;
      next = step->descending ? lower : higher;
    }
    if (next == NULL)
      next = step->descending ? highest : lowest;
  }

  const uint32_t interval = 60000U /
      ((uint32_t)synth_app.tempo_bpm << synth_app.arp_division);
  /* Keep the beat aligned across delayed app ticks without firing a burst. */
  const uint32_t elapsed = now_ms - step->next_step_ms;
  const uint32_t advance = starting ? 0U : elapsed / interval + 1U;
  const unsigned boxes_per_step = SYNTH_APP_ARP_BOXES_PER_BEAT >> synth_app.arp_division;
  step->bar_position = (uint8_t)((step->bar_position + advance * boxes_per_step) %
                                 SYNTH_APP_ARP_BOX_COUNT);
  const uint32_t until_next = interval - elapsed % interval;
  const uint32_t gate = interval * synth_app.arp_gate_percent / 100U;
  step->next_step_ms = now_ms + until_next;
  step->gate_end_ms = now_ms + (gate < until_next ? gate : until_next);
  step->pitch = next->pitch;
  if (synth_play_chord(&step->chord, next->pitch, next->velocity,
                       step->previous_frequency_hz))
    step->previous_frequency_hz = step->chord.frequencies[0];
}

static void synth_revoice_held(void) {
  synth_held_note_t *ordered[SYNTH_APP_HELD_MAX];
  size_t count = 0;
  for (size_t i = 0; i < SYNTH_APP_HELD_MAX; i++) {
    synth_held_note_t *held = &synth_app.held[i];
    if (!held->active)
      continue;
    synth_release_chord(&held->chord);
    size_t position = count++;
    while (position > 0U && ordered[position - 1U]->order > held->order) {
      ordered[position] = ordered[position - 1U];
      position--;
    }
    ordered[position] = held;
  }
  if (synth_app.arp_pattern != SYNTH_ARP_OFF)
    return;
  for (size_t i = 0; i < count; i++) {
    synth_held_note_t *held = ordered[i];
    (void)synth_play_chord(&held->chord, held->pitch, held->velocity, 0U);
  }
}

static void synth_midi_subscribe(void) {
  if (synth_app.midi_subscribed) {
    return;
  }
  synth_app.midi_subscription =
      (solar_os_midi_subscription_t)SOLAR_OS_MIDI_SUBSCRIPTION_INIT;
  synth_app.midi_subscribed =
      solar_os_midi_subscribe(SYNTH_APP_OWNER, &synth_app.midi_subscription) ==
      ESP_OK;
}

static void synth_midi_unsubscribe(void) {
  if (synth_app.midi_subscribed) {
    (void)solar_os_midi_unsubscribe(&synth_app.midi_subscription);
  }
  synth_app.midi_subscribed = false;
  synth_app.midi_subscription =
      (solar_os_midi_subscription_t)SOLAR_OS_MIDI_SUBSCRIPTION_INIT;
  memset(synth_app.midi_sustain, 0, sizeof(synth_app.midi_sustain));
}

static void synth_release_all(bool stop) {
  synth_app.pointer_note = -1;
  synth_app.pointer_pressed = false;
  synth_app.pointer_target.kind = SYNTH_TOUCH_NONE;
  if (stop) {
    (void)solar_os_synth_voice_stop(SYNTH_APP_OWNER);
  } else {
    (void)solar_os_synth_voice_all_notes_off(SYNTH_APP_OWNER);
  }
  memset(synth_app.held, 0, sizeof(synth_app.held));
  synth_app.arp_step = (synth_arp_step_t){0};
  synth_app.note_order = 0U;
}

static uint32_t *synth_selected_envelope_value(void) {
  switch (synth_app.selected) {
  case SYNTH_CONTROL_ATTACK:
    return &synth_app.config.attack_ms;
  case SYNTH_CONTROL_DECAY:
    return &synth_app.config.decay_ms;
  case SYNTH_CONTROL_RELEASE:
    return &synth_app.config.release_ms;
  default:
    return NULL;
  }
}

static void synth_adjust_selected(int direction) {
  if (synth_app.selected == SYNTH_CONTROL_WAVE) {
    int waveform = (int)synth_app.config.waveform + direction;
    if (waveform < SOLAR_OS_SYNTH_WAVE_SQUARE) {
      waveform = SOLAR_OS_SYNTH_WAVE_CUSTOM;
    } else if (waveform > SOLAR_OS_SYNTH_WAVE_CUSTOM) {
      waveform = SOLAR_OS_SYNTH_WAVE_SQUARE;
    }
    synth_app.config.waveform = (solar_os_synth_waveform_t)waveform;
  } else if (synth_app.selected == SYNTH_CONTROL_VOLUME) {
    int volume = (int)synth_app.volume + direction * SYNTH_APP_VOLUME_STEP;
    if (volume < 0) {
      volume = 0;
    } else if (volume > 100) {
      volume = 100;
    }
    synth_app.last_error = solar_os_audio_set_volume((uint8_t)volume);
    if (synth_app.last_error == ESP_OK) {
      synth_app.volume = (uint8_t)volume;
    }
    return;
  } else if (synth_app.selected == SYNTH_CONTROL_SUSTAIN) {
    int sustain = (int)synth_app.config.sustain_percent + direction * 5;
    if (sustain < 0) {
      sustain = 0;
    } else if (sustain > 100) {
      sustain = 100;
    }
    synth_app.config.sustain_percent = (uint8_t)sustain;
  } else {
    uint32_t *value = synth_selected_envelope_value();
    if (value != NULL) {
      size_t index = synth_envelope_value_index(*value);
      const size_t count =
          sizeof(synth_envelope_values) / sizeof(synth_envelope_values[0]);
      if (direction > 0 && index + 1 < count) {
        index++;
      } else if (direction < 0 && index > 0) {
        index--;
      }
      *value = synth_envelope_values[index];
    }
  }
  synth_app.last_error =
      solar_os_synth_voice_configure(SYNTH_APP_OWNER, &synth_app.config);
}

static uint32_t *synth_selected_filter_envelope_value(void) {
  switch (synth_app.filter_selected) {
  case SYNTH_FILTER_CONTROL_ATTACK:
    return &synth_app.config.filter.attack_ms;
  case SYNTH_FILTER_CONTROL_DECAY:
    return &synth_app.config.filter.decay_ms;
  case SYNTH_FILTER_CONTROL_RELEASE:
    return &synth_app.config.filter.release_ms;
  default:
    return NULL;
  }
}

static void synth_adjust_filter_selected(int direction) {
  if (synth_app.filter_selected == SYNTH_FILTER_CONTROL_CUTOFF) {
    size_t index =
        synth_filter_cutoff_value_index(synth_app.config.filter.cutoff_hz);
    const size_t count = sizeof(synth_filter_cutoff_values) /
                         sizeof(synth_filter_cutoff_values[0]);
    if (direction > 0 && index + 1U < count) {
      index++;
    } else if (direction < 0 && index > 0U) {
      index--;
    }
    synth_app.config.filter.cutoff_hz = synth_filter_cutoff_values[index];
  } else if (synth_app.filter_selected == SYNTH_FILTER_CONTROL_RESONANCE) {
    int resonance =
        (int)synth_app.config.filter.resonance_percent + direction * 5;
    if (resonance < 0) {
      resonance = 0;
    } else if (resonance > 100) {
      resonance = 100;
    }
    synth_app.config.filter.resonance_percent = (uint8_t)resonance;
  } else if (synth_app.filter_selected == SYNTH_FILTER_CONTROL_AMOUNT) {
    int amount =
        (int)synth_app.config.filter.envelope_amount_percent + direction * 5;
    if (amount < 0) {
      amount = 0;
    } else if (amount > 100) {
      amount = 100;
    }
    synth_app.config.filter.envelope_amount_percent = (uint8_t)amount;
  } else if (synth_app.filter_selected == SYNTH_FILTER_CONTROL_SUSTAIN) {
    int sustain = (int)synth_app.config.filter.sustain_percent + direction * 5;
    if (sustain < 0) {
      sustain = 0;
    } else if (sustain > 100) {
      sustain = 100;
    }
    synth_app.config.filter.sustain_percent = (uint8_t)sustain;
  } else {
    uint32_t *value = synth_selected_filter_envelope_value();
    if (value != NULL) {
      size_t index = synth_envelope_value_index(*value);
      const size_t count =
          sizeof(synth_envelope_values) / sizeof(synth_envelope_values[0]);
      if (direction > 0 && index + 1U < count) {
        index++;
      } else if (direction < 0 && index > 0U) {
        index--;
      }
      *value = synth_envelope_values[index];
    }
  }
  synth_app.last_error =
      solar_os_synth_voice_configure(SYNTH_APP_OWNER, &synth_app.config);
}

static void synth_adjust_oscillator2_selected(int direction) {
  solar_os_synth_oscillator_config_t *oscillator2 =
      &synth_app.config.oscillator2;
  switch (synth_app.oscillator2_selected) {
  case SYNTH_OSCILLATOR2_CONTROL_WAVE: {
    int waveform = (int)oscillator2->waveform + direction;
    if (waveform < SOLAR_OS_SYNTH_WAVE_SQUARE) {
      waveform = SOLAR_OS_SYNTH_WAVE_CUSTOM;
    } else if (waveform > SOLAR_OS_SYNTH_WAVE_CUSTOM) {
      waveform = SOLAR_OS_SYNTH_WAVE_SQUARE;
    }
    oscillator2->waveform = (solar_os_synth_waveform_t)waveform;
    break;
  }
  case SYNTH_OSCILLATOR2_CONTROL_OCTAVE: {
    int octave = oscillator2->octave + direction;
    if (octave < SOLAR_OS_SYNTH_VOICE_OSCILLATOR2_OCTAVE_MIN) {
      octave = SOLAR_OS_SYNTH_VOICE_OSCILLATOR2_OCTAVE_MIN;
    } else if (octave > SOLAR_OS_SYNTH_VOICE_OSCILLATOR2_OCTAVE_MAX) {
      octave = SOLAR_OS_SYNTH_VOICE_OSCILLATOR2_OCTAVE_MAX;
    }
    oscillator2->octave = (int8_t)octave;
    break;
  }
  case SYNTH_OSCILLATOR2_CONTROL_DETUNE: {
    int detune = oscillator2->detune_cents + direction * 5;
    if (detune < SOLAR_OS_SYNTH_VOICE_OSCILLATOR2_DETUNE_MIN_CENTS) {
      detune = SOLAR_OS_SYNTH_VOICE_OSCILLATOR2_DETUNE_MIN_CENTS;
    } else if (detune > SOLAR_OS_SYNTH_VOICE_OSCILLATOR2_DETUNE_MAX_CENTS) {
      detune = SOLAR_OS_SYNTH_VOICE_OSCILLATOR2_DETUNE_MAX_CENTS;
    }
    oscillator2->detune_cents = (int16_t)detune;
    break;
  }
  case SYNTH_OSCILLATOR2_CONTROL_MIX: {
    int mix = oscillator2->mix_percent + direction * 5;
    if (mix < 0) {
      mix = 0;
    } else if (mix > 100) {
      mix = 100;
    }
    oscillator2->mix_percent = (uint8_t)mix;
    break;
  }
  default:
    break;
  }
  synth_app.last_error =
      solar_os_synth_voice_configure(SYNTH_APP_OWNER, &synth_app.config);
}

static size_t synth_glide_value_index(uint16_t value) {
  size_t best = 0U;
  uint32_t best_distance = UINT32_MAX;
  for (size_t i = 0;
       i < sizeof(synth_glide_values) / sizeof(synth_glide_values[0]); i++) {
    const uint32_t candidate = synth_glide_values[i];
    const uint32_t distance =
        candidate > value ? candidate - value : value - candidate;
    if (distance < best_distance) {
      best = i;
      best_distance = distance;
    }
  }
  return best;
}

static void synth_apply_performance(bool release_notes) {
  if (release_notes) {
    synth_release_all(false);
  }
  synth_app.last_error = solar_os_synth_voice_configure_performance(
      SYNTH_APP_OWNER, &synth_app.performance);
}

static void synth_set_arp_pattern(synth_arp_pattern_t pattern) {
  if (pattern == synth_app.arp_pattern)
    return;
  const bool was_enabled = synth_app.arp_pattern != SYNTH_ARP_OFF;
  synth_reset_arp();
  synth_app.arp_pattern = pattern;
  if (was_enabled != (pattern != SYNTH_ARP_OFF))
    synth_revoice_held();
}

static void synth_adjust_mode_selected(int direction) {
  if (synth_app.mode_selected == SYNTH_MODE_CONTROL_VOICES) {
    const bool mono = direction > 0;
    if (synth_app.performance.mono != mono) {
      synth_app.performance.mono = mono;
      synth_apply_performance(true);
    }
    return;
  }
  if (synth_app.mode_selected == SYNTH_MODE_CONTROL_HOLD) {
    (void)synth_set_hold_mode(direction > 0);
    return;
  }
  if (synth_app.mode_selected == SYNTH_MODE_CONTROL_HARMONY) {
    if (!synth_app.performance.mono) {
      synth_app.harmony = (synth_app.harmony + SYNTH_HARMONY_COUNT + direction) %
                          SYNTH_HARMONY_COUNT;
      if (synth_app.arp_pattern == SYNTH_ARP_OFF)
        synth_revoice_held();
    }
    return;
  }
  if (synth_app.mode_selected == SYNTH_MODE_CONTROL_ARP) {
    synth_set_arp_pattern((synth_app.arp_pattern + SYNTH_ARP_COUNT + direction) %
                          SYNTH_ARP_COUNT);
    return;
  }
  if (synth_app.mode_selected == SYNTH_MODE_CONTROL_TEMPO) {
    const int tempo = (int)synth_app.tempo_bpm + direction * (int)SYNTH_APP_TEMPO_STEP;
    if (tempo >= (int)SYNTH_APP_TEMPO_MIN && tempo <= (int)SYNTH_APP_TEMPO_MAX) {
      synth_app.tempo_bpm = (uint16_t)tempo;
      synth_reset_arp();
    }
    return;
  }
  if (synth_app.mode_selected == SYNTH_MODE_CONTROL_DIVISION) {
    synth_app.arp_division = (synth_app.arp_division + SYNTH_DIVISION_COUNT + direction) %
                              SYNTH_DIVISION_COUNT;
    synth_reset_arp();
    return;
  }
  if (synth_app.mode_selected == SYNTH_MODE_CONTROL_GATE) {
    const int gate = (int)synth_app.arp_gate_percent + direction * SYNTH_APP_ARP_GATE_STEP;
    if (gate >= SYNTH_APP_ARP_GATE_MIN && gate <= 100)
      synth_app.arp_gate_percent = (uint8_t)gate;
    return;
  }

  size_t index = synth_glide_value_index(synth_app.performance.glide_ms);
  const size_t count =
      sizeof(synth_glide_values) / sizeof(synth_glide_values[0]);
  if (direction > 0 && index + 1U < count) {
    index++;
  } else if (direction < 0 && index > 0U) {
    index--;
  }
  synth_app.performance.glide_ms = synth_glide_values[index];
  synth_apply_performance(false);
}

static bool synth_activate_mode_selected(void) {
  switch (synth_app.mode_selected) {
  case SYNTH_MODE_CONTROL_VOICES:
    synth_adjust_mode_selected(synth_app.performance.mono ? -1 : 1);
    return true;
  case SYNTH_MODE_CONTROL_HOLD:
    return synth_set_hold_mode(!synth_app.hold_mode);
  case SYNTH_MODE_CONTROL_HARMONY:
  case SYNTH_MODE_CONTROL_ARP:
  case SYNTH_MODE_CONTROL_DIVISION:
    synth_adjust_mode_selected(1);
    return true;
  default:
    return false;
  }
}

static void synth_move_wave_cursor(int direction, size_t step) {
  synth_app.wave_selected = SYNTH_TOUCH_NONE;
  const size_t count = synth_app.wave_steps;
  if (step >= count) {
    step = count / 2U;
  }
  if (direction > 0) {
    synth_app.wave_cursor = (synth_app.wave_cursor + step) % count;
  } else {
    synth_app.wave_cursor =
        (synth_app.wave_cursor + count - (step % count)) % count;
  }
}

static bool synth_handle_wave_control(uint8_t key) {
  switch (key) {
  case SOLAR_OS_KEY_LEFT:
    synth_move_wave_cursor(-1, 1U);
    return true;
  case SOLAR_OS_KEY_RIGHT:
    synth_move_wave_cursor(1, 1U);
    return true;
  case SOLAR_OS_KEY_SHIFT_LEFT:
  case SOLAR_OS_KEY_CTRL_LEFT:
    synth_move_wave_cursor(-1, 8U);
    return true;
  case SOLAR_OS_KEY_SHIFT_RIGHT:
  case SOLAR_OS_KEY_CTRL_RIGHT:
    synth_move_wave_cursor(1, 8U);
    return true;
  case SOLAR_OS_KEY_CTRL_SHIFT_LEFT:
    synth_move_wave_cursor(-1, 32U);
    return true;
  case SOLAR_OS_KEY_CTRL_SHIFT_RIGHT:
    synth_move_wave_cursor(1, 32U);
    return true;
  case SOLAR_OS_KEY_UP:
  case SOLAR_OS_KEY_CTRL_UP:
    if (!synth_adjust_wave_control(synth_app.wave_selected, 1))
      synth_wavetable_draw(1, false);
    return true;
  case SOLAR_OS_KEY_DOWN:
  case SOLAR_OS_KEY_CTRL_DOWN:
    if (!synth_adjust_wave_control(synth_app.wave_selected, -1))
      synth_wavetable_draw(-1, false);
    return true;
  case SOLAR_OS_KEY_SHIFT_UP:
  case SOLAR_OS_KEY_CTRL_SHIFT_UP:
    if (!synth_adjust_wave_control(synth_app.wave_selected, 1))
      synth_wavetable_draw(1, true);
    return true;
  case SOLAR_OS_KEY_SHIFT_DOWN:
  case SOLAR_OS_KEY_CTRL_SHIFT_DOWN:
    if (!synth_adjust_wave_control(synth_app.wave_selected, -1))
      synth_wavetable_draw(-1, true);
    return true;
  case SOLAR_OS_KEY_PAGE_UP:
  case SOLAR_OS_KEY_SHIFT_PAGE_UP:
    if (synth_app.octave < SYNTH_APP_OCTAVE_MAX) {
      synth_app.octave++;
    }
    return true;
  case SOLAR_OS_KEY_PAGE_DOWN:
  case SOLAR_OS_KEY_SHIFT_PAGE_DOWN:
    if (synth_app.octave > SYNTH_APP_OCTAVE_MIN) {
      synth_app.octave--;
    }
    return true;
  case SOLAR_OS_KEY_HOME:
  case SOLAR_OS_KEY_SHIFT_HOME:
  case SOLAR_OS_KEY_CTRL_HOME:
  case SOLAR_OS_KEY_CTRL_SHIFT_HOME:
    synth_app.wave_selected = SYNTH_TOUCH_NONE;
    synth_app.wave_cursor = 0;
    return true;
  case SOLAR_OS_KEY_END:
  case SOLAR_OS_KEY_SHIFT_END:
  case SOLAR_OS_KEY_CTRL_END:
  case SOLAR_OS_KEY_CTRL_SHIFT_END:
    synth_app.wave_selected = SYNTH_TOUCH_NONE;
    synth_app.wave_cursor = synth_app.wave_steps - 1U;
    return true;
  case SOLAR_OS_KEY_ENTER:
    synth_wavetable_cycle_steps(1);
    return true;
  case '+':
  case '=':
    if (synth_app.wave_brush < synth_wavetable_brush_max()) {
      synth_app.wave_brush++;
    }
    return true;
  case '-':
    if (synth_app.wave_brush > 0U) {
      synth_app.wave_brush--;
    }
    return true;
  case 'b':
  case 'B':
    return synth_adjust_wave_control(SYNTH_TOUCH_WAVE_BASELINE, 1);
  case 'r':
  case 'R':
    synth_wavetable_seed(synth_app.baseline, true);
    return true;
  case 'm':
  case 'M':
    synth_wavetable_smooth();
    return true;
  case 'n':
  case 'N':
    synth_wavetable_normalize();
    return true;
  case '0':
    synth_wavetable_seed(SYNTH_BASE_FLAT, true);
    return true;
  case '\b':
  case 0x7fU:
  case SOLAR_OS_KEY_DELETE:
    synth_wavetable_undo();
    return true;
  default:
    return false;
  }
}

static bool synth_handle_filter_control(uint8_t key) {
  switch (key) {
  case SOLAR_OS_KEY_LEFT:
  case SOLAR_OS_KEY_CTRL_LEFT:
  case SOLAR_OS_KEY_SHIFT_LEFT:
    synth_app.filter_selected =
        synth_app.filter_selected == 0
            ? SYNTH_FILTER_CONTROL_COUNT - 1
            : (synth_filter_control_t)(synth_app.filter_selected - 1);
    return true;
  case SOLAR_OS_KEY_RIGHT:
  case SOLAR_OS_KEY_CTRL_RIGHT:
  case SOLAR_OS_KEY_SHIFT_RIGHT:
    synth_app.filter_selected =
        (synth_filter_control_t)((synth_app.filter_selected + 1) %
                                 SYNTH_FILTER_CONTROL_COUNT);
    return true;
  case SOLAR_OS_KEY_UP:
  case SOLAR_OS_KEY_CTRL_UP:
  case SOLAR_OS_KEY_SHIFT_UP:
    synth_adjust_filter_selected(1);
    return true;
  case SOLAR_OS_KEY_DOWN:
  case SOLAR_OS_KEY_CTRL_DOWN:
  case SOLAR_OS_KEY_SHIFT_DOWN:
    synth_adjust_filter_selected(-1);
    return true;
  case SOLAR_OS_KEY_PAGE_UP:
  case SOLAR_OS_KEY_SHIFT_PAGE_UP:
    if (synth_app.octave < SYNTH_APP_OCTAVE_MAX) {
      synth_app.octave++;
    }
    return true;
  case SOLAR_OS_KEY_PAGE_DOWN:
  case SOLAR_OS_KEY_SHIFT_PAGE_DOWN:
    if (synth_app.octave > SYNTH_APP_OCTAVE_MIN) {
      synth_app.octave--;
    }
    return true;
  case '+':
  case '=':
    if (synth_app.velocity <=
        SOLAR_OS_SYNTH_VOICE_VELOCITY_MAX - SYNTH_APP_VELOCITY_STEP) {
      synth_app.velocity += SYNTH_APP_VELOCITY_STEP;
    } else {
      synth_app.velocity = SOLAR_OS_SYNTH_VOICE_VELOCITY_MAX;
    }
    return true;
  case '-':
    if (synth_app.velocity > SYNTH_APP_VELOCITY_STEP) {
      synth_app.velocity -= SYNTH_APP_VELOCITY_STEP;
    } else {
      synth_app.velocity = 1;
    }
    return true;
  default:
    return false;
  }
}

static bool synth_handle_oscillator2_control(uint8_t key) {
  switch (key) {
  case SOLAR_OS_KEY_LEFT:
  case SOLAR_OS_KEY_CTRL_LEFT:
  case SOLAR_OS_KEY_SHIFT_LEFT:
    synth_app.oscillator2_selected =
        synth_app.oscillator2_selected == 0
            ? SYNTH_OSCILLATOR2_CONTROL_COUNT - 1
            : (synth_oscillator2_control_t)(synth_app.oscillator2_selected - 1);
    return true;
  case SOLAR_OS_KEY_RIGHT:
  case SOLAR_OS_KEY_CTRL_RIGHT:
  case SOLAR_OS_KEY_SHIFT_RIGHT:
    synth_app.oscillator2_selected =
        (synth_oscillator2_control_t)((synth_app.oscillator2_selected + 1) %
                                      SYNTH_OSCILLATOR2_CONTROL_COUNT);
    return true;
  case SOLAR_OS_KEY_UP:
  case SOLAR_OS_KEY_CTRL_UP:
  case SOLAR_OS_KEY_SHIFT_UP:
    synth_adjust_oscillator2_selected(1);
    return true;
  case SOLAR_OS_KEY_DOWN:
  case SOLAR_OS_KEY_CTRL_DOWN:
  case SOLAR_OS_KEY_SHIFT_DOWN:
    synth_adjust_oscillator2_selected(-1);
    return true;
  case SOLAR_OS_KEY_PAGE_UP:
  case SOLAR_OS_KEY_SHIFT_PAGE_UP:
    if (synth_app.octave < SYNTH_APP_OCTAVE_MAX) {
      synth_app.octave++;
    }
    return true;
  case SOLAR_OS_KEY_PAGE_DOWN:
  case SOLAR_OS_KEY_SHIFT_PAGE_DOWN:
    if (synth_app.octave > SYNTH_APP_OCTAVE_MIN) {
      synth_app.octave--;
    }
    return true;
  case '+':
  case '=':
    if (synth_app.velocity <=
        SOLAR_OS_SYNTH_VOICE_VELOCITY_MAX - SYNTH_APP_VELOCITY_STEP) {
      synth_app.velocity += SYNTH_APP_VELOCITY_STEP;
    } else {
      synth_app.velocity = SOLAR_OS_SYNTH_VOICE_VELOCITY_MAX;
    }
    return true;
  case '-':
    if (synth_app.velocity > SYNTH_APP_VELOCITY_STEP) {
      synth_app.velocity -= SYNTH_APP_VELOCITY_STEP;
    } else {
      synth_app.velocity = 1;
    }
    return true;
  default:
    return false;
  }
}

static bool synth_handle_preset_control(uint8_t key) {
  const size_t row = synth_app.preset_selected % SYNTH_APP_FACTORY_PRESET_COUNT;
  const bool user = synth_app.preset_selected >= SYNTH_APP_FACTORY_PRESET_COUNT;
  switch (key) {
  case SOLAR_OS_KEY_LEFT:
  case SOLAR_OS_KEY_CTRL_LEFT:
  case SOLAR_OS_KEY_SHIFT_LEFT:
    synth_select_preset_bank(false);
    return true;
  case SOLAR_OS_KEY_RIGHT:
  case SOLAR_OS_KEY_CTRL_RIGHT:
  case SOLAR_OS_KEY_SHIFT_RIGHT:
    synth_select_preset_bank(true);
    return true;
  case SOLAR_OS_KEY_UP:
  case SOLAR_OS_KEY_CTRL_UP:
  case SOLAR_OS_KEY_SHIFT_UP: {
    const size_t previous = (row + SYNTH_APP_FACTORY_PRESET_COUNT - 1U) %
                            SYNTH_APP_FACTORY_PRESET_COUNT;
    synth_app.preset_selected =
        (user ? SYNTH_APP_FACTORY_PRESET_COUNT : 0U) + previous;
    return true;
  }
  case SOLAR_OS_KEY_DOWN:
  case SOLAR_OS_KEY_CTRL_DOWN:
  case SOLAR_OS_KEY_SHIFT_DOWN: {
    const size_t next = (row + 1U) % SYNTH_APP_FACTORY_PRESET_COUNT;
    synth_app.preset_selected =
        (user ? SYNTH_APP_FACTORY_PRESET_COUNT : 0U) + next;
    return true;
  }
  case SOLAR_OS_KEY_ENTER:
    synth_preset_load_selected();
    return true;
  case 'v':
  case 'V':
    synth_preset_save_selected();
    return true;
  case SOLAR_OS_KEY_PAGE_UP:
  case SOLAR_OS_KEY_SHIFT_PAGE_UP:
    if (synth_app.octave < SYNTH_APP_OCTAVE_MAX) {
      synth_app.octave++;
    }
    return true;
  case SOLAR_OS_KEY_PAGE_DOWN:
  case SOLAR_OS_KEY_SHIFT_PAGE_DOWN:
    if (synth_app.octave > SYNTH_APP_OCTAVE_MIN) {
      synth_app.octave--;
    }
    return true;
  case '+':
  case '=':
    if (synth_app.velocity <=
        SOLAR_OS_SYNTH_VOICE_VELOCITY_MAX - SYNTH_APP_VELOCITY_STEP) {
      synth_app.velocity += SYNTH_APP_VELOCITY_STEP;
    } else {
      synth_app.velocity = SOLAR_OS_SYNTH_VOICE_VELOCITY_MAX;
    }
    return true;
  case '-':
    if (synth_app.velocity > SYNTH_APP_VELOCITY_STEP) {
      synth_app.velocity -= SYNTH_APP_VELOCITY_STEP;
    } else {
      synth_app.velocity = 1;
    }
    return true;
  default:
    return false;
  }
}

static bool synth_handle_mode_control(uint8_t key) {
  switch (key) {
  case SOLAR_OS_KEY_LEFT:
  case SOLAR_OS_KEY_CTRL_LEFT:
  case SOLAR_OS_KEY_SHIFT_LEFT:
    synth_app.mode_selected =
        synth_app.mode_selected == 0
            ? SYNTH_MODE_CONTROL_COUNT - 1
            : (synth_mode_control_t)(synth_app.mode_selected - 1);
    return true;
  case SOLAR_OS_KEY_RIGHT:
  case SOLAR_OS_KEY_CTRL_RIGHT:
  case SOLAR_OS_KEY_SHIFT_RIGHT:
    synth_app.mode_selected = (synth_mode_control_t)(
        (synth_app.mode_selected + 1) % SYNTH_MODE_CONTROL_COUNT);
    return true;
  case SOLAR_OS_KEY_UP:
  case SOLAR_OS_KEY_CTRL_UP:
  case SOLAR_OS_KEY_SHIFT_UP:
    synth_adjust_mode_selected(1);
    return true;
  case SOLAR_OS_KEY_DOWN:
  case SOLAR_OS_KEY_CTRL_DOWN:
  case SOLAR_OS_KEY_SHIFT_DOWN:
    synth_adjust_mode_selected(-1);
    return true;
  case SOLAR_OS_KEY_ENTER:
    return synth_activate_mode_selected();
  case SOLAR_OS_KEY_PAGE_UP:
  case SOLAR_OS_KEY_SHIFT_PAGE_UP:
    if (synth_app.octave < SYNTH_APP_OCTAVE_MAX) {
      synth_app.octave++;
    }
    return true;
  case SOLAR_OS_KEY_PAGE_DOWN:
  case SOLAR_OS_KEY_SHIFT_PAGE_DOWN:
    if (synth_app.octave > SYNTH_APP_OCTAVE_MIN) {
      synth_app.octave--;
    }
    return true;
  default:
    return false;
  }
}

static void synth_select_tab(synth_tab_t tab) {
  synth_app.tab = tab;
  synth_app.pointer_target.kind = SYNTH_TOUCH_NONE;
}

static bool synth_handle_control(solar_os_context_t *ctx, uint8_t key) {
  if (key == SOLAR_OS_KEY_APP_EXIT || key == SOLAR_OS_KEY_ESCAPE) {
    solar_os_context_finish(ctx, 0, NULL);
    return true;
  }
  synth_app.compact_parameter_valid = false;
  if (!synth_app.pointer_pressed)
    synth_app.pointer_target.kind = SYNTH_TOUCH_NONE;
  if (key == '\t') {
    synth_select_tab((synth_tab_t)((synth_app.tab + 1) % SYNTH_TAB_COUNT));
    return true;
  }
  if (key >= '1' && key < '1' + SYNTH_TAB_COUNT) {
    synth_select_tab((synth_tab_t)(key - '1'));
    return true;
  }
  if (key == '1' + SYNTH_TAB_COUNT) {
    synth_pointer_cancel();
    synth_app.keyboard_visible = true;
    return true;
  }
  if (key == 'x' || key == 'X') {
    synth_pointer_cancel();
    synth_app.keyboard_visible = !synth_app.keyboard_visible;
    return true;
  }
  if (synth_app.tab == SYNTH_TAB_WAVE) {
    return synth_handle_wave_control(key);
  }
  if (synth_app.tab == SYNTH_TAB_FILTER) {
    return synth_handle_filter_control(key);
  }
  if (synth_app.tab == SYNTH_TAB_OSCILLATOR2) {
    return synth_handle_oscillator2_control(key);
  }
  if (synth_app.tab == SYNTH_TAB_PRESET) {
    return synth_handle_preset_control(key);
  }
  if (synth_app.tab == SYNTH_TAB_MODE) {
    return synth_handle_mode_control(key);
  }

  switch (key) {
  case SOLAR_OS_KEY_LEFT:
  case SOLAR_OS_KEY_CTRL_LEFT:
  case SOLAR_OS_KEY_SHIFT_LEFT:
    if (synth_app.tab == SYNTH_TAB_SCOPE)
      return false;
    synth_app.selected = synth_app.selected == 0
                             ? SYNTH_CONTROL_COUNT - 1
                             : (synth_control_t)(synth_app.selected - 1);
    return true;
  case SOLAR_OS_KEY_RIGHT:
  case SOLAR_OS_KEY_CTRL_RIGHT:
  case SOLAR_OS_KEY_SHIFT_RIGHT:
    if (synth_app.tab == SYNTH_TAB_SCOPE)
      return false;
    synth_app.selected =
        (synth_control_t)((synth_app.selected + 1) % SYNTH_CONTROL_COUNT);
    return true;
  case SOLAR_OS_KEY_UP:
  case SOLAR_OS_KEY_CTRL_UP:
  case SOLAR_OS_KEY_SHIFT_UP:
    if (synth_app.tab == SYNTH_TAB_SCOPE)
      return false;
    synth_adjust_selected(1);
    return true;
  case SOLAR_OS_KEY_DOWN:
  case SOLAR_OS_KEY_CTRL_DOWN:
  case SOLAR_OS_KEY_SHIFT_DOWN:
    if (synth_app.tab == SYNTH_TAB_SCOPE)
      return false;
    synth_adjust_selected(-1);
    return true;
  case SOLAR_OS_KEY_PAGE_UP:
  case SOLAR_OS_KEY_SHIFT_PAGE_UP:
    if (synth_app.octave < SYNTH_APP_OCTAVE_MAX) {
      synth_app.octave++;
    }
    return true;
  case SOLAR_OS_KEY_PAGE_DOWN:
  case SOLAR_OS_KEY_SHIFT_PAGE_DOWN:
    if (synth_app.octave > SYNTH_APP_OCTAVE_MIN) {
      synth_app.octave--;
    }
    return true;
  case '+':
  case '=':
    if (synth_app.velocity <=
        SOLAR_OS_SYNTH_VOICE_VELOCITY_MAX - SYNTH_APP_VELOCITY_STEP) {
      synth_app.velocity += SYNTH_APP_VELOCITY_STEP;
    } else {
      synth_app.velocity = SOLAR_OS_SYNTH_VOICE_VELOCITY_MAX;
    }
    return true;
  case '-':
    if (synth_app.velocity > SYNTH_APP_VELOCITY_STEP) {
      synth_app.velocity -= SYNTH_APP_VELOCITY_STEP;
    } else {
      synth_app.velocity = 1;
    }
    return true;
  default:
    return false;
  }
}

static bool synth_touch_wave(int x, int y) {
  const solar_os_display_rect_t *rect = &synth_app.pointer_target.rect;
  const int right = rect->width - 1, amplitude = (rect->height - 1) / 2;
  if (right <= 0 || amplitude <= 0)
    return false;
  int column = x - rect->x;
  if (column < 0)
    column = 0;
  if (column > right)
    column = right;
  size_t index = ((size_t)column * synth_app.wave_steps + right / 2U) / right;
  if (index >= synth_app.wave_steps)
    index = synth_app.wave_steps - 1U;
  int32_t sample = (int32_t)(rect->y + amplitude - y) * 32767 / amplitude;
  if (sample > 32767)
    sample = 32767;
  if (sample < -32767)
    sample = -32767;
  const bool changed =
      synth_app.wave_cursor != index || synth_app.wavetable[index] != sample;
  if (!changed)
    return false;
  synth_app.wave_cursor = index;
  const int radius = synth_app.wave_brush;
  for (int offset = -radius; offset <= radius; offset++) {
    const size_t point =
        (index + synth_app.wave_steps + offset) % synth_app.wave_steps;
    const int weight = radius + 1 - (offset < 0 ? -offset : offset);
    synth_app.wavetable[point] +=
        (sample - synth_app.wavetable[point]) * weight / (radius + 1);
  }
  synth_wavetable_commit();
  return true;
}

static bool synth_touch_select(void) {
  const synth_touch_target_t *target = &synth_app.pointer_target;
  switch (target->kind) {
  case SYNTH_TOUCH_KEYBOARD:
    synth_pointer_cancel();
    synth_app.keyboard_visible = !synth_app.keyboard_visible;
    break;
  case SYNTH_TOUCH_PLAY:
    synth_app.selected = (synth_control_t)target->control;
    break;
  case SYNTH_TOUCH_FILTER:
    synth_app.filter_selected = (synth_filter_control_t)target->control;
    break;
  case SYNTH_TOUCH_OSCILLATOR2:
    synth_app.oscillator2_selected =
        (synth_oscillator2_control_t)target->control;
    break;
  case SYNTH_TOUCH_MODE:
    synth_app.mode_selected = (synth_mode_control_t)target->control;
    break;
  case SYNTH_TOUCH_PRESET_BANK:
    synth_select_preset_bank(target->control != 0U);
    break;
  case SYNTH_TOUCH_PRESET:
    synth_app.preset_selected = target->control;
    break;
  case SYNTH_TOUCH_PRESET_LOAD:
    synth_preset_load_selected();
    break;
  case SYNTH_TOUCH_PRESET_SAVE:
    synth_preset_save_selected();
    break;
  case SYNTH_TOUCH_WAVE_GRAPH:
    synth_app.wave_selected = SYNTH_TOUCH_NONE;
    synth_wavetable_snapshot();
    (void)synth_touch_wave(synth_app.pointer_x, synth_app.pointer_y);
    break;
  case SYNTH_TOUCH_WAVE_BASELINE:
  case SYNTH_TOUCH_WAVE_STEPS:
    synth_app.wave_selected = target->kind;
    break;
  default:
    return false;
  }
  return true;
}

static bool synth_touch_adjust(int direction) {
  const synth_touch_target_t *target = &synth_app.pointer_target;
  switch (target->kind) {
  case SYNTH_TOUCH_PLAY:
    synth_app.selected = (synth_control_t)target->control;
    synth_adjust_selected(direction);
    break;
  case SYNTH_TOUCH_FILTER:
    synth_app.filter_selected = (synth_filter_control_t)target->control;
    synth_adjust_filter_selected(direction);
    break;
  case SYNTH_TOUCH_OSCILLATOR2:
    synth_app.oscillator2_selected =
        (synth_oscillator2_control_t)target->control;
    synth_adjust_oscillator2_selected(direction);
    break;
  case SYNTH_TOUCH_MODE:
    synth_app.mode_selected = (synth_mode_control_t)target->control;
    synth_adjust_mode_selected(direction);
    break;
  case SYNTH_TOUCH_WAVE_BASELINE:
  case SYNTH_TOUCH_WAVE_STEPS:
    return synth_adjust_wave_control(target->kind, direction);
  default:
    return false;
  }
  return true;
}

static bool synth_pointer_event(solar_os_context_t *ctx,
                                const solar_os_input_pointer_event_t *pointer) {
  solar_os_gfx_t *gfx = solar_os_context_gfx(ctx);
  if (synth_app.headless || synth_app.suspended || gfx == NULL)
    return false;
  if (synth_app.pointer_pressed &&
      (pointer->source != synth_app.pointer_source ||
       pointer->pointer_id != synth_app.pointer_id))
    return false;
  const int width = synth_app.view.width;
  const int height = synth_app.view.height;
  if (width <= 0 || height <= 0)
    return false;
  if (pointer->mode == SOLAR_OS_INPUT_POINTER_ABSOLUTE) {
    synth_app.pointer_x = pointer->x;
    synth_app.pointer_y = pointer->y;
  } else {
    synth_app.pointer_x += pointer->delta_x;
    synth_app.pointer_y += pointer->delta_y;
    if (synth_app.pointer_x < 0)
      synth_app.pointer_x = 0;
    if (synth_app.pointer_y < 0)
      synth_app.pointer_y = 0;
    if (synth_app.pointer_x >= width)
      synth_app.pointer_x = width - 1;
    if (synth_app.pointer_y >= height)
      synth_app.pointer_y = height - 1;
  }
  bool changed = false, performance = false;
  if (pointer->action == SOLAR_OS_INPUT_POINTER_RELEASE ||
      !(pointer->buttons & SOLAR_OS_INPUT_POINTER_BUTTON_PRIMARY)) {
    if (!synth_app.pointer_pressed)
      return false;
    changed = synth_pointer_release_note();
    synth_app.pointer_pressed = false;
    synth_render_changed(ctx, changed, changed, synth_now_ms());
    return true;
  }
  if (pointer->action == SOLAR_OS_INPUT_POINTER_PRESS &&
      !synth_app.pointer_pressed) {
    synth_pointer_cancel();
    synth_app.pointer_source = pointer->source;
    synth_app.pointer_id = pointer->pointer_id;
    synth_app.pointer_pressed = true;
    synth_app.pointer_dragging = false;
    synth_app.pointer_drag_y = synth_app.pointer_y;
    synth_app.compact_parameter_valid = false;
    const int tab = synth_app.keyboard_visible
                        ? -1
                        : synth_tab_at(width, height, synth_app.pointer_x,
                                       synth_app.pointer_y);
    if (tab >= 0) {
      if (tab == SYNTH_TAB_COUNT) {
        synth_pointer_cancel();
        synth_app.keyboard_visible = true;
      } else {
        synth_select_tab((synth_tab_t)tab);
      }
      changed = true;
    } else if (synth_touch_target_at(synth_app.pointer_x, synth_app.pointer_y,
                                     &synth_app.pointer_target)) {
      changed = synth_touch_select();
    }
  }
  if (!synth_app.pointer_pressed) {
    synth_render_changed(ctx, changed, false, synth_now_ms());
    return changed;
  }
  if (synth_app.keyboard_visible &&
      synth_app.pointer_target.kind == SYNTH_TOUCH_NONE) {
    const int note = synth_piano_note_at(width, height, synth_app.pointer_x,
                                         synth_app.pointer_y);
    if (note != synth_app.pointer_note) {
      changed |= synth_pointer_release_note();
      if (note >= 0) {
        synth_app.pointer_note = note;
        const solar_os_input_key_event_t key = synth_pointer_key(note);
        changed |= synth_app.hold_mode ? synth_toggle_note(&key, note)
                                       : synth_note_on(&key, note);
      }
      performance = true;
    }
  } else if (pointer->action == SOLAR_OS_INPUT_POINTER_MOVE) {
    if (synth_app.pointer_target.kind == SYNTH_TOUCH_WAVE_GRAPH) {
      changed |= synth_touch_wave(synth_app.pointer_x, synth_app.pointer_y);
    } else {
      const int step = height / 80 > 3 ? height / 80 : 3;
      int steps = (synth_app.pointer_drag_y - synth_app.pointer_y) / step;
      if (!synth_app.pointer_dragging) {
        if (steps >= 2 || steps <= -2) {
          const int dead_zone = steps > 0 ? 1 : -1;
          synth_app.pointer_drag_y -= dead_zone * step;
          steps -= dead_zone;
          synth_app.pointer_dragging = true;
        } else {
          steps = 0;
        }
      }
      if (steps > 32)
        steps = 32;
      if (steps < -32)
        steps = -32;
      synth_app.pointer_drag_y -= steps * step;
      for (int i = 0; i < (steps < 0 ? -steps : steps); i++)
        changed |= synth_touch_adjust(steps > 0 ? 1 : -1);
    }
  }
  synth_render_changed(ctx, changed, performance, synth_now_ms());
  return changed || synth_app.pointer_pressed;
}

static void synth_start_display(solar_os_context_t *ctx) {
  solar_os_gfx_t *gfx = solar_os_context_gfx(ctx);
  if (gfx == NULL)
    return;
  synth_presenter_t *presenter = &synth_app.presenter;
  if (presenter->task == NULL) {
    presenter->done = false;
    atomic_init(&presenter->busy, false);
    atomic_init(&presenter->stopping, false);
    if (solar_os_task_create_pinned_internal(
            synth_presenter_worker, "synth_display", SYNTH_APP_PRESENT_STACK,
            presenter, tskIDLE_PRIORITY + 1U, &presenter->task,
            tskNO_AFFINITY, SOLAR_OS_TASK_ROLE_FOREGROUND) != pdPASS) {
      solar_os_context_finish(ctx, 1, "synth: could not start display worker");
      return;
    }
    solar_os_context_set_graphics_active(ctx, true);
  }
  synth_render(gfx, true, false, synth_now_ms());
}

static esp_err_t synth_start(solar_os_context_t *ctx) {
  const int argc = solar_os_context_argc(ctx);
  const bool headless =
      argc == 2 && strcmp(solar_os_context_argv(ctx, 1), "--headless") == 0;
  const bool tabs =
      argc == 2 && strcmp(solar_os_context_argv(ctx, 1), "--tabs") == 0;
  if (argc > 2 || (argc == 2 && !headless && !tabs)) {
    return ESP_ERR_INVALID_ARG;
  }
  if (!headless) {
    if (solar_os_shell_io_kind(solar_os_context_shell_io(ctx)) ==
        SOLAR_OS_SHELL_IO_KIND_PORT) {
      solar_os_context_finish(ctx, 1,
          "synth: use synth --headless or session create synth <display-target>");
      return ESP_ERR_NOT_SUPPORTED;
    }
    if (solar_os_context_gfx(ctx) == NULL) {
      return ESP_ERR_INVALID_STATE;
    }
  }

  memset(&synth_app, 0, sizeof(synth_app));
  synth_app.headless = headless;
  solar_os_context_set_app_class(
      ctx,
      synth_app.headless ? SOLAR_OS_APP_CLASS_TUI : SOLAR_OS_APP_CLASS_GUI);
  synth_app.midi_subscription =
      (solar_os_midi_subscription_t)SOLAR_OS_MIDI_SUBSCRIPTION_INIT;
  synth_app.config = synth_default_config();
  synth_app.performance = synth_default_performance();
  synth_app.tempo_bpm = 120U;
  synth_app.arp_division = SYNTH_DIVISION_EIGHTH;
  synth_app.arp_gate_percent = SYNTH_APP_ARP_GATE_DEFAULT;
  synth_app.octave = 4;
  synth_app.velocity = SOLAR_OS_SYNTH_VOICE_DEFAULT_VELOCITY;
  synth_app.keyboard_visible = !tabs;
  synth_app.pointer_note = -1;
  synth_app.tab = SYNTH_TAB_PLAY;
  synth_app.baseline = SYNTH_BASE_SQUARE;
  synth_app.wave_steps = SYNTH_APP_DEFAULT_WAVE_STEPS;
  synth_app.wave_cursor = synth_app.wave_steps / 4U;
  synth_app.wave_brush = 1U;
  synth_app.preset_message[0] = '\0';
  synth_preset_scan_slots();
  synth_wavetable_fill(synth_app.baseline);
  solar_os_audio_status_t audio_status;
  solar_os_audio_get_status(&audio_status);
  synth_app.volume = audio_status.volume;
  synth_app.last_error = synth_wavetable_upload();
  if (synth_app.last_error == ESP_OK) {
    synth_app.last_error =
        solar_os_synth_voice_configure(SYNTH_APP_OWNER, &synth_app.config);
  }
  synth_midi_subscribe();
  if (synth_app.last_error == ESP_OK) {
    synth_app.last_error = solar_os_synth_voice_configure_performance(
        SYNTH_APP_OWNER, &synth_app.performance);
  }
  if (synth_app.last_error != ESP_OK) {
    char message[SOLAR_OS_CONTEXT_STATUS_MESSAGE_MAX];
    snprintf(message, sizeof(message), "synth: start failed: %s",
             esp_err_to_name(synth_app.last_error));
    solar_os_context_finish(ctx, 1, message);
    return ESP_OK;
  }
  synth_parameters_register();
  if (!synth_app.headless)
    synth_start_display(ctx);
  return ESP_OK;
}

static void synth_stop(solar_os_context_t *ctx) {
  synth_parameters_unregister();
  synth_midi_unsubscribe();
  synth_release_all(true);
  synth_app.suspended = false;
  if (!synth_app.headless) {
    synth_stop_presenter();
    solar_os_context_set_graphics_active(ctx, false);
  }
}

static void synth_suspend(solar_os_context_t *ctx) {
  synth_parameters_unregister();
  synth_midi_unsubscribe();
  synth_release_all(true);
  synth_app.suspended = true;
  if (!synth_app.headless) {
    synth_stop_presenter();
    solar_os_context_set_graphics_active(ctx, false);
  }
}

static void synth_resume(solar_os_context_t *ctx) {
  synth_app.suspended = false;
  synth_app.last_error = synth_wavetable_upload();
  if (synth_app.last_error == ESP_OK) {
    synth_app.last_error =
        solar_os_synth_voice_configure(SYNTH_APP_OWNER, &synth_app.config);
  }
  synth_midi_subscribe();
  if (synth_app.last_error == ESP_OK) {
    synth_app.last_error = solar_os_synth_voice_configure_performance(
        SYNTH_APP_OWNER, &synth_app.performance);
  }
  synth_parameters_register();
  if (!synth_app.headless)
    synth_start_display(ctx);
}

static bool synth_event(solar_os_context_t *ctx,
                        const solar_os_event_t *event) {
  if (event == NULL) {
    return false;
  }

  if (event->type == SOLAR_OS_EVENT_POINTER) {
    return synth_pointer_event(ctx, &event->data.pointer);
  }

  if (event->type == SOLAR_OS_EVENT_KEY) {
    const solar_os_input_key_event_t *key = &event->data.key;
    const int semitone = synth_semitone_for_key(key);
    bool changed = false;
    bool performance_activity = false;
    if (semitone >= 0) {
      if (key->action == SOLAR_OS_INPUT_KEY_PRESS) {
        performance_activity = true;
        changed = synth_app.hold_mode ? synth_toggle_note(key, semitone)
                                      : synth_note_on(key, semitone);
      } else if (key->action == SOLAR_OS_INPUT_KEY_RELEASE &&
                 !synth_app.hold_mode) {
        performance_activity = true;
        changed = synth_note_off(key, semitone);
      }
    } else if (key->action == SOLAR_OS_INPUT_KEY_REPEAT &&
               (key->key == 'x' || key->key == 'X')) {
      changed = false;
    } else if (key->action != SOLAR_OS_INPUT_KEY_RELEASE) {
      changed = synth_handle_control(ctx, key->key);
    }
    synth_render_changed(ctx, changed, performance_activity, synth_now_ms());
    return true;
  }

  if (event->type == SOLAR_OS_EVENT_CHAR) {
    solar_os_input_key_event_t key = {
        .key = (uint8_t)event->data.ch,
        .action = SOLAR_OS_INPUT_KEY_PRESS,
    };
    const int semitone = synth_semitone_for_key(&key);
    const bool changed =
        semitone >= 0
            ? (synth_app.hold_mode ? synth_toggle_note(&key, semitone)
                                   : synth_note_on(&key, semitone))
            : synth_handle_control(ctx, key.key);
    synth_render_changed(ctx, changed, semitone >= 0, synth_now_ms());
    return true;
  }

  if (event->type == SOLAR_OS_EVENT_TICK) {
    const bool editor_changed = synth_app.parameter_dirty;
    bool notes_changed = false;
    bool performance_activity = false;
    synth_app.parameter_dirty = false;
    if (synth_app.midi_subscribed) {
      solar_os_midi_message_t message;
      while (solar_os_midi_receive(&synth_app.midi_subscription, &message) ==
             ESP_OK) {
        performance_activity = true;
        notes_changed |= synth_handle_midi_message(&message);
      }
    }
    for (size_t i = 0; i < SYNTH_APP_HELD_MAX; i++) {
      synth_held_note_t *held = &synth_app.held[i];
      if (held->active && held->release_at_ms != 0 &&
          (int32_t)(event->data.tick_ms - held->release_at_ms) >= 0) {
        const bool released = synth_release_held(held);
        notes_changed |= released;
        performance_activity |= released;
      }
    }

    const uint32_t now_ms = event->data.tick_ms;
    const esp_err_t previous_error = synth_app.last_error;
    synth_arp_tick(now_ms);
    notes_changed |= synth_app.last_error != previous_error;
    if (performance_activity)
      synth_app.last_performance_ms = now_ms;
    solar_os_gfx_t *gfx = solar_os_context_gfx(ctx);
    if (gfx != NULL && !synth_app.headless && !synth_app.suspended)
      synth_render_tick(gfx, editor_changed, notes_changed, now_ms);
    return true;
  }

  if (event->type == SOLAR_OS_EVENT_RESUME) {
    synth_resume(ctx);
    return true;
  }
  return false;
}

const solar_os_app_t solar_os_synth_app = {
    .name = "synth",
    .summary = "synthesizer and sound designer",
    .app_class = SOLAR_OS_APP_CLASS_TUI,
    .flags = SOLAR_OS_APP_FLAG_RESUMABLE | SOLAR_OS_APP_FLAG_KEY_EVENTS |
             SOLAR_OS_APP_FLAG_POINTER_EVENTS,
    .start = synth_start,
    .suspend = synth_suspend,
    .resume = synth_resume,
    .stop = synth_stop,
    .event = synth_event,
    .state_slot = &synth_app_state,
    .state_size = sizeof(synth_app_state_t),
    .state_storage = SOLAR_OS_APP_STATE_EXTERNAL_PREFERRED,
    .tick_interval_ms = 5U,
    .tick_deadline_ms = 10U,
};
