#include "esp_check.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_rgb.h"
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "pwm_port.h"
#include "solar_os_board.h"
#include "solar_os_board_display.h"
#include "solar_os_display.h"
#include "solar_os_expansion.h"
#include "solar_os_rgb_panel_buffer.h"

#define WIDTH SOLAR_OS_BOARD_DISPLAY_NATIVE_WIDTH
#define HEIGHT SOLAR_OS_BOARD_DISPLAY_NATIVE_HEIGHT
#define BOUNCE_ROWS 8U
#define STREAM_FPS 20U

_Static_assert(WIDTH % 8U == 0 && HEIGHT % BOUNCE_ROWS == 0,
               "Parallel RGB panels require full u8g2 tiles and DMA bounce bands");

typedef struct {
    esp_lcd_panel_handle_t panel;
    solar_os_rgb_panel_buffer_t image;
    u8g2_t u8g2;
    SemaphoreHandle_t mutex;
    uint16_t foreground;
    uint16_t background;
    uint8_t brightness;
} parallel_rgb_t;

static const char *TAG = "parallel-rgb";
static parallel_rgb_t panel;
static solar_os_board_display_t primary;
static StaticSemaphore_t mutex_storage;
static EXT_RAM_BSS_ATTR uint8_t mono_buffer[WIDTH * HEIGHT / 8U];

static const u8x8_display_info_t display_info = {
    .tile_width = WIDTH / 8U,
    .tile_height = HEIGHT / 8U,
    .pixel_width = WIDTH,
    .pixel_height = HEIGHT,
};

static esp_err_t set_backlight(uint8_t brightness)
{
    const gpio_num_t pin = SOLAR_OS_BOARD_PIN_LCD_BL;
    if (brightness == 0 || brightness == 100) {
        /* Drive a steady level at the endpoints, including during light sleep. */
        const esp_err_t err = pwm_port_stop(pin);
        if (err != ESP_OK && err != ESP_ERR_NOT_FOUND) return err;
        const bool active = brightness == 100;
        ESP_RETURN_ON_ERROR(gpio_set_level(pin, active == SOLAR_OS_BOARD_LCD_BACKLIGHT_ACTIVE_LEVEL),
                            TAG, "backlight level failed");
        ESP_RETURN_ON_ERROR(gpio_set_direction(pin, GPIO_MODE_OUTPUT), TAG, "backlight output failed");
        return gpio_sleep_sel_dis(pin);
    }
    const uint8_t duty = SOLAR_OS_BOARD_LCD_BACKLIGHT_ACTIVE_LEVEL
        ? brightness : 100U - brightness;
    return pwm_port_set(pin, SOLAR_OS_BOARD_LCD_BACKLIGHT_PWM_FREQ_HZ, duty);
}

static esp_err_t stop_scanout(parallel_rgb_t *device)
{
    if (!device->panel) return ESP_OK;
    const esp_err_t err = esp_lcd_panel_del(device->panel);
    if (err == ESP_OK) {
        device->panel = NULL;
        device->image.pixels = NULL;
    }
    return err;
}

static esp_err_t start_scanout(parallel_rgb_t *device)
{
    const esp_lcd_rgb_panel_config_t config = {
        .clk_src = LCD_CLK_SRC_DEFAULT,
        .timings = {
            .pclk_hz = SOLAR_OS_BOARD_LCD_PCLK_HZ,
            .h_res = WIDTH,
            .v_res = HEIGHT,
            .hsync_front_porch = SOLAR_OS_BOARD_LCD_HSYNC_FRONT_PORCH,
            .hsync_pulse_width = SOLAR_OS_BOARD_LCD_HSYNC_PULSE_WIDTH,
            .hsync_back_porch = SOLAR_OS_BOARD_LCD_HSYNC_BACK_PORCH,
            .vsync_front_porch = SOLAR_OS_BOARD_LCD_VSYNC_FRONT_PORCH,
            .vsync_pulse_width = SOLAR_OS_BOARD_LCD_VSYNC_PULSE_WIDTH,
            .vsync_back_porch = SOLAR_OS_BOARD_LCD_VSYNC_BACK_PORCH,
            .flags.hsync_idle_low = SOLAR_OS_BOARD_LCD_HSYNC_IDLE_LOW,
            .flags.vsync_idle_low = SOLAR_OS_BOARD_LCD_VSYNC_IDLE_LOW,
            .flags.pclk_active_neg = SOLAR_OS_BOARD_LCD_PCLK_ACTIVE_NEG,
        },
        .data_width = 16,
        .num_fbs = 1,
        /* DMA reads from two internal bands while the driver refills them from PSRAM. */
        .bounce_buffer_size_px = WIDTH * BOUNCE_ROWS,
        .hsync_gpio_num = SOLAR_OS_BOARD_PIN_LCD_HSYNC,
        .vsync_gpio_num = SOLAR_OS_BOARD_PIN_LCD_VSYNC,
        .de_gpio_num = SOLAR_OS_BOARD_PIN_LCD_DE,
        .pclk_gpio_num = SOLAR_OS_BOARD_PIN_LCD_PCLK,
        .disp_gpio_num = GPIO_NUM_NC,
        .data_gpio_nums = SOLAR_OS_BOARD_LCD_RGB_DATA_PINS,
        .flags.fb_in_psram = true,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_rgb_panel(&config, &device->panel), TAG, "panel allocation failed");
    void *framebuffer = NULL;
    esp_err_t err = esp_lcd_rgb_panel_get_frame_buffer(device->panel, 1, &framebuffer);
    if (err == ESP_OK) {
        device->image = (solar_os_rgb_panel_buffer_t){
            .pixels = framebuffer, .width = WIDTH, .height = HEIGHT, .little_endian = true,
        };
        solar_os_rgb_panel_clear(&device->image, device->background);
        err = esp_lcd_panel_init(device->panel);
    }
    if (err != ESP_OK) (void)stop_scanout(device);
    return err;
}

