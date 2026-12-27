#include "solar_os_tft_display.h"

#include <string.h>
#include <stdatomic.h>

#include "esp_check.h"
#include "esp_heap_caps.h"
#include "solar_os_board_display.h"
#include "solar_os_display.h"
#include "tft_ili9341.h"

#ifndef SOLAR_OS_BOARD_DISPLAY_SPI_CLOCK_HZ
#define SOLAR_OS_BOARD_DISPLAY_SPI_CLOCK_HZ 40000000U
#endif

/* Per-controller defaults preserve exact current behavior for boards that
 * do not (yet) declare these in their manifest [defines]; freenove and
 * odroid_go both already declare values that match these defaults. A board
 * whose panel needs different native dimensions, MADCTL, rotation, or a
 * GRAM window offset (e.g. a glass module smaller than the controller's
 * addressable RAM) can override any of them from its manifest. */
#ifndef SOLAR_OS_BOARD_LCD_BACKLIGHT_PULSE_STEPS
#define SOLAR_OS_BOARD_LCD_BACKLIGHT_PULSE_STEPS 0U
#endif
#ifndef SOLAR_OS_BOARD_LCD_BACKLIGHT_STEP_PERCENT
#define SOLAR_OS_BOARD_LCD_BACKLIGHT_STEP_PERCENT 0U
#endif
#ifndef SOLAR_OS_BOARD_DISPLAY_COL_OFFSET
#define SOLAR_OS_BOARD_DISPLAY_COL_OFFSET 0U
#endif
#ifndef SOLAR_OS_BOARD_DISPLAY_ROW_OFFSET
#define SOLAR_OS_BOARD_DISPLAY_ROW_OFFSET 0U
#endif
/* Level that enables the display power rail; a board with an active-low
 * rail overrides this from its manifest. */
#ifndef SOLAR_OS_BOARD_LCD_POWER_ACTIVE_LEVEL
#define SOLAR_OS_BOARD_LCD_POWER_ACTIVE_LEVEL 1
#endif

typedef struct tft_device {
    bool active;
    bool primary;
    char name[SOLAR_OS_EXPANSION_DEVICE_NAME_MAX];
    char spi_bus[SOLAR_OS_EXPANSION_TARGET_MAX];
    tft_ili9341_t driver;
    solar_os_board_display_t display;
    struct tft_device *next;
} tft_device_t;

static tft_device_t *devices;
static atomic_flag tft_operation_running = ATOMIC_FLAG_INIT;

typedef struct {
    uint32_t clock_hz;
    uint8_t rotation;
    bool bgr;
    bool invert;
} tft_options_t;

static bool role_is(const solar_os_expansion_binding_t *binding, const char *role)
{
    return binding != NULL && strcmp(binding->role, role) == 0;
}

