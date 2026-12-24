#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "solar_os_native_osc_abi.h"

#define SOLAR_OS_OSC_TCP_HEADER_BYTES 4U

static inline uint32_t osc_read_u32(const uint8_t *data)
{
    return ((uint32_t)data[0] << 24U) | ((uint32_t)data[1] << 16U) |
           ((uint32_t)data[2] << 8U) | (uint32_t)data[3];
}

static inline void osc_write_u32(uint8_t *data, uint32_t value)
{
    data[0] = (uint8_t)(value >> 24U);
    data[1] = (uint8_t)(value >> 16U);
    data[2] = (uint8_t)(value >> 8U);
    data[3] = (uint8_t)value;
}

static inline bool osc_tcp_size_valid(uint32_t size)
{
    return size != 0U && size <= SOLAR_OS_OSC_PACKET_MAX && (size & 3U) == 0U;
}
