#include "solar_os_stt.h"
#include "solar_os_audio.h"
#include "solar_os_audio_pcm.h"
#include "solar_os_memory.h"
#include <string.h>

#define STT_BLOCK_FRAMES 512U

typedef struct {
    int16_t *samples;
    size_t count, capacity;
    solar_os_stream_audio_format_t format;
    solar_os_audio_s16_converter_t converter;
} stt_pcm_t;

static bool cancelled(const solar_os_stt_options_t *options)
{ return options->cancel && options->cancel(options->user); }

esp_err_t solar_os_stt_model(uint32_t requested, uint32_t *handle,
    solar_os_model_provider_info_v1_t *info)
{
    if (!handle || !info) return ESP_ERR_INVALID_ARG;
    *handle = 0;
    if (requested) {
        esp_err_t error = solar_os_inference_provider_info(requested, info);
        if (error) return error;
        if (!(info->capabilities & SOLAR_OS_MODEL_CAP_TRANSCRIPTION)) return ESP_ERR_NOT_SUPPORTED;
        *handle = requested;
        return ESP_OK;
    }
    uint32_t ids[SOLAR_OS_INFERENCE_MODELS_MAX]; size_t count = 0;
    esp_err_t error = solar_os_inference_list(ids, SOLAR_OS_INFERENCE_MODELS_MAX, &count);
    if (error) return error;
    for (size_t i = 0; i < count; ++i) {
        solar_os_model_provider_info_v1_t candidate;
        error = solar_os_inference_provider_info(ids[i], &candidate);
        if (error) return error;
        if (!(candidate.capabilities & SOLAR_OS_MODEL_CAP_TRANSCRIPTION)) continue;
        if (*handle) return ESP_ERR_INVALID_ARG;
        *handle = ids[i]; *info = candidate;
    }
    return *handle ? ESP_OK : ESP_ERR_NOT_FOUND;
}

static esp_err_t pcm_init(stt_pcm_t *pcm, const solar_os_model_provider_info_v1_t *info)
{
    if (!info->audio_sample_rate || !info->max_audio_samples ||
        info->max_audio_samples > SOLAR_OS_INFERENCE_TENSOR_MAX / sizeof(int16_t)) return ESP_ERR_INVALID_SIZE;
    pcm->capacity = info->max_audio_samples;
    pcm->format = (solar_os_stream_audio_format_t){.sample_format = SOLAR_OS_STREAM_AUDIO_S16_LE,
        .sample_rate = info->audio_sample_rate, .channels = 1, .bits_per_sample = 16};
    pcm->samples = solar_os_memory_alloc(pcm->capacity * sizeof(int16_t),
        SOLAR_OS_MEMORY_EXTERNAL_REQUIRED, "stt.pcm");
    return pcm->samples ? ESP_OK : ESP_ERR_NO_MEM;
}

static esp_err_t append_pcm(stt_pcm_t *pcm, const int16_t *input, size_t frames,
    const solar_os_stream_audio_format_t *format)
{
    if (pcm->count == pcm->capacity) return ESP_ERR_INVALID_SIZE;
    size_t written = 0; bool done = false;
    esp_err_t error = solar_os_audio_s16_convert(&pcm->converter, input, frames,
        format, &pcm->format, pcm->samples + pcm->count, pcm->capacity - pcm->count,
        &written, &done);
    pcm->count += written;
    return error ? error : done ? ESP_OK : ESP_ERR_INVALID_SIZE;
}

static esp_err_t transcribe(stt_pcm_t *pcm, uint32_t model,
    const solar_os_stt_options_t *options, solar_os_model_transcript_v1_t *result)
{
    if (!pcm->count) return ESP_ERR_INVALID_SIZE;
    solar_os_inference_t *client = NULL;
    esp_err_t error = solar_os_inference_create(options->cancel, options->user, &client);
    solar_os_model_transcription_v1_t request = {.samples = pcm->samples,
        .count = pcm->count, .sample_rate = pcm->format.sample_rate, .language = options->language};
    if (!error) error = solar_os_inference_transcribe(client, model, &request,
        SOLAR_OS_INFERENCE_TRANSCRIPTION_TIMEOUT_MAX_MS, result);
    solar_os_inference_destroy(client);
    return error;
}

