#include <stdio.h>
#include <string.h>

#include "epd_parallel.h"
#include "esp_log.h"
#include "solar_os_display.h"
#include "solar_os_expansion.h"
#include "solar_os_gpio_controller.h"
#include "solar_os_memory.h"
#include "solar_os_storage.h"

#define DRIVER "epd-parallel"
#define GPIO_BINDING(name) { .key = name, .role = name, .value_hint = "gpio", \
    .kind = SOLAR_OS_EXPANSION_BINDING_GPIO, .required = true }

static const solar_os_expansion_binding_spec_t specs[] = {
    GPIO_BINDING("d0"), GPIO_BINDING("d1"), GPIO_BINDING("d2"), GPIO_BINDING("d3"),
    GPIO_BINDING("d4"), GPIO_BINDING("d5"), GPIO_BINDING("d6"), GPIO_BINDING("d7"),
    GPIO_BINDING("xcl"), GPIO_BINDING("xle"), GPIO_BINDING("xoe"), GPIO_BINDING("xstl"),
    GPIO_BINDING("ckv"), GPIO_BINDING("spv"), GPIO_BINDING("mode"), GPIO_BINDING("pgood"),
    {.key = "power", .role = "power", .value_hint = "gpio|controller:line", .required = true,
        .kind = SOLAR_OS_EXPANSION_BINDING_GPIO_LINE},
    {.key = "vcom", .role = "vcom", .value_hint = "gpio|controller:line",
        .kind = SOLAR_OS_EXPANSION_BINDING_GPIO_LINE},
    {.key = "profile", .role = "profile", .value_hint = "1..9999", .required = true,
        .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER, .has_value_range = true, .min_value = 1, .max_value = 9999},
};

static const char *TAG = DRIVER;

typedef struct {
    epd_parallel_t panel;
    solar_os_gpio_line_ref_t power, vcom;
    u8g2_t u8g2;
    u8x8_display_info_t display_info;
    SemaphoreHandle_t mutex;
    uint8_t *canvas, *image, *previous;
    size_t canvas_bytes, image_bytes;
    bool previous_valid, sleeping, registered;
} device_t;

static esp_err_t set_power(void *context, bool enable)
{
    const device_t *d = context;
    return solar_os_gpio_line_write(&d->power, enable);
}

static esp_err_t set_vcom(void *context, bool enable)
{
    const device_t *d = context;
    return solar_os_gpio_line_write(&d->vcom, enable);
}

static void copy_line(solar_os_gpio_line_ref_t *line, const solar_os_expansion_binding_t *binding)
{
    strlcpy(line->controller, binding->target, sizeof(line->controller));
    line->line = binding->value;
}

static esp_err_t read_profile(int id, epd_parallel_profile_t *profile)
{
    char relative[32], path[SOLAR_OS_STORAGE_PATH_MAX];
    snprintf(relative, sizeof(relative), "epd-parallel/%d.json", id);
    esp_err_t err = solar_os_storage_join_path(solar_os_storage_flash_mount_point(),
                                               relative, path, sizeof(path));
    if (err != ESP_OK) return err;
    char *json = solar_os_memory_alloc(EPD_PARALLEL_PROFILE_BYTES,
        SOLAR_OS_MEMORY_TRANSIENT, "epd-parallel.profile");
    if (!json) return ESP_ERR_NO_MEM;
    size_t length = 0;
    err = solar_os_storage_read_file(path, json, EPD_PARALLEL_PROFILE_BYTES, &length);
    if (err == ESP_OK && length >= EPD_PARALLEL_PROFILE_BYTES) err = ESP_ERR_INVALID_SIZE;
    if (err == ESP_OK) {
        json[length] = '\0';
        err = epd_parallel_profile_parse(json, length + 1U, profile);
    }
    solar_os_memory_free(json);
    if (err != ESP_OK) ESP_LOGE(TAG, "profile %s: %s", path, esp_err_to_name(err));
    return err;
}

/* U8g2 stores eight vertical pixels per byte. Convert to the row-packed image
 * consumed by the four-pixel source driver lookup. */
static void pack_image(device_t *d)
{
    const unsigned width = d->panel.profile.width;
    const unsigned height = d->panel.profile.height;
    const unsigned stride = width / 8U;
    for (unsigned y = 0; y < height; y++) {
        const uint8_t *columns = d->canvas + (size_t)(y / 8U) * width;
        uint8_t *row = d->image + (size_t)y * stride;
        const unsigned bit = y & 7U;
        for (unsigned x = 0; x < stride; x++) {
            unsigned packed = 0;
            for (unsigned i = 0; i < 8; i++) packed |= ((columns[x * 8U + i] >> bit) & 1U) << i;
            row[x] = packed;
        }
    }
}

