#include "solar_os_camera_esp32.h"

#include <string.h>

#include "driver/ledc.h"
#include "esp_camera.h"
#include "img_converters.h"
#include "sdkconfig.h"
#if CONFIG_IDF_TARGET_ESP32S3
#include "driver/gpio.h"
#endif
#include "solar_os_board.h"
#if SOLAR_OS_BOARD_HAS_I2C
#include "i2c_bus.h"
#endif
#include "solar_os_buses.h"
#include "solar_os_camera.h"
#include "solar_os_camera_stream.h"
#include "solar_os_log.h"
#include "solar_os_memory.h"
#include "solar_os_resources.h"

#if CONFIG_IDF_TARGET_ESP32S3 && !defined(SOLAR_OS_BOARD_CAMERA_XCLK_DRIVE)
#define SOLAR_OS_BOARD_CAMERA_XCLK_DRIVE GPIO_DRIVE_CAP_DEFAULT
#endif

#define CAMERA_XCLK_HZ 20000000
#define CAMERA_LEDC_TIMER LEDC_TIMER_1
#define CAMERA_LEDC_CHANNEL LEDC_CHANNEL_4
#if CONFIG_SCCB_HARDWARE_I2C_PORT1
#define CAMERA_SCCB_PORT 1
#else
#define CAMERA_SCCB_PORT 0
#endif

typedef struct {
    bool started;
    bool clock_cleanup_pending;
    const camera_sensor_info_t *model;
    bool rgb565_capture;
    bool software_jpeg;
    uint8_t software_quality;
    char name[SOLAR_OS_EXPANSION_DEVICE_NAME_MAX];
    char i2c_bus[SOLAR_OS_EXPANSION_TARGET_MAX];
    int pins[16];
} camera_esp32_state_t;

/* esp32-camera has one hardware instance; config lives in PSRAM only while
 * attached. Timer 1/channel 4 are separate from PWM (0/0..3) and audio (3/7). */
static camera_esp32_state_t *camera_esp32;

static void camera_sccb_lock(void)
{
#if SOLAR_OS_BOARD_HAS_I2C
    i2c_bus_lock();
#endif
}

static void camera_sccb_unlock(void)
{
#if SOLAR_OS_BOARD_HAS_I2C
    i2c_bus_unlock();
#endif
}

enum { PIN_D0, PIN_D1, PIN_D2, PIN_D3, PIN_D4, PIN_D5, PIN_D6, PIN_D7,
       PIN_SIOD, PIN_SIOC, PIN_VSYNC, PIN_HREF, PIN_PCLK, PIN_XCLK,
       PIN_PWDN, PIN_RESET };

static esp_err_t camera_stop_clock(camera_esp32_state_t *state)
{
    if (!state->clock_cleanup_pending) return ESP_OK;
#if CONFIG_IDF_TARGET_ESP32S3
    /* esp32-camera leaves S3 LCD_CAM XCLK running after deinit. Disconnect
     * the configured pin and hold it low so the sensor stops streaming DVP.
     * The next esp_camera_init() restores the peripheral routing. */
    const gpio_num_t pin = (gpio_num_t)state->pins[PIN_XCLK];
    esp_err_t error = gpio_reset_pin(pin);
    if (error == ESP_OK) error = gpio_set_level(pin, 0);
    if (error == ESP_OK) error = gpio_set_direction(pin, GPIO_MODE_OUTPUT);
    if (error != ESP_OK) {
        SOLAR_OS_LOGE("camera", "XCLK GPIO%d shutdown failed: %d", (int)pin, (int)error);
        return error;
    }
#endif
    state->clock_cleanup_pending = false;
    return ESP_OK;
}

static esp_err_t camera_deinit(camera_esp32_state_t *state)
{
    const esp_err_t error = esp_camera_deinit();
    if (error == ESP_OK) state->started = false;
    const esp_err_t clock_error = camera_stop_clock(state);
    return error != ESP_OK ? error : clock_error;
}

