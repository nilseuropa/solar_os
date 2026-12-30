/* Session-channel handling: pty-req, shell, exec, window-change, data
 * transfer with SSH flow control in both directions. */

#include "solar_os_sshd_internal.h"

#include <string.h>

#define SSHD_CHANNEL_LOCAL 0U
#define SSHD_REQ_SHELL "shell"
#define SSHD_REQ_EXEC "exec"
#define SSHD_REQ_PTY "pty-req"
#define SSHD_REQ_ENV "env"
#define SSHD_REQ_WINDOW_CHANGE "window-change"
#define SSHD_REQ_SIGNAL "signal"

/* Session lock helpers (no-ops when the owner is single-threaded). */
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

static int send_channel_data_raw(solar_os_sshd_session_t *session,
                                 const uint8_t *data, size_t len)
{
    uint8_t payload[SSHD_OUT_PACKET_MAX];
    sshd_buf_t buf;
    sshd_buf_init(&buf, payload, sizeof(payload));
    sshd_put_u32(&buf, SSHD_CHANNEL_LOCAL);
    /* The payload is an SSH string: length prefix then bytes. */
    sshd_put_string(&buf, data, len);
    if (buf.len > buf.cap) {
        return SSHD_ERR_MEMORY;
    }
    return sshd_packet_send(session, SSHD_MSG_CHANNEL_DATA, payload, buf.len);
}

int sshd_channel_send_data(solar_os_sshd_session_t *session,
                           const uint8_t *data, size_t len)
{
    size_t offset = 0;
    while (offset < len) {
        if (session->stop_requested || session->channel_closed) {
            return SSHD_ERR_CLOSED;
        }
        if (session->rekey_active) {
            /* Only transport messages may cross the wire during a rekey. */
            if (session->config.wait_ms != NULL) {
                session->config.wait_ms(20U);
            }
            continue;
        }
        size_t chunk = len - offset;
        const size_t max_chunk = session->client_max_packet > 0 ?
                                     session->client_max_packet : 16384U;
        if (chunk > max_chunk) {
            chunk = max_chunk;
        }
        if (chunk > SSHD_OUT_PACKET_MAX) {
            chunk = SSHD_OUT_PACKET_MAX;
        }

        session_lock(session);
        if (session->client_window == 0U) {
            session_unlock(session);
            if (session->config.wait_ms != NULL) {
                session->config.wait_ms(20U);
            }
            continue;
        }
        if ((uint64_t)chunk > session->client_window) {
            chunk = (size_t)session->client_window;
        }
        session->client_window -= chunk;
        const int rc = send_channel_data_raw(session, data + offset, chunk);
        session_unlock(session);
        if (rc != SSHD_OK) {
            return rc;
        }
        offset += chunk;
    }
    return SSHD_OK;
}

void sshd_channel_client_consumed(solar_os_sshd_session_t *session,
                                  size_t bytes)
{
    session_lock(session);
    session->client_consumed += bytes;
    session_unlock(session);
}

void sshd_channel_pump_window(solar_os_sshd_session_t *session)
{
    session_lock(session);
    if (session->rekey_active ||
        session->client_consumed < SSHD_CHANNEL_WINDOW_LOW ||
        session->channel_closed) {
        session_unlock(session);
        return;
    }
    uint8_t payload[8];
    sshd_buf_t buf;
    sshd_buf_init(&buf, payload, sizeof(payload));
    sshd_put_u32(&buf, session->peer_channel);
    sshd_put_u32(&buf, (uint32_t)session->client_consumed);
    session->client_consumed = 0;
    session_unlock(session);
    (void)sshd_packet_send(session, SSHD_MSG_CHANNEL_WINDOW_ADJUST,
                           payload, buf.len);
}

static void ring_push(solar_os_sshd_session_t *session,
                      uint8_t *ring, size_t ring_len,
                      size_t *head, size_t *count,
                      const uint8_t *data, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        if (*count >= ring_len) {
            break; /* Window accounting makes this unreachable in practice. */
        }
        ring[(*head + *count) % ring_len] = data[i];
        (*count)++;
    }
}

