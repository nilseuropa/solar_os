#include "solar_os_seesaw_encoder.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "solar_os_buses.h"
#include "solar_os_encoder.h"
#include "solar_os_input.h"
#include "solar_os_keys.h"
#include "solar_os_seesaw_codec.h"
#include "solar_os_task.h"

/*
 * Adafruit I2C QT Rotary Encoder (product 4991) on the seesaw protocol.
 *
 * The worker polls the encoder DELTA register and the button pin. Each detent
 * becomes one Up or Down key, a short press becomes Enter, and a long press
 * becomes Escape, through the same input path as the GPIO rotary-encoder
 * driver. The device also registers a named counter with the encoder service,
 * so "encoder read <name>" and the Python and Lua encoder APIs work. The RGB
 * LED in the knob gives short feedback flashes: blue for a turn, green for a
 * press, and red for a long press. led=0 keeps it dark.
 *
 * A seesaw read is a write, a short wait, and a separate read. A per-device
 * mutex keeps that pair together when the worker and the encoder service use
 * the device at the same time.
 */

#define SEESAW_DEVICE_MAX 4U
#define SEESAW_POLL_MS 15U              /* while the knob is in use */
#define SEESAW_IDLE_POLL_MS 60U         /* after SEESAW_IDLE_AFTER_MS without input */
#define SEESAW_IDLE_AFTER_MS 2000U
#define SEESAW_TASK_STACK 3072U
#define SEESAW_TASK_PRIORITY (tskIDLE_PRIORITY + 1)
#define SEESAW_RESET_WAIT_MS 10U
#define SEESAW_RESET_RETRIES 10U
#define SEESAW_STEP_LIMIT 16
#define SEESAW_BUTTON_DEBOUNCE_MS 25U
#define SEESAW_LONG_PRESS_DEFAULT_MS 600U
#define SEESAW_ERROR_BACKOFF_MS 200U
#define SEESAW_LED_FLASH_MS 90U
#define SEESAW_LED_LONG_FLASH_MS 250U
#define SEESAW_LED_LEVEL_DEFAULT 32U

/* Turning clockwise moves forward (next item = Down), the same as the GPIO
 * rotary-encoder driver. Use invert=1 if a knob feels backwards. */
#define SEESAW_KEY_CLOCKWISE SOLAR_OS_KEY_DOWN
#define SEESAW_KEY_COUNTER_CLOCKWISE SOLAR_OS_KEY_UP

typedef struct {
    bool claimed; /* slot reserved by an attach; protected by slot_lock */
    bool active;
    volatile bool stop_requested;
    volatile bool worker_done;
    char name[SOLAR_OS_EXPANSION_DEVICE_NAME_MAX];
    char i2c_bus[SOLAR_OS_EXPANSION_TARGET_MAX];
    uint8_t address;
    bool invert;
    bool keys;
    uint32_t long_ms;
    uint32_t button_mask;
    solar_os_seesaw_button_t button;
    solar_os_input_source_t input_source;
    TaskHandle_t worker_task;
    SemaphoreHandle_t lock;
    bool encoder_registered;
    bool led;
    uint8_t led_level;
    uint32_t led_color;
    uint32_t led_off_ms;
    uint32_t clockwise;
    uint32_t counter_clockwise;
    uint32_t clicks;
    uint32_t long_presses;
    uint32_t dropped;
    uint32_t bus_errors;
} solar_os_seesaw_device_t;

static const char *TAG = "seesaw-enc";
static EXT_RAM_BSS_ATTR solar_os_seesaw_device_t seesaw_devices[SEESAW_DEVICE_MAX];
/* FreeRTOS objects stay in internal RAM. */
static StaticSemaphore_t seesaw_lock_storage[SEESAW_DEVICE_MAX];
/* Guards the claimed flags, so two attaches cannot take the same slot. */
static portMUX_TYPE slot_lock = portMUX_INITIALIZER_UNLOCKED;

static uint32_t now_ms(void)
{
    return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}

static solar_os_seesaw_device_t *find_device(const char *name)
{
    if (name == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < SEESAW_DEVICE_MAX; i++) {
        if (seesaw_devices[i].active && strcmp(seesaw_devices[i].name, name) == 0) {
            return &seesaw_devices[i];
        }
    }
    return NULL;
}