#define CAMERA_PIN(key_, required_) \
    {.key = key_, .value_hint = "gpio", .kind = SOLAR_OS_EXPANSION_BINDING_GPIO, \
     .role = key_, .required = required_}
static const solar_os_expansion_binding_spec_t binding_specs[] = {
    CAMERA_PIN("d0", true), CAMERA_PIN("d1", true), CAMERA_PIN("d2", true),
    CAMERA_PIN("d3", true), CAMERA_PIN("d4", true), CAMERA_PIN("d5", true),
    CAMERA_PIN("d6", true), CAMERA_PIN("d7", true), CAMERA_PIN("siod", false),
    CAMERA_PIN("sioc", false), CAMERA_PIN("vsync", true), CAMERA_PIN("href", true),
    CAMERA_PIN("pclk", true), CAMERA_PIN("xclk", true), CAMERA_PIN("pwdn", false),
    CAMERA_PIN("reset", false),
    {.key = "i2c", .value_hint = "bus", .kind = SOLAR_OS_EXPANSION_BINDING_I2C_BUS},
};
_Static_assert(sizeof(binding_specs) / sizeof(binding_specs[0]) == 17U,
               "camera pin order must match binding specs");

static esp_err_t camera_validate_bindings(
    const solar_os_expansion_binding_t *bindings, size_t count,
    solar_os_expansion_binding_validation_t *validation)
{
    bool bus = false, siod = false, sioc = false;
    for (size_t i = 0U; i < count; i++) {
        if (bindings[i].kind == SOLAR_OS_EXPANSION_BINDING_I2C_BUS) bus = true;
        if (bindings[i].kind != SOLAR_OS_EXPANSION_BINDING_GPIO) continue;
        if (strcmp(bindings[i].role, "siod") == 0) siod = true;
        if (strcmp(bindings[i].role, "sioc") == 0) sioc = true;
    }
    if ((bus && !siod && !sioc) || (!bus && siod && sioc)) return ESP_OK;
    if (validation != NULL) {
        validation->reason = SOLAR_OS_EXPANSION_BINDINGS_INVALID_VALUE;
        strlcpy(validation->key, "i2c/siod/sioc", sizeof(validation->key));
    }
    return ESP_ERR_INVALID_ARG;
}

static framesize_t native_frame_size(uint16_t width, uint16_t height)
{
    for (int i = 0; i < FRAMESIZE_INVALID; i++) {
        if (resolution[i].width == width && resolution[i].height == height)
            return (framesize_t)i;
    }
    return FRAMESIZE_INVALID;
}

static bool supports_rgb565(const camera_sensor_info_t *model)
{
    switch (model->pid) {
    case OV2640_PID:
    case OV3660_PID:
    case OV5640_PID:
    case GC0308_PID:
    case GC2145_PID:
        return true;
    default:
        return false;
    }
}

static framesize_t camera_size_limit(const camera_sensor_info_t *model, bool raw)
{
    if (model == NULL) return raw ? FRAMESIZE_VGA : FRAMESIZE_INVALID;
    return (raw || !model->support_jpeg) && model->max_size > FRAMESIZE_VGA
        ? FRAMESIZE_VGA : model->max_size;
}

static esp_err_t list_resolutions(const camera_esp32_state_t *state, bool raw,
    solar_os_camera_resolution_t *out, size_t capacity, size_t *count)
{
    if (state->model == NULL) return ESP_ERR_INVALID_STATE;
    if (raw && !supports_rgb565(state->model)) return ESP_ERR_NOT_SUPPORTED;
    *count = (size_t)camera_size_limit(state->model, raw) + 1U;
    for (size_t i = 0; i < *count && i < capacity; i++) {
        out[i] = (solar_os_camera_resolution_t){resolution[i].width, resolution[i].height};
    }
    return ESP_OK;
}

static esp_err_t camera_resolutions(void *ctx, solar_os_camera_resolution_t *out,
                                     size_t capacity, size_t *count)
{
    return list_resolutions(ctx, false, out, capacity, count);
}

