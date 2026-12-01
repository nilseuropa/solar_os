#pragma once

#include "solar_os_stream.h"

void solar_os_audio_set_boost(bool enabled);
bool solar_os_audio_boost_enabled(void);

/* Apply fixed 2x gain to sample_count S16LE samples with signed saturation. */
void solar_os_audio_s16_boost(const void *input, void *output, size_t sample_count);

/* A system-wide S16LE output filter calls the sink synchronously. NULL bypasses it. */
typedef esp_err_t (*solar_os_stream_audio_write_filter_fn)(
    solar_os_stream_write_fn write, void *user, solar_os_stream_handle_t *handle,
    const void *data, size_t len, uint32_t timeout_ms, size_t *written);
void solar_os_stream_set_audio_write_filter(solar_os_stream_audio_write_filter_fn filter);
solar_os_stream_audio_write_filter_fn solar_os_stream_get_audio_write_filter(void);

/* Also used by legacy playback that writes directly to a backend. */
esp_err_t solar_os_stream_write_s16le(
    solar_os_stream_write_fn write, void *user, solar_os_stream_handle_t *handle,
    const void *data, size_t len, uint32_t timeout_ms, size_t *written);
