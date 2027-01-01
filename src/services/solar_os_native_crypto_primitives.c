/* Ciphers, key agreement and signatures of the native "crypto" service.
 *
 * AES uses the hardware accelerator where the SDK enables it. GCM, P-256 and
 * RSA come from PSA Crypto, X25519 and ChaCha20-Poly1305 from the WireGuard
 * component, and Ed25519 from solar_os_ed25519.c. */
#include "solar_os_native_crypto_ops.h"

#include <string.h>
#include "aes/esp_aes.h"
#include "crypto/refc/chacha20.h"
#include "crypto/refc/poly1305-donna.h"
#include "crypto/refc/x25519.h"
#include "psa/crypto.h"
#include "solar_os_ed25519.h"
#include "solar_os_memory.h"
#include "solar_os_native_handles.h"
#include "solar_os_secure_wipe.h"

#define TAG_SIZE 16U
#define NONCE_SIZE 12U
#define P256_POINT_SIZE 65U
#define RSA_MODULUS_MIN 256U
#define RSA_MODULUS_MAX 512U
#define RSA_EXPONENT_MAX 8U
/* Two DER INTEGER headers with a sign byte each, and the SEQUENCE header. */
#define RSA_KEY_DER_MAX (RSA_MODULUS_MAX + RSA_EXPONENT_MAX + 16U)

static int psa_result(psa_status_t status)
{
    return status == PSA_SUCCESS ? SOLAR_OS_NATIVE_OK :
        status == PSA_ERROR_INSUFFICIENT_MEMORY ? SOLAR_OS_NATIVE_ERROR_NO_MEMORY : SOLAR_OS_NATIVE_ERROR_FAILED;
}

/* ---- AES-CTR ---- */

typedef struct {
    esp_aes_context aes;
    size_t offset;
    uint8_t counter[16], block[16];
} native_aes_ctr_t;

static int aes_ctr_destroy(void *data)
{
    native_aes_ctr_t *ctr = data;
    esp_aes_free(&ctr->aes);
    solar_os_secure_wipe(ctr, sizeof(*ctr));
    solar_os_memory_free(ctr);
    return SOLAR_OS_NATIVE_OK;
}

int solar_os_native_crypto_aes_ctr_open(const uint8_t *key, size_t key_size, const uint8_t counter[16],
    solar_os_native_handle_t *id)
{
    if (!id) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    *id = 0;
    if (!key || !counter || (key_size != 16 && key_size != 32)) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    native_aes_ctr_t *ctr = solar_os_memory_calloc(1, sizeof(*ctr),
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "native.aes");
    if (!ctr) return SOLAR_OS_NATIVE_ERROR_NO_MEMORY;
    esp_aes_init(&ctr->aes);
    memcpy(ctr->counter, counter, sizeof(ctr->counter));
    const int result = esp_aes_setkey(&ctr->aes, key, (unsigned)key_size * 8U) ? SOLAR_OS_NATIVE_ERROR_FAILED :
        solar_os_native_handle_create(SOLAR_OS_NATIVE_HANDLE_AES_CTR, ctr, aes_ctr_destroy, id);
    if (result != SOLAR_OS_NATIVE_OK) aes_ctr_destroy(ctr);
    return result;
}

int solar_os_native_crypto_aes_ctr_update(solar_os_native_handle_t id, const uint8_t *input, size_t size,
    uint8_t *output)
{
    if (size && (!input || !output)) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    void *state;
    const int acquired = solar_os_native_handle_acquire_exclusive(id, SOLAR_OS_NATIVE_HANDLE_AES_CTR, &state);
    if (acquired != SOLAR_OS_NATIVE_OK) return acquired;
    native_aes_ctr_t *ctr = state;
    const int result = size ? esp_aes_crypt_ctr(&ctr->aes, size, &ctr->offset, ctr->counter, ctr->block,
        input, output) : 0;
    solar_os_native_handle_release_exclusive(id);
    return result ? SOLAR_OS_NATIVE_ERROR_FAILED : SOLAR_OS_NATIVE_OK;
}

/* ---- ChaCha20 and Poly1305 ---- */

/* The WireGuard code takes a 64-bit nonce and starts at block 0. The state
 * words that differ in RFC 8439 are set here. */
static void chacha_start(struct chacha20_ctx *ctx, const uint8_t key[32], uint32_t counter,
    const uint8_t nonce[NONCE_SIZE])
{
    chacha20_init(ctx, key, 0);
    ctx->state[12] = counter;
    for (unsigned i = 0; i < 3; i++) {
        const uint8_t *word = nonce + 4U * i;
        ctx->state[13 + i] = (uint32_t)word[0] | (uint32_t)word[1] << 8 | (uint32_t)word[2] << 16 |
            (uint32_t)word[3] << 24;
    }
}