/* Reserve a slot for config before any blocking I2C work. A claimed slot
 * counts for the name and address checks of a later attach, so two attaches
 * cannot share a slot. Return the slot index or SEESAW_DEVICE_MAX. */
static size_t claim_slot(const solar_os_seesaw_device_t *config, esp_err_t *err)
{
    size_t slot = SEESAW_DEVICE_MAX;
    *err = ESP_OK;
    portENTER_CRITICAL(&slot_lock);
    for (size_t i = 0; i < SEESAW_DEVICE_MAX; i++) {
        const solar_os_seesaw_device_t *other = &seesaw_devices[i];
        if (!other->claimed) {
            if (slot == SEESAW_DEVICE_MAX) {
                slot = i;
            }
            continue;
        }
        if (strcmp(other->name, config->name) == 0 ||
            (other->address == config->address && strcmp(other->i2c_bus, config->i2c_bus) == 0)) {
            *err = ESP_ERR_INVALID_STATE;
        }
    }
    if (*err == ESP_OK && slot == SEESAW_DEVICE_MAX) {
        *err = ESP_ERR_NO_MEM;
    }
    if (*err == ESP_OK) {
        seesaw_devices[slot] = *config;
        seesaw_devices[slot].claimed = true;
    } else {
        slot = SEESAW_DEVICE_MAX;
    }
    portEXIT_CRITICAL(&slot_lock);
    return slot;
}

static bool role_is(const solar_os_expansion_binding_t *binding, const char *role)
{
    return binding != NULL && role != NULL && strcmp(binding->role, role) == 0;
}

