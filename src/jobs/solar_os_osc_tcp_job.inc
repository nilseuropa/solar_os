/* A listener and all connected peers share the OSC worker. Each connection
 * retains at most one incoming frame and one unsent frame. */
#define OSC_TCP_FRAME_TIMEOUT_MS 2000U
#define OSC_TCP_CONNECT_TIMEOUT_MS 5000U
#define OSC_TCP_RECONNECT_MS 500U

typedef struct {
    int fd;
    char peer[16];
    uint32_t ipv4;
    uint16_t port;
    bool connecting;
    bool managed;
    uint64_t connect_started_ms;
    uint8_t rx[SOLAR_OS_OSC_TCP_HEADER_BYTES + SOLAR_OS_OSC_PACKET_MAX];
    size_t rx_used;
    size_t rx_total;
    uint64_t rx_started_ms;
    uint8_t tx[SOLAR_OS_OSC_TCP_HEADER_BYTES + SOLAR_OS_OSC_PACKET_MAX];
    size_t tx_total;
    size_t tx_used;
    uint64_t tx_started_ms;
    uint32_t tx_binding;
    bool tx_subscription;
    bool tx_control;
} osc_tcp_connection_t;

static bool osc_remote_reply_packet(int fd, const uint8_t *packet, size_t bytes, uint64_t now_ms);
static osc_tcp_connection_t *osc_remote_tcp_connection(int fd);

struct osc_tcp_job {
    osc_tcp_connection_t clients[OSC_JOB_TCP_CLIENT_MAX];
    osc_tcp_connection_t target;
    uint64_t target_retry_ms;
};

static bool osc_tcp_would_block(void)
{
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}

static bool osc_tcp_setup_socket(int fd)
{
    const int enabled = 1;
    return fcntl(fd, F_SETFL, O_NONBLOCK) == 0 &&
           setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &enabled, sizeof(enabled)) == 0 &&
           setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &enabled, sizeof(enabled)) == 0;
}

static void osc_tcp_close(osc_tcp_connection_t *connection, uint64_t now_ms, esp_err_t error)
{
    if (connection->fd < 0) return;
    if (connection->tx_total != 0U) {
        if (connection->tx_binding != 0U) {
            solar_os_osc_binding_note_error(connection->tx_binding, now_ms, error, true);
            ++osc_job.outbound_failures;
        } else if (connection->tx_subscription) {
            ++osc_job.outbound_failures;
        } else if (!connection->tx_control) {
            ++osc_job.query_errors;
        }
    }
    if (error != ESP_OK) osc_job.last_error = error;
    osc_subscription_disconnect(connection->fd);
    close(connection->fd);
    if (osc_job.tcp && connection == &osc_job.tcp->target) {
        osc_job.tcp_target_connected = false;
        osc_job.tcp->target_retry_ms = now_ms + OSC_TCP_RECONNECT_MS;
    } else if (!connection->managed && osc_job.tcp_clients != 0U) {
        --osc_job.tcp_clients;
    }
    memset(connection, 0, sizeof(*connection));
    connection->fd = -1;
}

static esp_err_t osc_tcp_create(void)
{
    osc_job.tcp = solar_os_memory_calloc(1, sizeof(*osc_job.tcp),
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "osc.tcp");
    if (osc_job.tcp == NULL) return ESP_ERR_NO_MEM;
    for (size_t i = 0; i < OSC_JOB_TCP_CLIENT_MAX; ++i) osc_job.tcp->clients[i].fd = -1;
    osc_job.tcp->target.fd = -1;
    return ESP_OK;
}

static void osc_tcp_destroy(void)
{
    if (osc_job.tcp == NULL) return;
    const uint64_t now_ms = solar_os_time_uptime_ms();
    for (size_t i = 0; i < OSC_JOB_TCP_CLIENT_MAX; ++i)
        osc_tcp_close(&osc_job.tcp->clients[i], now_ms, ESP_ERR_INVALID_STATE);
    osc_tcp_close(&osc_job.tcp->target, now_ms, ESP_ERR_INVALID_STATE);
    solar_os_memory_free(osc_job.tcp);
    osc_job.tcp = NULL;
}

