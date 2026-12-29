#include <string.h>

#include "epd_e0470a10.h"
#include "esp_log.h"
#include "solar_os_board.h"
#include "solar_os_board_display.h"
#include "solar_os_display.h"
#include "solar_os_expansion.h"
#include "solar_os_gpio_controller.h"
#include "solar_os_i2c.h"
#include "solar_os_memory.h"
#include "solar_os_sensors.h"

#define DRIVER "e0470a10"
#ifndef SOLAR_OS_BOARD_DISPLAY_U8G2_ROTATION
#define SOLAR_OS_BOARD_DISPLAY_U8G2_ROTATION U8G2_R0
#endif
#define WIDTH EPD_E0470A10_WIDTH
#define HEIGHT EPD_E0470A10_HEIGHT
#define CANVAS_STRIDE ((WIDTH + 7U) & ~7U)
#define CANVAS_BYTES ((size_t)CANVAS_STRIDE * (HEIGHT / 8U))
#define FRAME_FORMATS (SOLAR_OS_DISPLAY_FORMAT_MONO1_BIT | SOLAR_OS_DISPLAY_FORMAT_INDEX2_BIT | \
                       SOLAR_OS_DISPLAY_FORMAT_INDEX8_BIT | SOLAR_OS_DISPLAY_FORMAT_RGB565_BIT)

#define GPIO_BINDING(key_name) {.key = key_name, .role = key_name, .value_hint = "gpio", \
    .kind = SOLAR_OS_EXPANSION_BINDING_GPIO, .required = true}
static const solar_os_expansion_binding_spec_t specs[] = {
    GPIO_BINDING("d0"), GPIO_BINDING("d1"), GPIO_BINDING("d2"), GPIO_BINDING("d3"),
    GPIO_BINDING("d4"), GPIO_BINDING("d5"), GPIO_BINDING("d6"), GPIO_BINDING("d7"),
    GPIO_BINDING("xcl"), GPIO_BINDING("xstl"), GPIO_BINDING("xle"), GPIO_BINDING("xoe"),
    GPIO_BINDING("ckv"), GPIO_BINDING("spv"), GPIO_BINDING("mode"), GPIO_BINDING("vcom"),
    {.key = "i2c", .kind = SOLAR_OS_EXPANSION_BINDING_I2C_BUS, .value_hint = "bus", .required = true},
    {.key = "power", .role = "power", .kind = SOLAR_OS_EXPANSION_BINDING_GPIO_LINE,
        .value_hint = "gpio|controller:line", .required = true},
    {.key = "vcom-mv", .role = "vcom-mv", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER,
        .value_hint = "-5000..-10", .required = true, .has_value_range = true,
        .min_value = -5000, .max_value = -10},
};

typedef struct {
    epd_e0470a10_t *panel;
    char i2c[SOLAR_OS_EXPANSION_TARGET_MAX];
    solar_os_gpio_line_ref_t power;
    u8g2_t u8g2;
    u8x8_display_info_t info;
    solar_os_board_display_t display;
    SemaphoreHandle_t lock;
    uint8_t *canvas, *frame, *previous;
    epd_e0470a10_mode_t mode;
    int temperature_c;
    esp_err_t refresh_error;
    bool previous_valid, sleeping;
} device_t;

static esp_err_t set_logic_power(void *context, bool enable)
{
    device_t *d = context;
    return solar_os_gpio_line_write(&d->power, enable);
}

static esp_err_t read_register(void *context, uint8_t reg, uint8_t *value)
{
    device_t *d = context;
    return solar_os_i2c_bus_read_reg(d->i2c, 0x62, reg, value, 1);
}

static esp_err_t write_register(void *context, uint8_t reg, uint8_t value)
{
    device_t *d = context;
    return solar_os_i2c_bus_write_reg(d->i2c, 0x62, reg, &value, 1);
}

static void pack_canvas(device_t *d)
{
    // Primary display canvases use set bits for white, matching the other EPD adapters.
    for (unsigned y = 0; y < HEIGHT; ++y) {
        const uint8_t *columns = d->canvas + (size_t)(y / 8U) * CANVAS_STRIDE;
        uint8_t *row = d->frame + (size_t)y * EPD_E0470A10_STRIDE;
        const unsigned bit = 1U << (y & 7U);
        for (unsigned x = 0; x < WIDTH; x += 2U) {
            row[x / 2U] = (columns[x] & bit ? 0xf0 : 0) |
                          (columns[x + 1U] & bit ? 0x0f : 0);
        }
    }
}

