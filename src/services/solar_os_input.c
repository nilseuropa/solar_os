#include "solar_os_input.h"
#include "solar_os_input_composition.h"
#include "solar_os_input_route.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "esp_attr.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "nvs.h"
#include "solar_os_keyboard_layouts_generated.h"
#include "solar_os_keys.h"
#include "solar_os_memory.h"

#define INPUT_SOURCE_MAX 8U
#define INPUT_QUEUE_MAX 64U
#define INPUT_POINTER_QUEUE_MAX 32U
#define INPUT_AXIS_QUEUE_MAX 32U
#define INPUT_GESTURE_QUEUE_MAX 32U
#define INPUT_GESTURE_OBSERVER_MAX 4U
#define INPUT_REPEAT_RATE_DEFAULT 15U
#define INPUT_REPEAT_DELAY_DEFAULT_MS 450U
#define INPUT_NVS_NAMESPACE "input"
#define INPUT_NVS_REPEAT_RATE_KEY "repeat_cps"
#define INPUT_NVS_REPEAT_DELAY_KEY "repeat_delay"
#define INPUT_NVS_LAYOUT_KEY "layout"
#define INPUT_NVS_LAYOUTS_KEY "layouts"
#define INPUT_NVS_CALIBRATION_VERSION 1U
#define INPUT_LEGACY_NVS_NAMESPACE "blekbd"
#define INPUT_POINTER_CAPABILITIES \
    (SOLAR_OS_INPUT_CAP_POINTER_ABSOLUTE | SOLAR_OS_INPUT_CAP_POINTER_RELATIVE)
#define INPUT_TOUCH_GESTURES \
    (SOLAR_OS_INPUT_GESTURE_MASK(SOLAR_OS_INPUT_GESTURE_TAP) | \
     SOLAR_OS_INPUT_GESTURE_MASK(SOLAR_OS_INPUT_GESTURE_DOUBLE_TAP) | \
     SOLAR_OS_INPUT_GESTURE_MASK(SOLAR_OS_INPUT_GESTURE_HOLD) | \
     SOLAR_OS_INPUT_GESTURE_MASK(SOLAR_OS_INPUT_GESTURE_SWIPE) | \
     SOLAR_OS_INPUT_GESTURE_MASK(SOLAR_OS_INPUT_GESTURE_EDGE_SWIPE))
#define INPUT_TOUCH_SLOP 12
#define INPUT_TOUCH_DOUBLE_SLOP 24
#define INPUT_TOUCH_TAP_MS 250U
#define INPUT_TOUCH_DOUBLE_MS 300U
#define INPUT_TOUCH_HOLD_MS 600U
#define INPUT_TOUCH_SWIPE_MS 1000U
#define INPUT_TOUCH_SWIPE_DISTANCE 40
#define INPUT_TOUCH_EDGE_MIN 8U
#define INPUT_TOUCH_EDGE_MAX 24U

typedef struct {
    bool pressed, moved, held, pending_tap, second_tap;
    uint8_t pointer_id;
    uint16_t orientation_degrees;
    uint16_t width, height;
    int16_t start_x, start_y, tap_x, tap_y;
    uint32_t pressed_ms, tap_ms;
    char target[SOLAR_OS_INPUT_POINTER_TARGET_MAX];
} input_touch_state_t;

typedef struct {
    uint32_t key_events;
    uint32_t pointer_events;
    uint32_t axis_events;
    uint32_t gesture_events;
    bool has_key;
    bool has_pointer;
    bool has_axis;
    bool has_gesture;
    solar_os_input_key_event_t last_key;
    struct {
        solar_os_input_pointer_event_t event;
        int16_t raw_x;
        int16_t raw_y;
        int16_t raw_delta_x;
        int16_t raw_delta_y;
    } last_pointer;
    solar_os_input_axis_event_t last_axis;
    solar_os_input_gesture_event_t last_gesture;
    bool calibration_enabled;
    solar_os_input_pointer_calibration_t calibration;
} input_source_diagnostics_state_t;

typedef struct {
    bool active;
    bool exclusive;
    uint8_t modifiers; /* Reuses padding before source_class. */
    solar_os_input_source_class_t source_class;
    uint32_t capabilities;
    uint32_t gesture_mask;
    bool ready;
    char name[SOLAR_OS_INPUT_SOURCE_NAME_MAX];
    input_touch_state_t touch;
} input_source_slot_t;

typedef struct {
    uint16_t version;
    char source_name[SOLAR_OS_INPUT_SOURCE_NAME_MAX];
    solar_os_input_pointer_calibration_t calibration;
} input_calibration_record_t;

typedef struct {
    bool active;
    solar_os_input_key_event_t event;
} input_pressed_slot_t;

typedef struct {
    bool active;
    solar_os_input_source_t source;
    uint16_t physical_key;
    uint32_t next_ms;
} input_repeat_state_t;

#define INPUT_CALLBACK_RETIRING (UINT32_C(1) << 31)
#define INPUT_CALLBACK_REFERENCE_MAX (INPUT_CALLBACK_RETIRING - 1U)
typedef struct {
    solar_os_input_gesture_observer_t observer;
    void *context;
    uint32_t references;
} input_gesture_observer_slot_t;

static input_source_slot_t input_sources[INPUT_SOURCE_MAX];
static EXT_RAM_BSS_ATTR input_source_diagnostics_state_t
    input_diagnostics[INPUT_SOURCE_MAX];
static input_pressed_slot_t input_pressed[SOLAR_OS_INPUT_MAX_PRESSED_KEYS];
static solar_os_input_key_event_t input_queue[INPUT_QUEUE_MAX];
static size_t input_queue_head;
static size_t input_queue_count;
static uint32_t input_key_press_generation;
static solar_os_input_pointer_event_t *input_pointer_queue;
static size_t input_pointer_queue_head;
static size_t input_pointer_queue_count;
static solar_os_input_axis_event_t *input_axis_queue;
static size_t input_axis_queue_head;
static size_t input_axis_queue_count;
static solar_os_input_gesture_event_t *input_gesture_queue;
static size_t input_gesture_queue_head;
static size_t input_gesture_queue_count;
static uint16_t input_repeat_rate_cps = INPUT_REPEAT_RATE_DEFAULT;
static uint16_t input_repeat_delay_ms = INPUT_REPEAT_DELAY_DEFAULT_MS;
static solar_os_input_keyboard_layout_t input_keyboard_layout =
    SOLAR_OS_INPUT_KEYBOARD_LAYOUT_US;
static uint8_t input_keyboard_layouts[SOLAR_OS_INPUT_KEYBOARD_LAYOUTS_MAX] = {
    SOLAR_OS_INPUT_KEYBOARD_LAYOUT_US,
};
static size_t input_keyboard_layout_count = 1;
static size_t input_keyboard_layout_index;
static input_repeat_state_t input_repeat;
static solar_os_input_pointer_filter_t input_pointer_filter;
static void *input_pointer_filter_context;
static uint32_t input_pointer_filter_references;
static solar_os_input_display_orientation_resolver_t input_display_orientation_resolver;
static solar_os_input_display_size_resolver_t input_display_size_resolver;
static input_gesture_observer_slot_t
    input_gesture_observers[INPUT_GESTURE_OBSERVER_MAX];
static portMUX_TYPE input_lock = portMUX_INITIALIZER_UNLOCKED;
static void (*input_wake_callback)(void);
static uint32_t input_wake_generation, input_wake_notified_generation;

/* Pin each immutable callback/context pair before leaving the input lock.
 * Retirement prevents new deliveries while existing snapshots finish. */
static void input_observers_snapshot_locked(input_gesture_observer_slot_t **snapshot)
{
    for (size_t i = 0; i < INPUT_GESTURE_OBSERVER_MAX; ++i) {
        input_gesture_observer_slot_t *slot = &input_gesture_observers[i];
        if (slot->observer && slot->references < INPUT_CALLBACK_REFERENCE_MAX) {
            ++slot->references;
            snapshot[i] = slot;
        }
    }
}
static void input_observers_deliver(input_gesture_observer_slot_t *const *snapshot,
    const solar_os_input_gesture_event_t *events, size_t count)
{
    if (count == 0) return;
    bool pinned = false;
    for (size_t i = 0; i < INPUT_GESTURE_OBSERVER_MAX; ++i) pinned |= snapshot[i] != NULL;
    if (!pinned) return;
    for (size_t e = 0; e < count; ++e)
        for (size_t i = 0; i < INPUT_GESTURE_OBSERVER_MAX; ++i)
            if (snapshot[i]) snapshot[i]->observer(&events[e], snapshot[i]->context);
    portENTER_CRITICAL(&input_lock);
    for (size_t i = 0; i < INPUT_GESTURE_OBSERVER_MAX; ++i) {
        input_gesture_observer_slot_t *slot = snapshot[i];
        if (slot && (slot->references & INPUT_CALLBACK_REFERENCE_MAX)) {
            --slot->references;
            if (slot->references == INPUT_CALLBACK_RETIRING) memset(slot, 0, sizeof(*slot));
        }
    }
    portEXIT_CRITICAL(&input_lock);
}

static void input_notify_wake(void)
{
    void (*callback)(void) = NULL;
    portENTER_CRITICAL(&input_lock);
    if (input_wake_callback != NULL && input_wake_generation != input_wake_notified_generation) {
        callback = input_wake_callback;
        input_wake_notified_generation = input_wake_generation;
    }
    portEXIT_CRITICAL(&input_lock);
    if (callback != NULL) callback();
}

void solar_os_input_set_wake_callback(void (*callback)(void))
{
    portENTER_CRITICAL(&input_lock);
    input_wake_callback = callback;
    portEXIT_CRITICAL(&input_lock);
    input_notify_wake();
}

typedef struct {
    const void *owner;
    solar_os_input_pointer_sample_t *queue;
    size_t head, count;
    bool reset, wait_neutral, boundary;
    uint32_t boundary_ms;
} input_pointer_capture_t;
static input_pointer_capture_t pointer_captures[INPUT_SOURCE_MAX];

#define INPUT_CAPTURE_QUEUE_MAX 32U
static const void *input_capture_owner;
static solar_os_input_source_t input_capture_source;
static solar_os_input_key_event_t input_capture_queue[INPUT_CAPTURE_QUEUE_MAX];
static size_t input_capture_head;
static size_t input_capture_count;
static bool input_capture_reset;
static bool input_capture_activity;
static bool input_capture_session_shortcuts;
static uint8_t input_capture_shortcut_keys;

static void input_capture_reset_locked(solar_os_input_source_t source)
{
    if (input_capture_owner != NULL && input_capture_source == source) {
        input_capture_head = input_capture_count = 0;
        input_capture_reset = true;
        input_capture_shortcut_keys = input_capture_session_shortcuts ? 0x1fU : 0U;
    }
}

static bool input_capture_push_locked(const solar_os_input_key_event_t *event)
{
    if (input_capture_owner == NULL ||
        input_capture_source == SOLAR_OS_INPUT_SOURCE_INVALID ||
        event->source != input_capture_source) {
        return false;
    }
    if (input_capture_session_shortcuts) {
        /* The desktop needs modifier transitions to close its focus overlay.
         * It forwards these events to apps that accept structured keys. */
        if (event->key == 0U) return false;
        uint8_t navigation = 0;
        switch (event->key) {
        case '\t': navigation = 1U; break;
        case SOLAR_OS_KEY_LEFT: case SOLAR_OS_KEY_CTRL_LEFT: navigation = 2U; break;
        case SOLAR_OS_KEY_RIGHT: case SOLAR_OS_KEY_CTRL_RIGHT: navigation = 4U; break;
        case SOLAR_OS_KEY_UP: case SOLAR_OS_KEY_CTRL_UP: navigation = 8U; break;
        case SOLAR_OS_KEY_DOWN: case SOLAR_OS_KEY_CTRL_DOWN: navigation = 16U; break;
        default: break;
        }
        bool alt = (event->modifiers & SOLAR_OS_INPUT_MOD_ALT) != 0;
        bool ctrl = (event->modifiers & SOLAR_OS_INPUT_MOD_CTRL) != 0;
        bool shortcut = navigation && alt &&
            (navigation < 8U || ctrl);
        if (navigation && !alt && event->action == SOLAR_OS_INPUT_KEY_PRESS)
            input_capture_shortcut_keys &= (uint8_t)~navigation;
        if (shortcut || (navigation && (input_capture_shortcut_keys & navigation))) {
            /* Both source queuing and desktop dispatch check capture. Keep
             * release passthrough until the next ordinary press or release of
             * capture, even when Alt itself was released first. */
            input_capture_shortcut_keys |= navigation;
            return false;
        }
    }
    if (input_capture_count == INPUT_CAPTURE_QUEUE_MAX) {
        input_capture_reset_locked(event->source);
    }
    const size_t tail = (input_capture_head + input_capture_count) %
        INPUT_CAPTURE_QUEUE_MAX;
    input_capture_queue[tail] = *event;
    input_capture_count++;
    input_wake_generation++;
    input_capture_activity = true;
    return true;
}

#include "solar_os_input_route.inc"

static const char *const input_keyboard_layout_names[] = {
    [SOLAR_OS_INPUT_KEYBOARD_LAYOUT_US] = "us",
    [SOLAR_OS_INPUT_KEYBOARD_LAYOUT_DE] = "de",
    [SOLAR_OS_INPUT_KEYBOARD_LAYOUT_UA] = "ua",
    [SOLAR_OS_INPUT_KEYBOARD_LAYOUT_FR] = "fr",
    [SOLAR_OS_INPUT_KEYBOARD_LAYOUT_RO] = "ro",
    [SOLAR_OS_INPUT_KEYBOARD_LAYOUT_PL] = "pl",
};

/* Layout indexes are stored in NVS and must match the generated table order. */
_Static_assert(SOLAR_OS_KEYBOARD_LAYOUT_INDEX_US == SOLAR_OS_INPUT_KEYBOARD_LAYOUT_US,
               "keyboard layout table order");
_Static_assert(SOLAR_OS_KEYBOARD_LAYOUT_INDEX_DE == SOLAR_OS_INPUT_KEYBOARD_LAYOUT_DE,
               "keyboard layout table order");
_Static_assert(SOLAR_OS_KEYBOARD_LAYOUT_INDEX_UA == SOLAR_OS_INPUT_KEYBOARD_LAYOUT_UA,
               "keyboard layout table order");
_Static_assert(SOLAR_OS_KEYBOARD_LAYOUT_INDEX_FR == SOLAR_OS_INPUT_KEYBOARD_LAYOUT_FR,
               "keyboard layout table order");
_Static_assert(SOLAR_OS_KEYBOARD_LAYOUT_INDEX_RO == SOLAR_OS_INPUT_KEYBOARD_LAYOUT_RO,
               "keyboard layout table order");
_Static_assert(SOLAR_OS_KEYBOARD_LAYOUT_INDEX_PL == SOLAR_OS_INPUT_KEYBOARD_LAYOUT_PL,
               "keyboard layout table order");
_Static_assert(SOLAR_OS_KEYBOARD_LAYOUT_COUNT ==
                   sizeof(input_keyboard_layout_names) / sizeof(input_keyboard_layout_names[0]),
               "keyboard layout table count");

static const char *const input_source_class_names[] = {
    [SOLAR_OS_INPUT_SOURCE_OTHER] = "other",
    [SOLAR_OS_INPUT_SOURCE_KEYBOARD] = "keyboard",
    [SOLAR_OS_INPUT_SOURCE_TOUCH] = "touch",
    [SOLAR_OS_INPUT_SOURCE_MOUSE] = "mouse",
    [SOLAR_OS_INPUT_SOURCE_JOYSTICK] = "joystick",
    [SOLAR_OS_INPUT_SOURCE_DPAD] = "dpad",
    [SOLAR_OS_INPUT_SOURCE_BUTTONS] = "buttons",
    [SOLAR_OS_INPUT_SOURCE_GESTURE] = "gesture",
};

static const char *const input_pointer_mode_names[] = {
    [SOLAR_OS_INPUT_POINTER_ABSOLUTE] = "absolute",
    [SOLAR_OS_INPUT_POINTER_RELATIVE] = "relative",
};

static const char *const input_pointer_action_names[] = {
    [SOLAR_OS_INPUT_POINTER_MOVE] = "move",
    [SOLAR_OS_INPUT_POINTER_PRESS] = "press",
    [SOLAR_OS_INPUT_POINTER_RELEASE] = "release",
};

static const char *const input_axis_names[] = {
    [SOLAR_OS_INPUT_AXIS_X] = "x",
    [SOLAR_OS_INPUT_AXIS_Y] = "y",
    [SOLAR_OS_INPUT_AXIS_Z] = "z",
    [SOLAR_OS_INPUT_AXIS_RX] = "rx",
    [SOLAR_OS_INPUT_AXIS_RY] = "ry",
    [SOLAR_OS_INPUT_AXIS_RZ] = "rz",
};

static const char *const input_gesture_names[] = {
    [SOLAR_OS_INPUT_GESTURE_FLICK] = "flick",
    [SOLAR_OS_INPUT_GESTURE_CIRCLE] = "circle",
    [SOLAR_OS_INPUT_GESTURE_WAVE] = "wave",
    [SOLAR_OS_INPUT_GESTURE_HOLD] = "hold",
    [SOLAR_OS_INPUT_GESTURE_PRESENCE] = "presence",
    [SOLAR_OS_INPUT_GESTURE_TAP] = "tap",
    [SOLAR_OS_INPUT_GESTURE_DOUBLE_TAP] = "double-tap",
    [SOLAR_OS_INPUT_GESTURE_AIRWHEEL] = "airwheel",
    [SOLAR_OS_INPUT_GESTURE_SWIPE] = "swipe",
    [SOLAR_OS_INPUT_GESTURE_TILT] = "tilt",
    [SOLAR_OS_INPUT_GESTURE_WAKE] = "wake",
    [SOLAR_OS_INPUT_GESTURE_FREE_FALL] = "free-fall",
    [SOLAR_OS_INPUT_GESTURE_EDGE_SWIPE] = "edge-swipe",
};

static const char *const input_gesture_direction_names[] = {
    [SOLAR_OS_INPUT_GESTURE_DIRECTION_NONE] = "none",
    [SOLAR_OS_INPUT_GESTURE_DIRECTION_WEST] = "west",
    [SOLAR_OS_INPUT_GESTURE_DIRECTION_EAST] = "east",
    [SOLAR_OS_INPUT_GESTURE_DIRECTION_NORTH] = "north",
    [SOLAR_OS_INPUT_GESTURE_DIRECTION_SOUTH] = "south",
    [SOLAR_OS_INPUT_GESTURE_DIRECTION_CENTER] = "center",
    [SOLAR_OS_INPUT_GESTURE_DIRECTION_CLOCKWISE] = "clockwise",
    [SOLAR_OS_INPUT_GESTURE_DIRECTION_COUNTERCLOCKWISE] = "counterclockwise",
    [SOLAR_OS_INPUT_GESTURE_DIRECTION_HORIZONTAL] = "horizontal",
    [SOLAR_OS_INPUT_GESTURE_DIRECTION_VERTICAL] = "vertical",
};