static esp_err_t parse_bindings(const solar_os_expansion_binding_t *bindings,
                                size_t count,
                                char *spi_bus,
                                int *cs,
                                int *dc,
                                int *reset,
                                int *backlight,
                                int *power,
                                bool *backlight_active_high,
                                bool *backlight_pwm,
                                tft_options_t *options)
{
    bool have_spi = false;
    bool have_cs = false;
    spi_bus[0] = '\0';
    *cs = -1;
    *dc = -1;
    *reset = -1;
    *backlight = -1;
    *power = -1;
    *backlight_active_high = true;
    *backlight_pwm = false;
    for (size_t i = 0; i < count; i++) {
        const solar_os_expansion_binding_t *binding = &bindings[i];
        if (binding->kind == SOLAR_OS_EXPANSION_BINDING_SPI_BUS && !have_spi) {
            strlcpy(spi_bus, binding->target, SOLAR_OS_EXPANSION_TARGET_MAX);
            have_spi = true;
        } else if (binding->kind == SOLAR_OS_EXPANSION_BINDING_SPI_CS && !have_cs) {
            *cs = binding->value;
            have_cs = true;
            if (binding->target[0] != '\0') {
                if (have_spi && strcmp(spi_bus, binding->target) != 0) {
                    return ESP_ERR_INVALID_ARG;
                }
                strlcpy(spi_bus, binding->target, SOLAR_OS_EXPANSION_TARGET_MAX);
                have_spi = true;
            }
        } else if (binding->kind == SOLAR_OS_EXPANSION_BINDING_GPIO &&
                   role_is(binding, "dc") && *dc < 0) {
            *dc = binding->value;
        } else if (binding->kind == SOLAR_OS_EXPANSION_BINDING_GPIO &&
                   role_is(binding, "reset") && *reset < 0) {
            *reset = binding->value;
        } else if (binding->kind == SOLAR_OS_EXPANSION_BINDING_GPIO &&
                   role_is(binding, "bl") && *backlight < 0) {
            *backlight = binding->value;
        } else if (binding->kind == SOLAR_OS_EXPANSION_BINDING_GPIO &&
                   role_is(binding, "power") && *power < 0) {
            *power = binding->value;
        } else if (binding->kind == SOLAR_OS_EXPANSION_BINDING_PARAMETER &&
                   role_is(binding, "active")) {
            *backlight_active_high = binding->value != 0;
        } else if (binding->kind == SOLAR_OS_EXPANSION_BINDING_PARAMETER &&
                   role_is(binding, "pwm")) {
            *backlight_pwm = binding->value != 0;
        } else if (options != NULL &&
                   binding->kind == SOLAR_OS_EXPANSION_BINDING_PARAMETER &&
                   role_is(binding, "clock") &&
                   binding->value >= 100 && binding->value <= 40000) {
            options->clock_hz = (uint32_t)binding->value * 1000U;
        } else if (options != NULL &&
                   binding->kind == SOLAR_OS_EXPANSION_BINDING_PARAMETER &&
                   role_is(binding, "rotation") &&
                   binding->value >= 0 && binding->value <= 3) {
            options->rotation = (uint8_t)binding->value;
        } else if (options != NULL &&
                   binding->kind == SOLAR_OS_EXPANSION_BINDING_PARAMETER &&
                   role_is(binding, "bgr") &&
                   (binding->value == 0 || binding->value == 1)) {
            options->bgr = binding->value != 0;
        } else if (options != NULL &&
                   binding->kind == SOLAR_OS_EXPANSION_BINDING_PARAMETER &&
                   role_is(binding, "invert") &&
                   (binding->value == 0 || binding->value == 1)) {
            options->invert = binding->value != 0;
        } else {
            return ESP_ERR_INVALID_ARG;
        }
    }
    return have_spi && have_cs && *dc >= 0 ? ESP_OK : ESP_ERR_INVALID_ARG;
}

static esp_err_t runtime_ready(solar_os_board_display_t *display)
{
    return display != NULL && display->driver != NULL ? ESP_OK : ESP_ERR_INVALID_STATE;
}

static esp_err_t resume(solar_os_board_display_t *display)
{
    const esp_err_t ret = display != NULL && display->driver != NULL ?
        tft_ili9341_resume(display->driver) : ESP_ERR_INVALID_STATE;
    if (display != NULL) {
        display->ready = ret == ESP_OK;
    }
    return ret;
}

static void deinit(solar_os_board_display_t *display)
{
    if (display != NULL && display->driver != NULL) {
        tft_ili9341_deinit(display->driver);
        display->ready = false;
    }
}

static bool brightness_supported(const solar_os_board_display_t *display)
{
    const tft_ili9341_t *driver = display != NULL ? display->driver : NULL;
    return driver != NULL && driver->config.backlight_pin >= 0;
}

static esp_err_t get_brightness(const solar_os_board_display_t *display, uint8_t *percent)
{
    return display != NULL ? tft_ili9341_get_backlight(display->driver, percent) :
        ESP_ERR_INVALID_STATE;
}

static esp_err_t set_brightness(solar_os_board_display_t *display, uint8_t percent)
{
    return display != NULL ? tft_ili9341_set_backlight(display->driver, percent) :
        ESP_ERR_INVALID_STATE;
}

static esp_err_t set_colors(solar_os_board_display_t *display,
                            uint32_t foreground,
                            uint32_t background)
{
    return display != NULL ?
        tft_ili9341_set_colors(display->driver, foreground, background) :
        ESP_ERR_INVALID_STATE;
}