static int handle_channel_open(solar_os_sshd_session_t *session,
                               const uint8_t *payload, size_t payload_len)
{
    sshd_reader_t r = {.data = payload, .len = payload_len, .pos = 0};
    const uint8_t *type = NULL;
    size_t type_len = 0;
    uint32_t sender = 0;
    uint32_t initial_window = 0;
    uint32_t max_packet = 0;
    if (sshd_reader_string(&r, &type, &type_len) != SSHD_OK ||
        sshd_reader_u32(&r, &sender) != SSHD_OK ||
        sshd_reader_u32(&r, &initial_window) != SSHD_OK ||
        sshd_reader_u32(&r, &max_packet) != SSHD_OK) {
        return SSHD_ERR_PROTOCOL;
    }

    if (!sshd_string_eq(type, type_len, "session") || session->channel_open) {
        uint8_t payload_out[32];
        sshd_buf_t buf;
        sshd_buf_init(&buf, payload_out, sizeof(payload_out));
        sshd_put_u32(&buf, sender);
        sshd_put_u32(&buf, 3U); /* SSH_OPEN_UNKNOWN_CHANNEL_TYPE */
        sshd_put_cstring(&buf, "unsupported");
        sshd_put_cstring(&buf, "");
        return sshd_packet_send(session, SSHD_MSG_CHANNEL_OPEN_FAILURE,
                                payload_out, buf.len);
    }

    session->channel_open = true;
    session->channel_closed = false;
    session->peer_channel = sender;
    session->client_window = initial_window;
    session->client_max_packet = max_packet > 0 && max_packet <= SSHD_PACKET_MAX ?
                                     max_packet : 16384U;
    session->client_consumed = 0;
    session->client_eof = false;
    session->eof_sent = false;
    session->exec_mode = false;
    session->exit_sent = false;
    session->exec_command[0] = '\0';

    uint8_t payload_out[24];
    sshd_buf_t buf;
    sshd_buf_init(&buf, payload_out, sizeof(payload_out));
    sshd_put_u32(&buf, sender);
    sshd_put_u32(&buf, SSHD_CHANNEL_LOCAL);
    sshd_put_u32(&buf, SSHD_CHANNEL_WINDOW);
    sshd_put_u32(&buf, SSHD_OUT_PACKET_MAX);
    return sshd_packet_send(session, SSHD_MSG_CHANNEL_OPEN_CONFIRMATION,
                            payload_out, buf.len);
}

static int reply_channel_request(solar_os_sshd_session_t *session,
                                 bool want_reply, bool success)
{
    if (!want_reply) {
        return SSHD_OK;
    }
    const uint8_t msg = success ? SSHD_MSG_CHANNEL_SUCCESS :
                                  SSHD_MSG_CHANNEL_FAILURE;
    uint8_t payload_out[4];
    sshd_buf_t buf;
    sshd_buf_init(&buf, payload_out, sizeof(payload_out));
    sshd_put_u32(&buf, session->peer_channel);
    return sshd_packet_send(session, msg, payload_out, buf.len);
}

static int handle_request_pty(solar_os_sshd_session_t *session,
                              sshd_reader_t *r, bool want_reply)
{
    const uint8_t *term = NULL;
    size_t term_len = 0;
    uint32_t cols = 0;
    uint32_t rows = 0;
    uint32_t width_px = 0;
    uint32_t height_px = 0;
    const uint8_t *modes = NULL;
    size_t modes_len = 0;
    if (sshd_reader_string(r, &term, &term_len) != SSHD_OK ||
        sshd_reader_u32(r, &cols) != SSHD_OK ||
        sshd_reader_u32(r, &rows) != SSHD_OK ||
        sshd_reader_u32(r, &width_px) != SSHD_OK ||
        sshd_reader_u32(r, &height_px) != SSHD_OK ||
        sshd_reader_string(r, &modes, &modes_len) != SSHD_OK) {
        return SSHD_ERR_PROTOCOL;
    }
    if (term_len > 0 && term_len < sizeof(session->term)) {
        memcpy(session->term, term, term_len);
        session->term[term_len] = '\0';
    } else {
        strlcpy(session->term, SSHD_TERM_DEFAULT, sizeof(session->term));
    }
    if (cols > 0 && cols <= SSHD_COLS_MAX) {
        session->cols = (uint16_t)cols;
    }
    if (rows > 0 && rows <= SSHD_ROWS_MAX) {
        session->rows = (uint16_t)rows;
    }
    (void)modes_len;
    return reply_channel_request(session, want_reply, true);
}

static int handle_request_shell(solar_os_sshd_session_t *session,
                                bool want_reply)
{
    const bool started = session->config.hooks.shell_start != NULL &&
                         session->config.hooks.shell_start(
                             session->config.hooks_user,
                             session->term[0] != '\0' ?
                                 session->term : SSHD_TERM_DEFAULT,
                             session->cols ? session->cols :
                                             (uint16_t)SSHD_COLS_DEFAULT,
                             session->rows ? session->rows :
                                             (uint16_t)SSHD_ROWS_DEFAULT,
                             NULL);
    return reply_channel_request(session, want_reply, started);
}

