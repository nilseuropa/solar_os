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