static bool chacha_size_valid(uint32_t counter, size_t size)
{
#if SIZE_MAX > UINT32_MAX
    /* The WireGuard backend accepts a uint32_t length. */
    if (size > UINT32_MAX) return false;
#endif
    return size == 0 || (size - 1U) / CHACHA20_BLOCK_SIZE <= UINT32_MAX - counter;
}

int solar_os_native_crypto_chacha20(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12],
    const uint8_t *input, size_t size, uint8_t *output)
{
    if (!key || !nonce || (size && (!input || !output))) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    if (!chacha_size_valid(counter, size)) return SOLAR_OS_NATIVE_ERROR_INVALID_SIZE;
    struct chacha20_ctx ctx;
    chacha_start(&ctx, key, counter, nonce);
    chacha20(&ctx, output, input, size);
    solar_os_secure_wipe(&ctx, sizeof(ctx));
    return SOLAR_OS_NATIVE_OK;
}

int solar_os_native_crypto_poly1305(const uint8_t key[32], const void *data, size_t size, uint8_t tag[16])
{
    if (!key || !tag || (size && !data)) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    poly1305_context ctx;
    poly1305_init(&ctx, key);
    if (size) poly1305_update(&ctx, data, size);
    poly1305_finish(&ctx, tag);
    return SOLAR_OS_NATIVE_OK;
}

static void poly1305_padded(poly1305_context *ctx, const uint8_t *data, size_t size)
{
    static const uint8_t zero[16];
    if (size) poly1305_update(ctx, data, size);
    if (size % 16U) poly1305_update(ctx, zero, 16U - size % 16U);
}

/* RFC 8439 section 2.8: the one-time key is the start of block 0. Everything
 * but the ciphertext is read here, before the caller writes any output. */
static void chachapoly_start(poly1305_context *ctx, const uint8_t key[32], const uint8_t nonce[NONCE_SIZE],
    const uint8_t *ad, size_t ad_size)
{
    struct chacha20_ctx stream;
    uint8_t one_time[32] = {0};
    chacha_start(&stream, key, 0, nonce);
    chacha20(&stream, one_time, one_time, sizeof(one_time));
    poly1305_init(ctx, one_time);
    poly1305_padded(ctx, ad, ad_size);
    solar_os_secure_wipe(&stream, sizeof(stream));
    solar_os_secure_wipe(one_time, sizeof(one_time));
}

static void chachapoly_finish(poly1305_context *ctx, size_t ad_size, const uint8_t *cipher, size_t size,
    uint8_t tag[TAG_SIZE])
{
    uint8_t lengths[16] = {0};
    for (unsigned i = 0; i < sizeof(size_t); i++) {
        lengths[i] = (uint8_t)(ad_size >> (8U * i));
        lengths[8U + i] = (uint8_t)(size >> (8U * i));
    }
    poly1305_padded(ctx, cipher, size);
    poly1305_update(ctx, lengths, sizeof(lengths));
    poly1305_finish(ctx, tag);
}

static bool tags_equal(const uint8_t *a, const uint8_t *b)
{
    uint8_t difference = 0;
    for (unsigned i = 0; i < TAG_SIZE; i++) difference |= a[i] ^ b[i];
    return !difference;
}

/* ---- AEAD ---- */