static uint32_t input_now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000ULL);
}

static bool input_source_valid_locked(solar_os_input_source_t source)
{
    return source > SOLAR_OS_INPUT_SOURCE_INVALID &&
        source <= INPUT_SOURCE_MAX &&
        input_sources[source - 1U].active;
}

/* Modifier ownership follows the source lifetime. Use the existing routing
 * lock instead of a separate array or atomics disabled by PSRAM build flags. */
void solar_os_input_composition_set_modifiers(solar_os_input_source_t source, uint8_t modifiers)
{
    portENTER_CRITICAL(&input_lock);
    if (input_source_valid_locked(source)) input_sources[source - 1U].modifiers = modifiers;
    portEXIT_CRITICAL(&input_lock);
}

uint8_t solar_os_input_composition_modifiers(void)
{
    uint8_t modifiers = 0;
    portENTER_CRITICAL(&input_lock);
    for (size_t i = 0; i < INPUT_SOURCE_MAX; ++i)
        if (input_sources[i].active) modifiers |= input_sources[i].modifiers;
    portEXIT_CRITICAL(&input_lock);
    return modifiers;
}

static void input_source_snapshot_locked(size_t index,
                                         solar_os_input_source_info_t *info)
{
    *info = (solar_os_input_source_info_t) {
        .source = (solar_os_input_source_t)(index + 1U),
        .source_class = input_sources[index].source_class,
        .capabilities = input_sources[index].capabilities,
        .gesture_mask = input_sources[index].gesture_mask,
        .ready = input_sources[index].ready,
    };
    strlcpy(info->name, input_sources[index].name, sizeof(info->name));
}

static uint32_t input_source_name_hash(const char *name)
{
    uint32_t hash = 2166136261U;
    for (const unsigned char *cursor = (const unsigned char *)name;
         *cursor != '\0'; cursor++) {
        hash ^= *cursor;
        hash *= 16777619U;
    }
    return hash;
}

static void input_calibration_key(const char *name, char key[12])
{
    (void)snprintf(key, 12, "cal%08lx", (unsigned long)input_source_name_hash(name));
}

static bool input_calibration_valid(
    const solar_os_input_pointer_calibration_t *calibration)
{
    return calibration != NULL &&
        calibration->min_x < calibration->max_x &&
        calibration->min_y < calibration->max_y &&
        calibration->width > 0 && calibration->width <= 32768U &&
        calibration->height > 0 && calibration->height <= 32768U;
}

static esp_err_t input_calibration_load(
    const char *name,
    solar_os_input_pointer_calibration_t *calibration)
{
    nvs_handle_t nvs = 0;
    esp_err_t err = nvs_open(INPUT_NVS_NAMESPACE, NVS_READONLY, &nvs);
    if (err != ESP_OK) {
        return err;
    }
    char key[12];
    input_calibration_key(name, key);
    input_calibration_record_t record = {0};
    size_t length = sizeof(record);
    err = nvs_get_blob(nvs, key, &record, &length);
    nvs_close(nvs);
    if (err != ESP_OK) {
        return err;
    }
    if (length != sizeof(record) ||
        record.version != INPUT_NVS_CALIBRATION_VERSION ||
        record.source_name[SOLAR_OS_INPUT_SOURCE_NAME_MAX - 1U] != '\0' ||
        strcmp(record.source_name, name) != 0 ||
        !input_calibration_valid(&record.calibration)) {
        return ESP_ERR_INVALID_STATE;
    }
    *calibration = record.calibration;
    return ESP_OK;
}

static esp_err_t input_calibration_store(
    const char *name,
    const solar_os_input_pointer_calibration_t *calibration)
{
    input_calibration_record_t record = {
        .version = INPUT_NVS_CALIBRATION_VERSION,
        .calibration = *calibration,
    };
    strlcpy(record.source_name, name, sizeof(record.source_name));
    char key[12];
    input_calibration_key(name, key);
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(INPUT_NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_blob(nvs, key, &record, sizeof(record));
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    nvs_close(nvs);
    return err;
}

static esp_err_t input_calibration_erase(const char *name)
{
    char key[12];
    input_calibration_key(name, key);
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(INPUT_NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_erase_key(nvs, key);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_OK;
    } else if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    nvs_close(nvs);
    return err;
}

static int16_t input_calibrate_coordinate(int32_t value,
                                          int16_t minimum,
                                          int16_t maximum,
                                          uint16_t size)
{
    if (value <= minimum) {
        return 0;
    }
    if (value >= maximum) {
        return (int16_t)(size - 1U);
    }
    const int32_t range = (int32_t)maximum - minimum;
    const int64_t scaled = (int64_t)(value - minimum) * (size - 1U);
    return (int16_t)((scaled + range / 2) / range);
}

static void input_apply_calibration_locked(
    const input_source_diagnostics_state_t *diagnostics,
    solar_os_input_pointer_event_t *event)
{
    if (diagnostics == NULL || event == NULL ||
        event->mode != SOLAR_OS_INPUT_POINTER_ABSOLUTE ||
        !diagnostics->calibration_enabled) {
        return;
    }
    const solar_os_input_pointer_calibration_t *calibration =
        &diagnostics->calibration;
    const int32_t previous_x = (int32_t)event->x - event->delta_x;
    const int32_t previous_y = (int32_t)event->y - event->delta_y;
    const int16_t calibrated_x = input_calibrate_coordinate(
        event->x, calibration->min_x, calibration->max_x, calibration->width);
    const int16_t calibrated_y = input_calibrate_coordinate(
        event->y, calibration->min_y, calibration->max_y, calibration->height);
    const int16_t previous_calibrated_x = input_calibrate_coordinate(
        previous_x, calibration->min_x, calibration->max_x, calibration->width);
    const int16_t previous_calibrated_y = input_calibrate_coordinate(
        previous_y, calibration->min_y, calibration->max_y, calibration->height);
    event->x = calibrated_x;
    event->y = calibrated_y;
    event->delta_x = calibrated_x - previous_calibrated_x;
    event->delta_y = calibrated_y - previous_calibrated_y;
}

static void input_increment_counter(uint32_t *counter)
{
    if (*counter != UINT32_MAX) {
        (*counter)++;
    }
}

static solar_os_input_text_t input_resolve_layout_key(solar_os_input_key_event_t *event,
                                                      solar_os_input_keyboard_layout_t layout);

static bool input_key_is_layout_code(const solar_os_input_key_event_t *event)
{
    return event->key == SOLAR_OS_KEY_LAYOUT_TEXT || event->key == SOLAR_OS_KEY_LAYOUT_TEXT_CAPS;
}

/* A layout code means what the layout in force when the key was typed says,
 * so it is tagged when it enters the queue. Callers hold input_lock. */
static void input_tag_layout(solar_os_input_key_event_t *event)
{
    if (input_key_is_layout_code(event) && event->layout_tag == 0U) {
        event->layout_tag = (uint8_t)((unsigned)input_keyboard_layout + 1U);
    }
}

/* Mark the held press, so repeat/release stay consumed even if Ctrl is
 * released first or the configured list changes while Space is held. */
static void input_prepare_key_locked(solar_os_input_key_event_t *event)
{
    input_tag_layout(event);
    if (input_keyboard_layout_count > 1U && event->usage == 0x2cU &&
        (event->modifiers & SOLAR_OS_INPUT_MOD_CTRL) != 0U &&
        (event->modifiers & (uint8_t)~SOLAR_OS_INPUT_MOD_CTRL) == 0U &&
        input_sources[event->source - 1U].source_class == SOLAR_OS_INPUT_SOURCE_KEYBOARD &&
        !(input_capture_owner != NULL && input_capture_source == event->source &&
          !input_capture_session_shortcuts)) {
        event->layout_switch = true;
        event->key = 0;
    }
}

/* The release of a held key carries the byte its press delivered. A layout
 * code is resolved with the modifiers of the press, not of the release, which
 * can differ (AltGr released first). Callers hold input_lock. */
static solar_os_input_key_event_t input_release_event(const solar_os_input_key_event_t *held,
                                                      uint8_t modifiers)
{
    solar_os_input_key_event_t release = *held;
    input_tag_layout(&release);
    (void)input_resolve_layout_key(&release, input_keyboard_layout);
    release.action = SOLAR_OS_INPUT_KEY_RELEASE;
    release.modifiers = modifiers;
    return release;
}

static void input_record_key_locked(const solar_os_input_key_event_t *event)
{
    input_source_diagnostics_state_t *diagnostics =
        &input_diagnostics[event->source - 1U];
    input_increment_counter(&diagnostics->key_events);
    diagnostics->has_key = true;
    diagnostics->last_key = *event;
    (void)input_resolve_layout_key(&diagnostics->last_key, input_keyboard_layout);
}

static bool input_repeat_config_valid(uint16_t rate_cps, uint16_t delay_ms)
{
    if (rate_cps > SOLAR_OS_INPUT_REPEAT_RATE_MAX ||
        (rate_cps != 0 && rate_cps < SOLAR_OS_INPUT_REPEAT_RATE_MIN)) {
        return false;
    }
    return delay_ms >= SOLAR_OS_INPUT_REPEAT_DELAY_MIN_MS &&
        delay_ms <= SOLAR_OS_INPUT_REPEAT_DELAY_MAX_MS;
}

static uint32_t input_repeat_interval_ms(uint16_t rate_cps)
{
    return rate_cps == 0 ? 0 : (1000U + rate_cps - 1U) / rate_cps;
}

static bool input_key_repeatable(uint8_t key)
{
    return key != 0 &&
        key != SOLAR_OS_KEY_ENTER &&
        key != '\t' &&
        key != SOLAR_OS_KEY_APP_EXIT &&
        key != SOLAR_OS_KEY_AUDIO_MUTE_TOGGLE &&
        key != SOLAR_OS_KEY_ALT_PREFIX;
}

static input_pressed_slot_t *input_find_pressed_locked(solar_os_input_source_t source,
                                                        uint16_t physical_key)
{
    for (size_t i = 0; i < SOLAR_OS_INPUT_MAX_PRESSED_KEYS; i++) {
        if (input_pressed[i].active &&
            input_pressed[i].event.action != SOLAR_OS_INPUT_KEY_RELEASE &&
            input_pressed[i].event.source == source &&
            input_pressed[i].event.physical_key == physical_key) {
            return &input_pressed[i];
        }
    }
    return NULL;
}

static input_pressed_slot_t *input_alloc_pressed_locked(void)
{
    for (size_t i = 0; i < SOLAR_OS_INPUT_MAX_PRESSED_KEYS; i++) {
        if (!input_pressed[i].active) {
            return &input_pressed[i];
        }
    }
    return NULL;
}

static bool input_queue_push_locked(const solar_os_input_key_event_t *queued)
{
    solar_os_input_key_event_t tagged;
    const solar_os_input_key_event_t *event = queued;
    if (queued != NULL) {
        tagged = *queued;
        input_tag_layout(&tagged);
        event = &tagged;
    }
    /* Count before capture/queueing: a foreground owner may consume the key
     * before the desktop polls, and a full queue must not hide wake activity. */
    if (event != NULL && event->action == SOLAR_OS_INPUT_KEY_PRESS) {
        input_key_press_generation++;
    }
    if (event != NULL && !event->layout_switch &&
        (input_route_key_locked(event) || input_capture_push_locked(event))) {
        return true;
    }
    if (event == NULL || input_queue_count >= INPUT_QUEUE_MAX) {
        if (event != NULL) {
            input_capture_reset_locked(event->source);
        }
        return false;
    }
    const size_t index = (input_queue_head + input_queue_count) % INPUT_QUEUE_MAX;
    input_queue[index] = *event;
    input_queue_count++;
    if (event->layout_switch && event->action == SOLAR_OS_INPUT_KEY_PRESS) {
        input_keyboard_layout_index = (input_keyboard_layout_index + 1U) % input_keyboard_layout_count;
        input_keyboard_layout = (solar_os_input_keyboard_layout_t)
            input_keyboard_layouts[input_keyboard_layout_index];
    }
    input_wake_generation++;
    return true;
}

static bool input_source_has_releases_locked(solar_os_input_source_t source)
{
    for (size_t i = 0; i < SOLAR_OS_INPUT_MAX_PRESSED_KEYS; i++) {
        if (input_pressed[i].active && input_pressed[i].event.source == source &&
            input_pressed[i].event.action == SOLAR_OS_INPUT_KEY_RELEASE) return true;
    }
    for (size_t i = 0; i < input_queue_count; i++) {
        const solar_os_input_key_event_t *event = &input_queue[(input_queue_head + i) % INPUT_QUEUE_MAX];
        if (event->source == source && event->action == SOLAR_OS_INPUT_KEY_RELEASE) return true;
    }
    for (size_t i = 0; i < input_pointer_queue_count; i++) {
        const solar_os_input_pointer_event_t *event =
            &input_pointer_queue[(input_pointer_queue_head + i) % INPUT_POINTER_QUEUE_MAX];
        if (event->source == source && event->action == SOLAR_OS_INPUT_POINTER_RELEASE) return true;
    }
    for (size_t i = 0; i < input_axis_queue_count; i++) {
        const solar_os_input_axis_event_t *event =
            &input_axis_queue[(input_axis_queue_head + i) % INPUT_AXIS_QUEUE_MAX];
        if (event->source == source && event->value == 0) return true;
    }
    return false;
}

static void input_flush_retired_releases_locked(void)
{
    for (size_t i = 0; i < SOLAR_OS_INPUT_MAX_PRESSED_KEYS && input_queue_count < INPUT_QUEUE_MAX; i++) {
        if (input_pressed[i].active && input_pressed[i].event.action == SOLAR_OS_INPUT_KEY_RELEASE) {
            (void)input_queue_push_locked(&input_pressed[i].event);
            input_record_key_locked(&input_pressed[i].event);
            memset(&input_pressed[i], 0, sizeof(input_pressed[i]));
        }
    }
}

static bool input_pointer_queue_push_locked(const solar_os_input_pointer_event_t *event)
{
    if (event == NULL || input_pointer_queue == NULL ||
        input_pointer_queue_count >= INPUT_POINTER_QUEUE_MAX) {
        return false;
    }
    const size_t index =
        (input_pointer_queue_head + input_pointer_queue_count) % INPUT_POINTER_QUEUE_MAX;
    input_pointer_queue[index] = *event;
    input_pointer_queue_count++;
    input_wake_generation++;
    return true;
}

static bool input_axis_queue_push_locked(const solar_os_input_axis_event_t *event)
{
    if (event == NULL || input_axis_queue == NULL) {
        return false;
    }
    for (size_t i = 0; i < input_axis_queue_count; i++) {
        const size_t index = (input_axis_queue_head + i) % INPUT_AXIS_QUEUE_MAX;
        if (input_axis_queue[index].source == event->source &&
            input_axis_queue[index].axis == event->axis) {
            input_axis_queue[index].value = event->value;
            input_axis_queue[index].delta += event->delta;
            return true;
        }
    }
    if (input_axis_queue_count >= INPUT_AXIS_QUEUE_MAX) {
        return false;
    }
    const size_t index =
        (input_axis_queue_head + input_axis_queue_count) % INPUT_AXIS_QUEUE_MAX;
    input_axis_queue[index] = *event;
    input_axis_queue_count++;
    input_wake_generation++;
    return true;
}

static bool input_gesture_queue_push_locked(
    const solar_os_input_gesture_event_t *event)
{
    if (event == NULL || input_gesture_queue == NULL ||
        input_gesture_queue_count >= INPUT_GESTURE_QUEUE_MAX) {
        return false;
    }
    const size_t index =
        (input_gesture_queue_head + input_gesture_queue_count) %
        INPUT_GESTURE_QUEUE_MAX;
    input_gesture_queue[index] = *event;
    input_gesture_queue_count++;
    input_wake_generation++;
    return true;
}

static void input_repeat_stop_locked(solar_os_input_source_t source,
                                     uint16_t physical_key)
{
    if (input_repeat.active &&
        input_repeat.source == source &&
        input_repeat.physical_key == physical_key) {
        memset(&input_repeat, 0, sizeof(input_repeat));
    }
}

static void input_repeat_start_locked(const solar_os_input_key_event_t *event)
{
    if (event == NULL) {
        return;
    }
    if (!input_key_repeatable(event->key)) {
        if (event->key != 0) {
            memset(&input_repeat, 0, sizeof(input_repeat));
        }
        return;
    }
    if (input_repeat_rate_cps == 0) {
        return;
    }
    input_repeat = (input_repeat_state_t) {
        .active = true,
        .source = event->source,
        .physical_key = event->physical_key,
        .next_ms = input_now_ms() + input_repeat_delay_ms,
    };
}

static void input_queue_repeat_if_due_locked(void)
{
    if (!input_repeat.active || input_repeat_rate_cps == 0 ||
        (int32_t)(input_now_ms() - input_repeat.next_ms) < 0) {
        return;
    }

    input_pressed_slot_t *pressed =
        input_find_pressed_locked(input_repeat.source, input_repeat.physical_key);
    if (pressed == NULL) {
        memset(&input_repeat, 0, sizeof(input_repeat));
        return;
    }

    solar_os_input_key_event_t event = pressed->event;
    event.action = SOLAR_OS_INPUT_KEY_REPEAT;
    if (input_queue_push_locked(&event)) {
        input_record_key_locked(&event);
        input_repeat.next_ms = input_now_ms() +
            input_repeat_interval_ms(input_repeat_rate_cps);
    }
}

static esp_err_t input_load_repeat_namespace(const char *namespace_name,
                                             uint16_t *rate_cps,
                                             uint16_t *delay_ms)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(namespace_name, NVS_READONLY, &nvs);
    if (err != ESP_OK) {
        return err;
    }

    err = nvs_get_u16(nvs, INPUT_NVS_REPEAT_RATE_KEY, rate_cps);
    if (err == ESP_OK) {
        err = nvs_get_u16(nvs, INPUT_NVS_REPEAT_DELAY_KEY, delay_ms);
    }
    nvs_close(nvs);
    return err;
}

static esp_err_t input_load_layout_namespace(const char *namespace_name,
                                             uint16_t *layout)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(namespace_name, NVS_READONLY, &nvs);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_get_u16(nvs, INPUT_NVS_LAYOUT_KEY, layout);
    nvs_close(nvs);
    return err;
}

static bool input_layout_list_valid(const uint8_t *layouts, size_t count)
{
    if (count == 0 || count > SOLAR_OS_INPUT_KEYBOARD_LAYOUTS_MAX) return false;
    unsigned seen = 0;
    for (size_t i = 0; i < count; i++) {
        if (layouts[i] >= sizeof(input_keyboard_layout_names) / sizeof(input_keyboard_layout_names[0]) ||
            (seen & (1U << layouts[i])) != 0U) return false;
        seen |= 1U << layouts[i];
    }
    return true;
}

static esp_err_t input_load_layout_list(uint8_t *layouts, size_t *count)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(INPUT_NVS_NAMESPACE, NVS_READONLY, &nvs);
    if (err != ESP_OK) return err;
    err = nvs_get_blob(nvs, INPUT_NVS_LAYOUTS_KEY, layouts, count);
    nvs_close(nvs);
    if (err == ESP_OK && !input_layout_list_valid(layouts, *count)) return ESP_ERR_INVALID_ARG;
    return err;
}

