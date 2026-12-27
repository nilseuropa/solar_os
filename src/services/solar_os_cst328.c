#include "solar_os_cst328.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "esp_check.h"
#include "cst328.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "solar_os_display.h"
#include "solar_os_input.h"
#include "solar_os_gpio_controller.h"
#include "solar_os_task.h"

#define CST328_POLL_MS 10U
#define CST328_TASK_STACK 3072U
#define CST328_TASK_PRIORITY (tskIDLE_PRIORITY + 1)

typedef struct {
    bool active;
    bool pressed;
    volatile bool stop_requested;
    volatile bool worker_done;
    char name[SOLAR_OS_EXPANSION_DEVICE_NAME_MAX];
    char i2c_bus[SOLAR_OS_EXPANSION_TARGET_MAX];
    uint8_t address;
    int reset_pin;
    int irq_pin;
    bool has_reset_line;
    bool has_power_line;
    solar_os_gpio_line_ref_t reset_line;
    solar_os_gpio_line_ref_t power_line;
    uint8_t rotation;
    uint16_t target_width;
    uint16_t target_height;
    uint8_t pointer_id;
    int16_t x;
    int16_t y;
    solar_os_input_source_t input_source;
    TaskHandle_t worker_task;
} solar_os_cst328_device_t;

static const char *TAG = "cst328";
static solar_os_cst328_device_t touch;
/* Attach attempts across the expansion service's retries: the first attach
 * probes the chip as it is; retries reset it first (Phone-OS D-85). */
static unsigned cst328_attach_attempts;

static void cst328_worker(void *arg);

