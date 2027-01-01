#include "solar_os_gfx_internal.h"

#include <stdbool.h>
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "solar_os_display.h"
#include "solar_os_font_packs.h"
#include "solar_os_fonts.h"
#include "solar_os_log.h"
#include "solar_os_memory.h"
#include "solar_os_gfx_mono_raster.h"
#include "solar_os_native_client_ui_utf8.h"

#define GFX_INDEX8_PALETTE_SIZE 256U
#define GFX_INDEX8_COLOR_COUNT 216U
#define GFX_INDEX8_LITERAL_GRAY_COUNT 23U
#define GFX_INDEX8_THEME_COUNT 17U
#define GFX_INDEX8_THEME_BASE \
    (GFX_INDEX8_COLOR_COUNT + GFX_INDEX8_LITERAL_GRAY_COUNT)
#define GFX_DIRTY_TILE_SIZE 8U
#define GFX_OPEN_ICONIC_FIRST_ENCODING 64U

_Static_assert(GFX_INDEX8_THEME_BASE + GFX_INDEX8_THEME_COUNT ==
                   GFX_INDEX8_PALETTE_SIZE,
               "INDEX8 palette layout must fill all entries");
_Static_assert(SOLAR_OS_GFX_ICON_COUNT == 223,
               "Open Iconic mapping must name every glyph");

struct solar_os_gfx_index8_surface {
    solar_os_display_surface_t surface;
    uint8_t *pixels;
    uint8_t *dirty;
    uint16_t *palette;
    uint8_t draw_index;
    uint32_t theme_foreground_rgb888;
    uint32_t theme_background_rgb888;
};

struct solar_os_gfx_snapshot {
    size_t data_size;
    size_t palette_size;
    bool index8;
    uint8_t payload[];
};

static const char *TAG = "gfx";

static bool gfx_uses_index8(const solar_os_gfx_t *gfx);
static void gfx_mark_index8_all_dirty(solar_os_gfx_t *gfx);

static const uint8_t *gfx_font_data(solar_os_gfx_font_t font)
{
    if (font == SOLAR_OS_GFX_FONT_BITMAP_5) return u8g2_font_solar_os_cg_pixel_3x5_tr;
    switch ((unsigned)font) {
    case SOLAR_OS_GFX_FONT_BITMAP_8:
        return u8g2_font_5x8_tf;
    case SOLAR_OS_GFX_FONT_SMALL:
        return u8g2_font_solar_os_default_r_12_tf;
    case SOLAR_OS_GFX_FONT_BOLD:
        return u8g2_font_solar_os_default_b_14_tf;
    case SOLAR_OS_GFX_FONT_MONO_12:
        return u8g2_font_solar_os_default_r_12_tf;
    case SOLAR_OS_GFX_FONT_MONO_14:
        return u8g2_font_solar_os_default_r_14_tf;
    case SOLAR_OS_GFX_FONT_MONO_16:
        return u8g2_font_solar_os_default_r_16_tf;
    case SOLAR_OS_GFX_FONT_MONO_18:
        return u8g2_font_solar_os_default_r_18_tf;
    case SOLAR_OS_GFX_FONT_MONO_20:
        return u8g2_font_solar_os_default_r_20_tf;
    case SOLAR_OS_GFX_FONT_MONO_22:
        return u8g2_font_solar_os_default_r_22_tf;
    case SOLAR_OS_GFX_FONT_MONO_24:
        return u8g2_font_solar_os_default_r_24_tf;
    case SOLAR_OS_GFX_FONT_BOLD_12:
        return u8g2_font_solar_os_default_b_12_tf;
    case SOLAR_OS_GFX_FONT_BOLD_14:
        return u8g2_font_solar_os_default_b_14_tf;
    case SOLAR_OS_GFX_FONT_BOLD_16:
        return u8g2_font_solar_os_default_b_16_tf;
    case SOLAR_OS_GFX_FONT_BOLD_18:
        return u8g2_font_solar_os_default_b_18_tf;
    case SOLAR_OS_GFX_FONT_BOLD_20:
        return u8g2_font_solar_os_default_b_20_tf;
    case SOLAR_OS_GFX_FONT_BOLD_22:
        return u8g2_font_solar_os_default_b_22_tf;
    case SOLAR_OS_GFX_FONT_BOLD_24:
        return u8g2_font_solar_os_default_b_24_tf;
    case SOLAR_OS_GFX_FONT_ITALIC_12:
        return u8g2_font_solar_os_default_i_12_tf;
    case SOLAR_OS_GFX_FONT_ITALIC_14:
        return u8g2_font_solar_os_default_i_14_tf;
    case SOLAR_OS_GFX_FONT_ITALIC_16:
        return u8g2_font_solar_os_default_i_16_tf;
    case SOLAR_OS_GFX_FONT_ITALIC_18:
        return u8g2_font_solar_os_default_i_18_tf;
    case SOLAR_OS_GFX_FONT_ITALIC_20:
        return u8g2_font_solar_os_default_i_20_tf;
    case SOLAR_OS_GFX_FONT_ITALIC_22:
        return u8g2_font_solar_os_default_i_22_tf;
    case SOLAR_OS_GFX_FONT_ITALIC_24:
        return u8g2_font_solar_os_default_i_24_tf;
    case SOLAR_OS_GFX_FONT_BOLD_ITALIC_12:
        return u8g2_font_solar_os_default_bi_12_tf;
    case SOLAR_OS_GFX_FONT_BOLD_ITALIC_14:
        return u8g2_font_solar_os_default_bi_14_tf;
    case SOLAR_OS_GFX_FONT_BOLD_ITALIC_16:
        return u8g2_font_solar_os_default_bi_16_tf;
    case SOLAR_OS_GFX_FONT_BOLD_ITALIC_18:
        return u8g2_font_solar_os_default_bi_18_tf;
    case SOLAR_OS_GFX_FONT_BOLD_ITALIC_20:
        return u8g2_font_solar_os_default_bi_20_tf;
    case SOLAR_OS_GFX_FONT_BOLD_ITALIC_22:
        return u8g2_font_solar_os_default_bi_22_tf;
    case SOLAR_OS_GFX_FONT_BOLD_ITALIC_24:
        return u8g2_font_solar_os_default_bi_24_tf;
    case SOLAR_OS_GFX_FONT_MONO:
    default:
        return u8g2_font_solar_os_default_r_14_tf;
    }
}

typedef struct {
    uint16_t offset, bytes;
    uint8_t last_icon;
} icon_font_block_t;

typedef struct {
    const uint8_t *header, *packed;
    const icon_font_block_t *blocks;
} icon_font_t;

#include "../../protocol/display_link/include/sdlp_lz4_block.h"
#include "generated/solar_os_icon_fonts.inc"

#define GFX_ICON_HEADER_BYTES 23U
#define GFX_ICON_GLYPH_PREFIX (GFX_ICON_HEADER_BYTES + 2U)
#define GFX_ICON_SCRATCH_BYTES (GFX_ICON_GLYPH_PREFIX + SOLAR_OS_ICON_BLOCK_BYTES + 2U)
#define GFX_ICON_LOCAL_GLYPH 32U

static const uint8_t *gfx_unpack_icon(const icon_font_t *face, unsigned icon,
                                     uint8_t scratch[GFX_ICON_SCRATCH_BYTES])
{
    const icon_font_block_t *block = face->blocks;
    unsigned first = 0;
    while (block->bytes && icon > block->last_icon) {
        first = block->last_icon + 1U;
        ++block;
    }
    if (!block->bytes || block->bytes > SOLAR_OS_ICON_BLOCK_BYTES) return NULL;
    size_t packed_bytes = block[1].offset - block->offset;
    const uint8_t *packed = face->packed + block->offset;
    uint8_t *records = scratch + GFX_ICON_GLYPH_PREFIX;
    if (packed_bytes == block->bytes) memcpy(records, packed, packed_bytes);
    else if (!solar_os_lz4_decode_block(records, block->bytes, packed, packed_bytes)) return NULL;

    uint8_t *end = records + block->bytes;
    for (; first <= icon && records < end; ++first) {
        size_t bytes = *records++;
        if (!bytes || bytes > 253 || bytes > (size_t)(end - records)) return NULL;
        if (first == icon) {
            /* Preserve the original metrics and glyph bytes. Only the glyph's
             * local encoding and its lookup offsets change. */
            uint8_t *font = records - GFX_ICON_GLYPH_PREFIX;
            memcpy(font, face->header, GFX_ICON_HEADER_BYTES);
            memset(font + 17, 0, 6);
            font[GFX_ICON_HEADER_BYTES] = GFX_ICON_LOCAL_GLYPH;
            font[GFX_ICON_HEADER_BYTES + 1] = bytes + 2U;
            records[bytes] = records[bytes + 1U] = 0;
            return font;
        }
        records += bytes;
    }
    return NULL;
}

static bool gfx_color_is_gray(solar_os_gfx_color_t color)
{
    const unsigned value = (unsigned)color;
    return value >= SOLAR_OS_GFX_COLOR_GRAY_BASE && value <= SOLAR_OS_GFX_COLOR_GRAY_LAST;
}

static bool gfx_color_is_rgb(solar_os_gfx_color_t color)
{
    return (color & 0xff000000UL) == SOLAR_OS_GFX_COLOR_RGB_FLAG;
}

static uint32_t gfx_color_rgb888(solar_os_gfx_color_t color)
{
    if (gfx_color_is_rgb(color)) {
        return color & 0x00ffffffUL;
    }
    uint8_t level = 0;
    if (gfx_color_is_gray(color)) {
        level = (uint8_t)((color - SOLAR_OS_GFX_COLOR_GRAY_BASE) * 255U /
                          SOLAR_OS_GFX_GRAY_MAX);
    } else {
        switch (color) {
        case SOLAR_OS_GFX_COLOR_WHITE: level = 255U; break;
        case SOLAR_OS_GFX_COLOR_LIGHT: level = 191U; break;
        case SOLAR_OS_GFX_COLOR_DARK: level = 80U; break;
        case SOLAR_OS_GFX_COLOR_BLACK:
        default: level = 0U; break;
        }
    }
    return ((uint32_t)level << 16U) | ((uint32_t)level << 8U) | level;
}

static uint8_t gfx_dither_threshold(solar_os_gfx_color_t color)
{
    if (gfx_color_is_rgb(color)) {
        const uint32_t rgb = gfx_color_rgb888(color);
        const uint32_t red = (rgb >> 16U) & 0xffU;
        const uint32_t green = (rgb >> 8U) & 0xffU;
        const uint32_t blue = rgb & 0xffU;
        const uint32_t luminance = (red * 77U + green * 150U + blue * 29U) >> 8U;
        return (uint8_t)((luminance * 16U + 127U) / 255U);
    }
    if (gfx_color_is_gray(color)) {
        return (uint8_t)((unsigned)color - SOLAR_OS_GFX_COLOR_GRAY_BASE);
    }

    switch (color) {
    case SOLAR_OS_GFX_COLOR_WHITE:
        return 16;
    case SOLAR_OS_GFX_COLOR_LIGHT:
        return 12;
    case SOLAR_OS_GFX_COLOR_DARK:
        return 5;
    case SOLAR_OS_GFX_COLOR_BLACK:
    default:
        return 0;
    }
}

