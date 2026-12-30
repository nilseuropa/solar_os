/* SSH wire key blob parsing and PKCS#1 DER building for publickey
 * authentication. Operates on borrowed buffers only. */

#include "solar_os_sshd_internal.h"

#include <ctype.h>
#include <string.h>

#include "mbedtls/base64.h"

#define SSHD_ALGO_RSA "ssh-rsa"
#define SSHD_ALGO_P256 "ecdsa-sha2-nistp256"

bool sshd_keys_rsa_from_blob(const uint8_t *blob, size_t blob_len,
                             const uint8_t **modulus, size_t *modulus_len,
                             const uint8_t **exponent, size_t *exponent_len)
{
    sshd_reader_t r = {.data = blob, .len = blob_len, .pos = 0};
    const uint8_t *algo = NULL;
    size_t algo_len = 0;
    if (sshd_reader_string(&r, &algo, &algo_len) != SSHD_OK ||
        !sshd_string_eq(algo, algo_len, SSHD_ALGO_RSA)) {
        return false;
    }
    if (sshd_reader_string(&r, exponent, exponent_len) != SSHD_OK ||
        sshd_reader_string(&r, modulus, modulus_len) != SSHD_OK) {
        return false;
    }
    return *modulus_len > 0 && *exponent_len > 0;
}

bool sshd_keys_p256_from_blob(const uint8_t *blob, size_t blob_len,
                              const uint8_t **point, size_t *point_len)
{
    sshd_reader_t r = {.data = blob, .len = blob_len, .pos = 0};
    const uint8_t *algo = NULL;
    size_t algo_len = 0;
    const uint8_t *curve = NULL;
    size_t curve_len = 0;
    if (sshd_reader_string(&r, &algo, &algo_len) != SSHD_OK ||
        !sshd_string_eq(algo, algo_len, SSHD_ALGO_P256)) {
        return false;
    }
    if (sshd_reader_string(&r, &curve, &curve_len) != SSHD_OK ||
        !sshd_string_eq(curve, curve_len, "nistp256")) {
        return false;
    }
    if (sshd_reader_string(&r, point, point_len) != SSHD_OK) {
        return false;
    }
    return *point_len == SSHD_P256_POINT_LEN && (*point)[0] == 0x04U;
}

/* DER helpers: lengths are minimal-form; integers keep the mpint payload,
 * which is already sign-preserved and minimally encoded. */

static void der_put_length(sshd_buf_t *buf, size_t len)
{
    if (len < 0x80U) {
        sshd_put_u8(buf, (uint8_t)len);
    } else if (len < 0x100U) {
        sshd_put_u8(buf, 0x81U);
        sshd_put_u8(buf, (uint8_t)len);
    } else {
        sshd_put_u8(buf, 0x82U);
        sshd_put_u8(buf, (uint8_t)(len >> 8));
        sshd_put_u8(buf, (uint8_t)len);
    }
}

static void der_put_tagged(sshd_buf_t *buf, uint8_t tag,
                           const void *content, size_t len)
{
    sshd_put_u8(buf, tag);
    der_put_length(buf, len);
    sshd_put_raw(buf, content, len);
}

int sshd_keys_rsa_pkcs1_der(const uint8_t *modulus, size_t modulus_len,
                            const uint8_t *exponent, size_t exponent_len,
                            uint8_t *der, size_t der_cap, size_t *der_len)
{
    uint8_t body[768];
    sshd_buf_t body_buf;
    sshd_buf_init(&body_buf, body, sizeof(body));

    /* INTEGER INTEGER with mpint payloads (already DER-encoded values). */
    sshd_put_u8(&body_buf, 0x02U);
    der_put_length(&body_buf, modulus_len);
    sshd_put_raw(&body_buf, modulus, modulus_len);
    sshd_put_u8(&body_buf, 0x02U);
    der_put_length(&body_buf, exponent_len);
    sshd_put_raw(&body_buf, exponent, exponent_len);
    if (body_buf.len > body_buf.cap) {
        return SSHD_ERR_ARGUMENT;
    }

    sshd_buf_t out;
    sshd_buf_init(&out, der, der_cap);
    der_put_tagged(&out, 0x30U, body, body_buf.len);
    if (out.len > out.cap) {
        return SSHD_ERR_ARGUMENT;
    }
    *der_len = out.len;
    return SSHD_OK;
}

int sshd_keys_p256_blob(const uint8_t pub[SSHD_P256_POINT_LEN],
                        uint8_t *blob, size_t blob_cap, size_t *blob_len)
{
    sshd_buf_t out;
    sshd_buf_init(&out, blob, blob_cap);
    sshd_put_cstring(&out, SSHD_ALGO_P256);
    sshd_put_cstring(&out, "nistp256");
    sshd_put_string(&out, pub, SSHD_P256_POINT_LEN);
    if (out.len > out.cap) {
        return SSHD_ERR_ARGUMENT;
    }
    *blob_len = out.len;
    return SSHD_OK;
}

bool sshd_keys_parse_authorized_line(const char *line,
                                     uint8_t *decoded, size_t decoded_cap,
                                     char *algo, size_t algo_cap,
                                     const uint8_t **blob, size_t *blob_len)
{
    if (line == NULL || decoded == NULL || decoded_cap == 0 ||
        algo == NULL || algo_cap == 0 ||
        blob == NULL || blob_len == NULL) {
        return false;
    }
    *blob = NULL;
    *blob_len = 0;
    algo[0] = '\0';

    /* Skip leading blanks, options in quotes, and comments. */
    const char *p = line;
    while (isspace((unsigned char)*p)) {
        p++;
    }
    if (*p == '\0' || *p == '#') {
        return false;
    }

    /* Algorithm token. */
    size_t algo_len = 0;
    while (isgraph((unsigned char)*p)) {
        if (algo_len + 1U < algo_cap) {
            algo[algo_len] = *p;
        }
        algo_len++;
        p++;
    }
    if (algo_len >= algo_cap) {
        return false;
    }
    algo[algo_len] = '\0';
    if (strcmp(algo, SSHD_ALGO_RSA) != 0 && strcmp(algo, SSHD_ALGO_P256) != 0) {
        return false;
    }

    while (isspace((unsigned char)*p)) {
        p++;
    }
    if (!isgraph((unsigned char)*p)) {
        return false;
    }

    /* Base64 key material, terminated by whitespace. */
    size_t b64_len = 0;
    while (isgraph((unsigned char)*p)) {
        b64_len++;
        p++;
    }
    if (b64_len == 0 || b64_len % 4U != 0U) {
        return false;
    }

    size_t decoded_len = 0;
    if (mbedtls_base64_decode(decoded,
                              decoded_cap,
                              &decoded_len,
                              (const unsigned char *)(p - b64_len),
                              b64_len) != 0 ||
        decoded_len == 0) {
        return false;
    }
    *blob = decoded;
    *blob_len = decoded_len;
    return true;
}
