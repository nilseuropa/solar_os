/* Server-side SSH key exchange: curve25519-sha256 and ecdh-sha2-nistp256
 * with an ecdsa-sha2-nistp256 host key. Rekeying reuses the same machine. */

#include "solar_os_sshd_internal.h"

#include <string.h>

#include "psa/crypto.h"

#define SSHD_KEX_CURVE25519 "curve25519-sha256"
#define SSHD_KEX_CURVE25519_ALT "curve25519-sha256@libssh.org"
#define SSHD_KEX_NISTP256 "ecdh-sha2-nistp256"

static const char *const kex_algorithms[] = {
    SSHD_KEX_CURVE25519,
    SSHD_KEX_CURVE25519_ALT,
    SSHD_KEX_NISTP256,
};

static bool algo_in_list(const char *name, const uint8_t *list, size_t len)
{
    /* An SSH name-list is one string of comma-separated names. */
    if (list == NULL) {
        return false;
    }
    const size_t name_len = strlen(name);
    size_t start = 0;
    for (size_t i = 0; i <= len; i++) {
        if (i == len || list[i] == ',') {
            const size_t item_len = i - start;
            if (item_len == name_len &&
                memcmp(list + start, name, name_len) == 0) {
                return true;
            }
            start = i + 1U;
        }
    }
    return false;
}

/* Choose the first client algorithm that the server supports. */
static bool negotiate_kex(const uint8_t *list, size_t len, char *out, size_t cap)
{
    if (list == NULL) {
        return false;
    }
    size_t start = 0;
    for (size_t i = 0; i <= len; i++) {
        if (i == len || list[i] == ',') {
            const size_t item_len = i - start;
            for (size_t k = 0;
                 k < sizeof(kex_algorithms) / sizeof(kex_algorithms[0]);
                 k++) {
                const size_t algo_len = strlen(kex_algorithms[k]);
                if (item_len == algo_len &&
                    memcmp(list + start, kex_algorithms[k], algo_len) == 0) {
                    if (item_len >= cap) {
                        return false;
                    }
                    memcpy(out, list + start, item_len);
                    out[item_len] = '\0';
                    return true;
                }
            }
            start = i + 1U;
        }
    }
    return false;
}

static int build_kexinit(solar_os_sshd_session_t *session,
                         uint8_t *payload, size_t cap, size_t *len)
{
    sshd_buf_t buf;
    sshd_buf_init(&buf, payload, cap);

    uint8_t cookie[SSHD_KEX_COOKIE_LEN];
    if (sshd_crypto_random(cookie, sizeof(cookie)) != SSHD_OK) {
        return SSHD_ERR_CRYPTO;
    }
    sshd_put_raw(&buf, cookie, sizeof(cookie));
    sshd_put_cstring(&buf, SSHD_KEX_NAMES);
    sshd_put_cstring(&buf, SSHD_HOSTKEY_NAME);
    sshd_put_cstring(&buf, SSHD_CIPHER_NAME);
    sshd_put_cstring(&buf, SSHD_CIPHER_NAME);
    sshd_put_cstring(&buf, "");
    sshd_put_cstring(&buf, "");
    sshd_put_cstring(&buf, SSHD_COMPRESSION_NAME);
    sshd_put_cstring(&buf, SSHD_COMPRESSION_NAME);
    sshd_put_cstring(&buf, "");
    sshd_put_cstring(&buf, "");
    sshd_put_u8(&buf, 0); /* first_kex_packet_follows */
    sshd_put_u32(&buf, 0);
    if (buf.len > buf.cap) {
        return SSHD_ERR_MEMORY;
    }
    *len = buf.len;
    return SSHD_OK;
}

int sshd_kex_start(solar_os_sshd_session_t *session)
{
    uint8_t payload[1024];
    size_t len = 0;
    int rc = build_kexinit(session, payload, sizeof(payload), &len);
    if (rc != SSHD_OK) {
        return rc;
    }
    session->own_kexinit[0] = SSHD_MSG_KEXINIT;
    memcpy(session->own_kexinit + 1U, payload, len);
    session->own_kexinit_len = len + 1U;
    session->state = SSHD_STATE_KEX;
    session->kex_step = SSHD_KEX_STEP_WAIT_KEXINIT;
    return sshd_packet_send(session, SSHD_MSG_KEXINIT, payload, len);
}

static int hash_string(sshd_crypto_sha256_t *ctx, const void *data,
                       size_t len)
{
    const uint32_t wire = (uint32_t)len;
    const uint8_t prefix[4] = {
        (uint8_t)(wire >> 24),
        (uint8_t)(wire >> 16),
        (uint8_t)(wire >> 8),
        (uint8_t)wire,
    };
    if (sshd_crypto_sha256_update(ctx, prefix, 4U) != SSHD_OK ||
        sshd_crypto_sha256_update(ctx, data, len) != SSHD_OK) {
        return SSHD_ERR_CRYPTO;
    }
    return SSHD_OK;
}

