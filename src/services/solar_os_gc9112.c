#include <math.h>
#include <string.h>

#include "gc9112.h"
#include "solar_os_expansion.h"
#include "solar_os_memory.h"
#include "solar_os_motor.h"

typedef struct {
    gc9112_t bridge;
    solar_os_motor_status_t state;
} gc9112_device_t;

static esp_err_t motor_status(void *ctx, solar_os_motor_status_t *status)
{
    const gc9112_device_t *device = ctx;
    *status = device->state;
    return ESP_OK;
}

static esp_err_t motor_drive(void *ctx, float value)
{
    gc9112_device_t *device = ctx;
    const int duty = lroundf(value * GC9112_DUTY_MAX);
    const esp_err_t ret = gc9112_drive(&device->bridge, duty);
    device->state = (solar_os_motor_status_t){0};
    if (ret == ESP_OK) {
        device->state.mode = duty == 0 ? SOLAR_OS_MOTOR_MODE_COAST :
            duty > 0 ? SOLAR_OS_MOTOR_MODE_FORWARD : SOLAR_OS_MOTOR_MODE_REVERSE;
        device->state.drive_valid = true;
        device->state.drive = (float)duty / GC9112_DUTY_MAX;
    }
    return ret;
}

static esp_err_t motor_coast(void *ctx)
{
    return motor_drive(ctx, 0.0f);
}

static esp_err_t motor_brake(void *ctx)
{
    gc9112_device_t *device = ctx;
    const esp_err_t ret = gc9112_brake(&device->bridge);
    device->state = (solar_os_motor_status_t){
        .mode = ret == ESP_OK ? SOLAR_OS_MOTOR_MODE_BRAKE : SOLAR_OS_MOTOR_MODE_UNKNOWN,
    };
    return ret;
}

static esp_err_t motor_shutdown(void *ctx)
{
    gc9112_device_t *device = ctx;
    device->state = (solar_os_motor_status_t){0};
    return gc9112_close(&device->bridge);
}

static esp_err_t attach(void *user, const char *name, const solar_os_expansion_binding_t *bindings,
                        size_t count, void **instance)
{
    (void)user;
    int in1 = -1;
    int in2 = -1;
    for (size_t i = 0; i < count; i++) {
        if (strcmp(bindings[i].role, "in1") == 0) in1 = bindings[i].value;
        if (strcmp(bindings[i].role, "in2") == 0) in2 = bindings[i].value;
    }
    static const solar_os_motor_ops_t ops = {
        .status = motor_status, .drive = motor_drive, .coast = motor_coast,
        .brake = motor_brake, .shutdown = motor_shutdown,
    };
    gc9112_device_t *device = solar_os_memory_calloc(1, sizeof(*device),
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "gc9112.device");
    if (device == NULL) return ESP_ERR_NO_MEM;
    esp_err_t ret = gc9112_open(&device->bridge, in1, in2);
    if (ret == ESP_OK) {
        device->state.mode = SOLAR_OS_MOTOR_MODE_COAST;
        device->state.drive_valid = true;
        const solar_os_motor_registration_t registration = {
            .name = name, .driver = "gc9112", .ops = &ops, .ctx = device,
        };
        ret = solar_os_motor_register(&registration);
        if (ret != ESP_OK) (void)gc9112_close(&device->bridge);
    }
    if (ret == ESP_OK) *instance = device;
    else solar_os_memory_free(device);
    return ret;
}

static esp_err_t detach(void *user, const char *name, void *instance)
{
    (void)user;
    const esp_err_t ret = solar_os_motor_unregister_owned(name, instance);
    if (ret == ESP_OK) solar_os_memory_free(instance);
    return ret;
}

static const solar_os_expansion_binding_spec_t bindings[] = {
    {.key = "in1", .role = "in1", .value_hint = "gpio", .kind = SOLAR_OS_EXPANSION_BINDING_GPIO, .required = true},
    {.key = "in2", .role = "in2", .value_hint = "gpio", .kind = SOLAR_OS_EXPANSION_BINDING_GPIO, .required = true},
};

const solar_os_expansion_driver_t solar_os_gc9112_expansion_driver = {
    .name = "gc9112", .category = SOLAR_OS_EXPANSION_CATEGORY_UTILITY,
    .summary = "GC9112 dual-input PWM brushed DC motor driver",
    .required_capabilities = SOLAR_OS_BOARD_CAP_EXPANSION_GPIO,
    .binding_specs = bindings, .binding_spec_count = sizeof(bindings) / sizeof(bindings[0]),
    .attach_with_user = attach, .detach_with_user = detach,
};
