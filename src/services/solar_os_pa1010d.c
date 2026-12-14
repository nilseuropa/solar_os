#include "solar_os_pa1010d.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nmea.h"
#include "solar_os_buses.h"
#include "solar_os_gnss.h"
#include "solar_os_pa1010d_codec.h"
#include "solar_os_task.h"

/*
 * CDTop PA1010D GNSS module on I2C, as on the Adafruit Mini GPS PA1010D
 * (STEMMA QT). The module streams NMEA text over I2C and pads empty reads
 * with 0x0a, so the reader removes that filler before the shared NMEA parser
 * sees the bytes.
 *
 * Attach asks for RMC and GGA only, which cuts the I2C traffic, and waits for
 * one valid sentence. A reader task then drains the module and keeps the
 * latest fix with its arrival time, the same as the UART nmea driver. Fix
 * requests are answered from that snapshot. "gnss disable" stops the NMEA
 * output with PMTK314 and keeps the receiver tracking, so "gnss enable" gets
 * a fix back quickly. Detach restores the default sentence set.
 */

#define PA1010D_DEVICE_MAX 2U
#define PA1010D_DETECT_TIMEOUT_MS 3000U
#define PA1010D_READER_STACK 4096U
#define PA1010D_READER_PRIORITY (tskIDLE_PRIORITY + 2)
#define PA1010D_IDLE_WAIT_MS 100U
#define PA1010D_ERROR_WAIT_MS 500U
#define PA1010D_FRESH_US 2500000LL
#define PA1010D_OUTPUT_DEFAULT "PMTK314,-1"

typedef struct {
    bool claimed; /* slot reserved by an attach; protected by slot_lock */
    bool active;
    bool gnss_registered;
    char name[SOLAR_OS_EXPANSION_DEVICE_NAME_MAX];
    char i2c_bus[SOLAR_OS_EXPANSION_TARGET_MAX];
    uint8_t address;
    bool enabled;
    SemaphoreHandle_t mutex;
    StaticSemaphore_t mutex_storage;
    TaskHandle_t reader_task;
    volatile bool reader_stop;
    volatile bool reader_done;
    portMUX_TYPE snapshot_lock;
    nmea_fix_state_t snapshot;
    int64_t rmc_us;
    int64_t gga_us;
    uint32_t bytes;
    uint32_t bus_errors;
} pa1010d_device_t;

static const char *TAG = "pa1010d";
static pa1010d_device_t devices[PA1010D_DEVICE_MAX];
/* Guards the claimed flags, so two attaches cannot take the same slot. */
static portMUX_TYPE slot_lock = portMUX_INITIALIZER_UNLOCKED;

static void release_slot(pa1010d_device_t *device)
{
    portENTER_CRITICAL(&slot_lock);
    memset(device, 0, sizeof(*device));
    portEXIT_CRITICAL(&slot_lock);
}

static esp_err_t send_command(const pa1010d_device_t *device, const char *body)
{
    char sentence[SOLAR_OS_PA1010D_COMMAND_MAX];
    const size_t len = solar_os_pa1010d_sentence(sentence, sizeof(sentence), body);
    if (len == 0U) {
        return ESP_ERR_INVALID_SIZE;
    }
    return solar_os_bus_i2c_transmit(device->i2c_bus, device->address, (const uint8_t *)sentence, len);
}

/* One I2C read with the filler removed. *len is the NMEA byte count. */
static esp_err_t read_chunk(const pa1010d_device_t *device, uint8_t *data, size_t *len, uint8_t *last_byte)
{
    *len = 0U;
    ESP_RETURN_ON_ERROR(solar_os_bus_i2c_receive(device->i2c_bus, device->address, data,
                                                 SOLAR_OS_PA1010D_READ_MAX),
                        TAG, "read failed");
    *len = solar_os_pa1010d_strip_filler(data, SOLAR_OS_PA1010D_READ_MAX, last_byte);
    return ESP_OK;
}

/* Wait for one checksum-valid RMC or GGA sentence. */
static esp_err_t await_sentence(const pa1010d_device_t *device, uint32_t timeout_ms)
{
    nmea_parser_t parser;
    nmea_fix_state_t state;
    uint8_t last_byte = 0U;
    nmea_parser_reset(&parser);
    nmea_fix_state_reset(&state);
    const int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000LL;
    while (esp_timer_get_time() < deadline) {
        uint8_t data[SOLAR_OS_PA1010D_READ_MAX];
        size_t len = 0U;
        ESP_RETURN_ON_ERROR(read_chunk(device, data, &len, &last_byte), TAG, "detect read failed");
        for (size_t i = 0; i < len; i++) {
            if (nmea_parser_feed(&parser, data[i], &state)) {
                return ESP_OK;
            }
        }
        if (len < SOLAR_OS_PA1010D_READ_MAX) {
            vTaskDelay(pdMS_TO_TICKS(20) > 0 ? pdMS_TO_TICKS(20) : 1);
        }
    }
    return ESP_ERR_TIMEOUT;
}

