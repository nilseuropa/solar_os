#include "e0470a10_af_cf_panel.hpp"

#include <array>
#include <cinttypes>
#include <cstring>
#include <new>
#include <optional>
#include <utility>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"

#include "ckv_rmt.hpp"
#include "phase_line_encoder.hpp"
#include "source_lcdcam.hpp"
#include "source_line_timing.hpp"
#include "sy7696b.hpp"

namespace {

constexpr char kTag[] = "a10_panel";
constexpr std::uint32_t kXoeToDriveOffUs = 12;
constexpr std::uint16_t kGateStartupCycles = 5;
// Keep the vendor's extra tail slots for the first connector check.
constexpr std::uint16_t kGateTailCycles = 4;
constexpr std::uint16_t kGatePulseCount =
    E0470A10AfCfPanel::kPortraitWidthPx + kGateStartupCycles + kGateTailCycles;
constexpr int kPhaseTimeoutMs = 50;
// Add one line after SPV rises when comparing startup timing in GDB.
volatile bool g_extend_gate_start = false;
// Disable from GDB before app_main to skip the standby timing measurement.
volatile bool g_measure_ckv_start = false;
constexpr auto kLinesPerBlock = EpaperSource::kLinesPerBuffer;
constexpr auto kGateLineCount = E0470A10AfCfPanel::kPortraitWidthPx;
constexpr int kDuDrivePasses = 18;
constexpr int kDuNeutralPasses = 2;
constexpr std::size_t kFrameBytes = EpaperSource::kTransitionFrameBytes / 2;
static_assert(kGateLineCount % kLinesPerBlock == 0);

struct ClearStage {
    std::uint8_t drive_byte;
    std::uint8_t phase_count;
};

// The vendor's epd_clear_area_cycles() repeats this sequence three times.
constexpr auto kClearCycleCount = 3;
constexpr ClearStage kClearStages[] = {
    {0x55, 10},  // Four darkening codes.
    {0xAA, 10},  // Four lightening codes.
    {0x00, 3},   // Four neutral codes.
};

using FrameBuffer = std::unique_ptr<std::uint8_t, decltype(&heap_caps_free)>;

FrameBuffer allocate_frame_buffer()
{
    auto* pixels = static_cast<std::uint8_t*>(heap_caps_aligned_alloc(
        16, kFrameBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!pixels) {
        pixels = static_cast<std::uint8_t*>(heap_caps_malloc(kFrameBytes, MALLOC_CAP_8BIT));
    }
    return FrameBuffer(pixels, heap_caps_free);
}

std::optional<A10Waveforms::Mode> waveform_mode(E0470A10AfCfPanel::RefreshMode mode)
{
    using RefreshMode = E0470A10AfCfPanel::RefreshMode;
    switch (mode) {
    case RefreshMode::Du:
        return A10Waveforms::Mode::Du;
    case RefreshMode::Gc16:
        return A10Waveforms::Mode::Gc16;
    case RefreshMode::Gl16:
        return A10Waveforms::Mode::Gl16;
    }
    return std::nullopt;
}

}  // namespace

struct E0470A10AfCfPanel::Scan {
    explicit Scan(const Config& config) noexcept
        : spv_gpio(config.spv_gpio), mode_gpio(config.mode_gpio), frame_layout(config.frame_layout)
    {
    }

