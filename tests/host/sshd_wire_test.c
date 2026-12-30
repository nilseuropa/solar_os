/* Host unit tests for the SSH transport wire layer: primitives, mpints,
 * key derivation, key blob parsing, and the authorized-keys line parser.
 * Crypto interop is covered by sshd_interop_test. */

#include <stdio.h>
#include <string.h>

#include "solar_os_sshd_internal.h"

static int failures = 0;

#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
            failures++;                                                   \
        }                                                                 \
    } while (0)

static void test_put_get_roundtrip(void)
{
    uint8_t storage[64];
    sshd_buf_t buf;
    sshd_buf_init(&buf, storage, sizeof(storage));

    sshd_put_u8(&buf, 0xAB);
    sshd_put_u32(&buf, 0x01020304U);
    sshd_put_cstring(&buf, "ssh");
    sshd_put_raw(&buf, "\x01\x02", 2U);
    CHECK(buf.len == 4U + 4U + 4U + 2U);
    CHECK(buf.len <= buf.cap);

    sshd_reader_t r = {.data = storage, .len = buf.len, .pos = 0};
    uint8_t byte = 0;
    uint32_t value = 0;
    const uint8_t *text = NULL;
    size_t text_len = 0;
    const uint8_t *raw = NULL;
    CHECK(sshd_reader_u8(&r, &byte) == SSHD_OK && byte == 0xAB);
    CHECK(sshd_reader_u32(&r, &value) == SSHD_OK && value == 0x01020304U);
    CHECK(sshd_reader_string(&r, &text, &text_len) == SSHD_OK &&
          text_len == 3U && memcmp(text, "ssh", 3U) == 0);
    CHECK(sshd_reader_take(&r, 2U, &raw) == SSHD_OK &&
          raw[0] == 0x01 && raw[1] == 0x02);
    CHECK(r.pos == r.len);
    CHECK(sshd_reader_u8(&r, &byte) == SSHD_ERR_PROTOCOL);
}

static void test_reader_bounds(void)
{
    uint8_t storage[8];
    sshd_buf_t buf;
    sshd_buf_init(&buf, storage, sizeof(storage));
    sshd_put_string(&buf, "12345678", 8U);
    /* Truncated string header or body must fail cleanly. */
    sshd_reader_t r = {.data = storage, .len = 3U, .pos = 0};
    const uint8_t *data = NULL;
    size_t len = 0;
    CHECK(sshd_reader_string(&r, &data, &len) == SSHD_ERR_PROTOCOL);

    sshd_reader_t r2 = {.data = storage, .len = 11U, .pos = 0};
    CHECK(sshd_reader_string(&r2, &data, &len) == SSHD_ERR_PROTOCOL);
    sshd_reader_t r3 = {.data = storage, .len = 12U, .pos = 0};
    CHECK(sshd_reader_string(&r3, &data, &len) == SSHD_OK && len == 8U);
}

static void test_mpint_padded(void)
{
    /* mpint with a stripped leading zero must left-pad on read. */
    uint8_t storage[32];
    sshd_buf_t buf;
    sshd_buf_init(&buf, storage, sizeof(storage));
    sshd_put_string(&buf, "\x80\x01", 2U);
    sshd_reader_t r = {.data = storage, .len = buf.len, .pos = 0};
    uint8_t padded[8];
    CHECK(sshd_reader_mpint_padded(&r, padded, sizeof(padded)) == SSHD_OK);
    static const uint8_t expected[8] = {0, 0, 0, 0, 0, 0, 0x80, 0x01};
    CHECK(memcmp(padded, expected, sizeof(padded)) == 0);

    /* Overlong mpint must be rejected. */
    sshd_buf_t big;
    sshd_buf_init(&big, storage, sizeof(storage));
    sshd_put_string(&big, "\x01\x02\x03\x04\x05\x06\x07\x08\x09", 9U);
    sshd_reader_t r2 = {.data = storage, .len = big.len, .pos = 0};
    CHECK(sshd_reader_mpint_padded(&r2, padded, 4U) == SSHD_ERR_PROTOCOL);
}

static void test_string_helpers(void)
{
    const uint8_t value[] = "curve25519-sha256";
    CHECK(sshd_string_eq(value, sizeof(value) - 1U, "curve25519-sha256"));
    CHECK(!sshd_string_eq(value, sizeof(value) - 1U, "ecdh-sha2-nistp256"));
    CHECK(!sshd_string_eq(value, 11U, "curve25519-sha256"));
    CHECK(sshd_blob_equal("abc", 3U, "abc", 3U));
    CHECK(!sshd_blob_equal("abc", 3U, "abd", 3U));
    CHECK(!sshd_blob_equal("abc", 3U, "abc", 2U));
}