static int handle_request_exec(solar_os_sshd_session_t *session,
                               sshd_reader_t *r, bool want_reply)
{
    const uint8_t *command = NULL;
    size_t command_len = 0;
    if (sshd_reader_string(r, &command, &command_len) != SSHD_OK ||
        command_len == 0 || command_len >= sizeof(session->exec_command)) {
        return reply_channel_request(session, want_reply, false);
    }
    memcpy(session->exec_command, command, command_len);
    session->exec_command[command_len] = '\0';
    session->exec_mode = true;

    const bool started = session->config.hooks.shell_start != NULL &&
                         session->config.hooks.shell_start(
                             session->config.hooks_user,
                             session->term[0] != '\0' ?
                                 session->term : SSHD_TERM_DEFAULT,
                             session->cols ? session->cols :
                                             (uint16_t)SSHD_COLS_DEFAULT,
                             session->rows ? session->rows :
                                             (uint16_t)SSHD_ROWS_DEFAULT,
                             session->exec_command);
    if (started) {
        /* Submit the command through the same path keystrokes take. */
        session_lock(session);
        ring_push(session,
                  session->to_shell, SSHD_TO_SHELL_RING_LEN,
                  &session->to_shell_head, &session->to_shell_count,
                  (const uint8_t *)session->exec_command,
                  strlen(session->exec_command));
        const uint8_t newline = '\r';
        ring_push(session,
                  session->to_shell, SSHD_TO_SHELL_RING_LEN,
                  &session->to_shell_head, &session->to_shell_count,
                  &newline, 1U);
        session_unlock(session);
    }
    return reply_channel_request(session, want_reply, started);
}

static int handle_channel_request(solar_os_sshd_session_t *session,
                                  const uint8_t *payload, size_t payload_len)
{
    sshd_reader_t r = {.data = payload, .len = payload_len, .pos = 0};
    uint32_t recipient = 0;
    const uint8_t *name = NULL;
    size_t name_len = 0;
    uint8_t want_reply = 0;
    if (sshd_reader_u32(&r, &recipient) != SSHD_OK ||
        sshd_reader_string(&r, &name, &name_len) != SSHD_OK ||
        sshd_reader_u8(&r, &want_reply) != SSHD_OK) {
        return SSHD_ERR_PROTOCOL;
    }
    if (recipient != SSHD_CHANNEL_LOCAL || !session->channel_open ||
        session->channel_closed) {
        return reply_channel_request(session, want_reply, false);
    }

    if (sshd_string_eq(name, name_len, SSHD_REQ_PTY)) {
        return handle_request_pty(session, &r, want_reply != 0);
    }
    if (sshd_string_eq(name, name_len, SSHD_REQ_ENV)) {
        const uint8_t *skip = NULL;
        size_t skip_len = 0;
        if (sshd_reader_string(&r, &skip, &skip_len) != SSHD_OK ||
            sshd_reader_string(&r, &skip, &skip_len) != SSHD_OK) {
            return SSHD_ERR_PROTOCOL;
        }
        return reply_channel_request(session, want_reply != 0, true);
    }
    if (sshd_string_eq(name, name_len, SSHD_REQ_SHELL)) {
        return handle_request_shell(session, want_reply != 0);
    }
    if (sshd_string_eq(name, name_len, SSHD_REQ_EXEC)) {
        return handle_request_exec(session, &r, want_reply != 0);
    }
    if (sshd_string_eq(name, name_len, SSHD_REQ_WINDOW_CHANGE)) {
        uint32_t cols = 0;
        uint32_t rows = 0;
        uint32_t width_px = 0;
        uint32_t height_px = 0;
        if (sshd_reader_u32(&r, &cols) != SSHD_OK ||
            sshd_reader_u32(&r, &rows) != SSHD_OK ||
            sshd_reader_u32(&r, &width_px) != SSHD_OK ||
            sshd_reader_u32(&r, &height_px) != SSHD_OK) {
            return SSHD_ERR_PROTOCOL;
        }
        if (cols > 0 && cols <= SSHD_COLS_MAX && rows > 0 && rows <= SSHD_ROWS_MAX) {
            session->cols = (uint16_t)cols;
            session->rows = (uint16_t)rows;
            if (session->config.hooks.shell_dimensions != NULL) {
                session->config.hooks.shell_dimensions(
                    session->config.hooks_user,
                    session->cols, session->rows);
            }
        }
        return reply_channel_request(session, want_reply != 0, true);
    }
    if (sshd_string_eq(name, name_len, SSHD_REQ_SIGNAL)) {
        const uint8_t *skip = NULL;
        size_t skip_len = 0;
        if (sshd_reader_string(&r, &skip, &skip_len) != SSHD_OK) {
            return SSHD_ERR_PROTOCOL;
        }
        return reply_channel_request(session, want_reply != 0, false);
    }
    return reply_channel_request(session, want_reply != 0, false);
}