esp_err_t solar_os_input_init(void)
{
    uint16_t rate_cps = INPUT_REPEAT_RATE_DEFAULT;
    uint16_t delay_ms = INPUT_REPEAT_DELAY_DEFAULT_MS;
    esp_err_t repeat_err = input_load_repeat_namespace(INPUT_NVS_NAMESPACE,
                                                       &rate_cps,
                                                       &delay_ms);
    if (repeat_err == ESP_ERR_NVS_NOT_FOUND) {
        repeat_err = input_load_repeat_namespace(INPUT_LEGACY_NVS_NAMESPACE,
                                                 &rate_cps,
                                                 &delay_ms);
    }
    if (repeat_err == ESP_ERR_NVS_NOT_FOUND) {
        repeat_err = ESP_OK;
    }
    if (repeat_err == ESP_OK && !input_repeat_config_valid(rate_cps, delay_ms)) {
        repeat_err = ESP_ERR_INVALID_ARG;
    }

    uint16_t layout_value = SOLAR_OS_INPUT_KEYBOARD_LAYOUT_US;
    esp_err_t layout_err = input_load_layout_namespace(INPUT_NVS_NAMESPACE,
                                                       &layout_value);
    if (layout_err == ESP_ERR_NVS_NOT_FOUND) {
        layout_err = input_load_layout_namespace(INPUT_LEGACY_NVS_NAMESPACE,
                                                 &layout_value);
    }
    if (layout_err == ESP_ERR_NVS_NOT_FOUND) {
        layout_err = ESP_OK;
    }
    if (layout_err == ESP_OK &&
        layout_value >= sizeof(input_keyboard_layout_names) /
            sizeof(input_keyboard_layout_names[0])) {
        layout_err = ESP_ERR_INVALID_ARG;
    }

    uint8_t layouts[SOLAR_OS_INPUT_KEYBOARD_LAYOUTS_MAX];
    size_t layout_count = sizeof(layouts);
    const esp_err_t list_err = input_load_layout_list(layouts, &layout_count);
    if (list_err == ESP_OK) {
        layout_value = layouts[0];
        layout_err = ESP_OK;
    } else if (list_err == ESP_ERR_NVS_NOT_FOUND) {
        layouts[0] = (uint8_t)layout_value;
        layout_count = 1;
    } else {
        layout_err = list_err;
    }

    portENTER_CRITICAL(&input_lock);
    if (repeat_err == ESP_OK) {
        input_repeat_rate_cps = rate_cps;
        input_repeat_delay_ms = delay_ms;
    }
    if (layout_err == ESP_OK) {
        input_keyboard_layout = (solar_os_input_keyboard_layout_t)layout_value;
        memcpy(input_keyboard_layouts, layouts, layout_count);
        input_keyboard_layout_count = layout_count;
        input_keyboard_layout_index = 0;
    }
    input_pointer_filter = NULL;
    input_pointer_filter_context = NULL;
    input_pointer_filter_references = 0;
    input_display_orientation_resolver = NULL;
    input_display_size_resolver = NULL;
    memset(input_gesture_observers, 0, sizeof(input_gesture_observers));
    portEXIT_CRITICAL(&input_lock);
    return repeat_err != ESP_OK ? repeat_err : layout_err;
}

static bool input_source_open_args_valid(const char *name,
                                         solar_os_input_source_class_t source_class,
                                         uint32_t capabilities,
                                         const solar_os_input_source_t *source)
{
    return name != NULL && name[0] != '\0' && source != NULL &&
        strlen(name) < SOLAR_OS_INPUT_SOURCE_NAME_MAX &&
        source_class >= SOLAR_OS_INPUT_SOURCE_OTHER &&
        source_class < SOLAR_OS_INPUT_SOURCE_CLASS_COUNT &&
        capabilities != 0;
}

static esp_err_t input_source_open_locked(const char *name,
                                          solar_os_input_source_class_t source_class,
                                          uint32_t capabilities,
                                          bool ready,
                                          bool exclusive,
                                          solar_os_input_source_t *source)
{
    for (size_t i = 0; i < INPUT_SOURCE_MAX; i++) {
        if (input_sources[i].active && strcmp(input_sources[i].name, name) == 0) {
            if (exclusive || input_sources[i].exclusive ||
                input_sources[i].source_class != source_class ||
                input_sources[i].capabilities != capabilities) {
                return ESP_ERR_INVALID_STATE;
            }
            input_sources[i].ready = ready;
            *source = (solar_os_input_source_t)(i + 1U);
            return ESP_OK;
        }
    }

    for (size_t i = 0; i < INPUT_SOURCE_MAX; i++) {
        if (input_sources[i].active || input_source_has_releases_locked((solar_os_input_source_t)(i + 1U))) {
            continue;
        }
        input_sources[i].active = true;
        input_sources[i].exclusive = exclusive;
        input_sources[i].source_class = source_class;
        input_sources[i].capabilities = capabilities;
        input_sources[i].gesture_mask =
            (capabilities & SOLAR_OS_INPUT_CAP_GESTURE_EVENTS) != 0U
                ? (source_class == SOLAR_OS_INPUT_SOURCE_TOUCH
                    ? INPUT_TOUCH_GESTURES : SOLAR_OS_INPUT_GESTURE_MASK_ALL)
                : 0U;
        memset(&input_sources[i].touch, 0, sizeof(input_sources[i].touch));
        input_sources[i].ready = ready;
        strlcpy(input_sources[i].name, name, sizeof(input_sources[i].name));
        memset(&input_diagnostics[i], 0, sizeof(input_diagnostics[i]));
        *source = (solar_os_input_source_t)(i + 1U);
        return ESP_OK;
    }

    return ESP_ERR_NO_MEM;
}

static esp_err_t input_source_open_typed(const char *name,
                                         solar_os_input_source_class_t source_class,
                                         uint32_t capabilities,
                                         bool ready,
                                         bool exclusive,
                                         solar_os_input_source_t *source)
{
    if (source_class == SOLAR_OS_INPUT_SOURCE_TOUCH &&
        (capabilities & SOLAR_OS_INPUT_CAP_POINTER_ABSOLUTE) != 0U) {
        capabilities |= SOLAR_OS_INPUT_CAP_GESTURE_EVENTS;
    }
    if (!input_source_open_args_valid(name, source_class, capabilities, source)) {
        return ESP_ERR_INVALID_ARG;
    }

    solar_os_input_pointer_calibration_t calibration = {0};
    const bool calibration_enabled =
        (capabilities & SOLAR_OS_INPUT_CAP_POINTER_ABSOLUTE) != 0 &&
        input_calibration_load(name, &calibration) == ESP_OK;

    solar_os_input_pointer_event_t *pointer_candidate = NULL;
    solar_os_input_axis_event_t *axis_candidate = NULL;
    solar_os_input_gesture_event_t *gesture_candidate = NULL;
    for (;;) {
        portENTER_CRITICAL(&input_lock);
        const bool needs_pointer_queue =
            (capabilities & INPUT_POINTER_CAPABILITIES) != 0;
        const bool needs_axis_queue =
            (capabilities & SOLAR_OS_INPUT_CAP_AXIS_EVENTS) != 0;
        const bool needs_gesture_queue =
            (capabilities & SOLAR_OS_INPUT_CAP_GESTURE_EVENTS) != 0;
        const bool pointer_ready = !needs_pointer_queue ||
            input_pointer_queue != NULL || pointer_candidate != NULL;
        const bool axis_ready = !needs_axis_queue ||
            input_axis_queue != NULL || axis_candidate != NULL;
        const bool gesture_ready = !needs_gesture_queue ||
            input_gesture_queue != NULL || gesture_candidate != NULL;
        if (pointer_ready && axis_ready && gesture_ready) {
            const esp_err_t result = input_source_open_locked(name,
                                                              source_class,
                                                              capabilities,
                                                              ready,
                                                              exclusive,
                                                              source);
            if (result == ESP_OK && needs_pointer_queue &&
                input_pointer_queue == NULL) {
                input_pointer_queue = pointer_candidate;
                pointer_candidate = NULL;
            }
            if (result == ESP_OK && needs_axis_queue && input_axis_queue == NULL) {
                input_axis_queue = axis_candidate;
                axis_candidate = NULL;
            }
            if (result == ESP_OK && needs_gesture_queue &&
                input_gesture_queue == NULL) {
                input_gesture_queue = gesture_candidate;
                gesture_candidate = NULL;
            }
            if (result == ESP_OK &&
                (capabilities & SOLAR_OS_INPUT_CAP_POINTER_ABSOLUTE) != 0) {
                input_diagnostics[*source - 1U].calibration_enabled =
                    calibration_enabled;
                input_diagnostics[*source - 1U].calibration = calibration;
            }
            portEXIT_CRITICAL(&input_lock);
            solar_os_memory_free(pointer_candidate);
            solar_os_memory_free(axis_candidate);
            solar_os_memory_free(gesture_candidate);
            return result;
        }
        portEXIT_CRITICAL(&input_lock);

        if (!pointer_ready) {
            pointer_candidate = solar_os_memory_calloc(
                INPUT_POINTER_QUEUE_MAX,
                sizeof(*pointer_candidate),
                SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
                "input-pointer");
            if (pointer_candidate == NULL) {
                solar_os_memory_free(axis_candidate);
                solar_os_memory_free(gesture_candidate);
                return ESP_ERR_NO_MEM;
            }
        }
        if (!axis_ready) {
            axis_candidate = solar_os_memory_calloc(
                INPUT_AXIS_QUEUE_MAX,
                sizeof(*axis_candidate),
                SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
                "input-axis");
            if (axis_candidate == NULL) {
                solar_os_memory_free(pointer_candidate);
                solar_os_memory_free(gesture_candidate);
                return ESP_ERR_NO_MEM;
            }
        }
        if (!gesture_ready) {
            gesture_candidate = solar_os_memory_calloc(
                INPUT_GESTURE_QUEUE_MAX,
                sizeof(*gesture_candidate),
                SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
                "input-gesture");
            if (gesture_candidate == NULL) {
                solar_os_memory_free(pointer_candidate);
                solar_os_memory_free(axis_candidate);
                return ESP_ERR_NO_MEM;
            }
        }
    }
}

esp_err_t solar_os_input_source_open_typed(const char *name,
    solar_os_input_source_class_t source_class, uint32_t capabilities,
    bool ready, solar_os_input_source_t *source)
{
    return input_source_open_typed(name, source_class, capabilities, ready, false, source);
}

esp_err_t solar_os_input_source_create(const char *name,
    solar_os_input_source_class_t source_class, uint32_t capabilities,
    bool ready, solar_os_input_source_t *source)
{
    if (source != NULL) *source = SOLAR_OS_INPUT_SOURCE_INVALID;
    return input_source_open_typed(name, source_class, capabilities, ready, true, source);
}

esp_err_t solar_os_input_source_open(const char *name, solar_os_input_source_t *source)
{
    return solar_os_input_source_open_typed(name,
                                            SOLAR_OS_INPUT_SOURCE_OTHER,
                                            SOLAR_OS_INPUT_CAP_KEY_EVENTS,
                                            true,
                                            source);
}

esp_err_t solar_os_input_key_source_open(const char *name,
                                         solar_os_input_source_class_t source_class,
                                         solar_os_input_source_t *source)
{
    return solar_os_input_source_open_typed(name,
                                            source_class,
                                            SOLAR_OS_INPUT_CAP_KEY_EVENTS,
                                            true,
                                            source);
}

esp_err_t solar_os_input_pointer_source_open(const char *name,
                                             solar_os_input_source_t *source)
{
    return solar_os_input_source_open_typed(
        name,
        SOLAR_OS_INPUT_SOURCE_OTHER,
        INPUT_POINTER_CAPABILITIES | SOLAR_OS_INPUT_CAP_POINTER_BUTTONS,
        true,
        source);
}

esp_err_t solar_os_input_touch_source_open(const char *name,
                                           solar_os_input_source_t *source)
{
    return solar_os_input_source_open_typed(
        name,
        SOLAR_OS_INPUT_SOURCE_TOUCH,
        SOLAR_OS_INPUT_CAP_POINTER_ABSOLUTE | SOLAR_OS_INPUT_CAP_POINTER_BUTTONS,
        true,
        source);
}

esp_err_t solar_os_input_mouse_source_open(const char *name,
                                           solar_os_input_source_t *source)
{
    return solar_os_input_source_open_typed(
        name,
        SOLAR_OS_INPUT_SOURCE_MOUSE,
        SOLAR_OS_INPUT_CAP_POINTER_RELATIVE |
            SOLAR_OS_INPUT_CAP_POINTER_BUTTONS,
        true,
        source);
}

esp_err_t solar_os_input_joystick_source_open(const char *name,
                                              solar_os_input_source_t *source)
{
    return solar_os_input_source_open_typed(name,
                                            SOLAR_OS_INPUT_SOURCE_JOYSTICK,
                                            SOLAR_OS_INPUT_CAP_AXIS_EVENTS,
                                            true,
                                            source);
}

esp_err_t solar_os_input_keyboard_source_open(const char *name,
                                              bool ready,
                                              solar_os_input_source_t *source)
{
    return solar_os_input_source_open_typed(name,
                                            SOLAR_OS_INPUT_SOURCE_KEYBOARD,
                                            SOLAR_OS_INPUT_CAP_KEY_EVENTS,
                                            ready,
                                            source);
}

esp_err_t solar_os_input_source_set_ready(solar_os_input_source_t source,
                                          bool ready)
{
    esp_err_t result = ESP_OK;
    portENTER_CRITICAL(&input_lock);
    if (!input_source_valid_locked(source)) {
        result = ESP_ERR_INVALID_ARG;
    } else {
        input_sources[source - 1U].ready = ready;
        if (!ready) {
            memset(&input_sources[source - 1U].touch, 0,
                   sizeof(input_sources[source - 1U].touch));
            input_capture_reset_locked(source);
        }
    }
    portEXIT_CRITICAL(&input_lock);
    return result;
}

esp_err_t solar_os_input_keyboard_source_set_ready(solar_os_input_source_t source,
                                                   bool ready)
{
    esp_err_t result = ESP_OK;
    portENTER_CRITICAL(&input_lock);
    if (!input_source_valid_locked(source) ||
        input_sources[source - 1U].source_class != SOLAR_OS_INPUT_SOURCE_KEYBOARD) {
        result = ESP_ERR_INVALID_ARG;
    } else {
        input_sources[source - 1U].ready = ready;
        if (!ready) {
            input_capture_reset_locked(source);
        }
    }
    portEXIT_CRITICAL(&input_lock);
    return result;
}

size_t solar_os_input_keyboard_count(void)
{
    size_t count = 0;
    portENTER_CRITICAL(&input_lock);
    for (size_t i = 0; i < INPUT_SOURCE_MAX; i++) {
        if (input_sources[i].active &&
            input_sources[i].source_class == SOLAR_OS_INPUT_SOURCE_KEYBOARD &&
            input_sources[i].ready) {
            count++;
        }
    }
    portEXIT_CRITICAL(&input_lock);
    return count;
}

size_t solar_os_input_source_count(void)
{
    size_t count = 0;
    portENTER_CRITICAL(&input_lock);
    for (size_t i = 0; i < INPUT_SOURCE_MAX; i++) {
        if (input_sources[i].active) {
            count++;
        }
    }
    portEXIT_CRITICAL(&input_lock);
    return count;
}

bool solar_os_input_source_get(size_t index, solar_os_input_source_info_t *info)
{
    if (info == NULL) {
        return false;
    }

    bool found = false;
    portENTER_CRITICAL(&input_lock);
    size_t current = 0;
    for (size_t i = 0; i < INPUT_SOURCE_MAX; i++) {
        if (!input_sources[i].active) {
            continue;
        }
        if (current++ != index) {
            continue;
        }
        input_source_snapshot_locked(i, info);
        found = true;
        break;
    }
    portEXIT_CRITICAL(&input_lock);
    return found;
}

bool solar_os_input_source_get_info(solar_os_input_source_t source,
                                    solar_os_input_source_info_t *info)
{
    if (info == NULL) {
        return false;
    }
    portENTER_CRITICAL(&input_lock);
    const bool found = input_source_valid_locked(source);
    if (found) {
        input_source_snapshot_locked(source - 1U, info);
    }
    portEXIT_CRITICAL(&input_lock);
    return found;
}

bool solar_os_input_source_find(const char *name, solar_os_input_source_info_t *info)
{
    if (name == NULL || info == NULL) {
        return false;
    }
    bool found = false;
    portENTER_CRITICAL(&input_lock);
    for (size_t i = 0; i < INPUT_SOURCE_MAX; i++) {
        if (!input_sources[i].active || strcmp(input_sources[i].name, name) != 0) {
            continue;
        }
        input_source_snapshot_locked(i, info);
        found = true;
        break;
    }
    portEXIT_CRITICAL(&input_lock);
    return found;
}

bool solar_os_input_source_get_diagnostics(
    solar_os_input_source_t source,
    solar_os_input_source_diagnostics_t *diagnostics)
{
    if (diagnostics == NULL) {
        return false;
    }
    bool found = false;
    portENTER_CRITICAL(&input_lock);
    if (input_source_valid_locked(source)) {
        const input_source_diagnostics_state_t *state =
            &input_diagnostics[source - 1U];
        *diagnostics = (solar_os_input_source_diagnostics_t) {
            .key_events = state->key_events,
            .pointer_events = state->pointer_events,
            .axis_events = state->axis_events,
            .gesture_events = state->gesture_events,
            .has_key = state->has_key,
            .has_pointer = state->has_pointer,
            .has_axis = state->has_axis,
            .has_gesture = state->has_gesture,
            .last_key = state->last_key,
            .last_pointer = state->last_pointer.event,
            .last_axis = state->last_axis,
            .last_gesture = state->last_gesture,
            .calibration_enabled = state->calibration_enabled,
            .calibration = state->calibration,
        };
        diagnostics->last_pointer_raw = state->last_pointer.event;
        diagnostics->last_pointer_raw.x = state->last_pointer.raw_x;
        diagnostics->last_pointer_raw.y = state->last_pointer.raw_y;
        diagnostics->last_pointer_raw.delta_x = state->last_pointer.raw_delta_x;
        diagnostics->last_pointer_raw.delta_y = state->last_pointer.raw_delta_y;
        found = true;
    }
    portEXIT_CRITICAL(&input_lock);
    return found;
}

const char *solar_os_input_source_class_name(solar_os_input_source_class_t source_class)
{
    if (source_class < SOLAR_OS_INPUT_SOURCE_OTHER ||
        source_class >= SOLAR_OS_INPUT_SOURCE_CLASS_COUNT) {
        return "invalid";
    }
    return input_source_class_names[source_class];
}

const char *solar_os_input_pointer_mode_name(solar_os_input_pointer_mode_t mode)
{
    if (mode < SOLAR_OS_INPUT_POINTER_ABSOLUTE ||
        mode > SOLAR_OS_INPUT_POINTER_RELATIVE) {
        return "invalid";
    }
    return input_pointer_mode_names[mode];
}