static esp_err_t rgb565_resolutions(void *ctx, solar_os_camera_resolution_t *out,
                                    size_t capacity, size_t *count)
{
    return list_resolutions(ctx, true, out, capacity, count);
}

static const camera_sensor_info_t *find_sensor(uint16_t product_id)
{
    for (size_t index = 0U; index < CAMERA_MODEL_MAX; index++) {
        if ((uint16_t)camera_sensor[index].pid == product_id) {
            return &camera_sensor[index];
        }
    }
    return NULL;
}

static esp_err_t apply_orientation(sensor_t *sensor,
                                    solar_os_camera_orientation_t orientation,
                                    solar_os_camera_orientation_t *applied)
{
    if (sensor == NULL) return ESP_ERR_INVALID_RESPONSE;
    esp_err_t error = ESP_ERR_NOT_SUPPORTED;
    if (sensor->set_hmirror != NULL && sensor->set_vflip != NULL) {
        const int old_mirror = sensor->status.hmirror;
        const int old_flip = sensor->status.vflip;
        const int mirror = (orientation & SOLAR_OS_CAMERA_ORIENTATION_MIRROR) != 0;
        const int flip = (orientation & SOLAR_OS_CAMERA_ORIENTATION_FLIP) != 0;
        error = sensor->set_hmirror(sensor, mirror) == 0 &&
                sensor->set_vflip(sensor, flip) == 0 ? ESP_OK : ESP_FAIL;
        if (error != ESP_OK) {
            /* Native setters update cached status before the SCCB write. Try
             * restoring both controls; still report the original write error. */
            (void)sensor->set_hmirror(sensor, old_mirror);
            (void)sensor->set_vflip(sensor, old_flip);
        }
    }
    *applied = (sensor->status.hmirror ? SOLAR_OS_CAMERA_ORIENTATION_MIRROR : 0) |
        (sensor->status.vflip ? SOLAR_OS_CAMERA_ORIENTATION_FLIP : 0);
    return error;
}

static esp_err_t camera_set_orientation(void *ctx,
                                       solar_os_camera_orientation_t orientation,
                                       solar_os_camera_orientation_t *applied)
{
    camera_esp32_state_t *state = ctx;
    if (!state->started) return ESP_ERR_INVALID_STATE;
    const bool shared_sccb = state->i2c_bus[0] != '\0';
    if (shared_sccb) camera_sccb_lock();
    const esp_err_t error = apply_orientation(esp_camera_sensor_get(), orientation, applied);
    if (shared_sccb) camera_sccb_unlock();
    return error;
}