static esp_err_t parse_bindings(const solar_os_expansion_binding_t *bindings,
                                size_t binding_count,
                                solar_os_seesaw_device_t *config)
{
    unsigned seen = 0;

    if (bindings == NULL || config == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    config->keys = true;
    config->long_ms = SEESAW_LONG_PRESS_DEFAULT_MS;
    config->led = true;
    config->led_level = SEESAW_LED_LEVEL_DEFAULT;

    for (size_t i = 0; i < binding_count; i++) {
        const solar_os_expansion_binding_t *binding = &bindings[i];
        unsigned bit;
        if (binding->kind == SOLAR_OS_EXPANSION_BINDING_I2C_BUS) {
            bit = 1U;
            if (strlcpy(config->i2c_bus, binding->target, sizeof(config->i2c_bus)) >= sizeof(config->i2c_bus)) {
                return ESP_ERR_INVALID_ARG;
            }
        } else if (binding->kind == SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS &&
                   binding->value >= (int)SOLAR_OS_SEESAW_ADDRESS_MIN &&
                   binding->value <= (int)SOLAR_OS_SEESAW_ADDRESS_MAX) {
            bit = 2U;
            config->address = (uint8_t)binding->value;
        } else if (binding->kind == SOLAR_OS_EXPANSION_BINDING_PARAMETER && role_is(binding, "invert") &&
                   (binding->value == 0 || binding->value == 1)) {
            bit = 4U;
            config->invert = binding->value != 0;
        } else if (binding->kind == SOLAR_OS_EXPANSION_BINDING_PARAMETER && role_is(binding, "keys") &&
                   (binding->value == 0 || binding->value == 1)) {
            bit = 8U;
            config->keys = binding->value != 0;
        } else if (binding->kind == SOLAR_OS_EXPANSION_BINDING_PARAMETER && role_is(binding, "long_ms") &&
                   binding->value >= 0 && binding->value <= 5000) {
            bit = 16U;
            config->long_ms = (uint32_t)binding->value;
        } else if (binding->kind == SOLAR_OS_EXPANSION_BINDING_PARAMETER && role_is(binding, "led") &&
                   (binding->value == 0 || binding->value == 1)) {
            bit = 32U;
            config->led = binding->value != 0;
        } else if (binding->kind == SOLAR_OS_EXPANSION_BINDING_PARAMETER && role_is(binding, "led_level") &&
                   binding->value >= 1 && binding->value <= 255) {
            bit = 64U;
            config->led_level = (uint8_t)binding->value;
        } else {
            return ESP_ERR_INVALID_ARG;
        }
        if ((seen & bit) != 0U) {
            return ESP_ERR_INVALID_ARG;
        }
        seen |= bit;
    }
    return (seen & 3U) == 3U && solar_os_expansion_find_i2c_bus(config->i2c_bus, NULL, NULL)
        ? ESP_OK
        : ESP_ERR_INVALID_ARG;
}

/* Raw access without the device lock. Callers hold the lock after attach. */
static esp_err_t seesaw_write_raw(const solar_os_seesaw_device_t *device,
                                  uint8_t base,
                                  uint8_t reg,
                                  const uint8_t *payload,
                                  size_t payload_len)
{
    uint8_t frame[SOLAR_OS_SEESAW_COMMAND_MAX];
    const size_t len = solar_os_seesaw_command(frame, sizeof(frame), base, reg, payload, payload_len);
    if (len == 0U) {
        return ESP_ERR_INVALID_SIZE;
    }
    return solar_os_bus_i2c_transmit(device->i2c_bus, device->address, frame, len);
}

static esp_err_t seesaw_read_raw(const solar_os_seesaw_device_t *device,
                                 uint8_t base,
                                 uint8_t reg,
                                 uint8_t *data,
                                 size_t len)
{
    esp_err_t err = seesaw_write_raw(device, base, reg, NULL, 0);
    if (err != ESP_OK) {
        return err;
    }
    /* Sleep instead of spinning, so the wait costs no CPU time. vTaskDelay(1)
     * can return almost at once, when the next tick is near. The helper adds
     * one tick, so the sleep is never shorter than the settle time. */
    vTaskDelay((TickType_t)solar_os_seesaw_settle_ticks(SOLAR_OS_SEESAW_READ_SETTLE_US,
                                                        (uint32_t)portTICK_PERIOD_MS * 1000U));
    return solar_os_bus_i2c_receive(device->i2c_bus, device->address, data, len);
}

static esp_err_t seesaw_read(solar_os_seesaw_device_t *device,
                             uint8_t base,
                             uint8_t reg,
                             uint8_t *data,
                             size_t len)
{
    xSemaphoreTake(device->lock, portMAX_DELAY);
    const esp_err_t err = seesaw_read_raw(device, base, reg, data, len);
    xSemaphoreGive(device->lock);
    return err;
}

static esp_err_t seesaw_read_be32(solar_os_seesaw_device_t *device, uint8_t base, uint8_t reg, uint32_t *value)
{
    uint8_t data[4] = {0};
    const esp_err_t err = seesaw_read(device, base, reg, data, sizeof(data));
    if (err == ESP_OK) {
        *value = solar_os_seesaw_get_be32(data);
    }
    return err;
}

static esp_err_t seesaw_setup(solar_os_seesaw_device_t *device, uint16_t *product)
{
    uint8_t hw_id = 0;
    uint8_t version[4] = {0};
    uint8_t mask[4];
    const uint8_t reset = SOLAR_OS_SEESAW_SWRST_VALUE;
    esp_err_t err;

    /* A software reset puts the position at zero and the pins at default. */
    ESP_RETURN_ON_ERROR(seesaw_write_raw(device, SOLAR_OS_SEESAW_STATUS_BASE, SOLAR_OS_SEESAW_STATUS_SWRST, &reset, 1),
                        TAG, "reset failed");
    err = ESP_ERR_NOT_FOUND;
    for (uint32_t i = 0; i < SEESAW_RESET_RETRIES; i++) {
        vTaskDelay(pdMS_TO_TICKS(SEESAW_RESET_WAIT_MS) > 0 ? pdMS_TO_TICKS(SEESAW_RESET_WAIT_MS) : 1);
        if (seesaw_read_raw(device, SOLAR_OS_SEESAW_STATUS_BASE, SOLAR_OS_SEESAW_STATUS_HW_ID, &hw_id, 1) == ESP_OK &&
            solar_os_seesaw_hw_id_known(hw_id)) {
            err = ESP_OK;
            break;
        }
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "no seesaw chip at 0x%02x (hw id 0x%02x)", device->address, hw_id);
        return err;
    }
    ESP_RETURN_ON_ERROR(seesaw_read_raw(device, SOLAR_OS_SEESAW_STATUS_BASE, SOLAR_OS_SEESAW_STATUS_VERSION,
                                        version, sizeof(version)),
                        TAG, "version read failed");
    *product = solar_os_seesaw_product_id(solar_os_seesaw_get_be32(version));
    if (*product != SOLAR_OS_SEESAW_ROTARY_PRODUCT_ID) {
        ESP_LOGE(TAG, "seesaw product %u is not the rotary encoder %u",
                 (unsigned)*product, (unsigned)SOLAR_OS_SEESAW_ROTARY_PRODUCT_ID);
        return ESP_ERR_NOT_SUPPORTED;
    }

    /* Button pin: input with pull-up, the same as pinMode(INPUT_PULLUP). */
    device->button_mask = 1UL << SOLAR_OS_SEESAW_ROTARY_BUTTON_PIN;
    solar_os_seesaw_put_be32(mask, device->button_mask);
    ESP_RETURN_ON_ERROR(seesaw_write_raw(device, SOLAR_OS_SEESAW_GPIO_BASE, SOLAR_OS_SEESAW_GPIO_DIRCLR_BULK, mask, 4),
                        TAG, "button direction failed");
    ESP_RETURN_ON_ERROR(seesaw_write_raw(device, SOLAR_OS_SEESAW_GPIO_BASE, SOLAR_OS_SEESAW_GPIO_PULLENSET, mask, 4),
                        TAG, "button pull failed");
    ESP_RETURN_ON_ERROR(seesaw_write_raw(device, SOLAR_OS_SEESAW_GPIO_BASE, SOLAR_OS_SEESAW_GPIO_BULK_SET, mask, 4),
                        TAG, "button pull-up failed");

    /* NeoPixel: pin 6, 800 kHz, one GRB pixel, dark. */
    const uint8_t pixel_pin = SOLAR_OS_SEESAW_ROTARY_PIXEL_PIN;
    const uint8_t pixel_speed = 1U;
    const uint8_t pixel_bytes[2] = {0, SOLAR_OS_SEESAW_ROTARY_PIXEL_COUNT * 3U};
    ESP_RETURN_ON_ERROR(seesaw_write_raw(device, SOLAR_OS_SEESAW_NEOPIXEL_BASE, SOLAR_OS_SEESAW_NEOPIXEL_PIN,
                                         &pixel_pin, 1),
                        TAG, "pixel pin failed");
    ESP_RETURN_ON_ERROR(seesaw_write_raw(device, SOLAR_OS_SEESAW_NEOPIXEL_BASE, SOLAR_OS_SEESAW_NEOPIXEL_SPEED,
                                         &pixel_speed, 1),
                        TAG, "pixel speed failed");
    ESP_RETURN_ON_ERROR(seesaw_write_raw(device, SOLAR_OS_SEESAW_NEOPIXEL_BASE, SOLAR_OS_SEESAW_NEOPIXEL_BUF_LENGTH,
                                         pixel_bytes, sizeof(pixel_bytes)),
                        TAG, "pixel length failed");

    /* Clear any delta from before the reset settled. */
    uint8_t scratch[4];
    (void)seesaw_read_raw(device, SOLAR_OS_SEESAW_ENCODER_BASE, SOLAR_OS_SEESAW_ENCODER_DELTA, scratch, sizeof(scratch));
    ESP_RETURN_ON_ERROR(seesaw_read_raw(device, SOLAR_OS_SEESAW_GPIO_BASE, SOLAR_OS_SEESAW_GPIO_BULK,
                                        scratch, sizeof(scratch)),
                        TAG, "button read failed");
    solar_os_seesaw_button_init(&device->button,
                                solar_os_seesaw_button_pressed(solar_os_seesaw_get_be32(scratch),
                                                               SOLAR_OS_SEESAW_ROTARY_BUTTON_PIN),
                                now_ms());
    return ESP_OK;
}

