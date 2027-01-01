/* The native crypto service's ciphers, key agreement and signatures, run on
 * the host with OpenSSL behind the SDK interfaces they call. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/ec.h>
#include <openssl/ecdsa.h>
#include <openssl/evp.h>
#include <openssl/param_build.h>
#include <openssl/x509.h>
#include "native_crypto_vectors.h"
#include "psa/crypto.h"
#include "solar_os_memory.h"
#include "solar_os_native_crypto_ops.h"
#include "solar_os_native_handles.h"

static unsigned allocations, keys, contexts;
static bool fail_allocation, fail_psa;

void *solar_os_memory_calloc(size_t count, size_t bytes, solar_os_memory_class_t memory, const char *owner)
{
    assert(memory == SOLAR_OS_MEMORY_EXTERNAL_PREFERRED && owner);
    if (fail_allocation) return NULL;
    allocations++;
    return calloc(count, bytes);
}
void solar_os_memory_free(void *value) { if (value) allocations--; free(value); }

/* ---- One-slot handle registry ---- */

static void *slot_value;
static uint32_t slot_kind, slot_id;
static solar_os_native_handle_destroy_fn slot_destroy;
static bool slot_busy;

int solar_os_native_handle_create(uint32_t kind, void *value, solar_os_native_handle_destroy_fn destroy,
    solar_os_native_handle_t *id)
{
    if (slot_value) return SOLAR_OS_NATIVE_ERROR_NO_MEMORY;
    slot_value = value; slot_kind = kind; slot_destroy = destroy;
    *id = ++slot_id;
    return SOLAR_OS_NATIVE_OK;
}
int solar_os_native_handle_acquire_exclusive(solar_os_native_handle_t id, uint32_t kind, void **state)
{
    if (!slot_value || id != slot_id || kind != slot_kind) return SOLAR_OS_NATIVE_ERROR_NOT_FOUND;
    assert(!slot_busy);
    slot_busy = true;
    *state = slot_value;
    return SOLAR_OS_NATIVE_OK;
}
void solar_os_native_handle_release_exclusive(solar_os_native_handle_t id) { assert(slot_busy && id == slot_id); slot_busy = false; }
static int slot_close(solar_os_native_handle_t id)
{
    if (!slot_value || id != slot_id) return SOLAR_OS_NATIVE_ERROR_NOT_FOUND;
    void *value = slot_value;
    slot_value = NULL;
    return slot_destroy(value);
}

/* ---- PSA Crypto on OpenSSL ---- */

static struct { bool used; psa_key_attributes_t attributes; uint8_t data[600]; size_t size; } slot[4];

psa_status_t psa_crypto_init(void) { return fail_psa ? PSA_ERROR_GENERIC_ERROR : PSA_SUCCESS; }
psa_status_t psa_import_key(const psa_key_attributes_t *attributes, const uint8_t *data, size_t size, psa_key_id_t *id)
{
    for (unsigned i = 0; i < 4; i++) if (!slot[i].used) {
        assert(size <= sizeof(slot[i].data));
        slot[i].used = true; slot[i].attributes = *attributes; slot[i].size = size;
        memcpy(slot[i].data, data, size);
        *id = i + 1U; keys++;
        return PSA_SUCCESS;
    }
    return PSA_ERROR_INSUFFICIENT_MEMORY;
}
psa_status_t psa_destroy_key(psa_key_id_t id)
{
    assert(id && slot[id - 1U].used);
    slot[id - 1U].used = false; keys--;
    return PSA_SUCCESS;
}
static bool allowed(psa_key_id_t id, psa_key_usage_t usage, psa_algorithm_t algorithm)
{
    const psa_key_attributes_t *a = &slot[id - 1U].attributes;
    return slot[id - 1U].used && (a->usage & usage) == usage && a->algorithm == algorithm;
}

