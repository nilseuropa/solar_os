#pragma once

#include "esp_err.h"
#include "solar_os_display_surface.h"

/* Row-major RGB565. Storage belongs to the caller. */
typedef struct {
    uint8_t *pixels;
    uint16_t width, height;
    /* Optional caller-owned bitset, ceil(height/8) bytes, marking changed rows. */
    uint8_t *dirty_rows;
    /* Parallel LCD DMA reads native little-endian RGB565 words. */
    bool little_endian;
} solar_os_rgb_panel_buffer_t;

static inline void solar_os_rgb_panel_put(solar_os_rgb_panel_buffer_t *b,
    uint16_t x, uint16_t y, uint16_t color)
{
    uint8_t *p = b->pixels + ((size_t)y * b->width + x) * 2U;
    const uint8_t hi = color >> 8, lo = color;
    const uint8_t first = b->little_endian ? lo : hi;
    const uint8_t second = b->little_endian ? hi : lo;
    if (p[0] == first && p[1] == second) return;
    p[0] = first;
    p[1] = second;
    if (b->dirty_rows) b->dirty_rows[y / 8U] |= 1U << (y & 7U);
}

void solar_os_rgb_panel_clear(solar_os_rgb_panel_buffer_t *buffer, uint16_t color);
esp_err_t solar_os_rgb_panel_frame(solar_os_rgb_panel_buffer_t *buffer,
    const solar_os_display_raster_t *frame, solar_os_display_rotation_t rotation);
esp_err_t solar_os_rgb_panel_surface(solar_os_rgb_panel_buffer_t *buffer,
    const solar_os_display_surface_t *surface);
/* changed_only requires the backing image to contain the previous surface. */
esp_err_t solar_os_rgb_panel_surface_update(solar_os_rgb_panel_buffer_t *buffer,
    const solar_os_display_surface_t *surface, bool changed_only);
