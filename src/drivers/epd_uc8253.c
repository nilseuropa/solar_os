#include "epd_uc8253.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/task.h"
#include "pwm_port.h"
#include "solar_os_buses.h"

#define UC8253_FRONTLIGHT_HZ 5000U
#define UC8253_FRONTLIGHT_OWNER "uc8253"
#define BUSY_TIMEOUT_US 30000000LL
#define TRY(call) do { esp_err_t result_ = (call); if (result_ != ESP_OK) return result_; } while (0)

/* Controller RAM: 240 sources by 320 gates, panel bytes 1=white.
 * SolarOS stores vertical LSB-first tiles, so each plane is repacked into
 * 320 lines of 30 horizontal MSB-first bytes. BUSY is low while busy. */
#define UC8253_PSR 0x00U
#define UC8253_PSR_PANEL 0x1FU
#define UC8253_POF 0x02U
#define UC8253_DSLP 0x07U
#define UC8253_PON 0x04U
#define UC8253_DTM1 0x10U
#define UC8253_DTM2 0x13U
#define UC8253_DRF 0x12U
#define UC8253_CDI 0x50U
#define UC8253_CDI_PARTIAL 0xD7U
#define UC8253_CASCADE 0xE0U
#define UC8253_TIMING 0xE5U
#define UC8253_TIMING_PARTIAL 0x79U
#define UC8253_PTM 0x91U
#define UC8253_IPC 0x90U
#define UC8253_PTO 0x92U
#define UC8253_DSLP_CHECK 0xA5U
/* Panel timings per GxEPD2's GDEQ031T10; the timeout only guards a wedged
 * BUSY line, not normal refresh time. */
#define UC8253_BUSY_TIMEOUT_US 15000000LL

static void delay_ms(unsigned ms)
{
    TickType_t ticks = pdMS_TO_TICKS(ms);
    vTaskDelay(ticks ? ticks : 1);
}

static esp_err_t command(epd_uc8253_t *d, uint8_t code, const uint8_t *data, size_t length)
{
    if (!d || !d->spi || (length && !data))
        return ESP_ERR_INVALID_ARG;
    TRY(gpio_set_level(d->dc_pin, 0));
    spi_transaction_t transaction = {
        .flags = SPI_TRANS_USE_TXDATA, .length = 8, .tx_data = {code},
    };
    TRY(spi_device_polling_transmit(d->spi, &transaction));
    if (!length) return ESP_OK;
    TRY(gpio_set_level(d->dc_pin, 1));
    while (length) {
        const size_t chunk = length < EPD_UC8253_ROW_BYTES ? length : EPD_UC8253_ROW_BYTES;
        memcpy(d->line_buffer, data, chunk);
        transaction = (spi_transaction_t){.length = chunk * 8U, .tx_buffer = d->line_buffer};
        TRY(spi_device_polling_transmit(d->spi, &transaction));
        data += chunk;
        length -= chunk;
    }
    return ESP_OK;
}

static esp_err_t wait_ready(epd_uc8253_t *d)
{
    const int64_t deadline = esp_timer_get_time() + BUSY_TIMEOUT_US;
    /* BUSY is low while the controller works; allow delayed assertion. */
    delay_ms(10);
    while (gpio_get_level(d->busy_pin) == 0) {
        if (esp_timer_get_time() >= deadline) return ESP_ERR_TIMEOUT;
        delay_ms(20);
    }
    return ESP_OK;
}

static esp_err_t external_power(epd_uc8253_t *d, bool on)
{
    if (d->power_pin >= 0) TRY(gpio_set_level(d->power_pin, on));
    d->powered = on;
    if (on) delay_ms(20);
    return ESP_OK;
}

/* Vendor reset, panel setting and power-on: LUT from OTP, portrait scan. */
static esp_err_t controller_init(epd_uc8253_t *d)
{
    TRY(external_power(d, true));
    TRY(gpio_set_level(d->reset_pin, 1)); delay_ms(10);
    TRY(gpio_set_level(d->reset_pin, 0)); delay_ms(10);
    TRY(gpio_set_level(d->reset_pin, 1)); delay_ms(10);
    TRY(command(d, UC8253_PSR, (uint8_t[]){UC8253_PSR_PANEL}, 1));
    TRY(command(d, UC8253_PON, NULL, 0));
    TRY(wait_ready(d));
    d->controller_ready = true;
    return ESP_OK;
}