static void test_mpint_from_raw_format(void)
{
    /* The exchange-hash mpint builder lives in the kex module; verify the
     * KDF consumes one produced earlier: derive 64 bytes in two steps. */
    const uint8_t k[] = {0x01, 0x02, 0x03};
    const uint8_t h[SSHD_SHA256_LEN] = {0};
    const uint8_t sid[SSHD_SHA256_LEN] = {0};
    uint8_t out[64];
    CHECK(sshd_kdf_key(k, sizeof(k), h, 'A', sid, sizeof(sid), out, 32U) == SSHD_OK);
    CHECK(sshd_kdf_key(k, sizeof(k), h, 'A', sid, sizeof(sid), out, 64U) == SSHD_OK);
    uint8_t iv[12];
    CHECK(sshd_kdf_key(k, sizeof(k), h, 'B', sid, sizeof(sid), iv, sizeof(iv)) == SSHD_OK);
    /* Distinct letters must derive distinct material. */
    uint8_t other[12];
    CHECK(sshd_kdf_key(k, sizeof(k), h, 'C', sid, sizeof(sid), other, sizeof(other)) == SSHD_OK);
    CHECK(memcmp(iv, other, sizeof(iv)) != 0);
}

static void test_rsa_blob_and_der(void)
{
    /* Build an ssh-rsa blob: string "ssh-rsa", string e, string n. */
    uint8_t blob[128];
    sshd_buf_t buf;
    sshd_buf_init(&buf, blob, sizeof(blob));
    sshd_put_cstring(&buf, "ssh-rsa");
    sshd_put_string(&buf, "\x01\x00\x01", 3U);           /* 65537 */
    sshd_put_string(&buf, "\xc0\xff\xee", 3U);           /* tiny "modulus" */
    const uint8_t *modulus = NULL;
    size_t modulus_len = 0;
    const uint8_t *exponent = NULL;
    size_t exponent_len = 0;
    CHECK(sshd_keys_rsa_from_blob(blob, buf.len, &modulus, &modulus_len,
                                  &exponent, &exponent_len));
    CHECK(modulus_len == 3U && modulus[0] == 0xc0);
    CHECK(exponent_len == 3U && exponent[0] == 0x01);

    uint8_t der[128];
    size_t der_len = 0;
    CHECK(sshd_keys_rsa_pkcs1_der(modulus, modulus_len,
                                  exponent, exponent_len,
                                  der, sizeof(der), &der_len) == SSHD_OK);
    /* SEQUENCE(30) + len 10: INTEGER(02) len 3 || INTEGER(02) len 3. */
    CHECK(der_len == 2U + 10U);
    CHECK(der[0] == 0x30U && der[1] == 0x0AU);
    CHECK(der[2] == 0x02U && der[3] == 0x03U);
    CHECK(der[7] == 0x02U && der[8] == 0x03U);

    /* Wrong algorithm name must be rejected. */
    sshd_buf_t bad;
    sshd_buf_init(&bad, blob, sizeof(blob));
    sshd_put_cstring(&bad, "ecdsa-sha2-nistp256");
    sshd_put_string(&bad, "\x01", 1U);
    sshd_put_string(&bad, "\x02", 1U);
    CHECK(!sshd_keys_rsa_from_blob(blob, bad.len, &modulus, &modulus_len,
                                   &exponent, &exponent_len));
}

static void test_p256_blob_and_extract(void)
{
    uint8_t point[SSHD_P256_POINT_LEN];
    memset(point, 0, sizeof(point));
    point[0] = 0x04;
    for (size_t i = 1; i < sizeof(point); i++) {
        point[i] = (uint8_t)i;
    }
    uint8_t blob[128];
    size_t blob_len = 0;
    CHECK(sshd_keys_p256_blob(point, blob, sizeof(blob), &blob_len) == SSHD_OK);
    CHECK(blob_len == 4U + 19U + 4U + 8U + 4U + SSHD_P256_POINT_LEN);

    const uint8_t *parsed = NULL;
    size_t parsed_len = 0;
    CHECK(sshd_keys_p256_from_blob(blob, blob_len, &parsed, &parsed_len));
    CHECK(parsed_len == SSHD_P256_POINT_LEN && parsed[0] == 0x04);
    CHECK(memcmp(parsed, point, sizeof(point)) == 0);

    /* A compressed point must be rejected. */
    blob[blob_len - 1U] ^= 0xFFU;
    uint8_t compressed = 0x02;
    blob[blob_len - SSHD_P256_POINT_LEN] = compressed;
    CHECK(!sshd_keys_p256_from_blob(blob, blob_len, &parsed, &parsed_len));
}