static esp_err_t present_surface(solar_os_board_display_t *display,
                                 const solar_os_display_surface_t *surface)
{
    return display != NULL ?
        tft_ili9341_present_surface(display->driver, surface) :
        ESP_ERR_INVALID_STATE;
}

static esp_err_t present_auxiliary_surface(
    void *context,
    const solar_os_display_surface_t *surface)
{
    return tft_ili9341_present_surface((tft_ili9341_t *)context, surface);
}

static esp_err_t present_frame(solar_os_board_display_t *display,
                               const solar_os_display_raster_t *frame)
{
    return display != NULL ?
        tft_ili9341_present_frame(display->driver, frame) :
        ESP_ERR_INVALID_STATE;
}

static esp_err_t present_auxiliary_frame(
    void *context,
    const solar_os_display_raster_t *frame)
{
    return tft_ili9341_present_frame((tft_ili9341_t *)context, frame);
}

static esp_err_t set_auxiliary_colors(void *context, uint32_t foreground,
    uint32_t background)
{
    return tft_ili9341_set_colors(context, foreground, background);
}

static esp_err_t shutdown(solar_os_board_display_t *display)
{
    return display != NULL ? tft_ili9341_shutdown(display->driver) : ESP_ERR_INVALID_STATE;
}

static const solar_os_board_display_ops_t display_ops = {
    .runtime_ready = runtime_ready,
    .resume = resume,
    .shutdown = shutdown,
    .deinit = deinit,
    .brightness_supported = brightness_supported,
    .get_brightness = get_brightness,
    .set_brightness = set_brightness,
    .set_colors = set_colors,
    .present_surface = present_surface,
    .present_frame = present_frame,
};

static esp_err_t register_auxiliary(tft_device_t *attached)
{
    solar_os_display_target_t target = {0};
    strlcpy(target.name, attached->name, sizeof(target.name));
    strlcpy(target.source, "expansion", sizeof(target.source));
    strlcpy(target.driver, attached->display.driver_name, sizeof(target.driver));
    strlcpy(target.controller, attached->display.controller, sizeof(target.controller));
    strlcpy(target.role, "aux", sizeof(target.role));
    target.width = attached->display.width;
    target.height = attached->display.height;
    target.round = attached->display.round;
    target.ready = true;
    target.brightness_supported = brightness_supported(&attached->display);
    target.surface_formats = attached->display.surface_formats;
    target.frame_formats = attached->display.frame_formats;
    target.preferred_stream_fps = attached->display.preferred_stream_fps;
    target.max_stream_pixels_per_second =
        attached->display.max_stream_pixels_per_second;
    target.u8g2 = attached->display.u8g2;
    target.surface_context = &attached->driver;
    target.present_surface = present_auxiliary_surface;
    target.frame_context = &attached->driver;
    target.present_frame = present_auxiliary_frame;
    target.set_colors = set_auxiliary_colors;
    target.color_context = &attached->driver;
    return solar_os_display_register_target(&target);
}

