#pragma once
#include "solar_os_native_model_provider_abi.h"

#define SOLAR_OS_NATIVE_STT_SERVICE "stt"
#define SOLAR_OS_NATIVE_STT_ABI 1U

/* Model handles come from the resident inference service. The caller owns
 * result storage, options and any PCM supplied to transcribe. */
typedef struct {
    uint32_t abi_version, struct_size;
    int (*provider_info)(uint32_t model, solar_os_model_provider_info_v1_t *info);
    int (*transcribe)(solar_os_inference_t *client, uint32_t model,
        const solar_os_model_transcription_v1_t *request, uint32_t timeout_ms,
        solar_os_model_transcript_v1_t *result);
    int (*model)(uint32_t requested, uint32_t *model, solar_os_model_provider_info_v1_t *info);
    int (*file)(const char *path, const solar_os_stt_options_v1_t *options,
        solar_os_model_transcript_v1_t *result);
    int (*listen)(const char *stream, uint32_t duration_ms,
        const solar_os_stt_options_v1_t *options, solar_os_model_transcript_v1_t *result);
} solar_os_native_stt_api_v1_t;
