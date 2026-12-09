#include "platform.h"
#include "solar_os_native_library_abi.h"

const solar_os_meshcore_port_v1_t *solar_os_meshcore_platform;
#define platform solar_os_meshcore_platform

int solar_os_meshcore_port_bind(const solar_os_meshcore_port_v1_t *port)
{
    if (!port || port->abi_version != SOLAR_OS_MESHCORE_PORT_ABI ||
        port->struct_size < sizeof(*port) || port->sdk_layout != SOLAR_OS_MESHCORE_PORT_LAYOUT) {
        return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
    }
    platform = port;
    return SOLAR_OS_NATIVE_OK;
}

/* Use the host SDK's task and libc state. No ELF thread-local storage is mapped. */
#define MESHCORE_PORT(group, result, name, params, args) \
    result name params { return platform->call_##name args; }
#define MESHCORE_PORT_VOID(group, name, params, args) \
    void name params { platform->call_##name args; }
#include "port_calls.inc"
#undef MESHCORE_PORT_VOID
#undef MESHCORE_PORT

void esp_log(esp_log_config_t config, const char *tag, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    platform->log(config, tag, format, args);
    va_end(args);
}

int snprintf(char *buffer, size_t size, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int result = platform->format(buffer, size, format, args);
    va_end(args);
    return result;
}

int sprintf(char *buffer, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int result = platform->format_unbounded(buffer, format, args);
    va_end(args);
    return result;
}

int sscanf(const char *text, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int result = platform->scan(text, format, args);
    va_end(args);
    return result;
}
