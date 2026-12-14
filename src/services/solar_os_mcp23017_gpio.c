#include <string.h>

#include "esp_check.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "mcp23017.h"
#include "solar_os_expansion.h"
#include "solar_os_gpio_controller.h"
#include "solar_os_memory.h"

typedef struct {
    solar_os_mcp23017_t chip;
    SemaphoreHandle_t mutex;
} mcp23017_gpio_t;

static esp_err_t configure(void *ctx, uint8_t line, solar_os_gpio_line_mode_t mode,
                           solar_os_gpio_line_pull_t pull)
{
    if (pull == SOLAR_OS_GPIO_LINE_PULL_DOWN) return ESP_ERR_NOT_SUPPORTED;

    mcp23017_gpio_t *device = ctx;
    xSemaphoreTake(device->mutex, portMAX_DELAY);
    const esp_err_t err = solar_os_mcp23017_configure_line(&device->chip, line,
        mode == SOLAR_OS_GPIO_LINE_MODE_OUTPUT, pull == SOLAR_OS_GPIO_LINE_PULL_UP);
    xSemaphoreGive(device->mutex);
    return err;
}

static esp_err_t read_line(void *ctx, uint8_t line, bool *level)
{
    mcp23017_gpio_t *device = ctx;
    xSemaphoreTake(device->mutex, portMAX_DELAY);
    const esp_err_t err = solar_os_mcp23017_read_line(&device->chip, line, level);
    xSemaphoreGive(device->mutex);
    return err;
}

static esp_err_t write_line(void *ctx, uint8_t line, bool level)
{
    mcp23017_gpio_t *device = ctx;
    xSemaphoreTake(device->mutex, portMAX_DELAY);
    const esp_err_t err = solar_os_mcp23017_write_line(&device->chip, line, level);
    xSemaphoreGive(device->mutex);
    return err;
}

static const solar_os_gpio_controller_ops_t controller_ops = {
    .configure = configure,
    .read = read_line,
    .write = write_line,
};

static esp_err_t attach(void *user, const char *name, const solar_os_expansion_binding_t *bindings,
                        size_t count, void **instance)
{
    (void)user;
    if (strlen(name) >= SOLAR_OS_GPIO_CONTROLLER_NAME_MAX) return ESP_ERR_INVALID_ARG;
    if (solar_os_gpio_controller_find(name, NULL)) return ESP_ERR_INVALID_STATE;

    solar_os_mcp23017_t chip = {0};
    const char *address_bus = "";
    uint16_t output = 0;
    uint16_t direction = MCP23017_INPUT_MASK;
    for (size_t i = 0; i < count; ++i) {
        const solar_os_expansion_binding_t *binding = &bindings[i];
        if (binding->kind == SOLAR_OS_EXPANSION_BINDING_I2C_BUS) {
            strlcpy(chip.bus, binding->target, sizeof(chip.bus));
        } else if (binding->kind == SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS) {
            chip.address = binding->value;
            address_bus = binding->target;
        } else if (strcmp(binding->role, "output") == 0) {
            output = binding->value;
        } else if (strcmp(binding->role, "direction") == 0) {
            direction = binding->value;
        }
    }
    if (address_bus[0] && strcmp(address_bus, chip.bus) != 0) return ESP_ERR_INVALID_ARG;
    ESP_RETURN_ON_FALSE((direction & ~MCP23017_INPUT_MASK) == 0, ESP_ERR_INVALID_ARG,
                        "mcp23017", "GPA7 and GPB7 must be outputs");

    mcp23017_gpio_t *device = solar_os_memory_alloc(sizeof(*device),
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "mcp23017-gpio");
    if (device == NULL) return ESP_ERR_NO_MEM;
    device->chip = chip;
    device->mutex = xSemaphoreCreateMutex();
    if (device->mutex == NULL) {
        solar_os_memory_free(device);
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = solar_os_mcp23017_init(&device->chip, direction, output, 0);
    if (err == ESP_OK) {
        const solar_os_gpio_controller_registration_t registration = {
            .name = name,
            .line_count = MCP23017_LINE_COUNT,
            .ops = &controller_ops,
            .ctx = device,
        };
        err = solar_os_gpio_controller_register(&registration);
        if (err != ESP_OK) {
            (void)solar_os_mcp23017_init(&device->chip, UINT16_MAX, 0, 0);
        }
    }
    if (err == ESP_OK) {
        *instance = device;
    } else {
        vSemaphoreDelete(device->mutex);
        solar_os_memory_free(device);
    }
    return err;
}

static esp_err_t detach(void *user, const char *name, void *instance)
{
    (void)user;
    mcp23017_gpio_t *device = instance;
    const esp_err_t err = solar_os_gpio_controller_unregister_owned(name, device);
    if (err == ESP_OK) {
        vSemaphoreDelete(device->mutex);
        solar_os_memory_free(device);
    }
    return err;
}

static const int addresses[] = {0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27};
static const solar_os_expansion_binding_spec_t bindings[] = {
    {.key = "i2c", .value_hint = "bus", .kind = SOLAR_OS_EXPANSION_BINDING_I2C_BUS, .required = true},
    {.key = "addr", .value_hint = "0x20..0x27", .kind = SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS,
     .required = true, .allowed_values = addresses, .allowed_value_count = sizeof(addresses) / sizeof(addresses[0])},
    {.key = "output", .role = "output", .value_hint = "0..65535", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER,
     .has_value_range = true, .min_value = 0, .max_value = UINT16_MAX},
    {.key = "direction", .role = "direction", .value_hint = "0..0x7f7f", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER,
     .has_value_range = true, .min_value = 0, .max_value = MCP23017_INPUT_MASK},
};

const solar_os_expansion_driver_t solar_os_mcp23017_gpio_expansion_driver = {
    .name = "mcp23017",
    .category = SOLAR_OS_EXPANSION_CATEGORY_UTILITY,
    .summary = "MCP23017 16-line I2C GPIO controller",
    .required_capabilities = SOLAR_OS_BOARD_CAP_EXPANSION_I2C,
    .early = true,
    .binding_specs = bindings,
    .binding_spec_count = sizeof(bindings) / sizeof(bindings[0]),
    .attach_with_user = attach,
    .detach_with_user = detach,
};