static int gcm(bool seal, const uint8_t *key, size_t key_size, const uint8_t nonce[NONCE_SIZE],
    const uint8_t *ad, size_t ad_size, const uint8_t *input, size_t size, uint8_t *output, uint8_t tag[TAG_SIZE])
{
    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    psa_key_id_t id = 0;
    psa_aead_operation_t operation = PSA_AEAD_OPERATION_INIT;
    size_t written = 0, tail = 0, tag_size = 0;
    uint8_t none[TAG_SIZE];
    psa_set_key_type(&attributes, PSA_KEY_TYPE_AES);
    psa_set_key_usage_flags(&attributes, seal ? PSA_KEY_USAGE_ENCRYPT : PSA_KEY_USAGE_DECRYPT);
    psa_set_key_algorithm(&attributes, PSA_ALG_GCM);
    psa_status_t status = psa_crypto_init();
    if (!status) status = psa_import_key(&attributes, key, key_size, &id);
    if (!status) status = seal ? psa_aead_encrypt_setup(&operation, id, PSA_ALG_GCM) :
        psa_aead_decrypt_setup(&operation, id, PSA_ALG_GCM);
    if (!status) status = psa_aead_set_lengths(&operation, ad_size, size);
    if (!status) status = psa_aead_set_nonce(&operation, nonce, NONCE_SIZE);
    if (!status && ad_size) status = psa_aead_update_ad(&operation, ad, ad_size);
    if (!status && size) status = psa_aead_update(&operation, input, size, output, size, &written);
    /* The last call may still return output that the driver held back. */
    uint8_t *rest = size ? output + written : none;
    const size_t capacity = size ? size - written : sizeof(none);
    if (!status) status = seal ?
        psa_aead_finish(&operation, rest, capacity, &tail, tag, TAG_SIZE, &tag_size) :
        psa_aead_verify(&operation, rest, capacity, &tail, tag, TAG_SIZE);
    if (!status && (written + tail != size || (seal && tag_size != TAG_SIZE))) status = PSA_ERROR_GENERIC_ERROR;
    (void)psa_aead_abort(&operation);
    if (id) (void)psa_destroy_key(id);
    return psa_result(status);
}

static int aead(bool seal, uint32_t algorithm, const uint8_t *key, size_t key_size, const uint8_t *nonce,
    const uint8_t *ad, size_t ad_size, const uint8_t *input, size_t size, uint8_t *output, uint8_t *tag)
{
    if (!key || !nonce || !tag || (ad_size && !ad) || (size && (!input || !output)))
        return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    int result;
    poly1305_context mac;
    switch (algorithm) {
    case SOLAR_OS_NATIVE_CRYPTO_AEAD_AES_GCM:
        if (key_size != 16 && key_size != 32) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
        result = gcm(seal, key, key_size, nonce, ad, ad_size, input, size, output, tag);
        break;
    case SOLAR_OS_NATIVE_CRYPTO_AEAD_CHACHA20_POLY1305:
        if (key_size != 32) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
        if (!chacha_size_valid(1, size)) return SOLAR_OS_NATIVE_ERROR_INVALID_SIZE;
        result = SOLAR_OS_NATIVE_OK;
        chachapoly_start(&mac, key, nonce, ad, ad_size);
        if (seal) {
            (void)solar_os_native_crypto_chacha20(key, 1, nonce, input, size, output);
            chachapoly_finish(&mac, ad_size, output, size, tag);
        } else {
            uint8_t expected[TAG_SIZE];
            chachapoly_finish(&mac, ad_size, input, size, expected);
            if (tags_equal(expected, tag)) (void)solar_os_native_crypto_chacha20(key, 1, nonce, input, size, output);
            else result = SOLAR_OS_NATIVE_ERROR_FAILED;
            solar_os_secure_wipe(expected, sizeof(expected));
        }
        break;
    default:
        return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
    }
    if (seal && result != SOLAR_OS_NATIVE_OK && size) solar_os_secure_wipe(output, size);
    return result;
}

int solar_os_native_crypto_aead_seal(uint32_t algorithm, const uint8_t *key, size_t key_size,
    const uint8_t nonce[12], const uint8_t *ad, size_t ad_size, const uint8_t *input, size_t size,
    uint8_t *output, uint8_t tag[16])
{
    return aead(true, algorithm, key, key_size, nonce, ad, ad_size, input, size, output, tag);
}

int solar_os_native_crypto_aead_open(uint32_t algorithm, const uint8_t *key, size_t key_size,
    const uint8_t nonce[12], const uint8_t *ad, size_t ad_size, const uint8_t *input, size_t size,
    uint8_t *output, const uint8_t tag[16])
{
    uint8_t copy[TAG_SIZE];
    int result = SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    if (tag) {
        memcpy(copy, tag, sizeof(copy));
        result = aead(false, algorithm, key, key_size, nonce, ad, ad_size, input, size, output, copy);
    }
    if (result != SOLAR_OS_NATIVE_OK && output && size) solar_os_secure_wipe(output, size);
    return result;
}

/* ---- Key agreement and signatures ---- */

static psa_status_t p256_import(const uint8_t *key, bool secret, psa_key_usage_t usage,
    psa_algorithm_t algorithm, psa_key_id_t *id)
{
    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attributes, secret ? PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1) :
        PSA_KEY_TYPE_ECC_PUBLIC_KEY(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&attributes, 256);
    psa_set_key_usage_flags(&attributes, usage);
    psa_set_key_algorithm(&attributes, algorithm);
    const psa_status_t status = psa_crypto_init();
    return status ? status : psa_import_key(&attributes, key, secret ? 32U : P256_POINT_SIZE, id);
}

