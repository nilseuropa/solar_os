#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mcp23017_matrix.h"
#include "solar_os_est900_keyboard_profile.h"
#include "solar_os_expansion.h"
#include "solar_os_input.h"
#include "solar_os_input_keymap.h"
#include "solar_os_memory.h"
#include "solar_os_task.h"

#define DEVICE_COUNT 4U
#define POLL_MS 10U
#define RETRY_MS 250U

typedef struct {
    char name[SOLAR_OS_INPUT_SOURCE_NAME_MAX];
    mcp23017_matrix_t matrix;
    bool diodes;
    bool est900_layout;
    uint8_t debounce_ms;
    bool recovering;
    bool stopping;
    bool detaching;
    volatile bool worker_done;
    TaskHandle_t task;
    solar_os_input_source_t source;
    solar_os_input_keymap_handle_t keymap;
    uint64_t raw;
    uint64_t stable;
    uint64_t held;
    uint64_t blocked;
    uint32_t changed_at_ms[MCP23017_MATRIX_MAX_KEYS];
} keyboard_t;

static const char *TAG = "mcp23017-keyboard";
static keyboard_t keyboards[DEVICE_COUNT];
static StaticSemaphore_t mutex_storage;
static SemaphoreHandle_t mutex;
static portMUX_TYPE init_lock = portMUX_INITIALIZER_UNLOCKED;

static bool take_mutex(void)
{
    portENTER_CRITICAL(&init_lock);
    if (mutex == NULL) mutex = xSemaphoreCreateMutexStatic(&mutex_storage);
    portEXIT_CRITICAL(&init_lock);
    return mutex != NULL && xSemaphoreTake(mutex, portMAX_DELAY) == pdTRUE;
}

static keyboard_t *find_keyboard(const char *name)
{
    for (size_t i = 0; i < DEVICE_COUNT; ++i) {
        if (strcmp(keyboards[i].name, name) == 0) return &keyboards[i];
    }
    return NULL;
}

static esp_err_t keymap_lock(void *context)
{
    if (!take_mutex()) return ESP_ERR_NO_MEM;
    const keyboard_t *keyboard = context;
    if (!keyboard->stopping) return ESP_OK;
    xSemaphoreGive(mutex);
    return ESP_ERR_INVALID_STATE;
}

static void keymap_unlock(void *context)
{
    (void)context;
    xSemaphoreGive(mutex);
}

static esp_err_t keymap_prepare(void *context)
{
    keyboard_t *keyboard = context;
    keyboard->blocked = keyboard->raw | keyboard->stable;
    keyboard->held = 0;
    return ESP_OK;
}

static bool valid_bank(const uint8_t *pins, uint8_t count)
{
    if (count == 0) return false;
    unsigned seen = 0;
    for (uint8_t i = 0; i < count; ++i) {
        if (pins[i] >= MCP23017_MATRIX_BANK_PINS || (seen & (1U << pins[i])) != 0) return false;
        seen |= 1U << pins[i];
    }
    return true;
}