    // The RMT symbol and source callback state may be read with the cache off.
    static void* operator new(std::size_t size, const std::nothrow_t&) noexcept
    {
        return heap_caps_malloc(size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }

    static void operator delete(void* ptr) noexcept
    {
        heap_caps_free(ptr);
    }

    esp_err_t configure(const Config& config);
    esp_err_t store_known_frame(const FrameView& frame, bool quantize_target, const Rect* area = nullptr);
    esp_err_t scan_clear();
    esp_err_t scan_raw_source_markers();
    void log_du_timings();
    // First DU pass only. Inspect the packed rows outside the DMA callbacks.
    std::size_t leading_dark_rows = 0;
    bool neutral_tail = false;
    struct PhaseTiming {
        std::int64_t prepare_us;
        std::int64_t encode_us;
        std::int64_t start_us;
        std::int64_t wait_us;
    };
    std::array<PhaseTiming, 74> du_timings{};
    std::size_t du_count = 0;
    std::int64_t transition_frame_us = 0;
    std::int64_t waveform_us = 0;
    std::int64_t save_frame_us = 0;
    esp_err_t finish_update(esp_err_t scan_err);
    // XOE and MODE must already be high.
    esp_err_t scan_phase(const A10Waveforms::Table& table, std::size_t phase);
    esp_err_t wait_for_phase();
    static bool fill_lines(void* context, std::uint8_t* output, std::size_t first_line,
                           std::size_t line_count);
    static bool fill_clear_lines(void* context, std::uint8_t* output, std::size_t first_line,
                                 std::size_t line_count);
    static esp_err_t start_gate(void* context);

    const gpio_num_t spv_gpio;
    const gpio_num_t mode_gpio;
    const FrameLayout frame_layout;
    // False also covers arbitrary images supplied to init().
    bool binary_history_ = false;
    FrameBuffer old_frame_{nullptr, heap_caps_free};
    FrameBuffer transitions_{nullptr, heap_caps_free};
    // The complete encoded waveform phase is prepared before LCDCAM starts.
    FrameBuffer phase_rows_{nullptr, heap_caps_free};
    std::size_t block_bytes_ = 0;
    EpaperSource::ScanWindow window_;
    EpaperSource::SourceLcdcam source;
    CkvRmt ckv;
    bool needs_reinit = false;
};

E0470A10AfCfPanel::E0470A10AfCfPanel() = default;
E0470A10AfCfPanel::~E0470A10AfCfPanel() = default;

esp_err_t E0470A10AfCfPanel::init(const Config& config, const FrameView* known_frame)
{
    if ((scan_ && !scan_->needs_reinit) || power_state_ == PowerState::Active
        || power_state_ == PowerState::ShutdownPending) {
        return ESP_ERR_INVALID_STATE;
    }
    if (config.frame_layout != FrameLayout::Portrait && config.frame_layout != FrameLayout::NativeScanOrder) {
        return ESP_ERR_INVALID_ARG;
    }
    if (known_frame && !EpaperSource::is_valid_frame(*known_frame, config.frame_layout)) {
        return ESP_ERR_INVALID_ARG;
    }

    scan_.reset();
    std::unique_ptr<Scan> scan(new (std::nothrow) Scan(config));
    if (!scan) {
        return ESP_ERR_NO_MEM;
    }
    if (known_frame) {
        ESP_RETURN_ON_ERROR(scan->store_known_frame(*known_frame, false), kTag, "store initial image");
    }
    ESP_RETURN_ON_ERROR(prepare_power(config), kTag, "prepare panel power");
    ESP_RETURN_ON_ERROR(scan->configure(config), kTag, "configure panel scan");
    scan_.swap(scan);
    return ESP_OK;
}

esp_err_t E0470A10AfCfPanel::prepare_power(const Config& config)
{
    const auto& power = config.power;
    if (!power.set_logic_power || power.pmic == nullptr || power.logic_settle_ms == 0
        || !GPIO_IS_VALID_OUTPUT_GPIO(config.xoe_gpio) || !GPIO_IS_VALID_OUTPUT_GPIO(config.mode_gpio)
        || !GPIO_IS_VALID_OUTPUT_GPIO(config.spv_gpio)
        || !GPIO_IS_VALID_OUTPUT_GPIO(power.vcom_enable_gpio)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!power.pmic->is_attached()) {
        return ESP_ERR_INVALID_STATE;
    }

    std::uint64_t signal_mask = 0;
    for (const auto pin : config.data_gpios) {
        if (!GPIO_IS_VALID_OUTPUT_GPIO(pin)) return ESP_ERR_INVALID_ARG;
        signal_mask |= std::uint64_t{1} << pin;
    }
    for (const auto pin : {config.xcl_gpio, config.xstl_gpio, config.xle_gpio,
                           config.xoe_gpio, config.ckv_gpio, config.spv_gpio, config.mode_gpio}) {
        if (!GPIO_IS_VALID_OUTPUT_GPIO(pin)) return ESP_ERR_INVALID_ARG;
        signal_mask |= std::uint64_t{1} << pin;
    }

    // Keep source output and gate scanning disabled as the logic supply rises.
    ESP_RETURN_ON_ERROR(gpio_set_level(config.xoe_gpio, 0), kTag, "set XOE low");
    ESP_RETURN_ON_ERROR(gpio_set_level(config.mode_gpio, 0), kTag, "set MODE low");
    // The SY7696B uses its reset-default automatic VCOM mode.
    ESP_RETURN_ON_ERROR(gpio_set_level(power.vcom_enable_gpio, 0), kTag, "set VCOM_EN low");
    gpio_config_t outputs{};
    outputs.pin_bit_mask = (std::uint64_t{1} << config.xoe_gpio)
                           | (std::uint64_t{1} << config.mode_gpio)
                           | (std::uint64_t{1} << power.vcom_enable_gpio);
    outputs.mode = GPIO_MODE_OUTPUT;
    ESP_RETURN_ON_ERROR(gpio_config(&outputs), kTag, "configure panel power GPIOs");

    power_ = power;
    signal_mask_ = signal_mask;
    ESP_RETURN_ON_ERROR(power.set_logic_power(power.context, true),
                        kTag, "enable panel logic and PMIC input");
    // Round up and leave one tick for the current tick's partial interval.
    vTaskDelay(pdMS_TO_TICKS(power.logic_settle_ms) + 2);

    // The expander and PMIC may retain their state across an MCU reset.
    pmic_ = power.pmic;
    xoe_gpio_ = config.xoe_gpio;
    power_state_ = PowerState::ShutdownPending;
    return power_off();
}

esp_err_t E0470A10AfCfPanel::power_on(int vcom_mv)
{
    if (!scan_ || scan_->needs_reinit || power_state_ != PowerState::Standby) {
        return ESP_ERR_INVALID_STATE;
    }
    ESP_RETURN_ON_ERROR(pmic_->set_vcom_mv(vcom_mv), kTag, "set panel VCOM");

    // A failed write may still have enabled the rails.
    power_state_ = PowerState::ShutdownPending;
    std::uint8_t fault_code = 0;
    auto err = pmic_->enable_rails_and_wait(fault_code);
    if (err == ESP_OK) {
        err = gpio_set_level(xoe_gpio_, 1);
    }
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "Panel power-on failed: %s (PMIC fault 0x%02x)",
                 esp_err_to_name(err), static_cast<unsigned>(fault_code));
        const auto shutdown_err = power_off();
        if (shutdown_err != ESP_OK) {
            ESP_LOGE(kTag, "Panel shutdown after power-on failure: %s", esp_err_to_name(shutdown_err));
        }
        return err;
    }
    power_state_ = PowerState::Active;
    return ESP_OK;
}

