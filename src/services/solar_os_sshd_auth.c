/* Service request and user authentication (password and publickey). */

#include "solar_os_sshd_internal.h"

#include <string.h>

#include "mbedtls/base64.h"
#include "psa/crypto.h"

#define SSHD_SERVICE_USERAUTH "ssh-userauth"
#define SSHD_SERVICE_CONNECTION "ssh-connection"
#define SSHD_METHOD_PASSWORD "password"
#define SSHD_METHOD_PUBLICKEY "publickey"
#define SSHD_METHOD_NONE "none"
#define SSHD_AUTH_METHODS_LIST "publickey,password"
#define SSHD_ALGO_P256 "ecdsa-sha2-nistp256"
#define SSHD_ALGO_RSA "ssh-rsa"
#define SSHD_AUTHORIZED_KEYS_MAX 16384U
#define SSHD_AUTH_LINE_MIN 16U

static bool password_equal_constant_time(const char *a, const char *b)
{
    volatile unsigned difference = 0;
    const size_t len_a = strlen(a);
    const size_t len_b = strlen(b);
    const size_t max = len_a > len_b ? len_a : len_b;
    for (size_t i = 0; i < max; i++) {
        const unsigned char ca = i < len_a ? (unsigned char)a[i] : 0U;
        const unsigned char cb = i < len_b ? (unsigned char)b[i] : 0U;
        difference |= ca ^ cb;
    }
    difference |= len_a ^ len_b;
    return difference == 0;
}

static int send_userauth_failure(solar_os_sshd_session_t *session)
{
    uint8_t payload[64];
    sshd_buf_t buf;
    sshd_buf_init(&buf, payload, sizeof(payload));
    sshd_put_cstring(&buf, SSHD_AUTH_METHODS_LIST);
    sshd_put_u8(&buf, 0); /* partial_success */
    return sshd_packet_send(session, SSHD_MSG_USERAUTH_FAILURE, payload, buf.len);
}

static int send_userauth_success(solar_os_sshd_session_t *session)
{
    return sshd_packet_send(session, SSHD_MSG_USERAUTH_SUCCESS, NULL, 0);
}

static int send_pk_ok(solar_os_sshd_session_t *session,
                      const uint8_t *algo, size_t algo_len,
                      const uint8_t *blob, size_t blob_len)
{
    uint8_t payload[SSHD_CLIENT_KEY_MAX + 4U];
    sshd_buf_t buf;
    sshd_buf_init(&buf, payload, sizeof(payload));
    sshd_put_string(&buf, algo, algo_len);
    sshd_put_string(&buf, blob, blob_len);
    if (buf.len > buf.cap) {
        return SSHD_ERR_MEMORY;
    }
    return sshd_packet_send(session, SSHD_MSG_USERAUTH_PK_OK, payload, buf.len);
}

static bool authorized_key_match(solar_os_sshd_session_t *session,
                                 const uint8_t *client_blob,
                                 size_t client_blob_len)
{
    if (session->config.authorized_keys_name == NULL ||
        session->config.store.read == NULL ||
        session->config.alloc == NULL ||
        session->config.free_fn == NULL) {
        return false;
    }
    uint8_t *file = session->config.alloc(SSHD_AUTHORIZED_KEYS_MAX);
    if (file == NULL) {
        return false;
    }
    size_t file_len = 0;
    const int rc = session->config.store.read(session->config.store.user,
                                              session->config.authorized_keys_name,
                                              file, SSHD_AUTHORIZED_KEYS_MAX,
                                              &file_len);
    if (rc != 0 || file_len == 0) {
        session->config.free_fn(file);
        return false;
    }

    uint8_t *blob_scratch = session->config.alloc(SSHD_CLIENT_KEY_MAX);
    if (blob_scratch == NULL) {
        session->config.free_fn(file);
        return false;
    }

    bool matched = false;
    size_t start = 0;
    char algo[SSHD_NAME_MAX];
    while (start < file_len && !matched) {
        size_t end = start;
        while (end < file_len && file[end] != '\n') {
            end++;
        }
        size_t line_len = end - start;
        /* Trim a CR before parsing. */
        while (line_len > 0 && file[start + line_len - 1U] == '\r') {
            line_len--;
        }
        if (line_len < SSHD_AUTH_LINE_MIN) {
            start = end + 1U;
            continue;
        }
        /* Parse the line in place; the buffer is ours to mutate. */
        const char saved = file[start + line_len];
        file[start + line_len] = '\0';

        const uint8_t *blob = NULL;
        size_t blob_len = 0;
        if (sshd_keys_parse_authorized_line((const char *)file + start,
                                            blob_scratch, SSHD_CLIENT_KEY_MAX,
                                            algo, sizeof(algo),
                                            &blob, &blob_len) &&
            sshd_blob_equal(blob, blob_len, client_blob, client_blob_len)) {
            matched = true;
        }
        file[start + line_len] = saved;
        start = end + 1U;
    }

    session->config.free_fn(blob_scratch);
    session->config.free_fn(file);
    return matched;
}