static esp_err_t parse_bindings(keyboard_t *keyboard, const solar_os_expansion_binding_t *bindings,
                                size_t count)
{
    mcp23017_matrix_t *matrix = &keyboard->matrix;
    memset(matrix->row_pin, 0xFF, sizeof(matrix->row_pin));
    memset(matrix->col_pin, 0xFF, sizeof(matrix->col_pin));
    keyboard->debounce_ms = 10;
    bool drive_seen = false, diodes_seen = false, debounce_seen = false, layout_seen = false;
    for (size_t i = 0; i < count; ++i) {
        const solar_os_expansion_binding_t *binding = &bindings[i];
        const char *role = binding->role;
        const int value = binding->value;
        if (binding->kind == SOLAR_OS_EXPANSION_BINDING_I2C_BUS && !matrix->bus[0] && binding->target[0]) {
            strlcpy(matrix->bus, binding->target, sizeof(matrix->bus));
        } else if (binding->kind == SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS &&
                   !matrix->address && value >= 0x20 && value <= 0x27) {
            matrix->address = value;
        } else if (binding->kind != SOLAR_OS_EXPANSION_BINDING_PARAMETER) {
            return ESP_ERR_INVALID_ARG;
        } else if (strcmp(role, "drive") == 0 && !drive_seen && (value == 0 || value == 1)) {
            matrix->columns_drive = value == 1;
            drive_seen = true;
        } else if (strcmp(role, "diodes") == 0 && !diodes_seen && (value == 0 || value == 1)) {
            keyboard->diodes = value == 1;
            diodes_seen = true;
        } else if (strcmp(role, "debounce-ms") == 0 && !debounce_seen && value >= 1 && value <= 100) {
            keyboard->debounce_ms = value;
            debounce_seen = true;
        } else if (strcmp(role, "layout") == 0 && !layout_seen && (value == 0 || value == 1)) {
            keyboard->est900_layout = value == 1;
            layout_seen = true;
        } else {
            if (value < 0 || value >= (int)MCP23017_MATRIX_BANK_PINS || strlen(role) != 4 ||
                role[3] < '0' || role[3] > '6') return ESP_ERR_INVALID_ARG;
            const uint8_t index = role[3] - '0';
            if (strncmp(role, "row", 3) == 0 && matrix->row_pin[index] == UINT8_MAX) {
                matrix->row_pin[index] = value;
                if (matrix->rows <= index) matrix->rows = index + 1U;
            } else if (strncmp(role, "col", 3) == 0 && matrix->col_pin[index] == UINT8_MAX) {
                matrix->col_pin[index] = value;
                if (matrix->cols <= index) matrix->cols = index + 1U;
            } else return ESP_ERR_INVALID_ARG;
        }
    }
    return matrix->address && solar_os_expansion_find_i2c_bus(matrix->bus, NULL, NULL) &&
        valid_bank(matrix->row_pin, matrix->rows) && valid_bank(matrix->col_pin, matrix->cols)
        ? ESP_OK : ESP_ERR_INVALID_ARG;
}

static void debounce(keyboard_t *keyboard, uint64_t raw, uint32_t now_ms)
{
    const uint64_t changed = raw ^ keyboard->raw;
    const unsigned keys = keyboard->matrix.rows * keyboard->matrix.cols;
    keyboard->raw = raw;
    for (unsigned key = 0; key < keys; ++key) {
        const uint64_t bit = UINT64_C(1) << key;
        if (changed & bit) keyboard->changed_at_ms[key] = now_ms;
        if (((raw ^ keyboard->stable) & bit) &&
            now_ms - keyboard->changed_at_ms[key] >= keyboard->debounce_ms) {
            keyboard->stable ^= bit;
        }
    }
}

static uint64_t ghost_keys(const mcp23017_matrix_t *matrix, uint64_t pressed)
{
    const unsigned cols = matrix->cols;
    const uint64_t cols_mask = (UINT64_C(1) << cols) - 1U;
    uint64_t ghost = 0;
    for (unsigned row = 0; row < matrix->rows; ++row) {
        for (unsigned other = row + 1; other < matrix->rows; ++other) {
            const uint64_t common = (pressed >> (row * cols)) & (pressed >> (other * cols)) & cols_mask;
            if (common & (common - 1U)) ghost |= (common << (row * cols)) | (common << (other * cols));
        }
    }
    return ghost;
}

static esp_err_t publish_keys(keyboard_t *keyboard)
{
    keyboard->blocked &= keyboard->raw | keyboard->stable;
    const uint64_t ghost = keyboard->diodes ? 0 : ghost_keys(&keyboard->matrix, keyboard->stable);
    const uint64_t next = keyboard->stable & ~keyboard->blocked & (~ghost | keyboard->held);
    const unsigned keys = keyboard->matrix.rows * keyboard->matrix.cols;

    /* Release first, then apply layer selectors and modifiers before text. */
    for (unsigned pass = 0; pass < 4; ++pass) {
        for (unsigned key = 0; key < keys; ++key) {
            const uint64_t bit = UINT64_C(1) << key;
            if (((next ^ keyboard->held) & bit) == 0) continue;
            const bool pressed = (next & bit) != 0;
            if (pressed != (pass != 0) ||
                (pressed && solar_os_input_keymap_press_priority(keyboard->keymap, key + 1U) != pass - 1U)) {
                continue;
            }
            esp_err_t err = solar_os_input_keymap_process(keyboard->keymap, key + 1U, pressed, NULL);
            if (err != ESP_OK) return err;
            keyboard->held ^= bit;
        }
    }
    return ESP_OK;
}

