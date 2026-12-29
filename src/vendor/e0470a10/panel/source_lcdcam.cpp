#include "source_lcdcam.hpp"

#include <algorithm>
#include <cinttypes>
#include <cstring>

#include "esp_attr.h"
#include "esp_check.h"
#include "esp_lcd_panel_ops.h"
#include "esp_log.h"
#include "esp_private/gdma.h"
#include "hal/lcd_ll.h"

#include "source_line_timing.hpp"

namespace EpaperSource {

struct StartRequest {
    SourceLcdcam::BeforeOutput before_output;
    void* context;
    esp_err_t result = ESP_ERR_NOT_FINISHED;
};

namespace {

constexpr char kTag[] = "a10_source";
constexpr std::size_t kGateLineCount = E0470A10AfCfPanel::kPortraitWidthPx;
constexpr std::size_t kPrefillLineCount = 2 * kLinesPerBuffer;
static_assert(kGateLineCount % kLinesPerBuffer == 0);

// Only the RGB refresh task arms this hook, during the second synchronous prefill.
thread_local StartRequest* g_pending_gate = nullptr;

}  // namespace

extern "C" esp_err_t __real_gdma_start(gdma_channel_handle_t channel, intptr_t descriptors);

extern "C" esp_err_t IRAM_ATTR __wrap_gdma_start(gdma_channel_handle_t channel, intptr_t descriptors)
{
    const auto err = __real_gdma_start(channel, descriptors);
    if (!xPortInIsrContext() && g_pending_gate) {
        auto* request = g_pending_gate;
        g_pending_gate = nullptr;
        // The SDK still waits 1 us after this returns, then starts LCDCAM.
        request->result = err == ESP_OK ? request->before_output(request->context) : err;
    }
    return err;
}

SourceLcdcam::~SourceLcdcam()
{
    release();
}

esp_err_t SourceLcdcam::configure(const E0470A10AfCfPanel::Config& config)
{
    if (panel_) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!GPIO_IS_VALID_OUTPUT_GPIO(config.xcl_gpio) || !GPIO_IS_VALID_OUTPUT_GPIO(config.xle_gpio)
        || !GPIO_IS_VALID_OUTPUT_GPIO(config.xstl_gpio)) {
        return ESP_ERR_INVALID_ARG;
    }
    for (const auto pin : config.data_gpios) {
        if (!GPIO_IS_VALID_OUTPUT_GPIO(pin)) {
            return ESP_ERR_INVALID_ARG;
        }
    }

    const auto& timing = a10_line_timing();
    const auto& lcdcam = timing.lcdcam;
    esp_lcd_rgb_panel_config_t rgb{};
    rgb.clk_src = LCD_CLK_SRC_PLL160M;
    rgb.data_width = lcdcam.bus_width_bits;
    // Matching 8-bit formats select a byte-wide path with color conversion off.
    rgb.in_color_format = LCD_COLOR_FMT_GRAY8;
    rgb.out_color_format = LCD_COLOR_FMT_GRAY8;
    rgb.timings.pclk_hz = lcdcam.xcl_hz;
    rgb.timings.h_res = lcdcam.active_cycles;
    rgb.timings.v_res = kGateLineCount;
    rgb.timings.hsync_pulse_width = lcdcam.xle_high_cycles;
    rgb.timings.hsync_back_porch = lcdcam.back_porch_cycles;
    rgb.timings.hsync_front_porch = lcdcam.front_porch_cycles;
    rgb.timings.vsync_pulse_width = 1;  // One leading blank line.
    rgb.timings.vsync_front_porch = 1;  // XLE in this slot latches the final line.
    rgb.timings.flags.hsync_idle_low = true;
    rgb.timings.flags.de_idle_high = true;

    rgb.pclk_gpio_num = config.xcl_gpio;
    rgb.hsync_gpio_num = config.xle_gpio;
    rgb.de_gpio_num = config.xstl_gpio;
    rgb.vsync_gpio_num = GPIO_NUM_NC;
    rgb.disp_gpio_num = GPIO_NUM_NC;
    std::copy(config.data_gpios.begin(), config.data_gpios.end(), rgb.data_gpio_nums);
    rgb.flags.refresh_on_demand = true;
    rgb.flags.no_fb = true;
    rgb.bounce_buffer_size_px = lcdcam.active_cycles * kLinesPerBuffer;
    // ESP-IDF 6.1.1 S31 AXI GDMA requires at least an eight-byte burst.
    // The 304-byte line and four-line bounce buffer are aligned to it.
    rgb.dma_burst_size = 8;

    ESP_RETURN_ON_ERROR(esp_lcd_new_rgb_panel(&rgb, &panel_), kTag, "allocate LCDCAM and GDMA");
    line_bytes_ = timing.dma_line_bytes;
    ESP_LOGI(kTag, "Leading dummy %s, DMA row %zu bytes",
             timing.dma_payload_offset_bytes ? "on" : "off", line_bytes_);
    ESP_LOGI(kTag, "Line period %" PRIu32 " us, tail blanking %" PRIu32 " clocks",
             timing.line_period_us, lcdcam.front_porch_cycles);
    frame_end_ = xSemaphoreCreateBinary();
    const auto err = frame_end_ ? initialize() : ESP_ERR_NO_MEM;
    if (err != ESP_OK) {
        release();
    }
    return err;
}

