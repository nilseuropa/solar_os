/* SSH transport session: version exchange, binary packet protocol, packet
 * dispatch, and the port-shell bridge. Portable core: IO, storage, crypto
 * acceleration, and timing arrive through the config. */

#include "solar_os_sshd_internal.h"

#include <string.h>

#include "esp_err.h"
#include "psa/crypto.h"

#define SSHD_LOOP_TIMEOUT_MS 100U
#define SSHD_BANNER_TIMEOUT_MS 5000U
#define SSHD_AUTH_TIMEOUT_MS 60000U
#define SSHD_BANNER_LINES_MAX 16U
#define SSHD_PAD_MIN 4U
#define SSHD_PAD_ALIGN 8U
/* SSH disconnect reason codes (RFC 4253 section 11.1). */
#define SSHD_DISCONNECT_PROTOCOL_ERROR 2U
#define SSHD_DISCONNECT_AUTH_CANCELLED_BY_USER 13U

static void session_lock(solar_os_sshd_session_t *session)
{
    if (session->config.lock != NULL) {
        session->config.lock(session->config.lock_user);
    }
}

static void session_unlock(solar_os_sshd_session_t *session)
{
    if (session->config.unlock != NULL) {
        session->config.unlock(session->config.lock_user);
    }
}

static void *session_alloc(solar_os_sshd_session_t *session, size_t size)
{
    return session->config.alloc(size);
}

static void session_free_ptr(solar_os_sshd_session_t *session, void *ptr)
{
    session->config.free_fn(ptr);
}

/* ---- binary packet protocol ---- */

int sshd_packet_send(solar_os_sshd_session_t *session,
                     uint8_t msg, const uint8_t *payload, size_t payload_len)
{
    if (session == NULL || session->disconnected) {
        return SSHD_ERR_CLOSED;
    }

    /* packet_length covers the padlen byte, the message byte, the payload
     * and the padding (RFC 4253 section 6). Before the NEWKEYS switch the
     * total wire size aligns to 8 (the no-cipher block size); after the
     * switch to AES-GCM the encrypted body aligns to the 16-byte cipher
     * block, since the length prefix is plaintext AAD and OpenSSH checks
     * the body against the cipher block size. */
    size_t body_len = 2U + payload_len;
    size_t padding;
    if (session->tx_active) {
        padding = 16U - (body_len % 16U);
        if (padding < SSHD_PAD_MIN) {
            padding += 16U;
        }
    } else {
        padding = SSHD_PAD_ALIGN - ((body_len + 4U) % SSHD_PAD_ALIGN);
        if (padding < SSHD_PAD_MIN) {
            padding += SSHD_PAD_ALIGN;
        }
    }
    const size_t packet_length = body_len + padding;
    const size_t total = 4U + packet_length +
                         (session->tx_active ? SSHD_GCM_TAG_LEN : 0U);
    if (total > SSHD_OUT_PACKET_MAX + 64U) {
        return SSHD_ERR_MEMORY;
    }

    sshd_buf_t out;
    sshd_buf_init(&out, session->out_buf, total);
    sshd_put_u32(&out, (uint32_t)packet_length);
    const uint8_t *length_aad = session->out_buf;
    sshd_put_u8(&out, (uint8_t)padding);
    sshd_put_u8(&out, msg);
    sshd_put_raw(&out, payload, payload_len);
    if (padding > 0) {
        uint8_t pad[SSHD_PAD_MIN + 16U]; /* min 4, up to align+3 */
        if (sshd_crypto_random(pad, padding) != SSHD_OK) {
            return SSHD_ERR_CRYPTO;
        }
        sshd_put_raw(&out, pad, padding);
    }
    if (out.len != total - (session->tx_active ? SSHD_GCM_TAG_LEN : 0U)) {
        return SSHD_ERR_MEMORY;
    }

    if (session->tx_active) {
        uint8_t *cipher_out = session->out_buf + 4U;
        size_t cipher_len = 0;
        if (sshd_gcm_encrypt(&session->tx_gcm,
                             session->tx_seq,
                             length_aad, 4U,
                             session->out_buf + 4U, packet_length,
                             cipher_out,
                             packet_length + SSHD_GCM_TAG_LEN,
                             &cipher_len) != SSHD_OK ||
            cipher_len != packet_length + SSHD_GCM_TAG_LEN) {
            return SSHD_ERR_CRYPTO;
        }
        out.len = 4U + cipher_len;
    }
    session->tx_seq++;

    const int rc = session->config.io.send(session->config.io.user,
                                           session->out_buf, out.len);
    if (rc != 0) {
        session->disconnected = true;
        return SSHD_ERR_TRANSPORT;
    }
    return SSHD_OK;
}

