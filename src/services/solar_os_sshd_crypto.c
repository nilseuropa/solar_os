/* PSA-backed crypto primitives for the SSH transport core. The same calls
 * run on device (ESP32 hardware acceleration) and in host tests. */

#include "solar_os_sshd_internal.h"

#include <stdbool.h>
#include <string.h>

#include "psa/crypto.h"

int sshd_crypto_random(uint8_t *out, size_t len)
{
    if (psa_generate_random(out, len) != PSA_SUCCESS) {
        return SSHD_ERR_CRYPTO;
    }
    return SSHD_OK;
}

int sshd_crypto_sha256(const uint8_t *data, size_t len, uint8_t out[SSHD_SHA256_LEN])
{
    size_t digest_len = 0;
    if (psa_hash_compute(PSA_ALG_SHA_256, data, len, out, SSHD_SHA256_LEN,
                         &digest_len) != PSA_SUCCESS ||
        digest_len != SSHD_SHA256_LEN) {
        return SSHD_ERR_CRYPTO;
    }
    return SSHD_OK;
}

int sshd_crypto_sha256_multi(const uint8_t *a, size_t a_len,
                             const uint8_t *b, size_t b_len,
                             const uint8_t *c, size_t c_len,
                             uint8_t out[SSHD_SHA256_LEN])
{
    size_t digest_len = 0;
    psa_hash_operation_t op = PSA_HASH_OPERATION_INIT;
    if (psa_hash_setup(&op, PSA_ALG_SHA_256) != PSA_SUCCESS) {
        return SSHD_ERR_CRYPTO;
    }
    psa_status_t status = PSA_SUCCESS;
    if (a != NULL && a_len > 0) {
        status = psa_hash_update(&op, a, a_len);
    }
    if (status == PSA_SUCCESS && b != NULL && b_len > 0) {
        status = psa_hash_update(&op, b, b_len);
    }
    if (status == PSA_SUCCESS && c != NULL && c_len > 0) {
        status = psa_hash_update(&op, c, c_len);
    }
    if (status == PSA_SUCCESS) {
        status = psa_hash_finish(&op, out, SSHD_SHA256_LEN, &digest_len);
    } else {
        (void)psa_hash_abort(&op);
    }
    if (status != PSA_SUCCESS || digest_len != SSHD_SHA256_LEN) {
        return SSHD_ERR_CRYPTO;
    }
    return SSHD_OK;
}

int sshd_crypto_sha256_start(sshd_crypto_sha256_t *ctx)
{
    ctx->op = psa_hash_operation_init();
    ctx->started = false;
    if (psa_hash_setup(&ctx->op, PSA_ALG_SHA_256) != PSA_SUCCESS) {
        return SSHD_ERR_CRYPTO;
    }
    ctx->started = true;
    return SSHD_OK;
}

int sshd_crypto_sha256_update(sshd_crypto_sha256_t *ctx,
                              const uint8_t *data, size_t len)
{
    if (psa_hash_update(&ctx->op, data, len) != PSA_SUCCESS) {
        return SSHD_ERR_CRYPTO;
    }
    return SSHD_OK;
}

int sshd_crypto_sha256_finish(sshd_crypto_sha256_t *ctx,
                              uint8_t out[SSHD_SHA256_LEN])
{
    size_t digest_len = 0;
    if (psa_hash_finish(&ctx->op, out, SSHD_SHA256_LEN, &digest_len) !=
            PSA_SUCCESS ||
        digest_len != SSHD_SHA256_LEN) {
        return SSHD_ERR_CRYPTO;
    }
    ctx->started = false;
    return SSHD_OK;
}

void sshd_crypto_sha256_abort(sshd_crypto_sha256_t *ctx)
{
    if (ctx->started) {
        (void)psa_hash_abort(&ctx->op);
        ctx->started = false;
    }
}

/* ---- ECDH ---- */

static int ecdh_key_attributes(bool p256, psa_key_attributes_t *attributes)
{
    psa_set_key_usage_flags(attributes,
                            PSA_KEY_USAGE_DERIVE | PSA_KEY_USAGE_EXPORT);
    psa_set_key_algorithm(attributes, PSA_ALG_ECDH);
    if (p256) {
        psa_set_key_type(attributes,
                         PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
        psa_set_key_bits(attributes, 256);
    } else {
        psa_set_key_type(attributes,
                         PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_MONTGOMERY));
        psa_set_key_bits(attributes, 255);
    }
    return SSHD_OK;
}