const char *solar_os_input_pointer_action_name(solar_os_input_pointer_action_t action)
{
    if (action < SOLAR_OS_INPUT_POINTER_MOVE ||
        action > SOLAR_OS_INPUT_POINTER_RELEASE) {
        return "invalid";
    }
    return input_pointer_action_names[action];
}

const char *solar_os_input_axis_name(solar_os_input_axis_t axis)
{
    if (axis < SOLAR_OS_INPUT_AXIS_X || axis >= SOLAR_OS_INPUT_AXIS_COUNT) {
        return "invalid";
    }
    return input_axis_names[axis];
}

const char *solar_os_input_gesture_name(solar_os_input_gesture_t gesture)
{
    if (gesture < SOLAR_OS_INPUT_GESTURE_FLICK ||
        gesture >= SOLAR_OS_INPUT_GESTURE_COUNT) {
        return "invalid";
    }
    return input_gesture_names[gesture];
}

const char *solar_os_input_gesture_direction_name(
    solar_os_input_gesture_direction_t direction)
{
    if (direction < SOLAR_OS_INPUT_GESTURE_DIRECTION_NONE ||
        direction >= SOLAR_OS_INPUT_GESTURE_DIRECTION_COUNT) {
        return "invalid";
    }
    return input_gesture_direction_names[direction];
}

bool solar_os_input_parse_gesture(const char *name,
                                  solar_os_input_gesture_t *gesture)
{
    if (name == NULL || gesture == NULL) {
        return false;
    }
    for (int value = SOLAR_OS_INPUT_GESTURE_FLICK;
         value < SOLAR_OS_INPUT_GESTURE_COUNT;
         value++) {
        if (strcasecmp(name, input_gesture_names[value]) == 0) {
            *gesture = (solar_os_input_gesture_t)value;
            return true;
        }
    }
    return false;
}

bool solar_os_input_parse_gesture_direction(
    const char *name,
    solar_os_input_gesture_direction_t *direction)
{
    if (name == NULL || direction == NULL) {
        return false;
    }
    for (int value = SOLAR_OS_INPUT_GESTURE_DIRECTION_NONE;
         value < SOLAR_OS_INPUT_GESTURE_DIRECTION_COUNT;
         value++) {
        if (strcasecmp(name, input_gesture_direction_names[value]) == 0) {
            *direction = (solar_os_input_gesture_direction_t)value;
            return true;
        }
    }
    return false;
}

void solar_os_input_source_release_all(solar_os_input_source_t source)
{
    portENTER_CRITICAL(&input_lock);
    input_capture_reset_locked(source);
    if (!input_source_valid_locked(source)) {
        portEXIT_CRITICAL(&input_lock);
        return;
    }
    input_sources[source - 1U].modifiers = 0;

    for (size_t i = 0; i < SOLAR_OS_INPUT_MAX_PRESSED_KEYS; i++) {
        if (!input_pressed[i].active || input_pressed[i].event.source != source) {
            continue;
        }
        const solar_os_input_key_event_t release = input_release_event(&input_pressed[i].event, 0);
        if (input_queue_push_locked(&release)) {
            input_record_key_locked(&release);
            memset(&input_pressed[i], 0, sizeof(input_pressed[i]));
        } else {
            /* Retain the neutral transition until a consumer can drain it. */
            input_pressed[i].event = release;
            input_wake_generation++;
        }
    }
    if (input_repeat.active && input_repeat.source == source) {
        memset(&input_repeat, 0, sizeof(input_repeat));
    }
    portEXIT_CRITICAL(&input_lock);
    input_notify_wake();
}

void solar_os_input_source_close(solar_os_input_source_t source)
{
    if (source == SOLAR_OS_INPUT_SOURCE_INVALID || source > INPUT_SOURCE_MAX) {
        return;
    }

    solar_os_input_pointer_event_t *pointer_queue_to_free = NULL;
    solar_os_input_pointer_sample_t *capture_queue_to_free = NULL;
    solar_os_input_axis_event_t *axis_queue_to_free = NULL;
    solar_os_input_gesture_event_t *gesture_queue_to_free = NULL;
    portENTER_CRITICAL(&input_lock);
    input_capture_reset_locked(source);
    if (input_capture_source == source) {
        input_capture_source = SOLAR_OS_INPUT_SOURCE_INVALID;
    }
    if (!input_source_valid_locked(source)) {
        portEXIT_CRITICAL(&input_lock);
        return;
    }

    capture_queue_to_free = pointer_captures[source - 1U].queue;
    memset(&pointer_captures[source - 1U], 0, sizeof(pointer_captures[0]));

    solar_os_input_key_event_t retained[INPUT_QUEUE_MAX];
    size_t kept = 0;
    for (size_t i = 0; i < input_queue_count; i++) {
        const size_t read_index = (input_queue_head + i) % INPUT_QUEUE_MAX;
        if (input_queue[read_index].source != source ||
            input_queue[read_index].action == SOLAR_OS_INPUT_KEY_RELEASE) {
            retained[kept++] = input_queue[read_index];
        }
    }
    memcpy(input_queue, retained, kept * sizeof(retained[0]));
    input_queue_head = 0;
    input_queue_count = kept;
    const size_t pointer_event_count = input_pointer_queue_count;
    for (size_t i = 0; i < pointer_event_count; i++) {
        const solar_os_input_pointer_event_t event =
            input_pointer_queue[input_pointer_queue_head];
        input_pointer_queue_head =
            (input_pointer_queue_head + 1U) % INPUT_POINTER_QUEUE_MAX;
        input_pointer_queue_count--;
        if (event.source != source || event.action == SOLAR_OS_INPUT_POINTER_RELEASE) {
            (void)input_pointer_queue_push_locked(&event);
        }
    }
    if (input_pointer_queue_count == 0) {
        input_pointer_queue_head = 0;
    }
    const size_t axis_event_count = input_axis_queue_count;
    for (size_t i = 0; i < axis_event_count; i++) {
        const solar_os_input_axis_event_t event =
            input_axis_queue[input_axis_queue_head];
        input_axis_queue_head =
            (input_axis_queue_head + 1U) % INPUT_AXIS_QUEUE_MAX;
        input_axis_queue_count--;
        if (event.source != source || event.value == 0) {
            (void)input_axis_queue_push_locked(&event);
        }
    }
    if (input_axis_queue_count == 0) {
        input_axis_queue_head = 0;
    }
    const size_t gesture_event_count = input_gesture_queue_count;
    for (size_t i = 0; i < gesture_event_count; i++) {
        const solar_os_input_gesture_event_t event =
            input_gesture_queue[input_gesture_queue_head];
        input_gesture_queue_head =
            (input_gesture_queue_head + 1U) % INPUT_GESTURE_QUEUE_MAX;
        input_gesture_queue_count--;
        if (event.source != source) {
            (void)input_gesture_queue_push_locked(&event);
        }
    }
    if (input_gesture_queue_count == 0) {
        input_gesture_queue_head = 0;
    }
    for (size_t i = 0; i < SOLAR_OS_INPUT_MAX_PRESSED_KEYS; i++) {
        if (input_pressed[i].active && input_pressed[i].event.source == source) {
            const solar_os_input_key_event_t release =
                input_release_event(&input_pressed[i].event, 0);
            if (input_queue_push_locked(&release)) {
                input_record_key_locked(&release);
                memset(&input_pressed[i], 0, sizeof(input_pressed[i]));
            } else {
                /* Reuse this existing slot until the reader can deliver the
                 * final release. It is no longer a held or repeatable key. */
                input_pressed[i].event = release;
            }
        }
    }
    if (input_repeat.active && input_repeat.source == source) {
        memset(&input_repeat, 0, sizeof(input_repeat));
    }
    const bool pointer_source =
        (input_sources[source - 1U].capabilities & INPUT_POINTER_CAPABILITIES) != 0;
    const bool axis_source =
        (input_sources[source - 1U].capabilities &
         SOLAR_OS_INPUT_CAP_AXIS_EVENTS) != 0;
    const bool gesture_source =
        (input_sources[source - 1U].capabilities &
         SOLAR_OS_INPUT_CAP_GESTURE_EVENTS) != 0;
    input_route.pointer_active[source - 1U] = false;
    input_route.touch_owned[source - 1U] = false;
    input_route.pointer_blocked[source - 1U] = false;
    input_route.contact_count[source - 1U] = 0;
    memset(input_route.contacts[source - 1U], 0, sizeof(input_route.contacts[0]));
    for (size_t i=0;i<INPUT_ROUTE_HELD_MAX;i++)
        if (input_route.held[i].source==source) input_route.held[i].source=0;
    if (input_route.owner) {
        input_route.head = input_route.count = 0;
        input_route.reset = true;
    }
    memset(&input_sources[source - 1U], 0, sizeof(input_sources[source - 1U]));
    memset(&input_diagnostics[source - 1U], 0, sizeof(input_diagnostics[source - 1U]));
    if (pointer_source) {
        bool another_pointer_source = false;
        for (size_t i = 0; i < INPUT_SOURCE_MAX; i++) {
            if (input_sources[i].active &&
                (input_sources[i].capabilities & INPUT_POINTER_CAPABILITIES) != 0) {
                another_pointer_source = true;
                break;
            }
        }
        /* A hot-unplugged mouse may have a final button release waiting for
         * the consumer. Its queue is freed once that release is drained. */
        if (!another_pointer_source && input_pointer_queue_count == 0) {
            pointer_queue_to_free = input_pointer_queue;
            input_pointer_queue = NULL;
            input_pointer_queue_head = 0;
            input_pointer_queue_count = 0;
        }
    }
    if (axis_source) {
        bool another_axis_source = false;
        for (size_t i = 0; i < INPUT_SOURCE_MAX; i++) {
            if (input_sources[i].active &&
                (input_sources[i].capabilities &
                 SOLAR_OS_INPUT_CAP_AXIS_EVENTS) != 0) {
                another_axis_source = true;
                break;
            }
        }
        if (!another_axis_source && input_axis_queue_count == 0) {
            axis_queue_to_free = input_axis_queue;
            input_axis_queue = NULL;
            input_axis_queue_head = 0;
            input_axis_queue_count = 0;
        }
    }
    if (gesture_source) {
        bool another_gesture_source = false;
        for (size_t i = 0; i < INPUT_SOURCE_MAX; i++) {
            if (input_sources[i].active &&
                (input_sources[i].capabilities &
                 SOLAR_OS_INPUT_CAP_GESTURE_EVENTS) != 0) {
                another_gesture_source = true;
                break;
            }
        }
        if (!another_gesture_source) {
            gesture_queue_to_free = input_gesture_queue;
            input_gesture_queue = NULL;
            input_gesture_queue_head = 0;
            input_gesture_queue_count = 0;
        }
    }
    portEXIT_CRITICAL(&input_lock);
    input_notify_wake();
    solar_os_memory_free(pointer_queue_to_free);
    solar_os_memory_free(capture_queue_to_free);
    solar_os_memory_free(axis_queue_to_free);
    solar_os_memory_free(gesture_queue_to_free);
}

esp_err_t solar_os_input_write_key(solar_os_input_source_t source,
                                   uint16_t physical_key,
                                   uint16_t usage,
                                   uint8_t key,
                                   uint8_t modifiers,
                                   solar_os_input_key_action_t action)
{
    if (physical_key == SOLAR_OS_INPUT_PHYSICAL_NONE ||
        action > SOLAR_OS_INPUT_KEY_REPEAT) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t result = ESP_OK;
    portENTER_CRITICAL(&input_lock);
    if (!input_source_valid_locked(source) ||
        (input_sources[source - 1U].capabilities &
         SOLAR_OS_INPUT_CAP_KEY_EVENTS) == 0) {
        result = ESP_ERR_INVALID_STATE;
    } else if (action == SOLAR_OS_INPUT_KEY_PRESS) {
        input_pressed_slot_t *pressed = input_find_pressed_locked(source, physical_key);
        if (pressed == NULL) {
            pressed = input_alloc_pressed_locked();
        }
        if (pressed == NULL) {
            result = ESP_ERR_NO_MEM;
        } else if (!pressed->active) {
            pressed->active = true;
            pressed->event = (solar_os_input_key_event_t) {
                .source = source,
                .physical_key = physical_key,
                .usage = usage,
                .key = key,
                .modifiers = modifiers,
                .action = SOLAR_OS_INPUT_KEY_PRESS,
            };
            input_prepare_key_locked(&pressed->event);
            if (!input_queue_push_locked(&pressed->event)) {
                result = ESP_ERR_NO_MEM;
            } else {
                input_record_key_locked(&pressed->event);
            }
            input_repeat_start_locked(&pressed->event);
        }
    } else if (action == SOLAR_OS_INPUT_KEY_RELEASE) {
        input_pressed_slot_t *pressed = input_find_pressed_locked(source, physical_key);
        if (pressed != NULL) {
            const solar_os_input_key_event_t release = input_release_event(&pressed->event, modifiers);
            memset(pressed, 0, sizeof(*pressed));
            input_repeat_stop_locked(source, physical_key);
            if (!input_queue_push_locked(&release)) {
                result = ESP_ERR_NO_MEM;
            } else {
                input_record_key_locked(&release);
            }
        }
    } else {
        input_pressed_slot_t *pressed = input_find_pressed_locked(source, physical_key);
        if (pressed == NULL) {
            result = ESP_ERR_NOT_FOUND;
        } else {
            solar_os_input_key_event_t repeat = pressed->event;
            repeat.action = SOLAR_OS_INPUT_KEY_REPEAT;
            repeat.modifiers = modifiers;
            if (!input_queue_push_locked(&repeat)) {
                result = ESP_ERR_NO_MEM;
            } else {
                input_record_key_locked(&repeat);
            }
        }
    }
    portEXIT_CRITICAL(&input_lock);
    input_notify_wake();
    return result;
}

esp_err_t solar_os_input_set_key(solar_os_input_source_t source,
                                 uint16_t physical_key, uint16_t usage,
                                 uint8_t key, uint8_t modifiers)
{
    if (physical_key == SOLAR_OS_INPUT_PHYSICAL_NONE) return ESP_ERR_INVALID_ARG;
    esp_err_t result = ESP_OK;
    portENTER_CRITICAL(&input_lock);
    if (!input_source_valid_locked(source) ||
        (input_sources[source - 1U].capabilities & SOLAR_OS_INPUT_CAP_KEY_EVENTS) == 0) {
        result = ESP_ERR_INVALID_STATE;
    } else {
        input_pressed_slot_t *pressed = input_find_pressed_locked(source, physical_key);
        if (pressed && key && pressed->event.layout_switch && pressed->event.usage == usage) {
            portEXIT_CRITICAL(&input_lock);
            return ESP_OK;
        }
        if (pressed && key && pressed->event.key == key &&
            pressed->event.usage == usage && pressed->event.modifiers == modifiers) {
            portEXIT_CRITICAL(&input_lock);
            return ESP_OK;
        }
        const size_t needed = (pressed != NULL ? 1U : 0U) + (key != 0 ? 1U : 0U);
        const bool captured = input_capture_owner != NULL && input_capture_source == source;
        size_t available = INPUT_QUEUE_MAX - input_queue_count;
        /* Captured session shortcuts can still route individual transitions to
         * the desktop. Reserve both possible paths before changing held state. */
        if (captured && INPUT_CAPTURE_QUEUE_MAX - input_capture_count < available)
            available = INPUT_CAPTURE_QUEUE_MAX - input_capture_count;
        input_pressed_slot_t *next = pressed;
        if (key && !next) next = input_alloc_pressed_locked();
        if (needed > available || (key && !next)) {
            result = ESP_ERR_NO_MEM;
        } else {
            if (pressed) {
                const solar_os_input_key_event_t release =
                    input_release_event(&pressed->event, modifiers);
                (void)input_queue_push_locked(&release);
                input_record_key_locked(&release);
                input_repeat_stop_locked(source, physical_key);
                memset(pressed, 0, sizeof(*pressed));
            }
            if (key) {
                next->active = true;
                next->event = (solar_os_input_key_event_t){
                    .source = source, .physical_key = physical_key, .usage = usage,
                    .key = key, .modifiers = modifiers, .action = SOLAR_OS_INPUT_KEY_PRESS,
                };
                input_prepare_key_locked(&next->event);
                (void)input_queue_push_locked(&next->event);
                input_record_key_locked(&next->event);
                input_repeat_start_locked(&next->event);
            }
        }
    }
    portEXIT_CRITICAL(&input_lock);
    input_notify_wake();
    return result;
}

esp_err_t solar_os_input_write_key_tap(solar_os_input_source_t source,
                                       uint16_t physical_key,
                                       uint16_t usage,
                                       uint8_t key,
                                       uint8_t modifiers)
{
    if (key == 0U) {
        return ESP_ERR_INVALID_ARG;
    }

    solar_os_input_key_event_t press = {
        .source = source,
        .physical_key = physical_key,
        .usage = usage,
        .key = key,
        .modifiers = modifiers,
        .action = SOLAR_OS_INPUT_KEY_PRESS,
    };

    esp_err_t result = ESP_OK;
    portENTER_CRITICAL(&input_lock);
    if (!input_source_valid_locked(source) ||
        (input_sources[source - 1U].capabilities &
         SOLAR_OS_INPUT_CAP_KEY_EVENTS) == 0U) {
        result = ESP_ERR_INVALID_STATE;
    } else if (input_queue_count > INPUT_QUEUE_MAX - 2U &&
               !(input_capture_owner != NULL && input_capture_source == source)) {
        result = ESP_ERR_NO_MEM;
    } else {
        input_prepare_key_locked(&press);
        const solar_os_input_key_event_t release = input_release_event(&press, 0U);
        (void)input_queue_push_locked(&press);
        (void)input_queue_push_locked(&release);
        input_record_key_locked(&press);
        input_record_key_locked(&release);
    }
    portEXIT_CRITICAL(&input_lock);
    input_notify_wake();
    return result;
}

esp_err_t solar_os_input_write_char(solar_os_input_source_t source, char ch)
{
    solar_os_input_key_event_t press = {
        .source = source,
        .physical_key = SOLAR_OS_INPUT_PHYSICAL_NONE,
        .usage = SOLAR_OS_INPUT_USAGE_NONE,
        .key = (uint8_t)ch,
        .modifiers = 0,
        .action = SOLAR_OS_INPUT_KEY_PRESS,
    };
    solar_os_input_key_event_t release = press;
    release.action = SOLAR_OS_INPUT_KEY_RELEASE;

    esp_err_t result = ESP_OK;
    portENTER_CRITICAL(&input_lock);
    if (!input_source_valid_locked(source) ||
        (input_sources[source - 1U].capabilities &
         SOLAR_OS_INPUT_CAP_KEY_EVENTS) == 0) {
        result = ESP_ERR_INVALID_STATE;
    } else if (input_queue_count > INPUT_QUEUE_MAX - 2U &&
               !(input_capture_owner != NULL && input_capture_source == source)) {
        result = ESP_ERR_NO_MEM;
    } else {
        (void)input_queue_push_locked(&press);
        (void)input_queue_push_locked(&release);
        input_record_key_locked(&press);
        input_record_key_locked(&release);
    }
    portEXIT_CRITICAL(&input_lock);
    input_notify_wake();
    return result;
}