static uint16_t gfx_rgb888_to_rgb565(uint32_t rgb888)
{
    return (uint16_t)((((rgb888 >> 19U) & 0x1fU) << 11U) |
                      (((rgb888 >> 10U) & 0x3fU) << 5U) |
                      ((rgb888 >> 3U) & 0x1fU));
}

static uint8_t gfx_index8_for_rgb888(uint32_t rgb888)
{
    const uint8_t red = (uint8_t)(rgb888 >> 16U);
    const uint8_t green = (uint8_t)(rgb888 >> 8U);
    const uint8_t blue = (uint8_t)rgb888;
    if (red == green && green == blue) {
        return (uint8_t)(GFX_INDEX8_COLOR_COUNT +
            ((unsigned)red * (GFX_INDEX8_LITERAL_GRAY_COUNT - 1U) + 127U) /
                255U);
    }
    const unsigned red_level = ((unsigned)red * 5U + 127U) / 255U;
    const unsigned green_level = ((unsigned)green * 5U + 127U) / 255U;
    const unsigned blue_level = ((unsigned)blue * 5U + 127U) / 255U;
    return (uint8_t)(red_level * 36U + green_level * 6U + blue_level);
}

static uint8_t gfx_index8_for_color(solar_os_gfx_color_t color)
{
    if (gfx_color_is_rgb(color)) {
        return gfx_index8_for_rgb888(gfx_color_rgb888(color));
    }

    const unsigned threshold = gfx_dither_threshold(color);
    return (uint8_t)(GFX_INDEX8_THEME_BASE + threshold);
}

static uint8_t gfx_blend_channel(uint8_t foreground,
                                 uint8_t background,
                                 unsigned background_weight)
{
    return (uint8_t)(((unsigned)foreground * (255U - background_weight) +
                      (unsigned)background * background_weight + 127U) / 255U);
}

static void gfx_build_index8_palette(solar_os_gfx_t *gfx)
{
    if (gfx == NULL || gfx->index8 == NULL || gfx->index8->palette == NULL) {
        return;
    }
    for (unsigned index = 0; index < GFX_INDEX8_COLOR_COUNT; index++) {
        unsigned value = index;
        uint8_t blue = (uint8_t)((value % 6U) * 255U / 5U);
        value /= 6U;
        uint8_t green = (uint8_t)((value % 6U) * 255U / 5U);
        uint8_t red = (uint8_t)((value / 6U) * 255U / 5U);
        gfx->index8->palette[index] = gfx_rgb888_to_rgb565(
            ((uint32_t)red << 16U) | ((uint32_t)green << 8U) | blue);
    }
    for (unsigned gray = 0; gray < GFX_INDEX8_LITERAL_GRAY_COUNT; gray++) {
        const uint8_t level = (uint8_t)(
            gray * 255U / (GFX_INDEX8_LITERAL_GRAY_COUNT - 1U));
        gfx->index8->palette[GFX_INDEX8_COLOR_COUNT + gray] =
            gfx_rgb888_to_rgb565(((uint32_t)level << 16U) |
                                 ((uint32_t)level << 8U) | level);
    }

    uint32_t foreground = 0x000000U;
    uint32_t background = 0xffffffU;
    (void)solar_os_display_get_colors(&foreground, &background);
    gfx->index8->theme_foreground_rgb888 = foreground;
    gfx->index8->theme_background_rgb888 = background;
    if (gfx->palette_inverted) {
        const uint32_t swap = foreground;
        foreground = background;
        background = swap;
    }
    for (unsigned level = 0; level < GFX_INDEX8_THEME_COUNT; level++) {
        const unsigned background_weight =
            level * 255U / (GFX_INDEX8_THEME_COUNT - 1U);
        const uint8_t red = gfx_blend_channel((uint8_t)(foreground >> 16U),
                                              (uint8_t)(background >> 16U),
                                              background_weight);
        const uint8_t green = gfx_blend_channel((uint8_t)(foreground >> 8U),
                                                (uint8_t)(background >> 8U),
                                                background_weight);
        const uint8_t blue = gfx_blend_channel((uint8_t)foreground,
                                               (uint8_t)background,
                                               background_weight);
        gfx->index8->palette[GFX_INDEX8_THEME_BASE + level] =
            gfx_rgb888_to_rgb565(((uint32_t)red << 16U) |
                                 ((uint32_t)green << 8U) | blue);
    }
}

static void gfx_sync_index8_theme(solar_os_gfx_t *gfx)
{
    if (!gfx_uses_index8(gfx)) {
        return;
    }

    uint32_t foreground = 0;
    uint32_t background = 0;
    if (solar_os_display_get_colors(&foreground, &background) != ESP_OK ||
        (foreground == gfx->index8->theme_foreground_rgb888 &&
         background == gfx->index8->theme_background_rgb888)) {
        return;
    }

    gfx_build_index8_palette(gfx);
    gfx_mark_index8_all_dirty(gfx);
    gfx->dirty = true;
}

static bool gfx_uses_index8(const solar_os_gfx_t *gfx)
{
    return gfx != NULL && gfx->index8 != NULL &&
        gfx->index8->surface.format == SOLAR_OS_DISPLAY_FORMAT_INDEX8 &&
        gfx->index8->pixels != NULL;
}

static uint8_t gfx_apply_polarity(const solar_os_gfx_t *gfx, uint8_t white_bit)
{
    return gfx != NULL ? solar_os_display_canvas_mono_bit(gfx->u8g2,
        gfx->black_is_one, gfx->palette_inverted, white_bit) : white_bit;
}

static uint8_t gfx_binary_draw_color(const solar_os_gfx_t *gfx, solar_os_gfx_color_t color)
{
    return gfx_apply_polarity(gfx, gfx_dither_threshold(color) >= 8 ? 1 : 0);
}

static uint8_t gfx_pattern_draw_color(const solar_os_gfx_t *gfx,
                                      solar_os_gfx_color_t color,
                                      int x,
                                      int y)
{
    static const uint8_t bayer4[4][4] = {
        {0, 8, 2, 10},
        {12, 4, 14, 6},
        {3, 11, 1, 9},
        {15, 7, 13, 5},
    };

    const uint8_t threshold = gfx_dither_threshold(color);
    if (threshold == 0) {
        return gfx_apply_polarity(gfx, 0);
    }
    if (threshold >= 16) {
        return gfx_apply_polarity(gfx, 1);
    }

    return gfx_apply_polarity(gfx, bayer4[y & 3][x & 3] < threshold ? 1 : 0);
}

static bool gfx_ready(const solar_os_gfx_t *gfx)
{
    return gfx != NULL && gfx->u8g2 != NULL;
}

static solar_os_display_rotation_t gfx_rotation(const u8g2_t *u8g2)
{
    if (u8g2 != NULL && u8g2->cb == U8G2_R1) {
        return SOLAR_OS_DISPLAY_ROTATION_90;
    }
    if (u8g2 != NULL && u8g2->cb == U8G2_R2) {
        return SOLAR_OS_DISPLAY_ROTATION_180;
    }
    if (u8g2 != NULL && u8g2->cb == U8G2_R3) {
        return SOLAR_OS_DISPLAY_ROTATION_270;
    }
    return SOLAR_OS_DISPLAY_ROTATION_0;
}

static void gfx_logical_to_native(const solar_os_display_surface_t *surface,
                                  int x,
                                  int y,
                                  int *native_x,
                                  int *native_y)
{
    int mapped_x = x;
    int mapped_y = y;
    switch (surface->rotation) {
    case SOLAR_OS_DISPLAY_ROTATION_90:
        mapped_x = (int)surface->native_width - 1 - y;
        mapped_y = x;
        break;
    case SOLAR_OS_DISPLAY_ROTATION_180:
        mapped_x = (int)surface->native_width - 1 - x;
        mapped_y = (int)surface->native_height - 1 - y;
        break;
    case SOLAR_OS_DISPLAY_ROTATION_270:
        mapped_x = y;
        mapped_y = (int)surface->native_height - 1 - x;
        break;
    case SOLAR_OS_DISPLAY_ROTATION_0:
    default:
        break;
    }
    *native_x = mapped_x;
    *native_y = mapped_y;
}

static void gfx_mark_index8_dirty_rect(solar_os_gfx_t *gfx,
                                       int x,
                                       int y,
                                       int width,
                                       int height)
{
    if (!gfx_uses_index8(gfx) || gfx->index8->dirty == NULL ||
        width <= 0 || height <= 0) {
        return;
    }
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + width - 1;
    int y1 = y + height - 1;
    const solar_os_display_surface_t *surface = &gfx->index8->surface;
    if (x1 >= (int)surface->width) x1 = (int)surface->width - 1;
    if (y1 >= (int)surface->height) y1 = (int)surface->height - 1;
    if (x0 > x1 || y0 > y1) {
        return;
    }

    int native_x[4];
    int native_y[4];
    gfx_logical_to_native(surface, x0, y0, &native_x[0], &native_y[0]);
    gfx_logical_to_native(surface, x1, y0, &native_x[1], &native_y[1]);
    gfx_logical_to_native(surface, x0, y1, &native_x[2], &native_y[2]);
    gfx_logical_to_native(surface, x1, y1, &native_x[3], &native_y[3]);
    int min_x = native_x[0];
    int max_x = native_x[0];
    int min_y = native_y[0];
    int max_y = native_y[0];
    for (size_t index = 1; index < 4; index++) {
        if (native_x[index] < min_x) min_x = native_x[index];
        if (native_x[index] > max_x) max_x = native_x[index];
        if (native_y[index] < min_y) min_y = native_y[index];
        if (native_y[index] > max_y) max_y = native_y[index];
    }
    for (int tile_y = min_y / GFX_DIRTY_TILE_SIZE;
         tile_y <= max_y / GFX_DIRTY_TILE_SIZE; tile_y++) {
        for (int tile_x = min_x / GFX_DIRTY_TILE_SIZE;
             tile_x <= max_x / GFX_DIRTY_TILE_SIZE; tile_x++) {
            gfx->index8->dirty[(size_t)tile_y * surface->dirty_stride +
                               ((unsigned)tile_x >> 3U)] |=
                (uint8_t)(1U << ((unsigned)tile_x & 7U));
        }
    }
}

static void gfx_mark_index8_all_dirty(solar_os_gfx_t *gfx)
{
    if (gfx_uses_index8(gfx) && gfx->index8->dirty != NULL) {
        memset(gfx->index8->dirty, 0xff, gfx->index8->surface.dirty_size);
    }
}