static int compute_exchange_hash(solar_os_sshd_session_t *session,
                                 const uint8_t *client_ephemeral,
                                 size_t client_ephemeral_len,
                                 uint8_t hash[SSHD_SHA256_LEN])
{
    sshd_crypto_sha256_t ctx;
    if (sshd_crypto_sha256_start(&ctx) != SSHD_OK) {
        return SSHD_ERR_CRYPTO;
    }
    int rc = SSHD_OK;
    if (hash_string(&ctx, session->client_version,
                    strlen(session->client_version)) != SSHD_OK ||
        hash_string(&ctx, SOLAR_OS_SSHD_BANNER,
                    strlen(SOLAR_OS_SSHD_BANNER)) != SSHD_OK ||
        hash_string(&ctx, session->client_kexinit,
                    session->client_kexinit_len) != SSHD_OK ||
        hash_string(&ctx, session->own_kexinit,
                    session->own_kexinit_len) != SSHD_OK ||
        hash_string(&ctx, session->host_key_blob,
                    session->host_key_blob_len) != SSHD_OK ||
        hash_string(&ctx, client_ephemeral, client_ephemeral_len) != SSHD_OK ||
        hash_string(&ctx, session->ephemeral_pub,
                    session->ephemeral_pub_len) != SSHD_OK ||
        sshd_crypto_sha256_update(&ctx, session->shared_k_mpint,
                                  session->shared_k_mpint_len) != SSHD_OK) {
        rc = SSHD_ERR_CRYPTO;
    }
    if (rc == SSHD_OK && sshd_crypto_sha256_finish(&ctx, hash) != SSHD_OK) {
        rc = SSHD_ERR_CRYPTO;
    }
    sshd_crypto_sha256_abort(&ctx);
    return rc;
}

/* Derive one direction from the shared secret and exchange hash. */
static int derive_keys(solar_os_sshd_session_t *session,
                       sshd_gcm_t *gcm,
                       char iv_letter,
                       char key_letter)
{
    uint8_t iv[SSHD_GCM_NONCE_LEN];
    uint8_t key[SSHD_AES128_KEY_LEN];
    int rc = sshd_kdf_key(session->shared_k_mpint, session->shared_k_mpint_len,
                          session->exchange_hash, iv_letter,
                          session->session_id, SSHD_SHA256_LEN,
                          iv, sizeof(iv));
    if (rc != SSHD_OK) {
        return rc;
    }
    rc = sshd_kdf_key(session->shared_k_mpint, session->shared_k_mpint_len,
                      session->exchange_hash, key_letter,
                      session->session_id, SSHD_SHA256_LEN,
                      key, sizeof(key));
    if (rc != SSHD_OK) {
        return rc;
    }
    return sshd_gcm_set_key(gcm, iv, key);
}