int solar_os_native_crypto_key_public(uint32_t type, const uint8_t secret[32], uint8_t *public_key,
    size_t capacity)
{
    if (!secret || !public_key) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    if (type != SOLAR_OS_NATIVE_CRYPTO_KEY_X25519 && type != SOLAR_OS_NATIVE_CRYPTO_KEY_ED25519 &&
        type != SOLAR_OS_NATIVE_CRYPTO_KEY_P256) return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
    if (capacity < (type == SOLAR_OS_NATIVE_CRYPTO_KEY_P256 ? P256_POINT_SIZE : 32U))
        return SOLAR_OS_NATIVE_ERROR_INVALID_SIZE;
    if (type == SOLAR_OS_NATIVE_CRYPTO_KEY_X25519) {
        (void)x25519_base(public_key, secret, 1);
        return SOLAR_OS_NATIVE_OK;
    }
    if (type == SOLAR_OS_NATIVE_CRYPTO_KEY_ED25519)
        return solar_os_ed25519_public(public_key, secret) ? SOLAR_OS_NATIVE_OK : SOLAR_OS_NATIVE_ERROR_FAILED;
    psa_key_id_t id = 0;
    size_t written = 0;
    psa_status_t status = p256_import(secret, true, 0, PSA_ALG_ECDH, &id);
    if (!status) status = psa_export_public_key(id, public_key, P256_POINT_SIZE, &written);
    if (!status && written != P256_POINT_SIZE) status = PSA_ERROR_GENERIC_ERROR;
    if (id) (void)psa_destroy_key(id);
    return psa_result(status);
}

static int x25519_agree(const uint8_t secret[32], const uint8_t peer[32], uint8_t shared[32])
{
    uint8_t point[32], any = 0;
    memcpy(point, peer, sizeof(point));
    point[31] &= 0x7fU; /* RFC 7748 section 5 ignores the top bit. */
    (void)x25519(shared, secret, point, 1);
    for (unsigned i = 0; i < 32; i++) any |= shared[i];
    return any ? SOLAR_OS_NATIVE_OK : SOLAR_OS_NATIVE_ERROR_FAILED;
}

int solar_os_native_crypto_key_agree(uint32_t type, const uint8_t secret[32], const uint8_t *peer,
    size_t peer_size, uint8_t shared[32])
{
    if (!secret || !peer || !shared) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    if (type == SOLAR_OS_NATIVE_CRYPTO_KEY_X25519)
        return peer_size == 32 ? x25519_agree(secret, peer, shared) : SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    if (type != SOLAR_OS_NATIVE_CRYPTO_KEY_P256) return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
    if (peer_size != P256_POINT_SIZE) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    psa_key_id_t id = 0;
    size_t written = 0;
    psa_status_t status = p256_import(secret, true, PSA_KEY_USAGE_DERIVE, PSA_ALG_ECDH, &id);
    if (!status) status = psa_raw_key_agreement(PSA_ALG_ECDH, id, peer, peer_size, shared, 32, &written);
    if (!status && written != 32) status = PSA_ERROR_GENERIC_ERROR;
    if (id) (void)psa_destroy_key(id);
    if (status) solar_os_secure_wipe(shared, 32);
    return psa_result(status);
}

int solar_os_native_crypto_sign(uint32_t type, const uint8_t secret[32], const void *data, size_t size,
    uint8_t signature[64])
{
    if (!secret || (!data && size) || !signature) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    if (type == SOLAR_OS_NATIVE_CRYPTO_KEY_ED25519) {
        const solar_os_ed25519_part_t part = {data, size};
        return solar_os_ed25519_sign(signature, secret, &part, 1) ? SOLAR_OS_NATIVE_OK : SOLAR_OS_NATIVE_ERROR_FAILED;
    }
    if (type != SOLAR_OS_NATIVE_CRYPTO_KEY_P256) return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
    const psa_algorithm_t algorithm = PSA_ALG_DETERMINISTIC_ECDSA(PSA_ALG_SHA_256);
    psa_key_id_t id = 0;
    size_t written = 0;
    psa_status_t status = p256_import(secret, true, PSA_KEY_USAGE_SIGN_MESSAGE, algorithm, &id);
    if (!status) status = psa_sign_message(id, algorithm, data, size, signature, 64, &written);
    if (!status && written != 64) status = PSA_ERROR_GENERIC_ERROR;
    if (id) (void)psa_destroy_key(id);
    return psa_result(status);
}