/* RFC 4252 section 7 signed data: string(session_id) || USERAUTH_REQUEST
 * (has_sig = false), with every field SSH string-encoded. */
static int auth_hash(solar_os_sshd_session_t *session,
                     const uint8_t *user, size_t user_len,
                     const uint8_t *service, size_t service_len,
                     const uint8_t *method, size_t method_len,
                     const uint8_t *algo, size_t algo_len,
                     const uint8_t *blob, size_t blob_len,
                     uint8_t hash[SSHD_SHA256_LEN])
{
    sshd_crypto_sha256_t ctx;
    if (sshd_crypto_sha256_start(&ctx) != SSHD_OK) {
        return SSHD_ERR_CRYPTO;
    }
    const uint8_t msg = SSHD_MSG_USERAUTH_REQUEST;
    /* RFC 4252 section 7: the signed form of the request always carries
     * has_sig = TRUE, whatever the actual request packet said. */
    const uint8_t true_byte = 1U;
    int rc = SSHD_OK;
    const uint8_t sid_len[4] = {0, 0, 0, (uint8_t)SSHD_SHA256_LEN};
    if (sshd_crypto_sha256_update(&ctx, sid_len, 4U) != SSHD_OK ||
        sshd_crypto_sha256_update(&ctx, session->session_id,
                                  SSHD_SHA256_LEN) != SSHD_OK ||
        sshd_crypto_sha256_update(&ctx, &msg, 1U) != SSHD_OK) {
        rc = SSHD_ERR_CRYPTO;
        goto out;
    }
    if (user_len + service_len + method_len + algo_len + blob_len >
        SSHD_AUTH_HASH_MAX) {
        rc = SSHD_ERR_ARGUMENT;
        goto out;
    }
    /* Re-encode each field with its length prefix. */
    uint8_t fields[SSHD_AUTH_HASH_MAX];
    sshd_buf_t b;
    sshd_buf_init(&b, fields, sizeof(fields));
    sshd_put_string(&b, user, user_len);
    sshd_put_string(&b, service, service_len);
    sshd_put_string(&b, method, method_len);
    sshd_put_u8(&b, true_byte);
    sshd_put_string(&b, algo, algo_len);
    sshd_put_string(&b, blob, blob_len);
    if (b.len > b.cap) {
        rc = SSHD_ERR_MEMORY;
    } else if (sshd_crypto_sha256_update(&ctx, fields, b.len) != SSHD_OK) {
        rc = SSHD_ERR_CRYPTO;
    }
out:
    if (rc == SSHD_OK && sshd_crypto_sha256_finish(&ctx, hash) != SSHD_OK) {
        rc = SSHD_ERR_CRYPTO;
    }
    sshd_crypto_sha256_abort(&ctx);
    return rc;
}