static esp_err_t start_capture(camera_esp32_state_t *state, const solar_os_camera_config_t *config,
    bool raw, solar_os_camera_orientation_t orientation, solar_os_camera_sensor_info_t *sensor_info)
{
    if (state->started) {
        return ESP_ERR_INVALID_STATE;
    }
    const framesize_t selected_size = native_frame_size(config->width, config->height);
    if (selected_size == FRAMESIZE_INVALID || selected_size > camera_size_limit(state->model, raw) ||
        (raw && state->model != NULL && !supports_rgb565(state->model)))
        return ESP_ERR_NOT_SUPPORTED;

    int sccb_port = -1;
    if (state->i2c_bus[0] != '\0') {
        i2c_master_bus_handle_t bus_handle;
        /* The expansion registry holds this lease until camera detach. */
        const esp_err_t error = solar_os_bus_i2c_get_handle(state->i2c_bus,
                                                           &bus_handle,
                                                           &sccb_port);
        if (error != ESP_OK) return error;
    }
    camera_config_t native_config = {
        .pin_pwdn = state->pins[PIN_PWDN],
        .pin_reset = state->pins[PIN_RESET],
        .pin_xclk = state->pins[PIN_XCLK],
        .pin_sccb_sda = state->pins[PIN_SIOD],
        .pin_sccb_scl = state->pins[PIN_SIOC],
        .pin_d7 = state->pins[PIN_D7], .pin_d6 = state->pins[PIN_D6],
        .pin_d5 = state->pins[PIN_D5], .pin_d4 = state->pins[PIN_D4],
        .pin_d3 = state->pins[PIN_D3], .pin_d2 = state->pins[PIN_D2],
        .pin_d1 = state->pins[PIN_D1], .pin_d0 = state->pins[PIN_D0],
        .pin_vsync = state->pins[PIN_VSYNC],
        .pin_href = state->pins[PIN_HREF],
        .pin_pclk = state->pins[PIN_PCLK],
        .xclk_freq_hz = CAMERA_XCLK_HZ,
        .ledc_timer = CAMERA_LEDC_TIMER,
        .ledc_channel = CAMERA_LEDC_CHANNEL,
        .pixel_format = raw || (state->model != NULL && !state->model->support_jpeg)
            ? PIXFORMAT_RGB565 : PIXFORMAT_JPEG,
        .frame_size = selected_size,
        .jpeg_quality = config->jpeg_quality,
        .fb_count = 1U,
        .fb_location = CAMERA_FB_IN_PSRAM,
        .grab_mode = CAMERA_GRAB_WHEN_EMPTY,
        .sccb_i2c_port = sccb_port,
    };

    /* Shared SCCB adds/removes IDF devices outside SolarOS transfer helpers.
     * Its bus lease guarantees that the I2C mutex has been initialized. */
    const bool shared_sccb = state->i2c_bus[0] != '\0';
    if (shared_sccb) camera_sccb_lock();
#if CONFIG_IDF_TARGET_ESP32S3
    /* XCLK drive is an electrical board property. Configure it before the
     * sensor starts so camera activity does not degrade the Wi-Fi link. */
    const esp_err_t drive_error = gpio_set_drive_capability(
        (gpio_num_t)state->pins[PIN_XCLK], SOLAR_OS_BOARD_CAMERA_XCLK_DRIVE);
    if (drive_error != ESP_OK) {
        if (shared_sccb) camera_sccb_unlock();
        return drive_error;
    }
#endif
    state->clock_cleanup_pending = true;
    esp_err_t error = esp_camera_init(&native_config);
    /* The vendor driver rejects JPEG on sensors such as GC2145 and GC0308. */
    if (error == ESP_ERR_NOT_SUPPORTED && !raw && state->model == NULL &&
        selected_size <= FRAMESIZE_VGA) {
        native_config.pixel_format = PIXFORMAT_RGB565;
        error = esp_camera_init(&native_config);
    }
    if (error != ESP_OK) {
        /* The vendor's failed-init cleanup can also leave XCLK routed. */
        (void)camera_stop_clock(state);
        if (shared_sccb) camera_sccb_unlock();
        return error;
    }
    sensor_t *sensor = esp_camera_sensor_get();
    if (sensor == NULL) {
        (void)camera_deinit(state);
        if (shared_sccb) camera_sccb_unlock();
        return ESP_ERR_INVALID_RESPONSE;
    }

    /* OV5640 JPEG capture is unreliable with direct PSRAM DMA on the S3.
     * Stage DMA internally while keeping JPEG framebuffers in PSRAM.
     * Restore the configured default if a different sensor is later attached. */
#if CONFIG_CAMERA_PSRAM_DMA
    const bool psram_dma = sensor->id.PID != OV5640_PID || native_config.pixel_format != PIXFORMAT_JPEG;
#else
    const bool psram_dma = false;
#endif
    if (esp_camera_get_psram_mode() != psram_dma) {
        const esp_err_t mode_error = esp_camera_set_psram_mode(psram_dma);
        /* Changing DMA mode reinitializes the driver and invalidates sensor. */
        sensor = mode_error == ESP_OK ? esp_camera_sensor_get() : NULL;
        if (sensor == NULL) {
            (void)camera_deinit(state);
            if (shared_sccb) camera_sccb_unlock();
            return mode_error == ESP_OK ? ESP_ERR_INVALID_RESPONSE : mode_error;
        }
    }
    const bool rgb565_capture = native_config.pixel_format == PIXFORMAT_RGB565;
    if (sensor->id.PID == OV5640_PID && !rgb565_capture) {
        /* Two buffers keep capture running while the consumer holds a JPEG.
         * Latest mode bounds the ready queue to one frame. */
        native_config.fb_count = 2U;
        native_config.grab_mode = CAMERA_GRAB_LATEST;
        const esp_err_t configure_error = esp_camera_reconfigure(&native_config);
        sensor = configure_error == ESP_OK ? esp_camera_sensor_get() : NULL;
        if (sensor == NULL) {
            (void)camera_deinit(state);
            if (shared_sccb) camera_sccb_unlock();
            return configure_error == ESP_OK ? ESP_ERR_INVALID_RESPONSE : configure_error;
        }
    }
    state->model = find_sensor(sensor->id.PID);
    if (sensor->status.framesize != selected_size ||
        (raw && (state->model == NULL || !supports_rgb565(state->model)))) {
        (void)camera_deinit(state);
        if (shared_sccb) camera_sccb_unlock();
        return ESP_ERR_NOT_SUPPORTED;
    }
    solar_os_camera_orientation_t applied = orientation;
    const esp_err_t orientation_error = apply_orientation(sensor, orientation, &applied);
    if (orientation_error != ESP_OK) {
        (void)camera_deinit(state);
        if (shared_sccb) camera_sccb_unlock();
        return orientation_error;
    }
    const char *name = state->model != NULL ? state->model->name : "unknown";
    SOLAR_OS_LOGI("camera", "%s: %s DMA; buffers=%u storage=psram",
                  name,
                  psram_dma ? "direct PSRAM" : "internal staging",
                  (unsigned)native_config.fb_count);
    if (shared_sccb) camera_sccb_unlock();

    state->started = true;
    state->rgb565_capture = rgb565_capture;
    state->software_jpeg = rgb565_capture && !raw;
    /* Sensor quality decreases from 0 to 63. Software quality increases to 100. */
    state->software_quality = 100U - (config->jpeg_quality * 99U / 63U);
    sensor_info->product_id = sensor->id.PID;
    sensor_info->frame_buffer_count = native_config.fb_count;
    strlcpy(sensor_info->name, name, sizeof(sensor_info->name));
    return ESP_OK;
}

