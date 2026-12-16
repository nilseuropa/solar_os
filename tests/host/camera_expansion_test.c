#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sdkconfig.h"
#include "driver/gpio.h"
#include "esp_camera.h"
#include "img_converters.h"
#include "i2c_bus.h"
#include "solar_os_buses.h"
#include "solar_os_board.h"
#include "solar_os_camera_esp32.h"
#include "solar_os_camera.h"
#include "solar_os_camera_stream.h"
#include "solar_os_memory.h"
#include "solar_os_log.h"
#include "solar_os_resources.h"
#include "solar_os_stream.h"

const camera_sensor_info_t camera_sensor[] = {
    {OV2640_PID, "OV2640", FRAMESIZE_VGA, true},
    {OV5640_PID, "OV5640", FRAMESIZE_VGA, true},
    {GC2145_PID, "GC2145", FRAMESIZE_VGA, false},
};
const resolution_info_t resolution[] = {{320, 240}, {320, 320}, {640, 480}};
static sensor_t sensor = {.id.PID = 0x26};
static sensor_t reconfigured_sensor;
static sensor_t *active_sensor = &sensor;
static bool psram_dma = true, fail_mode, missing_sensor, missing_after_mode;
static unsigned mode_changes;
static bool fail_reconfigure;
static unsigned reconfigurations;
static camera_config_t native;
static uint8_t jpeg[] = {0xff, 0xd8, 0xff, 0xd9};
static uint8_t rgb565[320 * 240 * 2];
static camera_fb_t fb = {.buf = jpeg, .len = sizeof(jpeg), .format = PIXFORMAT_JPEG,
                        .timestamp = {.tv_sec = 1, .tv_usec = 1234}};
static unsigned starts, stops, releases, allocations;
static bool fail_start, fail_stop, fail_capture;
static bool fail_jpeg_allocation;
static unsigned jpeg_rejections;
static unsigned bus_lookups, bus_locks;
static bool bus_locked;
static esp_err_t bus_result = ESP_OK;
static bool fail_mirror, fail_flip;
static bool xclk_routed, xclk_low, xclk_output;
static int xclk_pin = -1, fail_xclk_step;
static unsigned gpio_calls;
static bool fail_drive;
static gpio_drive_cap_t clock_drive = GPIO_DRIVE_CAP_DEFAULT;

static gpio_drive_cap_t expected_clock_drive(void)
{
#ifdef SOLAR_OS_BOARD_CAMERA_XCLK_DRIVE
    return SOLAR_OS_BOARD_CAMERA_XCLK_DRIVE;
#else
    return GPIO_DRIVE_CAP_DEFAULT;
#endif
}

esp_err_t gpio_set_drive_capability(gpio_num_t pin, gpio_drive_cap_t drive)
{
    assert(CONFIG_IDF_TARGET_ESP32S3 && (pin == 15 || pin == 2));
    assert(drive == expected_clock_drive());
    gpio_calls++;
    if (fail_drive) return ESP_FAIL;
    xclk_pin = pin;
    clock_drive = drive;
    return ESP_OK;
}

esp_err_t gpio_reset_pin(gpio_num_t pin)
{
    assert(CONFIG_IDF_TARGET_ESP32S3 && pin == xclk_pin);
    gpio_calls++;
    if (fail_xclk_step == 1) return ESP_FAIL;
    xclk_routed = false;
    xclk_low = xclk_output = false;
    return ESP_OK;
}

esp_err_t gpio_set_level(gpio_num_t pin, uint32_t level)
{
    assert(CONFIG_IDF_TARGET_ESP32S3 && pin == xclk_pin && !xclk_routed && level == 0);
    gpio_calls++;
    if (fail_xclk_step == 2) return ESP_FAIL;
    xclk_low = true;
    return ESP_OK;
}

esp_err_t gpio_set_direction(gpio_num_t pin, gpio_mode_t mode)
{
    assert(CONFIG_IDF_TARGET_ESP32S3 && pin == xclk_pin && xclk_low && mode == GPIO_MODE_OUTPUT);
    gpio_calls++;
    if (fail_xclk_step == 3) return ESP_FAIL;
    xclk_output = true;
    return ESP_OK;
}

static void assert_xclk_stopped(void)
{
#if CONFIG_IDF_TARGET_ESP32S3
    assert(!xclk_routed && xclk_low && xclk_output);
#else
    assert(!xclk_routed && gpio_calls == 0U);
#endif
}

static int set_mirror(sensor_t *device, int enable)
{
    assert(device == active_sensor);
    assert(bus_locked == (native.pin_sccb_sda == -1));
    device->status.hmirror = enable;
    return fail_mirror ? -1 : 0;
}

static int set_flip(sensor_t *device, int enable)
{
    assert(device == active_sensor);
    assert(bus_locked == (native.pin_sccb_sda == -1));
    device->status.vflip = enable;
    return fail_flip ? -1 : 0;
}