static bool verify_client_signature(solar_os_sshd_session_t *session,
                                    const uint8_t *algo, size_t algo_len,
                                    const uint8_t *blob, size_t blob_len,
                                    const uint8_t *sig, size_t sig_len,
                                    const uint8_t *user, size_t user_len,
                                    const uint8_t *service, size_t service_len,
                                    const uint8_t *method, size_t method_len)
{
    uint8_t hash[SSHD_SHA256_LEN];
    if (auth_hash(session, user, user_len, service, service_len,
                  method, method_len, algo, algo_len, blob, blob_len,
                  hash) != SSHD_OK) {
        return false;
    }

    /* The SSH signature blob: string sig_algo, string signature. */
    sshd_reader_t r = {.data = sig, .len = sig_len, .pos = 0};
    const uint8_t *sig_algo = NULL;
    size_t sig_algo_len = 0;
    const uint8_t *sig_material = NULL;
    size_t sig_material_len = 0;
    if (sshd_reader_string(&r, &sig_algo, &sig_algo_len) != SSHD_OK ||
        sshd_reader_string(&r, &sig_material, &sig_material_len) != SSHD_OK ||
        sig_material_len == 0) {
        return false;
    }

    if (sshd_string_eq(algo, algo_len, SSHD_ALGO_P256)) {
        if (!sshd_string_eq(sig_algo, sig_algo_len, SSHD_ALGO_P256)) {
            return false;
        }
        sshd_reader_t s = {.data = sig_material,
                           .len = sig_material_len,
                           .pos = 0};
        uint8_t raw[SSHD_SHA256_LEN * 2];
        if (sshd_reader_mpint_padded(&s, raw, SSHD_SHA256_LEN) != SSHD_OK ||
            sshd_reader_mpint_padded(&s, raw + SSHD_SHA256_LEN,
                                     SSHD_SHA256_LEN) != SSHD_OK) {
            return false;
        }
        const uint8_t *point = NULL;
        size_t point_len = 0;
        if (!sshd_keys_p256_from_blob(blob, blob_len, &point, &point_len)) {
            return false;
        }
        return sshd_crypto_ecdsa_verify_raw(point, hash,
                                            raw, sizeof(raw)) == SSHD_OK;
    }

    if (sshd_string_eq(algo, algo_len, SSHD_ALGO_RSA)) {
        if (!sshd_string_eq(sig_algo, sig_algo_len, "rsa-sha2-256")) {
            return false;
        }
        const uint8_t *modulus = NULL;
        size_t modulus_len = 0;
        const uint8_t *exponent = NULL;
        size_t exponent_len = 0;
        if (!sshd_keys_rsa_from_blob(blob, blob_len,
                                     &modulus, &modulus_len,
                                     &exponent, &exponent_len)) {
            return false;
        }
        sshd_reader_t s = {.data = sig_material,
                           .len = sig_material_len,
                           .pos = 0};
        uint8_t padded[SSHD_SIGNATURE_MAX];
        if (sshd_reader_mpint_padded(&s, padded, modulus_len) != SSHD_OK) {
            return false;
        }
        /* PKCS#1 v1.5 verifies the digest of the raw auth data; hash is
         * already SHA-256(auth data) from auth_hash. */
        return sshd_crypto_rsa_verify_hash(modulus, modulus_len,
                                           exponent, exponent_len,
                                           hash, SSHD_SHA256_LEN,
                                           false,
                                           padded, modulus_len) == SSHD_OK;
    }
    return false;
}

