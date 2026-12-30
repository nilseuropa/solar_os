#include "source_lcdcam.hpp"

#include <algorithm>
#include <cinttypes>

#include "esp_attr.h"
#include "esp_cache.h"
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
static_assert(kGateLineCount % kLinesPerBuffer == 0);

// Only the RGB refresh task arms this hook, before starting the completed frame.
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
    // The S31 AXI GDMA can read PSRAM directly. A complete phase avoids losing
    // four-line refill deadlines while the rest of the OS is running.
    rgb.flags.fb_in_psram = true;
    rgb.num_fbs = 1;
    rgb.dma_burst_size = 64;

    ESP_RETURN_ON_ERROR(esp_lcd_new_rgb_panel(&rgb, &panel_), kTag, "allocate LCDCAM and GDMA");
    void* buffer = nullptr;
    auto err = esp_lcd_rgb_panel_get_frame_buffer(panel_, 1, &buffer);
    if (err != ESP_OK || !buffer) {
        release();
        return err != ESP_OK ? err : ESP_ERR_INVALID_STATE;
    }
    frame_buffer_ = static_cast<std::uint8_t*>(buffer);
    line_bytes_ = timing.dma_line_bytes;
    ESP_LOGI(kTag, "Leading dummy %s, DMA row %zu bytes",
             timing.dma_payload_offset_bytes ? "on" : "off", line_bytes_);
    ESP_LOGI(kTag, "Line period %" PRIu32 " us, tail blanking %" PRIu32 " clocks",
             timing.line_period_us, lcdcam.front_porch_cycles);
    frame_end_ = xSemaphoreCreateBinary();
    dma_end_ = xSemaphoreCreateBinary();
    err = frame_end_ && dma_end_ ? initialize() : ESP_ERR_NO_MEM;
    if (err != ESP_OK) {
        release();
    }
    return err;
}

esp_err_t SourceLcdcam::initialize()
{
    esp_lcd_rgb_panel_event_callbacks_t callbacks{};
    callbacks.on_vsync = on_frame_end;
    callbacks.on_frame_buf_complete = on_dma_end;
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
    xSemaphoreTake(dma_end_, 0);

    StartRequest request{before_output, start_context};
    for (std::size_t line = 0; line < kGateLineCount; line += kLinesPerBuffer) {
        if (!fill_lines(fill_context, frame_buffer_ + line * line_bytes_, line, kLinesPerBuffer)) {
            return ESP_ERR_NOT_FINISHED;
        }
    }
    ESP_RETURN_ON_ERROR(esp_cache_msync(frame_buffer_, kGateLineCount * line_bytes_,
                                        ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED),
                        kTag, "write back Source phase");
    g_pending_gate = &request;
    const auto err = esp_lcd_rgb_panel_refresh(panel_);
    // Disarm even if refresh returned before calling gdma_start().
    g_pending_gate = nullptr;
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
    // Require both completion of all DMA bytes and the trailing latch on VSYNC.
    if (xSemaphoreTake(dma_end_, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
        release();
        return ESP_ERR_TIMEOUT;
    }
    if (xSemaphoreTake(frame_end_, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
        release();
        return ESP_ERR_TIMEOUT;
    }

    is_running_ = false;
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

bool IRAM_ATTR SourceLcdcam::on_dma_end(esp_lcd_panel_handle_t,
                                       const esp_lcd_rgb_panel_event_data_t*, void* context)
{
    auto& source = *static_cast<SourceLcdcam*>(context);
    BaseType_t should_yield = pdFALSE;
    xSemaphoreGiveFromISR(source.dma_end_, &should_yield);
    return should_yield == pdTRUE;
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
    if (dma_end_) {
        vSemaphoreDelete(dma_end_);
        dma_end_ = nullptr;
    }
    frame_buffer_ = nullptr;
    is_running_ = false;
}

}  // namespace EpaperSource
