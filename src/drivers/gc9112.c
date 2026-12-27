#include "gc9112.h"

#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_rom_sys.h"

#define GC9112_PWM_HZ 20000U
static const char *TAG = "gc9112";

static esp_err_t force_inputs(gc9112_t *bridge, int level)
{
    esp_err_t result = ESP_OK;
    for (size_t i = 0; i < 2; i++) {
        if (bridge->inputs[i] == NULL) continue;
        const esp_err_t ret = mcpwm_generator_set_force_level(bridge->inputs[i], level, true);
        if (result == ESP_OK) result = ret;
    }
    return result;
}

esp_err_t gc9112_close(gc9112_t *bridge)
{
    bridge->closing = true;
    ESP_RETURN_ON_ERROR(force_inputs(bridge, 0), TAG, "coast failed");
    if (bridge->timer_enabled) {
        ESP_RETURN_ON_ERROR(mcpwm_timer_start_stop(bridge->timer, MCPWM_TIMER_STOP_EMPTY),
                            TAG, "timer stop failed");
        esp_rom_delay_us(1000000U / GC9112_PWM_HZ);
        ESP_RETURN_ON_ERROR(mcpwm_timer_disable(bridge->timer), TAG, "timer disable failed");
        bridge->timer_enabled = false;
    }
    for (size_t i = 0; i < 2; i++) {
        if (bridge->inputs[i] == NULL) continue;
        ESP_RETURN_ON_ERROR(mcpwm_del_generator(bridge->inputs[i]), TAG, "generator delete failed");
        bridge->inputs[i] = NULL;
    }
    if (bridge->compare != NULL) {
        ESP_RETURN_ON_ERROR(mcpwm_del_comparator(bridge->compare), TAG, "comparator delete failed");
        bridge->compare = NULL;
    }
    if (bridge->oper != NULL) {
        ESP_RETURN_ON_ERROR(mcpwm_del_operator(bridge->oper), TAG, "operator delete failed");
        bridge->oper = NULL;
    }
    if (bridge->timer != NULL) {
        ESP_RETURN_ON_ERROR(mcpwm_del_timer(bridge->timer), TAG, "timer delete failed");
        bridge->timer = NULL;
    }
    return ESP_OK;
}

esp_err_t gc9112_open(gc9112_t *bridge, int in1, int in2)
{
    if (in1 == in2 || !GPIO_IS_VALID_OUTPUT_GPIO(in1) || !GPIO_IS_VALID_OUTPUT_GPIO(in2)) {
        return ESP_ERR_INVALID_ARG;
    }

    const mcpwm_timer_config_t timer = {
        .group_id = 0, .clk_src = MCPWM_TIMER_CLK_SRC_DEFAULT,
        .resolution_hz = GC9112_PWM_HZ * GC9112_DUTY_MAX,
        .period_ticks = GC9112_DUTY_MAX, .count_mode = MCPWM_TIMER_COUNT_MODE_UP,
    };
    const mcpwm_operator_config_t oper = {.group_id = timer.group_id};
    const mcpwm_comparator_config_t compare = {.flags.update_cmp_on_tez = true};
    const int pins[] = {in1, in2};
    esp_err_t ret;
    ESP_GOTO_ON_ERROR(mcpwm_new_timer(&timer, &bridge->timer), fail, TAG, "timer allocation failed");
    ESP_GOTO_ON_ERROR(mcpwm_new_operator(&oper, &bridge->oper), fail, TAG, "operator allocation failed");
    ESP_GOTO_ON_ERROR(mcpwm_operator_connect_timer(bridge->oper, bridge->timer),
                      fail, TAG, "operator connection failed");
    ESP_GOTO_ON_ERROR(mcpwm_new_comparator(bridge->oper, &compare, &bridge->compare),
                      fail, TAG, "comparator allocation failed");
    ESP_GOTO_ON_ERROR(mcpwm_comparator_set_compare_value(bridge->compare, 1),
                      fail, TAG, "comparator setup failed");
    for (size_t i = 0; i < 2; i++) {
        const mcpwm_generator_config_t generator = {.gen_gpio_num = pins[i]};
        ESP_GOTO_ON_ERROR(mcpwm_new_generator(bridge->oper, &generator, &bridge->inputs[i]),
                          fail, TAG, "generator allocation failed");
        ESP_GOTO_ON_ERROR(mcpwm_generator_set_force_level(bridge->inputs[i], 0, true),
                          fail, TAG, "initial coast failed");
        ESP_GOTO_ON_ERROR(mcpwm_generator_set_action_on_timer_event(bridge->inputs[i],
            MCPWM_GEN_TIMER_EVENT_ACTION(MCPWM_TIMER_DIRECTION_UP, MCPWM_TIMER_EVENT_EMPTY,
                                         MCPWM_GEN_ACTION_HIGH)), fail, TAG, "period action failed");
        ESP_GOTO_ON_ERROR(mcpwm_generator_set_action_on_compare_event(bridge->inputs[i],
            MCPWM_GEN_COMPARE_EVENT_ACTION(MCPWM_TIMER_DIRECTION_UP, bridge->compare,
                                           MCPWM_GEN_ACTION_LOW)), fail, TAG, "compare action failed");
    }
    ESP_GOTO_ON_ERROR(mcpwm_timer_enable(bridge->timer), fail, TAG, "timer enable failed");
    bridge->timer_enabled = true;
    ESP_GOTO_ON_ERROR(mcpwm_timer_start_stop(bridge->timer, MCPWM_TIMER_START_NO_STOP),
                      fail, TAG, "timer start failed");
    return ESP_OK;

fail:
    (void)gc9112_close(bridge);
    return ret;
}

esp_err_t gc9112_drive(gc9112_t *bridge, int duty)
{
    if (bridge->closing || !bridge->timer_enabled) return ESP_ERR_INVALID_STATE;
    if (duty < -GC9112_DUTY_MAX || duty > GC9112_DUTY_MAX) return ESP_ERR_INVALID_ARG;
    if (duty == 0) return force_inputs(bridge, 0);

    const size_t active = duty > 0 ? 0 : 1;
    const unsigned magnitude = duty > 0 ? duty : -duty;
    esp_err_t ret = mcpwm_generator_set_force_level(bridge->inputs[1 - active], 0, true);
    if (ret == ESP_OK && magnitude < GC9112_DUTY_MAX) {
        ret = mcpwm_comparator_set_compare_value(bridge->compare, magnitude);
    }
    if (ret == ESP_OK) {
        ret = mcpwm_generator_set_force_level(bridge->inputs[active],
                                              magnitude == GC9112_DUTY_MAX ? 1 : -1, true);
    }
    if (ret != ESP_OK) (void)force_inputs(bridge, 0);
    return ret;
}

esp_err_t gc9112_brake(gc9112_t *bridge)
{
    if (bridge->closing || !bridge->timer_enabled) return ESP_ERR_INVALID_STATE;
    const esp_err_t ret = force_inputs(bridge, 1);
    if (ret != ESP_OK) (void)force_inputs(bridge, 0);
    return ret;
}