int sshd_crypto_x25519_generate(psa_key_id_t *key, uint8_t pub[SSHD_X25519_LEN])
{
    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    ecdh_key_attributes(false, &attributes);
    size_t pub_len = 0;
    if (psa_generate_key(&attributes, key) != PSA_SUCCESS ||
        psa_export_public_key(*key, pub, SSHD_X25519_LEN, &pub_len) != PSA_SUCCESS ||
        pub_len != SSHD_X25519_LEN) {
        return SSHD_ERR_CRYPTO;
    }
    return SSHD_OK;
}

int sshd_crypto_x25519_shared(psa_key_id_t key,
                              const uint8_t *peer, size_t peer_len,
                              uint8_t shared[SSHD_X25519_LEN])
{
    size_t shared_len = 0;
    if (psa_raw_key_agreement(PSA_ALG_ECDH, key, peer, peer_len,
                              shared, SSHD_X25519_LEN,
                              &shared_len) != PSA_SUCCESS ||
        shared_len != SSHD_X25519_LEN) {
        return SSHD_ERR_CRYPTO;
    }
    return SSHD_OK;
}

int sshd_crypto_p256_generate(psa_key_id_t *key, uint8_t pub[SSHD_P256_POINT_LEN])
{
    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    ecdh_key_attributes(true, &attributes);
    size_t pub_len = 0;
    if (psa_generate_key(&attributes, key) != PSA_SUCCESS ||
        psa_export_public_key(*key, pub, SSHD_P256_POINT_LEN, &pub_len) != PSA_SUCCESS ||
        pub_len != SSHD_P256_POINT_LEN) {
        return SSHD_ERR_CRYPTO;
    }
    return SSHD_OK;
}

int sshd_crypto_p256_shared(psa_key_id_t key,
                            const uint8_t *peer, size_t peer_len,
                            uint8_t shared[SSHD_SHA256_LEN])
{
    size_t shared_len = 0;
    if (psa_raw_key_agreement(PSA_ALG_ECDH, key, peer, peer_len,
                              shared, SSHD_SHA256_LEN,
                              &shared_len) != PSA_SUCCESS ||
        shared_len != SSHD_SHA256_LEN) {
        return SSHD_ERR_CRYPTO;
    }
    return SSHD_OK;
}

/* ---- host key ---- */

int sshd_crypto_ecdsa_generate_key(psa_key_id_t *key,
                                   uint8_t pub[SSHD_P256_POINT_LEN])
{
    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attributes,
                     PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&attributes, 256);
    psa_set_key_usage_flags(&attributes,
                            PSA_KEY_USAGE_SIGN_HASH | PSA_KEY_USAGE_EXPORT);
    psa_set_key_algorithm(&attributes, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
    size_t pub_len = 0;
    if (psa_generate_key(&attributes, key) != PSA_SUCCESS ||
        psa_export_public_key(*key, pub, SSHD_P256_POINT_LEN, &pub_len) != PSA_SUCCESS ||
        pub_len != SSHD_P256_POINT_LEN) {
        return SSHD_ERR_CRYPTO;
    }
    return SSHD_OK;
}

int sshd_crypto_ecdsa_import_scalar(const uint8_t scalar[SSHD_P256_SCALAR_LEN],
                                    psa_key_id_t *key,
                                    uint8_t pub[SSHD_P256_POINT_LEN])
{
    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attributes,
                     PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&attributes, 256);
    psa_set_key_usage_flags(&attributes,
                            PSA_KEY_USAGE_SIGN_HASH | PSA_KEY_USAGE_EXPORT);
    psa_set_key_algorithm(&attributes, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
    size_t pub_len = 0;
    if (psa_import_key(&attributes, scalar, SSHD_P256_SCALAR_LEN, key) != PSA_SUCCESS ||
        psa_export_public_key(*key, pub, SSHD_P256_POINT_LEN, &pub_len) != PSA_SUCCESS ||
        pub_len != SSHD_P256_POINT_LEN) {
        return SSHD_ERR_CRYPTO;
    }
    return SSHD_OK;
}

