#pragma once

#include "solar_os_inference_types_v1.h"
#include "solar_os_native_service_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SOLAR_OS_MODEL_PROVIDER_ABI 1U
#define SOLAR_OS_MODEL_CAP_TENSORS (1U << 0)
#define SOLAR_OS_MODEL_CAP_TRANSCRIPTION (1U << 1)
#define SOLAR_OS_MODEL_CAP_TEXT_GENERATION (1U << 2)
#define SOLAR_OS_MODEL_CAP_EMBEDDINGS (1U << 3)
#define SOLAR_OS_MODEL_CAP_VISION (1U << 4)
#define SOLAR_OS_MODEL_TRANSCRIPT_MAX 4096U

/* Fixed-size metadata is copied by the host. Capabilities are per loaded
 * model, not per library; future task methods append to the provider table. */
typedef struct {
    char provider[32], version[32], family[32];
    uint32_t capabilities;
    uint32_t audio_sample_rate, max_audio_samples;
    size_t internal_bytes, external_bytes;
} solar_os_model_provider_info_v1_t;

typedef struct {
    const int16_t *samples;
    size_t count;
    uint32_t sample_rate;
    const char *language; /* NULL or empty for automatic detection */
} solar_os_model_transcription_v1_t;

typedef struct {
    char text[SOLAR_OS_MODEL_TRANSCRIPT_MAX];
    char language[16];
    uint32_t token_count;
    uint64_t inference_us;
} solar_os_model_transcript_v1_t;

typedef struct {
    uint32_t model; /* Zero chooses the sole loaded transcription-capable model. */
    const char *language;
    solar_os_inference_cancel_fn cancel;
    void *user;
} solar_os_stt_options_v1_t;

/* The model manager serializes operations and holds a library lease until
 * close completes. The provider consumes the host allocation on all returns;
 * data is its aligned model payload. Outputs belong to the caller. */
typedef struct {
    uint32_t abi_version, struct_size;
    int (*load_owned_buffer)(void *allocation, uint8_t *data, size_t bytes,
        solar_os_inference_cancel_fn cancel, void *user, void **model,
        solar_os_model_provider_info_v1_t *info);
    int (*close)(void *model);
    int (*reset)(void *model);
    int (*set_mode)(void *model, solar_os_inference_mode_t mode);
    int (*transcribe)(void *model, const solar_os_model_transcription_v1_t *request,
        solar_os_inference_cancel_fn cancel, void *user,
        solar_os_model_transcript_v1_t *result);
} solar_os_model_provider_api_v1_t;

#define SOLAR_OS_MODEL_PROVIDER_API_V1_SIZE sizeof(solar_os_model_provider_api_v1_t)

/* A host-owned, seekable model source. Reads must complete exactly or fail.
 * The host keeps the source open until the provider's close returns. The
 * provider may copy this descriptor but must not close or retain it afterward. */
typedef struct {
    void *context;
    size_t bytes;
    int (*read_at)(void *context, size_t offset, void *data, size_t bytes);
} solar_os_model_source_v1_t;

/* Optional extension of the v1 table for providers that can access weights
 * incrementally. The original table size and ABI remain valid. Transcription
 * using an SD source may run on a PSRAM stack; providers must use the source's
 * read callback and avoid internal flash I/O during that operation. */
typedef struct {
    solar_os_model_provider_api_v1_t base;
    int (*load_source)(const solar_os_model_source_v1_t *source,
        solar_os_inference_cancel_fn cancel, void *user, void **model,
        solar_os_model_provider_info_v1_t *info);
} solar_os_model_provider_source_api_v1_t;

#ifdef __cplusplus
}
#endif