esp_err_t solar_os_gfx_enable_index8(solar_os_gfx_t *gfx)
{
    if (!gfx_ready(gfx)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (gfx_uses_index8(gfx)) {
        return ESP_OK;
    }
    const u8x8_display_info_t *info = u8g2_GetU8x8(gfx->u8g2)->display_info;
    if (info == NULL || info->pixel_width == 0 || info->pixel_height == 0) {
        return ESP_ERR_INVALID_STATE;
    }
    const uint16_t width = u8g2_GetDisplayWidth(gfx->u8g2);
    const uint16_t height = u8g2_GetDisplayHeight(gfx->u8g2);
    const uint16_t dirty_columns =
        (uint16_t)((info->pixel_width + GFX_DIRTY_TILE_SIZE - 1U) /
                   GFX_DIRTY_TILE_SIZE);
    const uint16_t dirty_rows =
        (uint16_t)((info->pixel_height + GFX_DIRTY_TILE_SIZE - 1U) /
                   GFX_DIRTY_TILE_SIZE);
    const uint16_t dirty_stride = (uint16_t)((dirty_columns + 7U) / 8U);
    const size_t state_bytes =
        (sizeof(solar_os_gfx_index8_surface_t) + sizeof(uint32_t) - 1U) &
        ~(sizeof(uint32_t) - 1U);
    const size_t pixel_bytes = (size_t)width * height;
    const size_t dirty_bytes = (size_t)dirty_stride * dirty_rows;
    const size_t pixel_offset = state_bytes;
    const size_t dirty_offset = pixel_offset + pixel_bytes;
    const size_t palette_offset = dirty_offset + dirty_bytes;
    const size_t palette_aligned = (palette_offset + sizeof(uint16_t) - 1U) &
        ~(sizeof(uint16_t) - 1U);
    const size_t palette_bytes = GFX_INDEX8_PALETTE_SIZE * sizeof(uint16_t);
    const size_t hashes_offset = (palette_aligned + palette_bytes +
        sizeof(uint32_t) - 1U) & ~(sizeof(uint32_t) - 1U);
    const size_t hash_count = (size_t)dirty_columns * dirty_rows;
    const size_t allocation_size = hashes_offset +
        hash_count * sizeof(uint32_t);
    uint8_t *storage = solar_os_memory_calloc(
        1, allocation_size, SOLAR_OS_MEMORY_EXTERNAL_REQUIRED, "gfx.index8");
    if (storage == NULL) {
        return ESP_ERR_NO_MEM;
    }

    solar_os_gfx_index8_surface_t *index8 = (void *)storage;
    index8->pixels = storage + pixel_offset;
    index8->dirty = storage + dirty_offset;
    index8->palette = (uint16_t *)(storage + palette_aligned);
    index8->surface = (solar_os_display_surface_t){
        .data = index8->pixels,
        .data_size = pixel_bytes,
        .palette_rgb565 = index8->palette,
        .palette_size = GFX_INDEX8_PALETTE_SIZE,
        .dirty_tiles = index8->dirty,
        .dirty_size = dirty_bytes,
        .presented_hashes = (uint32_t *)(storage + hashes_offset),
        .presented_hash_count = hash_count,
        .width = width,
        .height = height,
        .stride = width,
        .native_width = info->pixel_width,
        .native_height = info->pixel_height,
        .dirty_stride = dirty_stride,
        .hash_stride = dirty_columns,
        .tile_size = GFX_DIRTY_TILE_SIZE,
        .format = SOLAR_OS_DISPLAY_FORMAT_INDEX8,
        .rotation = gfx_rotation(gfx->u8g2),
    };
    gfx->index8 = index8;
    gfx_build_index8_palette(gfx);
    index8->draw_index = gfx_index8_for_color(gfx->color);
    gfx_mark_index8_all_dirty(gfx);
    gfx->dirty = true;
    SOLAR_OS_LOGI(TAG, "INDEX8 surface ready: %ux%u, %u external bytes",
                  (unsigned)width, (unsigned)height,
                  (unsigned)allocation_size);
    return ESP_OK;
}

void solar_os_gfx_prepare_surface(solar_os_gfx_t *gfx)
{
    if (!gfx_ready(gfx)) {
        return;
    }
    if (gfx_uses_index8(gfx)) {
        solar_os_display_surface_t *surface = &gfx->index8->surface;
        const uint16_t width = u8g2_GetDisplayWidth(gfx->u8g2);
        const uint16_t height = u8g2_GetDisplayHeight(gfx->u8g2);
        const solar_os_display_rotation_t rotation = gfx_rotation(gfx->u8g2);
        if (surface->width == width && surface->height == height && surface->rotation == rotation)
            return;
        if ((size_t)width * height == surface->data_size) {
            surface->width = width;
            surface->height = height;
            surface->stride = width;
            surface->rotation = rotation;
            gfx_mark_index8_all_dirty(gfx);
            if (surface->presented_hashes)
                memset(surface->presented_hashes, 0, surface->presented_hash_count * sizeof(uint32_t));
            gfx->dirty = true;
            return;
        }
        solar_os_gfx_release_surface(gfx);
    }

    char target_name[SOLAR_OS_DISPLAY_TARGET_NAME_MAX] = {0};
    solar_os_display_target_t target;
    if (!solar_os_display_target_name_for_u8g2(
            gfx->u8g2, target_name, sizeof(target_name)) ||
        !solar_os_display_find_target(target_name, &target) ||
        target.prefer_mono ||
        (target.surface_formats & SOLAR_OS_DISPLAY_FORMAT_INDEX8_BIT) == 0U) {
        return;
    }
    (void)solar_os_gfx_enable_index8(gfx);
}

void solar_os_gfx_release_surface(solar_os_gfx_t *gfx)
{
    void *storage = solar_os_gfx_detach_surface_storage(gfx);
    if (storage != NULL) {
        solar_os_memory_free(storage);
        SOLAR_OS_LOGI(TAG, "indexed surface released");
    }
}

void *solar_os_gfx_detach_surface_storage(solar_os_gfx_t *gfx)
{
    if (gfx == NULL) {
        return NULL;
    }
    void *storage = gfx->index8;
    gfx->index8 = NULL;
    return storage;
}

const solar_os_display_surface_t *solar_os_gfx_surface(const solar_os_gfx_t *gfx)
{
    return gfx_uses_index8(gfx) ? &gfx->index8->surface : NULL;
}

static size_t gfx_u8g2_buffer_size(const solar_os_gfx_t *gfx)
{
    if (!gfx_ready(gfx) || u8g2_GetBufferPtr(gfx->u8g2) == NULL) {
        return 0U;
    }
    return (size_t)gfx->u8g2->pixel_buf_width *
        u8g2_GetBufferTileHeight(gfx->u8g2);
}

esp_err_t solar_os_gfx_snapshot_capture(
    const solar_os_gfx_t *gfx,
    solar_os_gfx_snapshot_t **snapshot)
{
    if (!gfx_ready(gfx) || snapshot == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    const solar_os_display_surface_t *surface = solar_os_gfx_surface(gfx);
    const bool index8 = surface != NULL;
    const size_t data_size = index8 ?
        surface->data_size : gfx_u8g2_buffer_size(gfx);
    const size_t palette_size = index8 ? surface->palette_size : 0U;
    if (palette_size > SIZE_MAX / sizeof(uint16_t)) {
        return ESP_ERR_INVALID_SIZE;
    }
    const size_t palette_bytes = palette_size * sizeof(uint16_t);
    if (data_size == 0U || data_size > SIZE_MAX - palette_bytes ||
        sizeof(solar_os_gfx_snapshot_t) >
            SIZE_MAX - data_size - palette_bytes) {
        return ESP_ERR_INVALID_SIZE;
    }

    solar_os_gfx_snapshot_t *captured = solar_os_memory_alloc(
        sizeof(*captured) + data_size + palette_bytes,
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
        "session.gfx");
    if (captured == NULL) {
        return ESP_ERR_NO_MEM;
    }
    captured->data_size = data_size;
    captured->palette_size = palette_size;
    captured->index8 = index8;
    memcpy(captured->payload,
           index8 ? surface->data : u8g2_GetBufferPtr(gfx->u8g2),
           data_size);
    if (index8 && palette_bytes > 0U) {
        memcpy(captured->payload + data_size,
               surface->palette_rgb565,
               palette_bytes);
    }

    solar_os_gfx_snapshot_destroy(*snapshot);
    *snapshot = captured;
    return ESP_OK;
}

esp_err_t solar_os_gfx_snapshot_restore(
    solar_os_gfx_t *gfx,
    const solar_os_gfx_snapshot_t *snapshot)
{
    if (!gfx_ready(gfx) || snapshot == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (snapshot->index8) {
        solar_os_gfx_prepare_surface(gfx);
        const solar_os_display_surface_t *surface = solar_os_gfx_surface(gfx);
        if (surface == NULL || surface->data_size != snapshot->data_size ||
            surface->palette_size != snapshot->palette_size) {
            return ESP_ERR_INVALID_SIZE;
        }
        memcpy((void *)surface->data, snapshot->payload, snapshot->data_size);
        memcpy((void *)surface->palette_rgb565,
               snapshot->payload + snapshot->data_size,
               snapshot->palette_size * sizeof(uint16_t));
        gfx_mark_index8_all_dirty(gfx);
        if (surface->presented_hashes != NULL) {
            memset(surface->presented_hashes,
                   0,
                   surface->presented_hash_count * sizeof(uint32_t));
        }
    } else {
        const size_t buffer_size = gfx_u8g2_buffer_size(gfx);
        if (buffer_size != snapshot->data_size) {
            return ESP_ERR_INVALID_SIZE;
        }
        memcpy(u8g2_GetBufferPtr(gfx->u8g2),
               snapshot->payload,
               snapshot->data_size);
    }

    gfx->dirty = true;
    solar_os_gfx_present(gfx);
    return ESP_OK;
}

void solar_os_gfx_snapshot_destroy(solar_os_gfx_snapshot_t *snapshot)
{
    solar_os_memory_free(snapshot);
}

static bool gfx_valid_rect(int width, int height)
{
    return width > 0 && height > 0;
}

bool solar_os_gfx_display_target_name(const solar_os_gfx_t *gfx,
                                      char *name,
                                      size_t name_len)
{
    return gfx_ready(gfx) &&
        solar_os_display_target_name_for_u8g2(gfx->u8g2, name, name_len);
}

static void gfx_sort_ints(int *values, size_t count)
{
    for (size_t i = 1; i < count; i++) {
        const int value = values[i];
        size_t j = i;
        while (j > 0 && values[j - 1] > value) {
            values[j] = values[j - 1];
            j--;
        }
        values[j] = value;
    }
}

static void gfx_apply_draw_state(solar_os_gfx_t *gfx)
{
    if (!gfx_ready(gfx)) {
        return;
    }

    u8g2_SetDrawColor(gfx->u8g2, gfx_binary_draw_color(gfx, gfx->color));
    u8g2_SetBitmapMode(gfx->u8g2, 1);
    u8g2_SetFont(gfx->u8g2, gfx_font_data(gfx->font));
    u8g2_SetFontMode(gfx->u8g2, 1);
    u8g2_SetFontPosBaseline(gfx->u8g2);
}

static void gfx_mark_dirty(solar_os_gfx_t *gfx)
{
    if (gfx != NULL) {
        gfx->dirty = true;
    }
}

static void gfx_draw_hline_raw_clipped(solar_os_gfx_t *gfx, int x, int y, int width);

static void gfx_draw_hline_shade_clipped(solar_os_gfx_t *gfx, int x, int y, int width)
{
    if (!gfx_ready(gfx)) {
        return;
    }

    gfx_draw_hline_raw_clipped(gfx, x, y, width);
}

static void gfx_draw_hline_raw_clipped(solar_os_gfx_t *gfx, int x, int y, int width)
{
    if (!gfx_ready(gfx) || width <= 0) {
        return;
    }

    const solar_os_display_rect_t canvas = solar_os_display_canvas_rect(gfx->u8g2);
    x += canvas.x;
    y += canvas.y;

    const int display_width = (int)u8g2_GetDisplayWidth(gfx->u8g2);
    const int display_height = (int)u8g2_GetDisplayHeight(gfx->u8g2);
    if (y < 0 || y >= display_height) {
        return;
    }

    int start = x;
    int end = x + width;
    if (end <= 0 || start >= display_width) {
        return;
    }
    if (start < 0) {
        start = 0;
    }
    if (end > display_width) {
        end = display_width;
    }
    if (end <= start) {
        return;
    }

    if (gfx_uses_index8(gfx)) {
        memset(gfx->index8->pixels +
                   (size_t)y * gfx->index8->surface.stride + start,
               gfx->index8->draw_index,
               (size_t)(end - start));
        gfx_mark_index8_dirty_rect(gfx, start, y, end - start, 1);
        return;
    }

    const uint8_t threshold = gfx_dither_threshold(gfx->color);
    if (threshold == 0 || threshold >= 16) {
        u8g2_SetDrawColor(gfx->u8g2, gfx_apply_polarity(gfx, threshold >= 16 ? 1 : 0));
        u8g2_DrawHLine(gfx->u8g2,
                       (u8g2_uint_t)start,
                       (u8g2_uint_t)y,
                       (u8g2_uint_t)(end - start));
        return;
    }

    int run_start = start;
    uint8_t run_color = gfx_pattern_draw_color(gfx, gfx->color, start, y);
    for (int col = start + 1; col < end; col++) {
        const uint8_t color = gfx_pattern_draw_color(gfx, gfx->color, col, y);
        if (color == run_color) {
            continue;
        }

        u8g2_SetDrawColor(gfx->u8g2, run_color);
        u8g2_DrawHLine(gfx->u8g2,
                       (u8g2_uint_t)run_start,
                       (u8g2_uint_t)y,
                       (u8g2_uint_t)(col - run_start));
        run_start = col;
        run_color = color;
    }

    u8g2_SetDrawColor(gfx->u8g2, run_color);
    u8g2_DrawHLine(gfx->u8g2,
                   (u8g2_uint_t)run_start,
                   (u8g2_uint_t)y,
                   (u8g2_uint_t)(end - run_start));
}

void solar_os_gfx_init(solar_os_gfx_t *gfx, u8g2_t *u8g2)
{
    if (gfx == NULL) {
        return;
    }

    memset(gfx, 0, sizeof(*gfx));
    gfx->u8g2 = u8g2;
    gfx->color = SOLAR_OS_GFX_COLOR_BLACK;
    gfx->font = SOLAR_OS_GFX_FONT_MONO;
    gfx->line_style = SOLAR_OS_GFX_LINE_SOLID;
}

void solar_os_gfx_set_black_is_one(solar_os_gfx_t *gfx, bool black_is_one)
{
    if (gfx == NULL) {
        return;
    }

    gfx->black_is_one = black_is_one;
}

void solar_os_gfx_set_palette_inverted(solar_os_gfx_t *gfx, bool inverted)
{
    if (gfx == NULL) {
        return;
    }
    if (gfx->palette_inverted == inverted) {
        return;
    }

    gfx->palette_inverted = inverted;
    if (gfx_uses_index8(gfx)) {
        gfx_build_index8_palette(gfx);
        gfx_mark_index8_all_dirty(gfx);
    }
    gfx->dirty = true;
}

size_t solar_os_gfx_width(const solar_os_gfx_t *gfx)
{
    return solar_os_gfx_canvas_bounds(gfx).width;
}

size_t solar_os_gfx_height(const solar_os_gfx_t *gfx)
{
    return solar_os_gfx_canvas_bounds(gfx).height;
}

solar_os_display_rect_t solar_os_gfx_canvas_bounds(const solar_os_gfx_t *gfx)
{
    solar_os_display_rect_t bounds = solar_os_display_canvas_rect(gfx_ready(gfx) ? gfx->u8g2 : NULL);
    bounds.x = bounds.y = 0;
    return bounds;
}

solar_os_display_rect_t solar_os_gfx_panel_bounds(const solar_os_gfx_t *gfx)
{
    if (!gfx_ready(gfx)) return (solar_os_display_rect_t){0};
    const solar_os_display_rect_t canvas = solar_os_display_canvas_rect(gfx->u8g2);
    const solar_os_display_geometry_t *g = solar_os_display_geometry_for(gfx->u8g2);
    return (solar_os_display_rect_t){-canvas.x, -canvas.y,
        g ? g->panel.width : u8g2_GetDisplayWidth(gfx->u8g2),
        g ? g->panel.height : u8g2_GetDisplayHeight(gfx->u8g2)};
}

bool solar_os_gfx_dimensions(const solar_os_gfx_t *gfx, uint16_t *width, uint16_t *height)
{
    if (width == NULL || height == NULL) return false;
    *width = *height = 0;
    if (!gfx_ready(gfx)) return false;
    const solar_os_display_rect_t canvas = solar_os_gfx_canvas_bounds(gfx);
    *width = canvas.width;
    *height = canvas.height;
    return *width != 0 && *height != 0;
}

solar_os_display_format_t solar_os_gfx_format(const solar_os_gfx_t *gfx)
{
    return gfx_uses_index8(gfx) ? SOLAR_OS_DISPLAY_FORMAT_INDEX8 :
        SOLAR_OS_DISPLAY_FORMAT_MONO1;
}

bool solar_os_gfx_palette_inverted(const solar_os_gfx_t *gfx)
{
    return gfx != NULL && gfx->palette_inverted;
}

solar_os_gfx_color_t solar_os_gfx_gray(uint8_t level)
{
    if (level > SOLAR_OS_GFX_GRAY_MAX) {
        level = SOLAR_OS_GFX_GRAY_MAX;
    }

    return (solar_os_gfx_color_t)(SOLAR_OS_GFX_COLOR_GRAY_BASE + level);
}

solar_os_gfx_color_t solar_os_gfx_rgb(uint8_t red, uint8_t green, uint8_t blue)
{
    return SOLAR_OS_GFX_COLOR_RGB_FLAG | ((uint32_t)red << 16U) |
        ((uint32_t)green << 8U) | blue;
}

bool solar_os_gfx_color_is_valid(solar_os_gfx_color_t color)
{
    if (gfx_color_is_gray(color) || gfx_color_is_rgb(color)) {
        return true;
    }

    return color == SOLAR_OS_GFX_COLOR_WHITE ||
        color == SOLAR_OS_GFX_COLOR_LIGHT ||
        color == SOLAR_OS_GFX_COLOR_DARK ||
        color == SOLAR_OS_GFX_COLOR_BLACK;
}

void solar_os_gfx_set_color(solar_os_gfx_t *gfx, solar_os_gfx_color_t color)
{
    if (gfx == NULL) {
        return;
    }

    gfx->color = color;
    if (gfx_uses_index8(gfx)) {
        gfx->index8->draw_index = gfx_index8_for_color(color);
    }
}

solar_os_gfx_color_t solar_os_gfx_color(const solar_os_gfx_t *gfx)
{
    return gfx != NULL ? gfx->color : SOLAR_OS_GFX_COLOR_BLACK;
}

void solar_os_gfx_set_font(solar_os_gfx_t *gfx, solar_os_gfx_font_t font)
{
    if (gfx == NULL) {
        return;
    }

    gfx->font = font;
}

solar_os_gfx_font_t solar_os_gfx_font(const solar_os_gfx_t *gfx)
{
    return gfx != NULL ? gfx->font : SOLAR_OS_GFX_FONT_MONO;
}

/* Text that the current face lacks glyphs for (Cyrillic and so on) is drawn
 * glyph by glyph, taking those from a loaded font pack. Text the face covers,
 * or that no pack can complete, takes the plain U8g2 path. */
static bool gfx_text_needs_pack(solar_os_gfx_t *gfx, const char *text)
{
    if (solar_os_font_pack_count() == 0) {
        return false;
    }
    const uint8_t *base = gfx_font_data(gfx->font);
    solar_os_font_face_ref_t ref = {0};
    for (const char *p = text; ; ) {
        const uint32_t codepoint = solar_os_utf8_next(&p);
        if (codepoint == 0) {
            return false;
        }
        if (codepoint > 0xffU && codepoint <= 0xffffU &&
            !u8g2_IsGlyph(gfx->u8g2, (uint16_t)codepoint) &&
            solar_os_font_fallback(base, codepoint, &ref)) {
            solar_os_font_face_release(&ref);
            return true;
        }
    }
}

static uint16_t gfx_select_glyph(solar_os_gfx_t *gfx, const uint8_t *base,
                                 uint32_t codepoint, solar_os_font_face_ref_t *ref)
{
    const uint16_t glyph = codepoint > 0xffffU ? 0xfffdU : (uint16_t)codepoint;
    u8g2_SetFont(gfx->u8g2, base);
    if (ref->face) solar_os_font_face_release(ref);
    if (glyph > 0xffU && !u8g2_IsGlyph(gfx->u8g2, glyph) &&
        solar_os_font_fallback(base, glyph, ref)) u8g2_SetFont(gfx->u8g2, ref->face);
    return glyph;
}

static int gfx_utf8_walk(solar_os_gfx_t *gfx,
                         int x,
                         int baseline_y,
                         const char *text,
                         bool draw)
{
    const uint8_t *base = gfx_font_data(gfx->font);
    solar_os_font_face_ref_t ref = {0};
    int advance = 0;
    for (const char *p = text; ; ) {
        const uint32_t codepoint = solar_os_utf8_next(&p);
        if (codepoint == 0) {
            break;
        }
        const uint16_t glyph = gfx_select_glyph(gfx, base, codepoint, &ref);
        if (draw) {
            advance += (int)u8g2_DrawGlyph(gfx->u8g2, (u8g2_uint_t)(x + advance),
                                           (u8g2_uint_t)baseline_y, glyph);
        } else {
            advance += (int)u8g2_GetGlyphWidth(gfx->u8g2, glyph);
        }
    }
    u8g2_SetFont(gfx->u8g2, base);
    if (ref.face) solar_os_font_face_release(&ref);
    return advance;
}

static int gfx_utf8_width(solar_os_gfx_t *gfx, const char *text)
{
    return gfx_text_needs_pack(gfx, text) ? gfx_utf8_walk(gfx, 0, 0, text, false)
                                          : (int)u8g2_GetUTF8Width(gfx->u8g2, text);
}

static void gfx_draw_utf8(solar_os_gfx_t *gfx, int x, int baseline_y, const char *text)
{
    if (gfx_text_needs_pack(gfx, text)) {
        (void)gfx_utf8_walk(gfx, x, baseline_y, text, true);
    } else {
        u8g2_DrawUTF8(gfx->u8g2, (u8g2_uint_t)x, (u8g2_uint_t)baseline_y, text);
    }
}

size_t solar_os_gfx_text_width(solar_os_gfx_t *gfx, const char *text)
{
    if (!gfx_ready(gfx) || text == NULL) {
        return 0;
    }

    gfx_apply_draw_state(gfx);
    return (size_t)gfx_utf8_width(gfx, text);
}

typedef struct {
    size_t bytes;
    int64_t advance, left, right;
    int ascent, descent;
} gfx_text_span_metrics_t;

/* Text reference heights only account for A and g, which may be absent from
 * a font pack. Use the full face bounds when copying the rendered pixels. */
static void gfx_include_font_height(gfx_text_span_metrics_t *run, const u8g2_t *u8g2)
{
    const int descent = u8g2->font_info.y_offset;
    const int ascent = u8g2_GetMaxCharHeight(u8g2) + descent;
    if (ascent > run->ascent) run->ascent = ascent;
    if (descent < run->descent) run->descent = descent;
}

/* Measure and optionally draw a bounded run with exactly the same face choice.
 * Keep a wide pen: U8g2's 16-bit coordinate must never wrap long text back onto
 * the display. Font metrics include fallback faces and overhanging glyphs. */
static gfx_text_span_metrics_t gfx_text_span_walk(solar_os_gfx_t *gfx,
    const char *text, size_t length, size_t max_pixels, bool draw, int64_t x, int64_t y,
    int64_t minimum_advance)
{
    gfx_text_span_metrics_t run = {0};
    const uint8_t *base = gfx_font_data(gfx->font);
    solar_os_font_face_ref_t ref = {0};
    while (run.bytes < length) {
        uint32_t codepoint;
        const size_t bytes = solar_os_ui_utf8_decode_n(text + run.bytes, length - run.bytes, &codepoint);
        if (!bytes) break;
        const uint16_t glyph = gfx_select_glyph(gfx, base, codepoint, &ref);
        gfx->u8g2->font_decode.glyph_width = 0;
        gfx->u8g2->glyph_x_offset = 0;
        const int delta = u8g2_GetGlyphWidth(gfx->u8g2, glyph);
        if (run.advance > INT64_MAX - 512 || run.advance < INT64_MIN + 512) break;
        const int64_t next = run.advance + delta;
        const int64_t left = run.advance + gfx->u8g2->glyph_x_offset;
        const int64_t right = left + gfx->u8g2->font_decode.glyph_width;
        if ((next > 0 && (uint64_t)next > max_pixels) ||
            (right > 0 && (uint64_t)right > max_pixels)) break;
        if (left < run.left) run.left = left;
        if (right > run.right) run.right = right;
        gfx_include_font_height(&run, gfx->u8g2);
        if (draw && run.advance >= INT16_MIN - x && run.advance <= INT16_MAX - x &&
            y >= INT16_MIN && y <= INT16_MAX)
            u8g2_DrawGlyph(gfx->u8g2, (u8g2_uint_t)(x + run.advance), (u8g2_uint_t)y, glyph);
        run.advance = next;
        run.bytes += bytes;
        if (minimum_advance > 0 && run.advance >= minimum_advance) break;
    }
    u8g2_SetFont(gfx->u8g2, base);
    if (ref.face) solar_os_font_face_release(&ref);
    return run;
}

size_t solar_os_gfx_text_advance(solar_os_gfx_t *gfx, const char *text, size_t length)
{
    if (!gfx_ready(gfx) || !text) return 0;
    gfx_apply_draw_state(gfx);
    const gfx_text_span_metrics_t run = gfx_text_span_walk(gfx, text, length, SIZE_MAX, false, 0, 0, 0);
    return run.advance > 0 ? (size_t)run.advance : 0;
}

size_t solar_os_gfx_text_fit(solar_os_gfx_t *gfx, const char *text, size_t length,
                             size_t max_pixels, size_t *advance)
{
    if (advance) *advance = 0;
    if (!gfx_ready(gfx) || !text) return 0;
    gfx_apply_draw_state(gfx);
    const gfx_text_span_metrics_t run = gfx_text_span_walk(gfx, text, length, max_pixels, false, 0, 0, 0);
    if (advance && run.advance > 0) *advance = (size_t)run.advance;
    return run.bytes;
}

size_t solar_os_gfx_text_tail(solar_os_gfx_t *gfx, const char *text, size_t length,
                              size_t max_pixels, size_t *advance)
{
    if (advance) *advance = 0;
    if (!gfx_ready(gfx) || !text) return 0;
    gfx_apply_draw_state(gfx);
    const gfx_text_span_metrics_t run = gfx_text_span_walk(gfx, text, length, SIZE_MAX, false, 0, 0, 0);
    gfx_text_span_metrics_t skipped = {0};
    if (run.advance > 0 && (uint64_t)run.advance > max_pixels)
        skipped = gfx_text_span_walk(gfx, text, run.bytes, SIZE_MAX, false, 0, 0,
            run.advance - (int64_t)max_pixels);
    if (advance && run.advance > skipped.advance) *advance = (size_t)(run.advance - skipped.advance);
    return skipped.bytes;
}

void solar_os_gfx_set_line_style(solar_os_gfx_t *gfx, solar_os_gfx_line_style_t style)
{
    if (gfx == NULL) {
        return;
    }

    switch (style) {
    case SOLAR_OS_GFX_LINE_SOLID:
    case SOLAR_OS_GFX_LINE_DOTTED:
    case SOLAR_OS_GFX_LINE_DASHED:
        gfx->line_style = style;
        break;
    default:
        break;
    }
}

solar_os_gfx_line_style_t solar_os_gfx_line_style(const solar_os_gfx_t *gfx)
{
    return gfx != NULL ? gfx->line_style : SOLAR_OS_GFX_LINE_SOLID;
}

void solar_os_gfx_clear(solar_os_gfx_t *gfx, solar_os_gfx_color_t color)
{
    if (!gfx_ready(gfx)) {
        return;
    }

    const solar_os_gfx_color_t previous_color = gfx->color;
    gfx->color = color;
    if (gfx_uses_index8(gfx)) {
        const uint8_t index = gfx_index8_for_color(color);
        memset(gfx->index8->pixels, index, gfx->index8->surface.data_size);
        gfx_mark_index8_all_dirty(gfx);
        gfx->color = previous_color;
        gfx->index8->draw_index =
            gfx_index8_for_color(previous_color);
        gfx_mark_dirty(gfx);
        return;
    }
    const solar_os_display_rect_t panel = solar_os_gfx_panel_bounds(gfx);
    for (int y = panel.y; y < panel.y + panel.height; y++) {
        gfx_draw_hline_shade_clipped(gfx, panel.x, y, panel.width);
    }
    gfx->color = previous_color;
    gfx_mark_dirty(gfx);
}

void solar_os_gfx_pixel(solar_os_gfx_t *gfx, int x, int y)
{
    if (!gfx_ready(gfx)) {
        return;
    }

    gfx_draw_hline_shade_clipped(gfx, x, y, 1);
    gfx_mark_dirty(gfx);
}

void solar_os_gfx_line(solar_os_gfx_t *gfx, int x0, int y0, int x1, int y1)
{
    if (!gfx_ready(gfx)) {
        return;
    }

    int dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int sx = x0 < x1 ? 1 : -1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0;
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    unsigned step = 0;

    while (true) {
        bool draw = true;
        switch (gfx->line_style) {
        case SOLAR_OS_GFX_LINE_DOTTED:
            draw = (step % 4U) == 0U;
            break;
        case SOLAR_OS_GFX_LINE_DASHED:
            draw = (step % 12U) < 7U;
            break;
        case SOLAR_OS_GFX_LINE_SOLID:
        default:
            draw = true;
            break;
        }
        if (draw) {
            gfx_draw_hline_shade_clipped(gfx, x0, y0, 1);
        }
        if (x0 == x1 && y0 == y1) {
            break;
        }
        step++;
        const int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
    gfx_mark_dirty(gfx);
}

void solar_os_gfx_rect(solar_os_gfx_t *gfx, int x, int y, int width, int height)
{
    if (!gfx_ready(gfx) || !gfx_valid_rect(width, height)) {
        return;
    }

    if (gfx_uses_index8(gfx)) {
        gfx_draw_hline_shade_clipped(gfx, x, y, width);
        if (height > 1) {
            gfx_draw_hline_shade_clipped(gfx, x, y + height - 1, width);
        }
        for (int row = y + 1; row < y + height - 1; row++) {
            gfx_draw_hline_shade_clipped(gfx, x, row, 1);
            if (width > 1) {
                gfx_draw_hline_shade_clipped(gfx, x + width - 1, row, 1);
            }
        }
    } else {
        gfx_apply_draw_state(gfx);
        const solar_os_display_rect_t canvas = solar_os_display_canvas_rect(gfx->u8g2);
        u8g2_DrawFrame(gfx->u8g2,
                       (u8g2_uint_t)(x + canvas.x),
                       (u8g2_uint_t)(y + canvas.y),
                       (u8g2_uint_t)width,
                       (u8g2_uint_t)height);
    }
    gfx_mark_dirty(gfx);
}

void solar_os_gfx_fill_rect(solar_os_gfx_t *gfx, int x, int y, int width, int height)
{
    if (!gfx_ready(gfx) || !gfx_valid_rect(width, height)) {
        return;
    }

    for (int row = y; row < y + height; row++) {
        gfx_draw_hline_shade_clipped(gfx, x, row, width);
    }
    gfx_mark_dirty(gfx);
}

void solar_os_gfx_fill_polygon(solar_os_gfx_t *gfx,
                               const solar_os_gfx_point_t *points,
                               size_t point_count)
{
    if (!gfx_ready(gfx) || points == NULL || point_count < 3 || point_count > 16) {
        return;
    }

    int min_y = points[0].y;
    int max_y = points[0].y;
    for (size_t i = 1; i < point_count; i++) {
        if (points[i].y < min_y) {
            min_y = points[i].y;
        }
        if (points[i].y > max_y) {
            max_y = points[i].y;
        }
    }

    gfx_apply_draw_state(gfx);
    for (int y = min_y; y <= max_y; y++) {
        int intersections[16];
        size_t intersection_count = 0;
        for (size_t i = 0; i < point_count; i++) {
            const solar_os_gfx_point_t p0 = points[i];
            const solar_os_gfx_point_t p1 = points[(i + 1) % point_count];
            if (p0.y == p1.y) {
                continue;
            }
            if ((y < p0.y && y < p1.y) || (y >= p0.y && y >= p1.y)) {
                continue;
            }

            /* Even signed 16-bit vertices can overflow a 32-bit cross product
             * when a large polygon is clipped to a small display. */
            const int64_t delta_x = (int64_t)p1.x - p0.x;
            const int64_t delta_y = (int64_t)p1.y - p0.y;
            const int x = (int)((int64_t)p0.x + (((int64_t)y - p0.y) * delta_x) / delta_y);
            intersections[intersection_count++] = x;
        }

        if (intersection_count < 2) {
            continue;
        }
        gfx_sort_ints(intersections, intersection_count);
        for (size_t i = 0; i + 1 < intersection_count; i += 2) {
            gfx_draw_hline_shade_clipped(gfx,
                                         intersections[i],
                                         y,
                                         intersections[i + 1] - intersections[i] + 1);
        }
    }
    gfx_mark_dirty(gfx);
}

void solar_os_gfx_circle(solar_os_gfx_t *gfx, int x, int y, int radius)
{
    if (!gfx_ready(gfx) || radius <= 0) {
        return;
    }

    int dx = radius;
    int dy = 0;
    int err = 0;

    while (dx >= dy) {
        gfx_draw_hline_shade_clipped(gfx, x + dx, y + dy, 1);
        gfx_draw_hline_shade_clipped(gfx, x + dy, y + dx, 1);
        gfx_draw_hline_shade_clipped(gfx, x - dy, y + dx, 1);
        gfx_draw_hline_shade_clipped(gfx, x - dx, y + dy, 1);
        gfx_draw_hline_shade_clipped(gfx, x - dx, y - dy, 1);
        gfx_draw_hline_shade_clipped(gfx, x - dy, y - dx, 1);
        gfx_draw_hline_shade_clipped(gfx, x + dy, y - dx, 1);
        gfx_draw_hline_shade_clipped(gfx, x + dx, y - dy, 1);

        dy++;
        if (err <= 0) {
            err += (2 * dy) + 1;
        }
        if (err > 0) {
            dx--;
            err -= (2 * dx) + 1;
        }
    }
    gfx_mark_dirty(gfx);
}

void solar_os_gfx_fill_circle(solar_os_gfx_t *gfx, int x, int y, int radius)
{
    if (!gfx_ready(gfx) || radius <= 0) {
        return;
    }

    gfx_apply_draw_state(gfx);
    const int radius_sq = radius * radius;
    for (int dy = -radius; dy <= radius; dy++) {
        int dx = 0;
        while (((dx + 1) * (dx + 1)) + (dy * dy) <= radius_sq) {
            dx++;
        }
        gfx_draw_hline_shade_clipped(gfx, x - dx, y + dy, (dx * 2) + 1);
    }
    gfx_mark_dirty(gfx);
}

static bool gfx_u8g2_mask_pixel(const solar_os_gfx_t *gfx, int x, int y)
{
    if (!gfx_ready(gfx) || x < 0 || y < 0 ||
        x >= (int)u8g2_GetDisplayWidth(gfx->u8g2) ||
        y >= (int)u8g2_GetDisplayHeight(gfx->u8g2)) {
        return false;
    }
    int native_x = 0;
    int native_y = 0;
    gfx_logical_to_native(&gfx->index8->surface, x, y, &native_x, &native_y);
    const uint16_t row_bytes = (uint16_t)(u8g2_GetBufferTileWidth(gfx->u8g2) * 8U);
    const size_t offset = (size_t)(native_y / 8) * row_bytes + (size_t)native_x;
    return (u8g2_GetBufferPtr(gfx->u8g2)[offset] &
            (uint8_t)(1U << (native_y & 7))) != 0;
}

static void gfx_render_text(solar_os_gfx_t *gfx, int x, int baseline_y,
                             const char *text, size_t length, bool bounded)
{
    if (!gfx_ready(gfx) || text == NULL) {
        return;
    }

    gfx_apply_draw_state(gfx);
    const solar_os_display_rect_t canvas = solar_os_display_canvas_rect(gfx->u8g2);
    const int64_t origin_x = (int64_t)x + canvas.x;
    const int64_t origin_y = (int64_t)baseline_y + canvas.y;
    if (gfx_uses_index8(gfx)) {
        const bool measure_glyphs = bounded || gfx_text_needs_pack(gfx, text);
        gfx_text_span_metrics_t run = {0};
        if (measure_glyphs) {
            if (!bounded) length = strlen(text);
            run = gfx_text_span_walk(gfx, text, length, SIZE_MAX, false, 0, 0, 0);
        } else {
            run.right = u8g2_GetUTF8Width(gfx->u8g2, text);
            gfx_include_font_height(&run, gfx->u8g2);
        }
        int64_t x0 = origin_x + run.left - 2;
        int64_t y0 = origin_y - run.ascent - 1;
        int64_t x1 = origin_x + run.right + 2;
        int64_t y1 = origin_y - run.descent + 1;
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > (int)gfx->index8->surface.width) x1 = gfx->index8->surface.width;
        if (y1 > (int)gfx->index8->surface.height) y1 = gfx->index8->surface.height;
        if (x1 > x0 && y1 > y0) {
            u8g2_SetDrawColor(gfx->u8g2, 0);
            u8g2_DrawBox(gfx->u8g2, (u8g2_uint_t)x0, (u8g2_uint_t)y0,
                         (u8g2_uint_t)(x1 - x0), (u8g2_uint_t)(y1 - y0));
            u8g2_SetDrawColor(gfx->u8g2, 1);
            if (measure_glyphs) {
                gfx_text_span_walk(gfx, text, length, SIZE_MAX, true, origin_x, origin_y, 0);
            } else {
                u8g2_DrawUTF8(gfx->u8g2, (u8g2_uint_t)origin_x, (u8g2_uint_t)origin_y, text);
            }
            for (int row = y0; row < y1; row++) {
                for (int column = x0; column < x1; column++) {
                    if (gfx_u8g2_mask_pixel(gfx, column, row)) {
                        gfx->index8->pixels[
                            (size_t)row * gfx->index8->surface.stride + column] =
                            gfx->index8->draw_index;
                    }
                }
            }
            gfx_mark_index8_dirty_rect(gfx, x0, y0, x1 - x0, y1 - y0);
        }
    } else {
        if (bounded) gfx_text_span_walk(gfx, text, length, SIZE_MAX, true, origin_x, origin_y, 0);
        else gfx_draw_utf8(gfx, (int)origin_x, (int)origin_y, text);
    }
    gfx_mark_dirty(gfx);
}

void solar_os_gfx_text(solar_os_gfx_t *gfx, int x, int baseline_y, const char *text)
{ gfx_render_text(gfx, x, baseline_y, text, 0, false); }

void solar_os_gfx_text_span(solar_os_gfx_t *gfx, int x, int baseline_y,
                            const char *text, size_t length)
{ gfx_render_text(gfx, x, baseline_y, text, length, true); }

esp_err_t solar_os_gfx_text_metrics(solar_os_gfx_t *gfx, const char *text, size_t length,
                                    solar_os_native_gfx_text_metrics_v1_t *metrics)
{
    if (!metrics) return ESP_ERR_INVALID_ARG;
    *metrics = (solar_os_native_gfx_text_metrics_v1_t){0};
    if (!gfx_ready(gfx) || !text) return ESP_ERR_INVALID_ARG;
    gfx_apply_draw_state(gfx);
    gfx_text_span_metrics_t run = gfx_text_span_walk(gfx, text, length, SIZE_MAX, false, 0, 0, 0);
    if (run.advance > run.right) run.right = run.advance;
    if (run.advance < 0 || run.left < INT32_MIN || run.right > INT32_MAX) return ESP_ERR_INVALID_SIZE;
    *metrics = (solar_os_native_gfx_text_metrics_v1_t){
        .advance = (int32_t)run.advance, .left = (int32_t)run.left, .right = (int32_t)run.right,
        .ascent = run.ascent, .descent = run.descent,
    };
    return ESP_OK;
}

static int64_t gfx_scale_text_coordinate(int64_t value, uint32_t scale)
{
    int64_t scaled = value * scale;
    return scaled >= 0 ? scaled / SOLAR_OS_GFX_TEXT_SCALE_ONE :
        -((-scaled + SOLAR_OS_GFX_TEXT_SCALE_ONE - 1) / SOLAR_OS_GFX_TEXT_SCALE_ONE);
}

typedef struct {
    solar_os_gfx_t *target;
    int origin_x, origin_y;
    int destination_x, destination_y;
    uint32_t scale;
} gfx_scaled_text_t;

/* U8g2 supplies the glyph's monochrome runs on an unrotated virtual surface.
 * Scale their endpoints and draw into the actual canvas with the usual color,
 * clipping and orientation rules. No display-sized scratch buffer is used. */
static void gfx_scaled_text_line(u8g2_t *decoder, u8g2_uint_t x, u8g2_uint_t y,
                                  u8g2_uint_t length, uint8_t direction)
{
    if (decoder->draw_color != 1 || !length) return;
    gfx_scaled_text_t *state = u8g2_GetUserPtr(decoder);
    int64_t sx = (int)x - state->origin_x;
    int64_t sy = (int)y - state->origin_y;
    int dx0 = state->destination_x + (int)gfx_scale_text_coordinate(sx, state->scale);
    int dy0 = state->destination_y + (int)gfx_scale_text_coordinate(sy, state->scale);
    int dx1 = state->destination_x + (int)gfx_scale_text_coordinate(sx + (direction ? 1 : length), state->scale);
    int dy1 = state->destination_y + (int)gfx_scale_text_coordinate(sy + (direction ? length : 1), state->scale);
    for (int row = dy0; row < dy1; ++row) {
        gfx_draw_hline_shade_clipped(state->target, dx0, row, dx1 - dx0);
    }
}

esp_err_t solar_os_gfx_text_scaled(solar_os_gfx_t *gfx, int x, int baseline_y,
                                   const char *text, size_t length, uint32_t scale_q16)
{
    if (!gfx_ready(gfx) || !text || scale_q16 < SOLAR_OS_GFX_TEXT_SCALE_ONE ||
        x < INT16_MIN || x > INT16_MAX || baseline_y < INT16_MIN || baseline_y > INT16_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    if (scale_q16 == SOLAR_OS_GFX_TEXT_SCALE_ONE) {
        solar_os_gfx_text_span(gfx, x, baseline_y, text, length);
        return ESP_OK;
    }
    solar_os_native_gfx_text_metrics_v1_t run;
    esp_err_t result = solar_os_gfx_text_metrics(gfx, text, length, &run);
    if (result != ESP_OK) return result;
    int64_t source_width = (int64_t)run.right - run.left + 2;
    int64_t source_height = (int64_t)run.ascent - run.descent + 2;
    if (source_width > INT16_MAX || source_height > INT16_MAX ||
        gfx_scale_text_coordinate(source_width, scale_q16) > INT16_MAX ||
        gfx_scale_text_coordinate(source_height, scale_q16) > INT16_MAX) return ESP_ERR_INVALID_SIZE;

    gfx_scaled_text_t state = {
        .target = gfx, .origin_x = 1 - run.left, .origin_y = 1 + run.ascent,
        .destination_x = x, .destination_y = baseline_y, .scale = scale_q16,
    };
    u8g2_t decoder = *gfx->u8g2;
    decoder.cb = U8G2_R0;
    decoder.ll_hvline = gfx_scaled_text_line;
    decoder.pixel_curr_row = 0;
    decoder.width = decoder.user_x1 = (u8g2_uint_t)source_width;
    decoder.height = decoder.user_y1 = (u8g2_uint_t)source_height;
    decoder.user_x0 = decoder.user_y0 = 0;
#ifdef U8G2_WITH_CLIP_WINDOW_SUPPORT
    decoder.clip_x0 = decoder.clip_y0 = 0;
    decoder.clip_x1 = decoder.user_x1;
    decoder.clip_y1 = decoder.user_y1;
    decoder.is_page_clip_window_intersection = 1;
#endif
    u8g2_SetUserPtr(&decoder, &state);
    u8g2_SetDrawColor(&decoder, 1);
    u8g2_SetFontMode(&decoder, 1);
    u8g2_SetFontDirection(&decoder, 0);
    solar_os_gfx_t source = {.u8g2 = &decoder, .font = gfx->font};
    gfx_text_span_walk(&source, text, length, SIZE_MAX, true, state.origin_x, state.origin_y, 0);
    gfx_mark_dirty(gfx);
    return ESP_OK;
}

static void gfx_draw_icon(solar_os_gfx_t *gfx, int x, int y, int pixels,
                          const uint8_t *font, uint16_t encoding)
{
    const solar_os_display_rect_t canvas = solar_os_display_canvas_rect(gfx->u8g2);
    x += canvas.x;
    y += canvas.y;

    gfx_apply_draw_state(gfx);
    u8g2_SetFont(gfx->u8g2, font);
    u8g2_SetFontPosTop(gfx->u8g2);

    if (gfx_uses_index8(gfx)) {
        int x0 = x;
        int y0 = y;
        int x1 = x + pixels;
        int y1 = y + pixels;
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > (int)gfx->index8->surface.width) x1 = gfx->index8->surface.width;
        if (y1 > (int)gfx->index8->surface.height) y1 = gfx->index8->surface.height;
        if (x1 <= x0 || y1 <= y0) {
            return;
        }

        u8g2_SetDrawColor(gfx->u8g2, 0);
        u8g2_DrawBox(gfx->u8g2, (u8g2_uint_t)x0, (u8g2_uint_t)y0,
                     (u8g2_uint_t)(x1 - x0), (u8g2_uint_t)(y1 - y0));
        u8g2_SetDrawColor(gfx->u8g2, 1);
        u8g2_DrawGlyph(gfx->u8g2, (u8g2_uint_t)x, (u8g2_uint_t)y, encoding);
        for (int row = y0; row < y1; row++) {
            for (int column = x0; column < x1; column++) {
                if (gfx_u8g2_mask_pixel(gfx, column, row)) {
                    gfx->index8->pixels[
                        (size_t)row * gfx->index8->surface.stride + column] =
                        gfx->index8->draw_index;
                }
            }
        }
        gfx_mark_index8_dirty_rect(gfx, x0, y0, x1 - x0, y1 - y0);
    } else {
        u8g2_DrawGlyph(gfx->u8g2, (u8g2_uint_t)x, (u8g2_uint_t)y, encoding);
    }
    gfx_mark_dirty(gfx);
}

/* Small icons take their original path without a scratch allocation. */
static __attribute__((noinline)) void gfx_draw_large_icon(solar_os_gfx_t *gfx, int x, int y,
                                                          unsigned icon, unsigned size)
{
    uint8_t scratch[GFX_ICON_SCRATCH_BYTES];
    const uint8_t *font = gfx_unpack_icon(&large_icon_fonts[size / 16 - 2], icon, scratch);
    if (!font) return;
    gfx_draw_icon(gfx, x, y, size, font, GFX_ICON_LOCAL_GLYPH);
    u8g2_SetFont(gfx->u8g2, gfx_font_data(gfx->font));
    u8g2_SetFontPosBaseline(gfx->u8g2);
}

void solar_os_gfx_icon(solar_os_gfx_t *gfx, int x, int y, solar_os_gfx_icon_t icon,
                       solar_os_gfx_icon_size_t size)
{
    if (!gfx_ready(gfx) || (unsigned)icon >= SOLAR_OS_GFX_ICON_COUNT) return;
    switch (size) {
    case SOLAR_OS_GFX_ICON_SIZE_8:
    case SOLAR_OS_GFX_ICON_SIZE_16:
        gfx_draw_icon(gfx, x, y, size, size == SOLAR_OS_GFX_ICON_SIZE_8 ?
            u8g2_font_open_iconic_all_1x_t : u8g2_font_open_iconic_all_2x_t,
            GFX_OPEN_ICONIC_FIRST_ENCODING + (unsigned)icon);
        break;
    case SOLAR_OS_GFX_ICON_SIZE_32:
    case SOLAR_OS_GFX_ICON_SIZE_48:
    case SOLAR_OS_GFX_ICON_SIZE_64:
        gfx_draw_large_icon(gfx, x, y, (unsigned)icon, (unsigned)size);
        break;
    }
}

void solar_os_gfx_bitmap(solar_os_gfx_t *gfx,
                         int x,
                         int y,
                         int width,
                         int height,
                         const uint8_t *bitmap)
{
    if (!gfx_ready(gfx) || !gfx_valid_rect(width, height) || bitmap == NULL) {
        return;
    }

    const size_t stride = ((size_t)width + 7U) / 8U;
    const uint8_t threshold = gfx_dither_threshold(gfx->color);
    if (gfx_uses_index8(gfx)) {
        for (int row = 0; row < height; row++) {
            for (int column = 0; column < width; column++) {
                if ((bitmap[(size_t)row * stride + ((unsigned)column >> 3U)] &
                     (uint8_t)(1U << ((unsigned)column & 7U))) != 0) {
                    gfx_draw_hline_raw_clipped(gfx, x + column, y + row, 1);
                }
            }
        }
    } else if (threshold > 0U && threshold < 16U) {
        for (int row = 0; row < height; row++) {
            int run_start = -1;
            for (int column = 0; column <= width; column++) {
                const bool set = column < width &&
                    (bitmap[(size_t)row * stride + ((unsigned)column >> 3U)] &
                     (uint8_t)(1U << ((unsigned)column & 7U))) != 0;
                if (set && run_start < 0) {
                    run_start = column;
                } else if (!set && run_start >= 0) {
                    gfx_draw_hline_shade_clipped(gfx,
                                                 x + run_start,
                                                 y + row,
                                                 column - run_start);
                    run_start = -1;
                }
            }
        }
    } else {
        gfx_apply_draw_state(gfx);
        const solar_os_display_rect_t canvas = solar_os_display_canvas_rect(gfx->u8g2);
        u8g2_DrawXBM(gfx->u8g2,
                     (u8g2_uint_t)(x + canvas.x),
                     (u8g2_uint_t)(y + canvas.y),
                     (u8g2_uint_t)width,
                     (u8g2_uint_t)height,
                     bitmap);
    }
    gfx_mark_dirty(gfx);
}

void solar_os_gfx_bitmap_2bpp(solar_os_gfx_t *gfx,
                              int x,
                              int y,
                              int width,
                              int height,
                              const uint8_t *bitmap,
                              size_t bitmap_size,
                              const solar_os_gfx_color_t palette[4])
{
    solar_os_gfx_bitmap_2bpp_scaled(gfx, x, y, width, height, bitmap,
        bitmap_size, width, height, palette);
}

void solar_os_gfx_bitmap_2bpp_scaled(solar_os_gfx_t *gfx,
    int x, int y, int width, int height,
    const uint8_t *bitmap, size_t bitmap_size,
    int source_width, int source_height,
    const solar_os_gfx_color_t palette[4])
{
    const size_t pixels = source_width > 0 && source_height > 0 ?
        (size_t)source_width * (size_t)source_height : 0U;
    const size_t required = (pixels + 3U) / 4U;
    if (!gfx_ready(gfx) || bitmap == NULL || palette == NULL ||
        pixels == 0 || width <= 0 || height <= 0 || bitmap_size < required) {
        return;
    }

    uint8_t indices[4] = {0};
    const solar_os_display_rect_t canvas = solar_os_display_canvas_rect(gfx->u8g2);
    x += canvas.x;
    y += canvas.y;
    if (gfx_uses_index8(gfx)) {
        for (size_t index = 0; index < 4; index++) {
            indices[index] = gfx_index8_for_color(palette[index]);
        }
    }
    for (int row = 0; row < height; row++) {
        const int target_y = y + row;
        if (target_y < 0 || target_y >= (int)u8g2_GetDisplayHeight(gfx->u8g2)) {
            continue;
        }
        for (int column = 0; column < width; column++) {
            const int target_x = x + column;
            if (target_x < 0 || target_x >= (int)u8g2_GetDisplayWidth(gfx->u8g2)) {
                continue;
            }
            const size_t pixel = ((size_t)row * source_height / height) * source_width +
                (size_t)column * source_width / width;
            const uint8_t value = (uint8_t)((bitmap[pixel >> 2U] >>
                ((pixel & 3U) * 2U)) & 3U);
            if (gfx_uses_index8(gfx)) {
                gfx->index8->pixels[
                    (size_t)target_y * gfx->index8->surface.stride + target_x] =
                    indices[value];
            } else {
                u8g2_SetDrawColor(gfx->u8g2,
                                  gfx_pattern_draw_color(gfx, palette[value],
                                                         target_x, target_y));
                u8g2_DrawPixel(gfx->u8g2, (u8g2_uint_t)target_x,
                               (u8g2_uint_t)target_y);
            }
        }
    }
    if (gfx_uses_index8(gfx)) {
        gfx_mark_index8_dirty_rect(gfx, x, y, width, height);
    }
    gfx_mark_dirty(gfx);
}

static size_t gfx_raster_bytes_per_pixel(solar_os_gfx_raster_format_t format)
{
    switch (format) {
    case SOLAR_OS_GFX_RASTER_GRAY8:
        return 1U;
    case SOLAR_OS_GFX_RASTER_RGB888:
        return 3U;
    default:
        return 0U;
    }
}

static bool gfx_raster_is_valid(const solar_os_gfx_raster_t *raster)
{
    if (raster == NULL || raster->pixels == NULL || raster->width == 0U ||
        raster->height == 0U) {
        return false;
    }

    const size_t bytes_per_pixel = gfx_raster_bytes_per_pixel(raster->format);
    if (bytes_per_pixel == 0U || raster->width > SIZE_MAX / bytes_per_pixel) {
        return false;
    }
    const size_t row_bytes = (size_t)raster->width * bytes_per_pixel;
    if (raster->stride < row_bytes ||
        raster->height - 1U > (SIZE_MAX - row_bytes) / raster->stride) {
        return false;
    }
    const size_t required =
        (size_t)(raster->height - 1U) * raster->stride + row_bytes;
    return raster->pixels_size >= required;
}

static uint32_t gfx_raster_rgb888(const solar_os_gfx_raster_t *raster,
                                  uint32_t x,
                                  uint32_t y)
{
    const uint8_t *pixel = raster->pixels + (size_t)y * raster->stride;
    if (raster->format == SOLAR_OS_GFX_RASTER_GRAY8) {
        const uint8_t gray = pixel[x];
        return ((uint32_t)gray << 16U) | ((uint32_t)gray << 8U) | gray;
    }

    pixel += (size_t)x * 3U;
    return ((uint32_t)pixel[0] << 16U) |
           ((uint32_t)pixel[1] << 8U) |
           pixel[2];
}

static uint8_t gfx_raster_luminance(const solar_os_gfx_raster_t *raster,
                                    uint32_t x,
                                    uint32_t y)
{
    const uint8_t *pixel = raster->pixels + (size_t)y * raster->stride;
    if (raster->format == SOLAR_OS_GFX_RASTER_GRAY8) {
        return pixel[x];
    }

    pixel += (size_t)x * 3U;
    return (uint8_t)(((uint32_t)pixel[0] * 77U +
                      (uint32_t)pixel[1] * 150U +
                      (uint32_t)pixel[2] * 29U) >> 8U);
}

typedef struct {
    solar_os_display_surface_t surface;
    uint8_t *pixels;
    size_t row_bytes;
} gfx_mono_raster_target_t;

static bool gfx_mono_raster_target(solar_os_gfx_t *gfx,
                                   gfx_mono_raster_target_t *target)
{
    if (!gfx_ready(gfx) || target == NULL) {
        return false;
    }
    const u8x8_display_info_t *info = u8g2_GetU8x8(gfx->u8g2)->display_info;
    uint8_t *buffer = u8g2_GetBufferPtr(gfx->u8g2);
    if (info == NULL || buffer == NULL) {
        return false;
    }

    *target = (gfx_mono_raster_target_t){
        .surface = {
            .native_width = info->pixel_width,
            .native_height = info->pixel_height,
            .rotation = gfx_rotation(gfx->u8g2),
        },
        .pixels = buffer,
        .row_bytes = (size_t)u8g2_GetBufferTileWidth(gfx->u8g2) * 8U,
    };
    return target->row_bytes > 0U;
}

static void gfx_set_mono_pixel_raw(const gfx_mono_raster_target_t *target,
                                   int x,
                                   int y,
                                   uint8_t draw_color)
{
    int native_x = 0;
    int native_y = 0;
    gfx_logical_to_native(&target->surface, x, y, &native_x, &native_y);
    const size_t offset =
        (size_t)(native_y >> 3) * target->row_bytes + (size_t)native_x;
    const uint8_t mask = (uint8_t)(1U << (native_y & 7));
    if (draw_color != 0U) {
        target->pixels[offset] |= mask;
    } else {
        target->pixels[offset] &= (uint8_t)~mask;
    }
}

esp_err_t solar_os_gfx_blit_raster(solar_os_gfx_t *gfx,
                                   const solar_os_gfx_raster_t *raster,
                                   int x,
                                   int y,
                                   int width,
                                   int height,
                                   const solar_os_gfx_clip_t *clip)
{
    if (!gfx_ready(gfx) || !gfx_raster_is_valid(raster) ||
        width <= 0 || height <= 0) {
        return ESP_ERR_INVALID_ARG;
    }

    const solar_os_display_rect_t canvas = solar_os_display_canvas_rect(gfx->u8g2);
    x += canvas.x;
    y += canvas.y;
    int64_t x0 = x;
    int64_t y0 = y;
    int64_t x1 = (int64_t)x + width;
    int64_t y1 = (int64_t)y + height;
    if (clip != NULL) {
        if (clip->width <= 0 || clip->height <= 0) {
            return ESP_ERR_INVALID_ARG;
        }
        const int64_t clip_x = (int64_t)clip->x + canvas.x;
        const int64_t clip_y = (int64_t)clip->y + canvas.y;
        const int64_t clip_x1 = clip_x + clip->width;
        const int64_t clip_y1 = clip_y + clip->height;
        if (x0 < clip_x) x0 = clip_x;
        if (y0 < clip_y) y0 = clip_y;
        if (x1 > clip_x1) x1 = clip_x1;
        if (y1 > clip_y1) y1 = clip_y1;
    }

    const int display_width = (int)u8g2_GetDisplayWidth(gfx->u8g2);
    const int display_height = (int)u8g2_GetDisplayHeight(gfx->u8g2);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > display_width) x1 = display_width;
    if (y1 > display_height) y1 = display_height;
    if (x0 >= x1 || y0 >= y1) {
        return ESP_OK;
    }

    const bool index8 = gfx_uses_index8(gfx);
    gfx_mono_raster_target_t mono_target = {0};
    if (!index8 && !gfx_mono_raster_target(gfx, &mono_target)) {
        return ESP_ERR_INVALID_STATE;
    }
    const bool unscaled =
        (uint32_t)width == raster->width && (uint32_t)height == raster->height;
    if (!index8 && unscaled) {
        solar_os_gfx_mono_blit_unscaled(mono_target.pixels, mono_target.row_bytes,
            &mono_target.surface, raster->pixels, raster->stride,
            raster->format == SOLAR_OS_GFX_RASTER_GRAY8 ? 1U : 3U,
            x, y, (int)x0, (int)y0, (int)x1, (int)y1,
            gfx_apply_polarity(gfx, 0) != 0U);
        gfx_mark_dirty(gfx);
        return ESP_OK;
    }
    for (int draw_y = (int)y0; draw_y < (int)y1; draw_y++) {
        const uint32_t source_y = unscaled ? (uint32_t)(draw_y - y) :
            (uint32_t)(((uint64_t)((int64_t)draw_y - y) * raster->height) /
                       (uint32_t)height);
        for (int draw_x = (int)x0; draw_x < (int)x1; draw_x++) {
            const uint32_t source_x = unscaled ? (uint32_t)(draw_x - x) :
                (uint32_t)(((uint64_t)((int64_t)draw_x - x) * raster->width) /
                           (uint32_t)width);
            if (index8) {
                gfx->index8->pixels[
                    (size_t)draw_y * gfx->index8->surface.stride + draw_x] =
                    gfx_index8_for_rgb888(
                        gfx_raster_rgb888(raster, source_x, source_y));
                continue;
            }

            const uint8_t luminance =
                gfx_raster_luminance(raster, source_x, source_y);
            const uint8_t level = (uint8_t)(
                ((uint16_t)luminance * SOLAR_OS_GFX_GRAY_MAX + 127U) / 255U);
            const uint8_t draw_color = gfx_pattern_draw_color(
                gfx, solar_os_gfx_gray(level), draw_x, draw_y);
            gfx_set_mono_pixel_raw(&mono_target, draw_x, draw_y, draw_color);
        }
    }

    if (index8) {
        gfx_mark_index8_dirty_rect(gfx,
                                   (int)x0,
                                   (int)y0,
                                   (int)(x1 - x0),
                                   (int)(y1 - y0));
    }
    gfx_mark_dirty(gfx);
    return ESP_OK;
}

esp_err_t solar_os_gfx_present_mono_xbm(solar_os_gfx_t *gfx,
                                        const uint8_t *bitmap,
                                        size_t bitmap_size,
                                        int x,
                                        int y,
                                        int width,
                                        int height,
                                        size_t stride)
{
    if (!gfx_ready(gfx)) return ESP_ERR_INVALID_ARG;
    const solar_os_display_rect_t canvas = solar_os_display_canvas_rect(gfx->u8g2);
    x += canvas.x;
    y += canvas.y;
    if (
        bitmap == NULL ||
        x < 0 ||
        y < 0 ||
        width <= 0 ||
        height <= 0 ||
        stride > UINT16_MAX ||
        x > UINT16_MAX ||
        y > UINT16_MAX ||
        width > UINT16_MAX ||
        height > UINT16_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    const esp_err_t ret = solar_os_display_present_mono_xbm(
        gfx->u8g2,
        bitmap,
        bitmap_size,
        (uint16_t)x,
        (uint16_t)y,
        (uint16_t)width,
        (uint16_t)height,
        (uint16_t)stride,
        gfx_apply_polarity(gfx, 0) != gfx->black_is_one);
    if (ret == ESP_OK) {
        gfx->dirty = false;
    }
    return ret;
}

bool solar_os_gfx_supports_frame_format(const solar_os_gfx_t *gfx,
                                      solar_os_display_format_t format)
{
    char name[SOLAR_OS_DISPLAY_TARGET_NAME_MAX];
    solar_os_display_target_t target;
    return gfx_ready(gfx) && (unsigned)format <= SOLAR_OS_DISPLAY_FORMAT_RGB565 &&
        solar_os_display_target_name_for_u8g2(gfx->u8g2, name, sizeof(name)) &&
        solar_os_display_find_target(name, &target) && target.present_frame &&
        (target.frame_formats & SOLAR_OS_DISPLAY_FORMAT_BIT(format)) != 0U;
}

esp_err_t solar_os_gfx_present_frame(
    solar_os_gfx_t *gfx,
    const solar_os_display_raster_t *frame)
{
    if (!frame) return ESP_ERR_INVALID_STATE;
    return solar_os_gfx_present_frame_at(gfx, frame, frame->x, frame->y);
}

esp_err_t solar_os_gfx_present_frame_at(
    solar_os_gfx_t *gfx,
    const solar_os_display_raster_t *frame,
    int x, int y)
{
    if (!gfx_ready(gfx) || !frame) {
        return ESP_ERR_INVALID_STATE;
    }
    const solar_os_display_rect_t canvas = solar_os_display_canvas_rect(gfx->u8g2);
    solar_os_display_raster_t physical = *frame;
    const int64_t panel_x = (int64_t)x + canvas.x, panel_y = (int64_t)y + canvas.y;
    if (panel_x < 0 || panel_y < 0 || panel_x > UINT16_MAX || panel_y > UINT16_MAX)
        return ESP_ERR_INVALID_ARG;
    physical.x = panel_x;
    physical.y = panel_y;
    const esp_err_t ret = solar_os_display_present_frame(gfx->u8g2, &physical);
    if (ret == ESP_OK) {
        gfx->dirty = false;
    }
    return ret;
}

bool solar_os_gfx_needs_present(const solar_os_gfx_t *gfx)
{
    return gfx != NULL && gfx->dirty;
}

void solar_os_gfx_present_regions(solar_os_gfx_t *gfx,
    const solar_os_display_rect_t *areas, size_t count)
{
    if (!gfx_ready(gfx)) {
        return;
    }

    if (gfx_uses_index8(gfx)) {
        gfx_sync_index8_theme(gfx);
        if (solar_os_display_present_surface(
                gfx->u8g2, &gfx->index8->surface) == ESP_OK) {
            memset(gfx->index8->dirty, 0, gfx->index8->surface.dirty_size);
            gfx->dirty = false;
        }
        return;
    }
    solar_os_display_present_regions(
        gfx->u8g2, SOLAR_OS_DISPLAY_PRESENT_GRAPHICS, areas, count);
    gfx->dirty = false;
}

void solar_os_gfx_present(solar_os_gfx_t *gfx)
{
    solar_os_gfx_present_regions(gfx, NULL, 0);
}
