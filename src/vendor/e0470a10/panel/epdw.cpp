#include "epdw.hpp"

#include <cstring>

namespace A10Waveforms {
namespace {

extern const std::uint8_t blob[] asm("_binary_E0470_epdw_bin_start");
extern const std::uint8_t end_blob[] asm("_binary_E0470_epdw_bin_end");

std::uint16_t read16(std::size_t offset)
{
    return blob[offset] | (blob[offset + 1] << 8);
}

std::uint32_t read32(std::size_t offset)
{
    return read16(offset) | (static_cast<std::uint32_t>(read16(offset + 2)) << 16);
}

}  // namespace

std::optional<Table> select(Mode mode, int temperature_c)
{
    // E0470 EPDW v1 has 14 temperature intervals and three mode rows.
    const auto size = static_cast<std::size_t>(end_blob - blob);
    if (size < 480 || std::memcmp(blob, "EPDW", 4) != 0 || read16(4) != 1
        || read16(6) != 40 || blob[8] != 3 || blob[9] != 14 || read16(10) != 64
        || read32(12) != 40 || read32(16) != 96 || read32(20) != 144
        || read32(24) != 480 || read32(28) != size) {
        return std::nullopt;
    }

    std::size_t band = 0;
    while (band < 13 && temperature_c >= static_cast<std::int16_t>(read16(40 + band * 4 + 2))) {
        ++band;
    }
    for (std::size_t row = 0; row < 3; ++row) {
        if (blob[96 + row * 16] != static_cast<std::uint8_t>(mode)) {
            continue;
        }
        const auto entry = 144 + (row * 14 + band) * 8;
        const auto offset = read32(entry);
        const auto count = read16(entry + 4);
        if (offset < 480 || offset > size || count == 0 || count > (size - offset) / 64) {
            return std::nullopt;
        }
        return Table{mode, blob + offset, count};
    }
    return std::nullopt;
}

}  // namespace A10Waveforms