esp_err_t E0470A10AfCfPanel::power_off()
{
    if (power_state_ == PowerState::Unprepared) {
        return ESP_ERR_INVALID_STATE;
    }
    if (power_state_ == PowerState::Standby) {
        return ESP_OK;
    }

    power_state_ = PowerState::ShutdownPending;
    ESP_RETURN_ON_ERROR(gpio_set_level(xoe_gpio_, 0), kTag, "set XOE low");
    // A10 Rev. A requires this interval before VPOS and VNEG turn off.
    esp_rom_delay_us(kXoeToDriveOffUs);
    ESP_RETURN_ON_ERROR(pmic_->disable_rails_and_wait(), kTag, "disable panel drive rails");
    power_state_ = PowerState::Standby;
    // Keep serial output out of the waveform and the rail shutdown sequence.
    if (scan_) {
        scan_->log_du_timings();
    }
    return ESP_OK;
}

esp_err_t E0470A10AfCfPanel::shutdown()
{
    if (power_state_ != PowerState::Unprepared) {
        ESP_RETURN_ON_ERROR(power_off(), kTag, "shutdown drive rails");
    }
    scan_.reset();
    if (signal_mask_) {
        // LCDCAM/RMT have released their outputs, but the glass also has
        // ordinary GPIOs (notably SPV, which idles high). Isolate every panel
        // signal with no pull before removing EPD_VDD to avoid back-powering it.
        gpio_config_t isolated{};
        isolated.pin_bit_mask = signal_mask_;
        isolated.mode = GPIO_MODE_DISABLE;
        isolated.pull_up_en = GPIO_PULLUP_DISABLE;
        isolated.pull_down_en = GPIO_PULLDOWN_DISABLE;
        isolated.intr_type = GPIO_INTR_DISABLE;
        ESP_RETURN_ON_ERROR(gpio_config(&isolated), kTag, "isolate panel signals");
    }
    if (power_.set_logic_power) {
        ESP_RETURN_ON_ERROR(power_.set_logic_power(power_.context, false), kTag, "disable panel logic");
    }
    signal_mask_ = 0;
    power_ = {};
    power_state_ = PowerState::Unprepared;
    pmic_ = nullptr;
    return ESP_OK;
}

