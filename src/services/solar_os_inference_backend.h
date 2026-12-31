#pragma once
#include "solar_os_inference.h"

#ifdef __cplusplus
extern "C" {
#endif
typedef struct solar_os_inference_backend solar_os_inference_backend_t;
esp_err_t solar_os_inference_backend_load(const char *path,
    solar_os_inference_cancel_fn cancel, void *user,
    solar_os_inference_backend_t **backend, solar_os_inference_model_info_t *info);
esp_err_t solar_os_inference_backend_run(solar_os_inference_backend_t *backend,
    const solar_os_inference_input_t *inputs, size_t count,
    solar_os_inference_cancel_fn cancel, void *user,
    solar_os_inference_result_t *result);
esp_err_t solar_os_inference_backend_reset(solar_os_inference_backend_t *backend);
esp_err_t solar_os_inference_backend_set_mode(solar_os_inference_backend_t *backend,
                                       solar_os_inference_mode_t mode);
void solar_os_inference_backend_close(solar_os_inference_backend_t *backend);
/* SD-backed transcription can use an external task stack. */
bool solar_os_inference_backend_external_stack(const solar_os_inference_backend_t *backend);
esp_err_t solar_os_inference_backend_info(solar_os_inference_backend_t *backend,
    solar_os_model_provider_info_v1_t *info);
esp_err_t solar_os_inference_backend_transcribe(solar_os_inference_backend_t *backend,
    const solar_os_model_transcription_v1_t *request, solar_os_inference_cancel_fn cancel,
    void *user, solar_os_model_transcript_v1_t *result);
#ifdef __cplusplus
}
#endif
