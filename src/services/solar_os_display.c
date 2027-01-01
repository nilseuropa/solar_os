#include "solar_os_display.h"
#include "solar_os_backlight.h"
#include "solar_os_splash.h"

#include <stdatomic.h>
#include <string.h>

#include "esp_check.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "solar_os_board_caps.h"
#include "solar_os_gfx_internal.h"
#include "solar_os_memory.h"
#include "solar_os_log.h"
#include "solar_os_parameters.h"
#include "solar_os_terminal_preferences.h"
#include "solar_os_display_scale.h"
#include "solar_os_display_layer.h"

#if SOLAR_OS_BOARD_HAS_DISPLAY
#include "solar_os_board_display.h"
#endif

#define DISPLAY_NVS_NAMESPACE "display"
#define DISPLAY_NVS_BRIGHTNESS_KEY "brightness"
#define DISPLAY_NVS_FOREGROUND_KEY "foreground"
#define DISPLAY_NVS_BACKGROUND_KEY "background"
#define DISPLAY_NVS_SHOW_SPLASH_KEY "show_splash"
#define DISPLAY_DEFAULT_BRIGHTNESS 100U
#define DISPLAY_DEFAULT_FOREGROUND_RGB888 0x000000U
#define DISPLAY_DEFAULT_BACKGROUND_RGB888 0xffffffU
#define DISPLAY_BOARD_TARGET_NAME SOLAR_OS_DISPLAY_PRIMARY_TARGET
#define DISPLAY_BOARD_SOURCE "board"
#define DISPLAY_BOARD_ROLE "primary"
#define DISPLAY_BRIGHTNESS_PARAMETER_OWNER "display." DISPLAY_BOARD_TARGET_NAME
#define DISPLAY_BRIGHTNESS_PARAMETER_NAME "brightness"
#define DISPLAY_BRIGHTNESS_PARAMETER_PATH DISPLAY_BRIGHTNESS_PARAMETER_OWNER "." DISPLAY_BRIGHTNESS_PARAMETER_NAME

typedef struct {
    bool active;
    uint32_t generation;
    size_t refs;
    size_t claim_refs;
    bool terminal_blocked;
    uint8_t terminal_holds;
    bool orientation_locked;
    uint32_t terminal_epoch;
    SemaphoreHandle_t terminal_render_mutex;
    SemaphoreHandle_t present_mutex;
    solar_os_display_target_t target;
    solar_os_gfx_t gfx;
    uint8_t *export_buffer;
    size_t export_buffer_size;
    size_t export_rgb565_size;
    size_t export_readers;
    uint32_t export_frame_id;
    uint16_t export_native_width;
    uint16_t export_native_height;
    uint16_t export_native_stride;
    solar_os_display_rotation_t export_rotation;
    bool export_enabled;
    bool export_publishing;
    bool overlay_active;
    bool overlay_pending;
    bool power_state_active;
    bool relax_active;
    uint8_t *overlay_buffer;
    uint8_t overlay_tile_x;
    uint8_t overlay_tile_y;
    uint8_t overlay_tile_width;
    uint8_t overlay_tile_height;
    bool palette_inverted;
    solar_os_terminal_profile_t terminal_profile;
    solar_os_display_scale_t scale;
    solar_os_display_geometry_t geometry;
    solar_os_display_layer_t *layer;
    uint8_t *layer_original_logical;
    bool layer_color;
    char layer_owner[SOLAR_OS_DISPLAY_TARGET_OWNER_MAX];
#if SOLAR_OS_BOARD_HAS_DISPLAY
    solar_os_board_display_t *board_display;
    const void *refresh_owner;
    bool refresh_changing;
#endif
} display_target_slot_t;

static display_target_slot_t display_targets[SOLAR_OS_DISPLAY_TARGET_MAX];
static portMUX_TYPE display_targets_lock = portMUX_INITIALIZER_UNLOCKED;
static solar_os_display_theme_v1_t display_theme = {
    .foreground_rgb888 = DISPLAY_DEFAULT_FOREGROUND_RGB888,
    .background_rgb888 = DISPLAY_DEFAULT_BACKGROUND_RGB888,
};
static bool display_colors_loaded;
static bool display_theme_configured;
static SemaphoreHandle_t display_colors_mutex;
static StaticSemaphore_t display_colors_storage;

static solar_os_display_theme_v1_t display_theme_snapshot(void)
{
    portENTER_CRITICAL(&display_targets_lock);
    const solar_os_display_theme_v1_t theme = display_theme;
    portEXIT_CRITICAL(&display_targets_lock);
    return theme;
}

static bool display_snapshot_slot(size_t slot_index, uint32_t generation,
                                  solar_os_display_target_t *target);
/* Caller retains a slot reference; callbacks must only read render policy. */
static bool display_prefers_mono(const display_target_slot_t *slot)
{
#if SOLAR_OS_BOARD_HAS_DISPLAY
    const solar_os_board_display_t *board = slot->board_display;
    if (board && board->ops && board->ops->prefers_mono)
        return board->ops->prefers_mono(board);
#endif
    return slot->target.prefers_mono ?
        slot->target.prefers_mono(slot->target.render_context) : slot->target.prefer_mono;
}
static int display_find_slot_locked(const char *name);
static int display_find_slot_by_u8g2_locked(const u8g2_t *u8g2);
static void display_publish_frame(u8g2_t *u8g2);
static void display_publish_surface(u8g2_t *u8g2,
                                    const solar_os_display_surface_t *surface);
static void display_publish_rgb_frame(u8g2_t *u8g2,
                                      const solar_os_display_raster_t *frame);

bool solar_os_display_target_is_board_primary(const char *name)
{
    return SOLAR_OS_BOARD_HAS_DISPLAY && name != NULL &&
        strcmp(name, SOLAR_OS_DISPLAY_PRIMARY_TARGET) == 0;
}

static void display_release_slot_ref(size_t slot_index, uint32_t generation)
{
    portENTER_CRITICAL(&display_targets_lock);
    display_target_slot_t *slot = &display_targets[slot_index];
    if (slot->generation == generation && slot->refs > 0U) {
        slot->refs--;
    }
    portEXIT_CRITICAL(&display_targets_lock);
}

/* All layer changes and presentations hold present_mutex. */
static uint16_t display_layer_rgb565(uint32_t color)
{
    return (uint16_t)(((color >> 8U) & 0xf800U) | ((color >> 5U) & 0x07e0U) |
        ((color >> 3U) & 0x001fU));
}
static void display_layer_update_colors(display_target_slot_t *slot)
{
    const solar_os_display_theme_v1_t theme = display_theme_snapshot();
    solar_os_display_layer_set_colors(slot->layer,
        display_layer_rgb565(theme.foreground_rgb888),
        display_layer_rgb565(theme.background_rgb888));
}
static void display_restore_layer_locked(display_target_slot_t *slot);
static void display_clear_layer_locked(display_target_slot_t *slot)
{
    if (!slot->layer) return;
    display_restore_layer_locked(slot);
    slot->scale.logical_buffer = slot->layer_original_logical;
    solar_os_display_layer_destroy(slot->layer);
    portENTER_CRITICAL(&display_targets_lock);
    slot->layer = NULL;
    slot->layer_owner[0] = '\0';
    slot->refs--; /* Persistent lease prevents detaching a visible layer. */
    portEXIT_CRITICAL(&display_targets_lock);
}

static void display_native_begin(display_target_slot_t *slot)
{
    solar_os_display_scale_begin_native(&slot->scale);
    if (slot->layer && slot->scale.factor == 1U)
        slot->target.u8g2->tile_buf_ptr = slot->scale.physical_buffer;
}

static void display_native_end(display_target_slot_t *slot)
{
    solar_os_display_scale_end_native(&slot->scale);
    if (slot->layer) slot->target.u8g2->tile_buf_ptr = solar_os_display_layer_base(slot->layer);
}

static void display_publish_layer_locked(display_target_slot_t *slot)
{
    u8g2_t *canvas = slot->target.u8g2;
    if (slot->layer_color) {
        solar_os_display_raster_t composed, physical;
        solar_os_display_layer_raster(slot->layer, &composed);
        if (solar_os_display_scale_raster(&slot->scale, &composed, &physical) == ESP_OK) {
            display_native_begin(slot);
            display_publish_rgb_frame(canvas, &physical);
            display_native_end(slot);
        }
    } else {
        uint8_t *original = canvas->tile_buf_ptr;
        if (slot->scale.factor > 1U) display_native_begin(slot);
        else canvas->tile_buf_ptr = solar_os_display_layer_canvas(slot->layer, false);
        display_publish_frame(canvas);
        if (slot->scale.factor > 1U) display_native_end(slot);
        canvas->tile_buf_ptr = original;
    }
}

static void display_prepare_layer_canvas(display_target_slot_t *slot, bool base_changed)
{
    u8g2_t *canvas = slot->target.u8g2;
    uint8_t *composed = solar_os_display_layer_canvas(slot->layer, base_changed);
    if (slot->scale.factor > 1U) {
        slot->scale.logical_buffer = composed;
        canvas->tile_buf_ptr = composed;
    } else {
        /* Some drivers refresh their fixed native buffer without copying U8x8
         * tiles. Keep that buffer in sync with the composed presentation. */
        memcpy(slot->scale.physical_buffer, composed,
            (size_t)u8g2_GetBufferTileWidth(canvas) * u8g2_GetBufferTileHeight(canvas) * 8U);
        canvas->tile_buf_ptr = slot->scale.physical_buffer;
    }
}

static void display_draw_layer_locked(display_target_slot_t *slot)
{
    display_layer_update_colors(slot);
    u8g2_t *canvas = slot->target.u8g2;
    uint8_t *original = canvas->tile_buf_ptr;
    uint8_t *logical = slot->scale.logical_buffer;
    display_prepare_layer_canvas(slot, false);
    uint8_t x, y, width, height;
    solar_os_display_layer_area(slot->layer, &x, &y, &width, &height);
    u8g2_UpdateDisplayArea(canvas, x, y, width, height);
    u8x8_RefreshDisplay(u8g2_GetU8x8(canvas));
    slot->scale.logical_buffer = logical;
    canvas->tile_buf_ptr = original;
    display_publish_layer_locked(slot);
}

static void display_restore_layer_locked(display_target_slot_t *slot)
{
    display_layer_update_colors(slot);
    solar_os_display_layer_uncover(slot->layer);
    solar_os_display_raster_t clean, physical;
    solar_os_display_layer_raster(slot->layer, &clean);
    esp_err_t err = clean.format == SOLAR_OS_DISPLAY_FORMAT_MONO1 ?
        solar_os_display_scale_bitmap(&slot->scale, &clean, &physical) :
        solar_os_display_scale_raster(&slot->scale, &clean, &physical);
    if (err == ESP_OK && slot->target.present_frame) {
        display_native_begin(slot);
        (void)slot->target.present_frame(slot->target.frame_context, &physical);
        display_native_end(slot);
    } else u8g2_SendBuffer(slot->target.u8g2);
    display_publish_layer_locked(slot);
}

esp_err_t solar_os_display_set_layer(const char *name, const char *owner,
    const uint8_t *bits, size_t size, uint16_t x, uint16_t y, uint16_t width, uint16_t height)
{
    if (!name || !owner || !owner[0] || strlen(owner) >= SOLAR_OS_DISPLAY_TARGET_OWNER_MAX ||
        !bits || !width || !height || size < (size_t)((width+7U)/8U)*height) return ESP_ERR_INVALID_ARG;
    portENTER_CRITICAL(&display_targets_lock);
    int index = display_find_slot_locked(name);
    display_target_slot_t *slot = index >= 0 ? &display_targets[index] : NULL;
    if (slot) slot->refs++;
    uint32_t generation = slot ? slot->generation : 0;
    portEXIT_CRITICAL(&display_targets_lock);
    if (!slot) return ESP_ERR_NOT_FOUND;
    xSemaphoreTake(slot->present_mutex, portMAX_DELAY);
    esp_err_t err = ESP_OK;
    u8g2_t *canvas = slot->target.u8g2;
    if (!canvas || x + (uint32_t)width > u8g2_GetDisplayWidth(canvas) ||
        y + (uint32_t)height > u8g2_GetDisplayHeight(canvas)) err = ESP_ERR_INVALID_ARG;
    else if (slot->power_state_active || slot->relax_active || slot->overlay_active ||
        (slot->layer && strcmp(owner, slot->layer_owner))) err = ESP_ERR_INVALID_STATE;
    else if (!slot->layer) {
        slot->layer_color = !display_prefers_mono(slot) &&
            (slot->target.frame_formats & SOLAR_OS_DISPLAY_FORMAT_RGB565_BIT) != 0;
        slot->layer_original_logical = slot->scale.logical_buffer;
        uint32_t foreground, background;
        (void)solar_os_display_get_colors(&foreground, &background);
        solar_os_display_layer_t *layer = solar_os_display_layer_create(canvas, slot->target.black_is_one,
            slot->layer_color, display_layer_rgb565(foreground), display_layer_rgb565(background));
        if (!layer) err = ESP_ERR_NO_MEM;
        else {
            if (slot->scale.factor > 1U) slot->scale.logical_buffer = solar_os_display_layer_base(layer);
            portENTER_CRITICAL(&display_targets_lock);
            slot->layer = layer;
            strlcpy(slot->layer_owner, owner, sizeof(slot->layer_owner));
            slot->refs++;
            portEXIT_CRITICAL(&display_targets_lock);
        }
    }
    if (err == ESP_OK) {
        solar_os_display_layer_update(slot->layer, bits, x, y, width, height);
        display_draw_layer_locked(slot);
    }
    xSemaphoreGive(slot->present_mutex);
    display_release_slot_ref(index, generation);
    return err;
}

esp_err_t solar_os_display_clear_layer(const char *name, const char *owner)
{
    portENTER_CRITICAL(&display_targets_lock);
    int index = display_find_slot_locked(name);
    display_target_slot_t *slot = index >= 0 ? &display_targets[index] : NULL;
    if (slot) slot->refs++;
    uint32_t generation = slot ? slot->generation : 0;
    portEXIT_CRITICAL(&display_targets_lock);
    if (!slot) return ESP_ERR_NOT_FOUND;
    xSemaphoreTake(slot->present_mutex, portMAX_DELAY);
    esp_err_t err = slot->layer && (!owner || strcmp(owner, slot->layer_owner)) ? ESP_ERR_INVALID_STATE : ESP_OK;
    if (err == ESP_OK) display_clear_layer_locked(slot);
    xSemaphoreGive(slot->present_mutex);
    display_release_slot_ref(index, generation);
    return err;
}

bool solar_os_display_has_layer(const char *name, const char *owner)
{
    portENTER_CRITICAL(&display_targets_lock);
    int index = display_find_slot_locked(name);
    bool found = index >= 0 && display_targets[index].layer && owner &&
        strcmp(display_targets[index].layer_owner, owner) == 0;
    portEXIT_CRITICAL(&display_targets_lock);
    return found;
}

static bool display_overlay_active(size_t slot_index, uint32_t generation)
{
    bool active = false;
    portENTER_CRITICAL(&display_targets_lock);
    const display_target_slot_t *slot = &display_targets[slot_index];
    if (slot->active && slot->generation == generation) {
        active = slot->overlay_active || slot->power_state_active || slot->relax_active;
    }
    portEXIT_CRITICAL(&display_targets_lock);
    return active;
}

static void display_draw_overlay_locked(const display_target_slot_t *slot)
{
    if (slot == NULL || slot->power_state_active || slot->relax_active || !slot->overlay_active || slot->overlay_buffer == NULL ||
        slot->target.u8g2 == NULL || slot->overlay_tile_width == 0U ||
        slot->overlay_tile_height == 0U) {
        return;
    }

    u8x8_t *u8x8 = u8g2_GetU8x8(slot->target.u8g2);
    const size_t row_size = (size_t)slot->overlay_tile_width * 8U;
    for (uint8_t row = 0U; row < slot->overlay_tile_height; row++) {
        u8x8_DrawTile(u8x8,
                      slot->overlay_tile_x,
                      (uint8_t)(slot->overlay_tile_y + row),
                      slot->overlay_tile_width,
                      slot->overlay_buffer + (size_t)row * row_size);
    }
    u8x8_RefreshDisplay(u8x8);
}

static void display_activate_pending_overlay_locked(display_target_slot_t *slot)
{
    if (slot == NULL) {
        return;
    }
    bool activate = false;
    portENTER_CRITICAL(&display_targets_lock);
    if (slot->active && slot->overlay_pending) {
        slot->overlay_pending = false;
        slot->overlay_active = true;
        activate = true;
    }
    portEXIT_CRITICAL(&display_targets_lock);
    if (activate) {
        display_draw_overlay_locked(slot);
    }
}

