#ifndef SY7696B_STATUS_HPP
#define SY7696B_STATUS_HPP

#include <cstdint>

// Register decoding for the SY7696B, kept free of ESP-IDF headers so it can be
// checked on the host. Bit positions follow datasheet Rev. 1.0, pages 14-19.
namespace Sy7696bStatus {

struct Status {
    bool is_on;               // Operation Mode Control 0x00 bit 7: rails enabled
    std::uint8_t fault_code;  // Fault Flag 0x07 bits 4:1, latched until re-toggled
    bool is_power_good;       // Fault Flag 0x07 bit 0: VEE, VNEG, VPOS, VDDH in regulation
    std::uint8_t raw_fault_flag;  // Complete Fault Flag register 0x07 for diagnostics
};

constexpr std::uint8_t kFaultCodeMask = 0x1E;
constexpr std::uint8_t kFaultCodeShift = 1;
constexpr std::uint8_t kOnOffMask = 0x80;
constexpr std::uint8_t kPowerGoodMask = 0x01;

constexpr Status decode_status(std::uint8_t operation_mode, std::uint8_t fault_flag)
{
    return Status{
        (operation_mode & kOnOffMask) != 0,
        static_cast<std::uint8_t>((fault_flag & kFaultCodeMask) >> kFaultCodeShift),
        (fault_flag & kPowerGoodMask) != 0,
        fault_flag,
    };
}

}  // namespace Sy7696bStatus

#endif