/* Native orientation: usage point (lx, ly) on the rotated canvas maps to
 * controller coordinates (nx, ny) over 240 sources x 320 gates. */
static void native_point(epd_uc8253_t *d, unsigned lx, unsigned ly,
                         unsigned *nx, unsigned *ny)
{
    const unsigned width = u8g2_GetDisplayWidth(&d->u8g2);
    const unsigned height = u8g2_GetDisplayHeight(&d->u8g2);
    const u8g2_cb_t *rotation = d->u8g2.cb;
    if (rotation == U8G2_R1) { *nx = ly; *ny = height - 1U - lx; }
    else if (rotation == U8G2_R2) {
        *nx = width - 1U - lx; *ny = height - 1U - ly;
    } else if (rotation == U8G2_R3) { *nx = ly; *ny = lx; }
    else { *nx = lx; *ny = ly; }
}

/* Serialize the SolarOS vertical-LSB tile frame into 30-byte panel lines,
 * releasing the shared SPI bus before the long BUSY wait. */
static esp_err_t write_plane(epd_uc8253_t *d, uint8_t command_code, const uint8_t *frame)
{
    TRY(command(d, command_code, NULL, 0));
    TRY(gpio_set_level(d->dc_pin, 1));
    TRY(spi_device_acquire_bus(d->spi, portMAX_DELAY));
    esp_err_t err = ESP_OK;
    for (unsigned line = 0; line < EPD_UC8253_HEIGHT && err == ESP_OK; ++line) {
        memset(d->line_buffer, 0, EPD_UC8253_ROW_BYTES);
        const uint8_t *tile = frame + (line / 8U) * EPD_UC8253_WIDTH;
        for (unsigned x = 0; x < EPD_UC8253_WIDTH; ++x) {
            const bool white = (tile[x] & (1U << (line % 8U))) != 0;
            if (white)
                d->line_buffer[x / 8U] |= (uint8_t)(0x80U >> (x % 8U));
        }
        spi_transaction_t transaction = {
            .flags = line + 1U < EPD_UC8253_HEIGHT ? SPI_TRANS_CS_KEEP_ACTIVE : 0,
            .length = EPD_UC8253_ROW_BYTES * 8U, .tx_buffer = d->line_buffer,
        };
        err = spi_device_polling_transmit(d->spi, &transaction);
    }
    if (err != ESP_OK) {
        spi_transaction_t end = {.length = 0};
        (void)spi_device_polling_transmit(d->spi, &end);
    }
    spi_device_release_bus(d->spi);
    return err;
}

static esp_err_t power_off(epd_uc8253_t *d)
{
    TRY(command(d, UC8253_POF, NULL, 0));
    TRY(wait_ready(d));
    /* POF ends any partial session: the next frame must re-init. */
    d->controller_ready = false;
    return ESP_OK;
}

/* Vendor-faithful sequence per frame: controller reset, partial timing and
 * window write, then the refresh. Re-syncing keeps the panel in a known
 * state at the cost of extra reset time per partial update. */