static esp_err_t install_tft(const char *name, tft_ili9341_config_t config,
    const char *driver_name, const char *controller, uint16_t preferred_fps,
    uint32_t pixels_per_second)
{
    tft_device_t *device = heap_caps_calloc(1, sizeof(*device), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (device == NULL) return ESP_ERR_NO_MEM;
    if (config.spi_bus != NULL) {
        strlcpy(device->spi_bus, config.spi_bus, sizeof(device->spi_bus));
        config.spi_bus = device->spi_bus;
    }

    esp_err_t ret = tft_ili9341_init(&device->driver, &config);
    if (ret != ESP_OK) {
        heap_caps_free(device);
        return ret;
    }
    strlcpy(device->name, name, sizeof(device->name));
    u8g2_t *const u8g2 = tft_ili9341_get_u8g2(&device->driver);
    device->display = (solar_os_board_display_t) {
        .ops = &display_ops,
        .driver = &device->driver,
        .driver_name = driver_name,
        .u8g2 = u8g2,
        .controller = controller,
        .width = u8g2_GetDisplayWidth(u8g2),
        .height = u8g2_GetDisplayHeight(u8g2),
        .round = config.gc9a01,
        .surface_formats = SOLAR_OS_DISPLAY_FORMAT_INDEX8_BIT,
        .frame_formats = SOLAR_OS_DISPLAY_FORMAT_INDEX2_BIT |
            SOLAR_OS_DISPLAY_FORMAT_INDEX8_BIT | SOLAR_OS_DISPLAY_FORMAT_RGB565_BIT,
        .preferred_stream_fps = preferred_fps,
        .max_stream_pixels_per_second = pixels_per_second,
        .ready = true,
    };
    device->primary = solar_os_display_target_is_board_primary(name);
    ret = device->primary ?
        solar_os_board_display_register_primary(&device->display) :
        register_auxiliary(device);
    if (ret != ESP_OK) {
        tft_ili9341_deinit(&device->driver);
        heap_caps_free(device);
        return ret;
    }
    device->active = true;
    device->next = devices;
    devices = device;
    return ESP_OK;
}

static esp_err_t check_attach_name(const char *name)
{
    if (name == NULL || name[0] == '\0' ||
        strnlen(name, SOLAR_OS_EXPANSION_DEVICE_NAME_MAX) >= SOLAR_OS_EXPANSION_DEVICE_NAME_MAX)
        return ESP_ERR_INVALID_ARG;
    for (tft_device_t *device = devices; device != NULL; device = device->next)
        if (strcmp(device->name, name) == 0) return ESP_ERR_INVALID_STATE;
    return ESP_OK;
}

static esp_err_t attach_tft_locked(const char *name,
                            const solar_os_expansion_binding_t *bindings,
                            size_t binding_count,
                            bool st7796,
                            bool st7789,
                            bool gc9a01,
                            bool ili9488)
{
    char spi_bus[SOLAR_OS_EXPANSION_TARGET_MAX];
    int cs = -1;
    int dc = -1;
    int reset = -1;
    int backlight = -1;
    int power = -1;
    bool active_high = true;
    bool pwm = false;
    tft_options_t options = {
        .clock_hz = ili9488 ? 20000000U : 40000000U,
        .rotation = ili9488 ? 1 : 0,
        .bgr = true,
        .invert = gc9a01,
    };
    ESP_RETURN_ON_ERROR(check_attach_name(name), "tft", "invalid display name");
    ESP_RETURN_ON_ERROR(parse_bindings(bindings,
                                       binding_count,
                                       spi_bus,
                                       &cs,
                                       &dc,
                                       &reset,
                                       &backlight,
                                       &power,
                                       &active_high,
                                       &pwm,
                                       (gc9a01 || ili9488) ? &options : NULL),
                        "tft",
                        "invalid bindings");
    tft_ili9341_config_t config = {
        .spi_bus = spi_bus,
        .cs_pin = cs,
        .dc_pin = dc,
        .reset_pin = reset,
        .backlight_pin = backlight,
        .spi_clock_hz = SOLAR_OS_BOARD_DISPLAY_SPI_CLOCK_HZ,
        .backlight_pwm_hz = 20000U,
#if defined(SOLAR_OS_BOARD_DISPLAY_NATIVE_WIDTH) && defined(SOLAR_OS_BOARD_DISPLAY_NATIVE_HEIGHT)
        .width = SOLAR_OS_BOARD_DISPLAY_NATIVE_WIDTH,
        .height = SOLAR_OS_BOARD_DISPLAY_NATIVE_HEIGHT,
#else
        .width = (st7796 || st7789) ? 320 : 240,
        .height = st7796 ? 480 : (st7789 ? 240 : 320),
#endif
#ifdef SOLAR_OS_BOARD_DISPLAY_MADCTL
        .madctl = SOLAR_OS_BOARD_DISPLAY_MADCTL,
#else
        .madctl = (st7796 || st7789) ? 0x60 : 0x88,
#endif
        .col_offset = SOLAR_OS_BOARD_DISPLAY_COL_OFFSET,
        .row_offset = SOLAR_OS_BOARD_DISPLAY_ROW_OFFSET,
        .st7796 = st7796,
        .st7789 = st7789,
        .gc9a01 = gc9a01,
        .ili9488 = ili9488,
#ifdef SOLAR_OS_BOARD_DISPLAY_INVERT_COLOR
        .invert_color = SOLAR_OS_BOARD_DISPLAY_INVERT_COLOR != 0,
#else
        .invert_color = false,
#endif
        .power_pin = power,
        .power_active_high = SOLAR_OS_BOARD_LCD_POWER_ACTIVE_LEVEL != 0,
        .backlight_active_high = active_high,
        .backlight_pwm = pwm,
        .backlight_pulse_steps = SOLAR_OS_BOARD_LCD_BACKLIGHT_PULSE_STEPS,
        .backlight_step_percent = SOLAR_OS_BOARD_LCD_BACKLIGHT_STEP_PERCENT,
#ifdef SOLAR_OS_BOARD_DISPLAY_U8G2_ROTATION
        .rotation = SOLAR_OS_BOARD_DISPLAY_U8G2_ROTATION,
#else
        .rotation = U8G2_R1,
#endif
    };
    if (gc9a01 || ili9488) {
        /* Runtime expansions must not inherit the primary board's geometry,
         * offsets, IPS settings or backlight-dimmer wiring. */
        const u8g2_cb_t *const rotations[] = {U8G2_R0, U8G2_R1, U8G2_R2, U8G2_R3};
        config.width = ili9488 ? 320 : 240;
        config.height = ili9488 ? 480 : 240;
        config.col_offset = 0;
        config.row_offset = 0;
        config.spi_clock_hz = options.clock_hz;
        config.madctl = options.bgr ? 0x08 : 0x00;
        config.invert_color = options.invert;
        config.rotation = rotations[options.rotation];
        config.power_active_high = true;
        config.backlight_pulse_steps = 0;
        config.backlight_step_percent = 0;
    }
    const char *driver = ili9488 ? "ili9488" :
        (gc9a01 ? "gc9a01" : (st7796 ? "st7796" : (st7789 ? "st7789" : "ili9341")));
    const char *controller = ili9488 ? "ILI9488" :
        (gc9a01 ? "GC9A01" : (st7796 ? "ST7796" : (st7789 ? "ST7789" : "ILI9341")));
    return install_tft(name, config, driver, controller, ili9488 ? 10 : (st7796 ? 25 : 30),
                       ili9488 ? options.clock_hz / 24U : 1600000U);
}

static esp_err_t attach_tft(const char *name, const solar_os_expansion_binding_t *bindings,
    size_t count, bool st7796, bool st7789, bool gc9a01, bool ili9488)
{
    if (atomic_flag_test_and_set(&tft_operation_running)) return ESP_ERR_INVALID_STATE;
    esp_err_t err = attach_tft_locked(name, bindings, count, st7796, st7789, gc9a01, ili9488);
    atomic_flag_clear(&tft_operation_running);
    return err;
}

static esp_err_t attach_ili9341(const char *name,
                                const solar_os_expansion_binding_t *bindings,
                                size_t binding_count)
{
    return attach_tft(name, bindings, binding_count, false, false, false, false);
}

static esp_err_t attach_st7796(const char *name,
                               const solar_os_expansion_binding_t *bindings,
                               size_t binding_count)
{
    return attach_tft(name, bindings, binding_count, true, false, false, false);
}

static esp_err_t attach_st7789(const char *name,
                               const solar_os_expansion_binding_t *bindings,
                               size_t binding_count)
{
    return attach_tft(name, bindings, binding_count, false, true, false, false);
}

static esp_err_t attach_gc9a01(const char *name,
                               const solar_os_expansion_binding_t *bindings,
                               size_t binding_count)
{
    return attach_tft(name, bindings, binding_count, false, false, true, false);
}

static esp_err_t attach_ili9488(const char *name, const solar_os_expansion_binding_t *bindings, size_t count)
{
    return attach_tft(name, bindings, count, false, false, false, true);
}

static esp_err_t detach_locked(const char *name)
{
    tft_device_t **link = &devices;
    if (name == NULL) return ESP_ERR_NOT_FOUND;
    while (*link != NULL && strcmp((*link)->name, name)) link = &(*link)->next;
    tft_device_t *device = *link;
    if (device == NULL || !device->active) return ESP_ERR_NOT_FOUND;
    const esp_err_t ret = device->primary ?
        solar_os_board_display_unregister_primary(&device->display) :
        solar_os_display_unregister_target(name);
    if (ret != ESP_OK) {
        return ret;
    }
    tft_ili9341_deinit(&device->driver);
    *link = device->next;
    heap_caps_free(device);
    return ESP_OK;
}

static esp_err_t detach(const char *name)
{
    if (atomic_flag_test_and_set(&tft_operation_running)) return ESP_ERR_INVALID_STATE;
    esp_err_t err = detach_locked(name);
    atomic_flag_clear(&tft_operation_running);
    return err;
}

static const int bool_values[] = {0, 1};
static const solar_os_expansion_binding_spec_t binding_specs[] = {
    {.key = "spi", .value_hint = "bus", .kind = SOLAR_OS_EXPANSION_BINDING_SPI_BUS, .required = true},
    {.key = "cs", .value_hint = "gpio", .kind = SOLAR_OS_EXPANSION_BINDING_SPI_CS, .required = true},
    {.key = "dc", .value_hint = "gpio", .kind = SOLAR_OS_EXPANSION_BINDING_GPIO, .role = "dc", .required = true},
    {.key = "reset", .value_hint = "gpio", .kind = SOLAR_OS_EXPANSION_BINDING_GPIO, .role = "reset"},
    {.key = "bl", .value_hint = "gpio", .kind = SOLAR_OS_EXPANSION_BINDING_GPIO, .role = "bl"},
    {.key = "power", .value_hint = "gpio", .kind = SOLAR_OS_EXPANSION_BINDING_GPIO, .role = "power"},
    {.key = "active", .value_hint = "0|1", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER, .role = "active", .allowed_values = bool_values, .allowed_value_count = 2},
    {.key = "pwm", .value_hint = "0|1", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER, .role = "pwm", .allowed_values = bool_values, .allowed_value_count = 2},
};

#define TFT_CAPABILITIES (SOLAR_OS_BOARD_CAP_GFX | \
                          SOLAR_OS_BOARD_CAP_EXPANSION_SPI | \
                          SOLAR_OS_BOARD_CAP_EXPANSION_GPIO)

