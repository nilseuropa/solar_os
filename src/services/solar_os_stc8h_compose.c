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

/* Composed up and down page through the scrollback, composed right sends
 * tab, which the keypad cannot send any other way, and composed backspace
 * sends delete, since a held backspace only repeats. */
static bool stc8h_repeatable(uint8_t key, uint8_t *composed)
{
    switch (key) {
    case SOLAR_OS_KEY_UP:
        *composed = SOLAR_OS_KEY_PAGE_UP;
        return true;
    case SOLAR_OS_KEY_DOWN:
        *composed = SOLAR_OS_KEY_PAGE_DOWN;
        return true;
    case SOLAR_OS_KEY_RIGHT:
        *composed = (uint8_t)'\t';
        return true;
    case (uint8_t)'\b':
        *composed = SOLAR_OS_KEY_DELETE;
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
    compose->repeat_key = 0U;
}

uint8_t solar_os_stc8h_compose_key(solar_os_stc8h_compose_t *compose,
                                   uint8_t key,
                                   int64_t now_us)
{
    if (compose == NULL || !compose->armed) {
        return key;
    }

    uint8_t composed = 0U;
    if (now_us >= compose->deadline_us ||
        (compose->repeat_key != 0U && key != compose->repeat_key)) {
        /* A repeat only continues with the key that started it; any other
         * key ends the layer and is sent as itself. */
        compose->armed = false;
        compose->repeat_key = 0U;
    } else if (stc8h_repeatable(key, &composed)) {
        /* The layer stays armed for the same key only, so repeated
         * presses, and a held backspace, keep working. */
        compose->repeat_key = key;
        key = composed;
        compose->deadline_us = now_us + SOLAR_OS_STC8H_COMPOSE_TIMEOUT_US;
    } else {
        /* Symbols and control shortcuts are one-shot. */
        compose->armed = false;
        if (stc8h_shortcut(key, &composed) || stc8h_compose(key, &composed)) {
            key = composed;
        }
    }
    return key;
}