static void reader_main(void *arg)
{
    pa1010d_device_t *device = arg;
    nmea_parser_t parser;
    nmea_fix_state_t state;
    uint8_t last_byte = 0U;
    bool error_reported = false;
    nmea_parser_reset(&parser);
    nmea_fix_state_reset(&state);

    while (!device->reader_stop) {
        uint8_t data[SOLAR_OS_PA1010D_READ_MAX];
        size_t len = 0U;
        uint32_t wait_ms = 0U;
        const esp_err_t err = read_chunk(device, data, &len, &last_byte);
        if (err != ESP_OK) {
            device->bus_errors++;
            if (!error_reported) {
                ESP_LOGW(TAG, "%s read failed on %s: %s", device->name, device->i2c_bus, esp_err_to_name(err));
                error_reported = true;
            }
            wait_ms = PA1010D_ERROR_WAIT_MS;
        } else {
            error_reported = false;
            for (size_t i = 0; i < len; i++) {
                const uint32_t rmc_before = state.rmc_count;
                const uint32_t gga_before = state.gga_count;
                if (!nmea_parser_feed(&parser, data[i], &state)) {
                    continue;
                }
                const int64_t now = esp_timer_get_time();
                portENTER_CRITICAL(&device->snapshot_lock);
                device->snapshot = state;
                if (state.rmc_count != rmc_before) {
                    device->rmc_us = now;
                }
                if (state.gga_count != gga_before) {
                    device->gga_us = now;
                }
                portEXIT_CRITICAL(&device->snapshot_lock);
            }
            portENTER_CRITICAL(&device->snapshot_lock);
            device->bytes += (uint32_t)len;
            portEXIT_CRITICAL(&device->snapshot_lock);
            /* A full read means more is waiting: read again at once. */
            if (len < SOLAR_OS_PA1010D_READ_MAX) {
                wait_ms = PA1010D_IDLE_WAIT_MS;
            }
        }
        if (wait_ms != 0U) {
            (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait_ms));
        } else {
            taskYIELD();
        }
    }
    device->reader_done = true;
    solar_os_task_delete_internal(NULL);
}

