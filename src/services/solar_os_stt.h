#pragma once
#include "solar_os_inference.h"

typedef solar_os_stt_options_v1_t solar_os_stt_options_t;

esp_err_t solar_os_stt_model(uint32_t requested, uint32_t *handle,
    solar_os_model_provider_info_v1_t *info);
esp_err_t solar_os_stt_file(const char *path, const solar_os_stt_options_t *options,
    solar_os_model_transcript_v1_t *result);
esp_err_t solar_os_stt_listen(const char *stream, uint32_t duration_ms,
    const solar_os_stt_options_t *options, solar_os_model_transcript_v1_t *result);