static esp_err_t refresh(device_t *d)
{
    if (d->sleeping) return ESP_ERR_INVALID_STATE;
    pack_image(d);
    if (d->previous_valid && memcmp(d->image, d->previous, d->image_bytes) == 0) return ESP_OK;
    const esp_err_t err = epd_parallel_refresh(&d->panel, d->previous_valid ? d->previous : NULL, d->image);
    d->previous_valid = err == ESP_OK;
    if (err == ESP_OK) {
        uint8_t *old = d->previous;
        d->previous = d->image;
        d->image = old;
    } else {
        ESP_LOGE(TAG, "refresh failed: %s", esp_err_to_name(err));
    }
    return err;
}

static esp_err_t present(void *context)
{
    device_t *d = context;
    xSemaphoreTake(d->mutex, portMAX_DELAY);
    const esp_err_t err = refresh(d);
    xSemaphoreGive(d->mutex);
    return err;
}

static uint8_t display_cb(u8x8_t *u8x8, uint8_t message, uint8_t arg, void *ptr)
{
    (void)ptr;
    device_t *d = (void *)((uint8_t *)u8x8 - offsetof(device_t, u8g2) - offsetof(u8g2_t, u8x8));
    switch (message) {
    case U8X8_MSG_DISPLAY_SETUP_MEMORY:
        u8x8_d_helper_display_setup_memory(u8x8, &d->display_info);
        return 1;
    case U8X8_MSG_DISPLAY_DRAW_TILE:
    case U8X8_MSG_DISPLAY_INIT:
        return 1;
    case U8X8_MSG_DISPLAY_REFRESH:
        return present(d) == ESP_OK;
    case U8X8_MSG_DISPLAY_SET_POWER_SAVE:
        xSemaphoreTake(d->mutex, portMAX_DELAY);
        d->sleeping = arg != 0;
        xSemaphoreGive(d->mutex);
        return 1;
    default:
        return 0;
    }
}

static void draw_pixel(device_t *d, unsigned x, unsigned y, bool black)
{
    const unsigned width = d->panel.profile.width;
    const unsigned height = d->panel.profile.height;
    unsigned nx = x, ny = y;
    if (d->u8g2.cb == U8G2_R1) { nx = width - 1U - y; ny = x; }
    if (d->u8g2.cb == U8G2_R2) { nx = width - 1U - x; ny = height - 1U - y; }
    if (d->u8g2.cb == U8G2_R3) { nx = y; ny = height - 1U - x; }
    uint8_t *column = d->canvas + (size_t)(ny / 8U) * width + nx;
    const uint8_t bit = 1U << (ny & 7U);
    *column = black ? *column | bit : *column & ~bit;
}

static esp_err_t present_frame(void *context, const solar_os_display_raster_t *frame)
{
    device_t *d = context;
    if (frame->format != SOLAR_OS_DISPLAY_FORMAT_MONO1) return ESP_ERR_NOT_SUPPORTED;
    xSemaphoreTake(d->mutex, portMAX_DELAY);
    if (frame->clear_background) {
        const bool black = (frame->background_index != 0) != frame->palette_inverted;
        memset(d->canvas, black ? 0xff : 0, d->canvas_bytes);
    }
    for (unsigned y = 0; y < frame->height; y++) {
        const unsigned sy = (uint32_t)y * frame->source_height / frame->height;
        const uint8_t *row = frame->data + (size_t)sy * frame->source_stride;
        for (unsigned x = 0; x < frame->width; x++) {
            const unsigned sx = (uint32_t)x * frame->source_width / frame->width;
            const bool black = ((row[sx / 8U] >> (sx & 7U)) & 1U) != frame->palette_inverted;
            draw_pixel(d, frame->x + x, frame->y + y, black);
        }
    }
    const esp_err_t err = refresh(d);
    xSemaphoreGive(d->mutex);
    return err;
}

static void free_device(device_t *d)
{
    if (d->mutex) vSemaphoreDelete(d->mutex);
    solar_os_memory_free(d->canvas);
    solar_os_memory_free(d->image);
    solar_os_memory_free(d->previous);
    solar_os_memory_free(d);
}