static solar_os_display_rotation_t display_rotation(const u8g2_t *u8g2)
{
    if (u8g2 != NULL) {
        if (u8g2->cb == U8G2_R1) {
            return SOLAR_OS_DISPLAY_ROTATION_90;
        }
        if (u8g2->cb == U8G2_R2) {
            return SOLAR_OS_DISPLAY_ROTATION_180;
        }
        if (u8g2->cb == U8G2_R3) {
            return SOLAR_OS_DISPLAY_ROTATION_270;
        }
    }
    return SOLAR_OS_DISPLAY_ROTATION_0;
}

static void display_frame_dimensions(solar_os_display_rotation_t rotation,
                                     uint16_t native_width,
                                     uint16_t native_height,
                                     uint16_t *width,
                                     uint16_t *height)
{
    const bool swap_axes =
        rotation == SOLAR_OS_DISPLAY_ROTATION_90 ||
        rotation == SOLAR_OS_DISPLAY_ROTATION_270;
    if (width != NULL) {
        *width = swap_axes ? native_height : native_width;
    }
    if (height != NULL) {
        *height = swap_axes ? native_width : native_height;
    }
}

static void display_logical_to_native(solar_os_display_rotation_t rotation,
                                      uint16_t native_width,
                                      uint16_t native_height,
                                      uint16_t x,
                                      uint16_t y,
                                      uint16_t *native_x,
                                      uint16_t *native_y)
{
    switch (rotation) {
    case SOLAR_OS_DISPLAY_ROTATION_90:
        *native_x = (uint16_t)(native_width - 1U - y);
        *native_y = x;
        break;
    case SOLAR_OS_DISPLAY_ROTATION_180:
        *native_x = (uint16_t)(native_width - 1U - x);
        *native_y = (uint16_t)(native_height - 1U - y);
        break;
    case SOLAR_OS_DISPLAY_ROTATION_270:
        *native_x = y;
        *native_y = (uint16_t)(native_height - 1U - x);
        break;
    case SOLAR_OS_DISPLAY_ROTATION_0:
    default:
        *native_x = x;
        *native_y = y;
        break;
    }
}

static uint8_t *display_detach_export_buffer_locked(display_target_slot_t *slot)
{
    if (slot == NULL ||
        slot->export_enabled ||
        slot->export_publishing ||
        slot->export_readers != 0) {
        return NULL;
    }

    uint8_t *buffer = slot->export_buffer;
    slot->export_buffer = NULL;
    slot->export_buffer_size = 0;
    slot->export_rgb565_size = 0;
    slot->export_native_width = 0;
    slot->export_native_height = 0;
    slot->export_native_stride = 0;
    slot->export_rotation = SOLAR_OS_DISPLAY_ROTATION_0;
    return buffer;
}