static int send_kex_reply(solar_os_sshd_session_t *session)
{
    uint8_t payload[SSHD_HOSTKEY_BLOB_MAX + SSHD_P256_POINT_LEN + 4U + 256U];
    sshd_buf_t buf;
    sshd_buf_init(&buf, payload, sizeof(payload));

    sshd_put_string(&buf, session->host_key_blob, session->host_key_blob_len);
    sshd_put_string(&buf, session->ephemeral_pub, session->ephemeral_pub_len);

    uint8_t sig[SSHD_SHA256_LEN * 2];
    /* RFC 5656: ECDSA signs a digest of the exchange hash; the SSH layer
     * hashes H with the curve's hash (OpenSSH's sshkey_verify does the
     * same), so sign SHA-256(H). */
    uint8_t h_digest[SSHD_SHA256_LEN];
    if (sshd_crypto_sha256(session->exchange_hash, SSHD_SHA256_LEN,
                           h_digest) != SSHD_OK) {
        return SSHD_ERR_CRYPTO;
    }
    if (sshd_crypto_ecdsa_sign_key(session->host_key,
                                   h_digest,
                                   sig) != SSHD_OK) {
        return SSHD_ERR_CRYPTO;
    }
    /* RFC 5656: the signature blob is mpint r || mpint s. */
    uint8_t sig_body[10 + SSHD_SHA256_LEN * 2];
    size_t sig_body_len = 0;
    size_t part_len = 0;
    if (sshd_mpint_from_raw(sig, SSHD_SHA256_LEN,
                            sig_body, sizeof(sig_body),
                            &part_len) != SSHD_OK) {
        return SSHD_ERR_MEMORY;
    }
    sig_body_len = part_len;
    if (sshd_mpint_from_raw(sig + SSHD_SHA256_LEN, SSHD_SHA256_LEN,
                            sig_body + sig_body_len,
                            sizeof(sig_body) - sig_body_len,
                            &part_len) != SSHD_OK) {
        return SSHD_ERR_MEMORY;
    }
    sig_body_len += part_len;

    uint8_t sig_blob[80 + SSHD_SHA256_LEN * 2];
    sshd_buf_t sig_buf;
    sshd_buf_init(&sig_buf, sig_blob, sizeof(sig_blob));
    sshd_put_cstring(&sig_buf, SSHD_HOSTKEY_NAME);
    sshd_put_string(&sig_buf, sig_body, sig_body_len);
    if (sig_buf.len > sig_buf.cap) {
        return SSHD_ERR_MEMORY;
    }
    sshd_put_string(&buf, sig_blob, sig_buf.len);
    if (buf.len > buf.cap) {
        return SSHD_ERR_MEMORY;
    }

    session->kex_step = SSHD_KEX_STEP_WAIT_NEWKEYS;
    int rc = sshd_packet_send(session, SSHD_MSG_KEXDH_REPLY, payload, buf.len);
    if (rc == SSHD_OK) {
        rc = sshd_packet_send(session, SSHD_MSG_NEWKEYS, NULL, 0);
    }
    if (rc == SSHD_OK) {
        /* Server traffic switches to the new keys right after NEWKEYS. */
        rc = derive_keys(session, &session->tx_gcm, 'B', 'D');
        if (rc == SSHD_OK) {
            session->tx_seq = 0;
            session->tx_active = true;
        }
    }
    return rc;
}

static int handle_kexinit(solar_os_sshd_session_t *session,
                          const uint8_t *payload, size_t payload_len)
{
    /* cookie | kex | hostkey | c2s | s2c | mac c2s | mac s2c | comp c2s |
     * comp s2c | lang c2s | lang s2c | first_follows | reserved */
    sshd_reader_t r = {.data = payload, .len = payload_len, .pos = 0};
    const uint8_t *skip = NULL;
    size_t skip_len = 0;
    const uint8_t *kex_list = NULL;
    size_t kex_list_len = 0;
    const uint8_t *cipher_list = NULL;
    size_t cipher_list_len = 0;

    if (sshd_reader_take(&r, SSHD_KEX_COOKIE_LEN, &skip) != SSHD_OK ||
        sshd_reader_string(&r, &kex_list, &kex_list_len) != SSHD_OK ||
        sshd_reader_string(&r, &skip, &skip_len) != SSHD_OK ||
        sshd_reader_string(&r, &cipher_list, &cipher_list_len) != SSHD_OK ||
        sshd_reader_string(&r, &skip, &skip_len) != SSHD_OK ||
        sshd_reader_string(&r, &skip, &skip_len) != SSHD_OK ||
        sshd_reader_string(&r, &skip, &skip_len) != SSHD_OK ||
        sshd_reader_string(&r, &skip, &skip_len) != SSHD_OK ||
        sshd_reader_string(&r, &skip, &skip_len) != SSHD_OK ||
        sshd_reader_string(&r, &skip, &skip_len) != SSHD_OK ||
        sshd_reader_string(&r, &skip, &skip_len) != SSHD_OK) {
        return SSHD_ERR_PROTOCOL;
    }

    if (!negotiate_kex(kex_list, kex_list_len,
                       session->kex_algo, sizeof(session->kex_algo))) {
        return SSHD_ERR_PROTOCOL;
    }
    if (!algo_in_list(SSHD_CIPHER_NAME, cipher_list, cipher_list_len)) {
        return SSHD_ERR_PROTOCOL;
    }

    /* Fresh ephemeral material for every KEXINIT (initial or rekey). */
    sshd_crypto_key_destroy(session->ephemeral_key);
    session->ephemeral_key = PSA_KEY_ID_NULL;
    session->ephemeral_p256 =
        sshd_string_eq(session->kex_algo, strlen(session->kex_algo),
                       SSHD_KEX_NISTP256);
    if (session->ephemeral_p256) {
        if (sshd_crypto_p256_generate(&session->ephemeral_key,
                                      session->ephemeral_pub) != SSHD_OK) {
            return SSHD_ERR_CRYPTO;
        }
        session->ephemeral_pub_len = SSHD_P256_POINT_LEN;
    } else {
        if (sshd_crypto_x25519_generate(&session->ephemeral_key,
                                        session->ephemeral_pub) != SSHD_OK) {
            return SSHD_ERR_CRYPTO;
        }
        session->ephemeral_pub_len = SSHD_X25519_LEN;
    }

    if (payload_len + 1U > sizeof(session->client_kexinit)) {
        return SSHD_ERR_MEMORY;
    }
    /* RFC 4253 section 8: I_C/I_S are the payloads of the KEXINIT packets,
     * which include the message code byte. */
    session->client_kexinit[0] = SSHD_MSG_KEXINIT;
    memcpy(session->client_kexinit + 1U, payload, payload_len);
    session->client_kexinit_len = payload_len + 1U;

    if (session->kex_step == SSHD_KEX_STEP_WAIT_KEXINIT) {
        session->kex_step = SSHD_KEX_STEP_WAIT_INIT;
        return SSHD_OK;
    }

    /* Rekey initiated by the client: answer with our own KEXINIT. */
    uint8_t our[1024];
    size_t our_len = 0;
    int rc = build_kexinit(session, our, sizeof(our), &our_len);
    if (rc != SSHD_OK) {
        return rc;
    }
    session->own_kexinit[0] = SSHD_MSG_KEXINIT;
    memcpy(session->own_kexinit + 1U, our, our_len);
    session->own_kexinit_len = our_len + 1U;
    session->kex_step = SSHD_KEX_STEP_WAIT_INIT;
    session->rekey_active = true;
    return sshd_packet_send(session, SSHD_MSG_KEXINIT, our, our_len);
}

