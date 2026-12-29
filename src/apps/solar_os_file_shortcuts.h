#pragma once

#include <stdint.h>

#include "solar_os_input.h"
#include "solar_os_keys.h"
#include "solar_os_native_application_events_abi.h"

#define SOLAR_OS_FILE_SHORTCUT_SEARCH_USAGE 0x16U
#define SOLAR_OS_FILE_SHORTCUT_ENTER_USAGE 0x28U

typedef enum {
    SOLAR_OS_FILE_SHORTCUT_NONE,
    SOLAR_OS_FILE_SHORTCUT_SEARCH,
    SOLAR_OS_FILE_SHORTCUT_FULLSCREEN,
} solar_os_file_shortcut_t;

static inline solar_os_file_shortcut_t solar_os_file_shortcut_from_key_event(
    const solar_os_input_key_event_t *event)
{
    if (event == NULL || event->action == SOLAR_OS_INPUT_KEY_RELEASE) {
        return SOLAR_OS_FILE_SHORTCUT_NONE;
    }
    if ((event->modifiers & (SOLAR_OS_INPUT_MOD_ALT | SOLAR_OS_INPUT_MOD_CTRL)) != 0U &&
        (event->usage == SOLAR_OS_FILE_SHORTCUT_SEARCH_USAGE ||
         event->key == 's' || event->key == 'S' || event->key == 0x13U)) {
        return SOLAR_OS_FILE_SHORTCUT_SEARCH;
    }
    if ((event->modifiers & SOLAR_OS_INPUT_MOD_ALT) != 0U &&
        (event->usage == SOLAR_OS_FILE_SHORTCUT_ENTER_USAGE ||
         event->key == SOLAR_OS_KEY_ENTER || event->key == '\r')) {
        return SOLAR_OS_FILE_SHORTCUT_FULLSCREEN;
    }
    return SOLAR_OS_FILE_SHORTCUT_NONE;
}

/* A structured key can also produce layout text, especially with AltGr.
 * Consume all text from a shortcut until a new key or port character arrives. */
static inline bool solar_os_file_shortcut_event(
    const solar_os_application_event_v1_t *event, bool *suppress_text,
    solar_os_file_shortcut_t *shortcut)
{
    *shortcut = SOLAR_OS_FILE_SHORTCUT_NONE;
    if (event->type == SOLAR_OS_EVENT_KEY) {
        *shortcut = solar_os_file_shortcut_from_key_event(&event->data.key);
        *suppress_text = *shortcut != SOLAR_OS_FILE_SHORTCUT_NONE;
    } else if (event->type == SOLAR_OS_EVENT_CHAR) {
        *suppress_text = false;
    }
    return event->type != SOLAR_OS_EVENT_TEXT || !*suppress_text;
}