static int handle_userauth_request(solar_os_sshd_session_t *session,
                                   const uint8_t *payload, size_t payload_len)
{
    sshd_reader_t r = {.data = payload, .len = payload_len, .pos = 0};
    const uint8_t *user = NULL;
    size_t user_len = 0;
    const uint8_t *service = NULL;
    size_t service_len = 0;
    const uint8_t *method = NULL;
    size_t method_len = 0;
    if (sshd_reader_string(&r, &user, &user_len) != SSHD_OK ||
        sshd_reader_string(&r, &service, &service_len) != SSHD_OK ||
        sshd_reader_string(&r, &method, &method_len) != SSHD_OK) {
        return SSHD_ERR_PROTOCOL;
    }
    if (!sshd_string_eq(service, service_len, SSHD_SERVICE_CONNECTION)) {
        return send_userauth_failure(session);
    }

    if (sshd_string_eq(method, method_len, SSHD_METHOD_NONE)) {
        return send_userauth_failure(session);
    }

    if (sshd_string_eq(method, method_len, SSHD_METHOD_PASSWORD)) {
        uint8_t false_byte = 0;
        const uint8_t *password = NULL;
        size_t password_len = 0;
        if (sshd_reader_u8(&r, &false_byte) != SSHD_OK ||
            sshd_reader_string(&r, &password, &password_len) != SSHD_OK ||
            password_len == 0 || password_len > SOLAR_OS_SSHD_PASSWORD_MAX) {
            return send_userauth_failure(session);
        }
        char entered[SOLAR_OS_SSHD_PASSWORD_MAX + 1];
        memcpy(entered, password, password_len);
        entered[password_len] = '\0';
        bool ok = false;
        if (session->config.auth_mode == SOLAR_OS_SSHD_AUTH_PASSWORD) {
            ok = password_equal_constant_time(
                entered,
                session->config.password != NULL ?
                    session->config.password : "");
        } else if (session->config.hooks.password_verify != NULL) {
            ok = session->config.hooks.password_verify(
                session->config.hooks_user, entered);
        }
        memset(entered, 0, sizeof(entered));
        if (!ok) {
            return send_userauth_failure(session);
        }
        session->authenticated = true;
        session->state = SSHD_STATE_SESSION;
        return send_userauth_success(session);
    }

    if (sshd_string_eq(method, method_len, SSHD_METHOD_PUBLICKEY)) {
        uint8_t has_sig = 0;
        const uint8_t *algo = NULL;
        size_t algo_len = 0;
        const uint8_t *blob = NULL;
        size_t blob_len = 0;
        if (sshd_reader_u8(&r, &has_sig) != SSHD_OK ||
            sshd_reader_string(&r, &algo, &algo_len) != SSHD_OK ||
            sshd_reader_string(&r, &blob, &blob_len) != SSHD_OK ||
            blob_len == 0 || blob_len > SSHD_CLIENT_KEY_MAX) {
            return send_userauth_failure(session);
        }
        const bool supported =
            sshd_string_eq(algo, algo_len, SSHD_ALGO_P256) ||
            sshd_string_eq(algo, algo_len, SSHD_ALGO_RSA);

        if (!has_sig) {
            if (!supported ||
                !authorized_key_match(session, blob, blob_len)) {
                return send_userauth_failure(session);
            }
            return send_pk_ok(session, algo, algo_len, blob, blob_len);
        }

        const uint8_t *sig = NULL;
        size_t sig_len = 0;
        if (sshd_reader_string(&r, &sig, &sig_len) != SSHD_OK ||
            sig_len == 0 || sig_len > SSHD_SIGNATURE_MAX) {
            return send_userauth_failure(session);
        }
        if (!supported ||
            !authorized_key_match(session, blob, blob_len) ||
            !verify_client_signature(session,
                                     algo, algo_len,
                                     blob, blob_len,
                                     sig, sig_len,
                                     user, user_len,
                                     service, service_len,
                                     method, method_len)) {
            return send_userauth_failure(session);
        }
        session->authenticated = true;
        session->state = SSHD_STATE_SESSION;
        return send_userauth_success(session);
    }

    return send_userauth_failure(session);
}

int sshd_auth_handle_packet(solar_os_sshd_session_t *session, uint8_t msg,
                            const uint8_t *payload, size_t payload_len)
{
    if (msg == SSHD_MSG_SERVICE_REQUEST) {
        sshd_reader_t r = {.data = payload, .len = payload_len, .pos = 0};
        const uint8_t *name = NULL;
        size_t name_len = 0;
        if (sshd_reader_string(&r, &name, &name_len) != SSHD_OK ||
            !sshd_string_eq(name, name_len, SSHD_SERVICE_USERAUTH)) {
            return SSHD_ERR_PROTOCOL;
        }
        if (sshd_packet_send(session, SSHD_MSG_SERVICE_ACCEPT,
                             payload, payload_len) != SSHD_OK) {
            return SSHD_ERR_TRANSPORT;
        }
        session->service_accepted = true;
        return SSHD_OK;
    }

    if (msg == SSHD_MSG_USERAUTH_REQUEST) {
        if (!session->service_accepted) {
            return SSHD_ERR_STATE;
        }
        return handle_userauth_request(session, payload, payload_len);
    }
    return SSHD_ERR_PROTOCOL;
}

bool sshd_auth_authenticated(const solar_os_sshd_session_t *session)
{
    return session->authenticated;
}