/* Send a GRB frame to the knob LED: buffer writes, then SHOW. */
static esp_err_t pixel_write_locked(solar_os_seesaw_device_t *device, const uint8_t *grb, size_t len)
{
    uint8_t payload[SOLAR_OS_SEESAW_PIXEL_CHUNK + 2U];
    for (size_t offset = 0; offset < len; offset += SOLAR_OS_SEESAW_PIXEL_CHUNK) {
        const size_t chunk = len - offset < SOLAR_OS_SEESAW_PIXEL_CHUNK ? len - offset : SOLAR_OS_SEESAW_PIXEL_CHUNK;
        const size_t payload_len = solar_os_seesaw_pixel_payload(payload, sizeof(payload), (uint16_t)offset,
                                                                 &grb[offset], chunk);
        if (payload_len == 0U) {
            return ESP_ERR_INVALID_SIZE;
        }
        ESP_RETURN_ON_ERROR(seesaw_write_raw(device, SOLAR_OS_SEESAW_NEOPIXEL_BASE, SOLAR_OS_SEESAW_NEOPIXEL_BUF,
                                             payload, payload_len),
                            TAG, "pixel write failed");
    }
    return seesaw_write_raw(device, SOLAR_OS_SEESAW_NEOPIXEL_BASE, SOLAR_OS_SEESAW_NEOPIXEL_SHOW, NULL, 0);
}

