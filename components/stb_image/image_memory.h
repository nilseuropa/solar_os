#pragma once

#include <stddef.h>

#ifdef ESP_PLATFORM
#include "services/solar_os_memory.h"
#else
#include "esp_heap_caps.h"
#endif

static inline void *solar_os_image_alloc(size_t size)
{
#ifdef ESP_PLATFORM
    return solar_os_memory_alloc(size, SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "image.decode");
#else
    void *ptr = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return ptr ? ptr : heap_caps_malloc(size, MALLOC_CAP_8BIT);
#endif
}

static inline void solar_os_image_free(void *ptr)
{
#ifdef ESP_PLATFORM
    solar_os_memory_free(ptr);
#else
    heap_caps_free(ptr);
#endif
}