/* Queue and snapshot under the input lock; invoke observers after unlocking. */
static bool input_publish_gesture_locked(solar_os_input_source_t source,
    const solar_os_input_gesture_event_t *event)
{
    if (!input_gesture_queue_push_locked(event)) return false;
    input_source_diagnostics_state_t *diagnostics = &input_diagnostics[source - 1U];
    input_increment_counter(&diagnostics->gesture_events);
    diagnostics->has_gesture = true;
    diagnostics->last_gesture = *event;
    return true;
}

typedef struct {
    solar_os_input_gesture_event_t events[2];
    size_t count;
    input_gesture_observer_slot_t *observers[INPUT_GESTURE_OBSERVER_MAX];
} input_touch_delivery_t;

static void input_touch_emit_locked(solar_os_input_source_t source,
    solar_os_input_gesture_t gesture, solar_os_input_gesture_direction_t direction,
    int16_t value, input_touch_delivery_t *delivery)
{
    if ((input_sources[source - 1U].gesture_mask &
         SOLAR_OS_INPUT_GESTURE_MASK(gesture)) == 0U) return;
    const solar_os_input_gesture_event_t event = {
        .source = source, .gesture = gesture, .direction = direction, .value = value,
        .flags = gesture == SOLAR_OS_INPUT_GESTURE_DOUBLE_TAP
            ? SOLAR_OS_INPUT_GESTURE_FLAG_DOUBLE :
            gesture == SOLAR_OS_INPUT_GESTURE_EDGE_SWIPE
                ? SOLAR_OS_INPUT_GESTURE_FLAG_EDGE : 0U,
    };
    if (input_route.touch_owned[source - 1U]) {
        input_source_diagnostics_state_t *diagnostics = &input_diagnostics[source - 1U];
        input_increment_counter(&diagnostics->gesture_events);
        diagnostics->has_gesture = true;
        diagnostics->last_gesture = event;
        const solar_os_input_route_event_t routed = {.type=SOLAR_OS_INPUT_ROUTE_GESTURE, .data.gesture=event};
        if (!input_route.pointer_blocked[source - 1U] &&
            input_route.pointer_generation[source - 1U]==input_route.generation)
            input_route_push_locked(&routed);
        return;
    }
    if (delivery->count < 2U && input_publish_gesture_locked(source, &event)) {
        if (delivery->count == 0) input_observers_snapshot_locked(delivery->observers);
        delivery->events[delivery->count++] = event;
    }
}

static void input_touch_deliver(const input_touch_delivery_t *delivery)
{
    input_observers_deliver(delivery->observers, delivery->events, delivery->count);
}

static bool input_touch_available_locked(solar_os_input_source_t source)
{
    const size_t index = source - 1U;
    if (input_sources[index].source_class != SOLAR_OS_INPUT_SOURCE_TOUCH ||
        (input_sources[index].capabilities & SOLAR_OS_INPUT_CAP_GESTURE_EVENTS) == 0U)
        return false;
    if (!input_sources[index].ready || (!input_route.touch_owned[index] &&
        (input_pointer_filter != NULL || pointer_captures[index].owner != NULL || pointer_captures[index].wait_neutral))) {
        memset(&input_sources[index].touch, 0, sizeof(input_sources[index].touch));
        return false;
    }
    return true;
}

static int32_t input_touch_abs(int32_t value) { return value < 0 ? -value : value; }

static bool input_touch_is_edge_swipe(const input_touch_state_t *touch,
    int32_t dx, int32_t dy)
{
    if (touch->width == 0U || touch->height == 0U ||
        touch->start_x < 0 || touch->start_y < 0 ||
        touch->start_x >= touch->width || touch->start_y >= touch->height)
        return false;
    /* Five percent of the shorter native side, rounded up and bounded. */
    unsigned band = ((touch->width < touch->height ? touch->width : touch->height) + 19U) / 20U;
    if (band < INPUT_TOUCH_EDGE_MIN) band = INPUT_TOUCH_EDGE_MIN;
    if (band > INPUT_TOUCH_EDGE_MAX) band = INPUT_TOUCH_EDGE_MAX;
    if (input_touch_abs(dx) > input_touch_abs(dy))
        return dx > 0 ? (unsigned)touch->start_x < band :
            (unsigned)(touch->width - 1U - touch->start_x) < band;
    return dy > 0 ? (unsigned)touch->start_y < band :
        (unsigned)(touch->height - 1U - touch->start_y) < band;
}

static void input_touch_tick_locked(solar_os_input_source_t source, uint32_t now,
    input_touch_delivery_t *delivery)
{
    input_touch_state_t *touch = &input_sources[source - 1U].touch;
    if (touch->pressed && (uint32_t)(now - touch->pressed_ms) > INPUT_TOUCH_TAP_MS)
        touch->second_tap = false;
    if (touch->pending_tap && !(touch->pressed && touch->second_tap) &&
        (uint32_t)(now - touch->tap_ms) > INPUT_TOUCH_DOUBLE_MS) {
        input_touch_emit_locked(source, SOLAR_OS_INPUT_GESTURE_TAP,
            SOLAR_OS_INPUT_GESTURE_DIRECTION_NONE, 1, delivery);
        touch->pending_tap = false;
    }
    if (touch->pressed && !touch->moved && !touch->held &&
        (uint32_t)(now - touch->pressed_ms) >= INPUT_TOUCH_HOLD_MS) {
        /* A second contact that becomes a hold cannot complete a double tap. */
        if (touch->pending_tap) {
            input_touch_emit_locked(source, SOLAR_OS_INPUT_GESTURE_TAP,
                SOLAR_OS_INPUT_GESTURE_DIRECTION_NONE, 1, delivery);
            touch->pending_tap = false;
        }
        input_touch_emit_locked(source, SOLAR_OS_INPUT_GESTURE_HOLD,
            SOLAR_OS_INPUT_GESTURE_DIRECTION_NONE, INPUT_TOUCH_HOLD_MS, delivery);
        touch->held = true;
    }
}

static void input_touch_pointer_locked(solar_os_input_source_t source,
    const solar_os_input_pointer_event_t *event, uint32_t now,
    uint16_t orientation_degrees, uint16_t width, uint16_t height,
    input_touch_delivery_t *delivery)
{
    if (!input_touch_available_locked(source) ||
        event->mode != SOLAR_OS_INPUT_POINTER_ABSOLUTE) return;
    input_touch_state_t *touch = &input_sources[source - 1U].touch;
    if (event->action == SOLAR_OS_INPUT_POINTER_PRESS) {
        if (touch->pressed) {
            /* Overlapping/restarted contacts are not a single-finger stroke. */
            memset(touch, 0, sizeof(*touch));
            return;
        }
        input_touch_tick_locked(source, now, delivery);
        touch->second_tap = touch->pending_tap &&
            strcmp(touch->target, event->target) == 0 &&
            input_touch_abs((int32_t)event->x - touch->tap_x) <= INPUT_TOUCH_DOUBLE_SLOP &&
            input_touch_abs((int32_t)event->y - touch->tap_y) <= INPUT_TOUCH_DOUBLE_SLOP;
        if (touch->pending_tap && !touch->second_tap) {
            input_touch_emit_locked(source, SOLAR_OS_INPUT_GESTURE_TAP,
                SOLAR_OS_INPUT_GESTURE_DIRECTION_NONE, 1, delivery);
            touch->pending_tap = false;
        }
        touch->pressed = true;
        touch->moved = touch->held = false;
        touch->pointer_id = event->pointer_id;
        touch->orientation_degrees = orientation_degrees;
        touch->width = width;
        touch->height = height;
        const input_source_diagnostics_state_t *diagnostics = &input_diagnostics[source - 1U];
        if (diagnostics->calibration_enabled) {
            touch->width = diagnostics->calibration.width;
            touch->height = diagnostics->calibration.height;
        }
        touch->start_x = event->x; touch->start_y = event->y;
        touch->pressed_ms = now;
        memcpy(touch->target, event->target, sizeof(touch->target));
        return;
    }
    if (!touch->pressed) return;
    if (touch->pointer_id != event->pointer_id || strcmp(touch->target, event->target)) {
        memset(touch, 0, sizeof(*touch));
        return;
    }
    const int32_t dx = (int32_t)event->x - touch->start_x;
    const int32_t dy = (int32_t)event->y - touch->start_y;
    const int32_t ax = input_touch_abs(dx), ay = input_touch_abs(dy);
    touch->moved |= ax > INPUT_TOUCH_SLOP || ay > INPUT_TOUCH_SLOP;
    if (touch->moved || (uint32_t)(now - touch->pressed_ms) > INPUT_TOUCH_TAP_MS)
        touch->second_tap = false;
    input_touch_tick_locked(source, now, delivery);
    if (event->action != SOLAR_OS_INPUT_POINTER_RELEASE) return;
    const uint32_t duration = now - touch->pressed_ms;
    touch->pressed = false;
    if (touch->held) return;
    if (!touch->moved && duration <= INPUT_TOUCH_TAP_MS) {
        if (touch->second_tap) {
            touch->pending_tap = false;
            input_touch_emit_locked(source, SOLAR_OS_INPUT_GESTURE_DOUBLE_TAP,
                SOLAR_OS_INPUT_GESTURE_DIRECTION_NONE, 2, delivery);
        } else {
            touch->pending_tap = true;
            touch->tap_ms = now;
            touch->tap_x = event->x; touch->tap_y = event->y;
        }
    } else if (duration <= INPUT_TOUCH_SWIPE_MS &&
               ((ax >= INPUT_TOUCH_SWIPE_DISTANCE && ax * 2 >= ay * 3) ||
                (ay >= INPUT_TOUCH_SWIPE_DISTANCE && ay * 2 >= ax * 3))) {
        int32_t screen_dx = dx, screen_dy = dy;
        switch (touch->orientation_degrees) {
        case 90: screen_dx = dy; screen_dy = -dx; break;
        case 180: screen_dx = -dx; screen_dy = -dy; break;
        case 270: screen_dx = -dy; screen_dy = dx; break;
        default: break;
        }
        const solar_os_input_gesture_direction_t direction = input_touch_abs(screen_dx) > input_touch_abs(screen_dy)
            ? (screen_dx > 0 ? SOLAR_OS_INPUT_GESTURE_DIRECTION_EAST : SOLAR_OS_INPUT_GESTURE_DIRECTION_WEST)
            : (screen_dy > 0 ? SOLAR_OS_INPUT_GESTURE_DIRECTION_SOUTH : SOLAR_OS_INPUT_GESTURE_DIRECTION_NORTH);
        const int32_t distance = ax > ay ? ax : ay;
        const solar_os_input_gesture_t gesture = input_touch_is_edge_swipe(touch, dx, dy)
            ? SOLAR_OS_INPUT_GESTURE_EDGE_SWIPE : SOLAR_OS_INPUT_GESTURE_SWIPE;
        input_touch_emit_locked(source, gesture, direction,
            distance > INT16_MAX ? INT16_MAX : (int16_t)distance, delivery);
    }
}

void solar_os_input_poll(void)
{
    for (size_t i = 0; i < INPUT_SOURCE_MAX; i++) {
        const solar_os_input_source_t source = (solar_os_input_source_t)(i + 1U);
        input_touch_delivery_t delivery = {0};
        portENTER_CRITICAL(&input_lock);
        if (input_source_valid_locked(source) && input_touch_available_locked(source))
            input_touch_tick_locked(source, input_now_ms(), &delivery);
        portEXIT_CRITICAL(&input_lock);
        input_touch_deliver(&delivery);
    }
}

esp_err_t solar_os_input_write_pointer(solar_os_input_source_t source,
                                       const solar_os_input_pointer_event_t *event)
{
    if (event == NULL) return ESP_ERR_INVALID_ARG;
    const solar_os_input_pointer_sample_t sample = {
        .event = *event, .time_ms = input_now_ms(),
    };
    return solar_os_input_write_pointer_sample(source, &sample);
}

void solar_os_input_set_display_orientation_resolver(
    solar_os_input_display_orientation_resolver_t resolver)
{
    portENTER_CRITICAL(&input_lock);
    input_display_orientation_resolver = resolver;
    portEXIT_CRITICAL(&input_lock);
}

void solar_os_input_set_display_size_resolver(
    solar_os_input_display_size_resolver_t resolver)
{
    portENTER_CRITICAL(&input_lock);
    input_display_size_resolver = resolver;
    portEXIT_CRITICAL(&input_lock);
}

esp_err_t solar_os_input_write_pointer_sample(solar_os_input_source_t source,
    const solar_os_input_pointer_sample_t *sample)
{
    if (sample == NULL) return ESP_ERR_INVALID_ARG;
    const solar_os_input_pointer_event_t *event = &sample->event;
    if (event == NULL || event->mode > SOLAR_OS_INPUT_POINTER_RELATIVE ||
        event->action > SOLAR_OS_INPUT_POINTER_RELEASE ||
        event->target[SOLAR_OS_INPUT_POINTER_TARGET_MAX - 1U] != '\0') {
        return ESP_ERR_INVALID_ARG;
    }

    uint16_t orientation_degrees = 0;
    uint16_t width = 0, height = 0;
    if (event->mode == SOLAR_OS_INPUT_POINTER_ABSOLUTE &&
        event->action == SOLAR_OS_INPUT_POINTER_PRESS && event->target[0] != '\0') {
        portENTER_CRITICAL(&input_lock);
        solar_os_input_display_orientation_resolver_t resolver = input_display_orientation_resolver;
        solar_os_input_display_size_resolver_t size_resolver = input_display_size_resolver;
        portEXIT_CRITICAL(&input_lock);
        if (resolver != NULL) orientation_degrees = resolver(event->target);
        if (size_resolver != NULL && !size_resolver(event->target, &width, &height))
            width = height = 0;
    }
    esp_err_t result = ESP_OK;
    input_touch_delivery_t delivery = {0};
    portENTER_CRITICAL(&input_lock);
    if (!input_source_valid_locked(source) ||
        (event->mode == SOLAR_OS_INPUT_POINTER_ABSOLUTE &&
         (input_sources[source - 1U].capabilities &
          SOLAR_OS_INPUT_CAP_POINTER_ABSOLUTE) == 0) ||
        (event->mode == SOLAR_OS_INPUT_POINTER_RELATIVE &&
         (input_sources[source - 1U].capabilities &
          SOLAR_OS_INPUT_CAP_POINTER_RELATIVE) == 0) ||
        input_pointer_queue == NULL) {
        result = ESP_ERR_INVALID_STATE;
    } else {
        input_pointer_capture_t *capture = &pointer_captures[source - 1U];
        if (capture->boundary && (int32_t)(sample->time_ms - capture->boundary_ms) <= 0) {
            /* A producer may still have interrupt samples from before the
             * claim/release boundary. They belong to the discarded gesture. */
            portEXIT_CRITICAL(&input_lock);
            return ESP_OK;
        }
        capture->boundary = false;
        input_source_diagnostics_state_t *diagnostics =
            &input_diagnostics[source - 1U];
        solar_os_input_pointer_event_t raw = *event;
        raw.source = source;
        solar_os_input_pointer_event_t queued = raw;
        input_apply_calibration_locked(diagnostics, &queued);
        queued.source = source;
        bool accepted = true;
        solar_os_input_pointer_sample_t routed_sample = *sample;
        routed_sample.event = queued;
        if (input_route_pointer_locked(&routed_sample)) {
            /* OS-owned strokes never reach application pointer capture. */
        } else if (capture->owner != NULL) {
            input_capture_activity = true;
            if (capture->count == INPUT_POINTER_QUEUE_MAX) {
                capture->head = capture->count = 0;
                capture->reset = true;
            }
            const size_t index = (capture->head + capture->count++) % INPUT_POINTER_QUEUE_MAX;
            capture->queue[index] = *sample;
            capture->queue[index].event = queued;
        } else if (capture->wait_neutral) {
            capture->wait_neutral = queued.buttons != 0 ||
                queued.action == SOLAR_OS_INPUT_POINTER_PRESS;
        } else {
            accepted = input_pointer_queue_push_locked(&queued);
        }
        if (!accepted) {
            result = ESP_ERR_NO_MEM;
            memset(&input_sources[source - 1U].touch, 0,
                   sizeof(input_sources[source - 1U].touch));
        } else {
            input_touch_pointer_locked(source, &queued, sample->time_ms,
                orientation_degrees, width, height, &delivery);
            input_increment_counter(&diagnostics->pointer_events);
            diagnostics->has_pointer = true;
            diagnostics->last_pointer.event = queued;
            diagnostics->last_pointer.raw_x = raw.x;
            diagnostics->last_pointer.raw_y = raw.y;
            diagnostics->last_pointer.raw_delta_x = raw.delta_x;
            diagnostics->last_pointer.raw_delta_y = raw.delta_y;
        }
    }
    portEXIT_CRITICAL(&input_lock);
    input_notify_wake();
    input_touch_deliver(&delivery);
    return result;
}

static void input_pointer_discard_queued_locked(solar_os_input_source_t source)
{
    const size_t count = input_pointer_queue_count;
    for (size_t i = 0; i < count; i++) {
        const solar_os_input_pointer_event_t event = input_pointer_queue[input_pointer_queue_head];
        input_pointer_queue_head = (input_pointer_queue_head + 1U) % INPUT_POINTER_QUEUE_MAX;
        input_pointer_queue_count--;
        if (event.source != source) (void)input_pointer_queue_push_locked(&event);
    }
}

esp_err_t solar_os_input_capture_pointer(const char *name, const void *owner,
                                         solar_os_input_source_t *source)
{
    if (name == NULL || owner == NULL || source == NULL) return ESP_ERR_INVALID_ARG;
    *source = SOLAR_OS_INPUT_SOURCE_INVALID;
    solar_os_input_pointer_sample_t *queue = solar_os_memory_calloc(
        INPUT_POINTER_QUEUE_MAX, sizeof(*queue), SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
        "input.pointer.capture");
    if (!queue) return ESP_ERR_NO_MEM;
    esp_err_t err = ESP_ERR_NOT_FOUND;
    portENTER_CRITICAL(&input_lock);
    for (size_t i = 0; i < INPUT_SOURCE_MAX; i++) {
        if (!input_sources[i].active || strcmp(input_sources[i].name, name)) continue;
        input_pointer_capture_t *capture = &pointer_captures[i];
        const solar_os_input_pointer_event_t *last = &input_diagnostics[i].last_pointer.event;
        if (!(input_sources[i].capabilities & INPUT_POINTER_CAPABILITIES) || !input_sources[i].ready) {
            err = ESP_ERR_NOT_SUPPORTED;
        } else if (capture->owner || last->buttons || last->action == SOLAR_OS_INPUT_POINTER_PRESS ||
                   capture->wait_neutral) {
            err = ESP_ERR_INVALID_STATE;
        } else {
            *capture = (input_pointer_capture_t){.owner = owner, .queue = queue,
                .boundary = true, .boundary_ms = input_now_ms()};
            *source = (solar_os_input_source_t)(i + 1U);
            memset(&input_sources[i].touch, 0, sizeof(input_sources[i].touch));
            input_pointer_discard_queued_locked(*source);
            queue = NULL;
            err = ESP_OK;
        }
        break;
    }
    portEXIT_CRITICAL(&input_lock);
    solar_os_memory_free(queue);
    return err;
}