static esp_err_t native_frame(epd_uc8253_t *d, const uint8_t *source, bool partial)
{
    /* Vendor-faithful re-sync before every frame: hardware reset, panel
     * setting and power-on. Controller RAM survives the reset, which is what
     * lets partial updates chain (GxEPD2 does the same on this panel). */
    TRY(controller_init(d));
    if (partial) {
        TRY(command(d, UC8253_CASCADE, (uint8_t[]){0x02}, 1));
        TRY(command(d, UC8253_TIMING, (uint8_t[]){UC8253_TIMING_PARTIAL}, 1));
        TRY(command(d, UC8253_CDI, (uint8_t[]){UC8253_CDI_PARTIAL}, 1));
        TRY(command(d, UC8253_PTM, NULL, 0));
        TRY(command(d, UC8253_IPC,
            (uint8_t[]){0, EPD_UC8253_WIDTH - 1U, 0, 0,
                        (uint8_t)((EPD_UC8253_HEIGHT - 1U) >> 8U),
                        (uint8_t)(EPD_UC8253_HEIGHT - 1U),
                        0x01}, 7));
    }
    TRY(write_plane(d, UC8253_DTM1, partial ? d->shadow : source));
    TRY(write_plane(d, UC8253_DTM2, source));
    TRY(command(d, UC8253_DRF, NULL, 0));
    TRY(wait_ready(d));
    if (partial) TRY(command(d, UC8253_PTO, NULL, 0));
    /* The controller stays powered between frames; the idle relax path and
     * suspend power it down. */
    if (d->shadow) {
        memcpy(d->shadow, source, EPD_UC8253_BUFFER_BYTES);
        d->shadow_valid = true;
    }
    d->partial_count = partial ? d->partial_count + 1U : 0;
    if (!partial) solar_os_epd_note_cleanup(&d->epd.maintenance, SOLAR_OS_EPD_REASON_NATIVE);
    return ESP_OK;
}

static esp_err_t refresh_frame(epd_uc8253_t *d)
{
    if (d->suspended) return ESP_ERR_INVALID_STATE;
    const bool baseline = d->shadow_valid;
    if (baseline && d->refresh_mode != EPD_UC8253_REFRESH_FULL &&
        memcmp(d->shadow, d->buffer, EPD_UC8253_BUFFER_BYTES) == 0) return ESP_OK;
    const solar_os_epd_plan_t plan = solar_os_epd_native_plan(
        d->refresh_mode == EPD_UC8253_REFRESH_PARTIAL ? NULL : &d->epd.maintenance,
        true, baseline, d->refresh_mode == EPD_UC8253_REFRESH_FULL, false,
        d->refresh_mode != EPD_UC8253_REFRESH_PARTIAL && d->partial_count >= d->epd.tuning.cleanup_every);
    const esp_err_t err = native_frame(d, d->buffer,
                                       plan.action == SOLAR_OS_EPD_PARTIAL);
    if (err == ESP_OK && plan.action == SOLAR_OS_EPD_FULL) d->epd.maintenance.last_reason = plan.reason;
    return err;
}

esp_err_t epd_uc8253_present_power_state(epd_uc8253_t *d)
{
    if (!d || !d->spi || !d->buffer || !d->line_buffer || !d->lock)
        return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(d->lock, portMAX_DELAY);
    d->power_state_present = true;
    const esp_err_t err = d->suspended ? ESP_ERR_INVALID_STATE :
        native_frame(d, d->buffer, false);
    if (err != ESP_OK) d->controller_ready = d->shadow_valid = false;
    d->last_error = err;
    xSemaphoreGive(d->lock);
    return err;
}

esp_err_t epd_uc8253_refresh(epd_uc8253_t *d)
{
    if (!d) return ESP_ERR_INVALID_STATE;
    if (d->lock) xSemaphoreTake(d->lock, portMAX_DELAY);
    if (d->suspended || !d->spi || !d->buffer || !d->line_buffer) {
        if (d->lock) xSemaphoreGive(d->lock);
        return ESP_ERR_INVALID_STATE;
    }
    if (d->relax.storage) {
        if (d->lock) xSemaphoreGive(d->lock);
        return ESP_OK;
    }
    const esp_err_t err = refresh_frame(d);
    if (err != ESP_OK) d->controller_ready = d->shadow_valid = false;
    d->last_error = err;
    if (d->lock) xSemaphoreGive(d->lock);
    return err;
}