void E0470A10AfCfPanel::Scan::log_du_timings()
{
    if (du_count == 0) {
        return;
    }
    ESP_LOGD(kTag, "DU phase 1 packed: leading 0x55 rows=%zu/%zu, rest 0x00=%s",
             leading_dark_rows, static_cast<std::size_t>(kGateLineCount), neutral_tail ? "yes" : "no");
    std::int64_t compute_us = 0;
    std::int64_t scan_us = 0;
    for (std::size_t i = 0; i < du_count; ++i) {
        const auto& t = du_timings[i];
        compute_us += t.prepare_us + t.encode_us;
        scan_us += t.start_us + t.wait_us;
        ESP_LOGD(kTag, "DU phase %zu (us) prepare=%" PRId64 " encode=%" PRId64
                       " start=%" PRId64 " wait=%" PRId64,
                 i + 1, t.prepare_us, t.encode_us, t.start_us, t.wait_us);
    }
    ESP_LOGI(kTag, "DU %zu phases (us) compute=%" PRId64 " scan=%" PRId64 " total=%" PRId64,
             du_count, compute_us, scan_us, compute_us + scan_us);
    ESP_LOGI(kTag, "DU transition frame (us) build=%" PRId64 " with_phases=%" PRId64,
             transition_frame_us, transition_frame_us + compute_us + scan_us);
    du_count = 0;
}

esp_err_t E0470A10AfCfPanel::clear_to_white()
{
    if (!scan_ || scan_->needs_reinit || power_state_ != PowerState::Active) {
        return ESP_ERR_INVALID_STATE;
    }

    FrameBuffer white_frame{nullptr, heap_caps_free};
    if (!scan_->old_frame_) {
        white_frame = allocate_frame_buffer();
        if (!white_frame) {
            return ESP_ERR_NO_MEM;
        }
    }

    ESP_RETURN_ON_ERROR(gpio_set_level(scan_->mode_gpio, 1), kTag, "enable gate scanning");
    if (!white_frame) {
        white_frame = std::move(scan_->old_frame_);
    }
    const auto scan_err = scan_->scan_clear();
    ESP_RETURN_ON_ERROR(scan_->finish_update(scan_err), kTag, "clear panel");

    std::memset(white_frame.get(), 0xFF, kFrameBytes);
    scan_->old_frame_ = std::move(white_frame);
    scan_->binary_history_ = true;
    return ESP_OK;
}

