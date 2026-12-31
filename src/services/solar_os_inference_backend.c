#include "solar_os_inference_backend.h"
#include "solar_os_inference_backend_abi.h"
#include "solar_os_config.h"
#include "solar_os_native.h"
#include "solar_os_memory.h"
#include "solar_os_storage.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>

struct solar_os_inference_backend {
    const solar_os_inference_backend_api_v1_t *api;
    const solar_os_model_provider_api_v1_t *provider;
    solar_os_model_provider_info_v1_t provider_info;
    void *engine;
    uint32_t lease;
    FILE *source_file;
    size_t source_bytes;
    size_t source_position;
    bool source_on_sd;
};
#if SOLAR_OS_PACKAGE_BACKEND_INFERENCE_ESPDL
extern const solar_os_inference_backend_api_v1_t *solar_os_inference_espdl_api(void);
#endif
static esp_err_t provider_error(int result)
{
    switch (result) {
    case SOLAR_OS_NATIVE_OK: return ESP_OK;
    case SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT: return ESP_ERR_INVALID_ARG;
    case SOLAR_OS_NATIVE_ERROR_INVALID_STATE: return ESP_ERR_INVALID_STATE;
    case SOLAR_OS_NATIVE_ERROR_NO_MEMORY: return ESP_ERR_NO_MEM;
    case SOLAR_OS_NATIVE_ERROR_NOT_FOUND: return ESP_ERR_NOT_FOUND;
    case SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED: return ESP_ERR_NOT_SUPPORTED;
    case SOLAR_OS_NATIVE_ERROR_TIMEOUT: return ESP_ERR_TIMEOUT;
    case SOLAR_OS_NATIVE_ERROR_INVALID_SIZE: return ESP_ERR_INVALID_SIZE;
    default: return ESP_FAIL;
    }
}
static void release_provider(solar_os_inference_backend_t *b)
{
    if (b->source_file) fclose(b->source_file);
    if (b->lease) solar_os_native_library_release(b->lease);
    solar_os_memory_free(b);
}
static const char *task_provider(const char *path)
{
    const char *extension = strrchr(path, '.');
    return extension && !strcmp(extension, ".cact") ? "cactus" : NULL;
}
static esp_err_t acquire_task_provider(solar_os_inference_backend_t *b, const char *id)
{
    const void *api = NULL;
    esp_err_t error = provider_error(solar_os_native_library_acquire(id,
        SOLAR_OS_MODEL_PROVIDER_ABI, SOLAR_OS_MODEL_PROVIDER_API_V1_SIZE, &b->lease, &api));
    if (error) return error;
    b->provider = api;
    return b->provider && b->provider->abi_version == SOLAR_OS_MODEL_PROVIDER_ABI &&
        b->provider->struct_size >= SOLAR_OS_MODEL_PROVIDER_API_V1_SIZE &&
        b->provider->load_owned_buffer && b->provider->close && b->provider->reset &&
        b->provider->set_mode ? ESP_OK : ESP_ERR_NOT_SUPPORTED;
}

static int source_read_at(void *context, size_t offset, void *data, size_t bytes)
{
    solar_os_inference_backend_t *b = context;
    if (!b->source_file || !data || offset > b->source_bytes || bytes > b->source_bytes - offset)
        return SOLAR_OS_NATIVE_ERROR_INVALID_SIZE;
    if ((b->source_position != offset && fseek(b->source_file, (long)offset, SEEK_SET)) ||
        fread(data, 1, bytes, b->source_file) != bytes) {
        b->source_position = SIZE_MAX;
        return SOLAR_OS_NATIVE_ERROR_FAILED;
    }
    b->source_position = offset + bytes;
    return SOLAR_OS_NATIVE_OK;
}

static esp_err_t load_task_source(solar_os_inference_backend_t *b, const char *path,
    size_t bytes, solar_os_inference_cancel_fn cancel, void *user)
{
    if (!b->provider || b->provider->struct_size < sizeof(solar_os_model_provider_source_api_v1_t))
        return ESP_ERR_NO_MEM;
    const solar_os_model_provider_source_api_v1_t *api = (const void *)b->provider;
    if (!api->load_source) return ESP_ERR_NO_MEM;
    b->source_file = fopen(path, "rb");
    if (!b->source_file) return ESP_ERR_NOT_FOUND;
    if (fseek(b->source_file, 0, SEEK_END) || ftell(b->source_file) != (long)bytes)
        return ESP_ERR_INVALID_SIZE;
    b->source_bytes = bytes;
    b->source_position = bytes;
    char mount_point[SOLAR_OS_STORAGE_MOUNT_POINT_MAX];
    if (solar_os_storage_path_mount_point(path, mount_point, sizeof(mount_point)) == ESP_OK) {
        solar_os_storage_mount_info_t mount;
        for (size_t i = 0; solar_os_storage_get_mount(i, &mount); ++i) {
            if (!strcmp(mount_point, mount.mount_point)) {
                b->source_on_sd = mount.type == SOLAR_OS_STORAGE_MOUNT_SD;
                break;
            }
        }
    }
    const solar_os_model_source_v1_t source = {b, bytes, source_read_at};
    return provider_error(api->load_source(&source, cancel, user, &b->engine, &b->provider_info));
}