void solar_os_input_release_pointer(solar_os_input_source_t source, const void *owner)
{
    solar_os_input_pointer_sample_t *queue = NULL;
    portENTER_CRITICAL(&input_lock);
    if (input_source_valid_locked(source) && owner && pointer_captures[source - 1U].owner == owner) {
        input_pointer_capture_t *capture = &pointer_captures[source - 1U];
        const solar_os_input_pointer_event_t *last = &input_diagnostics[source - 1U].last_pointer.event;
        memset(&input_sources[source - 1U].touch, 0,
               sizeof(input_sources[source - 1U].touch));
        queue = capture->queue;
        *capture = (input_pointer_capture_t){.wait_neutral = last->buttons != 0 ||
            last->action == SOLAR_OS_INPUT_POINTER_PRESS, .boundary = true,
            .boundary_ms = input_now_ms()};
        input_pointer_discard_queued_locked(source);
    }
    portEXIT_CRITICAL(&input_lock);
    solar_os_memory_free(queue);
}

esp_err_t solar_os_input_read_captured_pointer(solar_os_input_source_t source,
    const void *owner, solar_os_input_pointer_sample_t *sample, bool *reset)
{
    if (!owner || !sample || !reset) return ESP_ERR_INVALID_ARG;
    *reset = false;
    esp_err_t err = ESP_ERR_INVALID_STATE;
    portENTER_CRITICAL(&input_lock);
    if (input_source_valid_locked(source) && input_sources[source - 1U].ready &&
        pointer_captures[source - 1U].owner == owner) {
        input_pointer_capture_t *capture = &pointer_captures[source - 1U];
        *reset = capture->reset;
        capture->reset = false;
        err = ESP_ERR_NOT_FOUND;
        if (capture->count) {
            *sample = capture->queue[capture->head];
            capture->head = (capture->head + 1U) % INPUT_POINTER_QUEUE_MAX;
            capture->count--;
            err = ESP_OK;
        }
    }
    portEXIT_CRITICAL(&input_lock);
    return err;
}

bool solar_os_input_pointer_is_captured(solar_os_input_source_t source)
{
    portENTER_CRITICAL(&input_lock);
    const bool captured = input_source_valid_locked(source) && pointer_captures[source - 1U].owner != NULL;
    portEXIT_CRITICAL(&input_lock);
    return captured;
}

esp_err_t solar_os_input_pointer_apply_display_transform(
    solar_os_input_pointer_event_t *event, uint16_t width, uint16_t height,
    uint16_t orientation_degrees, uint8_t scale)
{
    if (event == NULL || scale == 0 || width / scale == 0 || height / scale == 0 ||
        width / scale > INT16_MAX || height / scale > INT16_MAX ||
        event->mode != SOLAR_OS_INPUT_POINTER_ABSOLUTE ||
        (orientation_degrees != 0 && orientation_degrees != 90 &&
         orientation_degrees != 180 && orientation_degrees != 270)) return ESP_ERR_INVALID_ARG;
    int previous_x = event->x - event->delta_x;
    int previous_y = event->y - event->delta_y;
    event->x /= scale; event->y /= scale;
    const int logical_width = width / scale, logical_height = height / scale;
    if (event->x < 0) event->x = 0;
    if (event->y < 0) event->y = 0;
    if (event->x >= logical_width) event->x = logical_width - 1;
    if (event->y >= logical_height) event->y = logical_height - 1;
    event->delta_x = event->x - previous_x / scale;
    event->delta_y = event->y - previous_y / scale;
    return solar_os_input_pointer_apply_orientation(event, logical_width, logical_height, orientation_degrees);
}

esp_err_t solar_os_input_pointer_apply_orientation(
    solar_os_input_pointer_event_t *event,
    uint16_t width,
    uint16_t height,
    uint16_t orientation_degrees)
{
    if (event == NULL || event->mode != SOLAR_OS_INPUT_POINTER_ABSOLUTE ||
        width == 0 || height == 0 || width > INT16_MAX || height > INT16_MAX ||
        (orientation_degrees != 0 && orientation_degrees != 90 &&
         orientation_degrees != 180 && orientation_degrees != 270)) {
        return ESP_ERR_INVALID_ARG;
    }

    const int16_t x = event->x;
    const int16_t y = event->y;
    const int16_t delta_x = event->delta_x;
    const int16_t delta_y = event->delta_y;
    switch (orientation_degrees) {
    case 90:
        event->x = y;
        event->y = (int16_t)(width - 1U - x);
        event->delta_x = delta_y;
        event->delta_y = (int16_t)-delta_x;
        break;
    case 180:
        event->x = (int16_t)(width - 1U - x);
        event->y = (int16_t)(height - 1U - y);
        event->delta_x = (int16_t)-delta_x;
        event->delta_y = (int16_t)-delta_y;
        break;
    case 270:
        event->x = (int16_t)(height - 1U - y);
        event->y = x;
        event->delta_x = (int16_t)-delta_y;
        event->delta_y = delta_x;
        break;
    default:
        break;
    }
    return ESP_OK;
}