int sshd_send_disconnect(solar_os_sshd_session_t *session,
                         uint32_t reason, const char *description)
{
    uint8_t payload[128];
    sshd_buf_t buf;
    sshd_buf_init(&buf, payload, sizeof(payload));
    sshd_put_u32(&buf, reason);
    sshd_put_cstring(&buf, description != NULL ? description : "");
    sshd_put_cstring(&buf, "");
    return sshd_packet_send(session, SSHD_MSG_DISCONNECT, payload, buf.len);
}

/* Read exactly len bytes, preserving progress across timeouts. */
static int io_read_exact(solar_os_sshd_session_t *session,
                         uint8_t *data, size_t len, uint32_t timeout_ms)
{
    while (session->read_progress < len) {
        const int rc = session->config.io.recv(session->config.io.user,
                                               data + session->read_progress,
                                               len - session->read_progress,
                                               timeout_ms);
        if (rc == 0) {
            return SSHD_ERR_CLOSED;
        }
        if (rc < 0) {
            return rc == -1 ? SSHD_ERR_AGAIN : SSHD_ERR_TRANSPORT;
        }
        session->read_progress += (size_t)rc;
    }
    session->read_progress = 0;
    return SSHD_OK;
}

int sshd_packet_read(solar_os_sshd_session_t *session, uint32_t timeout_ms)
{
    /* Length prefix: plaintext on the wire; progress survives timeouts. */
    int rc = io_read_exact(session,
                           session->rx_len_buf + session->rx_len_have,
                           4U - session->rx_len_have,
                           timeout_ms);
    if (rc != SSHD_OK) {
        return rc;
    }
    session->rx_len_have = 0;
    const uint32_t packet_length =
        ((uint32_t)session->rx_len_buf[0] << 24) |
        ((uint32_t)session->rx_len_buf[1] << 16) |
        ((uint32_t)session->rx_len_buf[2] << 8) |
        (uint32_t)session->rx_len_buf[3];
    if (packet_length < 1U || packet_length > SSHD_PACKET_MAX) {
        return SSHD_ERR_PROTOCOL;
    }

    const size_t wire_len =
        session->rx_active ? packet_length + SSHD_GCM_TAG_LEN : packet_length;
    rc = io_read_exact(session, session->in_buf, wire_len, timeout_ms);
    if (rc != SSHD_OK) {
        return rc;
    }

    size_t body_len = packet_length;
    if (session->rx_active) {
        size_t plain_len = 0;
        if (sshd_gcm_decrypt(&session->rx_gcm,
                             session->rx_seq,
                             session->rx_len_buf, 4U,
                             session->in_buf, wire_len,
                             session->in_buf, wire_len,
                             &plain_len) != SSHD_OK ||
            plain_len != packet_length) {
            return SSHD_ERR_PROTOCOL;
        }
        session->rx_seq++;
    }

    const uint8_t padlen = session->in_buf[0];
    if (padlen < SSHD_PAD_MIN || (size_t)padlen + 1U > body_len) {
        return SSHD_ERR_PROTOCOL;
    }
    /* Payload (msg byte first) follows the padlen byte; padding_length
     * counts the padding bytes AFTER the payload (RFC 4253 section 6). */
    session->in_len = body_len - 1U - padlen;
    memmove(session->in_buf, session->in_buf + 1U, session->in_len);
    return SSHD_OK;
}

/* ---- version exchange ---- */

