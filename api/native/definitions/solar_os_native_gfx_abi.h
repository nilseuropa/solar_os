#pragma once
#include "solar_os_native_service_abi.h"
#include "solar_os_gfx_types_v1.h"

#define SOLAR_OS_NATIVE_GFX_SERVICE "gfx"
#define SOLAR_OS_NATIVE_GFX_ABI 1U

/* Unscaled pixel metrics relative to the text origin and baseline. The
 * horizontal interval includes the advance and any overhanging glyphs. */
typedef struct {
    int32_t advance, left, right, ascent, descent;
} solar_os_native_gfx_text_metrics_v1_t;

#define SOLAR_OS_GFX_TEXT_SCALE_ONE 65536U

/* Borrow a rendering reference from application.gfx or display.lease.
 * Serialize drawing and do not use a reference on another task, beyond its
 * scope, or while a streaming presenter owns that surface. Drawing coordinates,
 * target extents and radii must fit signed 16-bit values. Drawing retains no
 * input buffers. Bulk operations use the core kernels without extra pixel
 * copies. Icon IDs are target-owned: resolve names on the running firmware;
 * do not persist IDs or bake their numeric values into portable packages. */
typedef struct {
    uint32_t abi_version, struct_size;
    size_t (*width)(const solar_os_gfx_t *gfx);
    size_t (*height)(const solar_os_gfx_t *gfx);
    bool (*dimensions)(const solar_os_gfx_t *gfx, uint16_t *width, uint16_t *height);
    int (*canvas_bounds)(const solar_os_gfx_t *gfx, solar_os_display_rect_t *bounds);
    int (*panel_bounds)(const solar_os_gfx_t *gfx, solar_os_display_rect_t *bounds);
    solar_os_display_format_t (*format)(const solar_os_gfx_t *gfx);
    bool (*palette_inverted)(const solar_os_gfx_t *gfx);
    bool (*display_target_name)(const solar_os_gfx_t *gfx, char *name, size_t capacity);
    solar_os_gfx_color_t (*gray)(uint8_t level);
    solar_os_gfx_color_t (*rgb)(uint8_t red, uint8_t green, uint8_t blue);
    bool (*color_is_valid)(solar_os_gfx_color_t color);
    void (*set_color)(solar_os_gfx_t *gfx, solar_os_gfx_color_t color);
    solar_os_gfx_color_t (*color)(const solar_os_gfx_t *gfx);
    void (*set_font)(solar_os_gfx_t *gfx, solar_os_gfx_font_t font);
    solar_os_gfx_font_t (*font)(const solar_os_gfx_t *gfx);
    size_t (*text_width)(solar_os_gfx_t *gfx, const char *text);
    void (*set_line_style)(solar_os_gfx_t *gfx, solar_os_gfx_line_style_t style);
    solar_os_gfx_line_style_t (*line_style)(const solar_os_gfx_t *gfx);
    void (*clear)(solar_os_gfx_t *gfx, solar_os_gfx_color_t color);
    void (*pixel)(solar_os_gfx_t *gfx, int x, int y);
    void (*line)(solar_os_gfx_t *gfx, int x0, int y0, int x1, int y1);
    void (*rect)(solar_os_gfx_t *gfx, int x, int y, int width, int height);
    void (*fill_rect)(solar_os_gfx_t *gfx, int x, int y, int width, int height);
    void (*fill_polygon)(solar_os_gfx_t *gfx, const solar_os_gfx_point_t *points, size_t count);
    void (*circle)(solar_os_gfx_t *gfx, int x, int y, int radius);
    void (*fill_circle)(solar_os_gfx_t *gfx, int x, int y, int radius);
    void (*text)(solar_os_gfx_t *gfx, int x, int baseline_y, const char *text);
    int (*icon_from_name)(const char *name, uint32_t *icon);
    int (*icon)(solar_os_gfx_t *gfx, int x, int y, uint32_t icon, uint32_t size);
    void (*bitmap)(solar_os_gfx_t *gfx, int x, int y, int width, int height, const uint8_t *bitmap);
    void (*bitmap_2bpp)(solar_os_gfx_t *gfx, int x, int y, int width, int height,
                        const uint8_t *bitmap, size_t size, const solar_os_gfx_color_t palette[4]);
    void (*bitmap_2bpp_scaled)(solar_os_gfx_t *gfx, int x, int y, int width, int height,
        const uint8_t *bitmap, size_t size, int source_width, int source_height,
        const solar_os_gfx_color_t palette[4]);
    int (*blit_raster)(solar_os_gfx_t *gfx, const solar_os_gfx_raster_t *raster,
                        int x, int y, int width, int height, const solar_os_gfx_clip_t *clip);
    int (*present_mono_xbm)(solar_os_gfx_t *gfx, const uint8_t *bitmap, size_t size,
                            int x, int y, int width, int height, size_t stride);
    int (*present_frame)(solar_os_gfx_t *gfx, const solar_os_display_raster_t *frame);
    int (*present_frame_at)(solar_os_gfx_t *gfx, const solar_os_display_raster_t *frame, int x, int y);
    bool (*supports_frame_format)(const solar_os_gfx_t *gfx, solar_os_display_format_t format);
    bool (*needs_present)(const solar_os_gfx_t *gfx);
    void (*present)(solar_os_gfx_t *gfx);
    /* Bounded UTF-8 runs stop at length or NUL. Invalid/truncated sequences
     * consume one byte as '?'; supplementary characters use the replacement
     * glyph. Advance is the pen position, distinct from text_width's ink
     * extent. fit returns a byte prefix whose advance AND right ink extent
     * fit max_pixels, optionally returning its advance. No allocation, copied
     * string or retained pointer. The selected base font is restored. */
    size_t (*text_advance)(solar_os_gfx_t *gfx, const char *text, size_t length);
    size_t (*text_fit)(solar_os_gfx_t *gfx, const char *text, size_t length,
                       size_t max_pixels, size_t *advance);
    void (*text_span)(solar_os_gfx_t *gfx, int x, int baseline_y,
                      const char *text, size_t length);
    /* Return a byte offset to skip so the remaining suffix's pen advance fits
     * max_pixels, optionally returning that advance. Use a prefix ending at
     * the cursor to scroll a field, then fit/draw its visible text. Two linear
     * passes; no string copies, per-character host calls or retained state. */
    size_t (*text_tail)(solar_os_gfx_t *gfx, const char *text, size_t length,
                        size_t max_pixels, size_t *advance);
    /* Damage rectangles use oriented, scaled panel pixels, measured
     * from the panel's top-left corner. Subtract panel_bounds.x/y from
     * canvas-relative positions. NULL or zero selects the usual
     * presentation path. Indexed canvases use their tracked changes.
     * A display may update a larger area when needed for composition. */
    void (*present_regions)(solar_os_gfx_t *gfx,
                            const solar_os_display_rect_t *areas, size_t count);
    /* Measure a bounded UTF-8 run using the selected font and its fallback
     * faces. Ascent is nonnegative, descent nonpositive. Scaled drawing uses
     * the same advance and baseline, with nearest-neighbour scaling of glyph
     * pixels and transparent background. Scale is unsigned Q16.16, >= 1.0.
     * No additional frame buffer is allocated. */
    int (*text_metrics)(solar_os_gfx_t *gfx, const char *text, size_t length,
                        solar_os_native_gfx_text_metrics_v1_t *metrics);
    int (*text_scaled)(solar_os_gfx_t *gfx, int x, int baseline_y,
                       const char *text, size_t length, uint32_t scale_q16);
} solar_os_native_gfx_api_v1_t;