esp_err_t E0470A10AfCfPanel::scan_raw_source_markers()
{
    if (!scan_ || scan_->needs_reinit || !scan_->old_frame_ || power_state_ != PowerState::Active) {
        return ESP_ERR_INVALID_STATE;
    }
    // The raw pattern bypasses history tracking and is valid only from white.
    for (std::size_t i = 0; i < kFrameBytes; ++i) {
        if (scan_->old_frame_.get()[i] != 0xFF) {
            return ESP_ERR_INVALID_STATE;
        }
    }
    scan_->old_frame_.reset();
    ESP_RETURN_ON_ERROR(gpio_set_level(scan_->mode_gpio, 1), kTag, "enable gate scanning");
    return scan_->finish_update(scan_->scan_raw_source_markers());
}

esp_err_t E0470A10AfCfPanel::Scan::scan_raw_source_markers()
{
    constexpr std::size_t kBarWidthGates = 24;
    constexpr std::size_t kNeutralBytes = 76;
    struct SourceMarker {
        std::size_t first_gate;
        std::size_t black_offset_bytes;
    };
    // A has one bar with a neutral head. B has two bars with a neutral tail.
    constexpr SourceMarker kMarkers[] = {{128, kNeutralBytes}, {496, 0}, {536, 0}};
    static_assert(kMarkers[2].first_gate + kBarWidthGates <= kGateLineCount);
    const auto& timing = EpaperSource::a10_line_timing();
    const auto black_bytes = timing.payload_bytes - kNeutralBytes;
    const auto bytes = kGateLineCount * timing.dma_line_bytes;
    auto* rows = phase_rows_.get();
    std::memset(rows, 0, bytes);
    for (const auto& marker : kMarkers) {
        for (std::size_t gate = marker.first_gate; gate < marker.first_gate + kBarWidthGates; ++gate) {
            auto* payload = rows + gate * timing.dma_line_bytes + timing.dma_payload_offset_bytes;
            std::memset(payload + marker.black_offset_bytes, 0x55, black_bytes);
        }
    }
    // One dark Gate line marks the middle of the portrait width.
    constexpr std::size_t kCenterGate = kGateLineCount / 2;
    std::memset(rows + kCenterGate * timing.dma_line_bytes + timing.dma_payload_offset_bytes,
                0x55, timing.payload_bytes);

    // TB8_24 DU white-to-black: 18 dark passes followed by two neutral passes.
    for (int pass = 0; pass < kDuDrivePasses + kDuNeutralPasses; ++pass) {
        if (pass == kDuDrivePasses) {
            std::memset(rows, 0, bytes);
        }
        ESP_RETURN_ON_ERROR(source.start(fill_lines, this, start_gate, this), kTag,
                            "start raw Source marker pass");
        ESP_RETURN_ON_ERROR(wait_for_phase(), kTag, "wait for raw Source marker pass");
    }
    return ESP_OK;
}

