#include <string.h>

#include "est900_lcd.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "solar_os_board.h"
#include "solar_os_board_display.h"
#include "solar_os_expansion.h"

#define WIDTH SOLAR_OS_BOARD_DISPLAY_WIDTH
#define HEIGHT SOLAR_OS_BOARD_DISPLAY_HEIGHT

static u8g2_t u8g2;
static uint8_t draw_buffer[WIDTH * HEIGHT / 8U];
static uint8_t raster_buffer[sizeof(draw_buffer)];
static StaticSemaphore_t scanout_lock_storage;
static SemaphoreHandle_t scanout_lock;
static bool power_save;
static bool backlight;

static const u8x8_display_info_t display_info = {
    .tile_width = WIDTH / 8U,
    .tile_height = HEIGHT / 8U,
    .pixel_width = WIDTH,
    .pixel_height = HEIGHT,
};

static esp_err_t set_power_save(solar_os_board_display_t *display, bool enabled)
{
    (void)display;
    xSemaphoreTake(scanout_lock, portMAX_DELAY);
    power_save = enabled;
    solar_os_est900_lcd_enable(!enabled);
    const esp_err_t err = solar_os_est900_lcd_backlight(backlight && !enabled);
    xSemaphoreGive(scanout_lock);
    return err;
}

static uint8_t display_cb(u8x8_t *u8x8, uint8_t message, uint8_t value, void *tile)
{
    (void)tile;
    switch (message) {
    case U8X8_MSG_DISPLAY_SETUP_MEMORY:
        u8x8_d_helper_display_setup_memory(u8x8, &display_info);
        return 1;
    case U8X8_MSG_DISPLAY_INIT:
    case U8X8_MSG_DISPLAY_DRAW_TILE:
        return 1;
    case U8X8_MSG_DISPLAY_REFRESH:
        xSemaphoreTake(scanout_lock, portMAX_DELAY);
        memcpy(raster_buffer, draw_buffer, sizeof(raster_buffer));
        solar_os_est900_lcd_write_frame(raster_buffer);
        xSemaphoreGive(scanout_lock);
        return 1;
    case U8X8_MSG_DISPLAY_SET_POWER_SAVE:
        return set_power_save(NULL, value != 0) == ESP_OK;
    default:
        return 0;
    }
}

static esp_err_t present_frame(solar_os_board_display_t *display,
                               const solar_os_display_raster_t *frame)
{
    if (frame == NULL || frame->data == NULL || !frame->source_width ||
        !frame->source_height || !frame->width || !frame->height ||
        frame->source_stride < (frame->source_width + 7U) / 8U ||
        frame->data_size < (size_t)frame->source_stride * frame->source_height ||
        frame->background_index > 1U) return ESP_ERR_INVALID_ARG;
    if (frame->format != SOLAR_OS_DISPLAY_FORMAT_MONO1) return ESP_ERR_NOT_SUPPORTED;

    u8g2_t canvas = *display->u8g2;
    if ((uint32_t)frame->x + frame->width > u8g2_GetDisplayWidth(&canvas) ||
        (uint32_t)frame->y + frame->height > u8g2_GetDisplayHeight(&canvas)) return ESP_ERR_INVALID_SIZE;
    canvas.tile_buf_ptr = raster_buffer;
    u8g2_SetMaxClipWindow(&canvas);
    xSemaphoreTake(scanout_lock, portMAX_DELAY);
    if (frame->clear_background) {
        const bool dark = (frame->background_index != 0) ^ frame->palette_inverted;
        memset(raster_buffer, dark ? 0 : 0xff, sizeof(raster_buffer));
    }
    for (uint16_t y = 0; y < frame->height; ++y) {
        const unsigned sy = (uint32_t)y * frame->source_height / frame->height;
        const uint8_t *row = frame->data + (size_t)sy * frame->source_stride;
        for (uint16_t x = 0; x < frame->width; ++x) {
            const unsigned sx = (uint32_t)x * frame->source_width / frame->width;
            const bool dark = ((row[sx / 8U] >> (sx % 8U)) & 1U) ^ frame->palette_inverted;
            u8g2_SetDrawColor(&canvas, !dark);
            u8g2_DrawPixel(&canvas, frame->x + x, frame->y + y);
        }
    }
    solar_os_est900_lcd_write_frame(raster_buffer);
    xSemaphoreGive(scanout_lock);
    return ESP_OK;
}