int solar_os_native_crypto_verify(uint32_t type, const uint8_t *public_key, size_t public_size,
    const void *data, size_t size, const uint8_t signature[64])
{
    if (!public_key || (!data && size) || !signature) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    if (type == SOLAR_OS_NATIVE_CRYPTO_KEY_ED25519) {
        if (public_size != 32) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
        const solar_os_ed25519_part_t part = {data, size};
        return solar_os_ed25519_verify(signature, public_key, &part, 1) ? SOLAR_OS_NATIVE_OK :
            SOLAR_OS_NATIVE_ERROR_FAILED;
    }
    if (type != SOLAR_OS_NATIVE_CRYPTO_KEY_P256) return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
    if (public_size != P256_POINT_SIZE) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    const psa_algorithm_t algorithm = PSA_ALG_ECDSA(PSA_ALG_SHA_256);
    psa_key_id_t id = 0;
    psa_status_t status = p256_import(public_key, false, PSA_KEY_USAGE_VERIFY_MESSAGE, algorithm, &id);
    if (!status) status = psa_verify_message(id, algorithm, data, size, signature, 64);
    if (id) (void)psa_destroy_key(id);
    return psa_result(status);
}

/* Append a DER INTEGER holding an unsigned big-endian value of 1 to 512 bytes. */
static uint8_t *der_integer(uint8_t *out, const uint8_t *value, size_t size)
{
    while (size > 1 && !*value) { value++; size--; }
    const unsigned sign = *value >> 7;
    const size_t content = size + sign;
    *out++ = 0x02;
    if (content > 255) { *out++ = 0x82; *out++ = (uint8_t)(content >> 8); }
    else if (content > 127) *out++ = 0x81;
    *out++ = (uint8_t)content;
    if (sign) *out++ = 0;
    memcpy(out, value, size);
    return out + size;
}

int solar_os_native_crypto_verify_rsa(uint32_t digest, const uint8_t *modulus, size_t modulus_size,
    const uint8_t *exponent, size_t exponent_size, const void *data, size_t size,
    const uint8_t *signature, size_t signature_size)
{
    if (!modulus || !exponent || (!data && size) || !signature) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    psa_algorithm_t algorithm;
    switch (digest) {
    case SOLAR_OS_NATIVE_CRYPTO_SHA256: algorithm = PSA_ALG_RSA_PKCS1V15_SIGN(PSA_ALG_SHA_256); break;
    case SOLAR_OS_NATIVE_CRYPTO_SHA512: algorithm = PSA_ALG_RSA_PKCS1V15_SIGN(PSA_ALG_SHA_512); break;
    default: return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;
    }
    while (modulus_size && !*modulus) { modulus++; modulus_size--; }
    while (exponent_size && !*exponent) { exponent++; exponent_size--; }
    if (modulus_size < RSA_MODULUS_MIN || modulus_size > RSA_MODULUS_MAX || !exponent_size ||
        exponent_size > RSA_EXPONENT_MAX || signature_size > modulus_size) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;

    /* Public values only: a PKCS #1 RSAPublicKey, then the padded signature. */
    uint8_t *work = solar_os_memory_calloc(1, RSA_KEY_DER_MAX + RSA_MODULUS_MAX,
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "native.rsa");
    if (!work) return SOLAR_OS_NATIVE_ERROR_NO_MEMORY;
    uint8_t *padded = work + RSA_KEY_DER_MAX;
    const uint8_t *end = der_integer(der_integer(work + 4, modulus, modulus_size), exponent, exponent_size);
    const size_t content = (size_t)(end - work) - 4U;
    work[0] = 0x30; work[1] = 0x82; work[2] = (uint8_t)(content >> 8); work[3] = (uint8_t)content;
    memcpy(padded + modulus_size - signature_size, signature, signature_size);

    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    psa_key_id_t id = 0;
    psa_set_key_type(&attributes, PSA_KEY_TYPE_RSA_PUBLIC_KEY);
    psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_VERIFY_MESSAGE);
    psa_set_key_algorithm(&attributes, algorithm);
    psa_status_t status = psa_crypto_init();
    if (!status) status = psa_import_key(&attributes, work, content + 4U, &id);
    if (!status) status = psa_verify_message(id, algorithm, data, size, padded, modulus_size);
    if (id) (void)psa_destroy_key(id);
    solar_os_memory_free(work);
    return psa_result(status);
}