int sshd_crypto_ecdsa_sign_key(psa_key_id_t key,
                               const uint8_t hash[SSHD_SHA256_LEN],
                               uint8_t sig_r_s[SSHD_SHA256_LEN * 2])
{
    size_t sig_len = 0;
    if (psa_sign_hash(key, PSA_ALG_ECDSA(PSA_ALG_SHA_256),
                      hash, SSHD_SHA256_LEN,
                      sig_r_s, SSHD_SHA256_LEN * 2,
                      &sig_len) != PSA_SUCCESS ||
        sig_len != SSHD_SHA256_LEN * 2) {
        return SSHD_ERR_CRYPTO;
    }
    return SSHD_OK;
}

int sshd_crypto_ecdsa_export_scalar(psa_key_id_t key,
                                    uint8_t scalar[SSHD_P256_SCALAR_LEN])
{
    size_t scalar_len = 0;
    if (psa_export_key(key, scalar, SSHD_P256_SCALAR_LEN,
                       &scalar_len) != PSA_SUCCESS ||
        scalar_len != SSHD_P256_SCALAR_LEN) {
        return SSHD_ERR_CRYPTO;
    }
    return SSHD_OK;
}

int sshd_crypto_ecdsa_verify_raw(const uint8_t pub[SSHD_P256_POINT_LEN],
                                 const uint8_t hash[SSHD_SHA256_LEN],
                                 const uint8_t *sig_r_s, size_t sig_len)
{
    if (sig_len != SSHD_SHA256_LEN * 2) {
        return SSHD_ERR_ARGUMENT;
    }
    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attributes,
                     PSA_KEY_TYPE_ECC_PUBLIC_KEY(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&attributes, 256);
    psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_VERIFY_HASH);
    psa_set_key_algorithm(&attributes, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
    psa_key_id_t key = PSA_KEY_ID_NULL;
    if (psa_import_key(&attributes, pub, SSHD_P256_POINT_LEN, &key) != PSA_SUCCESS) {
        return SSHD_ERR_CRYPTO;
    }
    const psa_status_t status = psa_verify_hash(key, PSA_ALG_ECDSA(PSA_ALG_SHA_256),
                                                hash, SSHD_SHA256_LEN,
                                                sig_r_s, sig_len);
    psa_destroy_key(key);
    if (status != PSA_SUCCESS) {
        return SSHD_ERR_PROTOCOL;
    }
    return SSHD_OK;
}

int sshd_crypto_rsa_verify_hash(const uint8_t *modulus, size_t modulus_len,
                                const uint8_t *exponent, size_t exponent_len,
                                const uint8_t *hash, size_t hash_len,
                                bool sha512,
                                const uint8_t *sig, size_t sig_len)
{
    uint8_t der[768];
    size_t der_len = 0;
    if (sshd_keys_rsa_pkcs1_der(modulus, modulus_len,
                                exponent, exponent_len,
                                der, sizeof(der), &der_len) != SSHD_OK) {
        return SSHD_ERR_ARGUMENT;
    }
    const psa_algorithm_t alg = PSA_ALG_RSA_PKCS1V15_SIGN(sha512 ?
                                                              PSA_ALG_SHA_512 :
                                                              PSA_ALG_SHA_256);
    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attributes, PSA_KEY_TYPE_RSA_PUBLIC_KEY);
    psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_VERIFY_HASH);
    psa_set_key_algorithm(&attributes, alg);
    psa_key_id_t key = PSA_KEY_ID_NULL;
    if (psa_import_key(&attributes, der, der_len, &key) != PSA_SUCCESS) {
        return SSHD_ERR_PROTOCOL;
    }
    const psa_status_t status = psa_verify_hash(key, alg, hash, hash_len,
                                                sig, sig_len);
    psa_destroy_key(key);
    if (status != PSA_SUCCESS) {
        return SSHD_ERR_PROTOCOL;
    }
    return SSHD_OK;
}

void sshd_crypto_key_destroy(psa_key_id_t key)
{
    if (key != PSA_KEY_ID_NULL) {
        psa_destroy_key(key);
    }
}