static int handle_kexdh_init(solar_os_sshd_session_t *session,
                             const uint8_t *payload, size_t payload_len)
{
    if (session->kex_step != SSHD_KEX_STEP_WAIT_INIT) {
        return SSHD_ERR_STATE;
    }

    sshd_reader_t r = {.data = payload, .len = payload_len, .pos = 0};
    const uint8_t *client_ephemeral = NULL;
    size_t client_len = 0;
    if (sshd_reader_string(&r, &client_ephemeral, &client_len) != SSHD_OK) {
        return SSHD_ERR_PROTOCOL;
    }

    const size_t expected =
        session->ephemeral_p256 ? SSHD_P256_POINT_LEN : SSHD_X25519_LEN;
    if (client_len != expected) {
        return SSHD_ERR_PROTOCOL;
    }

    int rc = session->ephemeral_p256 ?
                 sshd_crypto_p256_shared(session->ephemeral_key,
                                         client_ephemeral, client_len,
                                         session->shared_k) :
                 sshd_crypto_x25519_shared(session->ephemeral_key,
                                           client_ephemeral, client_len,
                                           session->shared_k);
    if (rc != SSHD_OK) {
        return rc;
    }
    rc = sshd_mpint_from_raw(session->shared_k, SSHD_X25519_LEN,
                        session->shared_k_mpint,
                        sizeof(session->shared_k_mpint),
                        &session->shared_k_mpint_len);
    if (rc != SSHD_OK) {
        return rc;
    }

    rc = compute_exchange_hash(session, client_ephemeral, client_len,
                               session->exchange_hash);
    if (rc != SSHD_OK) {
        return rc;
    }

    sshd_crypto_key_destroy(session->ephemeral_key);
    session->ephemeral_key = PSA_KEY_ID_NULL;

    /* The session identifier is fixed by the first exchange. */
    if (!session->session_id_valid) {
        memcpy(session->session_id, session->exchange_hash, SSHD_SHA256_LEN);
        session->session_id_valid = true;
    }
    return send_kex_reply(session);
}

static int handle_newkeys(solar_os_sshd_session_t *session)
{
    if (session->kex_step != SSHD_KEX_STEP_WAIT_NEWKEYS) {
        return SSHD_ERR_STATE;
    }
    int rc = derive_keys(session, &session->rx_gcm, 'A', 'C');
    if (rc != SSHD_OK) {
        return rc;
    }
    session->rx_seq = 0;
    session->rx_active = true;
    session->rekey_active = false;
    session->kex_step = SSHD_KEX_STEP_DONE;
    session->state = session->authenticated ?
                        SSHD_STATE_SESSION :
                        SSHD_STATE_AUTH;
    return SSHD_OK;
}

int sshd_kex_handle_packet(solar_os_sshd_session_t *session, uint8_t msg,
                           const uint8_t *payload, size_t payload_len)
{
    switch (msg) {
    case SSHD_MSG_KEXINIT:
        return handle_kexinit(session, payload, payload_len);
    case SSHD_MSG_KEXDH_INIT:
        return handle_kexdh_init(session, payload, payload_len);
    case SSHD_MSG_NEWKEYS:
        return handle_newkeys(session);
    default:
        return SSHD_ERR_PROTOCOL;
    }
}

bool sshd_kex_active(const solar_os_sshd_session_t *session)
{
    return session->kex_step != SSHD_KEX_STEP_DONE;
}
