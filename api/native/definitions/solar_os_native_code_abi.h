#pragma once
#include <stddef.h>
#include <stdint.h>

#define SOLAR_OS_NATIVE_CODE_SERVICE "code"
#define SOLAR_OS_NATIVE_CODE_ABI 1U

typedef struct {
    uint32_t abi_version, struct_size;
    /* Publish machine code written into a caller-owned, pinned PSRAM buffer.
     * Returns the executable alias, or NULL if the range cannot be published.
     * Publish again after changing the bytes. The caller must keep the buffer
     * allocated and stop executing from it before changing or freeing it. */
    void *(*publish)(void *buffer, size_t bytes);
} solar_os_native_code_api_v1_t;
