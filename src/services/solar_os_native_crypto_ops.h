#pragma once
#include "solar_os_native_crypto_abi.h"

int solar_os_native_crypto_sha512(const void *bytes, size_t size, uint8_t digest[64]);
int solar_os_native_crypto_hmac_open(uint32_t digest, const void *key, size_t key_size, solar_os_native_handle_t *id);
int solar_os_native_crypto_hmac_update(solar_os_native_handle_t id, const void *bytes, size_t size);
int solar_os_native_crypto_hmac_finish(solar_os_native_handle_t id, uint8_t *digest, size_t capacity);
int solar_os_native_crypto_aes_cbc(bool encrypt, const uint8_t *key, size_t key_size, const uint8_t iv[16],
    const uint8_t *input, size_t size, uint8_t *output);
int solar_os_native_crypto_secure_random(uint8_t *bytes, size_t size);
int solar_os_native_crypto_secure_random_reseed(void);
/* Implemented in solar_os_native_crypto_primitives.c. */
int solar_os_native_crypto_aes_ctr_open(const uint8_t *key, size_t key_size, const uint8_t counter[16],
    solar_os_native_handle_t *id);
int solar_os_native_crypto_aes_ctr_update(solar_os_native_handle_t id, const uint8_t *input, size_t size,
    uint8_t *output);
int solar_os_native_crypto_chacha20(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12],
    const uint8_t *input, size_t size, uint8_t *output);
int solar_os_native_crypto_poly1305(const uint8_t key[32], const void *data, size_t size, uint8_t tag[16]);
int solar_os_native_crypto_aead_seal(uint32_t algorithm, const uint8_t *key, size_t key_size,
    const uint8_t nonce[12], const uint8_t *ad, size_t ad_size, const uint8_t *input, size_t size,
    uint8_t *output, uint8_t tag[16]);
int solar_os_native_crypto_aead_open(uint32_t algorithm, const uint8_t *key, size_t key_size,
    const uint8_t nonce[12], const uint8_t *ad, size_t ad_size, const uint8_t *input, size_t size,
    uint8_t *output, const uint8_t tag[16]);
int solar_os_native_crypto_key_public(uint32_t type, const uint8_t secret[32], uint8_t *public_key,
    size_t capacity);
int solar_os_native_crypto_key_agree(uint32_t type, const uint8_t secret[32], const uint8_t *peer,
    size_t peer_size, uint8_t shared[32]);
int solar_os_native_crypto_sign(uint32_t type, const uint8_t secret[32], const void *data, size_t size,
    uint8_t signature[64]);
int solar_os_native_crypto_verify(uint32_t type, const uint8_t *public_key, size_t public_size,
    const void *data, size_t size, const uint8_t signature[64]);
int solar_os_native_crypto_verify_rsa(uint32_t digest, const uint8_t *modulus, size_t modulus_size,
    const uint8_t *exponent, size_t exponent_size, const void *data, size_t size,
    const uint8_t *signature, size_t signature_size);
