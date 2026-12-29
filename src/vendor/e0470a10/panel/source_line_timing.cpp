#include "source_line_timing.hpp"

#include "e0470a10_af_cf_panel.hpp"

namespace EpaperSource {
namespace {

constexpr auto kA10SourcePixels = E0470A10AfCfPanel::kPortraitHeightPx;
constexpr auto kA10BusWidthBits =
    static_cast<std::uint8_t>(E0470A10AfCfPanel::Config{}.data_gpios.size());
constexpr std::uint8_t kA10XclMHz = 20;
// Set false to move the leading dummy clock into the front porch.
constexpr bool kEnableLeadingDummy = false;
// Use 8 for the 24 us tail-blanking comparison.
constexpr std::uint16_t kExtraTailUs = 0;

// Initial connector check based on the vendor's 40-pin S3 EPDiy example.
// The example maps PCLK to XCL, HSYNC to XLE, and active-low DE to XSTL.
// At 20 MHz, XLE high and the gap between the falling edges of XLE and
// XSTL are both nominally 150 ns. A10 Rev. A specifies 300 ns and 800 ns
// minima, respectively (PDF pp. 10–12).
constexpr LineConfig kA10LineConfig{
    kA10SourcePixels,
    kA10BusWidthBits,
    kA10XclMHz,
    1,   // XLE starts one clock into the row.
    3,   // XLE high clocks.
    3,   // XLE falling to DE active.
    kEnableLeadingDummy ? 1u : 0u,
    kExtraTailUs,
};

constexpr auto kA10LineTiming = calculate_line_timing(kA10LineConfig);
static_assert(kA10LineTiming.has_value());
static_assert(kA10LineTiming->payload_bytes == 304);
static_assert(kA10LineTiming->dma_payload_offset_bytes == (kEnableLeadingDummy ? 1u : 0u));
static_assert(kA10LineTiming->dma_line_bytes == (kEnableLeadingDummy ? 305u : 304u));
static_assert(kA10LineTiming->lcdcam.back_porch_cycles == 4);
// A10 Rev. A calls for 10 XCL clocks between the last data sample and
// the next XLE. The front porch covers only this line's trailing blanking.
// Count the actual edges through the next line's XLE at the connector.
static_assert(kA10LineTiming->lcdcam.front_porch_cycles
              == (kEnableLeadingDummy ? 8u : 9u) + kExtraTailUs * kA10XclMHz);
static_assert(kA10LineTiming->line_cycles == 320 + kExtraTailUs * kA10XclMHz);
static_assert(kA10LineTiming->line_period_us == 16 + kExtraTailUs);

}  // namespace

const LineTiming& a10_line_timing()
{
    return *kA10LineTiming;
}

}  // namespace EpaperSource