static esp_err_t refresh(device_t *d)
{
    if (d->sleeping) return ESP_ERR_INVALID_STATE;
    if (d->refresh_error != ESP_OK) return d->refresh_error;
    if (d->mode == EPD_E0470A10_DU) {
        for (size_t i = 0; i < EPD_E0470A10_FRAME_BYTES; ++i) {
            const uint8_t pair = d->frame[i];
            d->frame[i] = (pair & 0x80U ? 0xf0 : 0) | (pair & 0x08U ? 0x0f : 0);
        }
    }
    if (d->previous_valid && memcmp(d->frame, d->previous, EPD_E0470A10_FRAME_BYTES) == 0) return ESP_OK;
    float sample;
    if (solar_os_sensors_read_temperature(NULL, &sample) == ESP_OK && sample >= -20 && sample <= 60)
        d->temperature_c = (int)(sample + 0.5f);
    const esp_err_t err = epd_e0470a10_refresh(d->panel, d->frame, d->mode, d->temperature_c);
    d->previous_valid = err == ESP_OK;
    d->refresh_error = err;
    if (err == ESP_OK) memcpy(d->previous, d->frame, EPD_E0470A10_FRAME_BYTES);
    else ESP_LOGE(DRIVER, "Refresh failed: %s", esp_err_to_name(err));
    return err;
}

static esp_err_t present(device_t *d)
{
    xSemaphoreTake(d->lock, portMAX_DELAY);
    pack_canvas(d);
    const esp_err_t err = refresh(d);
    xSemaphoreGive(d->lock);
    return err;
}

static esp_err_t power_save(device_t *d, bool sleep)
{
    xSemaphoreTake(d->lock, portMAX_DELAY);
    esp_err_t err = ESP_OK;
    if (sleep) {
        err = epd_e0470a10_shutdown(d->panel);
        d->previous_valid = false;
    }
    if (err == ESP_OK) d->sleeping = sleep;
    xSemaphoreGive(d->lock);
    return err;
}

static uint8_t display_cb(u8x8_t *u8x8, uint8_t message, uint8_t arg, void *ptr)
{
    (void)ptr;
    device_t *d = (void *)((uint8_t *)u8x8 - offsetof(device_t, u8g2) - offsetof(u8g2_t, u8x8));
    switch (message) {
    case U8X8_MSG_DISPLAY_SETUP_MEMORY:
        u8x8_d_helper_display_setup_memory(u8x8, &d->info);
        return 1;
    case U8X8_MSG_DISPLAY_DRAW_TILE:
    case U8X8_MSG_DISPLAY_INIT:
        return 1;
    case U8X8_MSG_DISPLAY_REFRESH:
        return present(d) == ESP_OK;
    case U8X8_MSG_DISPLAY_SET_POWER_SAVE:
        return power_save(d, arg != 0) == ESP_OK;
    default:
        return 0;
    }
}

static uint8_t gray565(uint16_t pixel)
{
    const unsigned r = ((pixel >> 11) & 31U) * 255U / 31U;
    const unsigned g = ((pixel >> 5) & 63U) * 255U / 63U;
    const unsigned b = (pixel & 31U) * 255U / 31U;
    return (uint8_t)(((77U * r + 150U * g + 29U * b) * 15U + 32640U) / 65280U);
}

static uint8_t frame_gray(const solar_os_display_raster_t *frame, const uint8_t *palette,
                          unsigned x, unsigned y)
{
    const uint8_t *row = frame->data + (size_t)y * frame->source_stride;
    switch (frame->format) {
    case SOLAR_OS_DISPLAY_FORMAT_MONO1:
        return (((row[x / 8U] >> (x & 7U)) & 1U) != frame->palette_inverted) ? 0 : 15;
    case SOLAR_OS_DISPLAY_FORMAT_INDEX2: return palette[(row[x / 4U] >> (2U * (x & 3U))) & 3U];
    case SOLAR_OS_DISPLAY_FORMAT_INDEX8: return palette[row[x]];
    case SOLAR_OS_DISPLAY_FORMAT_RGB565: return gray565(((uint16_t)row[x * 2U] << 8U) | row[x * 2U + 1U]);
    default: return 15;
    }
}

static uint8_t quantize(device_t *d, uint8_t gray)
{
    return d->mode == EPD_E0470A10_DU ? (gray < 8 ? 0 : 15) : gray;
}

