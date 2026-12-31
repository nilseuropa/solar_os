#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "epd_parallel_waveform.h"

#define PROFILE(width, height, high, update) \
    "{\"schema\":1,\"width\":" width ",\"height\":" height ",\"sample_hz\":2000000," \
    "\"power_timeout_ms\":100,\"vcom_settle_ms\":2,\"power_off_ms\":3," \
    "\"pixel_signals\":20,\"pixel_low_samples\":2,\"pixel_high_samples\":" high "," \
    "\"frame_start\":[[2,32,1]],\"row_start\":[[1,8]],\"row_end\":[[1,2]]," \
    "\"frame_end\":[[1,16]],\"recovery\":[[1,2],[2,1]],\"update\":" update "}"

static const char profile_json[] = PROFILE("8", "2", "1", "[[0,1,2,3]]");

static void test_recovery(epd_parallel_profile_t *profile)
{
    const uint8_t image[] = {0x65, 0x3c};
    const uint16_t first_frame[] = {
        0x2001, 0x2001,
        0x0800, 0x1466, 0x1466, 0x1566, 0x1469, 0x1469, 0x1569, 0x0200,
        0x0800, 0x14a5, 0x14a5, 0x15a5, 0x145a, 0x145a, 0x155a, 0x0200,
        0x1000,
    };
    uint16_t samples[64];
    memset(samples, 0xff, sizeof(samples));
    assert(epd_parallel_encode(profile, NULL, image, samples) == sizeof(samples));
    assert(samples[0] == 0);
    assert(!memcmp(samples + 1, first_frame, sizeof(first_frame)));
    assert(samples[20] == 0x2001 && samples[23] == 0x1499 && samples[38] == 0x1000);
    for (size_t i = 39; i < sizeof(samples) / sizeof(*samples); i++) assert(samples[i] == 0);
}

static void test_transitions(epd_parallel_profile_t *profile)
{
    const uint8_t image[] = {0x65, 0x3c};
    const uint8_t previous[] = {0x93, 0x55};
    uint16_t samples[64];
    memset(samples, 0xff, sizeof(samples));
    assert(epd_parallel_encode(profile, previous, image, samples) == sizeof(samples) / 2U);
    assert(samples[4] == 0x141b && samples[6] == 0x151b);
    assert(samples[7] == 0x1496 && samples[9] == 0x1596);
    for (size_t i = 20; i < 32; i++) assert(samples[i] == 0);
    assert(samples[32] == 0xffff);

    profile->reverse_x = true;
    profile->reverse_y = true;
    profile->first_pixel_msb = true;
    assert(epd_parallel_encode(profile, previous, image, samples) == sizeof(samples) / 2U);
    assert(samples[4] == 0x1427 && samples[7] == 0x1472);
    assert(samples[12] == 0x1496 && samples[15] == 0x141b);
}

int main(void)
{
    epd_parallel_profile_t profile;
    assert(epd_parallel_profile_parse(profile_json, sizeof(profile_json), &profile) == ESP_OK);
    assert(profile.width == 8 && profile.height == 2 && profile.max_transfer_bytes == 128);
    test_recovery(&profile);
    test_transitions(&profile);

    const char invalid_width[] = PROFILE("10", "2", "1", "[[0,1,2,3]]");
    const char invalid_code[] = PROFILE("8", "2", "1", "[[0,1,2,4]]");
    const char oversized[] = PROFILE("2040", "2040", "32", "[[0,1,2,3]]");
    const char trailing_data[] = PROFILE("8", "2", "1", "[[0,1,2,3]]") " true";
    assert(epd_parallel_profile_parse(invalid_width, sizeof(invalid_width), &profile) == ESP_ERR_INVALID_ARG);
    assert(epd_parallel_profile_parse(invalid_code, sizeof(invalid_code), &profile) == ESP_ERR_INVALID_ARG);
    assert(epd_parallel_profile_parse(oversized, sizeof(oversized), &profile) == ESP_ERR_INVALID_SIZE);
    assert(epd_parallel_profile_parse(trailing_data, sizeof(trailing_data), &profile) == ESP_ERR_INVALID_ARG);
    assert(epd_parallel_profile_parse(profile_json, sizeof(profile_json) - 1U, &profile) == ESP_ERR_INVALID_ARG);
    puts("Parallel e-paper waveform tests passed");
}