static esp_err_t display_save_color(const char *key, uint32_t rgb888)
{
    nvs_handle_t nvs;
    esp_err_t ret = nvs_open(DISPLAY_NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (ret != ESP_OK) {
        return ret;
    }

    ret = nvs_set_u32(nvs, key, rgb888);
    if (ret == ESP_OK) {
        ret = nvs_commit(nvs);
    }
    nvs_close(nvs);
    return ret;
}

static bool display_mono_is_white(uint32_t rgb888)
{
    const unsigned red = (rgb888 >> 16U) & 0xffU;
    const unsigned green = (rgb888 >> 8U) & 0xffU;
    const unsigned blue = rgb888 & 0xffU;
    return 77U * red + 150U * green + 29U * blue >= 128U * 256U;
}

/* Accessed with display_targets_lock held. Color scanout already interprets
 * the canvas bits using its RGB palette. */
static void display_update_mono_theme(display_target_slot_t *slot)
{
    const solar_os_display_target_t *target = &slot->target;
    if (!display_theme_configured || target->set_colors || target->surface_formats ||
        (target->frame_formats & ~SOLAR_OS_DISPLAY_FORMAT_MONO1_BIT)) return;

    const bool background = display_mono_is_white(display_theme.background_rgb888);
    bool foreground = display_mono_is_white(display_theme.foreground_rgb888);
    /* Keep text legible while either role is being edited. */
    if (foreground == background) foreground = !background;
    const uint8_t theme = 4U | ((uint8_t)background << 1U) | (uint8_t)foreground;
    __atomic_store_n(&slot->geometry.mono_theme, theme, __ATOMIC_RELAXED);
}

static void display_load_colors(void)
{
    if (display_colors_loaded) return;
    solar_os_display_theme_v1_t theme = display_theme_snapshot();
    bool configured = false;
    nvs_handle_t nvs;
    if (nvs_open(DISPLAY_NVS_NAMESPACE, NVS_READONLY, &nvs) == ESP_OK) {
        uint32_t color;
        if (nvs_get_u32(nvs, DISPLAY_NVS_FOREGROUND_KEY, &color) == ESP_OK && color <= 0xffffffU) {
            theme.foreground_rgb888 = color;
            configured = true;
        }
        if (nvs_get_u32(nvs, DISPLAY_NVS_BACKGROUND_KEY, &color) == ESP_OK && color <= 0xffffffU) {
            theme.background_rgb888 = color;
            configured = true;
        }
        nvs_close(nvs);
    }
    portENTER_CRITICAL(&display_targets_lock);
    display_theme = theme;
    display_theme_configured = configured;
    display_colors_loaded = true;
    portEXIT_CRITICAL(&display_targets_lock);
}

/* Theme updates and target publication share this lock. Presenters take a
 * short value snapshot and never wait on the theme mutex. */
static SemaphoreHandle_t display_colors_begin(void)
{
    portENTER_CRITICAL(&display_targets_lock);
    if (!display_colors_mutex)
        display_colors_mutex = xSemaphoreCreateMutexStatic(&display_colors_storage);
    const SemaphoreHandle_t mutex = display_colors_mutex;
    portEXIT_CRITICAL(&display_targets_lock);
    if (!mutex || xSemaphoreTake(mutex, portMAX_DELAY) != pdTRUE) return NULL;
    display_load_colors();
    return mutex;
}

#if SOLAR_OS_BOARD_HAS_DISPLAY
static solar_os_board_display_t *display_handle;
static uint8_t display_brightness = DISPLAY_DEFAULT_BRIGHTNESS;
static solar_os_parameter_registration_t display_brightness_registration;
static atomic_flag display_brightness_access = ATOMIC_FLAG_INIT;
static bool display_primary_suspended;

static esp_err_t display_board_relax(void *context,
                                      solar_os_display_relax_phase_t phase)
{
    solar_os_board_display_t *display = context;
    return display->ops->relax(display, phase);
}

static esp_err_t display_board_present_surface(
    void *context,
    const solar_os_display_surface_t *surface)
{
    return solar_os_board_display_present_surface(
        (solar_os_board_display_t *)context, surface);
}

static esp_err_t display_board_present_frame(
    void *context,
    const solar_os_display_raster_t *frame)
{
    return solar_os_board_display_present_frame(
        (solar_os_board_display_t *)context, frame);
}

static esp_err_t display_save_brightness(uint8_t percent)
{
    nvs_handle_t nvs;
    esp_err_t ret = nvs_open(DISPLAY_NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (ret != ESP_OK) {
        return ret;
    }

    ret = nvs_set_u8(nvs, DISPLAY_NVS_BRIGHTNESS_KEY, percent);
    if (ret == ESP_OK) {
        ret = nvs_commit(nvs);
    }
    nvs_close(nvs);
    return ret;
}
static uint8_t display_load_brightness(void)
{
    nvs_handle_t nvs;
    uint8_t percent = DISPLAY_DEFAULT_BRIGHTNESS;

    if (nvs_open(DISPLAY_NVS_NAMESPACE, NVS_READONLY, &nvs) != ESP_OK) {
        return percent;
    }

    uint8_t stored = DISPLAY_DEFAULT_BRIGHTNESS;
    if (nvs_get_u8(nvs, DISPLAY_NVS_BRIGHTNESS_KEY, &stored) == ESP_OK && stored <= 100) {
        percent = stored;
    }
    nvs_close(nvs);
    return percent;
}

static esp_err_t display_read_brightness(float *value)
{
    if (!display_handle) return ESP_ERR_INVALID_STATE;
    if (atomic_flag_test_and_set(&display_brightness_access)) return ESP_ERR_INVALID_STATE;
    uint8_t percent = 0;
    const esp_err_t error = solar_os_board_display_get_brightness(display_handle, &percent);
    *value = error == ESP_ERR_NOT_SUPPORTED ? display_brightness : percent;
    atomic_flag_clear(&display_brightness_access);
    return error;
}

static esp_err_t display_write_brightness(uint8_t percent)
{
    if (!display_handle) return ESP_ERR_INVALID_STATE;
    /* Follow-mode providers can call other services. Refuse a simultaneous
     * or reentrant brightness write until hardware, follow mode and NVS agree. */
    if (atomic_flag_test_and_set(&display_brightness_access)) return ESP_ERR_INVALID_STATE;
    esp_err_t error = solar_os_board_display_set_brightness(display_handle, percent);
    if (error == ESP_OK) {
        display_brightness = percent;
        const esp_err_t follow_error = solar_os_backlight_display_changed(percent);
        if (follow_error != ESP_OK)
            SOLAR_OS_LOGW("display", "follow backlight failed: %s", esp_err_to_name(follow_error));
        error = display_save_brightness(percent);
    }
    atomic_flag_clear(&display_brightness_access);
    return error;
}

static esp_err_t display_parameter_get_brightness(void *user, float *value)
{
    (void)user;
    return display_read_brightness(value);
}

static esp_err_t display_parameter_set_brightness(void *user, float value)
{
    (void)user;
    return display_write_brightness((uint8_t)value);
}

static void display_register_brightness(void)
{
    if (!solar_os_board_display_brightness_supported(display_handle) ||
        display_brightness_registration.token) return;
    const solar_os_parameter_definition_t parameter = {
        .name = DISPLAY_BRIGHTNESS_PARAMETER_NAME, .label = "Display brightness", .unit = "%",
        .minimum = 0, .maximum = 100, .step = 1, .curve = SOLAR_OS_PARAMETER_CURVE_LINEAR,
        .get = display_parameter_get_brightness, .set = display_parameter_set_brightness,
    };
    const esp_err_t error = solar_os_parameters_register(DISPLAY_BRIGHTNESS_PARAMETER_OWNER,
        &parameter, 1, &display_brightness_registration);
    if (error != ESP_OK)
        SOLAR_OS_LOGW("display", "brightness parameter unavailable: %s", esp_err_to_name(error));
}
#endif

static bool display_target_name_valid(const char *name, size_t max_len)
{
    return name != NULL && name[0] != '\0' && strnlen(name, max_len) < max_len;
}

static bool display_owner_valid(const char *owner)
{
    return owner != NULL &&
        owner[0] != '\0' &&
        strnlen(owner, SOLAR_OS_DISPLAY_TARGET_OWNER_MAX) < SOLAR_OS_DISPLAY_TARGET_OWNER_MAX;
}

static int display_find_slot_locked(const char *name)
{
    if (name == NULL) {
        return -1;
    }
    for (size_t i = 0; i < SOLAR_OS_DISPLAY_TARGET_MAX; i++) {
        if (display_targets[i].active && strcmp(display_targets[i].target.name, name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static int display_find_slot_by_u8g2_locked(const u8g2_t *u8g2)
{
    if (u8g2 == NULL) {
        return -1;
    }
    for (size_t i = 0; i < SOLAR_OS_DISPLAY_TARGET_MAX; i++) {
        if (display_targets[i].active && display_targets[i].target.u8g2 == u8g2) {
            return (int)i;
        }
    }
    return -1;
}

bool solar_os_display_is_epaper(const u8g2_t *u8g2)
{
    portENTER_CRITICAL(&display_targets_lock);
    const int index = u8g2 != NULL ? display_find_slot_by_u8g2_locked(u8g2) :
        display_find_slot_locked(SOLAR_OS_DISPLAY_PRIMARY_TARGET);
    const bool epaper = index >= 0 && display_targets[index].target.epaper;
    portEXIT_CRITICAL(&display_targets_lock);
    return epaper;
}

static int display_find_slot_by_buffer_locked(const uint8_t *buffer)
{
    if (buffer == NULL) {
        return -1;
    }
    for (size_t i = 0; i < SOLAR_OS_DISPLAY_TARGET_MAX; i++) {
        if (display_targets[i].active &&
            display_targets[i].target.u8g2 != NULL &&
            u8g2_GetBufferPtr(display_targets[i].target.u8g2) == buffer) {
            return (int)i;
        }
    }
    return -1;
}

static int display_alloc_slot_locked(void)
{
    for (size_t i = 0; i < SOLAR_OS_DISPLAY_TARGET_MAX; i++) {
        if (!display_targets[i].active && display_targets[i].refs == 0U) {
            return (int)i;
        }
    }
    return -1;
}

static bool display_snapshot_slot(size_t slot_index, uint32_t generation,
                                  solar_os_display_target_t *target)
{
    if (target == NULL || slot_index >= SOLAR_OS_DISPLAY_TARGET_MAX) {
        return false;
    }

#if SOLAR_OS_BOARD_HAS_DISPLAY
    solar_os_board_display_t *board_display = NULL;
#endif
    portENTER_CRITICAL(&display_targets_lock);
    display_target_slot_t *slot = &display_targets[slot_index];
    if (!slot->active || slot->generation != generation) {
        portEXIT_CRITICAL(&display_targets_lock);
        return false;
    }
    slot->refs++;
    *target = slot->target;
#if SOLAR_OS_BOARD_HAS_DISPLAY
    board_display = slot->board_display;
#endif
    portEXIT_CRITICAL(&display_targets_lock);

    const bool prefer_mono = display_prefers_mono(slot);
#if SOLAR_OS_BOARD_HAS_DISPLAY
    if (board_display != NULL) {
        strlcpy(target->driver,
                solar_os_board_display_driver_name(board_display),
                sizeof(target->driver));
        strlcpy(target->controller,
                solar_os_board_display_controller(board_display),
                sizeof(target->controller));
        target->ready = solar_os_board_display_ready(board_display);
        target->brightness_supported = solar_os_board_display_brightness_supported(board_display);
        target->u8g2 = solar_os_board_display_u8g2(board_display);
    }
#endif

    bool valid = false;
    portENTER_CRITICAL(&display_targets_lock);
    slot = &display_targets[slot_index];
    if (slot->active && slot->generation == generation) {
#if SOLAR_OS_BOARD_HAS_DISPLAY
        if (board_display != NULL) {
            strlcpy(slot->target.driver, target->driver, sizeof(slot->target.driver));
            strlcpy(slot->target.controller, target->controller, sizeof(slot->target.controller));
            slot->target.ready = target->ready;
            slot->target.brightness_supported = target->brightness_supported;
            slot->target.u8g2 = target->u8g2;
        }
#endif
        *target = slot->target;
        target->prefer_mono = prefer_mono;
        target->native_width = target->width;
        target->native_height = target->height;
        const bool rotated = target->u8g2->cb == U8G2_R1 || target->u8g2->cb == U8G2_R3;
        target->width = (rotated ? slot->scale.physical_info->pixel_height :
            slot->scale.physical_info->pixel_width) / slot->scale.factor;
        target->height = (rotated ? slot->scale.physical_info->pixel_width :
            slot->scale.physical_info->pixel_height) / slot->scale.factor;
        target->panel = slot->geometry.panel;
        target->canvas = slot->geometry.canvas;
        valid = true;
    }
    if (slot->generation == generation && slot->refs > 0) {
        slot->refs--;
    }
    portEXIT_CRITICAL(&display_targets_lock);
    return valid;
}

static void display_init_slot_gfx(display_target_slot_t *slot)
{
    if (slot == NULL) {
        return;
    }

    solar_os_gfx_init(&slot->gfx, slot->target.u8g2);
    solar_os_gfx_set_black_is_one(&slot->gfx, slot->target.black_is_one);
    solar_os_gfx_set_palette_inverted(&slot->gfx, slot->palette_inverted);
}

#if SOLAR_OS_BOARD_HAS_DISPLAY
static esp_err_t display_board_set_colors(void *context, uint32_t foreground,
    uint32_t background)
{
    return solar_os_board_display_set_colors(context, foreground, background);
}

static esp_err_t display_board_present_canvas(void *context,
    const solar_os_display_mono_canvas_t *canvas)
{
    solar_os_board_display_t *display = context;
    return display->ops->present_canvas(display,canvas);
}

static esp_err_t display_register_board_target(solar_os_board_display_t *display)
{
    solar_os_display_target_t target = {0};
    strlcpy(target.name, DISPLAY_BOARD_TARGET_NAME, sizeof(target.name));
    strlcpy(target.source, DISPLAY_BOARD_SOURCE, sizeof(target.source));
    strlcpy(target.driver, solar_os_board_display_driver_name(display), sizeof(target.driver));
    strlcpy(target.controller, solar_os_board_display_controller(display), sizeof(target.controller));
    strlcpy(target.role, DISPLAY_BOARD_ROLE, sizeof(target.role));
    target.width = solar_os_board_display_width(display);
    target.height = solar_os_board_display_height(display);
    target.round = display->round;
    target.ready = solar_os_board_display_ready(display);
    target.epaper = display->epaper;
    target.brightness_supported = solar_os_board_display_brightness_supported(display);
    target.surface_formats = solar_os_board_display_surface_formats(display);
    target.frame_formats = solar_os_board_display_frame_formats(display);
    target.preferred_stream_fps =
        solar_os_board_display_preferred_stream_fps(display);
    target.max_stream_pixels_per_second =
        solar_os_board_display_max_stream_pixels_per_second(display);
    target.u8g2 = solar_os_board_display_u8g2(display);
    if (display->ops->set_colors) {
        target.set_colors = display_board_set_colors;
        target.color_context = display;
    }
    if (display->ops->present_canvas) {
        target.present_canvas = display_board_present_canvas;
        target.canvas_context = display;
    }
    if (display->ops->relax != NULL) {
        target.relax = display_board_relax;
        target.relax_context = display;
    }
    if (target.surface_formats != 0U) {
        target.surface_context = display;
        target.present_surface = display_board_present_surface;
    }
    if (target.frame_formats != 0U) {
        target.frame_context = display;
        target.present_frame = display_board_present_frame;
    }

    const esp_err_t err = solar_os_display_register_target(&target);
    if (err != ESP_OK) {
        return err;
    }

    portENTER_CRITICAL(&display_targets_lock);
    const int slot_index = display_find_slot_locked(DISPLAY_BOARD_TARGET_NAME);
    if (slot_index >= 0) {
        display_targets[slot_index].board_display = display;
    }
    portEXIT_CRITICAL(&display_targets_lock);
    return ESP_OK;
}
#endif

esp_err_t solar_os_display_init(solar_os_board_display_t *display)
{
#if !SOLAR_OS_BOARD_HAS_DISPLAY
    (void)display;
    return ESP_ERR_NOT_SUPPORTED;
#else
    if (display == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    ESP_RETURN_ON_ERROR(display_register_board_target(display), "display", "register board target failed");
    display_handle = display;

    display_brightness = display_load_brightness();
    const esp_err_t err = solar_os_board_display_set_brightness(display_handle, display_brightness);
    if (err == ESP_ERR_NOT_SUPPORTED) {
        return ESP_OK;
    }
    if (err == ESP_OK) (void)solar_os_backlight_display_changed(display_brightness);
    display_register_brightness();
    return err;
#endif
}

esp_err_t solar_os_display_register_target(const solar_os_display_target_t *target)
{
    const bool has_any_mode_callback = target != NULL &&
        (target->controller_mode != NULL ||
         target->controller_mode_values != NULL ||
         target->set_controller_mode != NULL);
    const bool has_any_surface_callback = target != NULL &&
        (target->surface_formats != 0U || target->surface_context != NULL ||
         target->present_surface != NULL);
    const bool has_any_frame_callback = target != NULL &&
        (target->frame_formats != 0U || target->frame_context != NULL ||
         target->present_frame != NULL);
    if (target == NULL ||
        !display_target_name_valid(target->name, sizeof(target->name)) ||
        !display_target_name_valid(target->source, sizeof(target->source)) ||
        !display_target_name_valid(target->driver, sizeof(target->driver)) ||
        target->width == 0 ||
        target->height == 0 ||
        target->u8g2 == NULL ||
        target->width != u8g2_GetDisplayWidth(target->u8g2) ||
        target->height != u8g2_GetDisplayHeight(target->u8g2) ||
        u8g2_GetBufferPtr(target->u8g2) == NULL ||
        (has_any_surface_callback &&
         (target->surface_formats == 0U || target->surface_context == NULL ||
          target->present_surface == NULL)) ||
        (has_any_frame_callback &&
         (target->frame_formats == 0U || target->frame_context == NULL ||
          target->present_frame == NULL || target->preferred_stream_fps == 0U)) ||
        (has_any_mode_callback &&
         (target->controller_context == NULL ||
          target->controller_mode == NULL ||
          target->controller_mode_values == NULL ||
          target->set_controller_mode == NULL))) {
        return ESP_ERR_INVALID_ARG;
    }
    SemaphoreHandle_t present_mutex = xSemaphoreCreateMutex();
    if (present_mutex == NULL) {
        return ESP_ERR_NO_MEM;
    }
    SemaphoreHandle_t terminal_render_mutex = xSemaphoreCreateMutex();
    if (terminal_render_mutex == NULL) {
        vSemaphoreDelete(present_mutex);
        return ESP_ERR_NO_MEM;
    }
    const SemaphoreHandle_t colors = display_colors_begin();
    if (!colors) {
        vSemaphoreDelete(terminal_render_mutex);
        vSemaphoreDelete(present_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    if (target->set_colors != NULL) {
        /* The caller still owns this unpublished target, so no other
         * presentation or detach can access its context yet. */
        const solar_os_display_theme_v1_t theme = display_theme_snapshot();
        const esp_err_t err = target->set_colors(target->color_context,
            theme.foreground_rgb888, theme.background_rgb888);
        if (err != ESP_OK) {
            xSemaphoreGive(colors);
            vSemaphoreDelete(terminal_render_mutex);
            vSemaphoreDelete(present_mutex);
            return err;
        }
    }
    solar_os_terminal_profile_t terminal_profile;
    const unsigned saved_preferences = solar_os_terminal_profile_load_preferences(&terminal_profile);
    terminal_profile.orientation_degrees = solar_os_terminal_profile_load_display_orientation(
        target->name, terminal_profile.orientation_degrees);

    portENTER_CRITICAL(&display_targets_lock);
    if (display_find_slot_locked(target->name) >= 0 ||
        display_find_slot_by_u8g2_locked(target->u8g2) >= 0 ||
        display_find_slot_by_buffer_locked(u8g2_GetBufferPtr(target->u8g2)) >= 0) {
        portEXIT_CRITICAL(&display_targets_lock);
        xSemaphoreGive(colors);
        vSemaphoreDelete(terminal_render_mutex);
        vSemaphoreDelete(present_mutex);
        return ESP_ERR_INVALID_STATE;
    }

    const int slot_index = display_alloc_slot_locked();
    if (slot_index < 0) {
        portEXIT_CRITICAL(&display_targets_lock);
        xSemaphoreGive(colors);
        vSemaphoreDelete(terminal_render_mutex);
        vSemaphoreDelete(present_mutex);
        return ESP_ERR_NO_MEM;
    }

    display_target_slot_t *slot = &display_targets[slot_index];
    const uint32_t generation = slot->generation + 1U;
    memset(slot, 0, sizeof(*slot));
    slot->generation = generation != 0 ? generation : 1U;
    slot->active = true;
    slot->terminal_render_mutex = terminal_render_mutex;
    slot->present_mutex = present_mutex;
    slot->target = *target;
    slot->target.name[sizeof(slot->target.name) - 1] = '\0';
    slot->target.source[sizeof(slot->target.source) - 1] = '\0';
    slot->target.driver[sizeof(slot->target.driver) - 1] = '\0';
    slot->target.controller[sizeof(slot->target.controller) - 1] = '\0';
    slot->target.role[sizeof(slot->target.role) - 1] = '\0';
    slot->target.owner[0] = '\0';
    slot->target.base_rotation = target->u8g2->cb;
    solar_os_display_scale_init(&slot->scale, target->u8g2);
    slot->scale.present_canvas = target->present_canvas;
    slot->scale.canvas_context = target->canvas_context;
    solar_os_display_geometry_init(&slot->geometry, slot->scale.physical_info->pixel_width,
        slot->scale.physical_info->pixel_height, target->round);
    display_update_mono_theme(slot);
    u8g2_SetUserPtr(target->u8g2, &slot->geometry);
    solar_os_display_geometry_sync_rotation(target->u8g2);
    solar_os_display_geometry_t terminal_geometry = slot->geometry;
    const uint16_t rotation =
        (terminal_geometry.rotation + terminal_profile.orientation_degrees) % 360U;
    solar_os_display_geometry_update(&terminal_geometry, rotation, 1);
    slot->terminal_profile = terminal_profile;
    solar_os_terminal_profile_apply_canvas_defaults(&slot->terminal_profile, saved_preferences,
        terminal_geometry.canvas.width, terminal_geometry.canvas.height);
    slot->palette_inverted = terminal_profile.palette_inverted;
    display_init_slot_gfx(slot);
    portEXIT_CRITICAL(&display_targets_lock);
    xSemaphoreGive(colors);
    const uint8_t saved_scale = solar_os_terminal_profile_load_scale(target->name);
    if (saved_scale > 1U && saved_scale <= SOLAR_OS_DISPLAY_SCALE_MAX) {
        terminal_profile.scale = saved_scale;
        solar_os_display_geometry_update(&terminal_geometry, rotation, saved_scale);
        solar_os_terminal_profile_apply_canvas_defaults(&terminal_profile, saved_preferences,
            terminal_geometry.canvas.width, terminal_geometry.canvas.height);
        (void)solar_os_display_set_terminal_profile(target->name, &terminal_profile);
    }
    return ESP_OK;
}

esp_err_t solar_os_display_unregister_target(const char *name)
{
    const char *names[] = {name};
    return solar_os_display_unregister_targets(names, 1U);
}

static esp_err_t display_unregister_targets(const char *const *names,
                                             size_t count, const u8g2_t *canvas)
{
    if (names == NULL || count == 0U || count > SOLAR_OS_DISPLAY_TARGET_MAX) {
        return ESP_ERR_INVALID_ARG;
    }

    size_t slot_indices[SOLAR_OS_DISPLAY_TARGET_MAX];
    SemaphoreHandle_t terminal_render_mutexes[SOLAR_OS_DISPLAY_TARGET_MAX] = {0};
    SemaphoreHandle_t present_mutexes[SOLAR_OS_DISPLAY_TARGET_MAX] = {0};
    uint8_t *overlay_buffers[SOLAR_OS_DISPLAY_TARGET_MAX] = {0};

    portENTER_CRITICAL(&display_targets_lock);
    for (size_t i = 0U; i < count; i++) {
        if (!display_target_name_valid(names[i],
                                       SOLAR_OS_DISPLAY_TARGET_NAME_MAX)) {
            portEXIT_CRITICAL(&display_targets_lock);
            return ESP_ERR_INVALID_ARG;
        }
        const int slot_index = display_find_slot_locked(names[i]);
        if (slot_index < 0) {
            portEXIT_CRITICAL(&display_targets_lock);
            return ESP_ERR_NOT_FOUND;
        }
        for (size_t previous = 0U; previous < i; previous++) {
            if (slot_indices[previous] == (size_t)slot_index) {
                portEXIT_CRITICAL(&display_targets_lock);
                return ESP_ERR_INVALID_ARG;
            }
        }
        display_target_slot_t *slot = &display_targets[slot_index];
        if (canvas && slot->target.u8g2 != canvas) {
            portEXIT_CRITICAL(&display_targets_lock);
            return ESP_ERR_NOT_FOUND;
        }
        if (slot->claim_refs != 0U || slot->refs != 0U ||
            slot->target.owner[0] != '\0' || slot->export_buffer != NULL) {
            portEXIT_CRITICAL(&display_targets_lock);
            return ESP_ERR_INVALID_STATE;
        }
        slot_indices[i] = (size_t)slot_index;
    }

    for (size_t i = 0U; i < count; i++) {
        display_target_slot_t *slot = &display_targets[slot_indices[i]];
        terminal_render_mutexes[i] = slot->terminal_render_mutex;
        present_mutexes[i] = slot->present_mutex;
        overlay_buffers[i] = slot->overlay_buffer;
        slot->active = false;
        slot->refs = 1;
    }
    portEXIT_CRITICAL(&display_targets_lock);

    for (size_t i = 0U; i < count; i++) {
        display_target_slot_t *slot = &display_targets[slot_indices[i]];
        solar_os_display_scale_destroy(&slot->scale);
        u8g2_SetUserPtr(slot->target.u8g2, NULL);
        portENTER_CRITICAL(&display_targets_lock);
        const uint32_t generation = slot->generation;
        memset(slot, 0, sizeof(*slot));
        slot->generation = generation;
        portEXIT_CRITICAL(&display_targets_lock);
        if (present_mutexes[i] != NULL) {
            vSemaphoreDelete(present_mutexes[i]);
        }
        if (terminal_render_mutexes[i] != NULL) {
            vSemaphoreDelete(terminal_render_mutexes[i]);
        }
        solar_os_memory_free(overlay_buffers[i]);
    }
    return ESP_OK;
}

esp_err_t solar_os_display_unregister_targets(const char *const *names, size_t count)
{ return display_unregister_targets(names, count, NULL); }

esp_err_t solar_os_display_unregister_target_owned(const char *name, const u8g2_t *canvas)
{
    if (!canvas) return ESP_ERR_INVALID_ARG;
    const char *names[] = {name};
    return display_unregister_targets(names, 1U, canvas);
}

size_t solar_os_display_target_count(void)
{
    size_t count = 0;
    portENTER_CRITICAL(&display_targets_lock);
    for (size_t i = 0; i < SOLAR_OS_DISPLAY_TARGET_MAX; i++) {
        if (display_targets[i].active) {
            count++;
        }
    }
    portEXIT_CRITICAL(&display_targets_lock);
    return count;
}

bool solar_os_display_get_target(size_t index, solar_os_display_target_t *target)
{
    size_t current = 0;
    if (target == NULL) {
        return false;
    }

    size_t slot_index = SOLAR_OS_DISPLAY_TARGET_MAX;
    uint32_t generation = 0U;
    portENTER_CRITICAL(&display_targets_lock);
    for (size_t i = 0; i < SOLAR_OS_DISPLAY_TARGET_MAX; i++) {
        if (!display_targets[i].active) {
            continue;
        }
        if (current++ == index) {
            slot_index = i;
            generation = display_targets[i].generation;
            break;
        }
    }
    portEXIT_CRITICAL(&display_targets_lock);
    return display_snapshot_slot(slot_index, generation, target);
}

bool solar_os_display_find_target(const char *name, solar_os_display_target_t *target)
{
    if (target == NULL) {
        return false;
    }

    portENTER_CRITICAL(&display_targets_lock);
    const int slot_index = display_find_slot_locked(name);
    const uint32_t generation = slot_index >= 0 ? display_targets[slot_index].generation : 0U;
    portEXIT_CRITICAL(&display_targets_lock);
    if (slot_index < 0) {
        return false;
    }
    return display_snapshot_slot((size_t)slot_index, generation, target);
}

bool solar_os_display_target_name_for_u8g2(const u8g2_t *u8g2,
                                           char *name,
                                           size_t name_len)
{
    if (u8g2 == NULL || name == NULL || name_len == 0) {
        return false;
    }

    name[0] = '\0';
    portENTER_CRITICAL(&display_targets_lock);
    const int slot_index = display_find_slot_by_u8g2_locked(u8g2);
    if (slot_index >= 0) {
        strlcpy(name, display_targets[slot_index].target.name, name_len);
    }
    portEXIT_CRITICAL(&display_targets_lock);
    return slot_index >= 0;
}

esp_err_t solar_os_display_get_terminal_profile(
    const char *name,
    solar_os_terminal_profile_t *profile)
{
    if (!display_target_name_valid(name, SOLAR_OS_DISPLAY_TARGET_NAME_MAX) ||
        profile == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    portENTER_CRITICAL(&display_targets_lock);
    const int slot_index = display_find_slot_locked(name);
    if (slot_index < 0) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_NOT_FOUND;
    }
    *profile = display_targets[slot_index].terminal_profile;
    portEXIT_CRITICAL(&display_targets_lock);
    return ESP_OK;
}

static bool display_profile_orientation_allowed(const display_target_slot_t *slot,
    const solar_os_terminal_profile_t *profile)
{
    return !slot->orientation_locked ||
        profile->orientation_degrees == slot->terminal_profile.orientation_degrees;
}

esp_err_t solar_os_display_set_terminal_profile(
    const char *name,
    const solar_os_terminal_profile_t *profile)
{
    if (!display_target_name_valid(name, SOLAR_OS_DISPLAY_TARGET_NAME_MAX) ||
        !solar_os_terminal_profile_is_valid(profile)) {
        return ESP_ERR_INVALID_ARG;
    }

    portENTER_CRITICAL(&display_targets_lock);
    const int slot_index = display_find_slot_locked(name);
    if (slot_index < 0) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_NOT_FOUND;
    }
    display_target_slot_t *slot = &display_targets[slot_index];
    const uint8_t factor = profile->scale ? profile->scale : 1;
    if (!display_profile_orientation_allowed(slot, profile)) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_INVALID_STATE;
    }
    if (factor > SOLAR_OS_DISPLAY_SCALE_MAX ||
        (factor != slot->scale.factor &&
         (slot->terminal_blocked || slot->overlay_active || slot->relax_active || slot->power_state_active))) {
        portEXIT_CRITICAL(&display_targets_lock);
        return factor > SOLAR_OS_DISPLAY_SCALE_MAX ? ESP_ERR_INVALID_ARG : ESP_ERR_INVALID_STATE;
    }
    slot->refs++;
    const uint32_t generation = slot->generation;
    SemaphoreHandle_t mutex = slot->present_mutex;
    portEXIT_CRITICAL(&display_targets_lock);
    if (xSemaphoreTake(mutex, portMAX_DELAY) != pdTRUE) {
        display_release_slot_ref(slot_index, generation);
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = ESP_OK;
    if (slot->layer && (factor != slot->scale.factor ||
        profile->orientation_degrees != slot->terminal_profile.orientation_degrees))
        display_clear_layer_locked(slot);
    if (factor != slot->scale.factor) {
        portENTER_CRITICAL(&display_targets_lock);
        const bool busy = slot->terminal_blocked || slot->overlay_active ||
            slot->relax_active || slot->power_state_active ||
            strncmp(slot->target.owner, "display-layout:", 15U) == 0;
        portEXIT_CRITICAL(&display_targets_lock);
        err = busy ? ESP_ERR_INVALID_STATE : solar_os_display_scale_prepare(&slot->scale, factor);
        if (err == ESP_OK) {
            solar_os_gfx_release_surface(&slot->gfx);
            solar_os_display_scale_apply(&slot->scale, factor);
        }
    }
    if (err == ESP_OK) {
        solar_os_display_geometry_update(&slot->geometry, slot->geometry.rotation, factor);
        portENTER_CRITICAL(&display_targets_lock);
        slot->terminal_profile = *profile;
        slot->terminal_profile.scale = factor;
        slot->palette_inverted = profile->palette_inverted;
        slot->terminal_epoch++;
        solar_os_gfx_set_palette_inverted(&slot->gfx, profile->palette_inverted);
        portEXIT_CRITICAL(&display_targets_lock);
    }
    xSemaphoreGive(mutex);
    display_release_slot_ref(slot_index, generation);
    return err;
}

static esp_err_t display_change_canvas(const char *name, const solar_os_display_rect_t *canvas,
                                        solar_os_display_canvas_snapshot_t *previous,
                                        const solar_os_display_canvas_snapshot_t *restore)
{
    if (!display_target_name_valid(name, SOLAR_OS_DISPLAY_TARGET_NAME_MAX)) return ESP_ERR_INVALID_ARG;
    portENTER_CRITICAL(&display_targets_lock);
    const int index = display_find_slot_locked(name);
    if (index < 0) { portEXIT_CRITICAL(&display_targets_lock); return ESP_ERR_NOT_FOUND; }
    display_target_slot_t *slot = &display_targets[index];
    const uint32_t generation = slot->generation;
    if (restore && restore->generation != generation) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_NOT_FOUND;
    }
    slot->refs++;
    portEXIT_CRITICAL(&display_targets_lock);
    xSemaphoreTake(slot->present_mutex, portMAX_DELAY);
    portENTER_CRITICAL(&display_targets_lock);
    const bool busy = slot->terminal_blocked || slot->overlay_active || slot->relax_active ||
        slot->power_state_active || slot->layer || strncmp(slot->target.owner, "display-layout:", 15U) == 0;
    esp_err_t err = busy ? ESP_ERR_INVALID_STATE : ESP_OK;
    if (err == ESP_OK) {
        const solar_os_display_rect_t native_canvas = slot->geometry.native_canvas;
        if (restore) {
            slot->geometry.native_canvas = restore->native_canvas;
            solar_os_display_geometry_update(&slot->geometry, slot->geometry.rotation, slot->geometry.scale);
        } else if (!solar_os_display_geometry_set_canvas(&slot->geometry, canvas)) {
            err = ESP_ERR_INVALID_ARG;
        }
        if (err == ESP_OK) {
            slot->terminal_epoch++;
            if (previous) *previous = (solar_os_display_canvas_snapshot_t){native_canvas, generation};
        }
    }
    portEXIT_CRITICAL(&display_targets_lock);
    xSemaphoreGive(slot->present_mutex);
    display_release_slot_ref(index, generation);
    return err;
}

esp_err_t solar_os_display_set_canvas(const char *name, const solar_os_display_rect_t *canvas,
                                       solar_os_display_canvas_snapshot_t *previous)
{
    return display_change_canvas(name, canvas, previous, NULL);
}

esp_err_t solar_os_display_restore_canvas(const char *name,
                                           const solar_os_display_canvas_snapshot_t *previous)
{
    if (!previous) return ESP_ERR_INVALID_ARG;
    return display_change_canvas(name, NULL, NULL, previous);
}

esp_err_t solar_os_display_claim(const char *name,
                                 const char *owner,
                                 char *busy_owner,
                                 size_t busy_owner_len)
{
    if (!display_target_name_valid(name, SOLAR_OS_DISPLAY_TARGET_NAME_MAX) ||
        !display_owner_valid(owner)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (busy_owner != NULL && busy_owner_len > 0) {
        busy_owner[0] = '\0';
    }

    portENTER_CRITICAL(&display_targets_lock);
    const int slot_index = display_find_slot_locked(name);
    const uint32_t generation = slot_index >= 0 ? display_targets[slot_index].generation : 0;
    portEXIT_CRITICAL(&display_targets_lock);

    solar_os_display_target_t target;
    if (slot_index < 0 || !display_snapshot_slot((size_t)slot_index, generation, &target))
        return ESP_ERR_NOT_FOUND;
    if (!target.ready || !target.u8g2) return ESP_ERR_INVALID_STATE;

    portENTER_CRITICAL(&display_targets_lock);
    display_target_slot_t *slot = &display_targets[slot_index];
    if (!slot->active || slot->generation != generation) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_NOT_FOUND;
    }
    if (slot->target.owner[0] != '\0' && strcmp(slot->target.owner, owner) != 0) {
        if (busy_owner != NULL && busy_owner_len > 0) {
            strlcpy(busy_owner, slot->target.owner, busy_owner_len);
        }
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_INVALID_STATE;
    }

    const bool first_claim = slot->claim_refs == 0;
    strlcpy(slot->target.owner, owner, sizeof(slot->target.owner));
    slot->claim_refs++;
    if (first_claim) {
        display_init_slot_gfx(slot);
    }
    portEXIT_CRITICAL(&display_targets_lock);
    return ESP_OK;
}

esp_err_t solar_os_display_open_gfx(const char *name,
                                    const char *owner,
                                    solar_os_gfx_t **gfx,
                                    char *busy_owner,
                                    size_t busy_owner_len)
{
    if (gfx == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *gfx = NULL;

    esp_err_t err = solar_os_display_claim(name, owner, busy_owner, busy_owner_len);
    if (err != ESP_OK) {
        return err;
    }

    portENTER_CRITICAL(&display_targets_lock);
    const int slot_index = display_find_slot_locked(name);
    if (slot_index < 0) {
        portEXIT_CRITICAL(&display_targets_lock);
        (void)solar_os_display_release(name, owner);
        return ESP_ERR_NOT_FOUND;
    }
    display_target_slot_t *slot = &display_targets[slot_index];
    solar_os_gfx_t *opened_gfx = &slot->gfx;
    const uint32_t surface_formats = slot->target.surface_formats;
    *gfx = opened_gfx;
    portEXIT_CRITICAL(&display_targets_lock);
    solar_os_display_target_t target;
    if (solar_os_display_find_target(name,&target) && !target.prefer_mono &&
        (surface_formats & SOLAR_OS_DISPLAY_FORMAT_INDEX8_BIT) != 0U) {
        (void)solar_os_gfx_enable_index8(opened_gfx);
    }
    return ESP_OK;
}

esp_err_t solar_os_display_release(const char *name, const char *owner)
{
    if (!display_target_name_valid(name, SOLAR_OS_DISPLAY_TARGET_NAME_MAX) ||
        !display_owner_valid(owner)) {
        return ESP_ERR_INVALID_ARG;
    }

    void *surface_storage = NULL;
    portENTER_CRITICAL(&display_targets_lock);
    const int slot_index = display_find_slot_locked(name);
    if (slot_index < 0) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_NOT_FOUND;
    }
    display_target_slot_t *slot = &display_targets[slot_index];
    if (slot->target.owner[0] == '\0') {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_OK;
    }
    if (strcmp(slot->target.owner, owner) != 0) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_INVALID_STATE;
    }

    if (slot->claim_refs > 0) {
        slot->claim_refs--;
    }
    if (slot->claim_refs == 0) {
        slot->orientation_locked = false;
        if (slot->terminal_blocked) {
            slot->terminal_blocked = false;
            ++slot->terminal_epoch;
        }
        slot->target.owner[0] = '\0';
        surface_storage = solar_os_gfx_detach_surface_storage(&slot->gfx);
        display_init_slot_gfx(slot);
    }
    portEXIT_CRITICAL(&display_targets_lock);
    solar_os_memory_free(surface_storage);
    return ESP_OK;
}

esp_err_t solar_os_display_set_claim_policy(const char *name, const char *owner,
                                           uint32_t mask, uint32_t values)
{
    const uint32_t allowed = SOLAR_OS_DISPLAY_CLAIM_BLOCK_TERMINAL | SOLAR_OS_DISPLAY_CLAIM_LOCK_ORIENTATION;
    if (!display_target_name_valid(name, SOLAR_OS_DISPLAY_TARGET_NAME_MAX) ||
        !display_owner_valid(owner) || (mask & ~allowed) || (values & ~mask))
        return ESP_ERR_INVALID_ARG;

    portENTER_CRITICAL(&display_targets_lock);
    const int index = display_find_slot_locked(name);
    esp_err_t error = ESP_ERR_NOT_FOUND;
    if (index >= 0) {
        display_target_slot_t *slot = &display_targets[index];
        error = ESP_ERR_INVALID_STATE;
        if (slot->claim_refs && !strcmp(slot->target.owner, owner)) {
            if (mask & SOLAR_OS_DISPLAY_CLAIM_BLOCK_TERMINAL) {
                const bool blocked = (values & SOLAR_OS_DISPLAY_CLAIM_BLOCK_TERMINAL) != 0;
                if (slot->terminal_blocked != blocked) {
                    slot->terminal_blocked = blocked;
                    ++slot->terminal_epoch;
                }
            }
            if (mask & SOLAR_OS_DISPLAY_CLAIM_LOCK_ORIENTATION)
                slot->orientation_locked = (values & SOLAR_OS_DISPLAY_CLAIM_LOCK_ORIENTATION) != 0;
            error = ESP_OK;
        }
    }
    portEXIT_CRITICAL(&display_targets_lock);
    return error;
}

esp_err_t solar_os_display_set_terminal_blocked(const char *name, const char *owner, bool blocked)
{
    const uint32_t flag = SOLAR_OS_DISPLAY_CLAIM_BLOCK_TERMINAL;
    return solar_os_display_set_claim_policy(name, owner, flag, blocked ? flag : 0);
}

esp_err_t solar_os_display_set_orientation_locked(const char *name, const char *owner, bool locked)
{
    const uint32_t flag = SOLAR_OS_DISPLAY_CLAIM_LOCK_ORIENTATION;
    return solar_os_display_set_claim_policy(name, owner, flag, locked ? flag : 0);
}

/* Retain the target across the wait and framebuffer access. The render mutex
 * is separate from present_mutex because a terminal render also presents. */
static bool display_terminal_lock(const u8g2_t *u8g2, int *index)
{
    portENTER_CRITICAL(&display_targets_lock);
    *index = display_find_slot_by_u8g2_locked(u8g2);
    if (*index < 0) {
        portEXIT_CRITICAL(&display_targets_lock);
        return true;
    }
    display_target_slot_t *slot = &display_targets[*index];
    slot->refs++;
    const uint32_t generation = slot->generation;
    portEXIT_CRITICAL(&display_targets_lock);
    if (xSemaphoreTake(slot->terminal_render_mutex, portMAX_DELAY) != pdTRUE) {
        display_release_slot_ref(*index, generation);
        *index = -1;
        return false;
    }
    return true;
}

static void display_terminal_unlock(int index)
{
    if (index < 0) {
        return;
    }
    display_target_slot_t *slot = &display_targets[index];
    const uint32_t generation = slot->generation;
    xSemaphoreGive(slot->terminal_render_mutex);
    display_release_slot_ref(index, generation);
}

bool solar_os_display_hold_terminal(const u8g2_t *u8g2, bool hold)
{
    int index;
    if (!display_terminal_lock(u8g2, &index) || index < 0) {
        return false;
    }
    bool changed = false;
    portENTER_CRITICAL(&display_targets_lock);
    display_target_slot_t *slot = &display_targets[index];
    if (hold && slot->terminal_holds < UINT8_MAX) {
        slot->terminal_holds++;
        slot->refs++;
        changed = true;
    } else if (!hold && slot->terminal_holds > 0) {
        /* A new epoch makes every terminal here repaint in full. */
        if (--slot->terminal_holds == 0) {
            ++slot->terminal_epoch;
        }
        slot->refs--;
        changed = true;
    }
    portEXIT_CRITICAL(&display_targets_lock);
    display_terminal_unlock(index);
    return changed;
}

bool solar_os_display_terminal_draw_state(const u8g2_t *u8g2, uint32_t *epoch)
{
    bool allowed = true;
    if (epoch) *epoch = 0;
    portENTER_CRITICAL(&display_targets_lock);
    const int index = u8g2 ? display_find_slot_by_u8g2_locked(u8g2) : -1;
    if (index >= 0) {
        allowed = !display_targets[index].terminal_blocked &&
            display_targets[index].terminal_holds == 0;
        if (epoch) *epoch = display_targets[index].terminal_epoch;
    }
    portEXIT_CRITICAL(&display_targets_lock);
    return allowed;
}

bool solar_os_display_terminal_begin_draw(const u8g2_t *u8g2, uint32_t *epoch, int *slot_index)
{
    if (!display_terminal_lock(u8g2, slot_index)) {
        return false;
    }
    if (*slot_index < 0) {
        if (epoch) *epoch = 0;
        return true;
    }
    if (!solar_os_display_terminal_draw_state(u8g2, epoch)) {
        display_terminal_unlock(*slot_index);
        *slot_index = -1;
        return false;
    }
    return true;
}

void solar_os_display_terminal_end_draw(int slot_index)
{
    display_terminal_unlock(slot_index);
}

static bool display_relax_cancelled(size_t index, uint32_t generation,
                                     bool (*should_cancel)(void *), void *user)
{
    portENTER_CRITICAL(&display_targets_lock);
    const display_target_slot_t *slot = &display_targets[index];
    bool cancelled = slot->generation != generation || slot->power_state_active;
#if SOLAR_OS_BOARD_HAS_DISPLAY
    cancelled |= slot->board_display == display_handle && display_primary_suspended;
#endif
    portEXIT_CRITICAL(&display_targets_lock);
    return cancelled || (should_cancel != NULL && should_cancel(user));
}

static bool display_relax_hold(size_t index, uint32_t generation,
                                bool (*should_cancel)(void *), void *user,
                                int64_t deadline)
{
    const int64_t hold_until = esp_timer_get_time() + 1000000;
    while (esp_timer_get_time() < hold_until && esp_timer_get_time() < deadline) {
        if (display_relax_cancelled(index, generation, should_cancel, user)) return false;
        TickType_t ticks = pdMS_TO_TICKS(50);
        vTaskDelay(ticks != 0 ? ticks : 1);
    }
    return !display_relax_cancelled(index, generation, should_cancel, user);
}

esp_err_t solar_os_display_relax(const char *name, const char *owner, unsigned seconds,
                                 bool (*should_cancel)(void *), void *user,
                                 solar_os_display_relax_result_t *result,
                                 char *busy_owner, size_t busy_owner_len)
{
    if (result == NULL || seconds < 1 || seconds > 86400) return ESP_ERR_INVALID_ARG;
    *result = (solar_os_display_relax_result_t){0};
    esp_err_t err = solar_os_display_claim(name, owner, busy_owner, busy_owner_len);
    if (err != ESP_OK) return err;

    portENTER_CRITICAL(&display_targets_lock);
    const int found = display_find_slot_locked(name);
    display_target_slot_t *slot = found >= 0 ? &display_targets[found] : NULL;
    if (slot == NULL || slot->power_state_active || slot->overlay_active || slot->relax_active || slot->layer) {
        err = ESP_ERR_INVALID_STATE;
    } else if (slot->target.relax == NULL || slot->target.relax_context == NULL) {
        err = ESP_ERR_NOT_SUPPORTED;
    }
    solar_os_display_target_t target = {0};
    SemaphoreHandle_t mutex = NULL;
    uint32_t generation = 0;
    if (err == ESP_OK) {
        target = slot->target;
        mutex = slot->present_mutex;
        generation = slot->generation;
        slot->relax_active = true;
        slot->refs++;
    }
    portEXIT_CRITICAL(&display_targets_lock);
    if (err != ESP_OK) {
        (void)solar_os_display_release(name, owner);
        return err;
    }

    xSemaphoreTake(mutex, portMAX_DELAY);
    err = target.relax(target.relax_context, SOLAR_OS_DISPLAY_RELAX_BEGIN);
    if (err == ESP_OK) {
        const int64_t deadline = esp_timer_get_time() + (int64_t)seconds * 1000000;
        while (esp_timer_get_time() < deadline) {
            if (display_relax_cancelled((size_t)found, generation, should_cancel, user)) {
                result->cancelled = true;
                break;
            }
            err = target.relax(target.relax_context, SOLAR_OS_DISPLAY_RELAX_BLACK);
            if (err != ESP_OK) break;
            if (!display_relax_hold((size_t)found, generation, should_cancel, user, deadline)) {
                result->cancelled = true;
                break;
            }
            /* Complete the black/white pair even if the requested time ends
             * after black; only cancellation or a hardware error interrupts it.
             */
            err = target.relax(target.relax_context, SOLAR_OS_DISPLAY_RELAX_WHITE);
            if (err != ESP_OK) break;
            ++result->cycles;
            if (!display_relax_hold((size_t)found, generation, should_cancel, user, deadline)) {
                result->cancelled = true;
                break;
            }
        }
        const esp_err_t restore = target.relax(target.relax_context, SOLAR_OS_DISPLAY_RELAX_END);
        if (restore != ESP_OK) err = restore;
    }
    portENTER_CRITICAL(&display_targets_lock);
    slot->relax_active = false;
    portEXIT_CRITICAL(&display_targets_lock);
    xSemaphoreGive(mutex);
    display_release_slot_ref((size_t)found, generation);
    (void)solar_os_display_release(name, owner);
    return err;
}

bool solar_os_display_brightness_supported(void)
{
#if !SOLAR_OS_BOARD_HAS_DISPLAY || !SOLAR_OS_BOARD_HAS_DISPLAY_BRIGHTNESS
    return false;
#else
    return display_handle != NULL &&
        solar_os_board_display_brightness_supported(display_handle);
#endif
}

esp_err_t solar_os_display_get_brightness(uint8_t *percent)
{
    if (!percent) return ESP_ERR_INVALID_ARG;
    *percent = 0;
#if !SOLAR_OS_BOARD_HAS_DISPLAY
    return ESP_ERR_NOT_SUPPORTED;
#else
    float value = 0;
    const esp_err_t error = display_brightness_registration.token ?
        solar_os_parameter_get(DISPLAY_BRIGHTNESS_PARAMETER_PATH, &value) : display_read_brightness(&value);
    *percent = (uint8_t)value;
    return error;
#endif
}

esp_err_t solar_os_display_set_brightness(uint8_t percent)
{
    if (percent > 100) return ESP_ERR_INVALID_ARG;
#if !SOLAR_OS_BOARD_HAS_DISPLAY
    return ESP_ERR_NOT_SUPPORTED;
#else
    return display_brightness_registration.token ?
        solar_os_parameter_set(DISPLAY_BRIGHTNESS_PARAMETER_PATH, percent) : display_write_brightness(percent);
#endif
}

esp_err_t solar_os_display_get_theme(solar_os_display_theme_v1_t *theme)
{
    if (!theme) return ESP_ERR_INVALID_ARG;
    portENTER_CRITICAL(&display_targets_lock);
    const bool loaded = display_colors_loaded;
    portEXIT_CRITICAL(&display_targets_lock);
    if (!loaded) {
        const SemaphoreHandle_t mutex = display_colors_begin();
        if (!mutex) return ESP_ERR_INVALID_STATE;
        xSemaphoreGive(mutex);
    }
    *theme = display_theme_snapshot();
    return ESP_OK;
}

esp_err_t solar_os_display_get_colors(uint32_t *foreground_rgb888, uint32_t *background_rgb888)
{
    if (!foreground_rgb888 && !background_rgb888) return ESP_ERR_INVALID_ARG;
    solar_os_display_theme_v1_t theme;
    const esp_err_t error = solar_os_display_get_theme(&theme);
    if (error == ESP_OK) {
        if (foreground_rgb888) *foreground_rgb888 = theme.foreground_rgb888;
        if (background_rgb888) *background_rgb888 = theme.background_rgb888;
    }
    return error;
}

static esp_err_t display_apply_colors(uint32_t foreground, uint32_t background)
{
    for (size_t i = 0; i < SOLAR_OS_DISPLAY_TARGET_MAX; ++i) {
        portENTER_CRITICAL(&display_targets_lock);
        display_target_slot_t *slot = &display_targets[i];
        if (!slot->active || !slot->target.ready || !slot->target.set_colors) {
            portEXIT_CRITICAL(&display_targets_lock);
            continue;
        }
        const uint32_t generation = slot->generation;
        SemaphoreHandle_t mutex = slot->present_mutex;
        slot->refs++;
        portEXIT_CRITICAL(&display_targets_lock);
        esp_err_t err = ESP_ERR_INVALID_STATE;
        if (mutex != NULL && xSemaphoreTake(mutex, portMAX_DELAY) == pdTRUE) {
            err = slot->target.set_colors(slot->target.color_context, foreground, background);
            xSemaphoreGive(mutex);
        }
        display_release_slot_ref(i, generation);
        if (err != ESP_OK) return err;
    }
    return ESP_OK;
}

static esp_err_t display_change_colors(const solar_os_display_theme_v1_t *previous,
                                       const solar_os_display_theme_v1_t *next)
{
    const bool changed = previous->foreground_rgb888 != next->foreground_rgb888 ||
        previous->background_rgb888 != next->background_rgb888;
    if (!changed && display_theme_configured) return ESP_OK;
    esp_err_t error = ESP_OK;
    if (changed) {
        error = display_apply_colors(next->foreground_rgb888, next->background_rgb888);
        if (error != ESP_OK)
            (void)display_apply_colors(previous->foreground_rgb888, previous->background_rgb888);
    }

    /* Repaint unchanged glyphs in the new theme, or restore their old colors. */
    portENTER_CRITICAL(&display_targets_lock);
    if (error == ESP_OK) {
        display_theme = *next;
        display_theme_configured = true;
    }
    for (size_t i = 0; i < SOLAR_OS_DISPLAY_TARGET_MAX; i++) {
        display_target_slot_t *slot = &display_targets[i];
        if (!slot->active) continue;
        if (error == ESP_OK) display_update_mono_theme(slot);
        slot->terminal_epoch++;
    }
    portEXIT_CRITICAL(&display_targets_lock);
    return error;
}

esp_err_t solar_os_display_set_theme_color(solar_os_display_theme_role_t role, uint32_t rgb888)
{
    if (rgb888 > 0xffffffU ||
        (role != SOLAR_OS_DISPLAY_THEME_FOREGROUND && role != SOLAR_OS_DISPLAY_THEME_BACKGROUND))
        return ESP_ERR_INVALID_ARG;

    const SemaphoreHandle_t mutex = display_colors_begin();
    if (!mutex) return ESP_ERR_INVALID_STATE;
    const solar_os_display_theme_v1_t previous = display_theme_snapshot();
    solar_os_display_theme_v1_t theme = previous;
    const bool foreground = role == SOLAR_OS_DISPLAY_THEME_FOREGROUND;
    if (foreground) theme.foreground_rgb888 = rgb888;
    else theme.background_rgb888 = rgb888;
    esp_err_t error = display_change_colors(&previous, &theme);
    if (error == ESP_OK)
        error = display_save_color(foreground ? DISPLAY_NVS_FOREGROUND_KEY : DISPLAY_NVS_BACKGROUND_KEY, rgb888);
    xSemaphoreGive(mutex);
    return error;
}

esp_err_t solar_os_display_set_foreground_color(uint32_t rgb888)
{
    return solar_os_display_set_theme_color(SOLAR_OS_DISPLAY_THEME_FOREGROUND, rgb888);
}

esp_err_t solar_os_display_set_background_color(uint32_t rgb888)
{
    return solar_os_display_set_theme_color(SOLAR_OS_DISPLAY_THEME_BACKGROUND, rgb888);
}

bool solar_os_display_power_splash_enabled(void)
{
    nvs_handle_t nvs;
    if (nvs_open(DISPLAY_NVS_NAMESPACE, NVS_READONLY, &nvs) == ESP_OK) {
        uint8_t value;
        const esp_err_t err = nvs_get_u8(nvs, DISPLAY_NVS_SHOW_SPLASH_KEY, &value);
        nvs_close(nvs);
        if (err == ESP_OK && value <= 1U) {
            return value != 0U;
        }
    }

#if SOLAR_OS_BOARD_HAS_DISPLAY
    return display_handle != NULL && display_handle->epaper;
#else
    return false;
#endif
}

esp_err_t solar_os_display_set_power_splash(const char *value)
{
    if (value == NULL) return ESP_ERR_INVALID_ARG;
    const bool restore_default = strcmp(value, "default") == 0;
    const bool enabled = strcmp(value, "on") == 0;
    if (!restore_default && !enabled && strcmp(value, "off") != 0) {
        return ESP_ERR_INVALID_ARG;
    }

    nvs_handle_t nvs;
    esp_err_t err = nvs_open(DISPLAY_NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err != ESP_OK) return err;
    if (restore_default) {
        err = nvs_erase_key(nvs, DISPLAY_NVS_SHOW_SPLASH_KEY);
        if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    } else {
        err = nvs_set_u8(nvs, DISPLAY_NVS_SHOW_SPLASH_KEY, enabled ? 1U : 0U);
    }
    if (err == ESP_OK) err = nvs_commit(nvs);
    nvs_close(nvs);
    return err;
}

esp_err_t solar_os_display_show_power_state(const char *status)
{
    for (size_t i = 0; i < SOLAR_OS_DISPLAY_TARGET_MAX; i++) {
        portENTER_CRITICAL(&display_targets_lock);
        display_target_slot_t *slot = &display_targets[i];
        if (!slot->active || !slot->target.ready || slot->target.u8g2 == NULL) {
            portEXIT_CRITICAL(&display_targets_lock);
            continue;
        }
        const solar_os_display_target_t target = slot->target;
        const uint32_t generation = slot->generation;
        SemaphoreHandle_t present_mutex = slot->present_mutex;
        slot->power_state_active = true;
        slot->overlay_active = slot->overlay_pending = false;
        slot->refs++;
#if SOLAR_OS_BOARD_HAS_DISPLAY
        solar_os_board_display_t *board = slot->board_display;
#endif
        portEXIT_CRITICAL(&display_targets_lock);
        if (xSemaphoreTake(present_mutex, portMAX_DELAY) != pdTRUE) {
            display_release_slot_ref(i, generation);
            return ESP_ERR_INVALID_STATE;
        }
        solar_os_gfx_t state_gfx;
        display_clear_layer_locked(slot);
        solar_os_gfx_init(&state_gfx, target.u8g2);
        solar_os_gfx_set_black_is_one(&state_gfx, target.black_is_one);
        solar_os_splash_render(&state_gfx, status);
        solar_os_display_scale_sync_native(&slot->scale);
        solar_os_display_scale_begin_native(&slot->scale);
        esp_err_t err = ESP_OK;
        if (target.present_power_state != NULL) {
            err = target.present_power_state(target.power_state_context);
#if SOLAR_OS_BOARD_HAS_DISPLAY
        } else if (board != NULL && board->ops->present_power_state != NULL) {
            err = board->ops->present_power_state(board);
#endif
        } else {
            u8g2_SendBuffer(target.u8g2);
        }
        if (err == ESP_OK) display_publish_frame(target.u8g2);
        solar_os_display_scale_end_native(&slot->scale);
        xSemaphoreGive(present_mutex);
        display_release_slot_ref(i, generation);
        if (err != ESP_OK) return err;
    }
    return ESP_OK;
}

void solar_os_display_clear_power_state(void)
{
    for (size_t i = 0; i < SOLAR_OS_DISPLAY_TARGET_MAX; i++) {
        portENTER_CRITICAL(&display_targets_lock);
        display_target_slot_t *slot = &display_targets[i];
        if (!slot->active || !slot->power_state_active || slot->target.u8g2 == NULL) {
            portEXIT_CRITICAL(&display_targets_lock);
            continue;
        }
        u8g2_t *u8g2 = slot->target.u8g2;
        const uint32_t generation = slot->generation;
        SemaphoreHandle_t mutex = slot->present_mutex;
        slot->refs++;
        portEXIT_CRITICAL(&display_targets_lock);
        xSemaphoreTake(mutex, portMAX_DELAY);
        /* Auxiliary ePD targets must also restart their scan workers. */
        u8g2_SetPowerSave(u8g2, 0);
        portENTER_CRITICAL(&display_targets_lock);
        slot->power_state_active = false;
        portEXIT_CRITICAL(&display_targets_lock);
        xSemaphoreGive(mutex);
        display_release_slot_ref(i, generation);
    }
}

esp_err_t solar_os_display_shutdown(void)
{
    const esp_err_t backlight_err = solar_os_backlight_set_suspended(true);
    if (backlight_err != ESP_OK) return backlight_err;
    const esp_err_t err = solar_os_display_suspend_primary();
    if (err != ESP_OK && err != ESP_ERR_NOT_SUPPORTED &&
        err != ESP_ERR_INVALID_STATE) return err;
#if SOLAR_OS_BOARD_HAS_DISPLAY
    if (display_handle != NULL && display_handle->ops->shutdown != NULL) {
        const esp_err_t off_err = display_handle->ops->shutdown(display_handle);
        if (off_err != ESP_OK) return off_err;
    }
#endif
    for (size_t i = 0; i < SOLAR_OS_DISPLAY_TARGET_MAX; i++) {
        portENTER_CRITICAL(&display_targets_lock);
        display_target_slot_t *slot = &display_targets[i];
        if (!slot->active || solar_os_display_target_is_board_primary(slot->target.name) ||
            slot->target.u8g2 == NULL) {
            portEXIT_CRITICAL(&display_targets_lock);
            continue;
        }
        /* Direct shutdown can bypass the power-state splash. Signal an
         * auxiliary recovery before waiting for its presentation mutex.
         */
        if (slot->relax_active) slot->power_state_active = true;
        u8g2_t *u8g2 = slot->target.u8g2;
        const uint32_t generation = slot->generation;
        SemaphoreHandle_t mutex = slot->present_mutex;
        slot->refs++;
        portEXIT_CRITICAL(&display_targets_lock);
        xSemaphoreTake(mutex, portMAX_DELAY);
        u8g2_SetPowerSave(u8g2, 1);
        xSemaphoreGive(mutex);
        display_release_slot_ref(i, generation);
    }
    return ESP_OK;
}

esp_err_t solar_os_display_suspend_primary(void)
{
#if !SOLAR_OS_BOARD_HAS_DISPLAY
    return ESP_ERR_NOT_SUPPORTED;
#else
    if (display_handle == NULL || display_handle->u8g2 == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    portENTER_CRITICAL(&display_targets_lock);
    const bool already_suspended = display_primary_suspended;
    display_primary_suspended = true;
    const int found = display_find_slot_locked(DISPLAY_BOARD_TARGET_NAME);
    SemaphoreHandle_t relax_mutex = found >= 0 && display_targets[found].relax_active ?
        display_targets[found].present_mutex : NULL;
    portEXIT_CRITICAL(&display_targets_lock);
    if (already_suspended) {
        return ESP_OK;
    }

    /* A relaxation observes the suspend flag and restores before power-down. */
    if (relax_mutex != NULL) xSemaphoreTake(relax_mutex, portMAX_DELAY);
    const esp_err_t err = solar_os_board_display_set_power_save(display_handle, true);
    if (relax_mutex != NULL) xSemaphoreGive(relax_mutex);
    if (err != ESP_OK) {
        portENTER_CRITICAL(&display_targets_lock);
        display_primary_suspended = false;
        portEXIT_CRITICAL(&display_targets_lock);
    }
    return err;
#endif
}

esp_err_t solar_os_display_resume_primary(void)
{
#if !SOLAR_OS_BOARD_HAS_DISPLAY
    return ESP_ERR_NOT_SUPPORTED;
#else
    if (display_handle == NULL || display_handle->u8g2 == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    portENTER_CRITICAL(&display_targets_lock);
    const bool suspended = display_primary_suspended;
    portEXIT_CRITICAL(&display_targets_lock);
    if (!suspended) {
        return ESP_OK;
    }

    const esp_err_t err = solar_os_board_display_set_power_save(display_handle, false);
    if (err != ESP_OK) return err;
    portENTER_CRITICAL(&display_targets_lock);
    display_primary_suspended = false;
    portEXIT_CRITICAL(&display_targets_lock);
    return ESP_OK;
#endif
}

bool solar_os_display_primary_suspended(void)
{
#if !SOLAR_OS_BOARD_HAS_DISPLAY
    return false;
#else
    portENTER_CRITICAL(&display_targets_lock);
    const bool suspended = display_primary_suspended;
    portEXIT_CRITICAL(&display_targets_lock);
    return suspended;
#endif
}

esp_err_t solar_os_display_set_palette_inverted(const char *name, bool inverted)
{
    if (!display_target_name_valid(name, SOLAR_OS_DISPLAY_TARGET_NAME_MAX)) {
        return ESP_ERR_INVALID_ARG;
    }

    portENTER_CRITICAL(&display_targets_lock);
    const int slot_index = display_find_slot_locked(name);
    if (slot_index < 0) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_NOT_FOUND;
    }

    display_target_slot_t *slot = &display_targets[slot_index];
    slot->palette_inverted = inverted;
    solar_os_gfx_set_palette_inverted(&slot->gfx, inverted);
    portEXIT_CRITICAL(&display_targets_lock);
    return ESP_OK;
}

typedef struct {
    size_t slot;
    uint32_t generation;
    SemaphoreHandle_t mutex;
    void *context;
    solar_os_display_mode_getter_t current, choices;
    solar_os_display_mode_setter_t set;
#if SOLAR_OS_BOARD_HAS_DISPLAY
    solar_os_board_display_t *board;
#endif
} display_controller_call_t;

static esp_err_t display_controller_begin(const char *name, bool changing,
                                           display_controller_call_t *call)
{
    portENTER_CRITICAL(&display_targets_lock);
    const int index = display_find_slot_locked(name);
    if (index < 0) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_NOT_FOUND;
    }
    display_target_slot_t *slot = &display_targets[index];
    if (slot->relax_active) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_INVALID_STATE;
    }
    const solar_os_display_target_t *target = &slot->target;
    const bool has_callbacks = target->controller_mode &&
        (changing ? target->set_controller_mode != NULL : target->controller_mode_values != NULL);
    *call = (display_controller_call_t){
        .slot = (size_t)index, .generation = slot->generation, .mutex = slot->present_mutex,
        .context = target->controller_context,
        .current = has_callbacks ? target->controller_mode : NULL,
        .choices = has_callbacks ? target->controller_mode_values : NULL,
        .set = has_callbacks ? target->set_controller_mode : NULL,
#if SOLAR_OS_BOARD_HAS_DISPLAY
        .board = has_callbacks ? NULL : slot->board_display,
#endif
    };
    if (!has_callbacks
#if SOLAR_OS_BOARD_HAS_DISPLAY
        && !call->board
#endif
    ) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_NOT_SUPPORTED;
    }
    slot->refs++;
    portEXIT_CRITICAL(&display_targets_lock);
    if (!call->mutex || xSemaphoreTake(call->mutex, portMAX_DELAY) != pdTRUE) {
        display_release_slot_ref(call->slot, call->generation);
        return ESP_ERR_INVALID_STATE;
    }
    portENTER_CRITICAL(&display_targets_lock);
    const bool relaxing = slot->relax_active;
    portEXIT_CRITICAL(&display_targets_lock);
    if (relaxing) {
        xSemaphoreGive(call->mutex);
        display_release_slot_ref(call->slot, call->generation);
        return ESP_ERR_INVALID_STATE;
    }
    return ESP_OK;
}

static esp_err_t display_copy_controller_text(char *output, size_t capacity, const char *source)
{
    if (!source) return ESP_ERR_NOT_SUPPORTED;
    if (output && strlcpy(output, source, capacity) >= capacity) return ESP_ERR_INVALID_SIZE;
    return ESP_OK;
}

esp_err_t solar_os_display_get_controller_mode(const char *name, char *mode, size_t mode_capacity,
                                                char *values, size_t values_capacity)
{
    if (mode && mode_capacity) mode[0] = '\0';
    if (values && values_capacity) values[0] = '\0';
    if ((mode && !mode_capacity) || (values && !values_capacity) ||
        !display_target_name_valid(name, SOLAR_OS_DISPLAY_TARGET_NAME_MAX)) return ESP_ERR_INVALID_ARG;
    display_controller_call_t call;
    esp_err_t error = display_controller_begin(name, false, &call);
    if (error != ESP_OK) return error;

    const char *current;
#if SOLAR_OS_BOARD_HAS_DISPLAY
    if (call.board) current = solar_os_board_display_controller_mode(call.board);
    else
#endif
        current = call.current(call.context);
    error = display_copy_controller_text(mode, mode_capacity, current);
    if (error == ESP_OK) {
        const char *choices;
#if SOLAR_OS_BOARD_HAS_DISPLAY
        if (call.board) choices = solar_os_board_display_controller_mode_values(call.board);
        else
#endif
            choices = call.choices(call.context);
        error = display_copy_controller_text(values, values_capacity, choices);
    }
    if (error != ESP_OK) {
        if (mode) mode[0] = '\0';
        if (values) values[0] = '\0';
    }
    xSemaphoreGive(call.mutex);
    display_release_slot_ref(call.slot, call.generation);
    return error;
}

esp_err_t solar_os_display_set_controller_mode(const char *name, const char *mode)
{
    if (!display_target_name_valid(name, SOLAR_OS_DISPLAY_TARGET_NAME_MAX) || !mode || !*mode)
        return ESP_ERR_INVALID_ARG;
    display_controller_call_t call;
    esp_err_t error = display_controller_begin(name, true, &call);
    if (error != ESP_OK) return error;

    const char *current;
#if SOLAR_OS_BOARD_HAS_DISPLAY
    if (call.board) {
        current = solar_os_board_display_controller_mode(call.board);
        if (!current || strcmp(current, mode)) error = solar_os_board_display_set_controller_mode(call.board, mode);
    } else
#endif
    {
        current = call.current(call.context);
        if (!current || strcmp(current, mode)) error = call.set(call.context, mode);
    }
    if (error == ESP_OK && !strncmp(mode, "grayscale=", 10)) {
        portENTER_CRITICAL(&display_targets_lock);
        display_targets[call.slot].terminal_epoch++;
        portEXIT_CRITICAL(&display_targets_lock);
    }
    xSemaphoreGive(call.mutex);
    display_release_slot_ref(call.slot, call.generation);
    return error;
}

static const char legacy_refresh_owner;

esp_err_t solar_os_display_set_high_refresh_owned(const char *name,
                                                  const void *owner,
                                                  bool enabled,
                                                  uint16_t hz_tenths)
{
    if (!display_target_name_valid(name, SOLAR_OS_DISPLAY_TARGET_NAME_MAX) ||
        owner == NULL || (enabled && hz_tenths == 0)) {
        return ESP_ERR_INVALID_ARG;
    }

#if !SOLAR_OS_BOARD_HAS_DISPLAY
    return ESP_ERR_NOT_SUPPORTED;
#else
    portENTER_CRITICAL(&display_targets_lock);
    const int index = display_find_slot_locked(name);
    if (index < 0) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_NOT_FOUND;
    }
    display_target_slot_t *slot = &display_targets[index];
    solar_os_board_display_t *board = slot->board_display;
    if (!board) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (slot->refresh_changing || (slot->refresh_owner && slot->refresh_owner != owner)) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_INVALID_STATE;
    }
    if (!enabled && !slot->refresh_owner) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_OK;
    }
    slot->refresh_changing = true;
    slot->refs++;
    portEXIT_CRITICAL(&display_targets_lock);

    const esp_err_t err = solar_os_board_display_set_high_refresh_override(board, enabled, hz_tenths);

    portENTER_CRITICAL(&display_targets_lock);
    if (err == ESP_OK || (!enabled && owner == &legacy_refresh_owner)) {
        slot->refresh_owner = enabled ? owner : NULL;
    }
    slot->refresh_changing = false;
    slot->refs--;
    portEXIT_CRITICAL(&display_targets_lock);
    return err;
#endif
}

esp_err_t solar_os_display_set_high_refresh_override(const char *name,
                                                     bool enabled,
                                                     uint16_t hz_tenths)
{
    return solar_os_display_set_high_refresh_owned(name, &legacy_refresh_owner,
                                                    enabled, hz_tenths);
}

esp_err_t solar_os_display_set_overlay_active(u8g2_t *u8g2, bool active)
{
    if (u8g2 == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    size_t slot_index = 0U;
    uint32_t generation = 0U;
    SemaphoreHandle_t present_mutex = NULL;
    portENTER_CRITICAL(&display_targets_lock);
    const int found_index = display_find_slot_by_u8g2_locked(u8g2);
    if (found_index < 0) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_NOT_FOUND;
    }
    slot_index = (size_t)found_index;
    display_target_slot_t *slot = &display_targets[slot_index];
    generation = slot->generation;
    present_mutex = slot->present_mutex;
    slot->refs++;
    portEXIT_CRITICAL(&display_targets_lock);

    if (present_mutex == NULL ||
        xSemaphoreTake(present_mutex, portMAX_DELAY) != pdTRUE) {
        display_release_slot_ref(slot_index, generation);
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t *overlay_buffer = NULL;
    esp_err_t ret = ESP_ERR_INVALID_STATE;
    portENTER_CRITICAL(&display_targets_lock);
    slot = &display_targets[slot_index];
    if (slot->active && slot->generation == generation) {
        const bool had_overlay = slot->overlay_active || slot->overlay_pending ||
            slot->overlay_buffer != NULL;
        slot->overlay_active = active;
        slot->overlay_pending = false;
        if (!active) {
            /* Overlay drawing changes this canvas. Its terminal may belong to
             * a detached split pane, so invalidate the target's own cache. */
            if (had_overlay) slot->terminal_epoch++;
            overlay_buffer = slot->overlay_buffer;
            slot->overlay_buffer = NULL;
            slot->overlay_tile_x = 0U;
            slot->overlay_tile_y = 0U;
            slot->overlay_tile_width = 0U;
            slot->overlay_tile_height = 0U;
        }
        ret = ESP_OK;
    }
    portEXIT_CRITICAL(&display_targets_lock);
    xSemaphoreGive(present_mutex);
    display_release_slot_ref(slot_index, generation);
    solar_os_memory_free(overlay_buffer);
    return ret;
}

esp_err_t solar_os_display_present_mono_xbm(u8g2_t *u8g2,
                                            const uint8_t *bitmap,
                                            size_t bitmap_size,
                                            uint16_t x,
                                            uint16_t y,
                                            uint16_t width,
                                            uint16_t height,
                                            uint16_t stride,
                                            bool palette_inverted)
{
    portENTER_CRITICAL(&display_targets_lock);
    int layer_index = display_find_slot_by_u8g2_locked(u8g2);
    bool layered = layer_index >= 0 && display_targets[layer_index].layer != NULL;
    portEXIT_CRITICAL(&display_targets_lock);
    if (layered) {
        const solar_os_display_raster_t raster = {.data=bitmap, .data_size=bitmap_size,
            .source_width=width, .source_height=height, .source_stride=stride,
            .x=x, .y=y, .width=width, .height=height,
            .format=SOLAR_OS_DISPLAY_FORMAT_MONO1, .palette_inverted=palette_inverted};
        return solar_os_display_present_frame(u8g2, &raster);
    }
    if (u8g2 == NULL || bitmap == NULL || width == 0 || height == 0 || stride == 0) {
        return ESP_ERR_INVALID_ARG;
    }
#if !SOLAR_OS_BOARD_HAS_DISPLAY
    return ESP_ERR_NOT_SUPPORTED;
#else
    solar_os_board_display_t *board_display = NULL;
    SemaphoreHandle_t present_mutex = NULL;
    uint32_t generation = 0;
    size_t slot_index = 0;
    portENTER_CRITICAL(&display_targets_lock);
    const int found_index = display_find_slot_by_u8g2_locked(u8g2);
    if (found_index < 0) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_NOT_FOUND;
    }
    slot_index = (size_t)found_index;
    display_target_slot_t *slot = &display_targets[slot_index];
    board_display = slot->board_display;
    if (board_display == NULL) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (display_primary_suspended && board_display == display_handle) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_OK;
    }
    if (slot->overlay_active || slot->power_state_active || slot->relax_active) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_OK;
    }
    generation = slot->generation;
    present_mutex = slot->present_mutex;
    slot->refs++;
    portEXIT_CRITICAL(&display_targets_lock);

    if (present_mutex == NULL ||
        xSemaphoreTake(present_mutex, portMAX_DELAY) != pdTRUE) {
        display_release_slot_ref(slot_index, generation);
        return ESP_ERR_INVALID_STATE;
    }
    if (display_overlay_active(slot_index, generation)) {
        xSemaphoreGive(present_mutex);
        display_release_slot_ref(slot_index, generation);
        return ESP_OK;
    }
    solar_os_display_scale_t *scale = &display_targets[slot_index].scale;
    const solar_os_display_raster_t source = {
        .data=bitmap, .data_size=bitmap_size, .source_width=width,
        .source_height=height, .source_stride=stride, .x=x, .y=y,
        .width=width, .height=height, .format=SOLAR_OS_DISPLAY_FORMAT_MONO1,
        .palette_inverted=palette_inverted,
    };
    solar_os_display_raster_t physical;
    esp_err_t ret = solar_os_display_scale_bitmap(scale, &source, &physical);
    solar_os_display_scale_begin_native(scale);
    if (ret == ESP_OK) ret = solar_os_board_display_present_mono_xbm(
        board_display, physical.data, physical.data_size, physical.x, physical.y,
        physical.width, physical.height, physical.source_stride, palette_inverted);
    if (ret == ESP_OK) {
        display_activate_pending_overlay_locked(&display_targets[slot_index]);
    }
    if (ret == ESP_OK) {
        display_publish_frame(u8g2);
    }
    solar_os_display_scale_end_native(scale);
    xSemaphoreGive(present_mutex);
    display_release_slot_ref(slot_index, generation);
    return ret;
