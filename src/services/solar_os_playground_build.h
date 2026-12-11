#pragma once

#include "solar_os_playground.h"

#define SOLAR_OS_PLAYGROUND_C_PROJECT "cc.toml"

typedef struct {
    solar_os_native_cancel_fn cancel;
    void *cancel_user;
    solar_os_playground_progress_fn progress;
    solar_os_playground_build_progress_fn build_progress;
    void *progress_user;
    char *detail;
    size_t detail_len;
} solar_os_playground_build_options_t;

bool solar_os_playground_compiler_available(solar_os_playground_runtime_t runtime);
esp_err_t solar_os_playground_build_package(const solar_os_playground_app_info_t *app,
    const char *root, const solar_os_playground_build_options_t *options);
esp_err_t solar_os_playground_livescript_binary(const char *source, char *binary,
    size_t binary_len, const solar_os_playground_build_options_t *options);
esp_err_t solar_os_playground_prepare_livescript(const char *source, char *binary,
    size_t binary_len, const solar_os_playground_build_options_t *options);