esp_err_t E0470A10AfCfPanel::refresh(const FrameView& frame, RefreshMode mode,
                                    int temperature_c, const Rect* area)
{
    if (!scan_ || scan_->needs_reinit || power_state_ != PowerState::Active) {
        return ESP_ERR_INVALID_STATE;
    }
    if (area && (!area->width || !area->height
                 || ((area->x | area->y | area->width | area->height) & 1)
                 || area->x + area->width > kPortraitWidthPx
                 || area->y + area->height > kPortraitHeightPx)) {
        return ESP_ERR_INVALID_ARG;
    }
    const auto selected_mode = waveform_mode(mode);
    const auto waveform = selected_mode ? A10Waveforms::select(*selected_mode, temperature_c)
                                        : std::nullopt;
    if (!waveform || !EpaperSource::is_valid_frame(frame, scan_->frame_layout)) {
        return ESP_ERR_INVALID_ARG;
    }
    const auto* old_pixels = scan_->old_frame_.get();
    if (!old_pixels) {
        return ESP_ERR_INVALID_STATE;
    }

    if (!scan_->transitions_) {
        scan_->transitions_.reset(static_cast<std::uint8_t*>(
            heap_caps_aligned_alloc(16, EpaperSource::kTransitionFrameBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)));
        ESP_RETURN_ON_FALSE(scan_->transitions_, ESP_ERR_NO_MEM, kTag, "allocate transition frame");
    }

    const auto transition_begin_us = esp_timer_get_time();
    const auto row_bytes = frame_width_px(scan_->frame_layout) / 2;
    const FrameView old_image{old_pixels, kFrameBytes, row_bytes};
    const bool use_du_target = mode == RefreshMode::Du;
    // Portrait X advances Gate lines. Source pixels run in reverse Y order.
    scan_->window_ = {};
    if (area) {
        auto& window = scan_->window_;
        window.gate_begin = area->x;
        window.gate_end = window.gate_begin + area->width;
        window.source_end = kPortraitHeightPx - area->y;
        window.source_begin = window.source_end - area->height;
    }
    const bool target_is_binary = EpaperSource::build_transition_frame(
        old_image, frame, scan_->frame_layout, use_du_target, scan_->transitions_.get(), scan_->window_);
    scan_->transition_frame_us = esp_timer_get_time() - transition_begin_us;

    ESP_RETURN_ON_ERROR(gpio_set_level(scan_->mode_gpio, 1), kTag, "enable gate scanning");
    scan_->du_count = 0;
    scan_->save_frame_us = 0;
    const auto waveform_begin_us = esp_timer_get_time();
    const auto phases = waveform->phase_count;
    esp_err_t scan_err = ESP_OK;
    for (std::size_t phase = 0; phase < phases && scan_err == ESP_OK; ++phase) {
        scan_err = scan_->scan_phase(*waveform, phase);
        if (scan_err != ESP_OK) {
            ESP_LOGE(kTag, "Refresh phase %zu/%zu failed: %s",
                     phase + 1, phases, esp_err_to_name(scan_err));
        }
    }
    const auto finish_err = scan_->finish_update(scan_err);
    scan_->waveform_us = esp_timer_get_time() - waveform_begin_us;
    ESP_RETURN_ON_ERROR(finish_err, kTag, "refresh panel");
    const auto save_begin_us = esp_timer_get_time();
    const auto save_err = scan_->store_known_frame(frame, use_du_target && !target_is_binary, area);
    scan_->save_frame_us = esp_timer_get_time() - save_begin_us;
    // A partial DU cannot remove unknown gray levels outside its rectangle.
    scan_->binary_history_ = save_err == ESP_OK && use_du_target && (!area || scan_->binary_history_);
    return save_err;
}

esp_err_t E0470A10AfCfPanel::Scan::finish_update(esp_err_t scan_err)
{
    const auto mode_err = gpio_set_level(mode_gpio, 0);
    if (scan_err != ESP_OK || mode_err != ESP_OK) {
        old_frame_.reset();
        needs_reinit = true;
    }
    return scan_err != ESP_OK ? scan_err : mode_err;
}

#if defined(__GNUC__) && !defined(__clang__)
[[gnu::optimize("O3")]]
#endif
esp_err_t E0470A10AfCfPanel::Scan::store_known_frame(const FrameView& frame, bool quantize_target,
                                                        const Rect* area)
{
    if (!old_frame_) {
        old_frame_ = allocate_frame_buffer();
        if (!old_frame_) {
            return ESP_ERR_NO_MEM;
        }
    }

    const auto stride = frame_width_px(frame_layout) / 2;
    std::size_t first_row = 0, first_byte = 0;
    std::size_t height = frame_height_px(frame_layout);
    std::size_t row_bytes = stride;
    if (area) {
        const bool native = frame_layout == FrameLayout::NativeScanOrder;
        first_row = native ? area->x : area->y;
        first_byte = (native ? kPortraitHeightPx - area->y - area->height : area->x) / 2;
        height = native ? area->width : area->height;
        row_bytes = (native ? area->height : area->width) / 2;
    }
    for (std::size_t y = first_row; y < first_row + height; ++y) {
        const auto* src = frame.pixels + y * frame.stride_bytes + first_byte;
        auto* dst = old_frame_.get() + y * stride + first_byte;
        if (quantize_target) {
            std::size_t byte = 0;
            for (; byte + sizeof(std::uint32_t) <= row_bytes; byte += sizeof(std::uint32_t)) {
                std::uint32_t word;
                std::memcpy(&word, src + byte, sizeof(word));
                word = EpaperSource::du_binary_word(word);
                std::memcpy(dst + byte, &word, sizeof(word));
            }
            for (; byte < row_bytes; ++byte) {
                dst[byte] = EpaperSource::du_binary_pair(src[byte]);
            }
        } else {
            std::memcpy(dst, src, row_bytes);
        }
    }
    return ESP_OK;
}