static void set_pixel(device_t *d, unsigned x, unsigned y, uint8_t gray)
{
    unsigned nx = x, ny = y;
    if (d->u8g2.cb == U8G2_R1) { nx = WIDTH - 1U - y; ny = x; }
    if (d->u8g2.cb == U8G2_R2) { nx = WIDTH - 1U - x; ny = HEIGHT - 1U - y; }
    if (d->u8g2.cb == U8G2_R3) { nx = y; ny = HEIGHT - 1U - x; }
    if (nx >= WIDTH || ny >= HEIGHT) return;
    gray = quantize(d, gray);
    uint8_t *byte = d->frame + (size_t)ny * EPD_E0470A10_STRIDE + nx / 2U;
    if (nx & 1U) *byte = (*byte & 0xf0U) | gray;
    else *byte = (*byte & 0x0fU) | (gray << 4U);
    uint8_t *column = d->canvas + (size_t)(ny / 8U) * CANVAS_STRIDE + nx;
    const uint8_t bit = 1U << (ny & 7U);
    *column = gray >= 8 ? *column | bit : *column & ~bit;
}

static esp_err_t present_frame(solar_os_board_display_t *display, const solar_os_display_raster_t *frame)
{
    device_t *d = display->driver;
    if (!frame || !frame->data || !frame->width || !frame->height ||
        !frame->source_width || !frame->source_height ||
        frame->x + frame->width > u8g2_GetDisplayWidth(&d->u8g2) ||
        frame->y + frame->height > u8g2_GetDisplayHeight(&d->u8g2)) return ESP_ERR_INVALID_ARG;
    size_t min_stride;
    switch (frame->format) {
    case SOLAR_OS_DISPLAY_FORMAT_MONO1: min_stride = (frame->source_width + 7U) / 8U; break;
    case SOLAR_OS_DISPLAY_FORMAT_INDEX2: min_stride = (frame->source_width + 3U) / 4U; break;
    case SOLAR_OS_DISPLAY_FORMAT_INDEX8: min_stride = frame->source_width; break;
    case SOLAR_OS_DISPLAY_FORMAT_RGB565: min_stride = (size_t)frame->source_width * 2U; break;
    default: return ESP_ERR_NOT_SUPPORTED;
    }
    if (frame->source_stride < min_stride || frame->data_size <
        (size_t)(frame->source_height - 1U) * frame->source_stride + min_stride) return ESP_ERR_INVALID_SIZE;
    const bool indexed = frame->format == SOLAR_OS_DISPLAY_FORMAT_INDEX2 ||
                         frame->format == SOLAR_OS_DISPLAY_FORMAT_INDEX8;
    uint8_t palette[256];
    if (indexed) {
        if (!frame->palette_rgb565 || !frame->palette_size || frame->palette_size > 256U ||
            (frame->format == SOLAR_OS_DISPLAY_FORMAT_INDEX2 && frame->palette_size > 4U) ||
            (frame->clear_background && frame->background_index >= frame->palette_size))
            return ESP_ERR_INVALID_ARG;
        for (size_t i = 0; i < frame->palette_size; ++i) palette[i] = gray565(frame->palette_rgb565[i]);
        for (unsigned y = 0; y < frame->source_height; ++y) {
            const uint8_t *row = frame->data + (size_t)y * frame->source_stride;
            for (unsigned x = 0; x < frame->source_width; ++x) {
                unsigned index = frame->format == SOLAR_OS_DISPLAY_FORMAT_INDEX8 ?
                    row[x] : (row[x / 4U] >> (2U * (x & 3U))) & 3U;
                if (index >= frame->palette_size) return ESP_ERR_INVALID_ARG;
            }
        }
    }
    xSemaphoreTake(d->lock, portMAX_DELAY);
    if (frame->clear_background) {
        const uint8_t gray = quantize(d, frame->format == SOLAR_OS_DISPLAY_FORMAT_RGB565 ?
            gray565(frame->background_rgb565) : indexed ? palette[frame->background_index] :
            (((frame->background_index != 0) != frame->palette_inverted) ? 0 : 15));
        memset(d->canvas, gray >= 8 ? 0xff : 0, CANVAS_BYTES);
        memset(d->frame, gray * 17U, EPD_E0470A10_FRAME_BYTES);
    } else if (d->previous_valid) {
        memcpy(d->frame, d->previous, EPD_E0470A10_FRAME_BYTES);
    } else {
        pack_canvas(d);
    }
    for (unsigned y = 0; y < frame->height; ++y) {
        const unsigned sy = (uint32_t)y * frame->source_height / frame->height;
        for (unsigned x = 0; x < frame->width; ++x) {
            const unsigned sx = (uint32_t)x * frame->source_width / frame->width;
            set_pixel(d, frame->x + x, frame->y + y, frame_gray(frame, palette, sx, sy));
        }
    }
    const esp_err_t err = refresh(d);
    xSemaphoreGive(d->lock);
    return err;
}

