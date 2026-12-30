#ifndef E0470A10_SOURCE_LCDCAM_HPP
#define E0470A10_SOURCE_LCDCAM_HPP

#include <cstddef>
#include <cstdint>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "esp_lcd_panel_rgb.h"

#include "e0470a10_af_cf_panel.hpp"

namespace EpaperSource {

// Configure, start and wait from the task that owns the panel and LCDCAM.
class SourceLcdcam {
public:
    // Copy complete rows in DMA layout, including leading padding, into a
    // full frame buffer before the hardware starts. Return false if unavailable.
    using FillLines = bool (*)(void* context, std::uint8_t* output, std::size_t first_line,
                               std::size_t line_count);
    // Called from the owning task after the buffer is prepared, before LCDCAM starts.
    using BeforeOutput = esp_err_t (*)(void* context);

    SourceLcdcam() = default;
    ~SourceLcdcam();
    SourceLcdcam(const SourceLcdcam&) = delete;
    SourceLcdcam& operator=(const SourceLcdcam&) = delete;

    esp_err_t configure(const E0470A10AfCfPanel::Config& config);
    // Start one pass after synchronously preparing all rows.
    esp_err_t start(FillLines fill_lines, void* fill_context,
                    BeforeOutput before_output, void* start_context);
    // On timeout the peripheral is released. Configure it again before retrying.
    esp_err_t wait(std::uint32_t timeout_ms);

private:
    static bool on_frame_end(esp_lcd_panel_handle_t panel, const esp_lcd_rgb_panel_event_data_t* event,
                             void* context);
    static bool on_dma_end(esp_lcd_panel_handle_t panel, const esp_lcd_rgb_panel_event_data_t* event,
                           void* context);
    esp_err_t initialize();
    void release();

    esp_lcd_panel_handle_t panel_ = nullptr;
    SemaphoreHandle_t frame_end_ = nullptr;
    SemaphoreHandle_t dma_end_ = nullptr;
    std::uint8_t* frame_buffer_ = nullptr;
    bool is_running_ = false;
    std::size_t line_bytes_ = 0;
};

}  // namespace EpaperSource

#endif