esp_err_t SourceLcdcam::initialize()
{
    esp_lcd_rgb_panel_event_callbacks_t callbacks{};
    callbacks.on_vsync = on_frame_end;
    callbacks.on_bounce_empty = on_bounce_empty;
    ESP_RETURN_ON_ERROR(esp_lcd_rgb_panel_register_event_callbacks(panel_, &callbacks, this),
                        kTag, "register LCDCAM callbacks");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(panel_), kTag, "reset LCDCAM");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(panel_), kTag, "initialize LCDCAM");

    // Isolate the LCD SRAM transfer buffer in the first-line alignment test.
    lcd_ll_enable_trans_buffer(&LCD_CAM, false);
    ESP_LOGI(kTag, "LCD SRAM transfer buffer disabled");

    // The public RGB initializer puts HSYNC at the line boundary. Restore
    // the XLE offset before refresh applies the configuration to the engine.
    lcd_ll_set_hsync_position(&LCD_CAM, a10_line_timing().lcdcam.xle_start_cycles);
    return ESP_OK;
}

esp_err_t SourceLcdcam::start(FillLines fill_lines, void* fill_context,
                              BeforeOutput before_output, void* start_context)
{
    if (!panel_ || is_running_) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!fill_lines || !before_output) {
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(frame_end_, 0);

    StartRequest request{before_output, start_context};
    portENTER_CRITICAL(&refill_lock_);
    fill_lines_ = fill_lines;
    fill_context_ = fill_context;
    start_request_ = &request;
    next_line_ = 0;
    refill_failed_ = false;
    portEXIT_CRITICAL(&refill_lock_);

    // Refresh-on-demand fills both buffers synchronously on this task.
    const auto err = esp_lcd_rgb_panel_refresh(panel_);
    // Disarm even if refresh returned before calling gdma_start().
    g_pending_gate = nullptr;
    portENTER_CRITICAL(&refill_lock_);
    start_request_ = nullptr;
    portEXIT_CRITICAL(&refill_lock_);
    if (err != ESP_OK || request.result != ESP_OK) {
        release();
        return err != ESP_OK ? err : request.result;
    }
    is_running_ = true;
    return ESP_OK;
}

esp_err_t SourceLcdcam::wait(std::uint32_t timeout_ms)
{
    if (!is_running_) {
        return ESP_ERR_INVALID_STATE;
    }
    // Frame end includes the trailing blank line carrying the final latch.
    if (xSemaphoreTake(frame_end_, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
        release();
        return ESP_ERR_TIMEOUT;
    }

    portENTER_CRITICAL(&refill_lock_);
    const auto lines_filled = next_line_;
    const bool refill_failed = refill_failed_;
    fill_lines_ = nullptr;
    fill_context_ = nullptr;
    portEXIT_CRITICAL(&refill_lock_);
    is_running_ = false;
    ESP_RETURN_ON_FALSE(!refill_failed && lines_filled == kGateLineCount, ESP_ERR_NOT_FINISHED,
                        kTag, "Source pass ended after %zu/%zu lines (refill failed: %d)",
                        lines_filled, kGateLineCount, static_cast<int>(refill_failed));
    return ESP_OK;
}

bool IRAM_ATTR SourceLcdcam::on_frame_end(esp_lcd_panel_handle_t,
                                        const esp_lcd_rgb_panel_event_data_t*, void* context)
{
    auto& source = *static_cast<SourceLcdcam*>(context);
    BaseType_t should_yield = pdFALSE;
    xSemaphoreGiveFromISR(source.frame_end_, &should_yield);
    return should_yield == pdTRUE;
}

bool IRAM_ATTR SourceLcdcam::on_bounce_empty(esp_lcd_panel_handle_t, void* buffer,
                                           int position, int length, void* context)
{
    auto& source = *static_cast<SourceLcdcam*>(context);
    const auto offset = static_cast<std::size_t>(position);
    const auto bytes = static_cast<std::size_t>(length);
    const bool in_isr = xPortInIsrContext();
    BaseType_t task_awoken = pdFALSE;
    bool filled = false;
    StartRequest* request = nullptr;

    portENTER_CRITICAL_SAFE(&source.refill_lock_);
    if (source.fill_lines_ && !source.refill_failed_ && source.next_line_ < kGateLineCount) {
        filled = offset == source.next_line_ * source.line_bytes_
                 && bytes == kLinesPerBuffer * source.line_bytes_
                 && source.fill_lines_(source.fill_context_, static_cast<std::uint8_t*>(buffer),
                                       source.next_line_, kLinesPerBuffer, in_isr ? &task_awoken : nullptr);
        if (filled) {
            source.next_line_ += kLinesPerBuffer;
            if (source.next_line_ == kPrefillLineCount && !in_isr) {
                request = source.start_request_;
                source.start_request_ = nullptr;
            }
        } else {
            source.refill_failed_ = true;
        }
    }
    portEXIT_CRITICAL_SAFE(&source.refill_lock_);

    // EPDiy uses zero drive codes for no-op rows. Also cover SDK prefetch
    // after its buffer position wraps at the end of the pass.
    if (!filled) {
        std::memset(buffer, 0, bytes);
    }
    // Keep the startup callback outside the refill lock and out of the ISR.
    if (request) {
        g_pending_gate = request;
    }
    return task_awoken == pdTRUE;
}

void SourceLcdcam::release()
{
    if (panel_) {
        esp_lcd_panel_del(panel_);
        panel_ = nullptr;
    }
    if (frame_end_) {
        vSemaphoreDelete(frame_end_);
        frame_end_ = nullptr;
    }
    fill_lines_ = nullptr;
    fill_context_ = nullptr;
    start_request_ = nullptr;
    is_running_ = false;
}

}  // namespace EpaperSource