static esp_err_t task_info(solar_os_inference_backend_t *b, const char *provider,
    size_t bytes, solar_os_inference_model_info_t *info)
{
    const solar_os_model_provider_info_v1_t *p = &b->provider_info;
    if (!memchr(p->provider, 0, sizeof(p->provider)) || strcmp(p->provider, provider) ||
        !p->version[0] || !memchr(p->version, 0, sizeof(p->version)) ||
        !p->family[0] || !memchr(p->family, 0, sizeof(p->family)) ||
        !p->capabilities || (p->capabilities & SOLAR_OS_MODEL_CAP_TENSORS) ||
        ((p->capabilities & SOLAR_OS_MODEL_CAP_TRANSCRIPTION) &&
        (!b->provider->transcribe || !p->audio_sample_rate || !p->max_audio_samples)))
        return ESP_ERR_INVALID_RESPONSE;
    info->model_bytes = bytes;
    info->internal_bytes = p->internal_bytes;
    info->external_bytes = p->external_bytes;
    return ESP_OK;
}
esp_err_t solar_os_inference_backend_load(const char *path,
    solar_os_inference_cancel_fn cancel, void *user,
    solar_os_inference_backend_t **out, solar_os_inference_model_info_t *info)
{
    if (!out || !path || !info || !cancel) return ESP_ERR_INVALID_ARG;
    *out = NULL;
    if (cancel(user)) return ESP_ERR_TIMEOUT;
    solar_os_storage_metadata_t metadata;
    esp_err_t error = solar_os_storage_stat(path, &metadata);
    if (error) return error;
    const char *provider = task_provider(path);
    size_t max_bytes = provider ? 64U * 1024U * 1024U : SOLAR_OS_INFERENCE_FILE_MAX;
    if (metadata.type != SOLAR_OS_STORAGE_ENTRY_FILE || metadata.size_bytes < 16 ||
        metadata.size_bytes > max_bytes) return ESP_ERR_INVALID_SIZE;
    solar_os_inference_backend_t *b = solar_os_memory_calloc(1, sizeof(*b),
        SOLAR_OS_MEMORY_EXTERNAL_REQUIRED, "inference.provider");
    if (!b) return ESP_ERR_NO_MEM;
    if (provider) {
        error = acquire_task_provider(b, provider);
        if (error) { release_provider(b); return error; }
    } else {
#if SOLAR_OS_PACKAGE_BACKEND_INFERENCE_ESPDL
    b->api = solar_os_inference_espdl_api();
#else
    const void *api = NULL;
    error = provider_error(solar_os_native_library_acquire(SOLAR_OS_INFERENCE_BACKEND_LIBRARY,
        SOLAR_OS_INFERENCE_BACKEND_ABI, SOLAR_OS_INFERENCE_BACKEND_API_V1_SIZE, &b->lease, &api));
    if (error) { release_provider(b); return error; }
    b->api = api;
#endif
        if (!b->api || b->api->abi_version != SOLAR_OS_INFERENCE_BACKEND_ABI ||
        b->api->struct_size < SOLAR_OS_INFERENCE_BACKEND_API_V1_SIZE || !b->api->load_buffer || !b->api->run || !b->api->reset ||
        !b->api->set_mode || !b->api->close || !b->api->version ||
        strcmp(b->api->version, SOLAR_OS_INFERENCE_BACKEND_VERSION)) {
            release_provider(b); return ESP_ERR_NOT_SUPPORTED;
        }
    }
    void *allocation = solar_os_memory_alloc(metadata.size_bytes + 31,
        SOLAR_OS_MEMORY_EXTERNAL_REQUIRED, "inference.source");
    if (!allocation) {
        error = load_task_source(b, path, metadata.size_bytes, cancel, user);
        if (!error) error = task_info(b, provider, metadata.size_bytes, info);
        goto finish;
    }
    uint8_t *data = (uint8_t *)(((uintptr_t)allocation + 15) & ~(uintptr_t)15);
    FILE *file = fopen(path, "rb");
    error = file ? ESP_OK : ESP_ERR_NOT_FOUND;
    for (size_t offset = 0; !error && offset < metadata.size_bytes;) {
        if (cancel(user)) { error = ESP_ERR_TIMEOUT; break; }
        size_t chunk = metadata.size_bytes - offset;
        if (chunk > 4096) chunk = 4096;
        if (fread(data + offset, 1, chunk, file) != chunk) { error = ESP_ERR_INVALID_SIZE; break; }
        offset += chunk; vTaskDelay(1);
    }
    if (!error && (fgetc(file) != EOF || ferror(file))) error = ESP_ERR_INVALID_SIZE;
    if (file && fclose(file) && !error) error = ESP_FAIL;
    if (!error && cancel(user)) error = ESP_ERR_TIMEOUT;
    if (!error) {
        if (b->provider) {
            error = provider_error(b->provider->load_owned_buffer(allocation, data, metadata.size_bytes,
                cancel, user, &b->engine, &b->provider_info));
            allocation = NULL;
            if (!error) error = task_info(b, provider, metadata.size_bytes, info);
        } else if (b->api->struct_size >= sizeof(*b->api) && b->api->load_owned_buffer) {
            error = provider_error(b->api->load_owned_buffer(allocation, data, metadata.size_bytes,
                cancel, user, &b->engine, info));
            allocation = NULL;
        } else error = provider_error(b->api->load_buffer(data, metadata.size_bytes,
            cancel, user, &b->engine, info));
    }
    solar_os_memory_free(allocation);
finish:
    if (error) {
        if (b->engine) {
            if (b->provider) b->provider->close(b->engine);
            else b->api->close(b->engine);
        }
        release_provider(b); return error;
    }
    if (!b->engine) { release_provider(b); return ESP_FAIL; }
    *out = b; return ESP_OK;
}
esp_err_t solar_os_inference_backend_run(solar_os_inference_backend_t *b,
    const solar_os_inference_input_t *inputs, size_t count,
    solar_os_inference_cancel_fn cancel, void *user, solar_os_inference_result_t *result)
{
    if (!b) return ESP_ERR_INVALID_ARG;
    return b->api ? provider_error(b->api->run(b->engine, inputs, count, cancel, user, result)) : ESP_ERR_NOT_SUPPORTED;
}
esp_err_t solar_os_inference_backend_reset(solar_os_inference_backend_t *b)
{ return b ? provider_error(b->provider ? b->provider->reset(b->engine) : b->api->reset(b->engine)) : ESP_ERR_INVALID_ARG; }
esp_err_t solar_os_inference_backend_set_mode(solar_os_inference_backend_t *b, solar_os_inference_mode_t mode)
{ return b ? provider_error(b->provider ? b->provider->set_mode(b->engine, mode) : b->api->set_mode(b->engine, mode)) : ESP_ERR_INVALID_ARG; }
void solar_os_inference_backend_close(solar_os_inference_backend_t *b)
{
    if (!b) return;
    if (b->provider) b->provider->close(b->engine);
    else b->api->close(b->engine); /* Joins all engine workers before releasing code. */
    release_provider(b);
}

