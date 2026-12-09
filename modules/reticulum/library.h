#pragma once

#include "platform.h"
#include "solar_os_lxmf.h"
#include "solar_os_native_library_abi.h"
#include "solar_os_reticulum.h"

#define SOLAR_OS_RETICULUM_LIBRARY_ID "reticulum"
#define SOLAR_OS_RETICULUM_LIBRARY_ABI 1U

typedef struct {
    uint32_t abi_version, struct_size;
    int (*prepare)(const solar_os_reticulum_port_v1_t *port);
    esp_err_t (*start)(const solar_os_reticulum_config_t *config);
    esp_err_t (*stop)(void);
    void (*step)(void);
    void (*note_stack_watermark)(uint32_t bytes);
    void (*start_error)(char *buffer, size_t length);
    esp_err_t (*status)(solar_os_reticulum_status_t *status);
    esp_err_t (*identity_hash)(char *hash);
    esp_err_t (*identity_generate)(bool force);
    esp_err_t (*identity_import)(const char *key);
    esp_err_t (*identity_export)(char *key);
    esp_err_t (*announce)(void);
    size_t (*announces)(solar_os_reticulum_announce_t *records, size_t capacity);
    esp_err_t (*lxmf_status)(solar_os_messaging_provider_id_t id, solar_os_lxmf_status_t *status);
    esp_err_t (*lxmf_announce)(solar_os_messaging_provider_id_t id);
    esp_err_t (*lxmf_sync)(solar_os_messaging_provider_id_t id);
    esp_err_t (*lxmf_identity_generate)(solar_os_messaging_provider_id_t id, bool force);
    esp_err_t (*lxmf_open)(const char *destination, solar_os_conversation_id_t *conversation);
    bool (*lxmf_normalize_hash)(const char *text, char *out, size_t capacity);
    void (*lxmf_settings_get)(solar_os_lxmf_settings_t *settings);
    esp_err_t (*lxmf_settings_set)(const solar_os_lxmf_settings_t *settings);
} solar_os_reticulum_library_v1_t;
