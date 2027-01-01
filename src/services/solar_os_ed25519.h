#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Strict Ed25519 (RFC 8032). A message is the concatenation of its parts, so
 * callers do not have to join buffers. Functions return false for a rejected
 * key or signature and when SHA-512 fails. */
typedef struct {
    const void *data;
    size_t size;
} solar_os_ed25519_part_t;

bool solar_os_ed25519_public(uint8_t public_key[32], const uint8_t seed[32]);
bool solar_os_ed25519_sign(uint8_t signature[64], const uint8_t seed[32],
    const solar_os_ed25519_part_t *parts, size_t count);
/* Rejects non-canonical and small-order public keys and R values, and S >= L,
 * like libsodium. */
bool solar_os_ed25519_verify(const uint8_t signature[64], const uint8_t public_key[32],
    const solar_os_ed25519_part_t *parts, size_t count);
bool solar_os_ed25519_check_public(const uint8_t public_key[32]);