static void osc_tcp_connected(osc_tcp_connection_t *connection)
{
    connection->connecting = false;
    if (osc_job.tcp && connection == &osc_job.tcp->target) {
        osc_job.tcp_target_connected = true;
        solar_os_osc_bindings_resend_scalars();
    }
}

static void osc_tcp_connect_target(uint64_t now_ms)
{
    osc_tcp_connection_t *target = &osc_job.tcp->target;
    if (osc_job.target_host[0] == '\0' || target->fd >= 0 ||
        now_ms < osc_job.tcp->target_retry_ms) return;
    osc_job.tcp->target_retry_ms = now_ms + OSC_TCP_RECONNECT_MS;
    target->fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (target->fd < 0) {
        osc_job.last_error = ESP_FAIL;
        return;
    }
    if (!osc_tcp_setup_socket(target->fd)) {
        osc_tcp_close(target, now_ms, ESP_FAIL);
        return;
    }
    strlcpy(target->peer, osc_job.target_ip, sizeof(target->peer));
    const struct sockaddr_in address = {
        .sin_family = AF_INET,
        .sin_port = htons(osc_job.target_port),
        .sin_addr.s_addr = inet_addr(osc_job.target_ip),
    };
    target->ipv4 = address.sin_addr.s_addr;
    target->port = osc_job.target_port;
    if (connect(target->fd, (const struct sockaddr *)&address, sizeof(address)) == 0) {
        osc_tcp_connected(target);
    } else if (errno == EINPROGRESS) {
        target->connecting = true;
        target->connect_started_ms = now_ms;
    } else {
        osc_tcp_close(target, now_ms, ESP_FAIL);
    }
}

static void osc_tcp_accept(void)
{
    struct sockaddr_in address;
    socklen_t address_len = sizeof(address);
    int fd = accept(osc_job.socket_fd, (struct sockaddr *)&address, &address_len);
    if (fd < 0) {
        if (!osc_tcp_would_block()) osc_job.last_error = ESP_FAIL;
        return;
    }
    char peer[16];
    if (inet_ntop(AF_INET, &address.sin_addr, peer, sizeof(peer)) == NULL ||
        (osc_job.peer[0] && strcmp(osc_job.peer, peer) != 0)) {
        ++osc_job.inbound_filtered;
        ++osc_job.tcp_rejected;
        close(fd);
        return;
    }
    for (size_t i = 0; i < OSC_JOB_TCP_CLIENT_MAX; ++i) {
        osc_tcp_connection_t *client = &osc_job.tcp->clients[i];
        if (client->fd < 0) {
            if (!osc_tcp_setup_socket(fd)) break;
            client->fd = fd;
            client->ipv4 = address.sin_addr.s_addr;
            client->port = ntohs(address.sin_port);
            strlcpy(client->peer, peer, sizeof(client->peer));
            ++osc_job.tcp_clients;
            return;
        }
    }
    ++osc_job.tcp_rejected;
    close(fd);
}

static esp_err_t osc_tcp_queue(osc_tcp_connection_t *connection, uint32_t binding,
                                uint64_t now_ms, const uint8_t *packet, size_t bytes)
{
    if (!osc_tcp_size_valid((uint32_t)bytes) || connection->fd < 0 ||
        connection->connecting || connection->tx_total != 0U) return ESP_ERR_INVALID_STATE;
    osc_write_u32(connection->tx, (uint32_t)bytes);
    memcpy(connection->tx + SOLAR_OS_OSC_TCP_HEADER_BYTES, packet, bytes);
    connection->tx_total = bytes + SOLAR_OS_OSC_TCP_HEADER_BYTES;
    connection->tx_used = 0;
    connection->tx_started_ms = now_ms;
    connection->tx_binding = binding;
    connection->tx_subscription = false;
    connection->tx_control = false;
    return ESP_OK;
}