/* Public point of a secret, uncompressed. */
static void p256_point(const uint8_t secret[32], uint8_t point[65])
{
    EC_GROUP *group = EC_GROUP_new_by_curve_name(NID_X9_62_prime256v1);
    EC_POINT *p = EC_POINT_new(group);
    BIGNUM *k = BN_bin2bn(secret, 32, NULL);
    assert(EC_POINT_mul(group, p, k, NULL, NULL, NULL));
    assert(EC_POINT_point2oct(group, p, POINT_CONVERSION_UNCOMPRESSED, point, 65, NULL) == 65);
    BN_clear_free(k); EC_POINT_free(p); EC_GROUP_free(group);
}
static EVP_PKEY *p256_key(const uint8_t *secret, const uint8_t point[65])
{
    EVP_PKEY *key = NULL;
    EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new_from_name(NULL, "EC", NULL);
    OSSL_PARAM_BLD *build = OSSL_PARAM_BLD_new();
    BIGNUM *k = secret ? BN_bin2bn(secret, 32, NULL) : NULL;
    OSSL_PARAM_BLD_push_utf8_string(build, OSSL_PKEY_PARAM_GROUP_NAME, "prime256v1", 0);
    OSSL_PARAM_BLD_push_octet_string(build, OSSL_PKEY_PARAM_PUB_KEY, point, 65);
    if (k) OSSL_PARAM_BLD_push_BN(build, OSSL_PKEY_PARAM_PRIV_KEY, k);
    OSSL_PARAM *params = OSSL_PARAM_BLD_to_param(build);
    EVP_PKEY_fromdata_init(ctx);
    if (EVP_PKEY_fromdata(ctx, &key, secret ? EVP_PKEY_KEYPAIR : EVP_PKEY_PUBLIC_KEY, params) != 1) key = NULL;
    OSSL_PARAM_free(params); OSSL_PARAM_BLD_free(build); BN_clear_free(k); EVP_PKEY_CTX_free(ctx);
    return key;
}
psa_status_t psa_export_public_key(psa_key_id_t id, uint8_t *data, size_t capacity, size_t *size)
{
    assert(slot[id - 1U].attributes.type == PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1) && capacity >= 65);
    p256_point(slot[id - 1U].data, data);
    *size = 65;
    return PSA_SUCCESS;
}
psa_status_t psa_raw_key_agreement(psa_algorithm_t algorithm, psa_key_id_t id, const uint8_t *peer, size_t peer_size,
    uint8_t *output, size_t capacity, size_t *size)
{
    if (!allowed(id, PSA_KEY_USAGE_DERIVE, algorithm)) return PSA_ERROR_NOT_PERMITTED;
    uint8_t point[65];
    p256_point(slot[id - 1U].data, point);
    assert(peer_size == 65);
    EVP_PKEY *own = p256_key(slot[id - 1U].data, point), *other = p256_key(NULL, peer);
    EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new(own, NULL);
    *size = capacity;
    const bool ok = other && EVP_PKEY_derive_init(ctx) == 1 && EVP_PKEY_derive_set_peer(ctx, other) == 1 &&
        EVP_PKEY_derive(ctx, output, size) == 1;
    EVP_PKEY_CTX_free(ctx); EVP_PKEY_free(own); EVP_PKEY_free(other);
    return ok ? PSA_SUCCESS : PSA_ERROR_INVALID_ARGUMENT;
}
psa_status_t psa_sign_message(psa_key_id_t id, psa_algorithm_t algorithm, const uint8_t *input, size_t size,
    uint8_t *signature, size_t capacity, size_t *signature_size)
{
    if (!allowed(id, PSA_KEY_USAGE_SIGN_MESSAGE, algorithm)) return PSA_ERROR_NOT_PERMITTED;
    assert(algorithm == PSA_ALG_DETERMINISTIC_ECDSA(PSA_ALG_SHA_256) && capacity == 64);
    uint8_t point[65], der[80];
    size_t der_size = sizeof(der);
    p256_point(slot[id - 1U].data, point);
    EVP_PKEY *key = p256_key(slot[id - 1U].data, point);
    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    assert(EVP_DigestSignInit(ctx, NULL, EVP_sha256(), NULL, key) == 1);
    assert(EVP_DigestSign(ctx, der, &der_size, input, size) == 1);
    const uint8_t *cursor = der;
    ECDSA_SIG *parsed = d2i_ECDSA_SIG(NULL, &cursor, (long)der_size);
    assert(BN_bn2binpad(ECDSA_SIG_get0_r(parsed), signature, 32) == 32);
    assert(BN_bn2binpad(ECDSA_SIG_get0_s(parsed), signature + 32, 32) == 32);
    *signature_size = 64;
    ECDSA_SIG_free(parsed); EVP_MD_CTX_free(ctx); EVP_PKEY_free(key);
    return PSA_SUCCESS;
}
psa_status_t psa_verify_message(psa_key_id_t id, psa_algorithm_t algorithm, const uint8_t *input, size_t size,
    const uint8_t *signature, size_t signature_size)
{
    if (!allowed(id, PSA_KEY_USAGE_VERIFY_MESSAGE, algorithm)) return PSA_ERROR_NOT_PERMITTED;
    const bool rsa = slot[id - 1U].attributes.type == PSA_KEY_TYPE_RSA_PUBLIC_KEY;
    const uint8_t *data = slot[id - 1U].data;
    uint8_t *der = NULL;
    size_t der_size = signature_size;
    EVP_PKEY *key;
    if (rsa) {
        key = d2i_PublicKey(EVP_PKEY_RSA, NULL, &data, (long)slot[id - 1U].size);
        assert(key && data == slot[id - 1U].data + slot[id - 1U].size);
        assert(signature_size == (size_t)EVP_PKEY_get_size(key));
    } else {
        assert(algorithm == PSA_ALG_ECDSA(PSA_ALG_SHA_256) && signature_size == 64);
        key = p256_key(NULL, data);
        ECDSA_SIG *value = ECDSA_SIG_new();
        ECDSA_SIG_set0(value, BN_bin2bn(signature, 32, NULL), BN_bin2bn(signature + 32, 32, NULL));
        der_size = (size_t)i2d_ECDSA_SIG(value, &der);
        ECDSA_SIG_free(value);
    }
    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    const bool sha512 = (algorithm & 0xffU) == (PSA_ALG_SHA_512 & 0xffU);
    const bool ok = key && EVP_DigestVerifyInit(ctx, NULL, sha512 ? EVP_sha512() : EVP_sha256(), NULL, key) == 1 &&
        EVP_DigestVerify(ctx, der ? der : signature, der_size, input, size) == 1;
    OPENSSL_free(der); EVP_MD_CTX_free(ctx); EVP_PKEY_free(key);
    return ok ? PSA_SUCCESS : PSA_ERROR_INVALID_SIGNATURE;
}