/* Show one RGB color (0xRRGGBB) scaled by led_level. Only writes on change. */
static esp_err_t led_set(solar_os_seesaw_device_t *device, uint32_t rgb)
{
    uint8_t grb[SOLAR_OS_SEESAW_ROTARY_PIXEL_COUNT * 3U];
    if (rgb == device->led_color) {
        return ESP_OK;
    }
    solar_os_seesaw_grb(rgb, device->led_level, grb);
    xSemaphoreTake(device->lock, portMAX_DELAY);
    const esp_err_t err = pixel_write_locked(device, grb, sizeof(grb));
    xSemaphoreGive(device->lock);
    if (err == ESP_OK) {
        device->led_color = rgb;
    }
    return err;
}

static void led_flash(solar_os_seesaw_device_t *device, uint32_t rgb, uint32_t duration_ms)
{
    if (!device->led) {
        return;
    }
    if (led_set(device, rgb) == ESP_OK) {
        device->led_off_ms = now_ms() + duration_ms;
    }
}

static void led_expire(solar_os_seesaw_device_t *device)
{
    if (device->led && device->led_color != 0U && (int32_t)(now_ms() - device->led_off_ms) >= 0) {
        (void)led_set(device, 0);
    }
}

static void send_key(solar_os_seesaw_device_t *device, uint8_t key, uint32_t *counter)
{
    if (!device->keys) {
        return;
    }
    if (solar_os_input_write_char(device->input_source, (char)key) == ESP_OK) {
        (*counter)++;
    } else {
        device->dropped++;
    }
}

/* One poll. *active is true when the knob turned or the button is busy. */
static esp_err_t poll_once(solar_os_seesaw_device_t *device, bool *active)
{
    uint32_t raw = 0;
    esp_err_t err = seesaw_read_be32(device, SOLAR_OS_SEESAW_ENCODER_BASE, SOLAR_OS_SEESAW_ENCODER_DELTA, &raw);
    if (err != ESP_OK) {
        return err;
    }
    int32_t steps = solar_os_seesaw_clockwise_steps((int32_t)raw, device->invert, SEESAW_STEP_LIMIT);
    *active = steps != 0;
    if (steps != 0) {
        led_flash(device, 0x0040ffUL, SEESAW_LED_FLASH_MS);
    }
    for (; steps > 0; steps--) {
        send_key(device, SEESAW_KEY_CLOCKWISE, &device->clockwise);
    }
    for (; steps < 0; steps++) {
        send_key(device, SEESAW_KEY_COUNTER_CLOCKWISE, &device->counter_clockwise);
    }

    err = seesaw_read_be32(device, SOLAR_OS_SEESAW_GPIO_BASE, SOLAR_OS_SEESAW_GPIO_BULK, &raw);
    if (err != ESP_OK) {
        return err;
    }
    const bool pressed = solar_os_seesaw_button_pressed(raw, SOLAR_OS_SEESAW_ROTARY_BUTTON_PIN);
    *active = *active || pressed || pressed != device->button.stable;
    switch (solar_os_seesaw_button_update(&device->button, pressed, now_ms(),
                                          SEESAW_BUTTON_DEBOUNCE_MS, device->long_ms)) {
    case SOLAR_OS_SEESAW_BUTTON_CLICK:
        send_key(device, SOLAR_OS_KEY_ENTER, &device->clicks);
        led_flash(device, 0x00ff20UL, SEESAW_LED_FLASH_MS * 2U);
        break;
    case SOLAR_OS_SEESAW_BUTTON_LONG:
        send_key(device, SOLAR_OS_KEY_ESCAPE, &device->long_presses);
        led_flash(device, 0xff1000UL, SEESAW_LED_LONG_FLASH_MS);
        break;
    default:
        break;
    }
    led_expire(device);
    return ESP_OK;
}