static esp_err_t present_mono(solar_os_board_display_t *display, const uint8_t *bitmap,
                              size_t size, uint16_t x, uint16_t y, uint16_t width,
                              uint16_t height, uint16_t stride, bool inverted)
{
    const solar_os_display_raster_t frame = {
        .data = bitmap, .data_size = size, .source_width = width, .source_height = height,
        .source_stride = stride, .x = x, .y = y, .width = width, .height = height,
        .format = SOLAR_OS_DISPLAY_FORMAT_MONO1, .palette_inverted = inverted,
        .clear_background = true,
    };
    return present_frame(display, &frame);
}

static esp_err_t ready(solar_os_board_display_t *display)
{
    return display->ready ? ESP_OK : ESP_ERR_INVALID_STATE;
}

static void deinit(solar_os_board_display_t *display)
{
    (void)set_power_save(display, true);
    display->ready = false;
}

static bool prefers_mono(const solar_os_board_display_t *display)
{
    (void)display;
    return true;
}

static esp_err_t set_brightness(solar_os_board_display_t *display, uint8_t percent)
{
    if (!display->ready) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(scanout_lock, portMAX_DELAY);
    const esp_err_t err = solar_os_est900_lcd_backlight(percent != 0 && !power_save);
    if (err == ESP_OK) backlight = percent != 0;
    xSemaphoreGive(scanout_lock);
    return err;
}

static esp_err_t get_brightness(const solar_os_board_display_t *display, uint8_t *percent)
{
    if (!display->ready) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(scanout_lock, portMAX_DELAY);
    *percent = backlight ? 100 : 0;
    xSemaphoreGive(scanout_lock);
    return ESP_OK;
}

static const solar_os_board_display_ops_t ops = {
    .runtime_ready = ready,
    .resume = ready,
    .deinit = deinit,
    .set_power_save = set_power_save,
    .brightness_supported = prefers_mono,
    .get_brightness = get_brightness,
    .set_brightness = set_brightness,
    .present_mono_xbm = present_mono,
    .present_frame = present_frame,
    .prefers_mono = prefers_mono,
};

static solar_os_board_display_t panel = {
    .ops = &ops,
    .driver = &u8g2,
    .driver_name = "est900-lcd",
    .u8g2 = &u8g2,
    .controller = SOLAR_OS_BOARD_DISPLAY_CONTROLLER,
    .width = WIDTH,
    .height = HEIGHT,
    .frame_formats = SOLAR_OS_DISPLAY_FORMAT_MONO1_BIT,
    .preferred_stream_fps = 20,
};

static esp_err_t attach(const char *name, const solar_os_expansion_binding_t *bindings,
                        size_t count)
{
    (void)name;
    (void)bindings;
    if (count != 0) return ESP_ERR_INVALID_ARG;
    if (scanout_lock == NULL) scanout_lock = xSemaphoreCreateMutexStatic(&scanout_lock_storage);
    if (scanout_lock == NULL) return ESP_ERR_NO_MEM;
    memset(draw_buffer, 0xff, sizeof(draw_buffer));
    memset(raster_buffer, 0xff, sizeof(raster_buffer));
    esp_err_t err = solar_os_est900_lcd_init(draw_buffer);
    if (err != ESP_OK) return err;
    u8g2_SetupDisplay(&u8g2, display_cb, u8x8_cad_empty, u8x8_dummy_cb, u8x8_dummy_cb);
    u8g2_SetupBuffer(&u8g2, draw_buffer, HEIGHT / 8U, u8g2_ll_hvline_vertical_top_lsb, U8G2_R0);
    panel.ready = true;
    err = solar_os_board_display_register_primary(&panel);
    if (err != ESP_OK) deinit(&panel);
    return err;
}

const solar_os_expansion_driver_t solar_os_est900_lcd_expansion_driver = {
    .name = "est900-lcd",
    .category = SOLAR_OS_EXPANSION_CATEGORY_DISPLAY,
    .summary = "EST900 integrated parallel monochrome LCD",
    .board_only = true,
    .early = true,
    .required_capabilities = SOLAR_OS_BOARD_CAP_DISPLAY | SOLAR_OS_BOARD_CAP_GFX,
    .attach = attach,
};