static psa_status_t gcm_setup(psa_aead_operation_t *operation, psa_key_id_t id, psa_algorithm_t algorithm, bool seal)
{
    if (!allowed(id, seal ? PSA_KEY_USAGE_ENCRYPT : PSA_KEY_USAGE_DECRYPT, algorithm)) return PSA_ERROR_NOT_PERMITTED;
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    contexts++;
    assert(EVP_CipherInit_ex(ctx, slot[id - 1U].size == 32 ? EVP_aes_256_gcm() : EVP_aes_128_gcm(), NULL,
        slot[id - 1U].data, NULL, seal) == 1);
    operation->context = ctx; operation->seal = seal;
    return PSA_SUCCESS;
}
psa_status_t psa_aead_encrypt_setup(psa_aead_operation_t *operation, psa_key_id_t id, psa_algorithm_t algorithm)
{ return gcm_setup(operation, id, algorithm, true); }
psa_status_t psa_aead_decrypt_setup(psa_aead_operation_t *operation, psa_key_id_t id, psa_algorithm_t algorithm)
{ return gcm_setup(operation, id, algorithm, false); }
psa_status_t psa_aead_set_lengths(psa_aead_operation_t *operation, size_t ad_size, size_t size)
{ (void)ad_size; (void)size; return operation->context ? PSA_SUCCESS : PSA_ERROR_GENERIC_ERROR; }
psa_status_t psa_aead_set_nonce(psa_aead_operation_t *operation, const uint8_t *nonce, size_t size)
{ assert(size == 12); return EVP_CipherInit_ex(operation->context, NULL, NULL, NULL, nonce, -1) == 1 ? PSA_SUCCESS : PSA_ERROR_GENERIC_ERROR; }
psa_status_t psa_aead_update_ad(psa_aead_operation_t *operation, const uint8_t *ad, size_t size)
{ int n; return EVP_CipherUpdate(operation->context, NULL, &n, ad, (int)size) == 1 ? PSA_SUCCESS : PSA_ERROR_GENERIC_ERROR; }
psa_status_t psa_aead_update(psa_aead_operation_t *operation, const uint8_t *input, size_t size, uint8_t *output,
    size_t capacity, size_t *written)
{
    int n;
    assert(capacity >= size);
    if (EVP_CipherUpdate(operation->context, output, &n, input, (int)size) != 1) return PSA_ERROR_GENERIC_ERROR;
    *written = (size_t)n;
    return PSA_SUCCESS;
}
psa_status_t psa_aead_finish(psa_aead_operation_t *operation, uint8_t *output, size_t capacity, size_t *written,
    uint8_t *tag, size_t tag_capacity, size_t *tag_size)
{
    int n;
    uint8_t last[16];
    (void)output; (void)capacity;
    assert(operation->seal && tag_capacity == 16);
    if (EVP_CipherFinal_ex(operation->context, last, &n) != 1 ||
        EVP_CIPHER_CTX_ctrl(operation->context, EVP_CTRL_GCM_GET_TAG, 16, tag) != 1) return PSA_ERROR_GENERIC_ERROR;
    *written = 0; *tag_size = 16;
    return PSA_SUCCESS;
}
psa_status_t psa_aead_verify(psa_aead_operation_t *operation, uint8_t *output, size_t capacity, size_t *written,
    const uint8_t *tag, size_t tag_size)
{
    int n;
    uint8_t last[16], copy[16];
    (void)output; (void)capacity;
    assert(!operation->seal && tag_size == 16);
    memcpy(copy, tag, 16);
    *written = 0;
    return EVP_CIPHER_CTX_ctrl(operation->context, EVP_CTRL_GCM_SET_TAG, 16, copy) == 1 &&
        EVP_CipherFinal_ex(operation->context, last, &n) == 1 ? PSA_SUCCESS : PSA_ERROR_INVALID_SIGNATURE;
}
psa_status_t psa_aead_abort(psa_aead_operation_t *operation)
{
    if (operation->context) contexts--;
    EVP_CIPHER_CTX_free(operation->context);
    operation->context = NULL;
    return PSA_SUCCESS;
}
psa_status_t psa_hash_setup(psa_hash_operation_t *operation, psa_algorithm_t algorithm)
{
    assert(algorithm == PSA_ALG_SHA_512);
    operation->context = EVP_MD_CTX_new();
    contexts++;
    return EVP_DigestInit_ex(operation->context, EVP_sha512(), NULL) == 1 ? PSA_SUCCESS : PSA_ERROR_GENERIC_ERROR;
}
psa_status_t psa_hash_update(psa_hash_operation_t *operation, const uint8_t *input, size_t size)
{ return EVP_DigestUpdate(operation->context, input, size) == 1 ? PSA_SUCCESS : PSA_ERROR_GENERIC_ERROR; }
psa_status_t psa_hash_finish(psa_hash_operation_t *operation, uint8_t *digest, size_t capacity, size_t *size)
{
    unsigned n = 0;
    assert(capacity == 64);
    if (EVP_DigestFinal_ex(operation->context, digest, &n) != 1) return PSA_ERROR_GENERIC_ERROR;
    *size = n;
    return PSA_SUCCESS;
}
psa_status_t psa_hash_abort(psa_hash_operation_t *operation)
{
    if (operation->context) contexts--;
    EVP_MD_CTX_free(operation->context);
    operation->context = NULL;
    return PSA_SUCCESS;
}

