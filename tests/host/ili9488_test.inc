#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_check.h"
#include "solar_os_indexed_raster.h"
#include "solar_os_memory.h"
#include "solar_os_rgb565.h"
#include "tft_ili9341.h"
#define TAG "test"
const u8g2_cb_t u8g2_cb_r0 = {0}, u8g2_cb_r1 = {0},
    u8g2_cb_r2 = {0}, u8g2_cb_r3 = {0};
static tft_ili9341_t *active_display;
static spi_transaction_t *queued[2];
static unsigned queue_count, submitted, fail_at;
static uint8_t sent[4096];
static size_t sent_bytes;
static solar_os_display_rect_t windows[16];
static unsigned window_count;
static void solar_os_vector_fill_rgb565_be(uint8_t *data, uint16_t color, size_t n)
{ for (size_t i = 0; i < n; ++i) { data[2*i] = color >> 8; data[2*i+1] = color; } }
static void solar_os_vector_expand_1bpp_to_rgb565_be(
    uint8_t *out, const uint8_t *tile, unsigned row, uint16_t fg, uint16_t bg,
    size_t width)
{
    for (size_t x = 0; x < width; x++) {
        solar_os_vector_fill_rgb565_be(out + 2 * x, (tile[x] & (1U << row)) ? fg : bg, 1);
    }
}
void *solar_os_memory_alloc(size_t size, solar_os_memory_class_t kind, const char *tag)
{ (void)kind; (void)tag; return malloc(size); }
void solar_os_memory_free(void *memory) { free(memory); }
static esp_err_t ili9341_set_window(tft_ili9341_t *d,
    uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
    assert(!queue_count && x1 < d->config.width && y1 < d->config.height);
    assert(window_count < sizeof(windows) / sizeof(windows[0]));
    windows[window_count++] = (solar_os_display_rect_t){x0, y0, x1 - x0 + 1, y1 - y0 + 1};
    return ESP_OK;
}
static esp_err_t ili9341_cmd(tft_ili9341_t *d, uint8_t cmd)
{ (void)d; assert(cmd == 0x2c); return ESP_OK; }
static esp_err_t gpio_set_level(int pin, unsigned level)
{ assert(pin >= 0 && level == 1); return ESP_OK; }
static esp_err_t spi_device_queue_trans(spi_device_handle_t device, spi_transaction_t *t, unsigned wait)
{
    (void)device; (void)wait; assert(queue_count < 2 && t->rxlength == 0);
    if (++submitted == fail_at) return ESP_FAIL;
    t->rxlength = t->length; queued[queue_count++] = t; return ESP_OK;
}
static esp_err_t spi_device_get_trans_result(spi_device_handle_t device, spi_transaction_t **out, unsigned wait)
{
    (void)device; (void)wait; assert(queue_count);
    *out = queued[0]; size_t bytes = (*out)->length / 8;
    assert(bytes <= sizeof(sent) - sent_bytes);
    memcpy(sent + sent_bytes, (*out)->tx_buffer, bytes); sent_bytes += bytes;
    queued[0] = queued[1]; --queue_count; return ESP_OK;
}
static esp_err_t esp_lcd_panel_io_tx_color(esp_lcd_panel_io_handle_t io, int command,
                                          const void *data, size_t length)
{
    assert(io != NULL && command == -1 && queue_count < 2);
    static spi_transaction_t transfers[2];
    spi_transaction_t *transfer = &transfers[submitted % 2];
    *transfer = (spi_transaction_t){.length = length * 8, .tx_buffer = data};
    return spi_device_queue_trans(NULL, transfer, portMAX_DELAY);
}
static void wait_i80(SemaphoreHandle_t ready, unsigned wait)
{
    assert(ready != NULL);
    spi_transaction_t *completed = NULL;
    assert(spi_device_get_trans_result(NULL, &completed, wait) == ESP_OK);
}
#define xSemaphoreTake wait_i80
/* FUNCTIONS */
static uint16_t color(unsigned row, unsigned col) { return (uint16_t)(0x1234U + row * 921U + col * 227U); }
static void render(tft_ili9341_t *display, const void *ctx, uint16_t row, uint16_t width, uint8_t *out)
{
    (void)display; (void)ctx;
    /* RGB565 renderers require two-byte alignment, even for odd wire widths. */
    assert((uintptr_t)out % 2 == 0);
    for (size_t x = 0; x < width; ++x) {
        ((uint16_t *)out)[x] = __builtin_bswap16(color(row, x));
    }
}
static void expected(uint16_t color, uint8_t out[3])
{
    unsigned r = (color >> 11) & 31, g = (color >> 5) & 63, b = color & 31;
    out[0] = ((r * 2) + r / 16) * 4; out[1] = g * 4; out[2] = ((b * 2) + b / 16) * 4;
}

static void reset_trace(void)
{
    assert(queue_count == 0);
    window_count = submitted = fail_at = 0;
    sent_bytes = 0;
}