static void test_authorized_line(void)
{
    uint8_t point[SSHD_P256_POINT_LEN];
    memset(point, 0, sizeof(point));
    point[0] = 0x04;
    for (size_t i = 1; i < sizeof(point); i++) {
        point[i] = (uint8_t)(i * 3U);
    }
    uint8_t blob[128];
    size_t blob_len = 0;
    CHECK(sshd_keys_p256_blob(point, blob, sizeof(blob), &blob_len) == SSHD_OK);

    /* Base64-encode the blob with mbedtls/base64 (already linked). */
    char line[512];
    size_t b64_len = 0;
    extern int mbedtls_base64_encode(unsigned char *dst, size_t dlen,
                                     size_t *olen, const unsigned char *src,
                                     size_t slen);
    memcpy(line, "ecdsa-sha2-nistp256 ", 20U);
    CHECK(mbedtls_base64_encode((unsigned char *)line + 20U,
                                sizeof(line) - 21U, &b64_len,
                                blob, blob_len) == 0);
    line[20U + b64_len] = '\0';

    uint8_t scratch[SSHD_CLIENT_KEY_MAX];
    char algo[SSHD_NAME_MAX];
    const uint8_t *parsed = NULL;
    size_t parsed_len = 0;
    CHECK(sshd_keys_parse_authorized_line(line,
                                          scratch, sizeof(scratch),
                                          algo, sizeof(algo),
                                          &parsed, &parsed_len));
    CHECK(strcmp(algo, "ecdsa-sha2-nistp256") == 0);
    CHECK(parsed_len == blob_len && memcmp(parsed, blob, blob_len) == 0);

    /* Comments, blank lines, and unknown algorithms must be rejected. */
    CHECK(!sshd_keys_parse_authorized_line("# comment",
                                           scratch, sizeof(scratch),
                                           algo, sizeof(algo),
                                           &parsed, &parsed_len));
    CHECK(!sshd_keys_parse_authorized_line("",
                                           scratch, sizeof(scratch),
                                           algo, sizeof(algo),
                                           &parsed, &parsed_len));
    CHECK(!sshd_keys_parse_authorized_line("ssh-dss AAAA",
                                           scratch, sizeof(scratch),
                                           algo, sizeof(algo),
                                           &parsed, &parsed_len));
}

static void test_gcm_roundtrip(void)
{
    sshd_gcm_t gcm = {PSA_KEY_ID_NULL, {0}};
    uint8_t key[SSHD_AES128_KEY_LEN];
    memset(key, 0x42, sizeof(key));
    uint8_t iv[SSHD_GCM_NONCE_LEN];
    for (size_t i = 0; i < sizeof(iv); i++) {
        iv[i] = (uint8_t)(0xF0 + i);
    }
    CHECK(sshd_gcm_set_key(&gcm, iv, key) == SSHD_OK);

    const uint8_t aad[4] = {0x00, 0x00, 0x00, 0x20};
    uint8_t plain[32];
    for (size_t i = 0; i < sizeof(plain); i++) {
        plain[i] = (uint8_t)(i * 7U);
    }
    uint8_t cipher[48];
    size_t cipher_len = 0;
    CHECK(sshd_gcm_encrypt(&gcm, 0U, aad, sizeof(aad),
                           plain, sizeof(plain),
                           cipher, sizeof(cipher),
                           &cipher_len) == SSHD_OK);
    CHECK(cipher_len == sizeof(plain) + SSHD_GCM_TAG_LEN);

    uint8_t back[32];
    size_t back_len = 0;
    CHECK(sshd_gcm_decrypt(&gcm, 0U, aad, sizeof(aad),
                           cipher, cipher_len,
                           back, sizeof(back), &back_len) == SSHD_OK);
    CHECK(back_len == sizeof(plain));
    CHECK(memcmp(back, plain, sizeof(plain)) == 0);

    /* A different sequence number must fail authentication. */
    CHECK(sshd_gcm_decrypt(&gcm, 1U, aad, sizeof(aad),
                           cipher, cipher_len,
                           back, sizeof(back), &back_len) == SSHD_ERR_CRYPTO);

    /* Tampered ciphertext must fail authentication. */
    cipher[5] ^= 0x80U;
    CHECK(sshd_gcm_decrypt(&gcm, 0U, aad, sizeof(aad),
                           cipher, cipher_len,
                           back, sizeof(back), &back_len) == SSHD_ERR_CRYPTO);
    sshd_gcm_free(&gcm);
}

int main(void)
{
    if (psa_crypto_init() != PSA_SUCCESS) {
        printf("FAIL: psa_crypto_init\n");
        return 1;
    }
    test_put_get_roundtrip();
    test_reader_bounds();
    test_mpint_padded();
    test_string_helpers();
    test_mpint_from_raw_format();
    test_rsa_blob_and_der();
    test_p256_blob_and_extract();
    test_authorized_line();
    test_gcm_roundtrip();
    if (failures > 0) {
        printf("sshd_wire_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("sshd_wire_test: ok\n");
    return 0;
}
