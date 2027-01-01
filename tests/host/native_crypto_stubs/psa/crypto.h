#pragma once
/* The part of PSA Crypto that the native crypto service and Ed25519 use, on
 * OpenSSL. It checks the declared key usage and algorithm like the real one. */
#include <stddef.h>
#include <stdint.h>

typedef int psa_status_t;
typedef uint32_t psa_key_id_t, psa_algorithm_t, psa_key_usage_t;
typedef uint16_t psa_key_type_t;
typedef struct { psa_key_type_t type; size_t bits; psa_key_usage_t usage; psa_algorithm_t algorithm; } psa_key_attributes_t;
typedef struct { void *context; int seal; } psa_aead_operation_t;
typedef struct { void *context; } psa_hash_operation_t;

#define PSA_SUCCESS 0
#define PSA_ERROR_GENERIC_ERROR (-132)
#define PSA_ERROR_NOT_PERMITTED (-133)
#define PSA_ERROR_INVALID_ARGUMENT (-135)
#define PSA_ERROR_INSUFFICIENT_MEMORY (-141)
#define PSA_ERROR_INVALID_SIGNATURE (-149)
#define PSA_KEY_ATTRIBUTES_INIT {0}
#define PSA_AEAD_OPERATION_INIT {0}
#define PSA_HASH_OPERATION_INIT {0}
#define PSA_ECC_FAMILY_SECP_R1 0x12
#define PSA_KEY_TYPE_AES 0x2400
#define PSA_KEY_TYPE_RSA_PUBLIC_KEY 0x4001
#define PSA_KEY_TYPE_ECC_KEY_PAIR(family) (0x7100 | (family))
#define PSA_KEY_TYPE_ECC_PUBLIC_KEY(family) (0x4100 | (family))
#define PSA_KEY_USAGE_ENCRYPT 0x100U
#define PSA_KEY_USAGE_DECRYPT 0x200U
#define PSA_KEY_USAGE_SIGN_MESSAGE 0x400U
#define PSA_KEY_USAGE_VERIFY_MESSAGE 0x800U
#define PSA_KEY_USAGE_DERIVE 0x4000U
#define PSA_ALG_SHA_256 0x02000009U
#define PSA_ALG_SHA_512 0x0200000bU
#define PSA_ALG_GCM 0x05500200U
#define PSA_ALG_ECDH 0x09020000U
#define PSA_ALG_ECDSA(hash) (0x06000600U | ((hash) & 0xffU))
#define PSA_ALG_DETERMINISTIC_ECDSA(hash) (0x06000700U | ((hash) & 0xffU))
#define PSA_ALG_RSA_PKCS1V15_SIGN(hash) (0x06000200U | ((hash) & 0xffU))

#define psa_set_key_type(attributes, value) ((attributes)->type = (value))
#define psa_set_key_bits(attributes, value) ((attributes)->bits = (value))
#define psa_set_key_usage_flags(attributes, value) ((attributes)->usage = (value))
#define psa_set_key_algorithm(attributes, value) ((attributes)->algorithm = (value))

psa_status_t psa_crypto_init(void);
psa_status_t psa_import_key(const psa_key_attributes_t *attributes, const uint8_t *data, size_t size, psa_key_id_t *id);
psa_status_t psa_destroy_key(psa_key_id_t id);
psa_status_t psa_export_public_key(psa_key_id_t id, uint8_t *data, size_t capacity, size_t *size);
psa_status_t psa_raw_key_agreement(psa_algorithm_t algorithm, psa_key_id_t id, const uint8_t *peer, size_t peer_size,
    uint8_t *output, size_t capacity, size_t *size);
psa_status_t psa_sign_message(psa_key_id_t id, psa_algorithm_t algorithm, const uint8_t *input, size_t size,
    uint8_t *signature, size_t capacity, size_t *signature_size);
psa_status_t psa_verify_message(psa_key_id_t id, psa_algorithm_t algorithm, const uint8_t *input, size_t size,
    const uint8_t *signature, size_t signature_size);
psa_status_t psa_aead_encrypt_setup(psa_aead_operation_t *operation, psa_key_id_t id, psa_algorithm_t algorithm);
psa_status_t psa_aead_decrypt_setup(psa_aead_operation_t *operation, psa_key_id_t id, psa_algorithm_t algorithm);
psa_status_t psa_aead_set_lengths(psa_aead_operation_t *operation, size_t ad_size, size_t size);
psa_status_t psa_aead_set_nonce(psa_aead_operation_t *operation, const uint8_t *nonce, size_t size);
psa_status_t psa_aead_update_ad(psa_aead_operation_t *operation, const uint8_t *ad, size_t size);
psa_status_t psa_aead_update(psa_aead_operation_t *operation, const uint8_t *input, size_t size, uint8_t *output,
    size_t capacity, size_t *written);
psa_status_t psa_aead_finish(psa_aead_operation_t *operation, uint8_t *output, size_t capacity, size_t *written,
    uint8_t *tag, size_t tag_capacity, size_t *tag_size);
psa_status_t psa_aead_verify(psa_aead_operation_t *operation, uint8_t *output, size_t capacity, size_t *written,
    const uint8_t *tag, size_t tag_size);
psa_status_t psa_aead_abort(psa_aead_operation_t *operation);
psa_status_t psa_hash_setup(psa_hash_operation_t *operation, psa_algorithm_t algorithm);
psa_status_t psa_hash_update(psa_hash_operation_t *operation, const uint8_t *input, size_t size);
psa_status_t psa_hash_finish(psa_hash_operation_t *operation, uint8_t *digest, size_t capacity, size_t *size);
psa_status_t psa_hash_abort(psa_hash_operation_t *operation);
