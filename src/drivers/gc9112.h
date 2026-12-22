#pragma once

#include <stdbool.h>
#include "driver/mcpwm_prelude.h"

#define GC9112_DUTY_MAX 1000

typedef struct {
    mcpwm_timer_handle_t timer;
    mcpwm_oper_handle_t oper;
    mcpwm_cmpr_handle_t compare;
    mcpwm_gen_handle_t inputs[2];
    bool timer_enabled;
    bool closing;
} gc9112_t;

/* Start with both inputs low. The caller owns both GPIOs and initially
 * provides a zero-initialized bridge. */
esp_err_t gc9112_open(gc9112_t *bridge, int in1, int in2);
esp_err_t gc9112_drive(gc9112_t *bridge, int duty);
esp_err_t gc9112_brake(gc9112_t *bridge);
esp_err_t gc9112_close(gc9112_t *bridge);
