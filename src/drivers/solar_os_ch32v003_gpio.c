#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "solar_os_buses.h"
#include "solar_os_expansion.h"
#include "solar_os_gpio_controller.h"
#include "solar_os_memory.h"

/* Register protocol implemented by Waveshare's CH32V003 expander firmware. */
enum {
    CH32V003_ADDRESS = 0x24,
    CH32V003_DIRECTION = 0x02,
    CH32V003_OUTPUT = 0x03,
    CH32V003_INPUT = 0x04,
    CH32V003_LINES = 8,
};

typedef struct {
    char bus[SOLAR_OS_EXPANSION_TARGET_MAX];
    uint8_t direction;
    uint8_t output;
    SemaphoreHandle_t lock;
    StaticSemaphore_t lock_storage;
} ch32v003_gpio_t;

static esp_err_t set_bit(ch32v003_gpio_t *device, uint8_t reg,
                         uint8_t *shadow, uint8_t line, bool high)
{
    const uint8_t mask = 1U << line;
    xSemaphoreTake(device->lock, portMAX_DELAY);
    const uint8_t value = high ? *shadow | mask : *shadow & ~mask;
    const esp_err_t error = solar_os_bus_i2c_write_reg(
        device->bus, CH32V003_ADDRESS, reg, &value, sizeof(value));
    if (error == ESP_OK) {
        *shadow = value;
    }
    xSemaphoreGive(device->lock);
    return error;
}

static esp_err_t configure(void *ctx, uint8_t line, solar_os_gpio_line_mode_t mode,
                           solar_os_gpio_line_pull_t pull)
{
    if (pull != SOLAR_OS_GPIO_LINE_PULL_NONE) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    ch32v003_gpio_t *device = ctx;
    return set_bit(device, CH32V003_DIRECTION, &device->direction, line,
                   mode == SOLAR_OS_GPIO_LINE_MODE_OUTPUT);
}

static esp_err_t read_line(void *ctx, uint8_t line, bool *level)
{
    ch32v003_gpio_t *device = ctx;
    uint8_t value;
    const esp_err_t error = solar_os_bus_i2c_read_reg(
        device->bus, CH32V003_ADDRESS, CH32V003_INPUT, &value, sizeof(value));
    if (error == ESP_OK) {
        *level = (value & (1U << line)) != 0U;
    }
    return error;
}

static esp_err_t write_line(void *ctx, uint8_t line, bool level)
{
    ch32v003_gpio_t *device = ctx;
    return set_bit(device, CH32V003_OUTPUT, &device->output, line, level);
}

static const solar_os_gpio_controller_ops_t controller_ops = {
    .configure = configure,
    .read = read_line,
    .write = write_line,
};

static esp_err_t attach(void *user, const char *name,
                        const solar_os_expansion_binding_t *bindings,
                        size_t count, void **instance)
{
    (void)user;
    const char *bus = NULL;
    uint8_t direction = 0U;
    uint8_t output = 0U;
    for (size_t i = 0; i < count; i++) {
        const solar_os_expansion_binding_t *binding = &bindings[i];
        if (binding->kind == SOLAR_OS_EXPANSION_BINDING_I2C_BUS) {
            bus = binding->target;
        } else if (strcmp(binding->role, "direction") == 0) {
            direction = (uint8_t)binding->value;
        } else if (strcmp(binding->role, "output") == 0) {
            output = (uint8_t)binding->value;
        }
    }
    if (bus == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (solar_os_gpio_controller_find(name, NULL)) {
        return ESP_ERR_INVALID_STATE;
    }

    ch32v003_gpio_t *device = solar_os_memory_calloc(
        1, sizeof(*device), SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "ch32v003");
    if (device == NULL) {
        return ESP_ERR_NO_MEM;
    }
    device->lock = xSemaphoreCreateMutexStatic(&device->lock_storage);
    if (device->lock == NULL) {
        solar_os_memory_free(device);
        return ESP_ERR_NO_MEM;
    }
    /* Load the requested levels before enabling any new outputs. */
    esp_err_t error = solar_os_bus_i2c_write_reg(
        bus, CH32V003_ADDRESS, CH32V003_OUTPUT, &output, sizeof(output));
    if (error == ESP_OK) {
        error = solar_os_bus_i2c_write_reg(
            bus, CH32V003_ADDRESS, CH32V003_DIRECTION, &direction, sizeof(direction));
    }
    if (error == ESP_OK) {
        strlcpy(device->bus, bus, sizeof(device->bus));
        device->direction = direction;
        device->output = output;
        const solar_os_gpio_controller_registration_t registration = {
            .name = name,
            .line_count = CH32V003_LINES,
            .ops = &controller_ops,
            .ctx = device,
        };
        error = solar_os_gpio_controller_register(&registration);
    }
    if (error != ESP_OK) {
        vSemaphoreDelete(device->lock);
        solar_os_memory_free(device);
        return error;
    }
    *instance = device;
    return ESP_OK;
}

static esp_err_t detach(void *user, const char *name, void *instance)
{
    (void)user;
    ch32v003_gpio_t *device = instance;
    const esp_err_t error = solar_os_gpio_controller_unregister_owned(name, device);
    if (error == ESP_OK) {
        vSemaphoreDelete(device->lock);
        solar_os_memory_free(device);
    }
    return error;
}

static const int addresses[] = {CH32V003_ADDRESS};
static const solar_os_expansion_binding_spec_t binding_specs[] = {
    {.key = "i2c", .kind = SOLAR_OS_EXPANSION_BINDING_I2C_BUS, .value_hint = "bus",
     .required = true},
    {.key = "addr", .kind = SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS, .value_hint = "0x24",
     .required = true, .allowed_values = addresses, .allowed_value_count = 1},
    {.key = "output", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER, .value_hint = "0..255",
     .role = "output", .has_value_range = true, .min_value = 0, .max_value = UINT8_MAX},
    {.key = "direction", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER, .value_hint = "0..255",
     .role = "direction", .has_value_range = true, .min_value = 0, .max_value = UINT8_MAX},
};

const solar_os_expansion_driver_t solar_os_ch32v003_expansion_driver = {
    .name = "ch32v003",
    .category = SOLAR_OS_EXPANSION_CATEGORY_UTILITY,
    .summary = "Waveshare CH32V003 eight-line I2C GPIO controller",
    .required_capabilities = SOLAR_OS_BOARD_CAP_EXPANSION_I2C,
    .probe_supported = true,
    .early = true,
    .binding_specs = binding_specs,
    .binding_spec_count = sizeof(binding_specs) / sizeof(binding_specs[0]),
    .attach_with_user = attach,
    .detach_with_user = detach,
};
