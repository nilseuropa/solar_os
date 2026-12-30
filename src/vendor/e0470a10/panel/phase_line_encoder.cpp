#include "phase_line_encoder.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <memory>

#include "source_line_timing.hpp"

#ifdef ESP_PLATFORM
#include "soc/soc_caps.h"
#include "sdkconfig.h"
#endif

#if CONFIG_IDF_TARGET_ESP32S31 && SOC_CPU_HAS_PIE && !defined(__clang__)
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

extern "C" void a10_transition_pie(const std::uint8_t* old, const std::uint8_t* target,
                                   std::uint8_t* out, std::size_t blocks, unsigned du,
                                   std::uint32_t* scratch, unsigned order);
#define A10_USE_PIE 1
#endif

namespace EpaperSource {
namespace {

constexpr std::size_t kSourcePixels = E0470A10AfCfPanel::kPortraitHeightPx;
constexpr std::size_t kPixelsPerByte = 4;
constexpr std::size_t kSourceLineBytes = kSourcePixels / kPixelsPerByte;
static_assert(kSourcePixels % kPixelsPerByte == 0);
static_assert(kLinesPerBuffer == 4);
static_assert(kPixelsPerByte == sizeof(std::uint32_t));
static_assert(std::endian::native == std::endian::little);

constexpr std::uint8_t first_transition(std::uint8_t old_pair, std::uint8_t target_pair)
{
    return (target_pair & 0xf0) | (old_pair >> 4);
}

constexpr std::uint8_t second_transition(std::uint8_t old_pair, std::uint8_t target_pair)
{
    return ((target_pair & 0x0f) << 4) | (old_pair & 0x0f);
}

#ifdef A10_USE_PIE
bool build_pie(const std::uint8_t* old, const std::uint8_t* target, std::uint8_t* out,
               std::size_t blocks, bool du, unsigned order)
{
    alignas(16) std::uint32_t changes[4];
    std::fill_n(changes, 4, 0x0f0f0f0fu);
    a10_transition_pie(old, target, out, blocks, du, changes, order);
    return (changes[0] | changes[1] | changes[2] | changes[3]) == 0;
}

// Check lane order, pointer increments and DU reduction before the first frame.
bool check_pie(unsigned order)
{
    alignas(16) std::uint8_t old[32], target[32], out[64]{};
    for (unsigned test = 0; test < 3; ++test) {
        const bool du = test != 0;
        for (unsigned i = 0; i < 32; ++i) {
            old[i] = static_cast<std::uint8_t>(i * 37);
            target[i] = static_cast<std::uint8_t>(i * 53);
            if (du) target[i] = du_binary_pair(target[i]);
        }
        if (test == 2) target[1] = 0x78;
        std::fill_n(out, 64, 0xa5);
        const bool unchanged = build_pie(old, target, out, 2, du, order);
        for (unsigned i = 0; i < 32; ++i) {
            const auto pair = du ? du_binary_pair(target[i]) : target[i];
            const unsigned first = first_transition(old[i], pair);
            const unsigned second = second_transition(old[i], pair);
            if (out[2 * i] != first || out[2 * i + 1] != second) {
                ESP_LOGW("a10_panel", "PIE order=%u test=%u pair=%u old=%02x target=%02x "
                         "expected=%02x%02x got=%02x%02x", order, test, i, unsigned(old[i]),
                         unsigned(target[i]), first, second, unsigned(out[2 * i]), unsigned(out[2 * i + 1]));
                return false;
            }
        }
        if (unchanged != (test != 2)) {
            ESP_LOGW("a10_panel", "PIE order=%u test=%u unchanged=%d expected=%d",
                     order, test, unchanged, test != 2);
            return false;
        }
    }
    return true;
}

constexpr unsigned kNoPieOrder = 4;

unsigned pie_order()
{
    static const unsigned selected = [] {
        for (unsigned order = 0; order < kNoPieOrder; ++order) {
            if (check_pie(order)) {
                ESP_LOGI("a10_panel", "Transition CPU1 self-test=PASS backend=PIE order=%u", order);
                return order;
            }
        }
        ESP_LOGW("a10_panel", "Transition CPU1 self-test=FAIL backend=SWAR");
        return kNoPieOrder;
    }();
    return selected;
}
#endif

// Interleave the low two bytes of each word as first0, second0, first1, second1.
constexpr std::uint32_t interleave_pairs(std::uint32_t first, std::uint32_t second)
{
    return (first & 0xffu) | ((second & 0xffu) << 8)
           | ((first & 0xff00u) << 8) | ((second & 0xff00u) << 16);
}

template <bool UseDuTarget>
#if defined(__GNUC__) && !defined(__clang__)
[[gnu::optimize("O3")]]
#endif
bool build_transitions(const E0470A10AfCfPanel::FrameView& old_frame,
                       const E0470A10AfCfPanel::FrameView& target_frame,
                       E0470A10AfCfPanel::FrameLayout layout,
                       std::uint8_t* out_transitions, ScanWindow window)
{
    std::uint32_t quantization_changes = 0;
    if (layout == E0470A10AfCfPanel::FrameLayout::NativeScanOrder) {
#ifdef A10_USE_PIE
        static_assert(kSourcePixels % 32 == 0);
        const auto bases = reinterpret_cast<std::uintptr_t>(old_frame.pixels)
                           | reinterpret_cast<std::uintptr_t>(target_frame.pixels)
                           | reinterpret_cast<std::uintptr_t>(out_transitions);
        const bool aligned = (bases & 15u) == 0 && old_frame.stride_bytes == kSourcePixels / 2
                             && target_frame.stride_bytes == kSourcePixels / 2;
        const unsigned order = aligned && xPortGetCoreID() == 1 ? pie_order() : kNoPieOrder;
        if (order != kNoPieOrder && window.source_begin == 0 && window.source_end == kSourcePixels) {
            const auto offset = window.gate_begin * kSourcePixels;
            return build_pie(old_frame.pixels + offset / 2, target_frame.pixels + offset / 2,
                             out_transitions + offset, (window.gate_end - window.gate_begin) * kSourcePixels / 32,
                             UseDuTarget, order);
        }
#endif
        const auto end = window.source_end / 2;
        for (std::size_t gate = window.gate_begin; gate < window.gate_end; ++gate) {
            const auto* old_row = old_frame.pixels + gate * old_frame.stride_bytes;
            const auto* target_row = target_frame.pixels + gate * target_frame.stride_bytes;
            auto* out = out_transitions + gate * kSourcePixels;
            // Never round a partial window outwards. Process only complete
            // aligned vectors, with scalar pixel pairs at the edges.
            auto byte = window.source_begin / 2;
            const auto scalar_pair = [&](std::size_t pos) {
                const auto raw = target_row[pos];
                const auto target = UseDuTarget ? du_binary_pair(raw) : raw;
                if constexpr (UseDuTarget) quantization_changes |= raw ^ target;
                out[2 * pos] = first_transition(old_row[pos], target);
                out[2 * pos + 1] = second_transition(old_row[pos], target);
            };
#ifdef A10_USE_PIE
            if (order != kNoPieOrder) {
                while (byte < end && byte % 16) scalar_pair(byte++);
                const auto blocks = (end - byte) / 16;
                if (blocks) {
                    const bool unchanged = build_pie(old_row + byte, target_row + byte, out + 2 * byte,
                                                     blocks, UseDuTarget, order);
                    quantization_changes |= !unchanged;
                    byte += blocks * 16;
                }
            }
#endif
            const auto addresses = reinterpret_cast<std::uintptr_t>(old_row)
                                   | reinterpret_cast<std::uintptr_t>(target_row)
                                   | reinterpret_cast<std::uintptr_t>(out);
            if ((addresses & 3u) == 0) {
                const auto* old_words = std::assume_aligned<4>(old_row);
                const auto* target_words = std::assume_aligned<4>(target_row);
                auto* dst = std::assume_aligned<4>(out);
                while (byte < end && byte % 4) scalar_pair(byte++);
                for (; byte + 4 <= end; byte += 4) {
                    std::uint32_t old, raw;
                    std::memcpy(&old, old_words + byte, sizeof(old));
                    std::memcpy(&raw, target_words + byte, sizeof(raw));
                    const auto target = UseDuTarget ? du_binary_word(raw) : raw;
                    if constexpr (UseDuTarget) {
                        quantization_changes |= raw ^ target;
                    }
                    // Each byte lane holds two pixels. Keep shifts inside the lane.
                    const auto first = (target & 0xf0f0f0f0u) | ((old >> 4) & 0x0f0f0f0fu);
                    const auto second = ((target & 0x0f0f0f0fu) << 4) | (old & 0x0f0f0f0fu);
                    const auto lo = interleave_pairs(first, second);
                    const auto hi = interleave_pairs(first >> 16, second >> 16);
                    std::memcpy(dst + 2 * byte, &lo, sizeof(lo));
                    std::memcpy(dst + 2 * byte + 4, &hi, sizeof(hi));
                }
            }
            while (byte < end) scalar_pair(byte++);
        }
    } else {
        constexpr std::size_t kTileSize = 32;
        static_assert(E0470A10AfCfPanel::kPortraitWidthPx % 2 == 0);
        static_assert(kSourcePixels % kTileSize == 0);
        alignas(std::uint32_t) std::uint8_t tile[kTileSize][kTileSize];
        // Native (source, gate) maps to portrait (gate, height - 1 - source).
        // Transpose in internal RAM to read neighboring pixels and write contiguous
        // scan-line segments to PSRAM.
        for (std::size_t source = window.source_begin; source < window.source_end; source += kTileSize) {
            const auto count = std::min(kTileSize, window.source_end - source);
            for (std::size_t gate = window.gate_begin; gate < window.gate_end; gate += kTileSize) {
                const auto gate_count = std::min<std::size_t>(kTileSize, window.gate_end - gate);
                for (std::size_t x = 0; x < count; ++x) {
                    const auto y = kSourcePixels - 1 - source - x;
                    const auto* old_row = old_frame.pixels + y * old_frame.stride_bytes + gate / 2;
                    const auto* target_row = target_frame.pixels + y * target_frame.stride_bytes + gate / 2;
                    for (std::size_t pair = 0; pair < gate_count / 2; ++pair) {
                        const auto old_pair = old_row[pair];
                        const auto raw_target = target_row[pair];
                        const auto target_pair = UseDuTarget ? du_binary_pair(raw_target) : raw_target;
                        if constexpr (UseDuTarget) {
                            quantization_changes |= raw_target ^ target_pair;
                        }
                        tile[2 * pair][x] = first_transition(old_pair, target_pair);
                        tile[2 * pair + 1][x] = second_transition(old_pair, target_pair);
                    }
                }
                for (std::size_t line = 0; line < gate_count; ++line) {
                    auto* out = out_transitions + (gate + line) * kSourcePixels + source;
                    std::memcpy(out, tile[line], count);
                }
            }
        }
    }
    return quantization_changes == 0;
}

}  // namespace

bool is_valid_frame(const E0470A10AfCfPanel::FrameView& frame, E0470A10AfCfPanel::FrameLayout layout)
{
    const auto row_bytes = E0470A10AfCfPanel::frame_width_px(layout) / 2;
    const auto height = E0470A10AfCfPanel::frame_height_px(layout);
    return frame.pixels && frame.stride_bytes >= row_bytes && frame.size_bytes >= row_bytes
           && height - 1 <= (frame.size_bytes - row_bytes) / frame.stride_bytes;
}

bool build_transition_frame(const E0470A10AfCfPanel::FrameView& old_frame,
                            const E0470A10AfCfPanel::FrameView& target_frame,
                            E0470A10AfCfPanel::FrameLayout layout, bool use_du_target,
                            std::uint8_t* out_transitions, ScanWindow window)
{
    if (use_du_target) {
        return build_transitions<true>(old_frame, target_frame, layout, out_transitions, window);
    }
    return build_transitions<false>(old_frame, target_frame, layout, out_transitions, window);
}

esp_err_t PhaseLineEncoder::prepare(const std::uint8_t* transitions,
                                   const A10Waveforms::Table& table, std::size_t phase, ScanWindow window,
                                   bool binary_history)
{
    if (!transitions || reinterpret_cast<std::uintptr_t>(transitions) % alignof(std::uint32_t) != 0
        || phase >= table.phase_count) {
        return ESP_ERR_INVALID_ARG;
    }

    packing_ = Packing::Lookup;
    if (binary_history && table.mode == A10Waveforms::Mode::Du
        && table.drive_code(phase, 0, 0) == 0 && table.drive_code(phase, 15, 15) == 0) {
        const auto lighten = table.drive_code(phase, 0, 15);
        const auto darken = table.drive_code(phase, 15, 0);
        if (lighten == 2 && darken == 1) packing_ = Packing::BinaryDu;
        if (lighten == 0 && darken == 0) packing_ = Packing::Neutral;
    }

    for (std::size_t transition = 0; transition < lookup_[0].size(); ++transition) {
        const auto code = table.drive_code(phase, transition & 0x0f, transition >> 4);
        for (std::size_t pixel = 0; pixel < kPixelsPerByte; ++pixel) {
            // D7:D6 carry the first code with S31's straight data-lane mapping.
            lookup_[pixel][transition] = code << (6 - 2 * pixel);
        }
    }
    window_ = window;
    transitions_ = transitions;
    return ESP_OK;
}

// This loop determines whether the producer can keep up with DMA in debug builds.
#if defined(__GNUC__) && !defined(__clang__)
[[gnu::optimize("O3")]]
#endif
void PhaseLineEncoder::encode_block(std::size_t first_line, std::uint8_t* out_payload,
                                    std::size_t line_stride_bytes) const
{
    const auto* first_codes = lookup_[0].data();
    const auto* second_codes = lookup_[1].data();
    const auto* third_codes = lookup_[2].data();
    const auto* fourth_codes = lookup_[3].data();
    for (std::size_t line = 0; line < kLinesPerBuffer; ++line) {
        auto* out = out_payload + line * line_stride_bytes;
        const auto gate = first_line + line;
        if (packing_ == Packing::Neutral || gate < window_.gate_begin || gate >= window_.gate_end) {
            std::memset(out, neutral_byte_, kSourceLineBytes);
            continue;
        }
        const auto* transitions = std::assume_aligned<alignof(std::uint32_t)>(
            transitions_ + (first_line + line) * kSourcePixels);
        const auto begin = window_.source_begin;
        const auto end = window_.source_end;
        // Each output byte holds four pixels, but a Rect can start or end
        // halfway through a byte. Never read stale indices outside the window.
        if (begin != 0 || end != kSourcePixels) {
            std::memset(out, neutral_byte_, kSourceLineBytes);
            if (begin % 4) {
                out[begin / 4] = (neutral_byte_ & 0xf0u) | third_codes[transitions[begin]]
                                 | fourth_codes[transitions[begin + 1]];
            }
            if (end % 4) {
                out[end / 4] = first_codes[transitions[end - 2]] | second_codes[transitions[end - 1]]
                               | (neutral_byte_ & 0x0fu);
            }
        }
        if (packing_ == Packing::BinaryDu) {
            for (std::size_t byte = (begin + 3) / 4; byte < end / 4; ++byte) {
                std::uint32_t group;
                std::memcpy(&group, transitions + byte * kPixelsPerByte, sizeof(group));
                // Each byte has two binary nibbles (target:old). AND-NOT selects
                // the direction, then pack the four 2-bit lanes MSB first.
                const auto target = group >> 4;
                const auto darken = (group & ~target) & 0x01010101u;
                const auto lighten = (target & ~group) & 0x02020202u;
                out[byte] = ((darken | lighten) * 0x40100401u) >> 24;
            }
            continue;
        }
        for (std::size_t byte = (begin + 3) / 4; byte < end / 4; ++byte) {
            // Load four adjacent indices together without aliasing the byte buffer.
            std::uint32_t group;
            std::memcpy(&group, transitions + byte * kPixelsPerByte, sizeof(group));
            out[byte] = first_codes[group & 0xff] | second_codes[(group >> 8) & 0xff]
                      | third_codes[(group >> 16) & 0xff] | fourth_codes[group >> 24];
        }
    }
}

}  // namespace EpaperSource