static esp_err_t camera_start(void *ctx, const solar_os_camera_config_t *config,
    solar_os_camera_orientation_t orientation, solar_os_camera_sensor_info_t *sensor_info)
{
    return start_capture(ctx, config, false, orientation, sensor_info);
}

static esp_err_t camera_start_rgb565(void *ctx, const solar_os_camera_config_t *config,
    solar_os_camera_orientation_t orientation, solar_os_camera_sensor_info_t *sensor_info)
{
    return start_capture(ctx, config, true, orientation, sensor_info);
}

static esp_err_t camera_stop(void *ctx)
{
    camera_esp32_state_t *state = ctx;
    if (!state->started) {
        return camera_stop_clock(state);
    }
    const bool shared_sccb = state->i2c_bus[0] != '\0';
    if (shared_sccb) camera_sccb_lock();
    const esp_err_t error = camera_deinit(state);
    if (shared_sccb) camera_sccb_unlock();
    return error;
}

typedef struct {
    uint8_t *data;
    size_t capacity;
    size_t length;
    size_t limit;
    esp_err_t error;
} camera_jpeg_output_t;

static size_t append_jpeg(void *ctx, size_t index, const void *data, size_t len)
{
    camera_jpeg_output_t *output = ctx;
    if (output->error != ESP_OK || len == 0U) {
        return 0U;
    }
    if (index != output->length || len > output->limit - index) {
        output->error = ESP_ERR_INVALID_SIZE;
        return 0U;
    }
    const size_t needed = index + len;
    if (needed > output->capacity) {
        size_t capacity = output->capacity ? output->capacity * 2U : 4096U;
        if (capacity > output->limit) capacity = output->limit;
        if (capacity < needed) capacity = needed;
        uint8_t *buffer = solar_os_memory_realloc(output->data, capacity,
            SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "camera.jpeg");
        if (buffer == NULL) {
            output->error = ESP_ERR_NO_MEM;
            return 0U;
        }
        output->data = buffer;
        output->capacity = capacity;
    }
    memcpy(output->data + index, data, len);
    output->length = needed;
    return len;
}

