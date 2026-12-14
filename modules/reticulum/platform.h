#pragma once

/* The module and its firmware adapter are built against the same ESP-IDF
 * SDK. The native library exposes only versioned C entry points. */
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#include "adc_port.h"
#include "aes/esp_aes.h"
#include "esp_bt.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/sha512.h"
#include "nvs.h"
#include "solar_os_contacts.h"
#include "solar_os_credentials.h"
#include "solar_os_crypto.h"
#ifdef __cplusplus
extern "C" {
#endif
#include "solar_os_log.h"
#ifdef __cplusplus
}
#endif
#include "solar_os_messaging.h"
#include "solar_os_radio.h"
#include "solar_os_storage.h"

#define SOLAR_OS_RETICULUM_PORT_ABI 1U

typedef struct {
    uint32_t abi_version;
    uint32_t struct_size;
    uint32_t sdk_layout;
    int (*file_open)(const char *path, int flags, mode_t mode);
    int (*file_control)(int fd, int command, int flags);
    esp_err_t (*log)(solar_os_log_level_t level, const char *tag, const char *format, va_list args);
#define RETICULUM_CALL(result, name, params, args) result (*call_##name) params;
#define RETICULUM_VOID(name, params, args) RETICULUM_CALL(void, name, params, args)
#include "port_calls.inc"
#undef RETICULUM_VOID
#undef RETICULUM_CALL
} solar_os_reticulum_port_v1_t;

/* Check SDK-owned object sizes before passing them between images. */
#define SOLAR_OS_RETICULUM_PORT_LAYOUT \
    ((uint32_t)sizeof(StaticQueue_t) * 16777619U ^ \
     (uint32_t)sizeof(portMUX_TYPE) * 65599U ^ \
     (uint32_t)sizeof(mbedtls_ctr_drbg_context) * 28657U ^ \
     (uint32_t)sizeof(mbedtls_md_context_t) * 7919U ^ \
     (uint32_t)sizeof(esp_aes_context))