static esp_err_t parse_bindings(const solar_os_expansion_binding_t *bindings,
                                size_t binding_count,
                                solar_os_cst328_device_t *device)
{
    bool have_i2c = false;
    bool have_address = false;
    bool have_reset = false;
    bool have_irq = false;
    bool have_rotation = false;

    if (bindings == NULL || device == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    device->reset_pin = -1;
    device->irq_pin = -1;

    for (size_t i = 0; i < binding_count; i++) {
        const solar_os_expansion_binding_t *binding = &bindings[i];
        switch (binding->kind) {
        case SOLAR_OS_EXPANSION_BINDING_I2C_BUS:
            if (have_i2c) {
                return ESP_ERR_INVALID_ARG;
            }
            strlcpy(device->i2c_bus,
                    binding->target,
                    sizeof(device->i2c_bus));
            have_i2c = true;
            break;
        case SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS:
            if (have_address || binding->value != CST328_ADDRESS) {
                return ESP_ERR_INVALID_ARG;
            }
            device->address = (uint8_t)binding->value;
            have_address = true;
            break;
        case SOLAR_OS_EXPANSION_BINDING_GPIO:
            if (strcmp(binding->role, "reset") == 0 && !have_reset) {
                device->reset_pin = binding->value;
                have_reset = true;
            } else if (strcmp(binding->role, "irq") == 0 && !have_irq) {
                device->irq_pin = binding->value;
                have_irq = true;
            } else {
                return ESP_ERR_INVALID_ARG;
            }
            break;
        case SOLAR_OS_EXPANSION_BINDING_GPIO_LINE:
            if (strcmp(binding->role, "reset") == 0 && !have_reset) {
                strlcpy(device->reset_line.controller, binding->target,
                        sizeof(device->reset_line.controller));
                device->reset_line.line = (uint8_t)binding->value;
                device->has_reset_line = true;
                have_reset = true;
            } else if (strcmp(binding->role, "power") == 0 && !device->has_power_line) {
                strlcpy(device->power_line.controller, binding->target,
                        sizeof(device->power_line.controller));
                device->power_line.line = (uint8_t)binding->value;
                device->has_power_line = true;
            } else {
                return ESP_ERR_INVALID_ARG;
            }
            break;
        case SOLAR_OS_EXPANSION_BINDING_PARAMETER:
            if (strcmp(binding->role, "rotation") != 0 ||
                have_rotation || binding->value < 0 || binding->value > 3) {
                return ESP_ERR_INVALID_ARG;
            }
            device->rotation = (uint8_t)binding->value;
            have_rotation = true;
            break;
        default:
            return ESP_ERR_INVALID_ARG;
        }
    }

    return have_i2c && have_address && have_reset && have_irq && have_rotation
        ? ESP_OK
        : ESP_ERR_INVALID_ARG;
}

static void clear_device(void)
{
    if (touch.input_source != SOLAR_OS_INPUT_SOURCE_INVALID) {
        solar_os_input_source_close(touch.input_source);
    }
    cst328_deinit();
    memset(&touch, 0, sizeof(touch));
}

esp_err_t solar_os_cst328_attach(const char *name,
                                 const solar_os_expansion_binding_t *bindings,
                                 size_t binding_count)
{
    if (name == NULL || name[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    if (touch.active) {
        return ESP_ERR_INVALID_STATE;
    }

    solar_os_cst328_device_t candidate = {0};
    ESP_RETURN_ON_ERROR(parse_bindings(bindings, binding_count, &candidate),
                        TAG,
                        "invalid bindings");
    const unsigned attempt_number = cst328_attach_attempts++;
    solar_os_display_target_t target;
    if (!solar_os_display_find_target(SOLAR_OS_DISPLAY_PRIMARY_TARGET, &target) ||
        target.width == 0 || target.height == 0) {
        return ESP_ERR_NOT_FOUND;
    }
    candidate.target_width = target.native_width ? target.native_width : target.width;
    candidate.target_height = target.native_height ? target.native_height : target.height;
    if (candidate.has_power_line) {
        ESP_RETURN_ON_ERROR(solar_os_gpio_line_configure(&candidate.power_line,
            SOLAR_OS_GPIO_LINE_MODE_OUTPUT, SOLAR_OS_GPIO_LINE_PULL_NONE),
            TAG, "touch power configure failed");
        ESP_RETURN_ON_ERROR(solar_os_gpio_line_write(&candidate.power_line, true),
            TAG, "touch power on failed");
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (candidate.has_reset_line) {
        /* Phone-OS D-85 on this hardware: the chip boots its firmware at
         * power-on and a healthy chip answers identify as it is. The first
         * attach therefore probes without touching reset; only a retry after
         * a failed attach pulses the reset line and waits out the boot,
         * because reset puts a running chip back into boot mode where the
         * identify reads answer zeros. */
        ESP_RETURN_ON_ERROR(solar_os_gpio_line_configure(&candidate.reset_line,
            SOLAR_OS_GPIO_LINE_MODE_OUTPUT, SOLAR_OS_GPIO_LINE_PULL_NONE),
            TAG, "touch reset configure failed");
        if (attempt_number > 0) {
            ESP_RETURN_ON_ERROR(solar_os_gpio_line_write(&candidate.reset_line, false),
                TAG, "touch reset low failed");
            vTaskDelay(pdMS_TO_TICKS(20));
            ESP_RETURN_ON_ERROR(solar_os_gpio_line_write(&candidate.reset_line, true),
                TAG, "touch reset high failed");
            vTaskDelay(pdMS_TO_TICKS(2000));
        }
        candidate.reset_pin = -1;
    }
    ESP_RETURN_ON_ERROR(cst328_init(candidate.i2c_bus,
                                    candidate.address,
                                    candidate.reset_pin,
                                    candidate.irq_pin),
                        TAG,
                        "controller init failed");
    cst328_attach_attempts = 0;

    strlcpy(candidate.name, name, sizeof(candidate.name));
    esp_err_t err = solar_os_input_touch_source_open(candidate.name,
                                                     &candidate.input_source);
    if (err != ESP_OK) {
        cst328_deinit();
        return err;
    }
    candidate.active = true;
    touch = candidate;
    cst328_attach_attempts = 0;
    if (solar_os_task_create_pinned_internal(cst328_worker,
                                             touch.name,
                                             CST328_TASK_STACK,
                                             &touch,
                                             CST328_TASK_PRIORITY,
                                             &touch.worker_task,
                                             tskNO_AFFINITY,
                                             SOLAR_OS_TASK_ROLE_BACKGROUND) != pdPASS) {
        clear_device();
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t solar_os_cst328_detach(const char *name)
{
    if (!touch.active || name == NULL || strcmp(touch.name, name) != 0) {
        return ESP_ERR_NOT_FOUND;
    }
    touch.stop_requested = true;
    (void)xTaskNotifyGive(touch.worker_task);
    if (!solar_os_task_wait_done(touch.worker_task,
                                 &touch.worker_done,
                                 SOLAR_OS_TASK_STOP_WAIT_MS)) {
        return ESP_ERR_TIMEOUT;
    }
    clear_device();
    return ESP_OK;
}

static void poll_device(solar_os_cst328_device_t *device)
{
    if (device == NULL || !device->active) {
        return;
    }

    cst328_sample_t sample;
    if (cst328_read(&sample) != ESP_OK) {
        return;
    }

    uint16_t sample_x = 0;
    uint16_t sample_y = 0;
    if (sample.touched) {
        const uint16_t native_width = (device->rotation & 1U) != 0U
            ? device->target_height : device->target_width;
        const uint16_t native_height = (device->rotation & 1U) != 0U
            ? device->target_width : device->target_height;
        if (sample.x >= native_width || sample.y >= native_height) {
            return;
        }
        switch (device->rotation) {
        case 0:
            sample_x = sample.x;
            sample_y = sample.y;
            break;
        case 1:
            sample_x = sample.y;
            sample_y = (native_width - 1U) - sample.x;
            break;
        case 2:
            sample_x = (native_width - 1U) - sample.x;
            sample_y = (native_height - 1U) - sample.y;
            break;
        default:
            sample_x = (native_height - 1U) - sample.y;
            sample_y = sample.x;
            break;
        }
    }

    solar_os_input_pointer_action_t action;
    if (sample.touched && !device->pressed) {
        action = SOLAR_OS_INPUT_POINTER_PRESS;
    } else if (!sample.touched && device->pressed) {
        action = SOLAR_OS_INPUT_POINTER_RELEASE;
    } else if (sample.touched &&
               (sample_x != (uint16_t)device->x ||
                sample_y != (uint16_t)device->y)) {
        action = SOLAR_OS_INPUT_POINTER_MOVE;
    } else {
        return;
    }

    const int16_t next_x = sample.touched ? (int16_t)sample_x : device->x;
    const int16_t next_y = sample.touched ? (int16_t)sample_y : device->y;
    solar_os_input_pointer_event_t event = {
        .pointer_id = sample.touched ? sample.id : device->pointer_id,
        .buttons = sample.touched ? SOLAR_OS_INPUT_POINTER_BUTTON_PRIMARY : 0,
        .mode = SOLAR_OS_INPUT_POINTER_ABSOLUTE,
        .action = action,
        .x = next_x,
        .y = next_y,
        .delta_x = (int16_t)(next_x - device->x),
        .delta_y = (int16_t)(next_y - device->y),
    };
    strlcpy(event.target,
            SOLAR_OS_DISPLAY_PRIMARY_TARGET,
            sizeof(event.target));
    if (solar_os_input_write_pointer(device->input_source, &event) == ESP_OK) {
        device->pressed = sample.touched;
        device->pointer_id = event.pointer_id;
        device->x = next_x;
        device->y = next_y;
    }
}

static void cst328_worker(void *arg)
{
    solar_os_cst328_device_t *device = arg;
    while (!device->stop_requested) {
        poll_device(device);
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(CST328_POLL_MS));
    }
    device->worker_done = true;
    solar_os_task_delete_internal(NULL);
}
