#include "platform.h"

#include <ctype.h>
#include <fcntl.h>
#include <stdarg.h>
#include <string.h>

#define SOLAR_OS_PRIVATE_CXX_RUNTIME_ONLY
#include "../espdl/port.c"

static const solar_os_reticulum_port_v1_t *platform;

#undef isprint
#undef isxdigit

int solar_os_reticulum_port_bind(const solar_os_reticulum_port_v1_t *port)
{
    if (!port || port->abi_version != SOLAR_OS_RETICULUM_PORT_ABI ||
        port->struct_size < sizeof(*port) || port->sdk_layout != SOLAR_OS_RETICULUM_PORT_LAYOUT) {
        return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
    }
    platform = port;
    return SOLAR_OS_NATIVE_OK;
}

#define RETICULUM_CALL(result, name, params, args) \
    result name params { return platform->call_##name args; }
#define RETICULUM_VOID(name, params, args) \
    void name params { platform->call_##name args; }
#include "port_calls.inc"
#undef RETICULUM_VOID
#undef RETICULUM_CALL

int open(const char *path, int flags, ...)
{
    mode_t mode = 0;
    if ((flags & O_CREAT) != 0) {
        va_list args;
        va_start(args, flags);
        mode = (mode_t)va_arg(args, int);
        va_end(args);
    }
    return platform->file_open(path, flags, mode);
}

int fcntl(int fd, int command, ...)
{
    int flags = 0;
    if (command == F_SETFL) {
        va_list args;
        va_start(args, command);
        flags = va_arg(args, int);
        va_end(args);
    }
    return platform->file_control(fd, command, flags);
}

esp_err_t solar_os_log_write(solar_os_log_level_t level, const char *tag, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    esp_err_t result = platform->log(level, tag, format, args);
    va_end(args);
    return result;
}

void *solar_os_memory_calloc(size_t count, size_t size, solar_os_memory_class_t placement, const char *tag)
{
    if (size && count > SIZE_MAX / size) {
        return NULL;
    }
    void *result = solar_os_memory_alloc(count * size, placement, tag);
    if (result != NULL) {
        memset(result, 0, count * size);
    }
    return result;
}
