#ifndef E0470A10_SOURCE_LCDCAM_HPP
#define E0470A10_SOURCE_LCDCAM_HPP

#include <cstddef>
#include <cstdint>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "esp_lcd_panel_rgb.h"

#include "e0470a10_af_cf_panel.hpp"

namespace EpaperSource {

struct StartRequest;

// Configure, start and wait from the task that owns the panel and LCDCAM.
class SourceLcdcam {
public:
    // Copy the requested complete rows in DMA layout, including leading
    // padding. Called from start() and from an ISR, so the callback must
    // return without blocking. Return false if the rows are unavailable.
    // The non-null task_awoken pointer indicates ISR context.
    // With RGB ISR cache safety enabled, keep the callback and its data
    // accessible with the cache disabled.
    using FillLines = bool (*)(void* context, std::uint8_t* output, std::size_t first_line,
                               std::size_t line_count, BaseType_t* task_awoken);
    // Called from the owning task after both buffers are filled, before LCDCAM starts.
    using BeforeOutput = esp_err_t (*)(void* context);

    SourceLcdcam() = default;
    ~SourceLcdcam();
    SourceLcdcam(const SourceLcdcam&) = delete;
    SourceLcdcam& operator=(const SourceLcdcam&) = delete;

    esp_err_t configure(const E0470A10AfCfPanel::Config& config);
    // Start one pass. Keep the line provider and its context valid through wait().
    esp_err_t start(FillLines fill_lines, void* fill_context,
                    BeforeOutput before_output, void* start_context);
    // On timeout the peripheral is released. Configure it again before retrying.
    esp_err_t wait(std::uint32_t timeout_ms);

private:
    static bool on_frame_end(esp_lcd_panel_handle_t panel, const esp_lcd_rgb_panel_event_data_t* event,
                             void* context);
    static bool on_bounce_empty(esp_lcd_panel_handle_t panel, void* buffer, int position, int length,
                                void* context);
    esp_err_t initialize();
    void release();

    esp_lcd_panel_handle_t panel_ = nullptr;
    SemaphoreHandle_t frame_end_ = nullptr;
    bool is_running_ = false;
    std::size_t line_bytes_ = 0;
    portMUX_TYPE refill_lock_ = portMUX_INITIALIZER_UNLOCKED;
    FillLines fill_lines_ = nullptr;
    void* fill_context_ = nullptr;
    StartRequest* start_request_ = nullptr;
    std::size_t next_line_ = 0;
    bool refill_failed_ = false;
};

}  // namespace EpaperSource

#endif