static esp_err_t poll_keyboard(keyboard_t *keyboard)
{
    if (keyboard->recovering) {
        esp_err_t err = mcp23017_matrix_configure(&keyboard->matrix);
        if (err != ESP_OK) return err;
    }
    uint64_t raw;
    esp_err_t err = mcp23017_matrix_scan(&keyboard->matrix, &raw);
    if (err != ESP_OK) return err;
    debounce(keyboard, raw, esp_timer_get_time() / 1000);
    (void)solar_os_input_keyboard_source_set_ready(keyboard->source, true);
    return publish_keys(keyboard);
}

static void worker(void *context)
{
    keyboard_t *keyboard = context;
    while (take_mutex()) {
        if (keyboard->stopping) {
            solar_os_input_keymap_release_all(keyboard->keymap);
            (void)solar_os_input_keyboard_source_set_ready(keyboard->source, false);
            if (!keyboard->recovering) (void)mcp23017_matrix_idle(&keyboard->matrix);
            keyboard->worker_done = true;
            xSemaphoreGive(mutex);
            break;
        }
        const esp_err_t err = poll_keyboard(keyboard);
        if (err != ESP_OK) {
            if (!keyboard->recovering) ESP_LOGW(TAG, "%s scan failed: %s", keyboard->name, esp_err_to_name(err));
            solar_os_input_keymap_release_all(keyboard->keymap);
            (void)solar_os_input_keyboard_source_set_ready(keyboard->source, false);
            keyboard->raw = keyboard->stable = keyboard->held = keyboard->blocked = 0;
        }
        keyboard->recovering = err != ESP_OK;
        xSemaphoreGive(mutex);
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(err == ESP_OK ? POLL_MS : RETRY_MS));
    }
    solar_os_task_delete_internal(NULL);
}

static esp_err_t start_keyboard(keyboard_t *keyboard)
{
    solar_os_input_keymap_t *map = solar_os_memory_alloc(sizeof(*map),
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "mcp23017-map");
    if (map == NULL) return ESP_ERR_NO_MEM;
    esp_err_t err;
    if (keyboard->est900_layout) {
        err = solar_os_est900_keyboard_map(map);
        if (err == ESP_OK && (map->rows != keyboard->matrix.rows || map->cols != keyboard->matrix.cols)) {
            err = ESP_ERR_INVALID_ARG;
        }
    } else {
        err = solar_os_input_keymap_init_matrix(map, keyboard->matrix.rows,
            keyboard->matrix.cols, 1, keyboard->matrix.cols);
        if (err == ESP_OK) {
            for (unsigned key = 1; key <= map->slot_count; ++key) map->keys[0][key].flags = SOLAR_OS_INPUT_KEYMAP_RAW;
        }
    }
    if (err == ESP_OK) err = solar_os_input_keyboard_source_open(keyboard->name, true, &keyboard->source);
    if (err == ESP_OK) {
        const solar_os_input_keymap_ops_t ops = {
            .lock = keymap_lock, .unlock = keymap_unlock, .prepare = keymap_prepare, .context = keyboard,
        };
        err = solar_os_input_keymap_register(keyboard->source, map, &ops, &keyboard->keymap);
    }
    free(map);
    if (err == ESP_OK && solar_os_task_create_pinned_internal(worker, keyboard->name, 3072U,
        keyboard, tskIDLE_PRIORITY + 1, &keyboard->task, tskNO_AFFINITY,
        SOLAR_OS_TASK_ROLE_BACKGROUND) != pdPASS) err = ESP_ERR_NO_MEM;
    if (err == ESP_OK) {
        (void)solar_os_input_keymap_activate(keyboard->keymap);
    } else {
        if (keyboard->keymap) (void)solar_os_input_keymap_unregister(keyboard->keymap);
        if (keyboard->source) solar_os_input_source_close(keyboard->source);
    }
    return err;
}

static esp_err_t attach(const char *name, const solar_os_expansion_binding_t *bindings, size_t count)
{
    if (name == NULL || !name[0] || strlen(name) >= SOLAR_OS_INPUT_SOURCE_NAME_MAX ||
        bindings == NULL || count > SOLAR_OS_EXPANSION_DEVICE_BINDING_MAX) return ESP_ERR_INVALID_ARG;
    if (!take_mutex()) return ESP_ERR_NO_MEM;
    if (find_keyboard(name) != NULL) {
        xSemaphoreGive(mutex);
        return ESP_ERR_INVALID_STATE;
    }
    keyboard_t *keyboard = find_keyboard("");
    esp_err_t err = ESP_ERR_NO_MEM;
    if (keyboard != NULL) {
        strlcpy(keyboard->name, name, sizeof(keyboard->name));
        err = parse_bindings(keyboard, bindings, count);
        if (err == ESP_OK) err = mcp23017_matrix_configure(&keyboard->matrix);
        if (err == ESP_OK) err = start_keyboard(keyboard);
        if (err != ESP_OK) memset(keyboard, 0, sizeof(*keyboard));
    }
    xSemaphoreGive(mutex);
    return err;
}

