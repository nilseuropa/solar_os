#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

namespace A10Waveforms {

enum class Mode : std::uint8_t { Du = 1, Gc16 = 2, Gl16 = 5 };

struct Table {
    Mode mode;
    const std::uint8_t* data;
    std::size_t phase_count;

    // The encoder supplies a valid phase and two four-bit gray levels.
    std::uint8_t drive_code(std::size_t phase, unsigned from, unsigned to) const
    {
        const auto packed = data[phase * 64 + to * 4 + from / 4];
        return (packed >> (6 - 2 * (from % 4))) & 3;
    }
};

// The returned view references immutable firmware data for its entire lifetime.
std::optional<Table> select(Mode mode, int temperature_c);

}  // namespace A10Waveforms