const solar_os_expansion_driver_t solar_os_ili9341_expansion_driver = {
    .name = "ili9341",
    .category = SOLAR_OS_EXPANSION_CATEGORY_DISPLAY,
    .summary = "320x240 color TFT",
    .required_capabilities = TFT_CAPABILITIES,
    .early = true,
    .binding_specs = binding_specs,
    .binding_spec_count = sizeof(binding_specs) / sizeof(binding_specs[0]),
    .attach = attach_ili9341,
    .detach = detach,
};

const solar_os_expansion_driver_t solar_os_st7796_expansion_driver = {
    .name = "st7796",
    .category = SOLAR_OS_EXPANSION_CATEGORY_DISPLAY,
    .summary = "480x320 color TFT",
    .required_capabilities = TFT_CAPABILITIES,
    .early = true,
    .binding_specs = binding_specs,
    .binding_spec_count = sizeof(binding_specs) / sizeof(binding_specs[0]),
    .attach = attach_st7796,
    .detach = detach,
};

const solar_os_expansion_driver_t solar_os_st7789_expansion_driver = {
    .name = "st7789",
    .category = SOLAR_OS_EXPANSION_CATEGORY_DISPLAY,
    .summary = "320x240 color TFT",
    .required_capabilities = TFT_CAPABILITIES,
    .early = true,
    .binding_specs = binding_specs,
    .binding_spec_count = sizeof(binding_specs) / sizeof(binding_specs[0]),
    .attach = attach_st7789,
    .detach = detach,
};