static bool valid_jpeg(const uint8_t *data, size_t length)
{
    return data != NULL && length >= 4U &&
        data[0] == 0xffU && data[1] == 0xd8U &&
        data[length - 2U] == 0xffU && data[length - 1U] == 0xd9U;
}

static esp_err_t camera_capture(void *ctx,
                                solar_os_camera_backend_frame_t *frame)
{
    camera_esp32_state_t *state = ctx;
    if (!state->started) {
        return ESP_ERR_INVALID_STATE;
    }
    camera_fb_t *native_frame = esp_camera_fb_get();
    if (native_frame == NULL) {
        return ESP_ERR_TIMEOUT;
    }
    *frame = (solar_os_camera_backend_frame_t) {
        .width = native_frame->width,
        .height = native_frame->height,
        .timestamp_us = (uint64_t)native_frame->timestamp.tv_sec * 1000000ULL +
            (uint64_t)native_frame->timestamp.tv_usec,
    };
    if (state->rgb565_capture) {
        const size_t bytes = native_frame->width * native_frame->height * 2U;
        if (native_frame->buf == NULL || native_frame->format != PIXFORMAT_RGB565 ||
            native_frame->len != bytes) {
            esp_camera_fb_return(native_frame);
            return ESP_ERR_INVALID_RESPONSE;
        }
        if (state->software_jpeg) {
            camera_jpeg_output_t output = {.limit = bytes * 2U};
            const bool encoded = frame2jpg_cb(native_frame, state->software_quality,
                                               append_jpeg, &output);
            esp_camera_fb_return(native_frame);
            if (!encoded || output.error != ESP_OK || !valid_jpeg(output.data, output.length)) {
                if (output.data != NULL) solar_os_memory_free(output.data);
                return output.error != ESP_OK ? output.error : ESP_ERR_INVALID_RESPONSE;
            }
            frame->data = output.data;
            frame->length = output.length;
            frame->release_token = output.data;
            return ESP_OK;
        }
        /* These sensors output the low byte first with the vendor's DVP
         * settings. Normalize the leased buffer in place to the RGB565 format. */
        if (state->model->pid == OV3660_PID || state->model->pid == OV5640_PID) {
            for (size_t i = 0; i < bytes; i += 2U) {
                uint8_t low = native_frame->buf[i];
                native_frame->buf[i] = native_frame->buf[i + 1U];
                native_frame->buf[i + 1U] = low;
            }
        }
    } else if (native_frame->format != PIXFORMAT_JPEG ||
               !valid_jpeg(native_frame->buf, native_frame->len)) {
        esp_camera_fb_return(native_frame);
        return ESP_ERR_INVALID_RESPONSE;
    }
    frame->data = native_frame->buf;
    frame->length = native_frame->len;
    frame->release_token = native_frame;
    return ESP_OK;
}

static void camera_release(void *ctx, void *release_token)
{
    camera_esp32_state_t *state = ctx;
    if (state->software_jpeg) {
        solar_os_memory_free(release_token);
    } else {
        esp_camera_fb_return(release_token);
    }
}

static esp_err_t camera_publish(void *ctx)
{
    return solar_os_camera_stream_register(((camera_esp32_state_t *)ctx)->name);
}

static esp_err_t camera_unpublish(void *ctx)
{
    return solar_os_camera_stream_unregister(((camera_esp32_state_t *)ctx)->name);
}