esp_err_t solar_os_input_write_axis(solar_os_input_source_t source,
                                    const solar_os_input_axis_event_t *event)
{
    if (event == NULL || event->axis < SOLAR_OS_INPUT_AXIS_X ||
        event->axis >= SOLAR_OS_INPUT_AXIS_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t result = ESP_OK;
    portENTER_CRITICAL(&input_lock);
    if (!input_source_valid_locked(source) ||
        (input_sources[source - 1U].capabilities &
         SOLAR_OS_INPUT_CAP_AXIS_EVENTS) == 0 ||
        input_axis_queue == NULL) {
        result = ESP_ERR_INVALID_STATE;
    } else {
        solar_os_input_axis_event_t queued = *event;
        queued.source = source;
        if (!input_axis_queue_push_locked(&queued)) {
            result = ESP_ERR_NO_MEM;
        } else {
            input_source_diagnostics_state_t *diagnostics =
                &input_diagnostics[source - 1U];
            input_increment_counter(&diagnostics->axis_events);
            diagnostics->has_axis = true;
            diagnostics->last_axis = queued;
        }
    }
    portEXIT_CRITICAL(&input_lock);
    input_notify_wake();
    return result;
}

esp_err_t solar_os_input_write_gesture(
    solar_os_input_source_t source,
    const solar_os_input_gesture_event_t *event)
{
    if (event == NULL || event->gesture < SOLAR_OS_INPUT_GESTURE_FLICK ||
        event->gesture >= SOLAR_OS_INPUT_GESTURE_COUNT ||
        event->direction < SOLAR_OS_INPUT_GESTURE_DIRECTION_NONE ||
        event->direction >= SOLAR_OS_INPUT_GESTURE_DIRECTION_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t result = ESP_OK;
    solar_os_input_gesture_event_t queued = {0};
    input_gesture_observer_slot_t *observers[INPUT_GESTURE_OBSERVER_MAX] = {0};
    portENTER_CRITICAL(&input_lock);
    if (!input_source_valid_locked(source) ||
        (input_sources[source - 1U].capabilities &
         SOLAR_OS_INPUT_CAP_GESTURE_EVENTS) == 0 ||
        input_gesture_queue == NULL) {
        result = ESP_ERR_INVALID_STATE;
    } else {
        queued = *event;
        queued.source = source;
        if (!input_gesture_queue_push_locked(&queued)) {
            result = ESP_ERR_NO_MEM;
        } else {
            input_source_diagnostics_state_t *diagnostics =
                &input_diagnostics[source - 1U];
            input_increment_counter(&diagnostics->gesture_events);
            diagnostics->has_gesture = true;
            diagnostics->last_gesture = queued;
            input_observers_snapshot_locked(observers);
        }
    }
    portEXIT_CRITICAL(&input_lock);
    input_notify_wake();
    if (result == ESP_OK) {
        input_observers_deliver(observers, &queued, 1);
    }
    return result;
}

esp_err_t solar_os_input_source_set_gestures(solar_os_input_source_t source,
                                             uint32_t gesture_mask)
{
    if ((gesture_mask & ~SOLAR_OS_INPUT_GESTURE_MASK_ALL) != 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    portENTER_CRITICAL(&input_lock);
    if (!input_source_valid_locked(source) ||
        (input_sources[source - 1U].capabilities &
         SOLAR_OS_INPUT_CAP_GESTURE_EVENTS) == 0U) {
        portEXIT_CRITICAL(&input_lock);
        return ESP_ERR_INVALID_STATE;
    }
    input_sources[source - 1U].gesture_mask = gesture_mask;
    portEXIT_CRITICAL(&input_lock);
    return ESP_OK;
}

esp_err_t solar_os_input_gesture_observer_register(
    solar_os_input_gesture_observer_t observer,
    void *context)
{
    if (observer == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t result = ESP_ERR_NO_MEM;
    portENTER_CRITICAL(&input_lock);
    for (size_t i = 0; i < INPUT_GESTURE_OBSERVER_MAX; i++) {
        if (input_gesture_observers[i].observer == observer &&
            input_gesture_observers[i].context == context) {
            result = ESP_ERR_INVALID_STATE;
            break;
        }
    }
    if (result != ESP_ERR_INVALID_STATE) {
        for (size_t i = 0; i < INPUT_GESTURE_OBSERVER_MAX; i++) {
            if (input_gesture_observers[i].observer == NULL) {
                input_gesture_observers[i].observer = observer;
                input_gesture_observers[i].context = context;
                result = ESP_OK;
                break;
            }
        }
    }
    portEXIT_CRITICAL(&input_lock);
    return result;
}

esp_err_t solar_os_input_gesture_observer_try_unregister(
    solar_os_input_gesture_observer_t observer, void *context)
{
    if (!observer) return ESP_ERR_INVALID_ARG;
    esp_err_t result = ESP_ERR_NOT_FOUND;
    portENTER_CRITICAL(&input_lock);
    for (size_t i = 0; i < INPUT_GESTURE_OBSERVER_MAX; ++i) {
        input_gesture_observer_slot_t *slot = &input_gesture_observers[i];
        if (slot->observer == observer && slot->context == context) {
            if (slot->references & INPUT_CALLBACK_REFERENCE_MAX) {
                slot->references |= INPUT_CALLBACK_RETIRING;
                result = ESP_ERR_INVALID_STATE;
            } else {
                memset(slot, 0, sizeof(*slot));
                result = ESP_OK;
            }
            break;
        }
    }
    portEXIT_CRITICAL(&input_lock);
    return result;
}
void solar_os_input_gesture_observer_unregister(
    solar_os_input_gesture_observer_t observer, void *context)
{
    (void)solar_os_input_gesture_observer_try_unregister(observer, context);
}

esp_err_t solar_os_input_pointer_calibration_get(
    solar_os_input_source_t source,
    bool *enabled,
    solar_os_input_pointer_calibration_t *calibration)
{
    if (enabled == NULL || calibration == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t result = ESP_OK;
    portENTER_CRITICAL(&input_lock);
    if (!input_source_valid_locked(source) ||
        (input_sources[source - 1U].capabilities &
         SOLAR_OS_INPUT_CAP_POINTER_ABSOLUTE) == 0) {
        result = ESP_ERR_INVALID_STATE;
    } else {
        *enabled = input_diagnostics[source - 1U].calibration_enabled;
        *calibration = input_diagnostics[source - 1U].calibration;
    }
    portEXIT_CRITICAL(&input_lock);
    return result;
}

esp_err_t solar_os_input_pointer_calibration_set(
    solar_os_input_source_t source,
    const solar_os_input_pointer_calibration_t *calibration)
{
    if (!input_calibration_valid(calibration)) {
        return ESP_ERR_INVALID_ARG;
    }
    char name[SOLAR_OS_INPUT_SOURCE_NAME_MAX];
    portENTER_CRITICAL(&input_lock);
    if (!input_source_valid_locked(source) ||
        (input_sources[source - 1U].capabilities &
         SOLAR_OS_INPUT_CAP_POINTER_ABSOLUTE) == 0) {
        portEXIT_CRITICAL(&input_lock);
        return ESP_ERR_INVALID_STATE;
    }
    strlcpy(name, input_sources[source - 1U].name, sizeof(name));
    portEXIT_CRITICAL(&input_lock);

    esp_err_t err = input_calibration_store(name, calibration);
    if (err != ESP_OK) {
        return err;
    }
    portENTER_CRITICAL(&input_lock);
    if (!input_source_valid_locked(source) ||
        strcmp(input_sources[source - 1U].name, name) != 0) {
        err = ESP_ERR_INVALID_STATE;
    } else {
        input_diagnostics[source - 1U].calibration_enabled = true;
        input_diagnostics[source - 1U].calibration = *calibration;
    }
    portEXIT_CRITICAL(&input_lock);
    return err;
}

esp_err_t solar_os_input_pointer_calibration_default(solar_os_input_source_t source,
    const solar_os_input_pointer_calibration_t *calibration)
{
    if (!input_calibration_valid(calibration)) return ESP_ERR_INVALID_ARG;
    esp_err_t err = ESP_OK;
    portENTER_CRITICAL(&input_lock);
    if (!input_source_valid_locked(source) ||
        !(input_sources[source - 1U].capabilities & SOLAR_OS_INPUT_CAP_POINTER_ABSOLUTE)) {
        err = ESP_ERR_INVALID_STATE;
    } else if (!input_diagnostics[source - 1U].calibration_enabled) {
        input_diagnostics[source - 1U].calibration = *calibration;
        input_diagnostics[source - 1U].calibration_enabled = true;
    }
    portEXIT_CRITICAL(&input_lock);
    return err;
}

esp_err_t solar_os_input_pointer_calibration_reset(solar_os_input_source_t source)
{
    char name[SOLAR_OS_INPUT_SOURCE_NAME_MAX];
    portENTER_CRITICAL(&input_lock);
    if (!input_source_valid_locked(source) ||
        (input_sources[source - 1U].capabilities &
         SOLAR_OS_INPUT_CAP_POINTER_ABSOLUTE) == 0) {
        portEXIT_CRITICAL(&input_lock);
        return ESP_ERR_INVALID_STATE;
    }
    strlcpy(name, input_sources[source - 1U].name, sizeof(name));
    portEXIT_CRITICAL(&input_lock);

    esp_err_t err = input_calibration_erase(name);
    if (err != ESP_OK) {
        return err;
    }
    portENTER_CRITICAL(&input_lock);
    if (!input_source_valid_locked(source) ||
        strcmp(input_sources[source - 1U].name, name) != 0) {
        err = ESP_ERR_INVALID_STATE;
    } else {
        input_diagnostics[source - 1U].calibration_enabled = false;
        memset(&input_diagnostics[source - 1U].calibration,
               0,
               sizeof(input_diagnostics[source - 1U].calibration));
    }
    portEXIT_CRITICAL(&input_lock);
    return err;
}

esp_err_t solar_os_input_pointer_filter_register(
    solar_os_input_pointer_filter_t filter,
    void *context)
{
    if (filter == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t result = ESP_OK;
    portENTER_CRITICAL(&input_lock);
    if (input_pointer_filter != NULL) {
        result = ESP_ERR_INVALID_STATE;
    } else {
        input_pointer_filter = filter;
        input_pointer_filter_context = context;
        input_pointer_filter_references = 0;
        for (size_t i = 0; i < INPUT_SOURCE_MAX; i++)
            memset(&input_sources[i].touch, 0, sizeof(input_sources[i].touch));
    }
    portEXIT_CRITICAL(&input_lock);
    return result;
}

esp_err_t solar_os_input_pointer_filter_try_unregister(
    solar_os_input_pointer_filter_t filter, void *context)
{
    if (!filter) return ESP_ERR_INVALID_ARG;
    esp_err_t result = ESP_ERR_NOT_FOUND;
    portENTER_CRITICAL(&input_lock);
    if (input_pointer_filter == filter && input_pointer_filter_context == context) {
        if (input_pointer_filter_references & INPUT_CALLBACK_REFERENCE_MAX) {
            input_pointer_filter_references |= INPUT_CALLBACK_RETIRING;
            result = ESP_ERR_INVALID_STATE;
        } else {
            input_pointer_filter = NULL;
            input_pointer_filter_context = NULL;
            input_pointer_filter_references = 0;
            result = ESP_OK;
        }
    }
    portEXIT_CRITICAL(&input_lock);
    return result;
}
void solar_os_input_pointer_filter_unregister(
    solar_os_input_pointer_filter_t filter, void *context)
{
    (void)solar_os_input_pointer_filter_try_unregister(filter, context);
}

bool solar_os_input_pointer_filter_event(const solar_os_input_pointer_event_t *event)
{
    if (!event) return false;
    solar_os_input_pointer_filter_t filter = NULL;
    void *context = NULL;
    portENTER_CRITICAL(&input_lock);
    if (input_pointer_filter && input_pointer_filter_references < INPUT_CALLBACK_REFERENCE_MAX) {
        ++input_pointer_filter_references;
        filter = input_pointer_filter;
        context = input_pointer_filter_context;
    }
    portEXIT_CRITICAL(&input_lock);
    if (!filter) return false;
    const bool consumed = filter(event, context);
    portENTER_CRITICAL(&input_lock);
    --input_pointer_filter_references;
    if (input_pointer_filter_references == INPUT_CALLBACK_RETIRING) {
        input_pointer_filter = NULL;
        input_pointer_filter_context = NULL;
        input_pointer_filter_references = 0;
    }
    portEXIT_CRITICAL(&input_lock);
    return consumed;
}

static esp_err_t input_capture_keyboard(const char *name, const void *owner, bool shortcuts)
{
    if (name == NULL || owner == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = ESP_ERR_NOT_FOUND;
    portENTER_CRITICAL(&input_lock);
    if (input_capture_owner != NULL) {
        err = ESP_ERR_INVALID_STATE;
    } else {
        for (size_t i = 0; i < INPUT_SOURCE_MAX; i++) {
            if (input_sources[i].active && input_sources[i].ready &&
                (input_sources[i].capabilities & SOLAR_OS_INPUT_CAP_KEY_EVENTS) &&
                strcmp(input_sources[i].name, name) == 0) {
                input_capture_owner = owner;
                input_capture_source = (solar_os_input_source_t)(i + 1U);
                input_capture_session_shortcuts = shortcuts;
                /* Releases from the shortcut that brought this session into
                 * focus must still reach the desktop, even if Alt went up
                 * before capture. Ordinary presses establish guest ownership. */
                input_capture_shortcut_keys = shortcuts ? 0x1fU : 0U;
                /* Discard selected-source input queued before the claim. */
                const size_t queued = input_queue_count;
                for (size_t n = 0; n < queued; n++) {
                    const solar_os_input_key_event_t pending = input_queue[input_queue_head];
                    input_queue_head = (input_queue_head + 1U) % INPUT_QUEUE_MAX;
                    input_queue_count--;
                    bool desktop_release = shortcuts && pending.action == SOLAR_OS_INPUT_KEY_RELEASE &&
                        (pending.key == 0U || pending.key == '\t' ||
                         (pending.key >= SOLAR_OS_KEY_UP && pending.key <= SOLAR_OS_KEY_RIGHT) ||
                         (pending.key >= SOLAR_OS_KEY_CTRL_UP && pending.key <= SOLAR_OS_KEY_CTRL_RIGHT));
                    if (pending.source != input_capture_source || desktop_release) {
                        const size_t tail = (input_queue_head + input_queue_count) % INPUT_QUEUE_MAX;
                        input_queue[tail] = pending;
                        input_queue_count++;
                    }
                }
                input_capture_head = input_capture_count = 0;
                input_capture_reset = false;
                err = ESP_OK;
                break;
            }
        }
    }
    portEXIT_CRITICAL(&input_lock);
    return err;
}

esp_err_t solar_os_input_capture_keyboard(const char *name, const void *owner)
{
    return input_capture_keyboard(name, owner, false);
}

esp_err_t solar_os_input_capture_keyboard_with_shortcuts(const char *name, const void *owner)
{
    return input_capture_keyboard(name, owner, true);
}

void solar_os_input_release_keyboard(const void *owner)
{
    portENTER_CRITICAL(&input_lock);
    if (owner != NULL && input_capture_owner == owner) {
        input_capture_owner = NULL;
        input_capture_source = SOLAR_OS_INPUT_SOURCE_INVALID;
        input_capture_head = input_capture_count = 0;
        input_capture_reset = false;
        input_capture_session_shortcuts = false;
        input_capture_shortcut_keys = 0;
    }
    portEXIT_CRITICAL(&input_lock);
}

bool solar_os_input_keyboard_captured_by(const void *owner)
{
    portENTER_CRITICAL(&input_lock);
    const bool captured = owner != NULL && input_capture_owner == owner;
    portEXIT_CRITICAL(&input_lock);
    return captured;
}

void solar_os_input_release_session_keyboard(void)
{
    portENTER_CRITICAL(&input_lock);
    if (input_capture_session_shortcuts) {
        input_capture_owner = NULL;
        input_capture_source = SOLAR_OS_INPUT_SOURCE_INVALID;
        input_capture_head = input_capture_count = 0;
        input_capture_reset = false;
        input_capture_session_shortcuts = false;
        input_capture_shortcut_keys = 0U;
    }
    portEXIT_CRITICAL(&input_lock);
}

bool solar_os_input_capture_key_event(const solar_os_input_key_event_t *event)
{
    if (event == NULL) {
        return false;
    }
    portENTER_CRITICAL(&input_lock);
    const bool captured = input_capture_push_locked(event);
    portEXIT_CRITICAL(&input_lock);
    input_notify_wake();
    return captured;
}

bool solar_os_input_read_captured_key(const void *owner,
    solar_os_input_key_event_t *event, bool *reset)
{
    if (owner == NULL || event == NULL || reset == NULL) {
        return false;
    }
    bool found = false;
    *reset = false;
    portENTER_CRITICAL(&input_lock);
    if (input_capture_owner == owner) {
        if (input_capture_reset) {
            input_capture_reset = false;
            *reset = found = true;
        } else if (input_capture_count > 0) {
            *event = input_capture_queue[input_capture_head];
            input_capture_head = (input_capture_head + 1U) % INPUT_CAPTURE_QUEUE_MAX;
            input_capture_count--;
            found = true;
        }
    }
    portEXIT_CRITICAL(&input_lock);
    if (found && !*reset) {
        (void)solar_os_input_resolve_layout_key(event);
    }
    return found;
}

uint32_t solar_os_input_key_press_generation(void)
{
    portENTER_CRITICAL(&input_lock);
    const uint32_t generation = input_key_press_generation;
    portEXIT_CRITICAL(&input_lock);
    return generation;
}

bool solar_os_input_take_captured_activity(void)
{
    portENTER_CRITICAL(&input_lock);
    const bool active = input_capture_activity;
    input_capture_activity = false;
    portEXIT_CRITICAL(&input_lock);
    return active;
}

size_t solar_os_input_read_events(solar_os_input_key_event_t *events, size_t event_count)
{
    if (events == NULL || event_count == 0) {
        return 0;
    }

    portENTER_CRITICAL(&input_lock);
    size_t count = 0;
    for (size_t i = 0; i < SOLAR_OS_INPUT_MAX_PRESSED_KEYS && count < event_count; i++) {
        if (input_pressed[i].active && input_pressed[i].event.action == SOLAR_OS_INPUT_KEY_RELEASE) {
            events[count++] = input_pressed[i].event;
            input_record_key_locked(&input_pressed[i].event);
            memset(&input_pressed[i], 0, sizeof(input_pressed[i]));
        }
    }
    input_queue_repeat_if_due_locked();
    while (count < event_count && input_queue_count > 0) {
        events[count++] = input_queue[input_queue_head];
        input_queue_head = (input_queue_head + 1U) % INPUT_QUEUE_MAX;
        input_queue_count--;
    }
    if (input_queue_count == 0) {
        input_queue_head = 0;
    }
    portEXIT_CRITICAL(&input_lock);
    return count;
}

size_t solar_os_input_read_pointer_events(solar_os_input_pointer_event_t *events,
                                          size_t event_count)
{
    if (events == NULL || event_count == 0) {
        return 0;
    }

    solar_os_input_pointer_event_t *queue_to_free = NULL;
    portENTER_CRITICAL(&input_lock);
    size_t count = 0;
    while (input_pointer_queue != NULL && count < event_count &&
           input_pointer_queue_count > 0) {
        events[count++] = input_pointer_queue[input_pointer_queue_head];
        input_pointer_queue_head =
            (input_pointer_queue_head + 1U) % INPUT_POINTER_QUEUE_MAX;
        input_pointer_queue_count--;
    }
    if (input_pointer_queue_count == 0) {
        input_pointer_queue_head = 0;
        bool has_source = false;
        for (size_t i = 0; i < INPUT_SOURCE_MAX; i++) {
            if (input_sources[i].active &&
                (input_sources[i].capabilities & INPUT_POINTER_CAPABILITIES) != 0) {
                has_source = true;
                break;
            }
        }
        if (!has_source) {
            queue_to_free = input_pointer_queue;
            input_pointer_queue = NULL;
        }
    }
    portEXIT_CRITICAL(&input_lock);
    solar_os_memory_free(queue_to_free);
    return count;
}

size_t solar_os_input_read_axis_events(solar_os_input_axis_event_t *events,
                                       size_t event_count)
{
    if (events == NULL || event_count == 0) {
        return 0;
    }

    solar_os_input_axis_event_t *queue_to_free = NULL;
    portENTER_CRITICAL(&input_lock);
    size_t count = 0;
    while (input_axis_queue != NULL && count < event_count &&
           input_axis_queue_count > 0) {
        events[count++] = input_axis_queue[input_axis_queue_head];
        input_axis_queue_head =
            (input_axis_queue_head + 1U) % INPUT_AXIS_QUEUE_MAX;
        input_axis_queue_count--;
    }
    if (input_axis_queue_count == 0) {
        input_axis_queue_head = 0;
        bool has_source = false;
        for (size_t i = 0; i < INPUT_SOURCE_MAX; i++) {
            if (input_sources[i].active && (input_sources[i].capabilities & SOLAR_OS_INPUT_CAP_AXIS_EVENTS)) {
                has_source = true;
                break;
            }
        }
        if (!has_source) {
            queue_to_free = input_axis_queue;
            input_axis_queue = NULL;
        }
    }
    portEXIT_CRITICAL(&input_lock);
    solar_os_memory_free(queue_to_free);
    return count;
}

size_t solar_os_input_read_gesture_events(solar_os_input_gesture_event_t *events,
                                          size_t event_count)
{
    if (events == NULL || event_count == 0) {
        return 0;
    }

    portENTER_CRITICAL(&input_lock);
    size_t count = 0;
    while (input_gesture_queue != NULL && count < event_count &&
           input_gesture_queue_count > 0) {
        events[count++] = input_gesture_queue[input_gesture_queue_head];
        input_gesture_queue_head =
            (input_gesture_queue_head + 1U) % INPUT_GESTURE_QUEUE_MAX;
        input_gesture_queue_count--;
    }
    if (input_gesture_queue_count == 0) {
        input_gesture_queue_head = 0;
    }
    portEXIT_CRITICAL(&input_lock);
    return count;
}

static size_t input_read_chars_for_source(solar_os_input_source_t source,
                                          bool filter_source,
                                          char *buffer,
                                          size_t buffer_len)
{
    if (buffer == NULL || buffer_len == 0) {
        return 0;
    }

    portENTER_CRITICAL(&input_lock);
    input_flush_retired_releases_locked();
    input_queue_repeat_if_due_locked();
    solar_os_input_key_event_t retained[INPUT_QUEUE_MAX];
    size_t kept = 0;
    size_t count = 0;
    for (size_t i = 0; i < input_queue_count; i++) {
        const size_t read_index = (input_queue_head + i) % INPUT_QUEUE_MAX;
        const solar_os_input_key_event_t queued = input_queue[read_index];
        const bool selected = !filter_source || queued.source == source;
        /* Character readers get the byte key, like every other consumer; a
         * retained event keeps its layout code for the next reader. */
        solar_os_input_key_event_t event = queued;
        (void)input_resolve_layout_key(&event, input_keyboard_layout);
        const bool emits_char =
            (event.action == SOLAR_OS_INPUT_KEY_PRESS ||
             event.action == SOLAR_OS_INPUT_KEY_REPEAT) &&
            event.key != 0;
        const bool tui_fullscreen_altgr =
            (event.modifiers & SOLAR_OS_INPUT_MOD_RIGHT_ALT) != 0 &&
            (event.key == SOLAR_OS_KEY_ENTER || event.key == '\r');
        const bool emits_alt_prefix = emits_char &&
            ((((event.modifiers & SOLAR_OS_INPUT_MOD_ALT) != 0) && event.key == '\t') ||
             (((event.modifiers & SOLAR_OS_INPUT_MOD_LEFT_ALT) != 0) &&
              event.key != SOLAR_OS_KEY_APP_EXIT) ||
             tui_fullscreen_altgr);
        const size_t needed = emits_char ? (emits_alt_prefix ? 2U : 1U) : 0U;
        if (!selected || count + needed > buffer_len) {
            retained[kept++] = queued;
            continue;
        }
        if (emits_alt_prefix) {
            buffer[count++] = (char)SOLAR_OS_KEY_ALT_PREFIX;
        }
        if (emits_char) {
            buffer[count++] = (char)solar_os_input_translate_char_key(event.key, event.modifiers);
        }
    }
    memcpy(input_queue, retained, kept * sizeof(retained[0]));
    input_queue_head = 0;
    input_queue_count = kept;
    input_flush_retired_releases_locked();
    portEXIT_CRITICAL(&input_lock);
    return count;
}

size_t solar_os_input_read_chars(char *buffer, size_t buffer_len)
{
    return input_read_chars_for_source(SOLAR_OS_INPUT_SOURCE_INVALID,
                                       false,
                                       buffer,
                                       buffer_len);
}

size_t solar_os_input_read_source_chars(solar_os_input_source_t source,
                                        char *buffer,
                                        size_t buffer_len)
{
    return input_read_chars_for_source(source, true, buffer, buffer_len);
}

size_t solar_os_input_get_pressed(solar_os_input_key_event_t *keys, size_t key_count)
{
    if (keys == NULL || key_count == 0) {
        return 0;
    }

    portENTER_CRITICAL(&input_lock);
    size_t count = 0;
    for (size_t i = 0; i < SOLAR_OS_INPUT_MAX_PRESSED_KEYS && count < key_count; i++) {
        if (input_pressed[i].active && input_pressed[i].event.action != SOLAR_OS_INPUT_KEY_RELEASE) {
            keys[count++] = input_pressed[i].event;
        }
    }
    portEXIT_CRITICAL(&input_lock);
    return count;
}

solar_os_input_keyboard_layout_t solar_os_input_keyboard_layout(void)
{
    portENTER_CRITICAL(&input_lock);
    const solar_os_input_keyboard_layout_t layout = input_keyboard_layout;
    portEXIT_CRITICAL(&input_lock);
    return layout;
}

static esp_err_t input_save_layout_list(const uint8_t *layouts, size_t count)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(INPUT_NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err != ESP_OK) return err;
    err = nvs_set_u16(nvs, INPUT_NVS_LAYOUT_KEY, layouts[0]);
    if (err == ESP_OK) {
        if (count > 1U) {
            err = nvs_set_blob(nvs, INPUT_NVS_LAYOUTS_KEY, layouts, count);
        } else {
            err = nvs_erase_key(nvs, INPUT_NVS_LAYOUTS_KEY);
            if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
        }
    }
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    if (err == ESP_OK) {
        portENTER_CRITICAL(&input_lock);
        memcpy(input_keyboard_layouts, layouts, count);
        input_keyboard_layout_count = count;
        input_keyboard_layout_index = 0;
        input_keyboard_layout = (solar_os_input_keyboard_layout_t)layouts[0];
        input_wake_generation++;
        portEXIT_CRITICAL(&input_lock);
        input_notify_wake();
    }
    return err;
}

esp_err_t solar_os_input_set_keyboard_layout(solar_os_input_keyboard_layout_t layout)
{
    if ((unsigned)layout >= sizeof(input_keyboard_layout_names) /
                            sizeof(input_keyboard_layout_names[0])) return ESP_ERR_INVALID_ARG;
    const uint8_t value = (uint8_t)layout;
    return input_save_layout_list(&value, 1);
}

esp_err_t solar_os_input_set_keyboard_layout_list(const char *text)
{
    if (text == NULL || text[0] == '\0') return ESP_ERR_INVALID_ARG;
    uint8_t layouts[SOLAR_OS_INPUT_KEYBOARD_LAYOUTS_MAX];
    size_t count = 0;
    for (const char *p = text;;) {
        const char *end = strchr(p, ',');
        const size_t len = end != NULL ? (size_t)(end - p) : strlen(p);
        if (len != 2U || count == sizeof(layouts)) return ESP_ERR_INVALID_ARG;
        const char name[3] = {p[0], p[1], '\0'};
        solar_os_input_keyboard_layout_t layout;
        if (!solar_os_input_parse_keyboard_layout(name, &layout)) return ESP_ERR_INVALID_ARG;
        layouts[count++] = (uint8_t)layout;
        if (end == NULL) break;
        p = end + 1;
    }
    if (!input_layout_list_valid(layouts, count)) return ESP_ERR_INVALID_ARG;
    return input_save_layout_list(layouts, count);
}

esp_err_t solar_os_input_keyboard_layout_list(char *text, size_t text_len)
{
    if (text == NULL || text_len == 0) return ESP_ERR_INVALID_ARG;
    uint8_t layouts[SOLAR_OS_INPUT_KEYBOARD_LAYOUTS_MAX];
    portENTER_CRITICAL(&input_lock);
    const size_t count = input_keyboard_layout_count;
    memcpy(layouts, input_keyboard_layouts, count);
    portEXIT_CRITICAL(&input_lock);
    if (text_len < count * 3U) return ESP_ERR_INVALID_SIZE;
    size_t pos = 0;
    for (size_t i = 0; i < count; i++) {
        const char *name = input_keyboard_layout_names[layouts[i]];
        if (i != 0) text[pos++] = ',';
        text[pos++] = name[0];
        text[pos++] = name[1];
    }
    text[pos] = '\0';
    return ESP_OK;
}

const char *solar_os_input_keyboard_layout_name(solar_os_input_keyboard_layout_t layout)
{
    if ((size_t)layout >= sizeof(input_keyboard_layout_names) /
            sizeof(input_keyboard_layout_names[0])) {
        return "unknown";
    }
    return input_keyboard_layout_names[layout];
}

bool solar_os_input_parse_keyboard_layout(const char *name,
                                          solar_os_input_keyboard_layout_t *layout)
{
    if (name == NULL || layout == NULL) {
        return false;
    }
    for (size_t i = 0; i < sizeof(input_keyboard_layout_names) /
             sizeof(input_keyboard_layout_names[0]); i++) {
        if (strcmp(name, input_keyboard_layout_names[i]) == 0) {
            *layout = (solar_os_input_keyboard_layout_t)i;
            return true;
        }
    }
    return false;
}

typedef struct {
    const char *name;
    uint8_t modifier;
} input_modifier_name_t;

static const input_modifier_name_t input_modifier_names[] = {
    {"CTRL", SOLAR_OS_INPUT_MOD_LEFT_CTRL},
    {"SHIFT", SOLAR_OS_INPUT_MOD_LEFT_SHIFT},
    {"ALT", SOLAR_OS_INPUT_MOD_LEFT_ALT},
    {"GUI", SOLAR_OS_INPUT_MOD_LEFT_GUI},
    {"LCTRL", SOLAR_OS_INPUT_MOD_LEFT_CTRL},
    {"LSHIFT", SOLAR_OS_INPUT_MOD_LEFT_SHIFT},
    {"LALT", SOLAR_OS_INPUT_MOD_LEFT_ALT},
    {"LGUI", SOLAR_OS_INPUT_MOD_LEFT_GUI},
    {"LEFT_CTRL", SOLAR_OS_INPUT_MOD_LEFT_CTRL},
    {"LEFT_SHIFT", SOLAR_OS_INPUT_MOD_LEFT_SHIFT},
    {"LEFT_ALT", SOLAR_OS_INPUT_MOD_LEFT_ALT},
    {"LEFT_GUI", SOLAR_OS_INPUT_MOD_LEFT_GUI},
    {"RCTRL", SOLAR_OS_INPUT_MOD_RIGHT_CTRL},
    {"RSHIFT", SOLAR_OS_INPUT_MOD_RIGHT_SHIFT},
    {"RALT", SOLAR_OS_INPUT_MOD_RIGHT_ALT},
    {"RGUI", SOLAR_OS_INPUT_MOD_RIGHT_GUI},
    {"RIGHT_CTRL", SOLAR_OS_INPUT_MOD_RIGHT_CTRL},
    {"RIGHT_SHIFT", SOLAR_OS_INPUT_MOD_RIGHT_SHIFT},
    {"RIGHT_ALT", SOLAR_OS_INPUT_MOD_RIGHT_ALT},
    {"RIGHT_GUI", SOLAR_OS_INPUT_MOD_RIGHT_GUI},
    {"ALTGR", SOLAR_OS_INPUT_MOD_RIGHT_ALT},
};

static bool input_parse_modifier(const char *name, uint8_t *modifier)
{
    for (size_t i = 0;
         i < sizeof(input_modifier_names) / sizeof(input_modifier_names[0]);
         i++) {
        if (strcasecmp(name, input_modifier_names[i].name) == 0) {
            *modifier = input_modifier_names[i].modifier;
            return true;
        }
    }
    return false;
}

bool solar_os_input_parse_key_chord(const char *text,
                                    uint8_t *key,
                                    uint8_t *modifiers)
{
    if (text == NULL || key == NULL || modifiers == NULL) {
        return false;
    }

    uint8_t parsed_key = 0U;
    if (solar_os_key_parse(text, &parsed_key) && parsed_key != 0U) {
        *key = parsed_key;
        *modifiers = 0U;
        return true;
    }

    char chord[64];
    size_t length = 0U;
    while (length < sizeof(chord) && text[length] != '\0') {
        length++;
    }
    if (length == 0U || length >= sizeof(chord)) {
        return false;
    }
    memcpy(chord, text, length + 1U);

    uint8_t parsed_modifiers = 0U;
    char *cursor = chord;
    for (;;) {
        char *separator = strchr(cursor, '+');
        if (separator != NULL) {
            *separator = '\0';
        }
        if (cursor[0] == '\0') {
            return false;
        }

        uint8_t modifier = 0U;
        if (input_parse_modifier(cursor, &modifier)) {
            parsed_modifiers |= modifier;
        } else if (parsed_key != 0U ||
                   !solar_os_key_parse(cursor, &parsed_key) ||
                   parsed_key == 0U) {
            return false;
        }

        if (separator == NULL) {
            break;
        }
        cursor = separator + 1U;
    }
    if (parsed_key == 0U || parsed_modifiers == 0U) {
        return false;
    }
    *key = parsed_key;
    *modifiers = parsed_modifiers;
    return true;
}

/* Key events carry ASCII or Latin-1 letters from U+00C0; 0x80-0xbf are
 * SolarOS key codes, so other characters cannot be sent as a key. */
static bool input_key_event_char(uint16_t codepoint)
{
    return (codepoint >= 0x20U && codepoint < 0x7fU) ||
        (codepoint >= 0xc0U && codepoint <= 0xffU);
}

static const solar_os_keyboard_layout_key_t *input_layout_key(
    const solar_os_keyboard_layout_t *table, uint16_t usage)
{
    for (uint8_t i = 0; i < table->key_count; i++) {
        if (table->keys[i].usage == usage) {
            return &table->keys[i];
        }
    }
    return NULL;
}

static const solar_os_keyboard_layout_t *input_layout_table(
    solar_os_input_keyboard_layout_t layout)
{
    return &solar_os_keyboard_layouts[(size_t)layout < SOLAR_OS_KEYBOARD_LAYOUT_COUNT ?
                                      (size_t)layout : 0U];
}

/* Text of one table entry: a character, or a dead key index. */
static solar_os_input_text_t input_layout_entry(const solar_os_keyboard_layout_key_t *key,
                                                unsigned index)
{
    if ((key->dead & (1U << index)) != 0U &&
        key->chars[index] < SOLAR_OS_KEYBOARD_DEAD_KEY_COUNT) {
        return (solar_os_input_text_t){
            .codepoint = solar_os_keyboard_dead_keys[key->chars[index]].spacing,
            .dead = (uint8_t)(key->chars[index] + 1U),
        };
    }
    return (solar_os_input_text_t){.codepoint = key->chars[index]};
}

/* Latin letters: Basic Latin to Latin Extended-B, and Latin Extended Additional. */
static bool input_codepoint_latin(uint16_t codepoint)
{
    return codepoint < 0x0250U || (codepoint >= 0x1e00U && codepoint < 0x1f00U);
}

/* Keys whose base character is a non-Latin letter (Cyrillic, ...) type their
 * US character with shortcut modifiers, so Ctrl, Alt and GUI shortcuts work in
 * every layout. */
static bool input_layout_key_non_latin(const solar_os_keyboard_layout_key_t *key)
{
    return key != NULL && (key->dead & 1U) == 0U && !input_codepoint_latin(key->chars[0]);
}

/* The text a layout key types and the byte key consumers get for it. */
static bool input_layout_lookup(uint16_t usage, uint8_t modifiers, bool caps_lock,
                                solar_os_input_keyboard_layout_t layout,
                                solar_os_input_text_t *text, uint8_t *byte)
{
    const solar_os_keyboard_layout_t *table = input_layout_table(layout);
    const solar_os_keyboard_layout_key_t *key = input_layout_key(table, usage);
    if (input_layout_key_non_latin(key) &&
        (modifiers & (SOLAR_OS_INPUT_MOD_CTRL | SOLAR_OS_INPUT_MOD_LEFT_ALT |
                      SOLAR_OS_INPUT_MOD_LEFT_GUI | SOLAR_OS_INPUT_MOD_RIGHT_GUI)) != 0U) {
        table = input_layout_table(SOLAR_OS_INPUT_KEYBOARD_LAYOUT_US);
        key = input_layout_key(table, usage);
    }
    if (key == NULL) {
        return false;
    }
    const bool shift = (modifiers & SOLAR_OS_INPUT_MOD_SHIFT) != 0;
    const bool altgr = table->altgr && (modifiers & SOLAR_OS_INPUT_MOD_RIGHT_ALT) != 0;
    const unsigned level = (shift ? SOLAR_OS_KEYBOARD_LAYOUT_LEVEL_SHIFT : 0U) +
        (altgr ? SOLAR_OS_KEYBOARD_LAYOUT_LEVEL_ALTGR : 0U);
    const solar_os_input_text_t plain = input_layout_entry(key, level);
    const solar_os_input_text_t caps =
        input_layout_entry(key, SOLAR_OS_KEYBOARD_LAYOUT_CAPS + level);
    *text = caps_lock ? caps : plain;
    /* A Caps Lock result that cannot be a key byte (such as capital sharp s)
     * falls back to the character without Caps Lock. */
    if (caps_lock && input_key_event_char(caps.codepoint)) {
        *byte = (uint8_t)caps.codepoint;
    } else {
        *byte = input_key_event_char(plain.codepoint) ? (uint8_t)plain.codepoint : 0U;
    }
    return true;
}

static uint8_t input_usage_to_layout_char(uint16_t usage,
                                          uint8_t modifiers,
                                          bool caps_lock,
                                          solar_os_input_keyboard_layout_t layout)
{
    const bool altgr = input_layout_table(layout)->altgr &&
        (modifiers & SOLAR_OS_INPUT_MOD_RIGHT_ALT) != 0;
    switch (usage) {
    case 0x28: return altgr ? SOLAR_OS_KEY_ENTER : '\n';
    case 0x29: return altgr ? 0 : SOLAR_OS_KEY_ESCAPE;
    case 0x2a: return altgr ? 0 : '\b';
    case 0x2b: return '\t';
    default: break;
    }
    solar_os_input_text_t text;
    uint8_t byte;
    if (!input_layout_lookup(usage, modifiers, caps_lock, layout, &text, &byte)) {
        return 0;
    }
    /* Text that the byte does not carry is resolved again from the event's
     * usage and modifiers; the key code keeps the Caps Lock state. */
    if (text.dead != 0U || (text.codepoint != 0U && text.codepoint != byte)) {
        return caps_lock ? SOLAR_OS_KEY_LAYOUT_TEXT_CAPS : SOLAR_OS_KEY_LAYOUT_TEXT;
    }
    return byte;
}

solar_os_input_text_t solar_os_input_key_text(uint8_t key)
{
    return (solar_os_input_text_t){
        .codepoint = input_key_event_char(key) ? key : 0U,
    };
}

solar_os_input_text_t solar_os_input_resolve_layout_key(solar_os_input_key_event_t *event)
{
    return input_resolve_layout_key(event, solar_os_input_keyboard_layout());
}

uint8_t solar_os_input_translate_hid_usage_byte(uint16_t usage,
                                                uint8_t modifiers,
                                                bool caps_lock)
{
    solar_os_input_key_event_t event = {
        .usage = usage,
        .key = solar_os_input_translate_hid_usage(usage, modifiers, caps_lock),
        .modifiers = modifiers,
    };
    (void)solar_os_input_resolve_layout_key(&event);
    return event.key;
}

/* Callers holding input_lock pass the layout they read under it. */
static solar_os_input_text_t input_resolve_layout_key(solar_os_input_key_event_t *event,
                                                      solar_os_input_keyboard_layout_t layout)
{
    if (event == NULL) {
        return (solar_os_input_text_t){0};
    }
    if (event->key != SOLAR_OS_KEY_LAYOUT_TEXT && event->key != SOLAR_OS_KEY_LAYOUT_TEXT_CAPS) {
        return solar_os_input_key_text(event->key);
    }
    solar_os_input_text_t text = {0};
    uint8_t byte = 0;
    if (event->layout_tag != 0U &&
        (unsigned)event->layout_tag - 1U < SOLAR_OS_KEYBOARD_LAYOUT_COUNT) {
        layout = (solar_os_input_keyboard_layout_t)(event->layout_tag - 1U);
    }
    if (!input_layout_lookup(event->usage, event->modifiers,
                             event->key == SOLAR_OS_KEY_LAYOUT_TEXT_CAPS,
                             layout, &text, &byte)) {
        text = (solar_os_input_text_t){0};
    }
    event->key = byte;
    return text;
}

static uint16_t input_compose(uint8_t dead, uint16_t base)
{
    const solar_os_keyboard_dead_key_t *key = &solar_os_keyboard_dead_keys[dead - 1U];
    size_t low = key->first;
    size_t high = (size_t)key->first + key->count;
    while (low < high) {
        const size_t mid = low + (high - low) / 2U;
        if (solar_os_keyboard_compose[mid].base == base) {
            return solar_os_keyboard_compose[mid].result;
        }
        if (solar_os_keyboard_compose[mid].base < base) {
            low = mid + 1U;
        } else {
            high = mid;
        }
    }
    return 0;
}

size_t solar_os_input_compose_feed(solar_os_input_compose_t *state,
                                   solar_os_input_text_t text,
                                   uint16_t out[2])
{
    if (state == NULL || out == NULL) {
        return 0;
    }
    if (text.dead > SOLAR_OS_KEYBOARD_DEAD_KEY_COUNT) {
        text = (solar_os_input_text_t){0};
    }
    const uint8_t pending = state->dead <= SOLAR_OS_KEYBOARD_DEAD_KEY_COUNT ? state->dead : 0U;
    size_t count = 0;
    if (pending == 0U) {
        if (text.dead != 0U) {
            state->dead = text.dead;
        } else if (text.codepoint != 0U) {
            out[count++] = text.codepoint;
        }
        return count;
    }
    const uint16_t spacing = solar_os_keyboard_dead_keys[pending - 1U].spacing;
    state->dead = 0;
    if (text.dead == pending || (text.dead == 0U && text.codepoint == ' ')) {
        /* Dead key twice or dead key + space: the spacing character. */
        if (spacing != 0U) {
            out[count++] = spacing;
        }
        return count;
    }
    if (text.dead != 0U) {
        if (spacing != 0U) {
            out[count++] = spacing;
        }
        state->dead = text.dead;
        return count;
    }
    if (text.codepoint == 0U) {
        return 0;
    }
    const uint16_t composed = input_compose(pending, text.codepoint);
    if (composed != 0U) {
        out[count++] = composed;
        return count;
    }
    if (spacing != 0U) {
        out[count++] = spacing;
    }
    out[count++] = text.codepoint;
    return count;
}

static uint8_t input_usage_to_function_key(uint16_t usage)
{
    if (usage >= 0x3aU && usage <= 0x45U) {
        return (uint8_t)(SOLAR_OS_KEY_F1 + usage - 0x3aU);
    }
    return 0;
}

static uint8_t input_usage_to_nav_key(uint16_t usage, uint8_t modifiers)
{
    const bool ctrl = (modifiers & SOLAR_OS_INPUT_MOD_CTRL) != 0;
    const bool shift = (modifiers & SOLAR_OS_INPUT_MOD_SHIFT) != 0;
    switch (usage) {
    case 0x4a:
        return ctrl ? (shift ? SOLAR_OS_KEY_CTRL_SHIFT_HOME : SOLAR_OS_KEY_CTRL_HOME) :
            (shift ? SOLAR_OS_KEY_SHIFT_HOME : SOLAR_OS_KEY_HOME);
    case 0x4b: return shift ? SOLAR_OS_KEY_SHIFT_PAGE_UP : SOLAR_OS_KEY_PAGE_UP;
    case 0x4c: return SOLAR_OS_KEY_DELETE;
    case 0x4d:
        return ctrl ? (shift ? SOLAR_OS_KEY_CTRL_SHIFT_END : SOLAR_OS_KEY_CTRL_END) :
            (shift ? SOLAR_OS_KEY_SHIFT_END : SOLAR_OS_KEY_END);
    case 0x4e: return shift ? SOLAR_OS_KEY_SHIFT_PAGE_DOWN : SOLAR_OS_KEY_PAGE_DOWN;
    case 0x4f:
        return ctrl ? (shift ? SOLAR_OS_KEY_CTRL_SHIFT_RIGHT : SOLAR_OS_KEY_CTRL_RIGHT) :
            (shift ? SOLAR_OS_KEY_SHIFT_RIGHT : SOLAR_OS_KEY_RIGHT);
    case 0x50:
        return ctrl ? (shift ? SOLAR_OS_KEY_CTRL_SHIFT_LEFT : SOLAR_OS_KEY_CTRL_LEFT) :
            (shift ? SOLAR_OS_KEY_SHIFT_LEFT : SOLAR_OS_KEY_LEFT);
    case 0x51:
        return ctrl ? (shift ? SOLAR_OS_KEY_CTRL_SHIFT_DOWN : SOLAR_OS_KEY_CTRL_DOWN) :
            (shift ? SOLAR_OS_KEY_SHIFT_DOWN : SOLAR_OS_KEY_DOWN);
    case 0x52:
        return ctrl ? (shift ? SOLAR_OS_KEY_CTRL_SHIFT_UP : SOLAR_OS_KEY_CTRL_UP) :
            (shift ? SOLAR_OS_KEY_SHIFT_UP : SOLAR_OS_KEY_UP);
    default: return 0;
    }
}

uint8_t solar_os_input_translate_char_key(uint8_t key, uint8_t modifiers)
{
    uint16_t usage = 0;
    switch (key) {
    case SOLAR_OS_KEY_UP: usage = 0x52; break;
    case SOLAR_OS_KEY_DOWN: usage = 0x51; break;
    case SOLAR_OS_KEY_LEFT: usage = 0x50; break;
    case SOLAR_OS_KEY_RIGHT: usage = 0x4f; break;
    case SOLAR_OS_KEY_HOME: usage = 0x4a; break;
    case SOLAR_OS_KEY_END: usage = 0x4d; break;
    case SOLAR_OS_KEY_PAGE_UP: usage = 0x4b; break;
    case SOLAR_OS_KEY_PAGE_DOWN: usage = 0x4e; break;
    default: break;
    }
    if (usage) return input_usage_to_nav_key(usage, modifiers);
    if ((modifiers & SOLAR_OS_INPUT_MOD_CTRL) != 0U) {
        if (key >= 'a' && key <= 'z') return (uint8_t)(key - 'a' + 1U);
        if (key >= '@' && key <= '_') return key & 0x1fU;
        if (key == '?') return 0x7fU;
    }
    return key;
}

static uint8_t input_usage_to_control(uint16_t usage,
                                      solar_os_input_keyboard_layout_t layout)
{
    /* Ctrl+letter follows the letter the layout puts on the key (Ctrl+Z on
     * the German Z key, Ctrl+A on the AZERTY A key). Letter keys with a
     * non-Latin letter keep their US letter. */
    const solar_os_keyboard_layout_key_t *key =
        input_layout_key(input_layout_table(layout), usage);
    const uint16_t base = key != NULL && (key->dead & 1U) == 0U ? key->chars[0] : 0U;
    if (base >= 'a' && base <= 'z') {
        return (uint8_t)(base - 'a' + 1U);
    }
    if (usage >= 0x04U && usage <= 0x1dU && (base == 0U || !input_codepoint_latin(base))) {
        return (uint8_t)(usage - 0x04U + 1U);
    }
    switch (usage) {
    case 0x23: return 0x1e;
    case 0x2d: return 0x1f;
    case 0x30: return 0x1d;
    case 0x31: return 0x1c;
    default: return 0;
    }
}

uint8_t solar_os_input_translate_hid_usage(uint16_t usage,
                                           uint8_t modifiers,
                                           bool caps_lock)
{
    const solar_os_input_keyboard_layout_t layout = solar_os_input_keyboard_layout();
    const bool ctrl = (modifiers & SOLAR_OS_INPUT_MOD_CTRL) != 0;
    const bool alt = (modifiers & SOLAR_OS_INPUT_MOD_ALT) != 0;

    if (ctrl && alt && usage == 0x4cU) {
        return SOLAR_OS_KEY_APP_EXIT;
    }
    if (ctrl && !alt) {
        if (layout == SOLAR_OS_INPUT_KEYBOARD_LAYOUT_US && usage == 0x30U) {
            return SOLAR_OS_KEY_APP_EXIT;
        }
        if (usage == 0x2eU ||
            (layout == SOLAR_OS_INPUT_KEYBOARD_LAYOUT_DE && usage == 0x30U)) {
            return SOLAR_OS_KEY_CTRL_PLUS;
        }
        if (layout == SOLAR_OS_INPUT_KEYBOARD_LAYOUT_DE && usage == 0x38U) {
            return 0x1f;
        }
    }

    uint8_t key = input_usage_to_function_key(usage);
    if (key == 0) {
        key = input_usage_to_nav_key(usage, modifiers);
    }
    if (key == 0 && ctrl) {
        key = input_usage_to_control(usage, layout);
    }
    if (key != 0) {
        return key;
    }
    return input_usage_to_layout_char(usage, modifiers, caps_lock, layout);
}

void solar_os_input_get_repeat(uint16_t *rate_cps, uint16_t *delay_ms)
{
    portENTER_CRITICAL(&input_lock);
    if (rate_cps != NULL) {
        *rate_cps = input_repeat_rate_cps;
    }
    if (delay_ms != NULL) {
        *delay_ms = input_repeat_delay_ms;
    }
    portEXIT_CRITICAL(&input_lock);
}

esp_err_t solar_os_input_set_repeat(uint16_t rate_cps, uint16_t delay_ms)
{
    if (delay_ms == 0) {
        solar_os_input_get_repeat(NULL, &delay_ms);
    }
    if (!input_repeat_config_valid(rate_cps, delay_ms)) {
        return ESP_ERR_INVALID_ARG;
    }

    portENTER_CRITICAL(&input_lock);
    input_repeat_rate_cps = rate_cps;
    input_repeat_delay_ms = delay_ms;
    if (rate_cps == 0) {
        memset(&input_repeat, 0, sizeof(input_repeat));
    }
    portEXIT_CRITICAL(&input_lock);

    nvs_handle_t nvs;
    esp_err_t err = nvs_open(INPUT_NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_u16(nvs, INPUT_NVS_REPEAT_RATE_KEY, rate_cps);
    if (err == ESP_OK) {
        err = nvs_set_u16(nvs, INPUT_NVS_REPEAT_DELAY_KEY, delay_ms);
    }
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    nvs_close(nvs);
    return err;
}
