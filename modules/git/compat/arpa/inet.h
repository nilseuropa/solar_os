#pragma once
#include <stdint.h>
/* The native Git transport is supplied by SolarOS. Git's on-disk formats
 * still need network byte order conversions. ESP32-S3 is little endian. */
#define htons(value) __builtin_bswap16((uint16_t)(value))
#define ntohs(value) htons(value)
#define htonl(value) __builtin_bswap32((uint32_t)(value))
#define ntohl(value) htonl(value)