esp_err_t epd_uc8253_present_mono_xbm(epd_uc8253_t *d,
                                      const uint8_t *bitmap, size_t bitmap_size,
                                      uint16_t x, uint16_t y, uint16_t width,
                                      uint16_t height, uint16_t stride, bool inverted)
{
    if (!d || !d->buffer || !bitmap || !width || !height ||
        stride < ((size_t)width + 7U) / 8U || height > SIZE_MAX / stride ||
        bitmap_size < (size_t)height * stride ||
        (uint32_t)x + width > u8g2_GetDisplayWidth(&d->u8g2) ||
        (uint32_t)y + height > u8g2_GetDisplayHeight(&d->u8g2)) return ESP_ERR_INVALID_ARG;
    const u8g2_cb_t *rotation = d->u8g2.cb;
    if (rotation != U8G2_R0 && rotation != U8G2_R1 &&
        rotation != U8G2_R2 && rotation != U8G2_R3) return ESP_ERR_NOT_SUPPORTED;
    if (!d->powered || d->suspended || d->relax.storage || !d->spi || !d->line_buffer)
        return ESP_ERR_INVALID_STATE;
    memset(d->buffer, inverted ? 0 : 0xff, EPD_UC8253_BUFFER_BYTES);
    for (unsigned row = 0; row < height; ++row) {
        const uint8_t *source = bitmap + (size_t)row * stride;
        for (unsigned column = 0; column < width; ++column) {
            unsigned nx, ny;
            native_point(d, x + column, y + row, &nx, &ny);
            uint8_t *destination = d->buffer + (ny / 8U) * EPD_UC8253_WIDTH + nx;
            const uint8_t mask = (uint8_t)(1U << (ny & 7U));
            const bool black = (source[column / 8U] & (1U << (column & 7U))) != 0;
            if (black == inverted) *destination |= mask;
            else *destination &= (uint8_t)~mask;
        }
    }
    return epd_uc8253_refresh(d);
}

static esp_err_t sleep_panel(epd_uc8253_t *d)
{
    d->suspended = true;
    esp_err_t err = ESP_OK;
    if (d->powered) {
        if (d->controller_ready) err = power_off(d);
        if (err == ESP_OK) err = command(d, UC8253_DSLP, (uint8_t[]){UC8253_DSLP_CHECK}, 1);
    }
    const esp_err_t power_err = external_power(d, false);
    d->controller_ready = d->shadow_valid = false;
    return err != ESP_OK ? err : power_err;
}

static const u8x8_display_info_t display_info = {
    .chip_enable_level = 0, .chip_disable_level = 1,
    .reset_pulse_width_ms = 10, .post_reset_wait_ms = 50,
    .sck_clock_hz = 10000000, .spi_mode = 0,
    .tile_width = EPD_UC8253_WIDTH / 8U,
    .tile_height = EPD_UC8253_HEIGHT / 8U,
    .pixel_width = EPD_UC8253_WIDTH, .pixel_height = EPD_UC8253_HEIGHT,
};

static uint8_t display_cb(u8x8_t *u8x8, uint8_t message, uint8_t arg, void *ptr)
{
    (void)ptr;
    if (message == U8X8_MSG_DISPLAY_SETUP_MEMORY) {
        u8x8_d_helper_display_setup_memory(u8x8, &display_info);
        return 1;
    }
    epd_uc8253_t *d = (epd_uc8253_t *)((uint8_t *)u8x8 -
        offsetof(epd_uc8253_t, u8g2) - offsetof(u8g2_t, u8x8));
    esp_err_t err;
    switch (message) {
    case U8X8_MSG_DISPLAY_INIT:
        if (d->lock) xSemaphoreTake(d->lock, portMAX_DELAY);
        err = controller_init(d);
        if (err == ESP_OK) err = power_off(d);
        if (d->lock) xSemaphoreGive(d->lock);
        break;
    case U8X8_MSG_DISPLAY_SET_POWER_SAVE:
        return epd_uc8253_set_power_save(d, arg != 0) == ESP_OK;
    case U8X8_MSG_DISPLAY_REFRESH: err = epd_uc8253_refresh(d); break;
    case U8X8_MSG_DISPLAY_DRAW_TILE: return 1;
    default: return 0;
    }
    d->last_error = err;
    return err == ESP_OK;
}

