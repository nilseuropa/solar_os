#include "solar_os_sshd_internal.h"

#include <string.h>

#include "psa/crypto.h"

/* ---- buffer primitives ---- */

void sshd_buf_init(sshd_buf_t *buf, uint8_t *data, size_t cap)
{
    buf->data = data;
    buf->len = 0;
    buf->cap = cap;
}

void sshd_buf_clear(sshd_buf_t *buf)
{
    buf->len = 0;
}

void sshd_put_u8(sshd_buf_t *buf, uint8_t value)
{
    if (buf->len < buf->cap) {
        buf->data[buf->len] = value;
    }
    buf->len++;
}

void sshd_put_u32(sshd_buf_t *buf, uint32_t value)
{
    sshd_put_u8(buf, (uint8_t)(value >> 24));
    sshd_put_u8(buf, (uint8_t)(value >> 16));
    sshd_put_u8(buf, (uint8_t)(value >> 8));
    sshd_put_u8(buf, (uint8_t)value);
}

void sshd_put_raw(sshd_buf_t *buf, const void *data, size_t len)
{
    if (data != NULL && len > 0) {
        size_t room = buf->len < buf->cap ? buf->cap - buf->len : 0;
        size_t copy = len < room ? len : room;
        memcpy(buf->data + buf->len, data, copy);
    }
    buf->len += len;
}

void sshd_put_string(sshd_buf_t *buf, const void *data, size_t len)
{
    sshd_put_u32(buf, (uint32_t)len);
    sshd_put_raw(buf, data, len);
}

void sshd_put_cstring(sshd_buf_t *buf, const char *text)
{
    sshd_put_string(buf, text, text != NULL ? strlen(text) : 0U);
}

int sshd_reader_u8(sshd_reader_t *r, uint8_t *value)
{
    if (r->pos + 1U > r->len) {
        return SSHD_ERR_PROTOCOL;
    }
    *value = r->data[r->pos++];
    return SSHD_OK;
}

int sshd_reader_u32(sshd_reader_t *r, uint32_t *value)
{
    if (r->pos + 4U > r->len) {
        return SSHD_ERR_PROTOCOL;
    }
    *value = ((uint32_t)r->data[r->pos] << 24) |
             ((uint32_t)r->data[r->pos + 1U] << 16) |
             ((uint32_t)r->data[r->pos + 2U] << 8) |
             (uint32_t)r->data[r->pos + 3U];
    r->pos += 4U;
    return SSHD_OK;
}

int sshd_reader_take(sshd_reader_t *r, size_t len, const uint8_t **data)
{
    if (r->pos + len > r->len) {
        return SSHD_ERR_PROTOCOL;
    }
    *data = r->data + r->pos;
    r->pos += len;
    return SSHD_OK;
}

int sshd_reader_string(sshd_reader_t *r, const uint8_t **data, size_t *len)
{
    uint32_t size = 0;
    if (sshd_reader_u32(r, &size) != SSHD_OK) {
        return SSHD_ERR_PROTOCOL;
    }
    if (size > r->len - r->pos) {
        return SSHD_ERR_PROTOCOL;
    }
    *data = r->data + r->pos;
    *len = size;
    r->pos += size;
    return SSHD_OK;
}

int sshd_reader_mpint_padded(sshd_reader_t *r, uint8_t *out, size_t out_size)
{
    const uint8_t *data = NULL;
    size_t len = 0;
    if (sshd_reader_string(r, &data, &len) != SSHD_OK) {
        return SSHD_ERR_PROTOCOL;
    }
    /* Drop a leading sign byte (0x00) and any leading zero octets. */
    while (len > 0 && data[0] == 0U) {
        data++;
        len--;
    }
    if (len > out_size) {
        return SSHD_ERR_PROTOCOL;
    }
    memset(out, 0, out_size);
    memcpy(out + (out_size - len), data, len);
    return SSHD_OK;
}

/* Encode a raw big-endian value as an SSH mpint (u32 length prefix,
 * minimal two's-complement bytes). */