esp_err_t E0470A10AfCfPanel::Scan::configure(const Config& config)
{
    // Drive SPV high only after the panel logic supply is powered.
    ESP_RETURN_ON_ERROR(gpio_set_level(spv_gpio, 1), kTag, "set SPV high");
    gpio_config_t outputs{};
    outputs.pin_bit_mask = std::uint64_t{1} << spv_gpio;
    outputs.mode = GPIO_MODE_OUTPUT;
    ESP_RETURN_ON_ERROR(gpio_config(&outputs), kTag, "configure SPV");

    const std::size_t row_bytes = EpaperSource::a10_line_timing().dma_line_bytes;
    block_bytes_ = row_bytes * kLinesPerBlock;
    // Keep the entire phase in PSRAM, preserving internal SRAM for OS services.
    const std::size_t scan_bytes = kGateLineCount * row_bytes;
    phase_rows_.reset(static_cast<std::uint8_t*>(
        heap_caps_calloc(1, scan_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)));
    ESP_RETURN_ON_FALSE(phase_rows_, ESP_ERR_NO_MEM, kTag,
                        "Allocate %zu-byte scan buffer", scan_bytes);
    ESP_RETURN_ON_ERROR(ckv.configure(config.ckv_gpio), kTag, "configure CKV");
    if (g_measure_ckv_start) {
        ESP_RETURN_ON_ERROR(ckv.measure_start(config.ckv_gpio, kGatePulseCount), kTag,
                            "measure CKV start in standby");
    }
    return source.configure(config);
}

esp_err_t E0470A10AfCfPanel::Scan::scan_phase(const A10Waveforms::Table& table, std::size_t phase)
{
    if (needs_reinit) {
        return ESP_ERR_INVALID_STATE;
    }
    const auto begin = esp_timer_get_time();
    EpaperSource::PhaseLineEncoder encoder;
    ESP_RETURN_ON_ERROR(encoder.prepare(transitions_.get(), table, phase, window_, binary_history_), kTag,
                        "prepare line encoder");
    const auto& timing = EpaperSource::a10_line_timing();
    auto* payload = phase_rows_.get() + timing.dma_payload_offset_bytes;
    const auto prepared = esp_timer_get_time();
    for (std::size_t line = 0; line < kGateLineCount; line += kLinesPerBlock) {
        // Read the transition frame before LCDCAM starts.
        encoder.encode_block(line, payload + line * timing.dma_line_bytes, timing.dma_line_bytes);
    }

    const auto encoded = esp_timer_get_time();
    ESP_RETURN_ON_ERROR(source.start(fill_lines, this, start_gate, this), kTag, "start refresh phase");
    const auto started = esp_timer_get_time();
    const auto err = wait_for_phase();
    const auto finished = esp_timer_get_time();
    if (err == ESP_OK && table.mode == A10Waveforms::Mode::Du && phase < du_timings.size()) {
        du_timings[phase] = {prepared - begin, encoded - prepared, started - encoded, finished - started};
        du_count = phase + 1;
        if (phase == 0) {
            leading_dark_rows = 0;
            neutral_tail = true;
            for (std::size_t row = 0; row < kGateLineCount; ++row) {
                const auto* data = payload + row * timing.dma_line_bytes;
                const bool dark = row == leading_dark_rows && data[0] == 0x55;
                for (std::size_t i = 0; i < timing.payload_bytes; ++i) {
                    if (data[i] != (dark ? 0x55 : 0x00)) {
                        neutral_tail = false;
                        break;
                    }
                }
                if (!neutral_tail) {
                    break;
                }
                if (dark) {
                    ++leading_dark_rows;
                }
            }
        }
    }
    return err;
}