static const int rotation_values[] = {0, 1, 2, 3};

#if SOLAR_OS_PACKAGE_DRIVER_DISPLAY_ST7789_I80
static esp_err_t attach_st7789_i80_locked(const char *name,
    const solar_os_expansion_binding_t *bindings, size_t count)
{
    ESP_RETURN_ON_ERROR(check_attach_name(name), "tft", "invalid display name");
    tft_ili9341_config_t config = {
        .cs_pin = -1, .dc_pin = -1, .reset_pin = -1, .backlight_pin = -1,
        .power_pin = -1, .power_active_high = true, .backlight_active_high = true,
        .i80_wr_pin = -1, .i80_data_pins = {-1, -1, -1, -1, -1, -1, -1, -1},
        .i80_clock_hz = 5000000U,
        .st7789 = true,
    };
    const struct { const char *role; int *pin; } control[] = {
        {"cs", &config.cs_pin}, {"dc", &config.dc_pin}, {"wr", &config.i80_wr_pin},
        {"reset", &config.reset_pin}, {"bl", &config.backlight_pin},
        {"power", &config.power_pin},
    };
    uint8_t rotation = 1;
    bool bgr = false;
    for (size_t i = 0; i < count; i++) {
        const solar_os_expansion_binding_t *binding = &bindings[i];
        const char *role = binding->role;
        const int value = binding->value;
        if (binding->kind == SOLAR_OS_EXPANSION_BINDING_GPIO) {
            if (role[0] == 'd' && role[1] >= '0' && role[1] <= '7' && role[2] == '\0') {
                config.i80_data_pins[role[1] - '0'] = value;
                continue;
            }
            for (size_t pin = 0; pin < sizeof(control) / sizeof(control[0]); pin++) {
                if (strcmp(role, control[pin].role) == 0) {
                    *control[pin].pin = value;
                    break;
                }
            }
        } else if (role_is(binding, "clock")) {
            config.i80_clock_hz = (uint32_t)value * 1000U;
        } else if (role_is(binding, "rotation") && value >= 0 && value <= 3) {
            rotation = (uint8_t)value;
        } else if (role_is(binding, "bgr")) {
            bgr = value != 0;
        } else if (role_is(binding, "invert")) {
            config.invert_color = value != 0;
        } else if (role_is(binding, "active")) {
            config.backlight_active_high = value != 0;
        } else if (role_is(binding, "pwm")) {
            config.backlight_pwm = value != 0;
        }
    }

    /* MADCTL selects the orientation in the controller, so the renderer can
     * send landscape scanlines directly as well as native portrait ones. */
    const uint8_t madctl[] = {0x00, 0xa0, 0xc0, 0x60};
    config.madctl = madctl[rotation] | (bgr ? 0x08 : 0x00);
    config.width = (rotation & 1U) ? 320 : 240;
    config.height = (rotation & 1U) ? 240 : 320;
    const uint32_t pixels_per_second = config.i80_clock_hz / 2U;
    const uint16_t fps = pixels_per_second / (320U * 240U);
    return install_tft(name, config, "st7789-i80", "ST7789",
                       fps < 30U ? fps : 30U, pixels_per_second);
}

