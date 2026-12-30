#ifndef E0470A10_SOURCE_LINE_TIMING_HPP
#define E0470A10_SOURCE_LINE_TIMING_HPP

#include <cstddef>
#include <cstdint>
#include <optional>

namespace EpaperSource {

inline constexpr std::size_t kLinesPerBuffer = 4;

struct LineConfig {
    std::uint16_t source_pixel_count;
    std::uint8_t bus_width_bits;
    std::uint8_t xcl_mhz;
    std::uint16_t xle_start_cycles;
    std::uint16_t xle_high_cycles;
    std::uint16_t xle_to_data_window_cycles;  // XLE falling edge to DE active.
    std::uint16_t leading_dummy_cycles;
    std::uint16_t extra_tail_us = 0;
};

struct LcdcamLineConfig {
    std::uint32_t xcl_hz;
    std::uint8_t bus_width_bits;
    std::uint32_t xle_start_cycles;
    std::uint32_t xle_high_cycles;
    std::uint32_t back_porch_cycles;
    std::uint32_t active_cycles;
    std::uint32_t front_porch_cycles;
};

struct LineTiming {
    LcdcamLineConfig lcdcam;
    std::uint32_t line_cycles;
    std::uint32_t line_period_us;
    std::uint32_t payload_bytes;
    std::uint32_t dma_payload_offset_bytes;
    std::uint32_t dma_line_bytes;
};

// The payload contains two-bit drive codes. Each DMA line begins with any
// dummy bytes, then carries one complete clock word at a time.
constexpr std::optional<LineTiming> calculate_line_timing(const LineConfig& config)
{
    if ((config.bus_width_bits != 8 && config.bus_width_bits != 16)
        || config.xcl_mhz == 0 || config.source_pixel_count == 0 || config.xle_high_cycles == 0) {
        return std::nullopt;
    }

    constexpr std::uint32_t kDriveCodeBits = 2;
    constexpr std::uint32_t kBitsPerByte = 8;
    constexpr std::uint32_t kHzPerMHz = 1'000'000;
    const std::uint32_t pixels_per_clock = config.bus_width_bits / kDriveCodeBits;
    if (config.source_pixel_count % pixels_per_clock != 0) {
        return std::nullopt;
    }

    const std::uint32_t xcl_mhz = config.xcl_mhz;
    const std::uint32_t bytes_per_clock = config.bus_width_bits / kBitsPerByte;
    const std::uint32_t data_cycles = config.source_pixel_count / pixels_per_clock;
    const std::uint32_t payload_bytes = data_cycles * bytes_per_clock;
    const std::uint32_t active_cycles = data_cycles + config.leading_dummy_cycles;
    // DE starts after the XLE offset, the high pulse and the falling-edge gap.
    const std::uint32_t back_porch_cycles = config.xle_start_cycles + config.xle_to_data_window_cycles;
    const std::uint32_t cycles_before_tail = config.xle_high_cycles + back_porch_cycles + active_cycles;

    // The vendor's epd_lcd_set_pixel_clock_MHz() uses the payload byte count
    // even on a 16-bit bus. It rounds the nominal budget up to whole
    // microseconds with (clocks - 1) / MHz + 1. Our programmed XLE width
    // is already one clock below the vendor's nominal width.
    const std::uint32_t period_budget = payload_bytes + config.xle_high_cycles + back_porch_cycles;
    const std::uint32_t line_period_us = period_budget / xcl_mhz + 1 + config.extra_tail_us;
    const std::uint32_t line_cycles = line_period_us * xcl_mhz;
    if (line_cycles < cycles_before_tail) {
        return std::nullopt;
    }

    return LineTiming{
        LcdcamLineConfig{
            xcl_mhz * kHzPerMHz,
            config.bus_width_bits,
            config.xle_start_cycles,
            config.xle_high_cycles,
            back_porch_cycles,
            active_cycles,
            line_cycles - cycles_before_tail,
        },
        line_cycles,
        line_period_us,
        payload_bytes,
        config.leading_dummy_cycles * bytes_per_clock,
        active_cycles * bytes_per_clock,
    };
}

// Returns the A10 horizontal LCDCAM configuration and matching line layout.
const LineTiming& a10_line_timing();

}  // namespace EpaperSource

#endif