static int exchange_versions(solar_os_sshd_session_t *session)
{
    const char banner[] = SOLAR_OS_SSHD_BANNER "\r\n";
    if (session->config.io.send(session->config.io.user,
                                (const uint8_t *)banner,
                                strlen(banner)) != 0) {
        session->disconnected = true;
        return SSHD_ERR_TRANSPORT;
    }

    for (size_t line = 0; line < SSHD_BANNER_LINES_MAX; line++) {
        char text[SSHD_BANNER_MAX + 2];
        size_t len = 0;
        uint32_t waited = 0;
        for (;;) {
            uint8_t byte = 0;
            const int rc = io_read_exact(session, &byte, 1U,
                                         SSHD_LOOP_TIMEOUT_MS);
            if (rc == SSHD_ERR_AGAIN) {
                waited += SSHD_LOOP_TIMEOUT_MS;
                if (waited < SSHD_BANNER_TIMEOUT_MS &&
                    !session->stop_requested) {
                    continue;
                }
                return SSHD_ERR_TRANSPORT;
            }
            if (rc != SSHD_OK) {
                return rc;
            }
            if (byte == '\n') {
                break;
            }
            if (len < sizeof(text) - 1U) {
                text[len++] = (char)byte;
            }
        }
        if (len > 0 && text[len - 1] == '\r') {
            len--;
        }
        text[len] = '\0';
        if (strncmp(text, "SSH-", 4U) == 0) {
            if (len > SSHD_BANNER_MAX) {
                return SSHD_ERR_PROTOCOL;
            }
            memcpy(session->client_version, text, len);
            session->client_version[len] = '\0';
            session->client_version_len = len;
            return SSHD_OK;
        }
        /* RFC 4253: other lines precede the banner; keep scanning. */
    }
    return SSHD_ERR_PROTOCOL;
}

/* ---- packet dispatch ---- */

static bool is_kex_message(uint8_t msg)
{
    return msg == SSHD_MSG_KEXINIT ||
           msg == SSHD_MSG_NEWKEYS ||
           (msg >= 30U && msg <= 49U);
}

static int handle_global_request(solar_os_sshd_session_t *session,
                                 const uint8_t *payload, size_t payload_len)
{
    sshd_reader_t r = {.data = payload, .len = payload_len, .pos = 0};
    const uint8_t *name = NULL;
    size_t name_len = 0;
    uint8_t want_reply = 0;
    if (sshd_reader_string(&r, &name, &name_len) != SSHD_OK ||
        sshd_reader_u8(&r, &want_reply) != SSHD_OK) {
        return SSHD_ERR_PROTOCOL;
    }
    if (want_reply) {
        return sshd_packet_send(session, SSHD_MSG_REQUEST_FAILURE, NULL, 0);
    }
    return SSHD_OK;
}

static int dispatch(solar_os_sshd_session_t *session,
                    uint8_t msg, const uint8_t *payload, size_t payload_len)
{
    switch (msg) {
    case SSHD_MSG_DISCONNECT:
        session->disconnected = true;
        return SSHD_ERR_CLOSED;
    case SSHD_MSG_IGNORE:
    case SSHD_MSG_DEBUG:
        return SSHD_OK;
    case SSHD_MSG_UNIMPLEMENTED:
        return SSHD_OK;
    default:
        break;
    }

    if (is_kex_message(msg) ||
        session->state == SSHD_STATE_KEX) {
        return sshd_kex_handle_packet(session, msg, payload, payload_len);
    }

    if (msg == SSHD_MSG_GLOBAL_REQUEST) {
        return handle_global_request(session, payload, payload_len);
    }

    if (session->state == SSHD_STATE_AUTH ||
        (session->state == SSHD_STATE_SESSION &&
         (msg == SSHD_MSG_SERVICE_REQUEST || msg == SSHD_MSG_USERAUTH_REQUEST))) {
        return sshd_auth_handle_packet(session, msg, payload, payload_len);
    }

    if (session->state == SSHD_STATE_SESSION) {
        if (msg >= 90U && msg <= 100U) {
            return sshd_channel_handle_packet(session, msg,
                                              payload, payload_len);
        }
        (void)sshd_packet_send(session, SSHD_MSG_UNIMPLEMENTED, NULL, 0);
        return SSHD_OK;
    }
    return SSHD_ERR_PROTOCOL;
}

/* ---- shell bridge rings ---- */

