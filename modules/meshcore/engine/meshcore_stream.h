#pragma once

#include "solar_os_meshcore_stream.h"
#include "solar_os_meshcore_stream_codec.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t solar_os_meshcore_stream_init(void);
void solar_os_meshcore_stream_shutdown(void);
bool solar_os_meshcore_stream_instance_has_bindings(solar_os_messaging_provider_id_t provider);
esp_err_t solar_os_meshcore_stream_transport_start(
    solar_os_messaging_provider_id_t provider,
    const uint8_t public_key[SOLAR_OS_MESHCORE_STREAM_PUBLIC_KEY_SIZE]);
void solar_os_meshcore_stream_transport_stop(solar_os_messaging_provider_id_t provider);
void solar_os_meshcore_stream_process(solar_os_messaging_provider_id_t provider, uint32_t now_ms);
esp_err_t solar_os_meshcore_stream_take_tx(
    solar_os_messaging_provider_id_t provider,
    solar_os_endpoint_id_t *endpoint_id,
    uint8_t *envelope,
    size_t envelope_capacity,
    size_t *envelope_len);
void solar_os_meshcore_stream_note_tx(solar_os_endpoint_id_t endpoint_id,
                                      esp_err_t error);
esp_err_t solar_os_meshcore_stream_ingest(
    solar_os_messaging_provider_id_t provider,
    const uint8_t peer_public_key[SOLAR_OS_MESHCORE_STREAM_PUBLIC_KEY_SIZE],
    const uint8_t *envelope,
    size_t envelope_len,
    uint32_t now_ms);

#ifdef __cplusplus
}
#endif
