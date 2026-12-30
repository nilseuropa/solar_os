#pragma once

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "aes/esp_aes.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs.h"
#include "solar_os_ble.h"
#include "solar_os_contacts.h"
#include "solar_os_credentials.h"
#include "solar_os_crypto.h"
#include "solar_os_identity.h"
#include "solar_os_link.h"
#include "solar_os_link_stream.h"
#include "solar_os_memory.h"
#include "solar_os_messaging_lifecycle.h"
#include "solar_os_radio.h"
#include "solar_os_storage.h"
#include "solar_os_time.h"

#define SOLAR_OS_MESHCORE_PORT_ABI 1U
#if CONFIG_IDF_TARGET_ARCH_RISCV
#if CONFIG_FREERTOS_UNICORE
#define SOLAR_OS_MESHCORE_CRITICAL_LAYOUT 0x52560001U
#elif CONFIG_FREERTOS_CHECK_PORT_CRITICAL_COMPLIANCE
#define SOLAR_OS_MESHCORE_CRITICAL_LAYOUT 0x52560002U
#else
#define SOLAR_OS_MESHCORE_CRITICAL_LAYOUT 0x52560003U
#endif
#define SOLAR_OS_MESHCORE_TICK_LAYOUT (((uint32_t)configTICK_RATE_HZ ^ 1000U) * 16777619U)
#else
#define SOLAR_OS_MESHCORE_CRITICAL_LAYOUT 0U
#define SOLAR_OS_MESHCORE_TICK_LAYOUT 0U
#endif
#define SOLAR_OS_MESHCORE_PORT_LAYOUT \
    ((uint32_t)sizeof(StaticQueue_t) * 16777619U ^ \
     (uint32_t)sizeof(portMUX_TYPE) * 65599U ^ (uint32_t)sizeof(esp_aes_context) ^ \
     SOLAR_OS_MESHCORE_CRITICAL_LAYOUT ^ SOLAR_OS_MESHCORE_TICK_LAYOUT)

struct meshcore_instance;

typedef struct solar_os_meshcore_port_v1 {
    uint32_t abi_version, struct_size, sdk_layout;
    bool radio, ble;
    bool (*reclaiming)(void);
    portMUX_TYPE *radio_lock, *ble_lock, *stream_lock;
    StaticQueue_t *stream_mutex_storage;
    struct meshcore_instance **(*selected_instance_slot)(void);
    void (*log)(esp_log_config_t config, const char *tag, const char *format, va_list args);
    int (*format)(char *buffer, size_t size, const char *format, va_list args);
    int (*format_unbounded)(char *buffer, const char *format, va_list args);
    int (*scan)(const char *text, const char *format, va_list args);
#define MESHCORE_PORT(group, result, name, params, args) result (*call_##name) params;
#define MESHCORE_PORT_VOID(group, name, params, args) MESHCORE_PORT(group, void, name, params, args)
#include "port_calls.inc"
#undef MESHCORE_PORT_VOID
#undef MESHCORE_PORT
} solar_os_meshcore_port_v1_t;

extern const solar_os_meshcore_port_v1_t *solar_os_meshcore_platform;