static esp_err_t attach_st7789_i80(const char *name,
    const solar_os_expansion_binding_t *bindings, size_t count)
{
    if (atomic_flag_test_and_set(&tft_operation_running)) return ESP_ERR_INVALID_STATE;
    const esp_err_t err = attach_st7789_i80_locked(name, bindings, count);
    atomic_flag_clear(&tft_operation_running);
    return err;
}

#define I80_PIN(key_, required_) \
    {.key = key_, .value_hint = "gpio", .kind = SOLAR_OS_EXPANSION_BINDING_GPIO, \
     .role = key_, .required = required_}
#define I80_BOOL(key_) \
    {.key = key_, .value_hint = "0|1", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER, \
     .role = key_, .allowed_values = bool_values, .allowed_value_count = 2}
static const solar_os_expansion_binding_spec_t st7789_i80_specs[] = {
    I80_PIN("cs", true), I80_PIN("dc", true), I80_PIN("wr", true),
    I80_PIN("d0", true), I80_PIN("d1", true), I80_PIN("d2", true), I80_PIN("d3", true),
    I80_PIN("d4", true), I80_PIN("d5", true), I80_PIN("d6", true), I80_PIN("d7", true),
    I80_PIN("reset", false), I80_PIN("bl", false), I80_PIN("power", false),
    I80_BOOL("active"), I80_BOOL("pwm"), I80_BOOL("bgr"), I80_BOOL("invert"),
    {.key = "rotation", .value_hint = "0|1|2|3", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER,
     .role = "rotation", .allowed_values = rotation_values, .allowed_value_count = 4},
    {.key = "clock", .value_hint = "1000..20000 kHz", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER,
     .role = "clock", .has_value_range = true, .min_value = 1000, .max_value = 20000},
};
#undef I80_PIN
#undef I80_BOOL