esp_err_t E0470A10AfCfPanel::Scan::scan_clear()
{
    const auto& timing = EpaperSource::a10_line_timing();
    // The clear waveform uses the same four rows throughout the entire phase.
    auto* block = phase_rows_.get();
    std::memset(block, 0, block_bytes_);
    for (int cycle = 0; cycle < kClearCycleCount; ++cycle) {
        for (const auto& stage : kClearStages) {
            for (std::size_t line = 0; line < kLinesPerBlock; ++line) {
                auto* payload = block + line * timing.dma_line_bytes + timing.dma_payload_offset_bytes;
                std::memset(payload, stage.drive_byte, timing.payload_bytes);
            }
            for (int phase = 0; phase < stage.phase_count; ++phase) {
                ESP_RETURN_ON_ERROR(source.start(fill_clear_lines, this, start_gate, this),
                                    kTag, "start clear phase");
                ESP_RETURN_ON_ERROR(wait_for_phase(), kTag, "wait for clear phase");
            }
        }
    }
    return ESP_OK;
}

esp_err_t E0470A10AfCfPanel::Scan::wait_for_phase()
{
    const auto source_err = source.wait(kPhaseTimeoutMs);
    const auto gate_err = ckv.wait(kPhaseTimeoutMs);
    needs_reinit = source_err != ESP_OK || gate_err != ESP_OK;
    return source_err != ESP_OK ? source_err : gate_err;
}

bool E0470A10AfCfPanel::Scan::fill_lines(void* context, std::uint8_t* output,
                                       std::size_t first_line, std::size_t line_count)
{
    auto& scan = *static_cast<Scan*>(context);
    if (line_count != kLinesPerBlock || first_line % kLinesPerBlock != 0
        || first_line > kGateLineCount - kLinesPerBlock) {
        return false;
    }

    const auto offset = (first_line / kLinesPerBlock) * scan.block_bytes_;
    std::memcpy(output, scan.phase_rows_.get() + offset, scan.block_bytes_);
    return true;
}

bool E0470A10AfCfPanel::Scan::fill_clear_lines(void* context, std::uint8_t* output,
                                             std::size_t, std::size_t line_count)
{
    auto& scan = *static_cast<Scan*>(context);
    if (line_count != kLinesPerBlock) {
        return false;
    }
    std::memcpy(output, scan.phase_rows_.get(), scan.block_bytes_);
    return true;
}

esp_err_t E0470A10AfCfPanel::Scan::start_gate(void* context)
{
    auto& scan = *static_cast<Scan*>(context);
    const auto line_period_us = EpaperSource::a10_line_timing().line_period_us;
    const auto gate_start_lines = g_extend_gate_start ? 2u : 1u;

    // Follow the vendor startup sequence with SPV low before the first CKV edge.
    ESP_RETURN_ON_ERROR(gpio_set_level(scan.spv_gpio, 0), kTag, "set SPV low");
    const auto ckv_err = scan.ckv.start(kGatePulseCount);
    if (ckv_err == ESP_OK) {
        esp_rom_delay_us(line_period_us);
    }
    const auto spv_err = gpio_set_level(scan.spv_gpio, 1);
    ESP_RETURN_ON_ERROR(ckv_err, kTag, "start CKV");
    ESP_RETURN_ON_ERROR(spv_err, kTag, "set SPV high");

    // IDF waits another 1 us after the GDMA wrapper returns, before starting LCDCAM.
    constexpr std::uint32_t kIdfLcdStartDelayUs = 1;
    esp_rom_delay_us(gate_start_lines * line_period_us + CkvRmt::kHighTimeUs - kIdfLcdStartDelayUs);
    return ESP_OK;
}