#endif
}

esp_err_t solar_os_display_present_surface(
    u8g2_t *u8g2,
    const solar_os_display_surface_t *surface)
{
    if (u8g2 == NULL || surface == NULL || surface->data == NULL ||
        surface->format != SOLAR_OS_DISPLAY_FORMAT_INDEX8) {
        return ESP_ERR_INVALID_ARG;
    }

    size_t slot_index = 0;
    uint32_t generation = 0;
    void *surface_context = NULL;
    solar_os_display_surface_presenter_t presenter = NULL;
    SemaphoreHandle_t present_mutex = NULL;
    portENTER_CRITICAL(&display_targets_lock);
    const int found_index = display_find_slot_by_u8g2_locked(u8g2);
    if (found_index < 0) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_NOT_FOUND;
    }
    slot_index = (size_t)found_index;
    display_target_slot_t *slot = &display_targets[slot_index];
    if (!slot->layer && ((slot->target.surface_formats &
         SOLAR_OS_DISPLAY_FORMAT_BIT(surface->format)) == 0U ||
        slot->target.present_surface == NULL ||
        slot->target.surface_context == NULL)) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_NOT_SUPPORTED;
    }
#if SOLAR_OS_BOARD_HAS_DISPLAY
    if (display_primary_suspended && slot->board_display == display_handle) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_INVALID_STATE;
    }