static esp_err_t detach(const char *name)
{
    if (name == NULL || !name[0]) return ESP_ERR_INVALID_ARG;
    if (!take_mutex()) return ESP_ERR_NO_MEM;
    keyboard_t *keyboard = find_keyboard(name);
    if (keyboard == NULL || keyboard->detaching) {
        xSemaphoreGive(mutex);
        return keyboard == NULL ? ESP_ERR_NOT_FOUND : ESP_ERR_INVALID_STATE;
    }
    keyboard->detaching = true;
    keyboard->stopping = true;
    if (!keyboard->worker_done) (void)xTaskNotifyGive(keyboard->task);
    xSemaphoreGive(mutex);

    esp_err_t err = solar_os_task_wait_done(keyboard->task, &keyboard->worker_done, SOLAR_OS_TASK_STOP_WAIT_MS)
        ? solar_os_input_keymap_unregister(keyboard->keymap) : ESP_ERR_TIMEOUT;
    if (!take_mutex()) return ESP_ERR_NO_MEM;
    if (err == ESP_OK || err == ESP_ERR_NOT_FOUND) {
        solar_os_input_source_close(keyboard->source);
        memset(keyboard, 0, sizeof(*keyboard));
        err = ESP_OK;
    } else {
        keyboard->detaching = false;
    }
    xSemaphoreGive(mutex);
    return err;
}

#define BANK_PIN(key_, hint_, required_) \
    {.key = key_, .role = key_, .value_hint = hint_, .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER, \
     .has_value_range = true, .min_value = 0, .max_value = MCP23017_MATRIX_BANK_PINS - 1, .required = required_}

static const solar_os_expansion_binding_spec_t bindings[] = {
    {.key = "i2c", .value_hint = "bus", .kind = SOLAR_OS_EXPANSION_BINDING_I2C_BUS, .required = true},
    {.key = "addr", .value_hint = "0x20..0x27", .kind = SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS,
     .has_value_range = true, .min_value = 0x20, .max_value = 0x27, .required = true},
    BANK_PIN("row0", "GPA 0..6", true), BANK_PIN("row1", "GPA 0..6", false), BANK_PIN("row2", "GPA 0..6", false),
    BANK_PIN("row3", "GPA 0..6", false), BANK_PIN("row4", "GPA 0..6", false), BANK_PIN("row5", "GPA 0..6", false),
    BANK_PIN("row6", "GPA 0..6", false),
    BANK_PIN("col0", "GPB 0..6", true), BANK_PIN("col1", "GPB 0..6", false), BANK_PIN("col2", "GPB 0..6", false),
    BANK_PIN("col3", "GPB 0..6", false), BANK_PIN("col4", "GPB 0..6", false), BANK_PIN("col5", "GPB 0..6", false),
    BANK_PIN("col6", "GPB 0..6", false),
    {.key = "drive", .role = "drive", .value_hint = "0=rows,1=columns", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER,
     .has_value_range = true, .min_value = 0, .max_value = 1},
    {.key = "diodes", .role = "diodes", .value_hint = "0=absent,1=present", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER,
     .has_value_range = true, .min_value = 0, .max_value = 1},
    {.key = "debounce-ms", .role = "debounce-ms", .value_hint = "1..100", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER,
     .has_value_range = true, .min_value = 1, .max_value = 100},
    {.key = "layout", .role = "layout", .value_hint = "0=raw,1=EST900", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER,
     .has_value_range = true, .min_value = 0, .max_value = 1},
};

const solar_os_expansion_driver_t solar_os_mcp23017_keyboard_expansion_driver = {
    .name = "mcp23017-keyboard",
    .category = SOLAR_OS_EXPANSION_CATEGORY_INPUT,
    .summary = "Polled MCP23017 keyboard matrix",
    .required_capabilities = SOLAR_OS_BOARD_CAP_EXPANSION_I2C,
    .binding_specs = bindings,
    .binding_spec_count = sizeof(bindings) / sizeof(bindings[0]),
    .attach = attach,
    .detach = detach,
};