static esp_err_t runtime_ready(solar_os_board_display_t *display)
{ return display->ready ? ESP_OK : ESP_ERR_INVALID_STATE; }
static esp_err_t set_power_save(solar_os_board_display_t *display, bool sleep)
{ return power_save(display->driver, sleep); }
static esp_err_t resume(solar_os_board_display_t *display)
{ return set_power_save(display, false); }
static void deinit(solar_os_board_display_t *display)
{ (void)set_power_save(display, true); display->ready = false; }
static esp_err_t present_power_state(solar_os_board_display_t *display)
{ return present(display->driver); }
static esp_err_t shutdown(solar_os_board_display_t *display)
{ return set_power_save(display, true); }
static const char *controller_mode(const solar_os_board_display_t *display)
{
    const device_t *d = display->driver;
    switch (__atomic_load_n(&d->mode, __ATOMIC_ACQUIRE)) {
    case EPD_E0470A10_GC16: return "refresh=gc16";
    case EPD_E0470A10_GL16: return "refresh=gl16";
    default: return "refresh=du";
    }
}
static const char *controller_modes(const solar_os_board_display_t *display)
{ (void)display; return "refresh=du|gc16|gl16 retry probe"; }
static esp_err_t set_controller_mode(solar_os_board_display_t *display, const char *mode)
{
    device_t *d = display->driver;
    if (!strcmp(mode, "probe")) {
        xSemaphoreTake(d->lock, portMAX_DELAY);
        // Keep ordinary refreshes inhibited until an explicit retry.
        d->refresh_error = ESP_ERR_INVALID_STATE;
        d->previous_valid = false;
        const esp_err_t err = epd_e0470a10_probe_input(d->panel);
        xSemaphoreGive(d->lock);
        return err;
    }
    if (!strcmp(mode, "retry")) {
        xSemaphoreTake(d->lock, portMAX_DELAY);
        d->refresh_error = ESP_OK;
        d->previous_valid = false;
        xSemaphoreGive(d->lock);
        return ESP_OK;
    }
    epd_e0470a10_mode_t selected;
    if (!strcmp(mode, "refresh=du")) selected = EPD_E0470A10_DU;
    else if (!strcmp(mode, "refresh=gc16")) selected = EPD_E0470A10_GC16;
    else if (!strcmp(mode, "refresh=gl16")) selected = EPD_E0470A10_GL16;
    else return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(d->lock, portMAX_DELAY);
    __atomic_store_n(&d->mode, selected, __ATOMIC_RELEASE);
    d->previous_valid = false;
    xSemaphoreGive(d->lock);
    return ESP_OK;
}
static bool prefers_mono(const solar_os_board_display_t *display)
{
    const device_t *d = display->driver;
    return __atomic_load_n(&d->mode, __ATOMIC_ACQUIRE) == EPD_E0470A10_DU;
}

static const solar_os_board_display_ops_t ops = {
    .runtime_ready = runtime_ready, .resume = resume, .deinit = deinit,
    .set_power_save = set_power_save, .present_frame = present_frame,
    .present_power_state = present_power_state, .shutdown = shutdown,
    .controller_mode = controller_mode, .controller_mode_values = controller_modes,
    .set_controller_mode = set_controller_mode, .prefers_mono = prefers_mono,
};

static void free_device(device_t *d)
{
    if (d->lock) vSemaphoreDelete(d->lock);
    solar_os_memory_free(d->canvas);
    solar_os_memory_free(d->frame);
    solar_os_memory_free(d->previous);
    solar_os_memory_free(d);
}

