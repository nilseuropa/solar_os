#include "solar_os_stc8h_compose.h"

#include <stddef.h>

#include "solar_os_keys.h"

/* The STC8H scanner cannot emit tab, pipe, backslash, brackets, or several
 * other programmer characters: its sym layer is fixed in the keypad MCU and
 * the modifier keys are invisible to the host. The Message key therefore
 * arms a one-shot compose layer for the next key. The pairings follow the
 * character's US-keyboard shift position or its mnemonic. */
static bool stc8h_compose(uint8_t key, uint8_t *composed)
{
    switch (key) {
    case ' ':
    case 't':
        *composed = '\t';
        return true;
    case 'p':
        *composed = '|';
        return true;
    case 'b':
        *composed = '\\';
        return true;
    case 'e':
        *composed = '=';
        return true;
    case '5':
        *composed = '%';
        return true;
    case '6':
        *composed = '^';
        return true;
    case '9':
        *composed = '[';
        return true;
    case '0':
        *composed = ']';
        return true;
    case '(':
        *composed = '{';
        return true;
    case ')':
        *composed = '}';
        return true;
    case ',':
        *composed = '<';
        return true;
    case '.':
        *composed = '>';
        return true;
    case 'g':
        *composed = '`';
        return true;
    case 'n':
        *composed = '~';
        return true;
    default:
        return false;
    }
}

/* The keypad has no control key, so the compose layer sends the control
 * character for the letters of the common editing shortcuts. */
static bool stc8h_shortcut(uint8_t key, uint8_t *composed)
{
    switch (key) {
    case 'a':
    case 'c':
    case 'f':
    case 'o':
    case 's':
    case 'v':
    case 'x':
    case 'y':
    case 'z':
        *composed = (uint8_t)(key & 0x1fU);
        return true;
    default:
        return false;
    }
}

void solar_os_stc8h_compose_message(solar_os_stc8h_compose_t *compose,
                                    int64_t now_us)
{
    if (compose == NULL) {
        return;
    }
    /* A second press before the timeout disarms the layer. An expired
     * layer counts as disarmed, so the press re-arms it. */
    compose->armed = !compose->armed || now_us >= compose->deadline_us;
    compose->deadline_us = now_us + SOLAR_OS_STC8H_COMPOSE_TIMEOUT_US;
    compose->shortcut_run = false;
}

uint8_t solar_os_stc8h_compose_key(solar_os_stc8h_compose_t *compose,
                                   uint8_t key,
                                   int64_t now_us)
{
    if (compose == NULL || !compose->armed) {
        return key;
    }

    uint8_t composed = 0U;
    if (now_us >= compose->deadline_us) {
        compose->armed = false;
    } else if (stc8h_shortcut(key, &composed)) {
        /* The keypad does not report a held Message key, so a shortcut
         * keeps the layer armed briefly for the next shortcut only:
         * select all, copy, and paste then take one Message press. */
        key = composed;
        compose->shortcut_run = true;
        compose->deadline_us = now_us + SOLAR_OS_STC8H_SHORTCUT_RUN_US;
    } else if (compose->shortcut_run) {
        compose->armed = false;
    } else if (key == SOLAR_OS_KEY_UP || key == SOLAR_OS_KEY_DOWN ||
               key == SOLAR_OS_KEY_RIGHT || key == (uint8_t)'\b') {
        /* Composed up and down page through the scrollback, composed
         * right sends tab, and composed backspace sends delete. The
         * layer stays armed so repeated presses, and a held backspace,
         * keep working. */
        switch (key) {
        case SOLAR_OS_KEY_UP:
            key = SOLAR_OS_KEY_PAGE_UP;
            break;
        case SOLAR_OS_KEY_DOWN:
            key = SOLAR_OS_KEY_PAGE_DOWN;
            break;
        case '\b':
            key = SOLAR_OS_KEY_DELETE;
            break;
        default:
            key = (uint8_t)'\t';
            break;
        }
        compose->deadline_us = now_us + SOLAR_OS_STC8H_COMPOSE_TIMEOUT_US;
    } else {
        compose->armed = false;
        if (stc8h_compose(key, &composed)) {
            key = composed;
        }
    }
    return key;
}