#endif
    if (slot->overlay_active || slot->power_state_active || slot->relax_active) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_OK;
    }
    generation = slot->generation;
    surface_context = slot->target.surface_context;
    presenter = slot->target.present_surface;
    present_mutex = slot->present_mutex;
    slot->refs++;
    portEXIT_CRITICAL(&display_targets_lock);

    if (present_mutex == NULL ||
        xSemaphoreTake(present_mutex, portMAX_DELAY) != pdTRUE) {
        display_release_slot_ref(slot_index, generation);
        return ESP_ERR_INVALID_STATE;
    }
    if (display_overlay_active(slot_index, generation)) {
        xSemaphoreGive(present_mutex);
        display_release_slot_ref(slot_index, generation);
        return ESP_OK;
    }
    solar_os_display_surface_t physical_surface;
    display_target_slot_t *scaled_slot = &display_targets[slot_index];
    esp_err_t ret;
    /* A scaled indexed canvas need not become another native-size INDEX8
     * image when the raster presenter already performs destination scaling.
     * Keep the existing surface path for edge clamping and RGB frame export. */
    if (!scaled_slot->layer && !scaled_slot->export_enabled &&
        scaled_slot->scale.factor > 1U &&
        scaled_slot->scale.physical_info->pixel_width % scaled_slot->scale.factor == 0U &&
        scaled_slot->scale.physical_info->pixel_height % scaled_slot->scale.factor == 0U &&
        scaled_slot->target.present_frame &&
        (scaled_slot->target.frame_formats & SOLAR_OS_DISPLAY_FORMAT_INDEX8_BIT)) {
        solar_os_display_raster_t physical;
        ret = solar_os_display_scale_surface_raster(&scaled_slot->scale,surface,&physical);
        display_native_begin(scaled_slot);
        if (ret == ESP_OK) ret = scaled_slot->target.present_frame(scaled_slot->target.frame_context,&physical);
        display_native_end(scaled_slot);
        if (ret == ESP_OK) display_activate_pending_overlay_locked(scaled_slot);
        xSemaphoreGive(present_mutex);
        display_release_slot_ref(slot_index,generation);
        return ret;
    }
    if (scaled_slot->layer) {
        solar_os_display_raster_t composed, physical;
        if (!scaled_slot->target.present_frame || !surface->palette_rgb565 ||
            surface->palette_size < 256U || surface->width != u8g2_GetDisplayWidth(u8g2) ||
            surface->height != u8g2_GetDisplayHeight(u8g2) || surface->stride < surface->width ||
            surface->data_size < (size_t)surface->stride * surface->height) {
            ret = ESP_ERR_INVALID_ARG;
        } else {
            display_layer_update_colors(scaled_slot);
            solar_os_display_layer_surface(scaled_slot->layer, surface, &composed);
            ret = solar_os_display_scale_raster(&scaled_slot->scale, &composed, &physical);
            display_native_begin(scaled_slot);
            if (ret == ESP_OK) ret = scaled_slot->target.present_frame(scaled_slot->target.frame_context, &physical);
            if (ret == ESP_OK) display_publish_rgb_frame(u8g2, &physical);
            display_native_end(scaled_slot);
        }
        xSemaphoreGive(present_mutex);
        display_release_slot_ref(slot_index, generation);
        return ret;
    }
    ret = solar_os_display_scale_surface(&scaled_slot->scale, surface, &physical_surface);
    if (ret == ESP_OK) {
        solar_os_display_scale_begin_native(&scaled_slot->scale);
        ret = presenter(surface_context, &physical_surface);
        if (ret == ESP_OK) display_publish_surface(u8g2, &physical_surface);
        solar_os_display_scale_end_native(&scaled_slot->scale);
    }
    if (ret == ESP_OK) {
        display_activate_pending_overlay_locked(&display_targets[slot_index]);
    }
    xSemaphoreGive(present_mutex);

    display_release_slot_ref(slot_index, generation);
    return ret;
}