static esp_err_t set_sleeping(parallel_rgb_t *device, bool sleeping)
{
    xSemaphoreTake(device->mutex, portMAX_DELAY);
    esp_err_t err;
    if (sleeping) {
        err = set_backlight(0);
        /* Deleting scanout releases the LCD's no-light-sleep lock. */
        if (err == ESP_OK) {
            err = stop_scanout(device);
            if (err != ESP_OK) (void)set_backlight(device->brightness);
        }
    } else {
        err = device->panel ? ESP_OK : start_scanout(device);
        if (err == ESP_OK) err = set_backlight(device->brightness);
    }
    xSemaphoreGive(device->mutex);
    return err;
}

static uint8_t display_callback(u8x8_t *u8x8, uint8_t message, uint8_t arg, void *data)
{
    switch (message) {
    case U8X8_MSG_DISPLAY_SETUP_MEMORY:
        u8x8_d_helper_display_setup_memory(u8x8, &display_info);
        return 1;
    case U8X8_MSG_DISPLAY_INIT:
    case U8X8_MSG_DISPLAY_REFRESH:
        return 1;
    case U8X8_MSG_DISPLAY_SET_POWER_SAVE:
        return set_sleeping(&panel, arg != 0) == ESP_OK;
    case U8X8_MSG_DISPLAY_DRAW_TILE:
        break;
    default:
        return 0;
    }

    const u8x8_tile_t *tile = data;
    if (!tile || !tile->tile_ptr || tile->x_pos + tile->cnt > WIDTH / 8U ||
        tile->y_pos >= HEIGHT / 8U) return 0;
    xSemaphoreTake(panel.mutex, portMAX_DELAY);
    if (panel.image.pixels) {
        for (unsigned y = 0; y < 8U; ++y) {
            for (unsigned x = 0; x < tile->cnt * 8U; ++x) {
                const uint16_t color = tile->tile_ptr[x] & (1U << y)
                    ? panel.background : panel.foreground;
                solar_os_rgb_panel_put(&panel.image, tile->x_pos * 8U + x,
                                       tile->y_pos * 8U + y, color);
            }
        }
    }
    xSemaphoreGive(panel.mutex);
    return 1;
}

static esp_err_t runtime_ready(solar_os_board_display_t *display)
{
    return display->ready ? ESP_OK : ESP_ERR_INVALID_STATE;
}

static esp_err_t resume(solar_os_board_display_t *display)
{
    return set_sleeping(display->driver, false);
}

static esp_err_t power_save(solar_os_board_display_t *display, bool enabled)
{
    return set_sleeping(display->driver, enabled);
}

static bool brightness_supported(const solar_os_board_display_t *display)
{
    return display->ready;
}

static esp_err_t get_brightness(const solar_os_board_display_t *display, uint8_t *percent)
{
    parallel_rgb_t *device = display->driver;
    xSemaphoreTake(device->mutex, portMAX_DELAY);
    *percent = device->brightness;
    xSemaphoreGive(device->mutex);
    return ESP_OK;
}

static esp_err_t set_brightness(solar_os_board_display_t *display, uint8_t percent)
{
    if (percent > 100) return ESP_ERR_INVALID_ARG;
    parallel_rgb_t *device = display->driver;
    xSemaphoreTake(device->mutex, portMAX_DELAY);
    const esp_err_t err = device->panel ? set_backlight(percent) : ESP_OK;
    if (err == ESP_OK) device->brightness = percent;
    xSemaphoreGive(device->mutex);
    return err;
}

static uint16_t rgb565(uint32_t rgb)
{
    return ((rgb >> 8) & 0xf800U) | ((rgb >> 5) & 0x07e0U) | ((rgb >> 3) & 0x001fU);
}

