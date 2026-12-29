#ifndef E0470A10_CKV_RMT_HPP
#define E0470A10_CKV_RMT_HPP

#include <cstdint>

#include "driver/rmt_tx.h"
#include "hal/gpio_types.h"

// Use from the task coordinating the panel scan. Keep this object in internal RAM
// when the RMT ISR is configured to run with the cache disabled.
class CkvRmt {
public:
    static constexpr std::uint32_t kHighTimeUs = 6;

    CkvRmt() = default;
    ~CkvRmt();
    CkvRmt(const CkvRmt&) = delete;
    CkvRmt& operator=(const CkvRmt&) = delete;

    esp_err_t configure(gpio_num_t ckv_gpio);
    // Measure the first CKV edge with panel drive power disabled.
    esp_err_t measure_start(gpio_num_t ckv_gpio, std::uint16_t pulse_count);
    // Start a single hardware batch. The coordinator supplies the full pulse count.
    esp_err_t start(std::uint16_t pulse_count);
    // A timeout terminates the output and releases the channel. Configure it again to retry.
    esp_err_t wait(int timeout_ms);

private:
    void release();

    rmt_channel_handle_t channel_ = nullptr;
    rmt_encoder_handle_t encoder_ = nullptr;
    rmt_symbol_word_t pulse_{};
    bool is_enabled_ = false;
    bool is_running_ = false;
};

#endif