static size_t ring_pop(uint8_t *ring, size_t ring_len,
                       size_t *head, size_t *count,
                       uint8_t *out, size_t len)
{
    size_t taken = 0;
    while (taken < len && *count > 0) {
        out[taken++] = ring[*head];
        *head = (*head + 1U) % ring_len;
        (*count)--;
    }
    return taken;
}

esp_err_t solar_os_sshd_port_read(solar_os_sshd_session_t *session,
                                  uint8_t *data,
                                  size_t len,
                                  uint32_t timeout_ms,
                                  size_t *read_len)
{
    if (read_len != NULL) {
        *read_len = 0;
    }
    if (session == NULL || data == NULL || len == 0 || read_len == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    uint32_t waited = 0;
    for (;;) {
        session_lock(session);
        const size_t taken = ring_pop(session->to_shell,
                                      SSHD_TO_SHELL_RING_LEN,
                                      &session->to_shell_head,
                                      &session->to_shell_count,
                                      data, len);
        session_unlock(session);
        if (taken > 0) {
            sshd_channel_client_consumed(session, taken);
            *read_len = taken;
            return ESP_OK;
        }
        if (session->stop_requested || session->disconnected ||
            session->channel_closed) {
            return ESP_FAIL;
        }
        if (waited >= timeout_ms) {
            return ESP_ERR_TIMEOUT;
        }
        const uint32_t step = timeout_ms - waited < 20U ?
                                  timeout_ms - waited : 20U;
        if (session->config.wait_ms != NULL) {
            session->config.wait_ms(step);
        }
        waited += step;
    }
}

esp_err_t solar_os_sshd_port_write(solar_os_sshd_session_t *session,
                                   const uint8_t *data,
                                   size_t len,
                                   size_t *written)
{
    if (written != NULL) {
        *written = 0;
    }
    if (session == NULL || (data == NULL && len > 0)) {
        return ESP_ERR_INVALID_ARG;
    }

    for (size_t i = 0; i < len;) {
        session_lock(session);
        const size_t ring_len = SSHD_TO_NET_RING_LEN;
        const size_t head = session->to_net_head;
        const size_t count = session->to_net_count;
        const size_t room = ring_len - count;
        const size_t chunk = len - i < room ? len - i : room;
        if (chunk > 0) {
            const size_t first = ring_len - head < chunk ?
                                     ring_len - head : chunk;
            memcpy(session->to_net + head, data + i, first);
            if (chunk > first) {
                memcpy(session->to_net, data + i + first, chunk - first);
            }
            session->to_net_count = count + chunk;
            i += chunk;
        }
        session_unlock(session);
        if (chunk == 0U) {
            if (session->stop_requested || session->disconnected ||
                session->channel_closed) {
                return ESP_FAIL;
            }
            if (session->config.wait_ms != NULL) {
                session->config.wait_ms(20U);
            }
        }
    }
    if (written != NULL) {
        *written = len;
    }
    return ESP_OK;
}

void solar_os_sshd_session_stop(solar_os_sshd_session_t *session)
{
    if (session == NULL) {
        return;
    }
    session_lock(session);
    session->stop_requested = true;
    session_unlock(session);
}

void solar_os_sshd_notify_shell_exit(solar_os_sshd_session_t *session)
{
    if (session == NULL) {
        return;
    }
    session_lock(session);
    session->shell_exited = true;
    session_unlock(session);
}

/* ---- host key persistence ---- */

esp_err_t solar_os_sshd_host_key_ensure(solar_os_sshd_session_t *session)
{
    if (psa_crypto_init() != PSA_SUCCESS) {
        return ESP_FAIL;
    }
    uint8_t scalar[SSHD_P256_SCALAR_LEN];
    uint8_t pub[SSHD_P256_POINT_LEN];
    size_t scalar_len = 0;
    bool have_key = false;

    if (session->config.store.read != NULL &&
        session->config.host_key_name != NULL &&
        session->config.store.read(session->config.store.user,
                                   session->config.host_key_name,
                                   scalar, sizeof(scalar),
                                   &scalar_len) == 0 &&
        scalar_len == sizeof(scalar) &&
        sshd_crypto_ecdsa_import_scalar(scalar,
                                        &session->host_key,
                                        pub) == SSHD_OK) {
        have_key = true;
    }

    if (!have_key) {
        if (sshd_crypto_ecdsa_generate_key(&session->host_key, pub) != SSHD_OK) {
            return ESP_FAIL;
        }
        if (sshd_crypto_ecdsa_export_scalar(session->host_key,
                                            scalar) != SSHD_OK) {
            return ESP_FAIL;
        }
        if (session->config.store.write != NULL &&
            session->config.host_key_name != NULL &&
            session->config.store.write(session->config.store.user,
                                        session->config.host_key_name,
                                        scalar, sizeof(scalar)) != 0) {
            sshd_crypto_key_destroy(session->host_key);
            session->host_key = PSA_KEY_ID_NULL;
            return ESP_FAIL;
        }
    }

    if (sshd_keys_p256_blob(pub,
                            session->host_key_blob,
                            sizeof(session->host_key_blob),
                            &session->host_key_blob_len) != SSHD_OK) {
        return ESP_ERR_INVALID_SIZE;
    }
    return ESP_OK;
}

/* ---- lifecycle ---- */

esp_err_t solar_os_sshd_session_create(const solar_os_sshd_config_t *config,
                                       solar_os_sshd_session_t **session_out)
{
    if (config == NULL || session_out == NULL ||
        config->io.recv == NULL || config->io.send == NULL ||
        (config->auth_mode == SOLAR_OS_SSHD_AUTH_PASSWORD ?
             config->password == NULL :
             (config->hooks.password_verify == NULL &&
              config->authorized_keys_name == NULL))) {
        return ESP_ERR_INVALID_ARG;
    }

    if (config->alloc == NULL || config->free_fn == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    solar_os_sshd_session_t *session = config->alloc(sizeof(*session));
    if (session == NULL) {
        return ESP_ERR_NO_MEM;
    }
    memset(session, 0, sizeof(*session));
    session->config = *config;
    if (config->password != NULL) {
        strlcpy(session->password_copy, config->password,
                sizeof(session->password_copy));
        session->config.password = session->password_copy;
    }
    if (config->host_key_name != NULL) {
        strlcpy(session->host_key_name_copy, config->host_key_name,
                sizeof(session->host_key_name_copy));
        session->config.host_key_name = session->host_key_name_copy;
    }
    if (config->authorized_keys_name != NULL) {
        strlcpy(session->authorized_keys_name_copy,
                config->authorized_keys_name,
                sizeof(session->authorized_keys_name_copy));
        session->config.authorized_keys_name =
            session->authorized_keys_name_copy;
    }
    session->ephemeral_key = PSA_KEY_ID_NULL;
    session->host_key = PSA_KEY_ID_NULL;
    session->cols = config->geometry.cols ? config->geometry.cols :
                                            (uint16_t)SSHD_COLS_DEFAULT;
    session->rows = config->geometry.rows ? config->geometry.rows :
                                            (uint16_t)SSHD_ROWS_DEFAULT;

    session->in_buf = session_alloc(session, SSHD_PACKET_MAX);
    session->out_buf = session_alloc(session, SSHD_OUT_PACKET_MAX + 64U);
    session->to_shell = session_alloc(session, SSHD_TO_SHELL_RING_LEN);
    session->to_net = session_alloc(session, SSHD_TO_NET_RING_LEN);
    if (session->in_buf == NULL || session->out_buf == NULL ||
        session->to_shell == NULL || session->to_net == NULL) {
        solar_os_sshd_session_destroy(session);
        return ESP_ERR_NO_MEM;
    }
    *session_out = session;
    return ESP_OK;
}

static void pump_to_net(solar_os_sshd_session_t *session)
{
    if (session->rekey_active) {
        return;
    }
    sshd_channel_pump_window(session);
    uint8_t chunk[512];
    for (;;) {
        if (session->rekey_active) {
            return;
        }
        session_lock(session);
        const size_t taken = ring_pop(session->to_net,
                                      SSHD_TO_NET_RING_LEN,
                                      &session->to_net_head,
                                      &session->to_net_count,
                                      chunk, sizeof(chunk));
        session_unlock(session);
        if (taken == 0) {
            return;
        }
        if (sshd_channel_send_data(session, chunk, taken) != SSHD_OK) {
            return;
        }
    }
}

esp_err_t solar_os_sshd_session_run(solar_os_sshd_session_t *session)
{
    if (session == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (psa_crypto_init() != PSA_SUCCESS) {
        return ESP_FAIL;
    }

    int rc = exchange_versions(session);
    if (rc == SSHD_OK) {
        rc = sshd_kex_start(session);
    }
    if (rc != SSHD_OK) {
        session_lock(session);
        session->disconnected = true;
        session_unlock(session);
        return session->stop_requested ? ESP_ERR_INVALID_STATE : ESP_FAIL;
    }

    /* The client must finish authentication within the window. */
    uint32_t unauth_elapsed = 0;
    for (;;) {
        session_lock(session);
        const bool stop = session->stop_requested;
        const bool closed = session->channel_closed || session->disconnected;
        session_unlock(session);
        if (stop || closed) {
            break;
        }

        rc = sshd_packet_read(session, SSHD_LOOP_TIMEOUT_MS);
        if (rc == SSHD_OK) {
            const uint8_t msg = session->in_buf[0];
            rc = dispatch(session, msg,
                          session->in_buf + 1U,
                          session->in_len - 1U);
            if (rc != SSHD_OK) {
                (void)sshd_send_disconnect(
                    session, SSHD_DISCONNECT_PROTOCOL_ERROR,
                    "protocol error");
                break;
            }
        } else if (rc == SSHD_ERR_AGAIN) {
            if (session->config.wait_ms != NULL) {
                session->config.wait_ms(SSHD_LOOP_TIMEOUT_MS);
            }
        } else {
            break; /* closed or transport failure */
        }

        if (!session->authenticated) {
            unauth_elapsed += SSHD_LOOP_TIMEOUT_MS;
            if (unauth_elapsed > SSHD_AUTH_TIMEOUT_MS) {
                (void)sshd_send_disconnect(
                    session, SSHD_DISCONNECT_AUTH_CANCELLED_BY_USER,
                    "authentication timeout");
                break;
            }
        }

        pump_to_net(session);
        if (session->shell_exited && !session->exit_sent) {
            sshd_channel_shell_exited(session);
        }
        if (session->channel_closed) {
            break;
        }
    }

    /* Drain the peer's final messages (CHANNEL_CLOSE, EOF) so the close is
     * a graceful FIN; closing with unread data would send a TCP reset and
     * discard the queued exit status on the client side. */
    for (;;) {
        const int drc = io_read_exact(session, session->in_buf,
                                      SSHD_PACKET_MAX, 100U);
        if (drc != SSHD_OK) {
            break;
        }
    }

    session_lock(session);
    const bool authenticated = session->authenticated;
    const bool stopped = session->stop_requested;
    if (!stopped && !session->disconnected) {
        (void)sshd_send_disconnect(session, SSHD_DISCONNECT_PROTOCOL_ERROR,
                                   "session ended");
    }
    session->disconnected = true;
    session_unlock(session);

    if (stopped) {
        return ESP_ERR_INVALID_STATE;
    }
    return authenticated ? ESP_OK : ESP_FAIL;
}

void solar_os_sshd_session_destroy(solar_os_sshd_session_t *session)
{
    if (session == NULL) {
        return;
    }
    sshd_gcm_free(&session->rx_gcm);
    sshd_gcm_free(&session->tx_gcm);
    sshd_crypto_key_destroy(session->ephemeral_key);
    sshd_crypto_key_destroy(session->host_key);
    if (session->in_buf != NULL) {
        memset(session->in_buf, 0, SSHD_PACKET_MAX);
        session_free_ptr(session, session->in_buf);
    }
    if (session->out_buf != NULL) {
        session_free_ptr(session, session->out_buf);
    }
    if (session->to_shell != NULL) {
        session_free_ptr(session, session->to_shell);
    }
    if (session->to_net != NULL) {
        session_free_ptr(session, session->to_net);
    }
    memset(session->password_copy, 0, sizeof(session->password_copy));
    session_free_ptr(session, session);
}