static void seesaw_worker(void *arg)
{
    solar_os_seesaw_device_t *device = arg;
    bool error_reported = false;
    uint32_t last_active = now_ms();

    while (!device->stop_requested) {
        bool active = false;
        const esp_err_t err = poll_once(device, &active);
        const uint32_t now = now_ms();
        if (active) {
            last_active = now;
        }
        uint32_t wait_ms = now - last_active < SEESAW_IDLE_AFTER_MS ? SEESAW_POLL_MS : SEESAW_IDLE_POLL_MS;
        if (device->led_color != 0U && wait_ms > SEESAW_LED_FLASH_MS) {
            wait_ms = SEESAW_POLL_MS;   /* end LED flashes on time */
        }
        if (err == ESP_OK) {
            error_reported = false;
        } else {
            device->bus_errors++;
            wait_ms = SEESAW_ERROR_BACKOFF_MS;
            if (!error_reported) {
                ESP_LOGW(TAG, "%s read failed on %s: %s", device->name, device->i2c_bus, esp_err_to_name(err));
                error_reported = true;
            }
        }
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait_ms));
    }
    device->worker_done = true;
    solar_os_task_delete_internal(NULL);
}

/* Ask the worker to exit and wait for it. There is no task notification: the
 * worker can exit and delete itself at any time after it sees the flag, so its
 * handle may be stale. The worker wakes on its poll timer and sees the flag
 * itself. A retry after a timeout only waits again. */
static bool worker_stop(solar_os_seesaw_device_t *device)
{
    device->stop_requested = true;
    return solar_os_task_wait_done(device->worker_task, &device->worker_done, SOLAR_OS_TASK_STOP_WAIT_MS);
}

