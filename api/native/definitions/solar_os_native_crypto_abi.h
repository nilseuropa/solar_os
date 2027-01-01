#pragma once
#include "solar_os_native_service_abi.h"
#define SOLAR_OS_NATIVE_CRYPTO_SERVICE "crypto"
#define SOLAR_OS_NATIVE_CRYPTO_ABI 1U
#define SOLAR_OS_NATIVE_CRYPTO_SHA256 1U
#define SOLAR_OS_NATIVE_CRYPTO_SHA512 2U
/* aead_seal and aead_open algorithms. */
#define SOLAR_OS_NATIVE_CRYPTO_AEAD_AES_GCM 1U
#define SOLAR_OS_NATIVE_CRYPTO_AEAD_CHACHA20_POLY1305 2U
/* Asymmetric key types. */
#define SOLAR_OS_NATIVE_CRYPTO_KEY_X25519 1U
#define SOLAR_OS_NATIVE_CRYPTO_KEY_ED25519 2U
#define SOLAR_OS_NATIVE_CRYPTO_KEY_P256 3U

/* SHA-256 and random-generator state stays in the host. A successful hash_finish
 * ends that hash stream; start may reset it. Closing a handle frees its state.
 * No callback or input pointer is retained. Serialize operations on each token.
 * Caller buffers retain their ordinary C lifetime/size requirements. Random
 * reads split provider-sized requests internally. Close every token before exit. */
typedef struct {
    uint32_t abi_version, struct_size;
    int (*hash_create)(solar_os_native_handle_t *hash);
    int (*hash_start)(solar_os_native_handle_t hash);
    int (*hash_update)(solar_os_native_handle_t hash, const void *bytes, size_t size);
    int (*hash_finish)(solar_os_native_handle_t hash, uint8_t digest[32]);
    int (*hash_once)(const void *bytes, size_t size, uint8_t digest[32]);
    int (*close)(solar_os_native_handle_t handle);
    int (*random)(uint8_t *bytes, size_t size);
    int (*random_create)(const char *personalization, solar_os_native_handle_t *rng);
    int (*random_read)(solar_os_native_handle_t rng, uint8_t *bytes, size_t size);
    bool (*hash_hex_valid)(const char *hex);
    int (*bytes_to_hex)(const uint8_t *bytes, size_t size, char *hex, size_t capacity);
    int (*hex_to_bytes)(const char *hex, uint8_t *bytes, size_t size);
    bool (*hash_matches_hex)(const uint8_t digest[32], const char *hex);
    int (*base64_decode)(const char *text, uint8_t *bytes, size_t capacity, size_t *size);
    int (*verify_p256_sha256)(const char *pem, const void *data, size_t size,
        const uint8_t *signature, size_t signature_size);
    /* Overwrite secret material before the caller releases its buffer. */
    void (*wipe)(void *bytes, size_t size);
    /* Standard primitives for interoperating with existing protocols. AES
     * CBC accepts an exact block multiple without padding, and leaves the IV
     * unchanged. HMAC finish resets the state for a new message with the same
     * key. Close HMAC handles through close(). */
    int (*hash_clone)(solar_os_native_handle_t destination, solar_os_native_handle_t source);
    int (*sha512)(const void *bytes, size_t size, uint8_t digest[64]);
    int (*hmac_open)(uint32_t digest, const void *key, size_t key_size, solar_os_native_handle_t *handle);
    int (*hmac_update)(solar_os_native_handle_t handle, const void *bytes, size_t size);
    int (*hmac_finish)(solar_os_native_handle_t handle, uint8_t *digest, size_t capacity);
    int (*aes_cbc)(bool encrypt, const uint8_t *key, size_t key_size, const uint8_t iv[16],
        const uint8_t *input, size_t size, uint8_t *output);
    /* A host-managed DRBG with a hardware entropy source, including while
     * Wi-Fi and Bluetooth are off. Failure must be handled before using any
     * output. Reseed after a platform entropy-source change when requested. */
    int (*secure_random)(uint8_t *bytes, size_t size);
    int (*secure_random_reseed)(void);
    /* Primitives for modules that implement their own protocol, such as SSH.
     * Output may overwrite input when both start at the same address. A
     * rejected tag, signature, key or peer returns SOLAR_OS_NATIVE_ERROR_FAILED;
     * an unknown algorithm or key type returns SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED.
     *
     * AES-CTR takes a 16- or 32-byte key and the first big-endian counter
     * block. The handle keeps its position between updates of any size; close
     * it through close(). */
    int (*aes_ctr_open)(const uint8_t *key, size_t key_size, const uint8_t counter[16],
        solar_os_native_handle_t *handle);
    int (*aes_ctr_update)(solar_os_native_handle_t handle, const uint8_t *input, size_t size,
        uint8_t *output);
    /* ChaCha20 with the RFC 8439 block layout, and Poly1305 with a one-time
     * key. Neither authenticates on its own: use aead_seal unless an existing
     * protocol needs another construction. ChaCha20 rejects lengths that
     * exceed the remaining block-counter range. */
    int (*chacha20)(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12],
        const uint8_t *input, size_t size, uint8_t *output);
    int (*poly1305)(const uint8_t key[32], const void *data, size_t size, uint8_t tag[16]);
    /* AEAD with a 12-byte nonce and a 16-byte tag. AES-GCM takes a 16- or
     * 32-byte key, ChaCha20-Poly1305 a 32-byte key. Never repeat a nonce under
     * one key. When aead_open fails the output is cleared, including input
     * that shares its buffer. */
    int (*aead_seal)(uint32_t algorithm, const uint8_t *key, size_t key_size, const uint8_t nonce[12],
        const uint8_t *ad, size_t ad_size, const uint8_t *input, size_t size, uint8_t *output, uint8_t tag[16]);
    int (*aead_open)(uint32_t algorithm, const uint8_t *key, size_t key_size, const uint8_t nonce[12],
        const uint8_t *ad, size_t ad_size, const uint8_t *input, size_t size, uint8_t *output, const uint8_t tag[16]);
    /* Create a 32-byte secret with secure_random; a P-256 secret outside the
     * group order is rejected. Public keys take 32 bytes, or 65 for P-256
     * (uncompressed SEC 1 point). key_agree supports X25519 and P-256 and
     * returns the raw shared value, which the protocol must still hash. */
    int (*key_public)(uint32_t type, const uint8_t secret[32], uint8_t *public_key, size_t capacity);
    int (*key_agree)(uint32_t type, const uint8_t secret[32], const uint8_t *peer, size_t peer_size,
        uint8_t shared[32]);
    /* Ed25519, or ECDSA P-256 over SHA-256(data) with an r || s signature.
     * Ed25519 verification also rejects small-order and non-canonical keys. */
    int (*sign)(uint32_t type, const uint8_t secret[32], const void *data, size_t size,
        uint8_t signature[64]);
    int (*verify)(uint32_t type, const uint8_t *public_key, size_t public_size, const void *data,
        size_t size, const uint8_t signature[64]);
    /* RSA PKCS #1 v1.5 with SHA-256 or SHA-512 and a 2048- to 4096-bit
     * modulus. Numbers are big endian; leading zeros are accepted. */
    int (*verify_rsa)(uint32_t digest, const uint8_t *modulus, size_t modulus_size, const uint8_t *exponent,
        size_t exponent_size, const void *data, size_t size, const uint8_t *signature, size_t signature_size);
} solar_os_native_crypto_api_v1_t;
