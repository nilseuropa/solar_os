#pragma once

#include "solar_os_reticulum.h"
#include "solar_os_lxmf.h"

esp_err_t solar_os_reticulum_get_status(solar_os_reticulum_status_t *status);
esp_err_t solar_os_reticulum_identity_hash(
    char hash_hex[SOLAR_OS_RETICULUM_HASH_HEX_LEN]);
esp_err_t solar_os_reticulum_identity_generate(bool force);
esp_err_t solar_os_reticulum_identity_import(const char *private_key_hex);
esp_err_t solar_os_reticulum_identity_export_private(
    char private_key_hex[SOLAR_OS_RETICULUM_PRIVATE_KEY_HEX_LEN]);
esp_err_t solar_os_reticulum_start(const solar_os_reticulum_config_t *config);
void solar_os_reticulum_start_error(char *buffer, size_t buffer_len);
esp_err_t solar_os_reticulum_stop(void);
void solar_os_reticulum_loop_once(void);
void solar_os_reticulum_note_stack_watermark(uint32_t bytes);
esp_err_t solar_os_reticulum_announce(void);
size_t solar_os_reticulum_announce_snapshot(
    solar_os_reticulum_announce_t *records,
    size_t max_records);
void solar_os_lxmf_settings_get(solar_os_lxmf_settings_t *settings);
esp_err_t solar_os_lxmf_settings_set(const solar_os_lxmf_settings_t *settings);
esp_err_t solar_os_lxmf_get_status(solar_os_messaging_provider_id_t id,
                                   solar_os_lxmf_status_t *status);
esp_err_t solar_os_lxmf_announce(solar_os_messaging_provider_id_t id);
esp_err_t solar_os_lxmf_sync(solar_os_messaging_provider_id_t id);
esp_err_t solar_os_lxmf_identity_generate(solar_os_messaging_provider_id_t id,
                                         bool force);
esp_err_t solar_os_lxmf_open(const char *destination_hex,
                             solar_os_conversation_id_t *conversation_id);
bool solar_os_lxmf_normalize_hash(const char *text, char *out, size_t capacity);