esp_err_t solar_os_bus_i2c_get_handle(const char *name,
                                      i2c_master_bus_handle_t *handle, int *port)
{
    assert(strcmp(name, "i2c0") == 0);
    bus_lookups++;
    if (bus_result != ESP_OK) return bus_result;
    *handle = (void *)1;
    *port = 0;
    return ESP_OK;
}
void i2c_bus_lock(void) { assert(!bus_locked); bus_locked = true; bus_locks++; }
void i2c_bus_unlock(void) { assert(bus_locked); bus_locked = false; }

size_t strlcpy(char *dst, const char *src, size_t size)
{
    const size_t len = strlen(src);
    if (size > 0U) {
        const size_t n = len < size - 1U ? len : size - 1U;
        memcpy(dst, src, n); dst[n] = '\0';
    }
    return len;
}
uint64_t solar_os_time_uptime_ms(void) { return 1234U; }
esp_err_t solar_os_time_get_utc_epoch_ms(uint64_t *value)
{ *value = 0U; return ESP_OK; }
void *solar_os_memory_calloc(size_t count, size_t size,
                             solar_os_memory_class_t cls, const char *tag)
{
    assert(cls == SOLAR_OS_MEMORY_EXTERNAL_PREFERRED);
    assert(strcmp(tag, "camera.device") == 0);
    allocations++;
    return calloc(count, size);
}
void *solar_os_memory_realloc(void *ptr, size_t size,
                             solar_os_memory_class_t cls, const char *tag)
{
    assert(cls == SOLAR_OS_MEMORY_EXTERNAL_PREFERRED);
    assert(strcmp(tag, "camera.jpeg") == 0);
    if (fail_jpeg_allocation) return NULL;
    if (ptr == NULL) allocations++;
    return realloc(ptr, size);
}
void solar_os_memory_free(void *ptr) { assert(allocations > 0U); allocations--; free(ptr); }
esp_err_t esp_camera_init(const camera_config_t *config)
{
    assert(bus_locked == (config->pin_sccb_sda == -1));
#if CONFIG_IDF_TARGET_ESP32S3
    assert(clock_drive == expected_clock_drive());
#endif
    native = *config;
    xclk_pin = config->pin_xclk;
    xclk_routed = true;
    xclk_low = xclk_output = false;
    if (fail_start) return ESP_ERR_NO_MEM;
    if (sensor.id.PID == GC2145_PID && config->pixel_format == PIXFORMAT_JPEG) {
        jpeg_rejections++;
        return ESP_ERR_NOT_SUPPORTED;
    }
    starts++;
    if (!sensor.id.PID && active_sensor) sensor.id.PID = active_sensor->id.PID;
    active_sensor = &sensor;
    sensor.set_hmirror = set_mirror;
    sensor.set_vflip = set_flip;
    sensor.status.hmirror = sensor.status.vflip = 0;
    sensor.status.framesize = native.frame_size;
    fb.width = resolution[native.frame_size].width;
    fb.height = resolution[native.frame_size].height;
    fb.format = config->pixel_format;
    fb.buf = fb.format == PIXFORMAT_RGB565 ? rgb565 : jpeg;
    fb.len = fb.format == PIXFORMAT_RGB565 ? sizeof(rgb565) : sizeof(jpeg);
    return ESP_OK;
}
esp_err_t esp_camera_deinit(void)
{
    assert(bus_locked == (native.pin_sccb_sda == -1));
    if (fail_stop) return ESP_FAIL;
    stops++;
    /* S3 vendor teardown leaves the LCD_CAM output routed to the sensor. */
#if !CONFIG_IDF_TARGET_ESP32S3
    xclk_routed = false;
#endif
    return ESP_OK;
}
sensor_t *esp_camera_sensor_get(void) { return missing_sensor ? NULL : active_sensor; }
bool esp_camera_get_psram_mode(void) { return psram_dma; }
esp_err_t esp_camera_set_psram_mode(bool enable)
{
    assert(bus_locked == (native.pin_sccb_sda == -1));
    mode_changes++;
    psram_dma = enable;
    reconfigured_sensor = sensor;
    active_sensor = &reconfigured_sensor;
    if (fail_mode) return ESP_ERR_NO_MEM;
    missing_sensor = missing_after_mode;
    /* The original pointer is invalid after a real reconfiguration. */
    sensor.id.PID = 0;
    return ESP_OK;
}
esp_err_t esp_camera_reconfigure(const camera_config_t *config)
{
    assert(bus_locked == (native.pin_sccb_sda == -1));
    reconfigurations++;
    if (fail_reconfigure) return ESP_ERR_NO_MEM;
    sensor_t saved = *active_sensor;
    assert(esp_camera_deinit() == ESP_OK);
    sensor = saved;
    assert(esp_camera_init(config) == ESP_OK);
    reconfigured_sensor = sensor;
    active_sensor = &reconfigured_sensor;
    sensor.id.PID = 0;
    return ESP_OK;
}
esp_err_t solar_os_log_write(solar_os_log_level_t level, const char *tag,
                             const char *fmt, ...)
{ (void)level; (void)tag; (void)fmt; return ESP_OK; }
camera_fb_t *esp_camera_fb_get(void)
{ assert(xclk_routed); return fail_capture ? NULL : &fb; }
void esp_camera_fb_return(camera_fb_t *frame) { assert(frame == &fb); releases++; }