static void osc_tcp_flush(osc_tcp_connection_t *connection, uint64_t now_ms)
{
    if (connection->tx_total == 0U) return;
    const ssize_t sent = send(connection->fd, connection->tx + connection->tx_used,
        connection->tx_total - connection->tx_used,
#ifdef MSG_NOSIGNAL
        MSG_NOSIGNAL
#else
        0
#endif
    );
    if (sent < 0 && osc_tcp_would_block()) return;
    if (sent <= 0) {
        osc_tcp_close(connection, now_ms, ESP_FAIL);
        return;
    }
    connection->tx_used += (size_t)sent;
    if (connection->tx_used == connection->tx_total) {
        if (connection->tx_binding != 0U) {
            solar_os_osc_binding_note_sent(connection->tx_binding, now_ms);
            ++osc_job.outbound_messages;
        } else if (connection->tx_subscription) {
            ++osc_job.outbound_messages;
        } else if (!connection->tx_control) {
            ++osc_job.query_replies;
        }
        connection->tx_total = 0;
    }
}

static bool osc_tcp_target_pending(void)
{
    return osc_job.tcp != NULL && osc_job.tcp->target.tx_total != 0U;
}

static esp_err_t osc_tcp_send_binding(uint32_t id, uint64_t now_ms, const uint8_t *packet, size_t bytes)
{
    if (osc_job.tcp == NULL) return ESP_ERR_INVALID_STATE;
    osc_tcp_connection_t *target = &osc_job.tcp->target;
    const esp_err_t err = osc_tcp_queue(target, id, now_ms, packet, bytes);
    if (err == ESP_OK) osc_tcp_flush(target, now_ms);
    return err;
}

static osc_tcp_connection_t *osc_tcp_subscription_connection(int fd)
{
    if (osc_job.tcp) {
        if (osc_job.tcp->target.fd == fd) return &osc_job.tcp->target;
        for (size_t i = 0; i < OSC_JOB_TCP_CLIENT_MAX; ++i)
            if (osc_job.tcp->clients[i].fd == fd) return &osc_job.tcp->clients[i];
    }
    return osc_remote_tcp_connection(fd);
}

static bool osc_tcp_subscription_ready(int fd)
{
    const osc_tcp_connection_t *connection = osc_tcp_subscription_connection(fd);
    return connection && !connection->connecting && !connection->tx_total;
}

static esp_err_t osc_tcp_send_subscription(int fd, uint64_t now_ms,
                                            const uint8_t *packet, size_t bytes)
{
    osc_tcp_connection_t *connection = osc_tcp_subscription_connection(fd);
    if (!connection) return ESP_ERR_NOT_FOUND;
    esp_err_t err = osc_tcp_queue(connection, 0, now_ms, packet, bytes);
    if (err == ESP_OK) {
        connection->tx_subscription = true;
        osc_tcp_flush(connection, now_ms);
    }
    return err;
}

static void osc_tcp_read(osc_tcp_connection_t *connection, uint64_t now_ms,
                          uint64_t *window_second, uint32_t *window_packets)
{
    /* Read only to the current frame boundary; excess bytes stay in the
     * socket for the following worker iteration. */
    while (true) {
        const size_t wanted = connection->rx_total ? connection->rx_total : SOLAR_OS_OSC_TCP_HEADER_BYTES;
        const ssize_t received = recv(connection->fd, connection->rx + connection->rx_used,
            wanted - connection->rx_used, 0);
        if (received < 0 && osc_tcp_would_block()) return;
        if (received <= 0) {
            if (connection->rx_used) ++osc_job.inbound_malformed;
            osc_tcp_close(connection, now_ms,
                received == 0 && !connection->rx_used ? ESP_OK : ESP_ERR_INVALID_RESPONSE);
            return;
        }
        if (!connection->rx_used) connection->rx_started_ms = now_ms;
        connection->rx_used += (size_t)received;
        if (connection->rx_used < wanted) continue;
        if (!connection->rx_total) {
            const uint32_t size = osc_read_u32(connection->rx);
            if (!osc_tcp_size_valid(size)) {
                ++osc_job.inbound_malformed;
                osc_tcp_close(connection, now_ms, ESP_ERR_INVALID_SIZE);
                return;
            }
            connection->rx_total = SOLAR_OS_OSC_TCP_HEADER_BYTES + size;
            continue;
        }

        uint8_t *payload = connection->rx + SOLAR_OS_OSC_TCP_HEADER_BYTES;
        const size_t bytes = connection->rx_total - SOLAR_OS_OSC_TCP_HEADER_BYTES;
        connection->rx_used = connection->rx_total = 0;
        if (connection->managed && osc_remote_reply_packet(connection->fd, payload, bytes, now_ms))
            return;
        const osc_subscription_peer_t peer = {
            .fd = connection->fd, .ipv4 = connection->ipv4, .port = connection->port,
        };
        const size_t reply = osc_receive_packet(payload, bytes, false, connection->peer,
            &peer, now_ms, window_second, window_packets);
        if (reply != 0U) {
            if (osc_tcp_queue(connection, 0, now_ms, payload, reply) == ESP_OK)
                osc_tcp_flush(connection, now_ms);
            else {
                ++osc_job.query_errors;
                osc_tcp_close(connection, now_ms, ESP_ERR_INVALID_STATE);
            }
        }
        return;
    }
}