static bool config_valid(const epd_uc8253_config_t *c)
{
    if (!c || !c->spi_bus || !c->spi_bus[0] || !c->rotation ||
        c->spi_clock_hz < 100000 || c->spi_clock_hz > 10000000 || c->power_pin < -1 ||
        c->panel != EPD_UC8253_PANEL_GDEQ031T10)
        return false;
    const int pins[] = {c->cs_pin, c->dc_pin, c->reset_pin, c->busy_pin, c->power_pin, c->frontlight_pin};
    const size_t count = sizeof(pins) / sizeof(pins[0]);
    for (size_t i = 0; i < count; ++i) {
        if (i >= 4 && pins[i] == -1) continue;
        if (pins[i] < 0 || pins[i] >= GPIO_NUM_MAX || pins[i] >= 64) return false;
        for (size_t j = i + 1; j < count; ++j) if (pins[i] == pins[j]) return false;
    }
    return true;
}

static esp_err_t configure_pins(epd_uc8253_t *d)
{
    const gpio_config_t output = {
        .pin_bit_mask = (1ULL << d->dc_pin) | (1ULL << d->reset_pin) |
            (d->power_pin >= 0 ? 1ULL << d->power_pin : 0),
        .mode = GPIO_MODE_OUTPUT, .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE, .intr_type = GPIO_INTR_DISABLE,
    };
    d->pins_configured = true;
    TRY(gpio_config(&output));
    const gpio_config_t input = {
        .pin_bit_mask = 1ULL << d->busy_pin, .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE, .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    TRY(gpio_config(&input));
    TRY(gpio_set_level(d->dc_pin, 1));
    return gpio_set_level(d->reset_pin, 1);
}

esp_err_t epd_uc8253_init(epd_uc8253_t *d, const epd_uc8253_config_t *c)
{
    if (!d || !config_valid(c))
        return ESP_ERR_INVALID_ARG;
    *d = (epd_uc8253_t){.dc_pin = c->dc_pin, .frontlight_pin = -1,
        .reset_pin = c->reset_pin, .busy_pin = c->busy_pin, .power_pin = c->power_pin,
        .epd.tuning = {.drive_cycles = 3, .pulse_frames = 10, .waveform_fr = 5,
                         .cleanup_every = 64, .cleanup_adaptive = true}};
    d->lock = xSemaphoreCreateMutexStatic(&d->lock_storage);
    esp_err_t err = configure_pins(d);
    if (err == ESP_OK) err = external_power(d, false);
    if (err == ESP_OK) {
        const spi_device_interface_config_t device_config = {
            .clock_speed_hz = c->spi_clock_hz, .mode = 0,
            .spics_io_num = c->cs_pin, .queue_size = 1,
        };
        err = solar_os_bus_spi_add_device(c->spi_bus, &device_config, &d->spi);
    }
    if (err == ESP_OK) {
        d->line_buffer = heap_caps_malloc(EPD_UC8253_ROW_BYTES, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
        d->buffer = heap_caps_calloc(1, EPD_UC8253_BUFFER_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!d->buffer) d->buffer = heap_caps_calloc(1, EPD_UC8253_BUFFER_BYTES, MALLOC_CAP_8BIT);
        d->shadow = heap_caps_malloc(EPD_UC8253_BUFFER_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!d->shadow) d->shadow = heap_caps_malloc(EPD_UC8253_BUFFER_BYTES, MALLOC_CAP_8BIT);
        if (!d->line_buffer || !d->buffer) err = ESP_ERR_NO_MEM;
    }
    if (err == ESP_OK) {
        memset(d->buffer, 0xff, EPD_UC8253_BUFFER_BYTES);
        u8g2_SetupDisplay(&d->u8g2, display_cb, u8x8_dummy_cb, u8x8_dummy_cb, u8x8_dummy_cb);
        u8g2_SetupBuffer(&d->u8g2, d->buffer, EPD_UC8253_HEIGHT / 8U,
                         u8g2_ll_hvline_vertical_top_lsb, c->rotation);
        u8g2_InitDisplay(&d->u8g2);
        err = d->last_error;
    }
    if (err != ESP_OK) {
        epd_uc8253_deinit(d);
    } else if (c->frontlight_pin >= 0) {
        /* Keep the display shell usable if the optional light is unavailable. */
        const esp_err_t light = pwm_port_open(c->frontlight_pin, UC8253_FRONTLIGHT_HZ,
                                              UC8253_FRONTLIGHT_OWNER);
        if (light == ESP_OK) d->frontlight_pin = c->frontlight_pin;
        else ESP_LOGW("uc8253", "frontlight unavailable: %s", esp_err_to_name(light));
    }
    return err;
}

esp_err_t epd_uc8253_set_brightness(epd_uc8253_t *d, uint8_t percent)
{
    if (!d || !d->lock) return ESP_ERR_INVALID_STATE;
    if (d->frontlight_pin < 0) return ESP_ERR_NOT_SUPPORTED;
    if (percent > 100) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(d->lock, portMAX_DELAY);
    const esp_err_t err = d->suspended ? ESP_OK :
        pwm_port_write_percent(d->frontlight_pin, UC8253_FRONTLIGHT_OWNER, percent);
    if (err == ESP_OK) d->brightness = percent;
    xSemaphoreGive(d->lock);
    return err;
}

esp_err_t epd_uc8253_set_power_save(epd_uc8253_t *d, bool enabled)
{
    if (!d || !d->spi || !d->buffer || !d->lock) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(d->lock, portMAX_DELAY);
    esp_err_t err = ESP_OK;
    if (enabled && !d->suspended) {
        if (d->frontlight_pin >= 0)
            err = pwm_port_write_percent(d->frontlight_pin, UC8253_FRONTLIGHT_OWNER, 0);
        if (err == ESP_OK) err = sleep_panel(d);
    }
    if (!enabled || err != ESP_OK) {
        /* A failed light restore must not leave the display service suspended. */
        if (d->suspended && d->frontlight_pin >= 0) {
            const esp_err_t light = pwm_port_write_percent(d->frontlight_pin,
                                                           UC8253_FRONTLIGHT_OWNER, d->brightness);
            if (light != ESP_OK) ESP_LOGW("uc8253", "frontlight restore failed: %s", esp_err_to_name(light));
        }
        d->suspended = false;
        d->power_state_present = false;
    }
    d->last_error = err;
    xSemaphoreGive(d->lock);
    return err;
}

void epd_uc8253_deinit(epd_uc8253_t *d)
{
    if (!d) return;
    if (d->lock) xSemaphoreTake(d->lock, portMAX_DELAY);
    if (d->lock && d->frontlight_pin >= 0)
        (void)pwm_port_close(d->frontlight_pin, UC8253_FRONTLIGHT_OWNER);
    if (d->spi && d->powered) (void)sleep_panel(d);
    if (d->spi) (void)spi_bus_remove_device(d->spi);
    heap_caps_free(d->line_buffer); heap_caps_free(d->buffer); heap_caps_free(d->shadow);
    epd_relax_dispose(&d->relax);
    if (d->pins_configured) {
        (void)gpio_reset_pin(d->dc_pin); (void)gpio_reset_pin(d->reset_pin);
        (void)gpio_reset_pin(d->busy_pin);
        if (d->power_pin >= 0) (void)gpio_reset_pin(d->power_pin);
    }
    if (d->lock) xSemaphoreGive(d->lock);
    memset(d, 0, sizeof(*d));
}

u8g2_t *epd_uc8253_get_u8g2(epd_uc8253_t *d) { return d ? &d->u8g2 : NULL; }

const char *epd_uc8253_controller_mode(const epd_uc8253_t *d)
{
    if (!d) return NULL;
    if (d->lock) xSemaphoreTake(d->lock, portMAX_DELAY);
    const char *refresh = d->refresh_mode == EPD_UC8253_REFRESH_PARTIAL ? "partial" :
        d->refresh_mode == EPD_UC8253_REFRESH_FULL ? "full" : "auto";
    char *description = ((epd_uc8253_t *)d)->mode_description;
    snprintf(description, sizeof(d->mode_description),
             "refresh=%s wave=otp resync-per-frame cleanup-every=%u cleanup-policy=%s "
             "cleanup-peak-cycles=%u cleanup-limit-cycles=%u cleanup-age=%u "
             "frame-count=%u updates=%u invert=false",
             refresh,
             d->epd.tuning.cleanup_every, d->epd.tuning.cleanup_adaptive ? "adaptive" : "fixed",
             (unsigned)d->epd.budget.peak_drive_cycles,
             solar_os_epd_drive_limit(&d->epd), (unsigned)d->epd.updates);
    solar_os_epd_append_mode(&d->epd, description, sizeof(d->mode_description));
    if (d->lock) xSemaphoreGive(d->lock);
    return description;
}

const char *epd_uc8253_controller_mode_values(const epd_uc8253_t *d)
{
    (void)d;
    return "refresh=<auto,partial,full> " SOLAR_OS_EPD_MAINTENANCE_OPTIONS;
}

static bool parse_tuning(const char *text, unsigned maximum, unsigned *value)
{
    if (*text < '0' || *text > '9') return false;
    char *end;
    const unsigned long parsed = strtoul(text, &end, 10);
    if (*end || parsed < 1 || parsed > maximum) return false;
    *value = (unsigned)parsed;
    return true;
}

static esp_err_t set_controller_mode(epd_uc8253_t *d, const char *mode)
{
    if (d->relax.storage) return ESP_ERR_INVALID_STATE;
    if (strncmp(mode, "cleanup-interval=", 17) == 0)
        return solar_os_epd_set_maintenance(&d->epd.maintenance, mode);
    if (strcmp(mode, "refresh=auto") == 0) d->refresh_mode = EPD_UC8253_REFRESH_AUTO;
    else if (strcmp(mode, "refresh=partial") == 0) d->refresh_mode = EPD_UC8253_REFRESH_PARTIAL;
    else if (strcmp(mode, "refresh=full") == 0) d->refresh_mode = EPD_UC8253_REFRESH_FULL;
    else return ESP_ERR_INVALID_ARG;
    return ESP_OK;
}

esp_err_t epd_uc8253_set_controller_mode(epd_uc8253_t *d, const char *mode)
{
    if (!d || !mode) return ESP_ERR_INVALID_ARG;
    if (d->lock) xSemaphoreTake(d->lock, portMAX_DELAY);
    const esp_err_t err = set_controller_mode(d, mode);
    if (d->lock) xSemaphoreGive(d->lock);
    return err;
}

static esp_err_t relax_native(void *context, solar_os_display_relax_phase_t phase,
                              const uint8_t *image)
{
    epd_uc8253_t *d = context;
    if (phase == SOLAR_OS_DISPLAY_RELAX_BEGIN) {
        esp_err_t err = ESP_OK;
        if (d->powered && d->controller_ready) err = power_off(d);
        if (err != ESP_OK) d->controller_ready = d->shadow_valid = false;
        return err;
    }
    const esp_err_t err = !d->powered || d->suspended ? ESP_ERR_INVALID_STATE :
        native_frame(d, image, false);
    if (err != ESP_OK) d->controller_ready = d->shadow_valid = false;
    if (phase == SOLAR_OS_DISPLAY_RELAX_END) {
        d->epd.updates = 0;
        d->partial_count = 0;
        d->epd.last_frame_start = 0;
    }
    return err;
}

esp_err_t epd_uc8253_relax(epd_uc8253_t *d, solar_os_display_relax_phase_t phase)
{
    if (!d || !d->buffer || (unsigned)phase > SOLAR_OS_DISPLAY_RELAX_END) return ESP_ERR_INVALID_ARG;
    if (d->lock) xSemaphoreTake(d->lock, portMAX_DELAY);
    esp_err_t err = phase == SOLAR_OS_DISPLAY_RELAX_BEGIN && (!d->powered || d->suspended) ? ESP_ERR_INVALID_STATE :
        epd_relax_apply(&d->relax, d->buffer, EPD_UC8253_BUFFER_BYTES, phase, relax_native, d);
    d->last_error = err;
    if (d->lock) xSemaphoreGive(d->lock);
    return err;
}