int sshd_mpint_from_raw(const uint8_t *raw, size_t len,
                        uint8_t *out, size_t cap, size_t *out_len)
{
    size_t start = 0;
    while (start < len && raw[start] == 0U) {
        start++;
    }
    size_t body_len = len - start;
    bool needs_pad = body_len > 0 && (raw[start] & 0x80U) != 0U;
    size_t total = body_len + (needs_pad ? 1U : 0U);
    if (total + 4U > cap) {
        return SSHD_ERR_ARGUMENT;
    }
    uint32_t wire = (uint32_t)total;
    out[0] = (uint8_t)(wire >> 24);
    out[1] = (uint8_t)(wire >> 16);
    out[2] = (uint8_t)(wire >> 8);
    out[3] = (uint8_t)wire;
    size_t pos = 4;
    if (needs_pad) {
        out[pos++] = 0U;
    }
    memcpy(out + pos, raw + start, body_len);
    *out_len = pos + body_len;
    return SSHD_OK;
}

bool sshd_string_eq(const void *a, size_t a_len, const char *b)
{
    const size_t b_len = strlen(b);
    return a != NULL && a_len == b_len && memcmp(a, b, b_len) == 0;
}

bool sshd_blob_equal(const void *a, size_t a_len, const void *b, size_t b_len)
{
    if (a_len != b_len) {
        return false;
    }
    if (a_len == 0) {
        return true;
    }
    return a != NULL && b != NULL && memcmp(a, b, a_len) == 0;
}

/* ---- RFC 4253 section 7.2 key derivation ---- */

int sshd_kdf_key(const uint8_t *k_mpint, size_t k_len,
                 const uint8_t *exchange_hash,
                 char letter,
                 const uint8_t *session_id,
                 size_t session_id_len,
                 uint8_t *out,
                 size_t out_len)
{
    if (k_mpint == NULL || exchange_hash == NULL || session_id == NULL ||
        out == NULL || out_len == 0) {
        return SSHD_ERR_ARGUMENT;
    }

    uint8_t digest[SSHD_SHA256_LEN];
    /* K1 = HASH(K || H || X || session_id). */
    sshd_crypto_sha256_t ctx;
    if (sshd_crypto_sha256_start(&ctx) != SSHD_OK) {
        return SSHD_ERR_CRYPTO;
    }
    int rc = SSHD_OK;
    if (sshd_crypto_sha256_update(&ctx, k_mpint, k_len) != SSHD_OK ||
        sshd_crypto_sha256_update(&ctx, exchange_hash, SSHD_SHA256_LEN) !=
            SSHD_OK ||
        sshd_crypto_sha256_update(&ctx, (const uint8_t *)&letter, 1U) !=
            SSHD_OK ||
        sshd_crypto_sha256_update(&ctx, session_id, session_id_len) !=
            SSHD_OK ||
        sshd_crypto_sha256_finish(&ctx, digest) != SSHD_OK) {
        rc = SSHD_ERR_CRYPTO;
    }
    sshd_crypto_sha256_abort(&ctx);
    if (rc != SSHD_OK) {
        return rc;
    }

    size_t copied = out_len < sizeof(digest) ? out_len : sizeof(digest);
    memcpy(out, digest, copied);
    if (copied == out_len) {
        return SSHD_OK;
    }

    /* Kn = HASH(K || H || K1 || ... || Kn-1). */
    while (copied < out_len) {
        sshd_crypto_sha256_t chain;
        if (sshd_crypto_sha256_start(&chain) != SSHD_OK) {
            return SSHD_ERR_CRYPTO;
        }
        rc = SSHD_OK;
        if (sshd_crypto_sha256_update(&chain, k_mpint, k_len) != SSHD_OK ||
            sshd_crypto_sha256_update(&chain, exchange_hash,
                                      SSHD_SHA256_LEN) != SSHD_OK ||
            sshd_crypto_sha256_update(&chain, out, copied) != SSHD_OK ||
            sshd_crypto_sha256_finish(&chain, digest) != SSHD_OK) {
            rc = SSHD_ERR_CRYPTO;
        }
        sshd_crypto_sha256_abort(&chain);
        if (rc != SSHD_OK) {
            return rc;
        }
        const size_t take = out_len - copied < sizeof(digest) ?
                                out_len - copied : sizeof(digest);
        memcpy(out + copied, digest, take);
        copied += take;
    }
    return SSHD_OK;
}