static void osc_tcp_watch(osc_tcp_connection_t *connection, uint64_t now_ms,
                           fd_set *reads, fd_set *writes, int *max_fd)
{
    if (connection->fd < 0) return;
    if ((connection->connecting && now_ms - connection->connect_started_ms >= OSC_TCP_CONNECT_TIMEOUT_MS) ||
        (connection->rx_used && now_ms - connection->rx_started_ms >= OSC_TCP_FRAME_TIMEOUT_MS) ||
        (connection->tx_total && now_ms - connection->tx_started_ms >= OSC_TCP_FRAME_TIMEOUT_MS)) {
        if (connection->rx_used) ++osc_job.inbound_malformed;
        osc_tcp_close(connection, now_ms, ESP_ERR_TIMEOUT);
        return;
    }
    if (connection->connecting || connection->tx_total) FD_SET(connection->fd, writes);
    else FD_SET(connection->fd, reads);
    if (connection->fd > *max_fd) *max_fd = connection->fd;
}

static void osc_tcp_ready(osc_tcp_connection_t *connection, uint64_t now_ms,
                           const fd_set *reads, const fd_set *writes,
                           uint64_t *window_second, uint32_t *window_packets)
{
    if (connection->fd < 0) return;
    if (FD_ISSET(connection->fd, writes)) {
        if (connection->connecting) {
            int error = 0;
            socklen_t length = sizeof(error);
            if (getsockopt(connection->fd, SOL_SOCKET, SO_ERROR, &error, &length) != 0 || error != 0)
                osc_tcp_close(connection, now_ms, ESP_FAIL);
            else osc_tcp_connected(connection);
        } else {
            osc_tcp_flush(connection, now_ms);
        }
    }
    if (connection->fd >= 0 && FD_ISSET(connection->fd, reads))
        osc_tcp_read(connection, now_ms, window_second, window_packets);
}

static void osc_tcp_step(uint64_t *window_second, uint32_t *window_packets)
{
    uint64_t now_ms = solar_os_time_uptime_ms();
    osc_tcp_connect_target(now_ms);
    fd_set reads, writes;
    FD_ZERO(&reads);
    FD_ZERO(&writes);
    FD_SET(osc_job.socket_fd, &reads);
    int max_fd = osc_job.socket_fd;
    for (size_t i = 0; i < OSC_JOB_TCP_CLIENT_MAX; ++i)
        osc_tcp_watch(&osc_job.tcp->clients[i], now_ms, &reads, &writes, &max_fd);
    osc_tcp_watch(&osc_job.tcp->target, now_ms, &reads, &writes, &max_fd);

    struct timeval timeout = {.tv_usec = OSC_JOB_POLL_MS * 1000U};
    const int ready = select(max_fd + 1, &reads, &writes, NULL, &timeout);
    if (ready <= 0) {
        if (ready < 0 && errno != EINTR) {
            osc_job.last_error = ESP_FAIL;
            const TickType_t ticks = pdMS_TO_TICKS(OSC_JOB_POLL_MS);
            vTaskDelay(ticks ? ticks : 1);
        }
        return;
    }
    now_ms = solar_os_time_uptime_ms();
    for (size_t i = 0; i < OSC_JOB_TCP_CLIENT_MAX; ++i)
        osc_tcp_ready(&osc_job.tcp->clients[i], now_ms, &reads, &writes, window_second, window_packets);
    osc_tcp_ready(&osc_job.tcp->target, now_ms, &reads, &writes, window_second, window_packets);
    if (FD_ISSET(osc_job.socket_fd, &reads)) osc_tcp_accept();
}