esp_err_t solar_os_display_present_frame(
    u8g2_t *u8g2,
    const solar_os_display_raster_t *frame)
{
    if (u8g2 == NULL || frame == NULL || frame->data == NULL ||
        frame->source_width == 0U || frame->source_height == 0U ||
        frame->source_stride == 0U || frame->width == 0U ||
        frame->height == 0U) {
        return ESP_ERR_INVALID_ARG;
    }

    size_t minimum_stride = 0U;
    size_t palette_entries = 0U;
    switch (frame->format) {
    case SOLAR_OS_DISPLAY_FORMAT_MONO1:
        minimum_stride = ((size_t)frame->source_width + 7U) / 8U;
        palette_entries = 2U;
        break;
    case SOLAR_OS_DISPLAY_FORMAT_INDEX2:
        minimum_stride = ((size_t)frame->source_width + 3U) / 4U;
        palette_entries = 4U;
        if (frame->palette_rgb565 == NULL || frame->palette_size < 4U) {
            return ESP_ERR_INVALID_ARG;
        }
        break;
    case SOLAR_OS_DISPLAY_FORMAT_INDEX8:
        minimum_stride = frame->source_width;
        palette_entries = 256U;
        if (frame->palette_rgb565 == NULL || frame->palette_size < 256U) {
            return ESP_ERR_INVALID_ARG;
        }
        break;
    case SOLAR_OS_DISPLAY_FORMAT_RGB565:
        minimum_stride = (size_t)frame->source_width * 2U;
        if (frame->palette_inverted) return ESP_ERR_INVALID_ARG;
        break;
    default:
        return ESP_ERR_INVALID_ARG;
    }
    if (frame->source_stride < minimum_stride ||
        frame->source_height > SIZE_MAX / frame->source_stride ||
        frame->data_size < (size_t)frame->source_height * frame->source_stride ||
        (frame->clear_background && frame->format != SOLAR_OS_DISPLAY_FORMAT_RGB565 &&
         (size_t)frame->background_index >= palette_entries)) {
        return ESP_ERR_INVALID_SIZE;
    }

    size_t slot_index = 0U;
    uint32_t generation = 0U;
    void *frame_context = NULL;
    solar_os_display_frame_presenter_t presenter = NULL;
    SemaphoreHandle_t present_mutex = NULL;
    portENTER_CRITICAL(&display_targets_lock);
    const int found_index = display_find_slot_by_u8g2_locked(u8g2);
    if (found_index < 0) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_NOT_FOUND;
    }
    slot_index = (size_t)found_index;
    display_target_slot_t *slot = &display_targets[slot_index];
    if ((slot->target.frame_formats &
         SOLAR_OS_DISPLAY_FORMAT_BIT(slot->layer ? (slot->layer_color ?
            SOLAR_OS_DISPLAY_FORMAT_RGB565 : SOLAR_OS_DISPLAY_FORMAT_MONO1) : frame->format)) == 0U ||
        slot->target.present_frame == NULL || slot->target.frame_context == NULL ||
        (uint32_t)frame->x + frame->width > u8g2_GetDisplayWidth(u8g2) ||
        (uint32_t)frame->y + frame->height > u8g2_GetDisplayHeight(u8g2)) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (slot->overlay_active || slot->power_state_active || slot->relax_active) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_OK;
    }
