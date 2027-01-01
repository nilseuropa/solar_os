/*
 * SC2 portable core: strict Ed25519 on top of src/services/solar_os_ed25519.c,
 * which applies the checks libsodium (>= 1.0.16, non-compat build) applies:
 *   - S is canonical (S < L), so S + L malleations are rejected;
 *   - the public key is a canonical encoding (y < p), decodes, and is not
 *     of small order;
 *   - R is a canonical encoding, decodes, and is not of small order.
 * SPDX-License-Identifier: MIT
 */
#include "sc2_crypto.h"

#include <stddef.h>

#include "solar_os_ed25519.h"

/* Both describe a buffer as a pointer and a length, so arrays are passed on. */
_Static_assert(sizeof(sc2_part_t) == sizeof(solar_os_ed25519_part_t) &&
                   offsetof(sc2_part_t, ptr) == offsetof(solar_os_ed25519_part_t, data) &&
                   offsetof(sc2_part_t, len) == offsetof(solar_os_ed25519_part_t, size),
               "message part layout");

int sc2_ed25519_public(uint8_t pub[SC2_KEY_LEN], const uint8_t seed[SC2_KEY_LEN])
{
    if (pub == NULL || seed == NULL) {
        return SC2_ERR_ARG;
    }
    return solar_os_ed25519_public(pub, seed) ? SC2_OK : SC2_ERR_BACKEND;
}

int sc2_ed25519_generate(uint8_t seed[SC2_KEY_LEN], uint8_t pub[SC2_KEY_LEN], const sc2_rng_t *rng)
{
    if (seed == NULL || pub == NULL) {
        return SC2_ERR_ARG;
    }
    int rc = sc2_random(rng, seed, SC2_KEY_LEN);
    if (rc != SC2_OK) {
        return rc;
    }
    return sc2_ed25519_public(pub, seed);
}

static int parts_valid(const sc2_part_t *parts, size_t count)
{
    if (parts == NULL && count != 0) {
        return 0;
    }
    for (size_t i = 0; i < count; i++) {
        if (parts[i].ptr == NULL && parts[i].len != 0) {
            return 0;
        }
    }
    return 1;
}

int sc2_ed25519_sign_parts(uint8_t sig[SC2_SIG_LEN], const sc2_part_t *parts, size_t count,
                           const uint8_t seed[SC2_KEY_LEN])
{
    if (sig == NULL || seed == NULL || !parts_valid(parts, count)) {
        return SC2_ERR_ARG;
    }
    return solar_os_ed25519_sign(sig, seed, (const solar_os_ed25519_part_t *)(const void *)parts, count)
               ? SC2_OK
               : SC2_ERR_BACKEND;
}

int sc2_ed25519_sign(uint8_t sig[SC2_SIG_LEN], const uint8_t *msg, size_t len, const uint8_t seed[SC2_KEY_LEN])
{
    sc2_part_t part = {msg, len};
    return sc2_ed25519_sign_parts(sig, &part, 1, seed);
}

int sc2_ed25519_check_public(const uint8_t pub[SC2_KEY_LEN])
{
    if (pub == NULL) {
        return SC2_ERR_ARG;
    }
    return solar_os_ed25519_check_public(pub) ? SC2_OK : SC2_ERR_KEY;
}

int sc2_ed25519_verify_parts(const uint8_t sig[SC2_SIG_LEN], const sc2_part_t *parts, size_t count,
                             const uint8_t pub[SC2_KEY_LEN])
{
    if (sig == NULL || pub == NULL || !parts_valid(parts, count)) {
        return SC2_ERR_ARG;
    }
    if (solar_os_ed25519_verify(sig, pub, (const solar_os_ed25519_part_t *)(const void *)parts, count)) {
        return SC2_OK;
    }
    /* Tell an unusable key from a bad signature. */
    return solar_os_ed25519_check_public(pub) ? SC2_ERR_AUTH : SC2_ERR_KEY;
}

int sc2_ed25519_verify(const uint8_t sig[SC2_SIG_LEN], const uint8_t *msg, size_t len,
                       const uint8_t pub[SC2_KEY_LEN])
{
    sc2_part_t part = {msg, len};
    return sc2_ed25519_verify_parts(sig, &part, 1, pub);
}