const solar_os_expansion_driver_t solar_os_st7789_i80_expansion_driver = {
    .name = "st7789-i80",
    .category = SOLAR_OS_EXPANSION_CATEGORY_DISPLAY,
    .summary = "ST7789 8-bit Intel 8080 color TFT",
    .required_capabilities = SOLAR_OS_BOARD_CAP_GFX | SOLAR_OS_BOARD_CAP_EXPANSION_GPIO,
    .early = true,
    .binding_specs = st7789_i80_specs,
    .binding_spec_count = sizeof(st7789_i80_specs) / sizeof(st7789_i80_specs[0]),
    .attach = attach_st7789_i80,
    .detach = detach,
};
#endif

static const solar_os_expansion_binding_spec_t gc9a01_binding_specs[] = {
    {.key = "spi", .value_hint = "bus", .kind = SOLAR_OS_EXPANSION_BINDING_SPI_BUS, .required = true},
    {.key = "cs", .value_hint = "gpio", .kind = SOLAR_OS_EXPANSION_BINDING_SPI_CS, .required = true},
    {.key = "dc", .value_hint = "gpio", .kind = SOLAR_OS_EXPANSION_BINDING_GPIO, .role = "dc", .required = true},
    {.key = "reset", .value_hint = "gpio", .kind = SOLAR_OS_EXPANSION_BINDING_GPIO, .role = "reset"},
    {.key = "bl", .value_hint = "gpio", .kind = SOLAR_OS_EXPANSION_BINDING_GPIO, .role = "bl"},
    {.key = "power", .value_hint = "gpio", .kind = SOLAR_OS_EXPANSION_BINDING_GPIO, .role = "power"},
    {.key = "active", .value_hint = "0|1", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER, .role = "active", .allowed_values = bool_values, .allowed_value_count = 2},
    {.key = "pwm", .value_hint = "0|1", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER, .role = "pwm", .allowed_values = bool_values, .allowed_value_count = 2},
    {.key = "clock", .value_hint = "100..40000 kHz", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER, .role = "clock", .has_value_range = true, .min_value = 100, .max_value = 40000},
    {.key = "rotation", .value_hint = "0|1|2|3", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER, .role = "rotation", .allowed_values = rotation_values, .allowed_value_count = 4},
    {.key = "bgr", .value_hint = "0|1", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER, .role = "bgr", .allowed_values = bool_values, .allowed_value_count = 2},
    {.key = "invert", .value_hint = "0|1", .kind = SOLAR_OS_EXPANSION_BINDING_PARAMETER, .role = "invert", .allowed_values = bool_values, .allowed_value_count = 2},
};

const solar_os_expansion_driver_t solar_os_gc9a01_expansion_driver = {
    .name = "gc9a01",
    .category = SOLAR_OS_EXPANSION_CATEGORY_DISPLAY,
    .summary = "240x240 round color TFT",
    .required_capabilities = TFT_CAPABILITIES,
    .early = true,
    .binding_specs = gc9a01_binding_specs,
    .binding_spec_count = sizeof(gc9a01_binding_specs) / sizeof(gc9a01_binding_specs[0]),
    .attach = attach_gc9a01,
    .detach = detach,
};

const solar_os_expansion_driver_t solar_os_ili9488_expansion_driver = {
    .name = "ili9488",
    .category = SOLAR_OS_EXPANSION_CATEGORY_DISPLAY,
    .summary = "480x320 ILI9488 SPI color TFT",
    .required_capabilities = TFT_CAPABILITIES,
    .early = true,
    .binding_specs = gc9a01_binding_specs,
    .binding_spec_count = sizeof(gc9a01_binding_specs) / sizeof(gc9a01_binding_specs[0]),
    .attach = attach_ili9488,
    .detach = detach,
};