bool frame2jpg_cb(camera_fb_t *frame, uint8_t quality, jpg_out_cb cb, void *arg)
{
    assert(frame == &fb && frame->format == PIXFORMAT_RGB565 && quality == 82U);
    const size_t written = cb(arg, 0, jpeg, 2);
    (void)cb(arg, written, jpeg + 2, 2);
    return true;
}

static esp_err_t pending_open(void *user, const char *owner,
                               const solar_os_stream_open_options_t *options,
                               solar_os_stream_handle_t *handle)
{
    (void)user; (void)owner; (void)options; (void)handle;
    /* Simulate the window after registry reservation but before camera lease. */
    assert(solar_os_camera_esp32_expansion_driver.detach("camera0") == ESP_ERR_INVALID_STATE);
    return ESP_FAIL;
}
static esp_err_t unused_frame(void *user, solar_os_stream_handle_t *handle,
                               solar_os_stream_video_frame_t *frame)
{ (void)user; (void)handle; (void)frame; return ESP_ERR_NOT_SUPPORTED; }

int main(void)
{
    const solar_os_expansion_driver_t *driver = &solar_os_camera_esp32_expansion_driver;
    assert(driver->binding_spec_count == 17U && driver->early);
    solar_os_expansion_binding_t pins[16] = {0};
    const int wiring[] = {11, 9, 8, 10, 12, 18, 17, 16, 4, 5, 6, 7, 13, 15};
    for (size_t i = 0U; i < 14U; i++) {
        pins[i].kind = SOLAR_OS_EXPANSION_BINDING_GPIO;
        strcpy(pins[i].role, driver->binding_specs[i].role);
        pins[i].value = wiring[i];
    }
    /* Missing, incomplete and mixed SCCB modes fail before reserving hardware. */
    solar_os_expansion_binding_t shared[16] = {0};
    memcpy(shared, pins, 8U * sizeof(*shared));
    memcpy(shared + 8U, pins + 10U, 4U * sizeof(*shared));
    shared[12].kind = SOLAR_OS_EXPANSION_BINDING_I2C_BUS;
    strcpy(shared[12].target, "i2c0");
    solar_os_expansion_binding_validation_t validation;
    assert(driver->validate_bindings(shared, 12U, &validation) == ESP_ERR_INVALID_ARG);
    assert(validation.reason == SOLAR_OS_EXPANSION_BINDINGS_INVALID_VALUE);
    assert(driver->attach("camera0", shared, 12U) == ESP_ERR_INVALID_ARG);
    shared[13] = pins[8];
    assert(driver->attach("camera0", shared, 14U) == ESP_ERR_INVALID_ARG);
    shared[12] = pins[8];
    assert(driver->attach("camera0", shared, 13U) == ESP_ERR_INVALID_ARG);
    shared[12] = pins[9];
    assert(driver->attach("camera0", shared, 13U) == ESP_ERR_INVALID_ARG);
    assert(allocations == 0U && solar_os_resource_claim_count() == 0U);

    /* Direct pins must not steal a controller already owned by a named bus. */
    assert(solar_os_resource_claim(SOLAR_OS_RESOURCE_I2C_PORT, 1, -1,
                                   "i2c1", "shared bus") == ESP_OK);
    assert(driver->attach("camera0", pins, 14U) == ESP_ERR_INVALID_STATE);
    assert(allocations == 0U && solar_os_resource_claim_count() == 1U);
    solar_os_resource_release_owner("i2c1");

    /* A conflicting source rolls back backend/config/peripheral registration. */
    assert(solar_os_camera_stream_register("camera0") == ESP_OK);
    assert(driver->attach("camera0", pins, 14U) == ESP_ERR_INVALID_STATE);
    assert(allocations == 0U && solar_os_resource_claim_count() == 0U);
    solar_os_camera_status_t status;
    assert(solar_os_camera_get_status(&status) == ESP_OK && !status.backend_registered);
    assert(solar_os_camera_stream_unregister("camera0") == ESP_OK);

    assert(driver->attach("camera0", pins, 14U) == ESP_OK);
    assert(allocations == 1U && starts == 0U);
    assert(driver->attach("camera1", pins, 14U) == ESP_ERR_INVALID_STATE);
    solar_os_stream_info_t info;
    assert(solar_os_stream_get_info("camera0", &info) == ESP_OK);
    assert(info.type == SOLAR_OS_STREAM_TYPE_VIDEO && info.active_handles == 0U);
    assert(strcmp(info.format, "jpeg") == 0 && starts == 0U);
    char csv_header[96];
    assert(solar_os_stream_csv_header(&info, csv_header, sizeof(csv_header)) == ESP_ERR_NOT_SUPPORTED);

    solar_os_stream_handle_t handle = SOLAR_OS_STREAM_HANDLE_INIT;
    solar_os_stream_handle_t second = SOLAR_OS_STREAM_HANDLE_INIT;
    assert(solar_os_camera_stream_unregister("camera0") == ESP_OK);
    const solar_os_stream_driver_t pending = {.info = info, .open = pending_open,
        .acquire_frame = unused_frame, .release_frame = unused_frame};
    assert(solar_os_stream_register(&pending) == ESP_OK);
    assert(solar_os_stream_open("camera0", "pending", &handle) == ESP_FAIL);
    assert(solar_os_camera_get_status(&status) == ESP_OK && status.backend_registered);
    assert(solar_os_stream_unregister("camera0") == ESP_OK);
    assert(solar_os_camera_stream_register("camera0") == ESP_OK);
    solar_os_stream_open_options_t options = {.direction = SOLAR_OS_STREAM_DIRECTION_SOURCE,
        .requested_video = {.width = 640, .height = 480, .jpeg_quality = 15}};
    options.requested_video.width = 800;
    assert(solar_os_stream_open_ex("camera0", "viewer", &options, &handle) == ESP_ERR_NOT_SUPPORTED);
    options.requested_video.width = 640;
#if CONFIG_IDF_TARGET_ESP32S3
    const unsigned before_drive_failure = starts;
    fail_drive = true;
    assert(solar_os_stream_open_ex("camera0", "viewer", &options, &handle) == ESP_FAIL);
    assert(starts == before_drive_failure && !xclk_routed);
    assert(solar_os_camera_get_status(&status) == ESP_OK && !status.owner_leased);
    fail_drive = false;
#endif
    fail_start = true;
    assert(solar_os_stream_open_ex("camera0", "viewer", &options, &handle) == ESP_ERR_NO_MEM);
    assert(solar_os_camera_get_status(&status) == ESP_OK && !status.owner_leased);
#if CONFIG_IDF_TARGET_ESP32S3
    assert_xclk_stopped();
#endif
    fail_start = false;
    assert(solar_os_stream_open_ex("camera0", "viewer", &options, &handle) == ESP_OK);
    assert(native.pin_d0 == 11 && native.pin_d1 == 9 && native.pin_d2 == 8);
    assert(native.pin_d3 == 10 && native.pin_d4 == 12 && native.pin_d5 == 18);
    assert(native.pin_d6 == 17 && native.pin_d7 == 16);
    assert(native.pin_sccb_sda == 4 && native.pin_sccb_scl == 5);
    assert(native.sccb_i2c_port == -1 && bus_lookups == 0U);
    assert(native.pin_vsync == 6 && native.pin_href == 7);
    assert(native.pin_pclk == 13 && native.pin_xclk == 15);
    assert(native.pin_pwdn == -1 && native.pin_reset == -1);
    assert(native.fb_count == 1 && native.fb_location == CAMERA_FB_IN_PSRAM);
    assert(psram_dma && mode_changes == 0U);
    assert(native.grab_mode == CAMERA_GRAB_WHEN_EMPTY && reconfigurations == 0U);
    assert(handle.video.width == 640 && handle.video.height == 480);
    assert(solar_os_stream_open("camera0", "other", &second) == ESP_ERR_INVALID_STATE);
    solar_os_camera_owner_t owner = {0};
    assert(solar_os_camera_acquire("cam-webd", &owner) == ESP_ERR_INVALID_STATE);
    assert(driver->detach("camera0") == ESP_ERR_INVALID_STATE);
    assert(solar_os_stream_get_info("camera0", &info) == ESP_OK);
    assert(info.active_handles == 1U && strcmp(info.owner, "viewer") == 0);
    solar_os_stream_video_frame_t frame = {0}, other = {0};
    fail_capture = true;
    assert(solar_os_stream_acquire_frame(&handle, &frame) == ESP_ERR_TIMEOUT);
    fail_capture = false;
    assert(solar_os_stream_acquire_frame(&handle, &frame) == ESP_OK);
    assert(frame.data == jpeg && frame.timestamp_us == 1001234U);
    assert(solar_os_stream_acquire_frame(&handle, &other) == ESP_ERR_INVALID_STATE);
    assert(solar_os_stream_close_ex(&handle) == ESP_ERR_INVALID_STATE);
    assert(solar_os_stream_open("camera0", "replacement", &handle) == ESP_ERR_INVALID_STATE);
    solar_os_stream_close(&handle);
    assert(solar_os_stream_handle_valid(&handle));
    assert(solar_os_stream_release_frame(&handle, &other) == ESP_ERR_INVALID_STATE);
    assert(solar_os_stream_release_frame(&handle, &frame) == ESP_OK && releases == 1U);
    assert(frame.data == NULL && solar_os_stream_release_frame(&handle, &frame) == ESP_ERR_INVALID_STATE);
    fail_stop = true;
    assert(solar_os_stream_close_ex(&handle) == ESP_FAIL);
    assert(solar_os_stream_handle_valid(&handle));
    fail_stop = false;
    assert(solar_os_stream_close_ex(&handle) == ESP_OK && stops == 1U);
    assert_xclk_stopped();

#if CONFIG_IDF_TARGET_ESP32S3
    /* A failed GPIO cleanup retains ownership. Retry must park the pin without
     * deinitializing an already-destroyed vendor driver, then allow restart. */
    for (int step = 1; step <= 3; step++) {
        assert(solar_os_stream_open("camera0", "viewer", &handle) == ESP_OK);
        assert(xclk_routed && !xclk_output);
        const unsigned before = stops;
        fail_xclk_step = step;
        assert(solar_os_stream_close_ex(&handle) == ESP_FAIL);
        assert(stops == before + 1U && solar_os_stream_handle_valid(&handle));
        assert(solar_os_camera_get_status(&status) == ESP_OK && status.owner_leased);
        assert(driver->detach("camera0") == ESP_ERR_INVALID_STATE);
        fail_xclk_step = 0;
        assert(solar_os_stream_close_ex(&handle) == ESP_OK);
        assert(stops == before + 1U);
        assert_xclk_stopped();
    }
#endif

    /* Direct service users still hold the same exclusive owner token. */
    assert(solar_os_camera_acquire("cam-webd", &owner) == ESP_OK);
    assert(solar_os_stream_open("camera0", "viewer", &handle) == ESP_ERR_INVALID_STATE);
    assert(driver->detach("camera0") == ESP_ERR_INVALID_STATE);
    assert(solar_os_camera_release_owner(&owner) == ESP_OK);
    assert(driver->detach("camera0") == ESP_OK && allocations == 0U);
    solar_os_resource_release_owner("camera0"); /* Registry's detach cleanup. */
    assert(solar_os_stream_get_info("camera0", &info) == ESP_ERR_NOT_FOUND);
    assert(solar_os_resource_claim_count() == 0U);
    for (size_t i = 14U; i < 16U; i++) {
        pins[i].kind = SOLAR_OS_EXPANSION_BINDING_GPIO;
        strcpy(pins[i].role, driver->binding_specs[i].role);
        pins[i].value = i == 14U ? 21 : 47;
    }
    assert(driver->attach("camera0", pins, 16U) == ESP_OK);
    assert(solar_os_stream_open("camera0", "viewer", &handle) == ESP_OK);
    assert(native.pin_pwdn == 21 && native.pin_reset == 47);
    assert(handle.video.width == 320U && handle.video.height == 240U);
    assert(solar_os_stream_close_ex(&handle) == ESP_OK);
    assert(driver->detach("camera0") == ESP_OK);
    solar_os_resource_release_owner("camera0");
    assert(allocations == 0U);
    /* Shared mode uses port 0, leaves SCCB pins unset and never claims its port. */
    shared[12].kind = SOLAR_OS_EXPANSION_BINDING_I2C_BUS;
    shared[12].role[0] = '\0';
    strcpy(shared[12].target, "i2c0");
    assert(solar_os_resource_claim(SOLAR_OS_RESOURCE_I2C_PORT, 0, -1,
                                   "i2c0", "board bus") == ESP_OK);
    assert(driver->validate_bindings(shared, 13U, &validation) == ESP_OK);
    assert(driver->attach("camera0", shared, 13U) == ESP_OK);
    assert(solar_os_resource_claim_count() == 2U); /* board bus plus DVP */
    bus_result = ESP_ERR_INVALID_STATE;
    assert(solar_os_stream_open("camera0", "viewer", &handle) == ESP_ERR_INVALID_STATE);
    assert(!bus_locked);
    bus_result = ESP_OK;
    fail_start = true;
    assert(solar_os_stream_open("camera0", "viewer", &handle) == ESP_ERR_NO_MEM);
    assert(!bus_locked);
    fail_start = false;
    assert(solar_os_stream_open("camera0", "viewer", &handle) == ESP_OK);
    assert(native.pin_sccb_sda == -1 && native.pin_sccb_scl == -1);
    assert(native.sccb_i2c_port == 0);
    assert(solar_os_camera_set_orientation(SOLAR_OS_CAMERA_ORIENTATION_180) == ESP_OK);
    assert(active_sensor->status.hmirror && active_sensor->status.vflip && !bus_locked);
    fail_flip = true;
    assert(solar_os_camera_set_orientation(SOLAR_OS_CAMERA_ORIENTATION_NORMAL) == ESP_FAIL);
    assert(solar_os_camera_get_status(&status) == ESP_OK);
    assert(status.orientation == SOLAR_OS_CAMERA_ORIENTATION_180);
    assert(active_sensor->status.hmirror && active_sensor->status.vflip && !bus_locked);
    fail_flip = false;
    fail_mirror = true;
    assert(solar_os_camera_set_orientation(SOLAR_OS_CAMERA_ORIENTATION_NORMAL) == ESP_FAIL);
    assert(solar_os_camera_get_status(&status) == ESP_OK);
    assert(status.orientation == SOLAR_OS_CAMERA_ORIENTATION_180);
    fail_mirror = false;
    assert(solar_os_camera_set_orientation(SOLAR_OS_CAMERA_ORIENTATION_NORMAL) == ESP_OK);
    assert(solar_os_stream_acquire_frame(&handle, &frame) == ESP_OK);
    assert(solar_os_stream_release_frame(&handle, &frame) == ESP_OK);
    fail_stop = true;
    assert(solar_os_stream_close_ex(&handle) == ESP_FAIL);
    assert(!bus_locked && solar_os_stream_handle_valid(&handle));
    fail_stop = false;
    assert(solar_os_stream_close_ex(&handle) == ESP_OK);
    assert(solar_os_stream_open("camera0", "viewer", &handle) == ESP_OK);
    assert(solar_os_stream_close_ex(&handle) == ESP_OK);
    assert(driver->detach("camera0") == ESP_OK);
    solar_os_resource_release_owner("camera0");
    assert(solar_os_resource_claim_count() == 1U && allocations == 0U);
    assert(bus_lookups == 4U && bus_locks > 0U && !bus_locked);
    solar_os_resource_release_owner("i2c0");

    /* A missing sensor after native initialization also shuts down XCLK. */
    assert(driver->attach("camera0", pins, 16U) == ESP_OK);
    missing_sensor = true;
    assert(solar_os_stream_open("camera0", "viewer", &handle) == ESP_ERR_INVALID_RESPONSE);
    assert_xclk_stopped();
    missing_sensor = false;
    assert(driver->detach("camera0") == ESP_OK);
    solar_os_resource_release_owner("camera0");

    /* OV5640 changes only DMA transport, preserves JPEG storage/configuration,
     * and publishes the sensor from the reinitialized driver. */
    sensor.id.PID = OV5640_PID;
    assert(driver->attach("camera0", pins, 16U) == ESP_OK);
    fail_mode = true;
    assert(solar_os_stream_open("camera0", "viewer", &handle) == ESP_ERR_NO_MEM);
    assert(solar_os_camera_get_status(&status) == ESP_OK);
    assert(!status.initialized && !status.owner_leased && !bus_locked);
    assert_xclk_stopped();
    fail_mode = false;
    psram_dma = true;
    missing_after_mode = true;
    assert(solar_os_stream_open("camera0", "viewer", &handle) == ESP_ERR_INVALID_RESPONSE);
    assert(solar_os_camera_get_status(&status) == ESP_OK);
    assert(!status.initialized && !status.owner_leased && !bus_locked);
    assert_xclk_stopped();
    missing_after_mode = missing_sensor = false;
    sensor.id.PID = OV5640_PID;
    psram_dma = true;
    fail_reconfigure = true;
    assert(solar_os_stream_open("camera0", "viewer", &handle) == ESP_ERR_NO_MEM);
    assert(solar_os_camera_get_status(&status) == ESP_OK);
    assert(!status.initialized && !status.owner_leased && !bus_locked);
    assert_xclk_stopped();
    fail_reconfigure = false;
    sensor.id.PID = OV5640_PID;
    psram_dma = true;
    assert(solar_os_camera_set_orientation(SOLAR_OS_CAMERA_ORIENTATION_180) == ESP_OK);
    fail_flip = true;
    assert(solar_os_stream_open("camera0", "viewer", &handle) == ESP_FAIL);
    assert(solar_os_camera_get_status(&status) == ESP_OK);
    assert(!status.initialized && !status.owner_leased);
    assert_xclk_stopped();
    fail_flip = false;
    sensor.id.PID = OV5640_PID;
    assert(solar_os_stream_open("camera0", "viewer", &handle) == ESP_OK);
    assert(!psram_dma && mode_changes == 4U);
    assert(native.fb_location == CAMERA_FB_IN_PSRAM && native.fb_count == 2);
    assert(native.grab_mode == CAMERA_GRAB_LATEST && reconfigurations == 3U);
    assert(native.xclk_freq_hz == 20000000 && native.jpeg_quality == 12);
    assert(solar_os_camera_get_status(&status) == ESP_OK);
    assert(status.sensor.product_id == OV5640_PID);
    assert(status.sensor.frame_buffer_count == 2U);
    assert(strcmp(status.sensor.name, "OV5640") == 0);
    assert(active_sensor->status.hmirror && active_sensor->status.vflip);
    assert(solar_os_stream_acquire_frame(&handle, &frame) == ESP_OK);
    assert(solar_os_stream_release_frame(&handle, &frame) == ESP_OK);
    assert(solar_os_stream_close_ex(&handle) == ESP_OK);
    /* Changing size keeps the continuous sensor policy and a single lease. */
    sensor.id.PID = OV5640_PID;
    assert(solar_os_stream_open_ex("camera0", "viewer", &options, &handle) == ESP_OK);
    assert(native.frame_size == FRAMESIZE_VGA && native.fb_count == 2);
    assert(active_sensor->status.hmirror && active_sensor->status.vflip);
    assert(!psram_dma && mode_changes == 4U);
    assert(solar_os_stream_acquire_frame(&handle, &frame) == ESP_OK);
    assert(frame.width == 640 && frame.height == 480);
    assert(solar_os_stream_release_frame(&handle, &frame) == ESP_OK);
    assert(solar_os_stream_close_ex(&handle) == ESP_OK);
    assert(driver->detach("camera0") == ESP_OK);
    solar_os_resource_release_owner("camera0");

    /* A later OV2640 restores the default mode, including shared SCCB locking. */
    sensor.id.PID = 0x26;
    assert(driver->attach("camera0", shared, 13U) == ESP_OK);
    assert(solar_os_stream_open("camera0", "viewer", &handle) == ESP_OK);
    assert(psram_dma && mode_changes == 5U && !bus_locked);
    assert(native.fb_count == 1 && native.grab_mode == CAMERA_GRAB_WHEN_EMPTY);
    assert(solar_os_camera_get_status(&status) == ESP_OK);
    assert(status.sensor.product_id == 0x26);
    assert(solar_os_stream_close_ex(&handle) == ESP_OK);
    assert(driver->detach("camera0") == ESP_OK);
    solar_os_resource_release_owner("camera0");
    assert(allocations == 0U && solar_os_resource_claim_count() == 0U);
    assert_xclk_stopped();
    /* Runtime-attached cameras park their own clock pin, not a board constant. */
    pins[13].value = 2;
    assert(driver->attach("camera0", pins, 16U) == ESP_OK);
    assert(solar_os_stream_open("camera0", "viewer", &handle) == ESP_OK);
    assert(native.pin_xclk == 2 && xclk_routed);
    assert(solar_os_stream_close_ex(&handle) == ESP_OK);
    solar_os_camera_resolution_t modes[3];
    size_t count = 0;
    assert(solar_os_camera_get_resolutions(modes, 3, &count) == ESP_OK && count == 3);
    assert(modes[1].width == 320 && modes[1].height == 320);
    options.requested_video.width = 416; options.requested_video.height = 416;
    assert(solar_os_stream_open_ex("camera0", "viewer", &options, &handle) == ESP_ERR_NOT_SUPPORTED);
    options.requested_video.width = options.requested_video.height = 320;
    assert(solar_os_stream_open_ex("camera0", "viewer", &options, &handle) == ESP_OK);
    assert(native.frame_size == FRAMESIZE_320X320);
    assert(solar_os_stream_acquire_frame(&handle, &frame) == ESP_OK && frame.width == 320 && frame.height == 320);
    assert(solar_os_stream_release_frame(&handle, &frame) == ESP_OK);
    assert(solar_os_stream_close_ex(&handle) == ESP_OK);
    assert_xclk_stopped();
    assert(driver->detach("camera0") == ESP_OK);
    solar_os_resource_release_owner("camera0");
    assert(allocations == 0U && solar_os_resource_claim_count() == 0U);
    /* A raw-only sensor still publishes JPEG and returns its DMA buffer even
     * when encoding fails. The software output owns a separate frame lease. */
    sensor.id.PID = GC2145_PID;
    assert(driver->attach("camera0", pins, 16U) == ESP_OK);
    assert(solar_os_stream_open("camera0", "viewer", &handle) == ESP_OK);
    assert(native.pixel_format == PIXFORMAT_RGB565 && jpeg_rejections == 1U);
    const unsigned before_raw = releases;
    fail_jpeg_allocation = true;
    assert(solar_os_stream_acquire_frame(&handle, &frame) == ESP_ERR_NO_MEM);
    assert(releases == before_raw + 1U && allocations == 1U);
    fail_jpeg_allocation = false;
    assert(solar_os_stream_acquire_frame(&handle, &frame) == ESP_OK);
    assert(frame.length == sizeof(jpeg) && memcmp(frame.data, jpeg, sizeof(jpeg)) == 0);
    assert(frame.width == 320U && frame.height == 240U && frame.timestamp_us == 1001234U);
    assert(releases == before_raw + 2U && allocations == 2U);
    assert(solar_os_stream_release_frame(&handle, &frame) == ESP_OK && allocations == 1U);
    assert(solar_os_stream_close_ex(&handle) == ESP_OK);
    assert(solar_os_stream_open("camera0", "viewer", &handle) == ESP_OK);
    assert(native.pixel_format == PIXFORMAT_RGB565 && jpeg_rejections == 1U);
    assert(solar_os_stream_close_ex(&handle) == ESP_OK);
    /* Explicit raw capture leases the original buffer and never calls the
     * encoder. A JPEG caller can only capture after starting its own format. */
    assert(solar_os_camera_get_format_resolutions(
        SOLAR_OS_CAMERA_FORMAT_RGB565, modes, 3, &count) == ESP_OK && count == 3U);
    assert(modes[0].width == 320U && modes[2].width == 640U);
    assert(solar_os_camera_acquire("raw", &owner) == ESP_OK);
    const solar_os_camera_config_t config = solar_os_camera_default_config();
    assert(solar_os_camera_start(&owner, &config) == ESP_OK);
    const unsigned before_format_change = starts;
    assert(solar_os_camera_start_format(&owner, &config, SOLAR_OS_CAMERA_FORMAT_RGB565) == ESP_OK);
    assert(starts == before_format_change + 1U);
    solar_os_camera_format_t format;
    assert(solar_os_camera_get_status_with_format(&status, &format) == ESP_OK &&
           format == SOLAR_OS_CAMERA_FORMAT_RGB565);
    const solar_os_camera_frame_t *raw_frame = NULL;
    const unsigned before_raw_frame = releases;
    assert(solar_os_camera_capture(&owner, &raw_frame) == ESP_ERR_INVALID_STATE);
    fail_jpeg_allocation = true;
    rgb565[0] = 0xf8;
    rgb565[1] = 0x00;
    assert(solar_os_camera_capture_format(&owner, SOLAR_OS_CAMERA_FORMAT_RGB565, &raw_frame) == ESP_OK);
    assert(raw_frame->data == rgb565 && raw_frame->length == sizeof(rgb565));
    assert(raw_frame->data[0] == 0xf8 && raw_frame->data[1] == 0x00);
    assert(releases == before_raw_frame && allocations == 1U);
    assert(solar_os_camera_start(&owner, &config) == ESP_ERR_INVALID_STATE);
    assert(solar_os_camera_release_frame(&owner, raw_frame) == ESP_OK);
    assert(releases == before_raw_frame + 1U && allocations == 1U);
    assert(solar_os_camera_release_owner(&owner) == ESP_OK);
    fail_jpeg_allocation = false;
    assert(solar_os_stream_open("camera0", "viewer", &handle) == ESP_OK);
    assert(solar_os_stream_acquire_frame(&handle, &frame) == ESP_OK);
    assert(frame.length == sizeof(jpeg) && memcmp(frame.data, jpeg, sizeof(jpeg)) == 0);
    assert(solar_os_stream_release_frame(&handle, &frame) == ESP_OK);
    assert(solar_os_stream_close_ex(&handle) == ESP_OK);
    assert(driver->detach("camera0") == ESP_OK);
    solar_os_resource_release_owner("camera0");

    /* OV5640 can start directly in RGB565. Its low-byte-first pixels are
     * normalized in place. Switching back restores native JPEG capture. */
    sensor.id.PID = OV5640_PID;
    assert(driver->attach("camera0", pins, 16U) == ESP_OK);
    assert(solar_os_camera_acquire("raw", &owner) == ESP_OK);
    assert(solar_os_camera_start_format(&owner, &config, SOLAR_OS_CAMERA_FORMAT_RGB565) == ESP_OK);
    rgb565[0] = 0x00;
    rgb565[1] = 0xf8;
    assert(solar_os_camera_capture_format(&owner, SOLAR_OS_CAMERA_FORMAT_RGB565, &raw_frame) == ESP_OK);
    assert(raw_frame->data == rgb565 && raw_frame->data[0] == 0xf8 && raw_frame->data[1] == 0x00);
    assert(solar_os_camera_release_frame(&owner, raw_frame) == ESP_OK);
    assert(solar_os_camera_start(&owner, &config) == ESP_OK && native.pixel_format == PIXFORMAT_JPEG);
    assert(solar_os_camera_capture(&owner, &raw_frame) == ESP_OK && raw_frame->data == jpeg);
    assert(solar_os_camera_release_frame(&owner, raw_frame) == ESP_OK);
    assert(solar_os_camera_stop(&owner) == ESP_OK);
    assert(solar_os_camera_release_owner(&owner) == ESP_OK);
    assert(driver->detach("camera0") == ESP_OK);
    solar_os_resource_release_owner("camera0");
    assert(allocations == 0U && solar_os_resource_claim_count() == 0U);
    puts("camera expansion and typed-frame stream tests: ok");
    return 0;
}