static esp_err_t attach(void *user, const char *name, const solar_os_expansion_binding_t *bindings,
                        size_t count, void **instance)
{
    (void)user;
    if (!solar_os_display_target_is_board_primary(name)) return ESP_ERR_INVALID_ARG;
    device_t *d = solar_os_memory_calloc(1, sizeof(*d), SOLAR_OS_MEMORY_INTERNAL_CRITICAL, "e0470a10.device");
    if (!d) return ESP_ERR_NO_MEM;
    epd_e0470a10_config_t config = {.context = d, .logic_power = set_logic_power,
        .read_register = read_register, .write_register = write_register};
    d->temperature_c = 25;
    for (size_t i = 0; i < count; ++i) {
        const solar_os_expansion_binding_t *b = &bindings[i];
        for (size_t bit = 0; bit < 8; ++bit) {
            if (!strcmp(b->role, specs[bit].role)) config.data[bit] = b->value;
        }
        if (!strcmp(b->role, "xcl")) config.xcl = b->value;
        else if (!strcmp(b->role, "xstl")) config.xstl = b->value;
        else if (!strcmp(b->role, "xle")) config.xle = b->value;
        else if (!strcmp(b->role, "xoe")) config.xoe = b->value;
        else if (!strcmp(b->role, "ckv")) config.ckv = b->value;
        else if (!strcmp(b->role, "spv")) config.spv = b->value;
        else if (!strcmp(b->role, "mode")) config.mode = b->value;
        else if (!strcmp(b->role, "vcom")) config.vcom_enable = b->value;
        else if (!strcmp(b->role, "vcom-mv")) config.vcom_mv = b->value;
        else if (b->kind == SOLAR_OS_EXPANSION_BINDING_I2C_BUS) strlcpy(d->i2c, b->target, sizeof(d->i2c));
        else if (!strcmp(b->role, "power")) {
            strlcpy(d->power.controller, b->target, sizeof(d->power.controller));
            d->power.line = b->value;
        }
    }
    d->canvas = solar_os_memory_alloc(CANVAS_BYTES, SOLAR_OS_MEMORY_EXTERNAL_REQUIRED, "e0470a10.canvas");
    d->frame = solar_os_memory_alloc(EPD_E0470A10_FRAME_BYTES, SOLAR_OS_MEMORY_EXTERNAL_REQUIRED, "e0470a10.frame");
    d->previous = solar_os_memory_alloc(EPD_E0470A10_FRAME_BYTES, SOLAR_OS_MEMORY_EXTERNAL_REQUIRED, "e0470a10.previous");
    d->lock = xSemaphoreCreateMutex();
    if (!d->canvas || !d->frame || !d->previous || !d->lock) { free_device(d); return ESP_ERR_NO_MEM; }
    memset(d->canvas, 0xff, CANVAS_BYTES);
    esp_err_t err = epd_e0470a10_create(&config, &d->panel);
    if (err == ESP_OK) {
        d->info = (u8x8_display_info_t){.tile_width = CANVAS_STRIDE / 8U, .tile_height = HEIGHT / 8U,
            .pixel_width = WIDTH, .pixel_height = HEIGHT};
        u8g2_SetupDisplay(&d->u8g2, display_cb, u8x8_dummy_cb, u8x8_dummy_cb, u8x8_dummy_cb);
        u8g2_SetupBuffer(&d->u8g2, d->canvas, HEIGHT / 8U, u8g2_ll_hvline_vertical_top_lsb,
                         SOLAR_OS_BOARD_DISPLAY_U8G2_ROTATION);
        d->display = (solar_os_board_display_t){
            .ops = &ops, .driver = d, .driver_name = DRIVER, .controller = "E0470A10-AF-CF",
            .u8g2 = &d->u8g2, .width = WIDTH, .height = HEIGHT, .ready = true, .epaper = true,
            .frame_formats = FRAME_FORMATS, .preferred_stream_fps = 1,
        };
        err = solar_os_board_display_register_primary(&d->display);
    }
    if (err != ESP_OK) {
        (void)epd_e0470a10_destroy(d->panel);
        free_device(d);
        return err;
    }
    *instance = d;
    return ESP_OK;
}

const solar_os_expansion_driver_t solar_os_e0470a10_expansion_driver = {
    .name = DRIVER, .summary = "E0470A10 684x1216 16-gray parallel e-paper",
    .category = SOLAR_OS_EXPANSION_CATEGORY_DISPLAY,
    .required_capabilities = SOLAR_OS_BOARD_CAP_GFX | SOLAR_OS_BOARD_CAP_PSRAM |
        SOLAR_OS_BOARD_CAP_EXPANSION_GPIO | SOLAR_OS_BOARD_CAP_EXPANSION_I2C,
    .early = true, .board_only = true,
    .binding_specs = specs, .binding_spec_count = sizeof(specs) / sizeof(*specs),
    .attach_with_user = attach,
};
