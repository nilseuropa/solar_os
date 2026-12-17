#pragma once

#include <stdbool.h>
#include <stdint.h>

/* How long an armed compose layer waits for the next key. */
#define SOLAR_OS_STC8H_COMPOSE_TIMEOUT_US 2000000LL

/* Compose layer state for the STC8H keypad's Message key. Callers pass the
 * current time so the layer has no clock or I/O of its own. */
typedef struct {
    bool armed;
    /* The navigation or backspace key that started a repeat, or 0. */
    uint8_t repeat_key;
    int64_t deadline_us;
} solar_os_stc8h_compose_t;

/* Handle a Message key press: arm the layer, or disarm it when it is armed. */
void solar_os_stc8h_compose_message(solar_os_stc8h_compose_t *compose,
                                    int64_t now_us);

/* Apply the layer to one decoded key and return the key to send. */
uint8_t solar_os_stc8h_compose_key(solar_os_stc8h_compose_t *compose,
                                   uint8_t key,
                                   int64_t now_us);
