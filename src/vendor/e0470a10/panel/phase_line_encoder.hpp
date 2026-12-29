#ifndef E0470A10_PHASE_LINE_ENCODER_HPP
#define E0470A10_PHASE_LINE_ENCODER_HPP

#include <array>
#include <cstddef>
#include <cstdint>

#include "e0470a10_af_cf_panel.hpp"
#include "epdw.hpp"

namespace EpaperSource {

inline constexpr std::size_t kTransitionFrameBytes =
    E0470A10AfCfPanel::kFrameWidthPx * E0470A10AfCfPanel::kFrameHeightPx;

bool is_valid_frame(const E0470A10AfCfPanel::FrameView& frame, E0470A10AfCfPanel::FrameLayout layout);

// Expand the high bit of each gray nibble to either black (0) or white (15).
constexpr std::uint32_t du_binary_word(std::uint32_t pixels)
{
    return ((pixels >> 3) & 0x11111111u) * 0x0fu;
}

constexpr std::uint8_t du_binary_pair(std::uint8_t pixels)
{
    return static_cast<std::uint8_t>(du_binary_word(pixels));
}

// Half-open native bounds. The panel validates even portrait coordinates.
struct ScanWindow {
    std::size_t gate_begin = 0, gate_end = E0470A10AfCfPanel::kPortraitWidthPx;
    std::size_t source_begin = 0, source_end = E0470A10AfCfPanel::kPortraitHeightPx;
};

// Both frames must be valid. The output has one byte per pixel in native
// scan order, with the target gray in the high nibble and the old gray below.
// Only pixels in window are initialized. Pass the same window to prepare().
// In DU, quantize the target and return whether it was already black and white.
bool build_transition_frame(const E0470A10AfCfPanel::FrameView& old_frame,
                            const E0470A10AfCfPanel::FrameView& target_frame,
                            E0470A10AfCfPanel::FrameLayout layout, bool use_du_target,
                            std::uint8_t* out_transitions, ScanWindow window);

// Packs a phase from a 32-bit aligned transition frame. Keep the frame
// valid until all blocks in the phase have been produced.
class PhaseLineEncoder {
public:
    esp_err_t prepare(const std::uint8_t* transitions,
                      const A10Waveforms::Table& table, std::size_t phase, ScanWindow window,
                      bool binary_history);
    // first_line is a four-line boundary. out_payload points past the first
    // line's DMA padding. line_stride_bytes includes the padding.
    void encode_block(std::size_t first_line, std::uint8_t* out_payload,
                      std::size_t line_stride_bytes) const;
    bool uses_lookup() const { return packing_ == Packing::Lookup; }

private:
    std::array<std::array<std::uint8_t, 256>, 4> lookup_;
    enum class Packing { Lookup, BinaryDu, Neutral };
    Packing packing_ = Packing::Lookup;
    ScanWindow window_;
    // A black-to-black transition can drive pixels. Mask all four lanes explicitly.
    static constexpr std::uint8_t neutral_byte_ = 0;
    const std::uint8_t* transitions_ = nullptr;
};

}  // namespace EpaperSource

#endif