/* Encoder service callbacks: a fresh POSITION read, clockwise positive. */
static esp_err_t encoder_read(void *ctx, int32_t *count)
{
    solar_os_seesaw_device_t *device = ctx;
    uint32_t raw = 0;
    if (device == NULL || count == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    const esp_err_t err = seesaw_read_be32(device, SOLAR_OS_SEESAW_ENCODER_BASE, SOLAR_OS_SEESAW_ENCODER_POSITION, &raw);
    if (err == ESP_OK) {
        *count = solar_os_seesaw_clockwise_steps((int32_t)raw, device->invert, INT32_MAX);
    }
    return err;
}

static esp_err_t encoder_reset(void *ctx)
{
    solar_os_seesaw_device_t *device = ctx;
    const uint8_t zero[4] = {0};
    if (device == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(device->lock, portMAX_DELAY);
    const esp_err_t err = seesaw_write_raw(device, SOLAR_OS_SEESAW_ENCODER_BASE, SOLAR_OS_SEESAW_ENCODER_POSITION,
                                           zero, sizeof(zero));
    xSemaphoreGive(device->lock);
    return err;
}

static const solar_os_encoder_ops_t encoder_ops = {
    .read = encoder_read,
    .reset = encoder_reset,
};

static void clear_device(solar_os_seesaw_device_t *device)
{
    if (device == NULL) {
        return;
    }
    if (device->input_source != SOLAR_OS_INPUT_SOURCE_INVALID) {
        solar_os_input_source_close(device->input_source);
    }
    if (device->lock != NULL) {
        vSemaphoreDelete(device->lock);
    }
    portENTER_CRITICAL(&slot_lock);
    memset(device, 0, sizeof(*device));
    portEXIT_CRITICAL(&slot_lock);
}

esp_err_t solar_os_seesaw_encoder_attach(const char *name,
                                         const solar_os_expansion_binding_t *bindings,
                                         size_t binding_count)
{
    solar_os_seesaw_device_t config;
    uint16_t product = 0;

    if (name == NULL || name[0] == '\0' || strnlen(name, SOLAR_OS_ENCODER_NAME_MAX) >= SOLAR_OS_ENCODER_NAME_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(&config, 0, sizeof(config));
    ESP_RETURN_ON_ERROR(parse_bindings(bindings, binding_count, &config), TAG, "invalid bindings");
    config.input_source = SOLAR_OS_INPUT_SOURCE_INVALID;
    strlcpy(config.name, name, sizeof(config.name));
    esp_err_t err = ESP_OK;
    const size_t slot = claim_slot(&config, &err);
    if (slot >= SEESAW_DEVICE_MAX) {
        return err;
    }
    solar_os_seesaw_device_t *device = &seesaw_devices[slot];
    err = solar_os_bus_i2c_probe(device->i2c_bus, device->address);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "%s: seesaw not found at 0x%02x", name, device->address);
        clear_device(device);
        return err;
    }
    device->lock = xSemaphoreCreateMutexStatic(&seesaw_lock_storage[slot]);
    if (device->lock == NULL) {
        clear_device(device);
        return ESP_ERR_NO_MEM;
    }

    xSemaphoreTake(device->lock, portMAX_DELAY);
    err = seesaw_setup(device, &product);
    xSemaphoreGive(device->lock);
    if (err != ESP_OK) {
        clear_device(device);
        return err;
    }

    if (device->keys) {
        err = solar_os_input_key_source_open(device->name, SOLAR_OS_INPUT_SOURCE_BUTTONS, &device->input_source);
        if (err != ESP_OK) {
            clear_device(device);
            return err;
        }
    }

    /* Start the worker before the encoder service can see the device. A
     * client can claim an encoder as soon as it is registered, and a claimed
     * encoder cannot be unregistered. Registration is the last step that can
     * fail, so no failure path has to unregister. */
    device->active = true;
    if (solar_os_task_create_pinned_internal(seesaw_worker,
                                             device->name,
                                             SEESAW_TASK_STACK,
                                             device,
                                             SEESAW_TASK_PRIORITY,
                                             &device->worker_task,
                                             tskNO_AFFINITY,
                                             SOLAR_OS_TASK_ROLE_BACKGROUND) != pdPASS) {
        clear_device(device);
        return ESP_ERR_NO_MEM;
    }

    const solar_os_encoder_registration_t registration = {
        .name = device->name,
        .driver = "seesaw-encoder",
        .mode = SOLAR_OS_ENCODER_MODE_X1,
        .ops = &encoder_ops,
        .ctx = device,
    };
    err = solar_os_encoder_register(&registration);
    if (err != ESP_OK) {
        /* A failed registration keeps no reference to the device. If the
         * worker does not stop, the slot stays active, and a later detach
         * retries the cleanup. */
        if (worker_stop(device)) {
            clear_device(device);
        }
        return err;
    }
    device->encoder_registered = true;

    ESP_LOGI(TAG, "%s attached on %s address 0x%02x (product %u%s%s%s)", name, device->i2c_bus, device->address,
             (unsigned)product, device->keys ? ", keys" : "", device->invert ? ", inverted" : "",
             device->led ? ", LED" : "");
    return ESP_OK;
}

esp_err_t solar_os_seesaw_encoder_detach(const char *name)
{
    solar_os_seesaw_device_t *device = find_device(name);
    if (device == NULL) {
        return ESP_ERR_NOT_FOUND;
    }
    /* Unregister first: an open encoder claim keeps the device attached. */
    if (device->encoder_registered) {
        ESP_RETURN_ON_ERROR(solar_os_encoder_unregister(device->name), TAG, "encoder still in use");
        device->encoder_registered = false;
    }
    if (!worker_stop(device)) {
        return ESP_ERR_TIMEOUT;
    }
    /* Leave the LED dark. The worker has stopped, so only this task uses it. */
    static const uint8_t dark[SOLAR_OS_SEESAW_ROTARY_PIXEL_COUNT * 3U] = {0};
    xSemaphoreTake(device->lock, portMAX_DELAY);
    (void)pixel_write_locked(device, dark, sizeof(dark));
    xSemaphoreGive(device->lock);
    ESP_LOGI(TAG, "%s detached: %lu cw, %lu ccw, %lu clicks, %lu long, %lu dropped, %lu bus errors", name,
             (unsigned long)device->clockwise, (unsigned long)device->counter_clockwise,
             (unsigned long)device->clicks, (unsigned long)device->long_presses,
             (unsigned long)device->dropped, (unsigned long)device->bus_errors);
    clear_device(device);
    return ESP_OK;
}