static esp_err_t reader_start(pa1010d_device_t *device)
{
    nmea_fix_state_reset(&device->snapshot);
    device->rmc_us = 0;
    device->gga_us = 0;
    device->bytes = 0U;
    device->reader_stop = false;
    device->reader_done = false;
    if (solar_os_task_create_pinned_internal(reader_main,
                                             "pa1010d",
                                             PA1010D_READER_STACK,
                                             device,
                                             PA1010D_READER_PRIORITY,
                                             &device->reader_task,
                                             tskNO_AFFINITY,
                                             SOLAR_OS_TASK_ROLE_BACKGROUND) != pdPASS) {
        device->reader_task = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

static bool reader_stop(pa1010d_device_t *device)
{
    if (device->reader_task == NULL) {
        return true;
    }
    /* No task notification here: the reader can exit and delete itself at
     * any time after it sees the flag, so its handle may be stale. The reader
     * wakes at least every PA1010D_ERROR_WAIT_MS and sees the flag itself. */
    device->reader_stop = true;
    if (!solar_os_task_wait_done(device->reader_task, &device->reader_done, SOLAR_OS_TASK_STOP_WAIT_MS)) {
        return false;
    }
    device->reader_task = NULL;
    return true;
}

static esp_err_t read_fix(void *ctx, uint32_t timeout_ms, solar_os_gnss_fix_t *fix)
{
    pa1010d_device_t *device = ctx;
    if (device == NULL || !device->active || fix == NULL || timeout_ms == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(device->mutex, portMAX_DELAY);
    if (!device->enabled) {
        xSemaphoreGive(device->mutex);
        return ESP_ERR_INVALID_STATE;
    }
    const int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000LL;
    nmea_fix_state_t state;
    bool gga_fresh = false;
    uint32_t bytes = 0U;
    for (;;) {
        const int64_t now = esp_timer_get_time();
        portENTER_CRITICAL(&device->snapshot_lock);
        state = device->snapshot;
        const bool rmc_fresh = device->rmc_us != 0 && now - device->rmc_us <= PA1010D_FRESH_US;
        gga_fresh = device->gga_us != 0 && now - device->gga_us <= PA1010D_FRESH_US;
        bytes = device->bytes;
        portEXIT_CRITICAL(&device->snapshot_lock);
        if (rmc_fresh) {
            break;
        }
        if (now >= deadline) {
            xSemaphoreGive(device->mutex);
            ESP_LOGW(TAG, "%s: no RMC within %lu ms (%lu bytes, %lu RMC, %lu GGA seen)", device->name,
                     (unsigned long)timeout_ms, (unsigned long)bytes, (unsigned long)state.rmc_count,
                     (unsigned long)state.gga_count);
            return ESP_ERR_TIMEOUT;
        }
        vTaskDelay(pdMS_TO_TICKS(20) > 0 ? pdMS_TO_TICKS(20) : 1);
    }
    xSemaphoreGive(device->mutex);
    if (!gga_fresh) {
        nmea_fix_state_drop_gga(&state);
    }
    *fix = (solar_os_gnss_fix_t) {
        .valid = state.valid,
        .time_valid = state.date_valid,
        .satellites_valid = gga_fresh,
        .year = state.year,
        .month = state.month,
        .day = state.day,
        .hour = state.hour,
        .minute = state.minute,
        .second = state.second,
        .fix_type = state.valid ? (state.altitude_valid ? 3U : 2U) : 0U,
        .satellites = state.satellites,
        .latitude_deg_e7 = state.latitude_deg_e7,
        .longitude_deg_e7 = state.longitude_deg_e7,
        .height_msl_mm = state.altitude_msl_mm,
        /* RMC and GGA carry no accuracy estimate or PDOP: leave them zero. */
        .ground_speed_mm_s = state.ground_speed_mm_s,
        .heading_deg_e5 = state.course_deg_e5,
    };
    return ESP_OK;
}

static esp_err_t set_enabled(void *ctx, bool enabled)
{
    pa1010d_device_t *device = ctx;
    if (device == NULL || !device->active) {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(device->mutex, portMAX_DELAY);
    esp_err_t ret = send_command(device, enabled ? SOLAR_OS_PA1010D_OUTPUT_RMC_GGA : SOLAR_OS_PA1010D_OUTPUT_OFF);
    if (ret == ESP_OK) {
        device->enabled = enabled;
        (void)solar_os_gnss_notify_enabled_state(device->name, enabled);
    }
    xSemaphoreGive(device->mutex);
    return ret;
}

static const solar_os_gnss_ops_t gnss_ops = {
    .read_fix = read_fix,
    .set_enabled = set_enabled,
};

static esp_err_t parse_bindings(const solar_os_expansion_binding_t *bindings,
                                size_t binding_count,
                                char *i2c_bus,
                                size_t i2c_bus_len,
                                uint8_t *address)
{
    bool have_bus = false;
    bool have_address = false;
    for (size_t i = 0; bindings != NULL && i < binding_count; i++) {
        const solar_os_expansion_binding_t *binding = &bindings[i];
        if (binding->kind == SOLAR_OS_EXPANSION_BINDING_I2C_BUS && !have_bus) {
            if (strlcpy(i2c_bus, binding->target, i2c_bus_len) >= i2c_bus_len) {
                return ESP_ERR_INVALID_ARG;
            }
            have_bus = true;
        } else if (binding->kind == SOLAR_OS_EXPANSION_BINDING_I2C_ADDRESS && !have_address &&
                   binding->value == (int)SOLAR_OS_PA1010D_ADDRESS) {
            *address = (uint8_t)binding->value;
            have_address = true;
        } else {
            return ESP_ERR_INVALID_ARG;
        }
    }
    return have_bus && have_address && solar_os_expansion_find_i2c_bus(i2c_bus, NULL, NULL)
        ? ESP_OK
        : ESP_ERR_INVALID_ARG;
}

esp_err_t solar_os_pa1010d_attach(const char *name,
                                  const solar_os_expansion_binding_t *bindings,
                                  size_t binding_count)
{
    if (name == NULL || name[0] == '\0' || strnlen(name, SOLAR_OS_GNSS_NAME_MAX) >= SOLAR_OS_GNSS_NAME_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    char i2c_bus[SOLAR_OS_EXPANSION_TARGET_MAX];
    uint8_t address = 0U;
    ESP_RETURN_ON_ERROR(parse_bindings(bindings, binding_count, i2c_bus, sizeof(i2c_bus), &address),
                        TAG, "invalid bindings");

    /* Reserve the slot before any blocking I2C work. A claimed slot counts
     * for the name and address checks, so two attaches cannot share it. */
    pa1010d_device_t *device = NULL;
    esp_err_t ret = ESP_OK;
    portENTER_CRITICAL(&slot_lock);
    for (size_t i = 0; i < PA1010D_DEVICE_MAX; i++) {
        pa1010d_device_t *other = &devices[i];
        if (!other->claimed) {
            if (device == NULL) {
                device = other;
            }
            continue;
        }
        if (strcmp(other->name, name) == 0 ||
            (other->address == address && strcmp(other->i2c_bus, i2c_bus) == 0)) {
            ret = ESP_ERR_INVALID_STATE;
        }
    }
    if (ret == ESP_OK && device == NULL) {
        ret = ESP_ERR_NO_MEM;
    }
    if (ret == ESP_OK) {
        memset(device, 0, sizeof(*device));
        device->claimed = true;
        strlcpy(device->name, name, sizeof(device->name));
        strlcpy(device->i2c_bus, i2c_bus, sizeof(device->i2c_bus));
        device->address = address;
    }
    portEXIT_CRITICAL(&slot_lock);
    if (ret != ESP_OK) {
        return ret;
    }

    ret = solar_os_bus_i2c_probe(i2c_bus, address);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "%s: PA1010D not found at 0x%02x", name, address);
        release_slot(device);
        return ret;
    }
    device->enabled = true;
    portMUX_INITIALIZE(&device->snapshot_lock);
    device->mutex = xSemaphoreCreateMutexStatic(&device->mutex_storage);
    if (device->mutex == NULL) {
        release_slot(device);
        return ESP_ERR_NO_MEM;
    }

    /* RMC and GGA only. The module answers with a PMTK001 that the parser
     * ignores. A sentence proves that the module streams NMEA. */
    ret = send_command(device, SOLAR_OS_PA1010D_OUTPUT_RMC_GGA);
    if (ret == ESP_OK) {
        ret = await_sentence(device, PA1010D_DETECT_TIMEOUT_MS);
        if (ret == ESP_ERR_TIMEOUT) {
            ESP_LOGE(TAG, "%s: no NMEA sentence from 0x%02x within %u ms", name, address,
                     (unsigned)PA1010D_DETECT_TIMEOUT_MS);
        }
    }
    if (ret == ESP_OK) {
        device->active = true;
        ret = reader_start(device);
    }
    if (ret != ESP_OK) {
        vSemaphoreDelete(device->mutex);
        release_slot(device);
        return ret;
    }

    const solar_os_gnss_registration_t registration = {
        .name = device->name,
        .driver = "pa1010d",
        .ops = &gnss_ops,
        .ctx = device,
        .powered = true,
    };
    ret = solar_os_gnss_register(&registration);
    if (ret != ESP_OK) {
        /* If the reader does not stop, the slot stays active, and a later
         * detach retries the cleanup. */
        if (reader_stop(device)) {
            vSemaphoreDelete(device->mutex);
            release_slot(device);
        }
        return ret;
    }
    device->gnss_registered = true;
    ESP_LOGI(TAG, "%s attached on %s address 0x%02x", name, i2c_bus, address);
    return ESP_OK;
}

esp_err_t solar_os_pa1010d_detach(const char *name)
{
    if (name == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    for (size_t i = 0; i < PA1010D_DEVICE_MAX; i++) {
        pa1010d_device_t *device = &devices[i];
        if (!device->active || strcmp(device->name, name) != 0) {
            continue;
        }
        /* Each step records its progress, so a retry after a timeout skips
         * the steps that are done and finishes the cleanup. */
        if (device->gnss_registered) {
            ESP_RETURN_ON_ERROR(solar_os_gnss_unregister(name), TAG, "GNSS provider still in use");
            device->gnss_registered = false;
        }
        xSemaphoreTake(device->mutex, portMAX_DELAY);
        const bool stopped = reader_stop(device);
        if (stopped) {
            /* Give the module back its default sentence set. */
            (void)send_command(device, PA1010D_OUTPUT_DEFAULT);
        }
        xSemaphoreGive(device->mutex);
        if (!stopped) {
            return ESP_ERR_TIMEOUT;
        }
        ESP_LOGI(TAG, "%s detached: %lu bytes, %lu bus errors", name, (unsigned long)device->bytes,
                 (unsigned long)device->bus_errors);
        vSemaphoreDelete(device->mutex);
        release_slot(device);
        return ESP_OK;
    }
    return ESP_ERR_NOT_FOUND;
}