#if SOLAR_OS_BOARD_HAS_DISPLAY
    if (display_primary_suspended && slot->board_display == display_handle) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_INVALID_STATE;
    }
#endif
    generation = slot->generation;
    frame_context = slot->target.frame_context;
    presenter = slot->target.present_frame;
    present_mutex = slot->present_mutex;
    slot->refs++;
    portEXIT_CRITICAL(&display_targets_lock);

    if (present_mutex == NULL ||
        xSemaphoreTake(present_mutex, portMAX_DELAY) != pdTRUE) {
        display_release_slot_ref(slot_index, generation);
        return ESP_ERR_INVALID_STATE;
    }
    if (display_overlay_active(slot_index, generation)) {
        xSemaphoreGive(present_mutex);
        display_release_slot_ref(slot_index, generation);
        return ESP_OK;
    }
    solar_os_display_raster_t physical_frame;
    display_target_slot_t *scaled_slot = &display_targets[slot_index];
    solar_os_display_raster_t composed;
    if (scaled_slot->layer) {
        display_layer_update_colors(scaled_slot);
        solar_os_display_layer_frame(scaled_slot->layer, frame, &composed);
        frame = &composed;
    }
    esp_err_t ret = frame->format == SOLAR_OS_DISPLAY_FORMAT_MONO1 ?
        solar_os_display_scale_bitmap(&scaled_slot->scale, frame, &physical_frame) :
        solar_os_display_scale_raster(&scaled_slot->scale, frame, &physical_frame);
    display_native_begin(scaled_slot);
    if (ret == ESP_OK) ret = presenter(frame_context, &physical_frame);
    if (ret == ESP_OK) {
        if (physical_frame.format == SOLAR_OS_DISPLAY_FORMAT_MONO1) display_publish_frame(u8g2);
        else display_publish_rgb_frame(u8g2, &physical_frame);
    }
    display_native_end(scaled_slot);
    if (ret == ESP_OK) {
        display_activate_pending_overlay_locked(&display_targets[slot_index]);
    }
    xSemaphoreGive(present_mutex);
    display_release_slot_ref(slot_index, generation);
    return ret;
}

static void display_export_mono_rgb565(u8g2_t *u8g2, uint8_t *buffer,
                                      size_t mono_size, size_t rgb565_size,
                                      bool black_is_one)
{
    if (rgb565_size == 0U) return;
    const u8x8_display_info_t *info = u8g2_GetU8x8(u8g2)->display_info;
    const size_t stride = (size_t)u8g2_GetBufferTileWidth(u8g2) * 8U;
    const solar_os_display_theme_v1_t theme = display_theme_snapshot();
    const uint16_t colors[] = {
        display_layer_rgb565(theme.background_rgb888),
        display_layer_rgb565(theme.foreground_rgb888),
    };
    uint8_t *out = buffer + mono_size;
    for (unsigned y = 0; y < info->pixel_height; ++y) {
        for (unsigned x = 0; x < info->pixel_width; ++x) {
            const bool set = (buffer[(y / 8U) * stride + x] & (1U << (y & 7U))) != 0;
            const uint16_t color = colors[set == black_is_one];
            *out++ = (uint8_t)(color >> 8U);
            *out++ = (uint8_t)color;
        }
    }
}

static void display_publish_frame(u8g2_t *u8g2)
{
    if (u8g2 == NULL || u8g2_GetBufferPtr(u8g2) == NULL) {
        return;
    }

    size_t slot_index = 0;
    uint32_t generation = 0;
    uint8_t *export_buffer = NULL;
    size_t export_buffer_size = 0;
    size_t export_rgb565_size = 0;
    bool black_is_one = false;

    portENTER_CRITICAL(&display_targets_lock);
    const int found_index = display_find_slot_by_u8g2_locked(u8g2);
    if (found_index < 0) {
        portEXIT_CRITICAL(&display_targets_lock);
        return;
    }
    slot_index = (size_t)found_index;
    display_target_slot_t *slot = &display_targets[slot_index];
    if (!slot->export_enabled ||
        slot->export_buffer == NULL ||
        slot->export_publishing ||
        slot->export_readers != 0) {
        portEXIT_CRITICAL(&display_targets_lock);
        return;
    }

    slot->export_publishing = true;
    slot->refs++;
    generation = slot->generation;
    export_buffer = slot->export_buffer;
    export_buffer_size = slot->export_buffer_size;
    export_rgb565_size = slot->export_rgb565_size;
    black_is_one = slot->target.black_is_one;
    portEXIT_CRITICAL(&display_targets_lock);

    memcpy(export_buffer, u8g2_GetBufferPtr(u8g2), export_buffer_size);
    display_export_mono_rgb565(u8g2, export_buffer, export_buffer_size,
                               export_rgb565_size, black_is_one);

    uint8_t *free_buffer = NULL;
    portENTER_CRITICAL(&display_targets_lock);
    slot = &display_targets[slot_index];
    if (slot->generation == generation &&
        slot->export_buffer == export_buffer &&
        slot->export_publishing) {
        slot->export_publishing = false;
        if (slot->export_enabled) {
            slot->export_frame_id++;
            if (slot->export_frame_id == 0) {
                slot->export_frame_id = 1;
            }
        }
        free_buffer = display_detach_export_buffer_locked(slot);
    }
    if (slot->generation == generation && slot->refs > 0) {
        slot->refs--;
    }
    portEXIT_CRITICAL(&display_targets_lock);

    solar_os_memory_free(free_buffer);
}

static void display_surface_logical_to_native(
    const solar_os_display_surface_t *surface,
    uint16_t x,
    uint16_t y,
    uint16_t *native_x,
    uint16_t *native_y)
{
    switch (surface->rotation) {
    case SOLAR_OS_DISPLAY_ROTATION_90:
        *native_x = (uint16_t)(surface->native_width - 1U - y);
        *native_y = x;
        break;
    case SOLAR_OS_DISPLAY_ROTATION_180:
        *native_x = (uint16_t)(surface->native_width - 1U - x);
        *native_y = (uint16_t)(surface->native_height - 1U - y);
        break;
    case SOLAR_OS_DISPLAY_ROTATION_270:
        *native_x = y;
        *native_y = (uint16_t)(surface->native_height - 1U - x);
        break;
    case SOLAR_OS_DISPLAY_ROTATION_0:
    default:
        *native_x = x;
        *native_y = y;
        break;
    }
}

static void display_publish_surface(u8g2_t *u8g2,
                                    const solar_os_display_surface_t *surface)
{
    static const uint8_t bayer4[4][4] = {
        {0U, 8U, 2U, 10U}, {12U, 4U, 14U, 6U},
        {3U, 11U, 1U, 9U}, {15U, 7U, 13U, 5U},
    };
    if (u8g2 == NULL || surface == NULL ||
        (surface->format != SOLAR_OS_DISPLAY_FORMAT_RGB565 &&
         (surface->format != SOLAR_OS_DISPLAY_FORMAT_INDEX8 ||
          surface->palette_rgb565 == NULL))) {
        return;
    }

    size_t slot_index = 0;
    uint32_t generation = 0;
    uint8_t *export_buffer = NULL;
    size_t export_buffer_size = 0;
    size_t export_rgb565_size = 0;
    uint16_t native_stride = 0;
    bool black_is_one = false;
    portENTER_CRITICAL(&display_targets_lock);
    const int found_index = display_find_slot_by_u8g2_locked(u8g2);
    if (found_index < 0) {
        portEXIT_CRITICAL(&display_targets_lock);
        return;
    }
    slot_index = (size_t)found_index;
    display_target_slot_t *slot = &display_targets[slot_index];
    if (!slot->export_enabled || slot->export_buffer == NULL ||
        slot->export_publishing || slot->export_readers != 0) {
        portEXIT_CRITICAL(&display_targets_lock);
        return;
    }
    slot->export_publishing = true;
    slot->refs++;
    generation = slot->generation;
    export_buffer = slot->export_buffer;
    export_buffer_size = slot->export_buffer_size;
    export_rgb565_size = slot->export_rgb565_size;
    native_stride = slot->export_native_stride;
    black_is_one = slot->target.black_is_one;
    portEXIT_CRITICAL(&display_targets_lock);

    memset(export_buffer, 0, export_buffer_size);
    for (uint16_t y = 0; y < surface->height; y++) {
        for (uint16_t x = 0; x < surface->width; x++) {
            const uint8_t *row = surface->data + (size_t)y * surface->stride;
            const uint16_t rgb565 = surface->format == SOLAR_OS_DISPLAY_FORMAT_RGB565 ?
                ((uint16_t)row[x * 2U] << 8U) | row[x * 2U + 1U] :
                surface->palette_rgb565[row[x]];
            uint16_t native_x = 0;
            uint16_t native_y = 0;
            display_surface_logical_to_native(surface, x, y,
                                               &native_x, &native_y);
            const size_t rgb_offset =
                ((size_t)native_y * surface->native_width + native_x) * 2U;
            if (rgb_offset + 1U < export_rgb565_size) {
                uint8_t *pixel = export_buffer + export_buffer_size + rgb_offset;
                pixel[0] = (uint8_t)(rgb565 >> 8U);
                pixel[1] = (uint8_t)rgb565;
            }
            const unsigned red = ((rgb565 >> 11U) & 0x1fU) * 255U / 31U;
            const unsigned green = ((rgb565 >> 5U) & 0x3fU) * 255U / 63U;
            const unsigned blue = (rgb565 & 0x1fU) * 255U / 31U;
            const unsigned luminance = (red * 77U + green * 150U + blue * 29U) >> 8U;
            const unsigned threshold = (luminance * 16U + 127U) / 255U;
            const bool white = bayer4[y & 3U][x & 3U] < threshold;
            const bool set = black_is_one ? !white : white;
            if (!set) {
                continue;
            }
            const size_t offset = (size_t)(native_y / 8U) * native_stride +
                native_x;
            if (offset < export_buffer_size) {
                export_buffer[offset] |= (uint8_t)(1U << (native_y & 7U));
            }
        }
    }

    uint8_t *free_buffer = NULL;
    portENTER_CRITICAL(&display_targets_lock);
    slot = &display_targets[slot_index];
    if (slot->generation == generation && slot->export_buffer == export_buffer &&
        slot->export_publishing) {
        slot->export_publishing = false;
        if (slot->export_enabled) {
            slot->export_frame_id++;
            if (slot->export_frame_id == 0) slot->export_frame_id = 1;
        }
        free_buffer = display_detach_export_buffer_locked(slot);
    }
    if (slot->generation == generation && slot->refs > 0) slot->refs--;
    portEXIT_CRITICAL(&display_targets_lock);
    solar_os_memory_free(free_buffer);
}