static void check_window(unsigned index, int x, int y, int width, int height)
{
    assert(index < window_count);
    const solar_os_display_rect_t area = windows[index];
    assert(area.x == x && area.y == y && area.width == width && area.height == height);
}

static void check_changed_regions(void)
{
    enum { WIDTH = 25, HEIGHT = 11, DMA_BYTES = WIDTH * 3 * 4 };
    uint8_t indices[WIDTH * HEIGHT] = {0};
    uint16_t palette[256] = {[1] = 0xf800, [2] = 0x07e0, [3] = 0xf800};
    uint8_t dirty[] = {0x0f, 0x0f};
    uint32_t hashes[8] = {0};
    const solar_os_display_surface_t surface = {
        .data = indices, .data_size = sizeof(indices), .palette_rgb565 = palette,
        .palette_size = 256, .dirty_tiles = dirty, .dirty_size = sizeof(dirty),
        .presented_hashes = hashes, .presented_hash_count = 8, .hash_stride = 4,
        .format = SOLAR_OS_DISPLAY_FORMAT_INDEX8, .tile_size = 8, .dirty_stride = 1,
        .native_width = WIDTH, .native_height = HEIGHT,
        .width = HEIGHT, .height = WIDTH, .stride = HEIGHT,
        .rotation = SOLAR_OS_DISPLAY_ROTATION_270,
    };
    tft_ili9341_t d = {
        .config = {.ili9488 = true, .width = WIDTH, .height = HEIGHT},
        .tile_width = 4, .tile_height = 2,
        .line_buffer_size = DMA_BYTES,
    };
    d.spi = &d;
    d.u8g2.cb = U8G2_R3;
    d.line_buffer = malloc(DMA_BYTES);
    d.line_buffer_alt = malloc(DMA_BYTES);
    d.color_cache = calloc(1, sizeof(*d.color_cache) + WIDTH * (HEIGHT + ILI9488_COMPARE_LINES) * 2);
    assert(d.line_buffer && d.line_buffer_alt && d.color_cache);

    reset_trace();
    assert(tft_ili9341_present_surface(&d, &surface) == ESP_OK);
    assert(window_count == 1 && sent_bytes == WIDTH * HEIGHT * 3);
    check_window(0, 0, 0, WIDTH, HEIGHT);
    reset_trace();
    assert(tft_ili9341_present_surface(&d, &surface) == ESP_OK);
    assert(window_count == 0 && sent_bytes == 0);

    /* Two distant pixels and the partial tile at the bottom right. */
    indices[HEIGHT + (HEIGHT - 1 - 4)] = 1;
    indices[21 * HEIGHT + (HEIGHT - 1 - 4)] = 2;
    indices[24 * HEIGHT] = 1;
    assert(tft_ili9341_present_surface(&d, &surface) == ESP_OK);
    assert(window_count == 3 && sent_bytes == 9);
    check_window(0, 1, 4, 1, 1);
    check_window(1, 21, 4, 1, 1);
    check_window(2, 24, 10, 1, 1);
    const uint8_t sparse[] = {0xfc, 0, 0, 0, 0xfc, 0, 0xfc, 0, 0};
    assert(!memcmp(sent, sparse, sizeof(sparse)));

    reset_trace();
    indices[24 * HEIGHT] = 3; /* Same visible RGB565 as index 1. */
    assert(tft_ili9341_present_surface(&d, &surface) == ESP_OK);
    assert(window_count == 0 && sent_bytes == 0);

    indices[HEIGHT + (HEIGHT - 1 - 4)] = 0;
    indices[21 * HEIGHT + (HEIGHT - 1 - 4)] = 0;
    fail_at = 2;
    assert(tft_ili9341_present_surface(&d, &surface) == ESP_FAIL);
    assert(window_count == 2 && sent_bytes == 3);
    reset_trace();
    dirty[0] = dirty[1] = 0;
    assert(tft_ili9341_present_surface(&d, &surface) == ESP_OK);
    check_window(0, 0, 0, WIDTH, HEIGHT);

    uint8_t tile_bits[8] = {0xff};
    const u8x8_tile_t tile = {.x_pos = 0, .y_pos = 0, .cnt = 1, .tile_ptr = tile_bits};
    assert(ili9341_draw_tile(&d, &tile) == ESP_OK);
    reset_trace();
    assert(tft_ili9341_present_surface(&d, &surface) == ESP_OK);
    assert(window_count == 1 && sent_bytes == WIDTH * HEIGHT * 3);

    /* A rotated, scaled raster clears the background on its first submission. */
    uint8_t picture[] = {0, 0, 0, 0};
    solar_os_display_raster_t frame = {
        .data = picture, .data_size = sizeof(picture),
        .source_width = 2, .source_height = 1, .source_stride = 4,
        .x = 3, .y = 3, .width = 4, .height = 3,
        .format = SOLAR_OS_DISPLAY_FORMAT_RGB565, .clear_background = true,
    };
    reset_trace();
    assert(tft_ili9341_present_frame(&d, &frame) == ESP_OK);
    assert(window_count == 1 && sent_bytes == 3);
    check_window(0, 24, 10, 1, 1);
    reset_trace();
    picture[0] = 0xf8;
    assert(tft_ili9341_present_frame(&d, &frame) == ESP_OK);
    assert(window_count == 1 && sent_bytes == 18);
    check_window(0, 3, 6, 3, 2);
    for (size_t i = 0; i < sent_bytes; i += 3) {
        assert(sent[i] == 0xfc && sent[i + 1] == 0 && sent[i + 2] == 0);
    }
    reset_trace();
    frame.clear_background = false;
    assert(tft_ili9341_present_frame(&d, &frame) == ESP_OK);
    assert(window_count == 0 && sent_bytes == 0);

    free(d.color_cache);
    d.color_cache = NULL;
    assert(tft_ili9341_present_frame(&d, &frame) == ESP_OK);
    assert(window_count == 1 && sent_bytes == 36);
    check_window(0, 3, 4, 3, 4);
    free(d.frame_scratch);
    free(d.line_buffer);
    free(d.line_buffer_alt);
}

