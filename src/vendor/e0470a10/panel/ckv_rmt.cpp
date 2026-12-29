#include "ckv_rmt.hpp"

#include <algorithm>
#include <cinttypes>
#include <limits>

#include "esp_check.h"
#include "esp_cpu.h"
#include "esp_log.h"
#include "esp_private/esp_clk.h"
#include "hal/gpio_ll.h"
#include "soc/soc_caps.h"

#include "source_line_timing.hpp"

namespace {

constexpr char kTag[] = "a10_ckv";
constexpr std::uint32_t kResolutionHz = 10'000'000;
constexpr std::uint32_t kTicksPerUs = kResolutionHz / 1'000'000;
constexpr std::uint32_t kMaxSymbolTicks = 0x7fff;
// Exceeding one S31 hardware batch needs an ISR to restart the pulse train.
constexpr std::uint16_t kMaxPulseCount = 1023;

}  // namespace

CkvRmt::~CkvRmt()
{
    release();
}

esp_err_t CkvRmt::configure(gpio_num_t ckv_gpio)
{
    if (channel_) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!GPIO_IS_VALID_OUTPUT_GPIO(ckv_gpio)) {
        return ESP_ERR_INVALID_ARG;
    }

    const auto line_period_us = EpaperSource::a10_line_timing().line_period_us;
    if (line_period_us <= kHighTimeUs
        || line_period_us - kHighTimeUs > kMaxSymbolTicks / kTicksPerUs) {
        return ESP_ERR_INVALID_ARG;
    }
    pulse_.level0 = 1;
    pulse_.duration0 = kHighTimeUs * kTicksPerUs;
    pulse_.level1 = 0;
    pulse_.duration1 = (line_period_us - kHighTimeUs) * kTicksPerUs;

    rmt_tx_channel_config_t config{};
    config.gpio_num = ckv_gpio;
    config.clk_src = RMT_CLK_SRC_DEFAULT;
    config.resolution_hz = kResolutionHz;
    config.mem_block_symbols = SOC_RMT_MEM_WORDS_PER_CHANNEL;
    config.trans_queue_depth = 1;
    config.flags.init_level = 0;
    ESP_RETURN_ON_ERROR(rmt_new_tx_channel(&config, &channel_), kTag, "allocate CKV channel");

    const rmt_copy_encoder_config_t encoder_config{};
    auto err = rmt_new_copy_encoder(&encoder_config, &encoder_);
    if (err == ESP_OK) {
        err = rmt_enable(channel_);
    }
    if (err != ESP_OK) {
        release();
        return err;
    }
    is_enabled_ = true;
    return ESP_OK;
}

esp_err_t CkvRmt::start(std::uint16_t pulse_count)
{
    if (!channel_ || is_running_) {
        return ESP_ERR_INVALID_STATE;
    }
    if (pulse_count == 0 || pulse_count > kMaxPulseCount) {
        return ESP_ERR_INVALID_ARG;
    }

    rmt_transmit_config_t config{};
    config.loop_count = pulse_count;
    config.flags.eot_level = 0;
    ESP_RETURN_ON_ERROR(rmt_transmit(channel_, encoder_, &pulse_, sizeof(pulse_), &config),
                        kTag, "start CKV pulse train");
    is_running_ = true;
    return ESP_OK;
}

esp_err_t CkvRmt::measure_start(gpio_num_t ckv_gpio, std::uint16_t pulse_count)
{
    constexpr unsigned kSampleCount = 24;
    const auto cycles_per_us = static_cast<std::uint32_t>(esp_clk_cpu_freq()) / 1'000'000;
    const auto high_cycles = kHighTimeUs * cycles_per_us;
    const auto period_cycles = EpaperSource::a10_line_timing().line_period_us * cycles_per_us;
    const bool input_was_enabled = gpio_ll_input_is_enabled(&GPIO, ckv_gpio);
    gpio_ll_input_enable(&GPIO, ckv_gpio);

    auto start_min = std::numeric_limits<std::uint32_t>::max();
    std::uint32_t start_max = 0;
    auto fall_min = std::numeric_limits<std::uint32_t>::max();
    std::uint32_t fall_max = 0;
    unsigned fall_samples = 0;
    esp_err_t err = ESP_OK;
    for (unsigned sample = 0; sample < kSampleCount; ++sample) {
        const auto begin = esp_cpu_get_cycle_count();
        err = start(pulse_count);
        const auto returned = esp_cpu_get_cycle_count();
        if (err != ESP_OK) {
            break;
        }
        const auto start_cycles = returned - begin;
        start_min = std::min(start_min, start_cycles);
        start_max = std::max(start_max, start_cycles);

        // Sample only when CKV is already high and the second rise is still impossible.
        if (start_cycles < period_cycles - high_cycles && gpio_ll_get_level(&GPIO, ckv_gpio)) {
            while (gpio_ll_get_level(&GPIO, ckv_gpio)
                   && esp_cpu_get_cycle_count() - returned < high_cycles) {
            }
            const auto fall_cycles = esp_cpu_get_cycle_count() - returned;
            if (fall_cycles < high_cycles) {
                fall_min = std::min(fall_min, fall_cycles);
                fall_max = std::max(fall_max, fall_cycles);
                ++fall_samples;
            }
        }

        err = wait(50);
        if (err != ESP_OK) {
            break;
        }
    }
    if (!input_was_enabled) {
        gpio_ll_input_disable(&GPIO, ckv_gpio);
    }
    ESP_RETURN_ON_ERROR(err, kTag, "measure CKV start");
    ESP_LOGI(kTag, "CKV start cycles (%" PRIu32 " cycles/us): min=%" PRIu32 " max=%" PRIu32,
             cycles_per_us, start_min, start_max);
    if (fall_samples != 0) {
        ESP_LOGI(kTag, "CKV first fall after start return: %u/%u samples, min=%" PRIu32 " max=%" PRIu32
                      " cycles", fall_samples, kSampleCount, fall_min, fall_max);
    } else {
        ESP_LOGW(kTag, "CKV first fall after start return: 0/%u samples", kSampleCount);
    }
    return ESP_OK;
}

esp_err_t CkvRmt::wait(int timeout_ms)
{
    if (!is_running_) {
        return ESP_ERR_INVALID_STATE;
    }
    const auto err = rmt_tx_wait_all_done(channel_, timeout_ms);
    if (err != ESP_OK) {
        release();
        return err;
    }
    is_running_ = false;
    return ESP_OK;
}

void CkvRmt::release()
{
    if (channel_) {
        if (is_enabled_) {
            rmt_disable(channel_);
        }
        rmt_del_channel(channel_);
        channel_ = nullptr;
    }
    if (encoder_) {
        rmt_del_encoder(encoder_);
        encoder_ = nullptr;
    }
    is_enabled_ = false;
    is_running_ = false;
}