static void display_publish_rgb_frame(u8g2_t *u8g2,
                                      const solar_os_display_raster_t *frame)
{
    /* Full-display RGB streams (including Jet) bypass the indexed canvas.
     * Export their actual pixels through the same snapshot path.
     * Partial/scaled raster composition is not represented by a surface. */
    if (frame->format != SOLAR_OS_DISPLAY_FORMAT_RGB565 ||
        frame->x != 0U || frame->y != 0U ||
        frame->width != frame->source_width || frame->height != frame->source_height ||
        frame->width != u8g2_GetDisplayWidth(u8g2) ||
        frame->height != u8g2_GetDisplayHeight(u8g2)) {
        return;
    }
    const u8x8_display_info_t *info = u8g2_GetU8x8(u8g2)->display_info;
    if (info == NULL) return;
    const solar_os_display_surface_t surface = {
        .data = frame->data, .data_size = frame->data_size,
        .width = frame->width, .height = frame->height,
        .stride = frame->source_stride,
        .native_width = info->pixel_width, .native_height = info->pixel_height,
        .format = SOLAR_OS_DISPLAY_FORMAT_RGB565,
        .rotation = display_rotation(u8g2),
    };
    display_publish_surface(u8g2, &surface);
}

void solar_os_display_present_regions(u8g2_t *u8g2, solar_os_display_present_mode_t mode,
    const solar_os_display_rect_t *areas, size_t count)
{
    if (u8g2 == NULL) {
        return;
    }

    size_t slot_index = 0U;
    uint32_t generation = 0U;
    SemaphoreHandle_t present_mutex = NULL;
    bool suspended = false;
    portENTER_CRITICAL(&display_targets_lock);
    const int found_index = display_find_slot_by_u8g2_locked(u8g2);
    if (found_index >= 0) {
        slot_index = (size_t)found_index;
        display_target_slot_t *slot = &display_targets[slot_index];
#if SOLAR_OS_BOARD_HAS_DISPLAY
        suspended =
            display_targets[found_index].board_display == display_handle &&
            display_primary_suspended;
#endif
        if (slot->overlay_active || slot->power_state_active || slot->relax_active) {
            portEXIT_CRITICAL(&display_targets_lock);
            return;
        }
        if (!suspended) {
            generation = slot->generation;
            present_mutex = slot->present_mutex;
            slot->refs++;
        }
    }
    portEXIT_CRITICAL(&display_targets_lock);
    if (suspended) {
        return;
    }

    if (present_mutex != NULL &&
        xSemaphoreTake(present_mutex, portMAX_DELAY) != pdTRUE) {
        display_release_slot_ref(slot_index, generation);
        return;
    }
    if (present_mutex != NULL &&
        display_overlay_active(slot_index, generation)) {
        xSemaphoreGive(present_mutex);
        display_release_slot_ref(slot_index, generation);
        return;
    }
    display_target_slot_t *layer_slot = present_mutex != NULL ? &display_targets[slot_index] : NULL;
    uint8_t *layer_logical = layer_slot ? layer_slot->scale.logical_buffer : NULL;
    if (layer_slot && layer_slot->layer) {
        display_layer_update_colors(layer_slot);
        display_prepare_layer_canvas(layer_slot, true);
    }
    /* Layers can change pixels outside the caller's damage. Their composition
     * retains the full presentation path until layer damage is available. */
    if (layer_slot && layer_slot->layer) u8g2_SendBuffer(u8g2);
    else solar_os_display_send_regions(u8g2,areas,count);
    if (present_mutex != NULL) solar_os_display_scale_begin_native(&layer_slot->scale);
    display_publish_frame(u8g2);
    if (present_mutex != NULL) solar_os_display_scale_end_native(&layer_slot->scale);
    if (layer_slot && layer_slot->layer) {
        layer_slot->scale.logical_buffer = layer_logical;
        u8g2->tile_buf_ptr = solar_os_display_layer_base(layer_slot->layer);
    }
    if (present_mutex != NULL) {
        display_activate_pending_overlay_locked(&display_targets[slot_index]);
        xSemaphoreGive(present_mutex);
        display_release_slot_ref(slot_index, generation);
    }
}

void solar_os_display_present(u8g2_t *u8g2, solar_os_display_present_mode_t mode)
{
    solar_os_display_present_regions(u8g2,mode,NULL,0);
}

void solar_os_display_present_overlay(u8g2_t *u8g2,
                                      uint16_t x,
                                      uint16_t y,
                                      uint16_t width,
                                      uint16_t height,
                                      bool after_next_frame)
{
    if (u8g2 == NULL || width == 0U || height == 0U ||
        (uint32_t)x + width > u8g2_GetDisplayWidth(u8g2) ||
        (uint32_t)y + height > u8g2_GetDisplayHeight(u8g2)) {
        return;
    }

    const uint16_t native_width =
        (uint16_t)u8g2_GetBufferTileWidth(u8g2) * 8U;
    const uint16_t native_height =
        (uint16_t)u8g2_GetBufferTileHeight(u8g2) * 8U;
    const solar_os_display_rotation_t rotation = display_rotation(u8g2);
    const uint16_t logical_x1 = (uint16_t)(x + width - 1U);
    const uint16_t logical_y1 = (uint16_t)(y + height - 1U);
    uint16_t native_x[4];
    uint16_t native_y[4];
    display_logical_to_native(rotation, native_width, native_height,
                              x, y, &native_x[0], &native_y[0]);
    display_logical_to_native(rotation, native_width, native_height,
                              logical_x1, y, &native_x[1], &native_y[1]);
    display_logical_to_native(rotation, native_width, native_height,
                              x, logical_y1, &native_x[2], &native_y[2]);
    display_logical_to_native(rotation, native_width, native_height,
                              logical_x1, logical_y1,
                              &native_x[3], &native_y[3]);
    uint16_t native_x0 = native_x[0];
    uint16_t native_y0 = native_y[0];
    uint16_t native_x1 = native_x[0];
    uint16_t native_y1 = native_y[0];
    for (size_t corner = 1U; corner < 4U; corner++) {
        if (native_x[corner] < native_x0) native_x0 = native_x[corner];
        if (native_y[corner] < native_y0) native_y0 = native_y[corner];
        if (native_x[corner] > native_x1) native_x1 = native_x[corner];
        if (native_y[corner] > native_y1) native_y1 = native_y[corner];
    }
    const uint8_t tile_x = (uint8_t)(native_x0 / 8U);
    const uint8_t tile_y = (uint8_t)(native_y0 / 8U);
    const uint8_t tile_width =
        (uint8_t)(native_x1 / 8U - tile_x + 1U);
    const uint8_t tile_height =
        (uint8_t)(native_y1 / 8U - tile_y + 1U);

    const size_t overlay_row_size = (size_t)tile_width * 8U;
    const size_t overlay_size = overlay_row_size * tile_height;
    uint8_t *overlay_buffer = solar_os_memory_alloc(
        overlay_size, SOLAR_OS_MEMORY_TRANSIENT, "display.overlay");
    if (overlay_buffer == NULL) {
        return;
    }
    const size_t source_row_size = (size_t)u8g2->pixel_buf_width;
    const uint8_t *source = u8g2_GetBufferPtr(u8g2) +
        (size_t)tile_y * source_row_size + (size_t)tile_x * 8U;
    for (uint8_t row = 0U; row < tile_height; row++) {
        memcpy(overlay_buffer + (size_t)row * overlay_row_size,
               source + (size_t)row * source_row_size,
               overlay_row_size);
    }

    size_t slot_index = 0U;
    uint32_t generation = 0U;
    SemaphoreHandle_t present_mutex = NULL;
    bool suspended = false;
    portENTER_CRITICAL(&display_targets_lock);
    const int found_index = display_find_slot_by_u8g2_locked(u8g2);
    if (found_index >= 0) {
        slot_index = (size_t)found_index;
        display_target_slot_t *slot = &display_targets[slot_index];
#if SOLAR_OS_BOARD_HAS_DISPLAY
        suspended =
            slot->board_display == display_handle && display_primary_suspended;
#endif
        suspended |= slot->relax_active;
        if (!suspended) {
            generation = slot->generation;
            present_mutex = slot->present_mutex;
            slot->refs++;
        }
    }
    portEXIT_CRITICAL(&display_targets_lock);
    if (suspended) {
        solar_os_memory_free(overlay_buffer);
        return;
    }
    if (present_mutex != NULL &&
        xSemaphoreTake(present_mutex, portMAX_DELAY) != pdTRUE) {
        display_release_slot_ref(slot_index, generation);
        solar_os_memory_free(overlay_buffer);
        return;
    }
    if (present_mutex != NULL) {
        uint8_t *previous_overlay = NULL;
        portENTER_CRITICAL(&display_targets_lock);
        display_target_slot_t *slot = &display_targets[slot_index];
        if (slot->active && slot->generation == generation && !slot->power_state_active && !slot->relax_active) {
            previous_overlay = slot->overlay_buffer;
            slot->overlay_buffer = overlay_buffer;
            slot->overlay_tile_x = tile_x;
            slot->overlay_tile_y = tile_y;
            slot->overlay_tile_width = tile_width;
            slot->overlay_tile_height = tile_height;
            slot->overlay_active = !after_next_frame;
            slot->overlay_pending = after_next_frame;
            overlay_buffer = NULL;
        }
        portEXIT_CRITICAL(&display_targets_lock);
        solar_os_memory_free(previous_overlay);
        if (!after_next_frame) {
            display_draw_overlay_locked(&display_targets[slot_index]);
        }
        xSemaphoreGive(present_mutex);
        display_release_slot_ref(slot_index, generation);
    }
    solar_os_memory_free(overlay_buffer);
}

esp_err_t solar_os_display_start_frame_export(const char *name)
{
    if (!display_target_name_valid(name, SOLAR_OS_DISPLAY_TARGET_NAME_MAX)) {
        return ESP_ERR_INVALID_ARG;
    }

    size_t slot_index = 0;
    uint32_t generation = 0;
    u8g2_t *u8g2 = NULL;
    bool black_is_one = false;
    bool color = false;
    SemaphoreHandle_t present_mutex = NULL;

    portENTER_CRITICAL(&display_targets_lock);
    const int found_index = display_find_slot_locked(name);
    if (found_index < 0) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_NOT_FOUND;
    }
    slot_index = (size_t)found_index;
    display_target_slot_t *slot = &display_targets[slot_index];
    if (!slot->target.ready || slot->target.u8g2 == NULL) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_INVALID_STATE;
    }
    if (slot->export_buffer != NULL) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_INVALID_STATE;
    }
    slot->refs++;
    generation = slot->generation;
    u8g2 = slot->target.u8g2;
    present_mutex = slot->present_mutex;
    black_is_one = slot->target.black_is_one;
    color = ((slot->target.surface_formats | slot->target.frame_formats) &
             (SOLAR_OS_DISPLAY_FORMAT_INDEX8_BIT | SOLAR_OS_DISPLAY_FORMAT_RGB565_BIT)) != 0U;
    portEXIT_CRITICAL(&display_targets_lock);

    color = color && !display_prefers_mono(slot);
    if (xSemaphoreTake(present_mutex, portMAX_DELAY) != pdTRUE) {
        display_release_slot_ref(slot_index, generation);
        return ESP_ERR_INVALID_STATE;
    }
    solar_os_display_scale_begin_native(&slot->scale);

    const uint16_t tile_width = u8g2_GetBufferTileWidth(u8g2);
    const uint16_t tile_height = u8g2_GetBufferTileHeight(u8g2);
    const size_t buffer_size = (size_t)tile_width * (size_t)tile_height * 8U;
    const uint8_t *source_buffer = u8g2_GetBufferPtr(u8g2);
    const u8x8_display_info_t *display_info = u8g2_GetU8x8(u8g2)->display_info;
    const size_t rgb565_size = color && display_info != NULL ?
        (size_t)display_info->pixel_width * display_info->pixel_height * 2U : 0U;
    uint8_t *buffer = buffer_size > 0 && source_buffer != NULL && display_info != NULL ?
        solar_os_memory_alloc(buffer_size + rgb565_size,
                              SOLAR_OS_MEMORY_EXTERNAL_REQUIRED,
                              "display.export") :
        NULL;
    if (buffer != NULL) {
        memcpy(buffer, source_buffer, buffer_size);
        display_export_mono_rgb565(u8g2, buffer, buffer_size, rgb565_size, black_is_one);
    }

    esp_err_t ret = buffer != NULL ?
        ESP_OK :
        (buffer_size == 0 || source_buffer == NULL || display_info == NULL ?
            ESP_ERR_INVALID_STATE :
            ESP_ERR_NO_MEM);
    portENTER_CRITICAL(&display_targets_lock);
    slot = &display_targets[slot_index];
    if (ret == ESP_OK &&
        slot->active &&
        slot->generation == generation &&
        slot->target.u8g2 == u8g2 &&
        slot->export_buffer == NULL) {
        slot->export_buffer = buffer;
        slot->export_buffer_size = buffer_size;
        slot->export_rgb565_size = rgb565_size;
        slot->export_frame_id++;
        if (slot->export_frame_id == 0) {
            slot->export_frame_id = 1;
        }
        slot->export_native_width = display_info->pixel_width;
        slot->export_native_height = display_info->pixel_height;
        slot->export_native_stride = tile_width * 8U;
        slot->export_rotation = display_rotation(u8g2);
        slot->export_enabled = true;
        slot->target.black_is_one = black_is_one;
        buffer = NULL;
    } else if (ret == ESP_OK) {
        ret = ESP_ERR_INVALID_STATE;
    }
    portEXIT_CRITICAL(&display_targets_lock);

    solar_os_display_scale_end_native(&slot->scale);
    if (slot->layer) display_publish_layer_locked(slot);
    xSemaphoreGive(present_mutex);
    display_release_slot_ref(slot_index, generation);
    solar_os_memory_free(buffer);
    return ret;
}

void solar_os_display_stop_frame_export(const char *name)
{
    if (!display_target_name_valid(name, SOLAR_OS_DISPLAY_TARGET_NAME_MAX)) {
        return;
    }

    uint8_t *free_buffer = NULL;
    portENTER_CRITICAL(&display_targets_lock);
    const int slot_index = display_find_slot_locked(name);
    if (slot_index >= 0) {
        display_target_slot_t *slot = &display_targets[slot_index];
        slot->export_enabled = false;
        free_buffer = display_detach_export_buffer_locked(slot);
    }
    portEXIT_CRITICAL(&display_targets_lock);
    solar_os_memory_free(free_buffer);
}

esp_err_t solar_os_display_acquire_frame(const char *name, solar_os_display_frame_t *frame)
{
    if (!display_target_name_valid(name, SOLAR_OS_DISPLAY_TARGET_NAME_MAX) || frame == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(frame, 0, sizeof(*frame));

    portENTER_CRITICAL(&display_targets_lock);
    const int slot_index = display_find_slot_locked(name);
    if (slot_index < 0) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_NOT_FOUND;
    }

    display_target_slot_t *slot = &display_targets[slot_index];
    if (!slot->export_enabled || slot->export_buffer == NULL) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_INVALID_STATE;
    }
    if (slot->export_publishing) {
        portEXIT_CRITICAL(&display_targets_lock);
        return ESP_ERR_TIMEOUT;
    }

    slot->export_readers++;
    uint16_t width = 0;
    uint16_t height = 0;
    display_frame_dimensions(slot->export_rotation,
                             slot->export_native_width,
                             slot->export_native_height,
                             &width,
                             &height);
    *frame = (solar_os_display_frame_t){
        .data = slot->export_buffer,
        .data_size = slot->export_buffer_size,
        .rgb565_data = slot->export_rgb565_size != 0U ?
            slot->export_buffer + slot->export_buffer_size : NULL,
        .rgb565_size = slot->export_rgb565_size,
        .frame_id = slot->export_frame_id,
        .target_generation = slot->generation,
        .width = width,
        .height = height,
        .native_width = slot->export_native_width,
        .native_height = slot->export_native_height,
        .native_stride = slot->export_native_stride,
        .target_slot = (uint8_t)slot_index,
        .rotation = slot->export_rotation,
        .black_is_one = slot->target.black_is_one,
    };
    portEXIT_CRITICAL(&display_targets_lock);
    return ESP_OK;
}

void solar_os_display_release_frame(solar_os_display_frame_t *frame)
{
    if (frame == NULL || frame->data == NULL || frame->target_slot >= SOLAR_OS_DISPLAY_TARGET_MAX) {
        return;
    }

    uint8_t *free_buffer = NULL;
    portENTER_CRITICAL(&display_targets_lock);
    display_target_slot_t *slot = &display_targets[frame->target_slot];
    if (slot->generation == frame->target_generation &&
        slot->export_buffer == frame->data &&
        slot->export_readers > 0) {
        slot->export_readers--;
        free_buffer = display_detach_export_buffer_locked(slot);
    }
    portEXIT_CRITICAL(&display_targets_lock);

    memset(frame, 0, sizeof(*frame));
    solar_os_memory_free(free_buffer);
}