static esp_err_t register_display(device_t *d, const char *name)
{
    const uint16_t width = d->panel.profile.width;
    const uint16_t height = d->panel.profile.height;
    const unsigned tiles_y = (height + 7U) / 8U;
    d->display_info = (u8x8_display_info_t){.tile_width = width / 8U, .tile_height = tiles_y,
        .pixel_width = width, .pixel_height = height};
    u8g2_SetupDisplay(&d->u8g2, display_cb, u8x8_dummy_cb, u8x8_dummy_cb, u8x8_dummy_cb);
    u8g2_SetupBuffer(&d->u8g2, d->canvas, tiles_y, u8g2_ll_hvline_vertical_top_lsb, U8G2_R0);
    solar_os_display_target_t target = {
        .source = "expansion", .driver = DRIVER, .controller = "raw parallel EPD", .role = "aux",
        .u8g2 = &d->u8g2, .width = width, .height = height, .ready = true, .epaper = true,
        .black_is_one = true, .prefer_mono = true, .preferred_stream_fps = 1,
        .present_frame = present_frame, .frame_context = d,
        .frame_formats = SOLAR_OS_DISPLAY_FORMAT_MONO1_BIT,
        .present_power_state = present, .power_state_context = d,
    };
    strlcpy(target.name, name, sizeof(target.name));
    return solar_os_display_register_target(&target);
}

static esp_err_t attach(void *user, const char *name, const solar_os_expansion_binding_t *bindings,
                        size_t count, void **instance)
{
    (void)user;
    if (strlen(name) >= SOLAR_OS_DISPLAY_TARGET_NAME_MAX) return ESP_ERR_INVALID_ARG;
    device_t *d = solar_os_memory_calloc(1, sizeof(*d),
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "epd-parallel.device");
    if (!d) return ESP_ERR_NO_MEM;
    d->panel.io = (epd_parallel_io_t){.power_good = -1, .set_power = set_power, .context = d};
    for (size_t i = 0; i < EPD_PARALLEL_SIGNAL_COUNT; i++) d->panel.io.signals[i] = -1;
    int profile_id = 0;
    for (size_t i = 0; i < count; i++) {
        const solar_os_expansion_binding_t *b = &bindings[i];
        for (size_t signal = 0; signal < EPD_PARALLEL_SIGNAL_COUNT; signal++) {
            if (!strcmp(b->role, specs[signal].role)) d->panel.io.signals[signal] = b->value;
        }
        if (!strcmp(b->role, "pgood")) d->panel.io.power_good = b->value;
        if (!strcmp(b->role, "power")) copy_line(&d->power, b);
        if (!strcmp(b->role, "vcom")) {
            copy_line(&d->vcom, b);
            d->panel.io.set_vcom = set_vcom;
        }
        if (!strcmp(b->role, "profile")) profile_id = b->value;
    }
    esp_err_t err = read_profile(profile_id, &d->panel.profile);
    if (err == ESP_OK) {
        const unsigned width = d->panel.profile.width;
        const unsigned height = d->panel.profile.height;
        d->canvas_bytes = (size_t)width * ((height + 7U) / 8U);
        d->image_bytes = (size_t)(width / 8U) * height;
        d->canvas = solar_os_memory_calloc(1, d->canvas_bytes,
            SOLAR_OS_MEMORY_EXTERNAL_REQUIRED, "epd-parallel.canvas");
        d->image = solar_os_memory_alloc(d->image_bytes,
            SOLAR_OS_MEMORY_EXTERNAL_REQUIRED, "epd-parallel.image");
        d->previous = solar_os_memory_alloc(d->image_bytes,
            SOLAR_OS_MEMORY_EXTERNAL_REQUIRED, "epd-parallel.previous");
        d->mutex = xSemaphoreCreateMutex();
        if (!d->canvas || !d->image || !d->previous || !d->mutex) err = ESP_ERR_NO_MEM;
    }
    if (err == ESP_OK) err = epd_parallel_init(&d->panel);
    if (err == ESP_OK) err = register_display(d, name);
    if (err != ESP_OK) {
        epd_parallel_deinit(&d->panel);
        free_device(d);
        return err;
    }
    d->registered = true;
    *instance = d;
    return ESP_OK;
}

static esp_err_t detach(void *user, const char *name, void *instance)
{
    (void)user;
    device_t *d = instance;
    if (d->registered) {
        const esp_err_t err = solar_os_display_unregister_target_owned(name, &d->u8g2);
        if (err != ESP_OK) return err;
        d->registered = false;
    }
    const esp_err_t err = epd_parallel_deinit(&d->panel);
    if (err == ESP_OK) free_device(d);
    return err;
}

const solar_os_expansion_driver_t solar_os_epd_parallel_expansion_driver = {
    .name = DRIVER, .summary = "8-bit raw parallel monochrome e-paper",
    .category = SOLAR_OS_EXPANSION_CATEGORY_DISPLAY,
    .required_capabilities = SOLAR_OS_BOARD_CAP_GFX | SOLAR_OS_BOARD_CAP_PSRAM |
        SOLAR_OS_BOARD_CAP_EXPANSION_GPIO,
    .binding_specs = specs, .binding_spec_count = sizeof(specs) / sizeof(*specs),
    .attach_with_user = attach, .detach_with_user = detach,
};