bool solar_os_inference_backend_external_stack(const solar_os_inference_backend_t *b)
{
    return b && b->source_on_sd;
}

esp_err_t solar_os_inference_backend_info(solar_os_inference_backend_t *b,
    solar_os_model_provider_info_v1_t *info)
{
    if (!b || !info) return ESP_ERR_INVALID_ARG;
    if (b->provider) *info = b->provider_info;
    else *info = (solar_os_model_provider_info_v1_t){.provider = "espdl",
        .version = SOLAR_OS_INFERENCE_BACKEND_VERSION, .family = "espdl",
        .capabilities = SOLAR_OS_MODEL_CAP_TENSORS};
    return ESP_OK;
}

esp_err_t solar_os_inference_backend_transcribe(solar_os_inference_backend_t *b,
    const solar_os_model_transcription_v1_t *request, solar_os_inference_cancel_fn cancel,
    void *user, solar_os_model_transcript_v1_t *result)
{
    if (!b || !request || !result) return ESP_ERR_INVALID_ARG;
    if (!b->provider || !(b->provider_info.capabilities & SOLAR_OS_MODEL_CAP_TRANSCRIPTION))
        return ESP_ERR_NOT_SUPPORTED;
    return provider_error(b->provider->transcribe(b->engine, request, cancel, user, result));
}