/* ---- Tests ---- */

static const solar_os_native_crypto_api_v1_t api = {
    .close = slot_close,
    .aes_ctr_open = solar_os_native_crypto_aes_ctr_open,
    .aes_ctr_update = solar_os_native_crypto_aes_ctr_update,
    .chacha20 = solar_os_native_crypto_chacha20,
    .poly1305 = solar_os_native_crypto_poly1305,
    .aead_seal = solar_os_native_crypto_aead_seal,
    .aead_open = solar_os_native_crypto_aead_open,
    .key_public = solar_os_native_crypto_key_public,
    .key_agree = solar_os_native_crypto_key_agree,
    .sign = solar_os_native_crypto_sign,
    .verify = solar_os_native_crypto_verify,
    .verify_rsa = solar_os_native_crypto_verify_rsa,
};

static void test_arguments(void)
{
    const uint8_t bytes[65] = {4};
    const uint8_t zero[65] = {0};
    uint8_t out[65], tag[16];
    uint32_t handle = 7;
    enum { BAD = SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT, UNKNOWN = SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED };
    assert(api.aes_ctr_open(bytes, 24, bytes, &handle) == BAD && !handle);
    assert(api.aes_ctr_open(NULL, 16, bytes, &handle) == BAD && api.aes_ctr_open(bytes, 16, bytes, NULL) == BAD);
    assert(api.aes_ctr_update(1, NULL, 1, out) == BAD);
    fail_allocation = true;
    assert(api.aes_ctr_open(bytes, 16, bytes, &handle) == SOLAR_OS_NATIVE_ERROR_NO_MEMORY && !handle);
    fail_allocation = false;
    assert(api.chacha20(bytes, 0, NULL, bytes, 1, out) == BAD && api.poly1305(bytes, NULL, 1, tag) == BAD);
    assert(!api.chacha20(bytes, 0, bytes, NULL, 0, NULL) && !api.poly1305(bytes, NULL, 0, tag));
    assert(!api.chacha20(bytes, UINT32_MAX, bytes, bytes, 64, out));
    assert(api.chacha20(bytes, UINT32_MAX, bytes, bytes, sizeof(bytes), out) ==
           SOLAR_OS_NATIVE_ERROR_INVALID_SIZE);
    assert(api.aead_seal(9, bytes, 32, bytes, NULL, 0, bytes, 1, out, tag) == UNKNOWN);
    memset(out, 0x5a, sizeof(out));
    assert(api.aead_open(9, bytes, 32, bytes, NULL, 0, bytes, sizeof(out), out, tag) == UNKNOWN);
    assert(!memcmp(out, zero, sizeof(out)));
    for (uint32_t algorithm = 1; algorithm <= 2; algorithm++) {
        assert(api.aead_seal(algorithm, bytes, 24, bytes, NULL, 0, bytes, 1, out, tag) == BAD);
        assert(api.aead_seal(algorithm, bytes, 32, bytes, NULL, 1, bytes, 1, out, tag) == BAD);
        memset(out, 0x5a, sizeof(out));
        assert(api.aead_open(algorithm, bytes, 32, bytes, NULL, 0, bytes, sizeof(out), out, NULL) == BAD);
        assert(!memcmp(out, zero, sizeof(out)));
        memset(out, 0x5a, sizeof(out));
        assert(api.aead_open(algorithm, bytes, 24, bytes, NULL, 0, out, sizeof(out), out, tag) == BAD);
        assert(!memcmp(out, zero, sizeof(out)));
        memset(out, 0x5a, sizeof(out));
        assert(api.aead_open(algorithm, bytes, 32, bytes, NULL, 1, bytes, sizeof(out), out, tag) == BAD);
        assert(!memcmp(out, zero, sizeof(out)));
        assert(api.aead_open(algorithm, bytes, 32, bytes, NULL, 0, bytes, 1, NULL, tag) == BAD);
    }
    assert(api.key_public(9, bytes, out, sizeof(out)) == UNKNOWN);
    assert(api.key_agree(SOLAR_OS_NATIVE_CRYPTO_KEY_ED25519, bytes, bytes, 32, out) == UNKNOWN);
    assert(api.key_agree(SOLAR_OS_NATIVE_CRYPTO_KEY_X25519, bytes, bytes, 31, out) == BAD);
    assert(api.key_agree(SOLAR_OS_NATIVE_CRYPTO_KEY_P256, bytes, bytes, 33, out) == BAD);
    assert(api.sign(SOLAR_OS_NATIVE_CRYPTO_KEY_X25519, bytes, bytes, 1, out) == UNKNOWN);
    assert(api.verify(SOLAR_OS_NATIVE_CRYPTO_KEY_X25519, bytes, 32, bytes, 1, out) == UNKNOWN);
    assert(api.verify(SOLAR_OS_NATIVE_CRYPTO_KEY_ED25519, bytes, 65, bytes, 1, out) == BAD);
    assert(api.verify_rsa(9, bytes, 65, bytes, 3, bytes, 1, bytes, 65) == UNKNOWN);
    assert(api.verify_rsa(1, bytes, 65, bytes, 3, bytes, 1, bytes, 65) == BAD);
    /* A provider failure is reported, never taken for a result. */
    fail_psa = true;
    assert(api.sign(SOLAR_OS_NATIVE_CRYPTO_KEY_P256, bytes, bytes, 1, out) == SOLAR_OS_NATIVE_ERROR_FAILED);
    assert(api.sign(SOLAR_OS_NATIVE_CRYPTO_KEY_ED25519, bytes, bytes, 1, out) == SOLAR_OS_NATIVE_ERROR_FAILED);
    assert(api.aead_seal(1, bytes, 32, bytes, NULL, 0, bytes, 1, out, tag) == SOLAR_OS_NATIVE_ERROR_FAILED);
    memset(out, 0x5a, sizeof(out));
    assert(api.aead_open(1, bytes, 32, bytes, NULL, 0, bytes, sizeof(out), out, tag) == SOLAR_OS_NATIVE_ERROR_FAILED);
    assert(!memcmp(out, zero, sizeof(out)));
    fail_psa = false;
}

int main(void)
{
    const char *failure = check_native_crypto_vectors(&api, false);
    if (failure) { fprintf(stderr, "failed: %s\n", failure); return 1; }
    test_arguments();
    assert(!allocations && !keys && !contexts && !slot_value);
    puts("native crypto vectors passed");
    return 0;
}