static esp_err_t set_colors(solar_os_board_display_t *display, uint32_t fg, uint32_t bg)
{
    parallel_rgb_t *device = display->driver;
    xSemaphoreTake(device->mutex, portMAX_DELAY);
    device->foreground = rgb565(fg);
    device->background = rgb565(bg);
    xSemaphoreGive(device->mutex);
    return ESP_OK;
}

static esp_err_t present_frame(solar_os_board_display_t *display, const solar_os_display_raster_t *frame)
{
    parallel_rgb_t *device = display->driver;
    const u8g2_cb_t *callback = device->u8g2.cb;
    solar_os_display_rotation_t rotation = SOLAR_OS_DISPLAY_ROTATION_0;
    if (callback == U8G2_R1) rotation = SOLAR_OS_DISPLAY_ROTATION_90;
    if (callback == U8G2_R2) rotation = SOLAR_OS_DISPLAY_ROTATION_180;
    if (callback == U8G2_R3) rotation = SOLAR_OS_DISPLAY_ROTATION_270;
    xSemaphoreTake(device->mutex, portMAX_DELAY);
    const esp_err_t err = device->panel
        ? solar_os_rgb_panel_frame(&device->image, frame, rotation) : ESP_ERR_INVALID_STATE;
    xSemaphoreGive(device->mutex);
    return err;
}

static esp_err_t present_surface(solar_os_board_display_t *display, const solar_os_display_surface_t *surface)
{
    parallel_rgb_t *device = display->driver;
    xSemaphoreTake(device->mutex, portMAX_DELAY);
    const esp_err_t err = device->panel
        ? solar_os_rgb_panel_surface(&device->image, surface) : ESP_ERR_INVALID_STATE;
    xSemaphoreGive(device->mutex);
    return err;
}

static const solar_os_board_display_ops_t ops = {
    .runtime_ready = runtime_ready,
    .resume = resume,
    .set_power_save = power_save,
    .brightness_supported = brightness_supported,
    .get_brightness = get_brightness,
    .set_brightness = set_brightness,
    .set_colors = set_colors,
    .present_frame = present_frame,
    .present_surface = present_surface,
};

static esp_err_t attach(const char *name, const solar_os_expansion_binding_t *bindings, size_t count)
{
    (void)bindings;
    if (!solar_os_display_target_is_board_primary(name) || count) return ESP_ERR_INVALID_ARG;
    if (primary.ready) return ESP_ERR_INVALID_STATE;

    panel.mutex = xSemaphoreCreateMutexStatic(&mutex_storage);
    panel.foreground = 0;
    panel.background = UINT16_MAX;
    panel.brightness = 100;
    ESP_RETURN_ON_ERROR(set_backlight(0), TAG, "backlight setup failed");

    u8g2_SetupDisplay(&panel.u8g2, display_callback, u8x8_cad_empty, u8x8_dummy_cb, u8x8_dummy_cb);
    u8g2_SetupBuffer(&panel.u8g2, mono_buffer, HEIGHT / 8U,
                     u8g2_ll_hvline_vertical_top_lsb, SOLAR_OS_BOARD_DISPLAY_U8G2_ROTATION);
    u8g2_ClearBuffer(&panel.u8g2);

    esp_err_t err = set_sleeping(&panel, false);
    if (err != ESP_OK) {
        (void)set_sleeping(&panel, true);
        return err;
    }
    primary = (solar_os_board_display_t){
        .ops = &ops, .driver = &panel, .driver_name = SOLAR_OS_BOARD_DISPLAY_DRIVER_NAME,
        .u8g2 = &panel.u8g2, .controller = SOLAR_OS_BOARD_DISPLAY_CONTROLLER,
        .width = WIDTH, .height = HEIGHT, .ready = true,
        .surface_formats = SOLAR_OS_DISPLAY_FORMAT_INDEX8_BIT,
        .frame_formats = SOLAR_OS_DISPLAY_FORMAT_INDEX2_BIT | SOLAR_OS_DISPLAY_FORMAT_INDEX8_BIT |
                         SOLAR_OS_DISPLAY_FORMAT_RGB565_BIT,
        .preferred_stream_fps = STREAM_FPS,
        .max_stream_pixels_per_second = WIDTH * HEIGHT * STREAM_FPS,
    };
    err = solar_os_board_display_register_primary(&primary);
    if (err != ESP_OK) {
        primary.ready = false;
        (void)set_sleeping(&panel, true);
    }
    return err;
}

const solar_os_expansion_driver_t solar_os_parallel_rgb_expansion_driver = {
    .name = "parallel-rgb",
    .category = SOLAR_OS_EXPANSION_CATEGORY_DISPLAY,
    .summary = "Board-wired RGB565 LCD",
    .required_capabilities = SOLAR_OS_BOARD_CAP_GFX | SOLAR_OS_BOARD_CAP_PSRAM,
    .board_only = true,
    .early = true,
    .attach = attach,
};