int main(void)
{
    uint8_t *all = malloc(65536 * 3 + 8); assert(all);
    for (unsigned p = 0; p < 65536; ++p) { all[2*p] = p >> 8; all[2*p+1] = p; }
    memset(all + 65536 * 3, 0xa5, 8);
    ili9488_expand_rgb565(all, 65536);
    for (unsigned p = 0; p < 65536; ++p) { uint8_t want[3]; expected(p, want); assert(!memcmp(all + p*3, want, 3)); }
    for (unsigned p = 0; p < 8; ++p) assert(all[65536*3+p] == 0xa5);
    ili9488_expand_rgb565(all, 0); free(all);
    for (unsigned transport = 0; transport < 3; ++transport) {
        const bool rgb666 = transport == 1;
        for (unsigned width = 1; width <= 17; width += 2) {
            const solar_os_display_rect_t area = {0, 0, width, 9};
            tft_ili9341_t d = {.config = {.ili9488 = rgb666, .width = width, .height = 9}};
            StaticSemaphore_t semaphore = 0;
            if (transport == 2) {
                d.i80_io = &d;
                d.i80_transfers_done = &semaphore;
                d.config.dc_pin = -1; /* GPIO writes belong to the panel IO. */
            }
            d.line_buffer_size = width * (rgb666 ? 3 : 2) * 4;
            d.line_buffer = malloc(d.line_buffer_size + 4);
            d.line_buffer_alt = malloc(d.line_buffer_size + 4);
            assert(d.line_buffer && d.line_buffer_alt);
            memset(d.line_buffer + d.line_buffer_size, 0xa5, 4);
            memset(d.line_buffer_alt + d.line_buffer_size, 0xa5, 4);
            reset_trace();
            assert(ili9341_present_window(&d, area, render, NULL) == ESP_OK);
            assert(sent_bytes == width * 9 * (rgb666 ? 3 : 2) && submitted == 3 && !queue_count);
            for (unsigned row = 0; row < 9; ++row) for (unsigned col = 0; col < width; ++col) {
                uint8_t want[3]; expected(color(row, col), want);
                size_t pos = (row * width + col) * (rgb666 ? 3 : 2);
                if (rgb666) assert(!memcmp(sent + pos, want, 3));
                else assert(sent[pos] == color(row, col) >> 8 && sent[pos+1] == (uint8_t)color(row, col));
            }
            ili9341_fill_line(&d, 0xffff, width);
            for (unsigned p = 0; p < width * (rgb666 ? 3 : 2); ++p) assert(d.line_buffer[p] == (rgb666 ? 0xfc : 0xff));
            for (unsigned p = 0; p < 4; ++p) {
                assert(d.line_buffer[d.line_buffer_size+p] == 0xa5);
                assert(d.line_buffer_alt[d.line_buffer_size+p] == 0xa5);
            }
            for (fail_at = 1; fail_at <= 3; ++fail_at) {
                sent_bytes = queue_count = submitted = 0;
                assert(ili9341_present_window(&d, area, render, NULL) == ESP_FAIL);
                assert(!queue_count);
            }
            free(d.line_buffer); free(d.line_buffer_alt);
        }
    }
    tft_ili9341_t first = {0}, second = {0}; active_display = &second;
    first.u8g2.u8x8.user_ptr = (void *)1; /* Geometry owns the user pointer. */
    assert(ili9341_from_u8x8(&first.u8g2.u8x8) == &first);
    assert(ili9341_from_u8x8(&second.u8g2.u8x8) == &second);
    assert(first.u8g2.u8x8.user_ptr == (void *)1);
    check_changed_regions();
    puts("TFT: RGB565 on SPI and i80, RGB666 conversion, DMA bands, changed pixels, recovery and independent contexts passed");
}