/* ---- AES-128-GCM packet cipher ---- */

/* The per-packet nonce continues the KDF IV's invocation field: the fixed
 * part is IV[0:4] and the 64-bit invocation counter starts at IV[4:12] and
 * increments per packet (OpenSSH's EVP GCM IV_GEN behavior; the packet
 * sequence number is the counter offset since both reset at NEWKEYS). */
static void gcm_nonce(const sshd_gcm_t *gcm, uint32_t seq,
                      uint8_t nonce[SSHD_GCM_NONCE_LEN])
{
    nonce[0] = gcm->iv[0];
    nonce[1] = gcm->iv[1];
    nonce[2] = gcm->iv[2];
    nonce[3] = gcm->iv[3];
    uint64_t counter = 0;
    for (size_t i = 4; i < 12; i++) {
        counter = (counter << 8) | gcm->iv[i];
    }
    counter += seq;
    for (size_t i = 11; i >= 4; i--) {
        nonce[i] = (uint8_t)(counter & 0xFFU);
        counter >>= 8;
    }
}

int sshd_gcm_set_key(sshd_gcm_t *gcm,
                     const uint8_t iv[SSHD_GCM_NONCE_LEN],
                     const uint8_t key[SSHD_AES128_KEY_LEN])
{
    memcpy(gcm->iv, iv, SSHD_GCM_NONCE_LEN);
    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attributes, PSA_KEY_TYPE_AES);
    psa_set_key_bits(&attributes, 128);
    psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_ENCRYPT | PSA_KEY_USAGE_DECRYPT);
    psa_set_key_algorithm(&attributes, PSA_ALG_GCM);
    psa_key_id_t imported = PSA_KEY_ID_NULL;
    if (psa_import_key(&attributes, key, SSHD_AES128_KEY_LEN, &imported) != PSA_SUCCESS) {
        return SSHD_ERR_CRYPTO;
    }
    if (gcm->key != PSA_KEY_ID_NULL) {
        psa_destroy_key(gcm->key);
    }
    gcm->key = imported;
    return SSHD_OK;
}

void sshd_gcm_free(sshd_gcm_t *gcm)
{
    if (gcm->key != PSA_KEY_ID_NULL) {
        psa_destroy_key(gcm->key);
        gcm->key = PSA_KEY_ID_NULL;
    }
}

int sshd_gcm_encrypt(sshd_gcm_t *gcm,
                     uint32_t seq,
                     const uint8_t *aad, size_t aad_len,
                     const uint8_t *plain, size_t plain_len,
                     uint8_t *out, size_t out_cap, size_t *out_len)
{
    uint8_t nonce[SSHD_GCM_NONCE_LEN];
    gcm_nonce(gcm, seq, nonce);

    const psa_status_t status = psa_aead_encrypt(gcm->key, PSA_ALG_GCM,
                                                 nonce, sizeof(nonce),
                                                 aad, aad_len,
                                                 plain, plain_len,
                                                 out, out_cap, out_len);
    if (status != PSA_SUCCESS ||
        *out_len != plain_len + SSHD_GCM_TAG_LEN) {
        return SSHD_ERR_CRYPTO;
    }
    return SSHD_OK;
}

int sshd_gcm_decrypt(sshd_gcm_t *gcm,
                     uint32_t seq,
                     const uint8_t *aad, size_t aad_len,
                     const uint8_t *cipher, size_t cipher_len,
                     uint8_t *out, size_t out_cap, size_t *out_len)
{
    uint8_t nonce[SSHD_GCM_NONCE_LEN];
    gcm_nonce(gcm, seq, nonce);

    const psa_status_t status = psa_aead_decrypt(gcm->key, PSA_ALG_GCM,
                                                 nonce, sizeof(nonce),
                                                 aad, aad_len,
                                                 cipher, cipher_len,
                                                 out, out_cap, out_len);
    if (status != PSA_SUCCESS) {
        return SSHD_ERR_CRYPTO;
    }
    return SSHD_OK;
}
