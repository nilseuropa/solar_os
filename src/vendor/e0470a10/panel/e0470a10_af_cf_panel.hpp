#ifndef E0470A10_AF_CF_PANEL_HPP
#define E0470A10_AF_CF_PANEL_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

#include "esp_err.h"
#include "hal/gpio_types.h"

class Sy7696b;

class E0470A10AfCfPanel {
    static constexpr std::uint8_t kDataBusWidthBits = 8;

public:
    static constexpr char kModel[] = "E0470A10-AF-CF";

    // Each gate line runs along the portrait height. See Rev A datasheet.
    static constexpr std::uint16_t kPortraitWidthPx = 684;
    static constexpr std::uint16_t kPortraitHeightPx = 1216;

    // Default FrameView dimensions.
    static constexpr auto kFrameWidthPx = kPortraitWidthPx;
    static constexpr auto kFrameHeightPx = kPortraitHeightPx;

    enum class FrameLayout {
        Portrait,
        NativeScanOrder,  // One contiguous source row per gate line.
    };

    static constexpr std::size_t frame_width_px(FrameLayout layout)
    {
        return layout == FrameLayout::NativeScanOrder ? kPortraitHeightPx : kPortraitWidthPx;
    }

    static constexpr std::size_t frame_height_px(FrameLayout layout)
    {
        return layout == FrameLayout::NativeScanOrder ? kPortraitWidthPx : kPortraitHeightPx;
    }

    struct PowerConfig {
        esp_err_t (*set_logic_power)(void*, bool) = nullptr;
        void* context = nullptr;
        Sy7696b* pmic = nullptr;
        gpio_num_t vcom_enable_gpio = GPIO_NUM_NC;
        std::uint32_t logic_settle_ms = 0;
    };

    struct Config {
        std::array<gpio_num_t, kDataBusWidthBits> data_gpios;  // D0 first.
        gpio_num_t xcl_gpio;
        gpio_num_t xstl_gpio;
        gpio_num_t xle_gpio;
        gpio_num_t xoe_gpio;
        gpio_num_t ckv_gpio = GPIO_NUM_NC;
        gpio_num_t spv_gpio = GPIO_NUM_NC;
        gpio_num_t mode_gpio = GPIO_NUM_NC;
        PowerConfig power{};
        FrameLayout frame_layout = FrameLayout::Portrait;
    };

    // Row-major frame in the layout selected by init(). Two pixels per byte,
    // with the first pixel in the high nibble. 0 is black and 15 is white.
    struct FrameView {
        const std::uint8_t* pixels;
        std::size_t size_bytes;
        std::size_t stride_bytes;  // At least frame_width_px(layout) / 2.
    };

    enum class RefreshMode {
        Gc16,  // Grayscale refresh.
        Du,    // Fast update to black or white.
        Gl16,  // Grayscale refresh that preserves unchanged white pixels.
    };

    E0470A10AfCfPanel();
    ~E0470A10AfCfPanel();

    // Use attached, board-owned devices that outlive the panel. The board's
    // logic settle time includes the PMIC's minimum delay after EN rises.
    // Prepare logic power and enter standby before configuring scan hardware.
    // After a scan error, call power_off() before repeating initialization.
    // If supplied, known_frame must match the panel. Its pixels are copied.
    // Call all operations serially from the task that owns the panel.
    esp_err_t init(const Config& config, const FrameView* known_frame = nullptr);

    // Set the fitted panel's VCOM in mV and enable drive power and XOE.
    esp_err_t power_on(int vcom_mv);

    // Disable XOE and drive power after scanning. Keep logic power on.
    // Retry on shutdown error before requesting power-on again.
    esp_err_t power_off();

    // Shut down drive rails before releasing logic power and scan resources.
    esp_err_t shutdown();

    // Clear the entire panel synchronously after power_on(), from any starting
    // image. Record white as the starting image once all clear phases complete.
    // Call for initial bring-up or recovery. A scan failure invalidates the
    // saved image and requires power_off() and reinitialization.
    esp_err_t clear_to_white();

    // Bring-up only. Drive Source boundary markers in scan order from white.
    // Clear again before a normal refresh.
    esp_err_t scan_raw_source_markers();

    // Portrait coordinates, even origin and dimensions for packed pixels.
    struct Rect {
        std::uint16_t x, y, width, height;
    };

    // Set between refreshes. Invalid thresholds leave the previous setting intact.
    esp_err_t set_prefill_lines(unsigned lines);
    unsigned prefill_lines() const { return prefill_lines_; }

    // Refresh synchronously. Keep pixels valid and unchanged
    // until this returns. ESP_OK means every waveform phase completed.
    // Call after power_on() succeeds.
    // An optional area limits drive and saved pixels for all modes. Supply a full frame.
    // Du converts the selected target to black (0–7) or white (8–15), and
    // records the converted result as the last successful frame.
    // Use the last successful frame as the starting image. Return
    // ESP_ERR_INVALID_STATE if no known image has been established.
    // If an error interrupts a waveform, discard the saved image state.
    // Select one waveform per refresh. Temperatures outside [0, 48) use the nearest band.
    esp_err_t refresh(const FrameView& frame, RefreshMode mode = RefreshMode::Du,
                      int temperature_c = 25, const Rect* area = nullptr);

private:
    enum class PowerState {
        Unprepared,
        Standby,
        Active,
        ShutdownPending,
    };

    esp_err_t prepare_power(const Config& config);

    unsigned prefill_lines_ = 128;
    struct Scan;
    std::unique_ptr<Scan> scan_;
    PowerConfig power_{};
    std::uint64_t signal_mask_ = 0;
    Sy7696b* pmic_ = nullptr;
    gpio_num_t xoe_gpio_ = GPIO_NUM_NC;
    PowerState power_state_ = PowerState::Unprepared;
};

#endif