static int handle_channel_data(solar_os_sshd_session_t *session,
                               const uint8_t *payload, size_t payload_len,
                               bool extended)
{
    sshd_reader_t r = {.data = payload, .len = payload_len, .pos = 0};
    uint32_t recipient = 0;
    const uint8_t *data = NULL;
    size_t data_len = 0;
    if (sshd_reader_u32(&r, &recipient) != SSHD_OK ||
        sshd_reader_string(&r, &data, &data_len) != SSHD_OK) {
        return SSHD_ERR_PROTOCOL;
    }
    if (recipient != SSHD_CHANNEL_LOCAL || session->client_eof) {
        return SSHD_OK;
    }
    if (extended) {
        /* Client stderr has no shell target; drop it. */
        return SSHD_OK;
    }

    session_lock(session);
    ring_push(session,
              session->to_shell, SSHD_TO_SHELL_RING_LEN,
              &session->to_shell_head, &session->to_shell_count,
              data, data_len);
    session_unlock(session);
    return SSHD_OK;
}

static int handle_window_adjust(solar_os_sshd_session_t *session,
                                const uint8_t *payload, size_t payload_len)
{
    sshd_reader_t r = {.data = payload, .len = payload_len, .pos = 0};
    uint32_t recipient = 0;
    uint32_t credit = 0;
    if (sshd_reader_u32(&r, &recipient) != SSHD_OK ||
        sshd_reader_u32(&r, &credit) != SSHD_OK) {
        return SSHD_ERR_PROTOCOL;
    }
    if (recipient != SSHD_CHANNEL_LOCAL) {
        return SSHD_OK;
    }
    session_lock(session);
    session->client_window += credit;
    session_unlock(session);
    return SSHD_OK;
}

int sshd_channel_handle_packet(solar_os_sshd_session_t *session, uint8_t msg,
                               const uint8_t *payload, size_t payload_len)
{
    switch (msg) {
    case SSHD_MSG_CHANNEL_OPEN:
        return handle_channel_open(session, payload, payload_len);
    case SSHD_MSG_CHANNEL_REQUEST:
        return handle_channel_request(session, payload, payload_len);
    case SSHD_MSG_CHANNEL_DATA:
        return handle_channel_data(session, payload, payload_len, false);
    case SSHD_MSG_CHANNEL_EXTENDED_DATA:
        return handle_channel_data(session, payload, payload_len, true);
    case SSHD_MSG_CHANNEL_WINDOW_ADJUST:
        return handle_window_adjust(session, payload, payload_len);
    case SSHD_MSG_CHANNEL_EOF: {
        sshd_reader_t r = {.data = payload, .len = payload_len, .pos = 0};
        uint32_t recipient = 0;
        if (sshd_reader_u32(&r, &recipient) == SSHD_OK &&
            recipient == SSHD_CHANNEL_LOCAL) {
            session->client_eof = true;
        }
        return SSHD_OK;
    }
    case SSHD_MSG_CHANNEL_CLOSE:
        sshd_channel_close(session);
        return SSHD_OK;
    default:
        return SSHD_ERR_PROTOCOL;
    }
}

void sshd_channel_close(solar_os_sshd_session_t *session)
{
    if (!session->channel_open || session->channel_closed) {
        return;
    }
    if (!session->eof_sent) {
        uint8_t eof_payload[4];
        sshd_buf_t eof_buf;
        sshd_buf_init(&eof_buf, eof_payload, sizeof(eof_payload));
        sshd_put_u32(&eof_buf, session->peer_channel);
        (void)sshd_packet_send(session, SSHD_MSG_CHANNEL_EOF,
                               eof_payload, eof_buf.len);
    }
    uint8_t payload_out[4];
    sshd_buf_t buf;
    sshd_buf_init(&buf, payload_out, sizeof(payload_out));
    sshd_put_u32(&buf, session->peer_channel);
    (void)sshd_packet_send(session, SSHD_MSG_CHANNEL_CLOSE, payload_out, buf.len);
    session->channel_closed = true;
    if (session->config.hooks.shell_stop != NULL) {
        session->config.hooks.shell_stop(session->config.hooks_user);
    }
}

void sshd_channel_shell_exited(solar_os_sshd_session_t *session)
{
    if (!session->channel_open || session->channel_closed || session->exit_sent) {
        return;
    }
    session->exit_sent = true;
    if (session->exec_mode) {
        uint8_t payload_out[32];
        sshd_buf_t buf;
        sshd_buf_init(&buf, payload_out, sizeof(payload_out));
        sshd_put_u32(&buf, session->peer_channel);
        sshd_put_cstring(&buf, "exit-status");
        sshd_put_u8(&buf, 0); /* want_reply */
        sshd_put_u32(&buf, 0);
        (void)sshd_packet_send(session, SSHD_MSG_CHANNEL_REQUEST,
                               payload_out, buf.len);
    }
    sshd_channel_close(session);
}