static esp_err_t camera_attach(const char *name,
                               const solar_os_expansion_binding_t *bindings,
                               size_t count)
{
    if (camera_esp32 != NULL) return ESP_ERR_INVALID_STATE;
    if (camera_validate_bindings(bindings, count, NULL) != ESP_OK) {
        return ESP_ERR_INVALID_ARG;
    }
    camera_esp32_state_t *state = solar_os_memory_calloc(
        1U, sizeof(*state), SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "camera.device");
    if (state == NULL) return ESP_ERR_NO_MEM;
    strlcpy(state->name, name, sizeof(state->name));
    for (size_t i = 0U; i < 16U; i++) state->pins[i] = -1;
    for (size_t i = 0U; i < count; i++) {
        if (bindings[i].kind == SOLAR_OS_EXPANSION_BINDING_I2C_BUS) {
            strlcpy(state->i2c_bus, bindings[i].target, sizeof(state->i2c_bus));
            continue;
        }
        for (size_t j = 0U; j < 16U; j++) {
            if (strcmp(bindings[i].role, binding_specs[j].role) == 0) {
                state->pins[j] = bindings[i].value;
            }
        }
    }
    /* Direct-pin SCCB uses Espressif's Kconfig-selected controller. */
    const solar_os_resource_request_t requests[] = {
        {SOLAR_OS_RESOURCE_CAMERA_PORT, 0, -1, "DVP capture"},
        {SOLAR_OS_RESOURCE_I2C_PORT, CAMERA_SCCB_PORT, -1, "camera SCCB"},
    };
    esp_err_t error = solar_os_resource_claim_bundle(requests,
        state->i2c_bus[0] == '\0' ? 2U : 1U, name, NULL);
    if (error != ESP_OK) {
        solar_os_memory_free(state);
        return error;
    }
    static const solar_os_camera_backend_ops_t operations = {
        .start = camera_start,
        .set_orientation = camera_set_orientation,
        .stop = camera_stop,
        .capture = camera_capture,
        .release = camera_release,
        .publish = camera_publish,
        .unpublish = camera_unpublish,
        .get_resolutions = camera_resolutions,
        .start_rgb565 = camera_start_rgb565,
        .get_rgb565_resolutions = rgb565_resolutions,
    };
    const solar_os_camera_backend_t backend = {
        .driver = "esp32-camera",
        .ops = &operations,
        .ctx = state,
    };
    error = solar_os_camera_register_backend(&backend);
    if (error != ESP_OK) {
        (void)solar_os_resource_release(SOLAR_OS_RESOURCE_CAMERA_PORT, 0, -1, name);
        if (state->i2c_bus[0] == '\0') {
            (void)solar_os_resource_release(SOLAR_OS_RESOURCE_I2C_PORT,
                                             CAMERA_SCCB_PORT, -1, name);
        }
        solar_os_memory_free(state);
        return error;
    }
    camera_esp32 = state;
    return ESP_OK;
}

static esp_err_t camera_detach(const char *name)
{
    if (camera_esp32 == NULL || strcmp(camera_esp32->name, name) != 0) {
        return ESP_ERR_NOT_FOUND;
    }
    const esp_err_t error = solar_os_camera_unregister_backend("esp32-camera");
    if (error != ESP_OK) return error;
    solar_os_memory_free(camera_esp32);
    camera_esp32 = NULL;
    return ESP_OK;
}

const solar_os_expansion_driver_t solar_os_camera_esp32_expansion_driver = {
    .name = "esp32-camera", .summary = "DVP JPEG camera",
    .category = SOLAR_OS_EXPANSION_CATEGORY_SENSOR,
    .required_capabilities = SOLAR_OS_BOARD_CAP_EXPANSION_GPIO | SOLAR_OS_BOARD_CAP_PSRAM,
    .early = true,
    .binding_specs = binding_specs,
    .binding_spec_count = sizeof(binding_specs) / sizeof(binding_specs[0]),
    .validate_bindings = camera_validate_bindings,
    .attach = camera_attach, .detach = camera_detach,
};