esp_err_t solar_os_stt_file(const char *path, const solar_os_stt_options_t *options,
    solar_os_model_transcript_v1_t *result)
{
    if (!path || !options || !result) return ESP_ERR_INVALID_ARG;
    uint32_t model; solar_os_model_provider_info_v1_t info;
    esp_err_t error = solar_os_stt_model(options->model, &model, &info);
    if (error) return error;
    FILE *file = NULL; solar_os_audio_wav_info_t wav;
    error = solar_os_audio_wav_open_read(path, &file, &wav);
    if (error) return error;
    stt_pcm_t pcm = {0};
    if ((wav.channels != 1 && wav.channels != 2) ||
        (wav.bits_per_sample != 8 && wav.bits_per_sample != 16) ||
        wav.block_align != wav.channels * (wav.bits_per_sample / 8U) ||
        !wav.sample_rate || wav.data_bytes % wav.block_align) error = ESP_ERR_NOT_SUPPORTED;
    else if ((uint64_t)(wav.data_bytes / wav.block_align) * info.audio_sample_rate >
        (uint64_t)info.max_audio_samples * wav.sample_rate) error = ESP_ERR_INVALID_SIZE;
    if (!error) error = pcm_init(&pcm, &info);
    int16_t block[STT_BLOCK_FRAMES * 2];
    solar_os_stream_audio_format_t format = {.sample_format = SOLAR_OS_STREAM_AUDIO_S16_LE,
        .sample_rate = wav.sample_rate, .channels = wav.channels, .bits_per_sample = 16};
    for (size_t remaining = wav.data_bytes; !error && remaining;) {
        if (cancelled(options)) { error = ESP_ERR_TIMEOUT; break; }
        size_t bytes = remaining > STT_BLOCK_FRAMES * wav.block_align ?
            STT_BLOCK_FRAMES * wav.block_align : remaining;
        if (fread(block, 1, bytes, file) != bytes) { error = ESP_ERR_INVALID_SIZE; break; }
        if (wav.bits_per_sample == 8) {
            uint8_t *raw = (uint8_t *)block;
            for (size_t i = bytes; i-- > 0;) block[i] = ((int)raw[i] - 128) * 256;
        }
        error = append_pcm(&pcm, block, bytes / wav.block_align, &format);
        remaining -= bytes;
    }
    fclose(file);
    if (!error) error = transcribe(&pcm, model, options, result);
    solar_os_memory_free(pcm.samples);
    return error;
}

esp_err_t solar_os_stt_listen(const char *stream_id, uint32_t duration_ms,
    const solar_os_stt_options_t *options, solar_os_model_transcript_v1_t *result)
{
    if (!duration_ms || !options || !result) return ESP_ERR_INVALID_ARG;
    uint32_t model; solar_os_model_provider_info_v1_t info;
    esp_err_t error = solar_os_stt_model(options->model, &model, &info);
    if (error) return error;
    if ((uint64_t)duration_ms * info.audio_sample_rate > (uint64_t)info.max_audio_samples * 1000U)
        return ESP_ERR_INVALID_SIZE;
    stt_pcm_t pcm = {0};
    error = pcm_init(&pcm, &info);
    if (error) return error;
    /* Open the device in its native PCM format; the converter below handles
     * the model's sample rate and channel count. */
    const solar_os_stream_open_options_t open_options = {.direction = SOLAR_OS_STREAM_DIRECTION_SOURCE,
        .requested_audio = {.sample_format = SOLAR_OS_STREAM_AUDIO_S16_LE, .bits_per_sample = 16}};
    solar_os_stream_handle_t stream = SOLAR_OS_STREAM_HANDLE_INIT;
    error = stream_id ? solar_os_stream_open_typed(stream_id, "stt", SOLAR_OS_STREAM_TYPE_AUDIO,
        &open_options, &stream) : solar_os_audio_open_default(SOLAR_OS_STREAM_DIRECTION_SOURCE,
        "stt", &open_options, &stream, NULL);
    if (!error && (stream.audio.sample_format != SOLAR_OS_STREAM_AUDIO_S16_LE ||
        stream.audio.bits_per_sample != 16 || !stream.audio.sample_rate ||
        (stream.audio.channels != 1 && stream.audio.channels != 2))) error = ESP_ERR_NOT_SUPPORTED;
    int16_t block[STT_BLOCK_FRAMES * 2];
    uint64_t remaining = (uint64_t)duration_ms * stream.audio.sample_rate / 1000U;
    while (!error && remaining) {
        if (cancelled(options)) { error = ESP_ERR_TIMEOUT; break; }
        size_t frames = remaining > STT_BLOCK_FRAMES ? STT_BLOCK_FRAMES : remaining;
        size_t frame_bytes = stream.audio.channels * sizeof(int16_t), received = 0;
        error = solar_os_stream_read(&stream, block, frames * frame_bytes, 1000, &received);
        if (!error && (!received || received > frames * frame_bytes || received % frame_bytes)) error = ESP_ERR_INVALID_SIZE;
        if (!error) {
            frames = received / frame_bytes;
            error = append_pcm(&pcm, block, frames, &stream.audio);
            remaining -= frames;
        }
    }
    if (solar_os_stream_handle_valid(&stream)) {
        esp_err_t closed = solar_os_stream_close_ex(&stream);
        if (!error) error = closed;
    }
    if (!error) error = transcribe(&pcm, model, options, result);
    solar_os_memory_free(pcm.samples);
    return error;
}
