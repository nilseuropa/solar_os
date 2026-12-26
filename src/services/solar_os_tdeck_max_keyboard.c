#include "solar_os_tdeck_max_keyboard.h"

#include <string.h>
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "pwm_port.h"
#include "solar_os_backlight.h"
#include "solar_os_tca8418.h"
#include "solar_os_memory.h"
#include <stdlib.h>
#include "solar_os_tdeck_max_keymap_generated.h"

/* LilyGO T-Deck Max 4x10 matrix on the same TCA8418 core as the Pager
 * keyboard. Physical positions follow the vendor keypad example, whose
 * TCA8418 scan order mirrors the printed columns. */
void solar_os_tdeck_max_keyboard_map(solar_os_matrix_keyboard_map_t *map)
{
    solar_os_matrix_keyboard_init_map(map, SOLAR_OS_TDECK_MAX_KEYMAP_ROWS,
                                    SOLAR_OS_TDECK_MAX_KEYMAP_COLS);
    for (unsigned layer = 0; layer < SOLAR_OS_INPUT_KEYMAP_LAYER_MAX; layer++)
        memcpy(map->keys[layer], solar_os_tdeck_max_default_keys[layer],
               sizeof(solar_os_tdeck_max_default_keys[layer]));
}

#define TDECK_MAX_DEVICE_MAX 4U
typedef struct {
    bool active, controller_attached;
    char name[SOLAR_OS_EXPANSION_DEVICE_NAME_MAX];
    int backlight_pin;
} tdeck_max_device_t;
static EXT_RAM_BSS_ATTR tdeck_max_device_t tdeck_max_devices[TDECK_MAX_DEVICE_MAX];
static esp_err_t set_backlight(void *user, uint8_t percent)
{
    const tdeck_max_device_t *device = user;
    return pwm_port_set(device->backlight_pin, 5000U, percent);
}
static StaticSemaphore_t tdeck_max_mutex_buffer;
static SemaphoreHandle_t tdeck_max_mutex;
static portMUX_TYPE tdeck_max_init_lock = portMUX_INITIALIZER_UNLOCKED;

static bool take_tdeck_max_mutex(void)
{
    portENTER_CRITICAL(&tdeck_max_init_lock);
    if (tdeck_max_mutex == NULL) tdeck_max_mutex = xSemaphoreCreateMutexStatic(&tdeck_max_mutex_buffer);
    portEXIT_CRITICAL(&tdeck_max_init_lock);
    return tdeck_max_mutex != NULL && xSemaphoreTake(tdeck_max_mutex, portMAX_DELAY) == pdTRUE;
}

static esp_err_t attach_tdeck_max_locked(const char *name,
    const solar_os_expansion_binding_t *bindings, size_t count)
{
    if (name == NULL || name[0] == '\0' ||
        strlen(name) >= SOLAR_OS_EXPANSION_DEVICE_NAME_MAX || bindings == NULL ||
        count > SOLAR_OS_EXPANSION_DEVICE_BINDING_MAX) return ESP_ERR_INVALID_ARG;
    tdeck_max_device_t *device = NULL;
    for (unsigned i = 0; i < TDECK_MAX_DEVICE_MAX; i++) {
        if (tdeck_max_devices[i].active && strcmp(tdeck_max_devices[i].name, name) == 0)
            return ESP_ERR_INVALID_STATE;
        if (!tdeck_max_devices[i].active && device == NULL) device = &tdeck_max_devices[i];
    }
    if (device == NULL) return ESP_ERR_NO_MEM;
    int backlight_pin = -1;
    solar_os_expansion_binding_t controller_bindings[SOLAR_OS_EXPANSION_DEVICE_BINDING_MAX];
    size_t controller_count = 0;
    for (size_t i = 0; i < count; i++) {
        if (bindings[i].kind == SOLAR_OS_EXPANSION_BINDING_PWM) {
            if (strcmp(bindings[i].role, "backlight") != 0 || backlight_pin >= 0 ||
                bindings[i].value < 0) return ESP_ERR_INVALID_ARG;
            backlight_pin = bindings[i].value;
        } else {
            controller_bindings[controller_count++] = bindings[i];
        }
    }
    solar_os_matrix_keyboard_map_t *map = solar_os_memory_alloc(sizeof(*map),
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "keyboard-map");
    if (map == NULL) return ESP_ERR_NO_MEM;
    solar_os_tdeck_max_keyboard_map(map);
    esp_err_t err = ESP_OK;
    device->backlight_pin = backlight_pin;
    if (backlight_pin >= 0) err = solar_os_backlight_register(set_backlight, device);
    if (err == ESP_OK)
        err = solar_os_tca8418_attach_profile(name, controller_bindings, controller_count, map);
    free(map);
    if (err != ESP_OK) {
        solar_os_backlight_unregister(device);
        if (backlight_pin >= 0) (void)pwm_port_stop(backlight_pin);
        return err;
    }
    strlcpy(device->name, name, sizeof(device->name));
    device->backlight_pin = backlight_pin;
    device->controller_attached = true;
    device->active = true;
    return ESP_OK;
}

static esp_err_t detach_tdeck_max_locked(const char *name)
{
    if (name == NULL) return ESP_ERR_INVALID_ARG;
    for (unsigned i = 0; i < TDECK_MAX_DEVICE_MAX; i++) {
        tdeck_max_device_t *device = &tdeck_max_devices[i];
        if (!device->active || strcmp(device->name, name) != 0) continue;
        if (device->controller_attached) {
            const esp_err_t err = solar_os_tca8418_detach(name);
            if (err != ESP_OK) return err;
            device->controller_attached = false;
        }
        if (device->backlight_pin >= 0) {
            solar_os_backlight_unregister(device);
            const esp_err_t err = pwm_port_stop(device->backlight_pin);
            if (err != ESP_OK) return err;
        }
        memset(device, 0, sizeof(*device));
        return ESP_OK;
    }
    return ESP_ERR_NOT_FOUND;
}

esp_err_t solar_os_tdeck_max_keyboard_attach(const char *name,
    const solar_os_expansion_binding_t *bindings, size_t count)
{
    if (!take_tdeck_max_mutex()) return ESP_ERR_NO_MEM;
    const esp_err_t err = attach_tdeck_max_locked(name, bindings, count);
    xSemaphoreGive(tdeck_max_mutex);
    return err;
}

esp_err_t solar_os_tdeck_max_keyboard_detach(const char *name)
{
    if (!take_tdeck_max_mutex()) return ESP_ERR_NO_MEM;
    const esp_err_t err = detach_tdeck_max_locked(name);
    xSemaphoreGive(tdeck_max_mutex);
    return err;
}
