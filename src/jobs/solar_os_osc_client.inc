/* Client-side subscriptions are owned by the OSC worker. The shell can
 * register, inspect and cancel requests, but never owns their sockets.
 * Multiple subscriptions to an endpoint share a connection. */
#define OSC_REMOTE_RETRY_MS 1000U
#define OSC_REMOTE_REMOVE_ATTEMPTS 3U

typedef struct {
    bool used;
    bool tcp;
    char ip[16];
    uint16_t port;
    uint32_t generation;
    uint64_t retry_ms;
    osc_tcp_connection_t link;
} osc_remote_peer_t;

typedef struct {
    solar_os_osc_remote_info_t info;
    int peer;
    uint32_t generation;
    int32_t create_request;
    int32_t pending_request;
    uint64_t next_action_ms;
    uint64_t lease_deadline_ms;
    unsigned remove_attempts;
} osc_remote_slot_t;

static EXT_RAM_BSS_ATTR osc_remote_peer_t osc_remote_peers[SOLAR_OS_OSC_REMOTE_PEER_MAX];
static EXT_RAM_BSS_ATTR osc_remote_slot_t osc_remote_slots[SOLAR_OS_OSC_SUBSCRIPTION_MAX];
static solar_os_lifecycle_t osc_remote_guard;
static bool osc_remote_accepting;
static char osc_remote_peer_filter[16];
static uint32_t osc_remote_next_id, osc_remote_next_request;

const char *solar_os_osc_remote_kind_name(solar_os_osc_remote_kind_t kind)
{
    switch (kind) {
    case SOLAR_OS_OSC_REMOTE_BINDING: return "binding";
    case SOLAR_OS_OSC_REMOTE_STREAM: return "stream";
    case SOLAR_OS_OSC_REMOTE_PARAMETER: return "parameter";
    case SOLAR_OS_OSC_REMOTE_PARAMETER_NORMALIZED: return "parameter-normalized";
    case SOLAR_OS_OSC_REMOTE_RECORD: return "record";
    default: return "?";
    }
}

static int32_t osc_remote_request_id(void)
{
    if (++osc_remote_next_request == 0) ++osc_remote_next_request;
    return (int32_t)osc_remote_next_request;
}

static bool osc_remote_same_config(const solar_os_osc_remote_config_t *a,
                                   const solar_os_osc_remote_config_t *b)
{
    return a->tcp == b->tcp && a->port == b->port && a->kind == b->kind &&
        !strcmp(a->ip, b->ip) && !strcmp(a->source, b->source) &&
        !strcmp(a->address, b->address) && a->interval_ms == b->interval_ms &&
        a->delta == b->delta && a->send_always == b->send_always && a->edge == b->edge && a->layout==b->layout;
}

esp_err_t solar_os_osc_job_subscribe(const solar_os_osc_remote_config_t *config, uint32_t *id)
{
    struct in_addr address;
    if (!config || !id || !config->port ||
        strnlen(config->ip, sizeof(config->ip)) == sizeof(config->ip) ||
        inet_pton(AF_INET, config->ip, &address) != 1 ||
        (unsigned)config->kind > SOLAR_OS_OSC_REMOTE_RECORD ||
        !config->source[0] || strnlen(config->source, sizeof(config->source)) == sizeof(config->source) ||
        strnlen(config->address, sizeof(config->address)) == sizeof(config->address) ||
        (config->kind != SOLAR_OS_OSC_REMOTE_BINDING &&
         (!solar_os_osc_address_valid(config->address) || solar_os_osc_management_address(config->address))) ||
        config->interval_ms < 10 || config->interval_ms > 10000 ||
        !isfinite(config->delta) || config->delta < 0 ||
        config->edge < -1 || config->edge > (int32_t)SOLAR_OS_OSC_EDGE_BOTH ||
        (config->layout & ~SOLAR_OS_OSC_RECORD_OPTIONS))
        return ESP_ERR_INVALID_ARG;
    if (!solar_os_lifecycle_enter(&osc_remote_guard)) return ESP_ERR_NO_MEM;
    esp_err_t err = ESP_ERR_INVALID_STATE;
    if (osc_remote_accepting &&
        (!osc_remote_peer_filter[0] || !strcmp(config->ip, osc_remote_peer_filter))) {
        osc_remote_slot_t *empty = NULL;
        for (size_t i = 0; i < SOLAR_OS_OSC_SUBSCRIPTION_MAX; ++i) {
            osc_remote_slot_t *slot = &osc_remote_slots[i];
            if (!slot->info.id) { if (!empty) empty = slot; continue; }
            if (!slot->info.removing && osc_remote_same_config(&slot->info.config, config)) {
                *id = slot->info.id;
                solar_os_lifecycle_leave(&osc_remote_guard);
                return ESP_OK;
            }
        }
        err = ESP_ERR_NO_MEM;
        if (empty) {
            memset(empty, 0, sizeof(*empty));
            if (++osc_remote_next_id == 0) ++osc_remote_next_id;
            empty->info.id = osc_remote_next_id;
            empty->info.config = *config;
            empty->peer = -1;
            empty->create_request = osc_remote_request_id();
            *id = empty->info.id;
            err = ESP_OK;
        }
    }
    solar_os_lifecycle_leave(&osc_remote_guard);
    return err;
}

esp_err_t solar_os_osc_job_unsubscribe(uint32_t id)
{
    if (!id) return ESP_ERR_INVALID_ARG;
    if (!solar_os_lifecycle_enter(&osc_remote_guard)) return ESP_ERR_NO_MEM;
    esp_err_t err = ESP_ERR_NOT_FOUND;
    for (size_t i = 0; i < SOLAR_OS_OSC_SUBSCRIPTION_MAX; ++i) {
        osc_remote_slot_t *slot = &osc_remote_slots[i];
        if (slot->info.id != id) continue;
        if (!slot->info.removing) {
            slot->info.removing = true;
            slot->info.active = false;
            slot->pending_request = 0;
            slot->next_action_ms = 0;
        }
        err = ESP_OK;
        break;
    }
    solar_os_lifecycle_leave(&osc_remote_guard);
    return err;
}

bool solar_os_osc_job_subscription_get(uint32_t id, solar_os_osc_remote_info_t *info)
{
    if (!id || !info || !solar_os_lifecycle_enter(&osc_remote_guard)) return false;
    bool found = false;
    for (size_t i = 0; i < SOLAR_OS_OSC_SUBSCRIPTION_MAX; ++i) {
        if (osc_remote_slots[i].info.id == id) {
            *info = osc_remote_slots[i].info;
            found = true;
            break;
        }
    }
    solar_os_lifecycle_leave(&osc_remote_guard);
    return found;
}

bool solar_os_osc_job_subscription_at(size_t index, solar_os_osc_remote_info_t *info)
{
    if (!info || !solar_os_lifecycle_enter(&osc_remote_guard)) return false;
    bool found = false;
    for (size_t i = 0; i < SOLAR_OS_OSC_SUBSCRIPTION_MAX; ++i) {
        if (osc_remote_slots[i].info.id && index-- == 0) {
            *info = osc_remote_slots[i].info;
            found = true;
            break;
        }
    }
    solar_os_lifecycle_leave(&osc_remote_guard);
    return found;
}

static size_t osc_remote_count(void)
{
    if (!solar_os_lifecycle_enter(&osc_remote_guard)) return 0;
    size_t count = 0;
    for (size_t i = 0; i < SOLAR_OS_OSC_SUBSCRIPTION_MAX; ++i)
        if (osc_remote_slots[i].info.id) ++count;
    solar_os_lifecycle_leave(&osc_remote_guard);
    return count;
}

static void osc_remote_start(const char *filter)
{
    if (!solar_os_lifecycle_enter(&osc_remote_guard)) return;
    strlcpy(osc_remote_peer_filter, filter, sizeof(osc_remote_peer_filter));
    osc_remote_accepting = true;
    solar_os_lifecycle_leave(&osc_remote_guard);
}

static void osc_remote_stop_accepting(void)
{
    if (!solar_os_lifecycle_enter(&osc_remote_guard)) return;
    osc_remote_accepting = false;
    solar_os_lifecycle_leave(&osc_remote_guard);
}

/* Only the worker accesses peers and sockets. Slot state is protected
 * separately so reads and writes by the shell cannot race renewal. */
static int osc_remote_find_peer(const solar_os_osc_remote_config_t *config)
{
    int empty = -1;
    for (size_t i = 0; i < SOLAR_OS_OSC_REMOTE_PEER_MAX; ++i) {
        osc_remote_peer_t *peer = &osc_remote_peers[i];
        if (!peer->used) { if (empty < 0) empty = (int)i; continue; }
        if (peer->tcp == config->tcp && peer->port == config->port &&
            !strcmp(peer->ip, config->ip)) return (int)i;
    }
    if (empty >= 0) {
        osc_remote_peer_t *peer = &osc_remote_peers[empty];
        memset(peer, 0, sizeof(*peer));
        peer->used = true;
        peer->tcp = config->tcp;
        peer->port = config->port;
        peer->link.fd = -1;
        strcpy(peer->ip, config->ip);
    }
    return empty;
}

static osc_tcp_connection_t *osc_remote_tcp_connection(int fd)
{
    for (size_t i = 0; i < SOLAR_OS_OSC_REMOTE_PEER_MAX; ++i) {
        osc_remote_peer_t *peer = &osc_remote_peers[i];
        if (peer->used && peer->tcp && peer->link.fd == fd) return &peer->link;
    }
    return NULL;
}

static void osc_remote_close(osc_remote_peer_t *peer, uint64_t now_ms, esp_err_t error)
{
    if (peer->link.fd >= 0) {
        if (peer->tcp) osc_tcp_close(&peer->link, now_ms, error);
        else {
            close(peer->link.fd);
            peer->link.fd = -1;
        }
    }
    peer->retry_ms = now_ms + OSC_REMOTE_RETRY_MS;
}

static void osc_remote_connect(osc_remote_peer_t *peer, uint64_t now_ms)
{
    if (peer->link.fd >= 0 || now_ms < peer->retry_ms) return;
    osc_tcp_connection_t *link = &peer->link;
    memset(link, 0, sizeof(*link));
    link->fd = socket(AF_INET, peer->tcp ? SOCK_STREAM : SOCK_DGRAM,
                      peer->tcp ? IPPROTO_TCP : IPPROTO_UDP);
    link->managed = true;
    link->ipv4 = inet_addr(peer->ip);
    link->port = peer->port;
    strcpy(link->peer, peer->ip);
    if (link->fd < 0 || (peer->tcp ? !osc_tcp_setup_socket(link->fd) :
        fcntl(link->fd, F_SETFL, O_NONBLOCK) != 0)) {
        osc_remote_close(peer, now_ms, ESP_FAIL);
        return;
    }
    const struct sockaddr_in address = {.sin_family = AF_INET,
        .sin_port = htons(link->port), .sin_addr.s_addr = link->ipv4};
    if (connect(link->fd, (const struct sockaddr *)&address, sizeof(address)) != 0) {
        if (peer->tcp && errno == EINPROGRESS) {
            link->connecting = true;
            link->connect_started_ms = now_ms;
        } else {
            osc_remote_close(peer, now_ms, ESP_FAIL);
            return;
        }
    }
    ++peer->generation;
}

#define OSC_CLIENT_INT(v) { .type = 'i', .integer = (int32_t)(v) }
#define OSC_CLIENT_STRING(v) { .type = 's', .string = (v) }
#define OSC_CLIENT_FLOAT(v) { .type = 'f', .real = (v) }

static esp_err_t osc_remote_send_request(osc_remote_peer_t *peer, const osc_remote_slot_t *slot,
                                        uint64_t now_ms)
{
    const solar_os_osc_remote_info_t *info = &slot->info;
    const solar_os_osc_remote_config_t *c = &info->config;
    uint8_t packet[SOLAR_OS_OSC_PACKET_MAX];
    size_t bytes;
    esp_err_t err;
    if (info->removing || info->remote_id) {
        const solar_os_osc_query_arg_t args[] = {
            OSC_CLIENT_INT(slot->pending_request), OSC_CLIENT_INT(info->remote_id),
            OSC_CLIENT_INT(SOLAR_OS_OSC_LEASE_MS),
        };
        err = solar_os_osc_message_encode(info->removing ? SOLAR_OS_OSC_UNSUBSCRIBE : SOLAR_OS_OSC_RENEW,
            args, info->removing ? 2 : 3, packet, sizeof(packet), &bytes);
    } else {
        const solar_os_osc_query_arg_t args[] = {
            OSC_CLIENT_INT(slot->pending_request), OSC_CLIENT_STRING(solar_os_osc_remote_kind_name(c->kind)),
            OSC_CLIENT_STRING(c->source), OSC_CLIENT_STRING(c->address), OSC_CLIENT_INT(c->interval_ms),
            OSC_CLIENT_FLOAT(c->delta), OSC_CLIENT_INT(c->send_always), OSC_CLIENT_INT(c->edge),
            OSC_CLIENT_INT(SOLAR_OS_OSC_LEASE_MS),
            OSC_CLIENT_INT(c->layout),
        };
        err = solar_os_osc_message_encode(SOLAR_OS_OSC_SUBSCRIBE, args, c->kind==SOLAR_OS_OSC_REMOTE_RECORD?10:9, packet, sizeof(packet), &bytes);
    }
    if (err != ESP_OK) return err;
    if (peer->tcp) {
        err = osc_tcp_queue(&peer->link, 0, now_ms, packet, bytes);
        if (err == ESP_OK) {
            peer->link.tx_control = true;
            osc_tcp_flush(&peer->link, now_ms);
            if (peer->link.fd < 0) err = ESP_FAIL;
        }
        return err;
    }
    if (send(peer->link.fd, packet, bytes, 0) == (ssize_t)bytes) return ESP_OK;
    if (!osc_tcp_would_block()) osc_remote_close(peer, now_ms, ESP_FAIL);
    return ESP_FAIL;
}

#undef OSC_CLIENT_INT
#undef OSC_CLIENT_STRING
#undef OSC_CLIENT_FLOAT

static void osc_remote_schedule(osc_remote_slot_t *slot, uint64_t now_ms)
{
    solar_os_osc_remote_info_t *info = &slot->info;
    if (!info->id) return;
    if (slot->peer < 0) {
        if (info->removing) { info->id = 0; return; }
        slot->peer = osc_remote_find_peer(&info->config);
        if (slot->peer < 0) { info->last_error = ESP_ERR_NO_MEM; return; }
    }
    osc_remote_peer_t *peer = &osc_remote_peers[slot->peer];
    if (!info->removing) osc_remote_connect(peer, now_ms);
    const bool lost = peer->link.fd < 0 || slot->generation != peer->generation;
    if (lost) {
        /* A TCP disconnect releases the remote subscription. An old UDP
         * endpoint is no longer reachable and its lease will expire. */
        slot->generation = peer->generation;
        info->remote_id = 0;
        info->active = false;
        slot->pending_request = 0;
        slot->next_action_ms = 0;
        info->last_error = peer->link.fd < 0 ? ESP_ERR_INVALID_STATE : ESP_OK;
    }
    if (info->removing && (!info->remote_id || slot->remove_attempts >= OSC_REMOTE_REMOVE_ATTEMPTS)) {
        if (!info->remote_id || now_ms >= slot->next_action_ms) info->id = 0;
        return;
    }
    if (peer->link.fd < 0 || peer->link.connecting ||
        (peer->tcp && peer->link.tx_total) || now_ms < slot->next_action_ms) return;
    if (!info->removing && info->remote_id && now_ms >= slot->lease_deadline_ms) {
        info->remote_id = 0;
        info->active = false;
        slot->pending_request = 0;
        info->last_error = ESP_ERR_TIMEOUT;
    }
    if (!slot->pending_request)
        slot->pending_request = info->remote_id ? osc_remote_request_id() : slot->create_request;
    const esp_err_t err = osc_remote_send_request(peer, slot, now_ms);
    if (err != ESP_OK) info->last_error = err;
    if (info->removing) ++slot->remove_attempts;
    slot->next_action_ms = now_ms + OSC_REMOTE_RETRY_MS;
}

static bool osc_remote_reply_packet(int fd, const uint8_t *packet, size_t bytes, uint64_t now_ms)
{
    if (!memchr(packet, 0, bytes) || strcmp((const char *)packet, SOLAR_OS_OSC_SUBSCRIPTION_REPLY))
        return false;
    const char *address, *types;
    solar_os_osc_query_reply_t reply;
    if (solar_os_osc_message_decode(packet, bytes, &address, &types, &reply) != ESP_OK ||
        strcmp(types, ",iii")) return true;
    if (!solar_os_lifecycle_enter(&osc_remote_guard)) return true;
    for (size_t i = 0; i < SOLAR_OS_OSC_SUBSCRIPTION_MAX; ++i) {
        osc_remote_slot_t *slot = &osc_remote_slots[i];
        solar_os_osc_remote_info_t *info = &slot->info;
        if (!info->id || slot->peer < 0 || osc_remote_peers[slot->peer].link.fd != fd ||
            !slot->pending_request || slot->pending_request != reply.args[0].integer) continue;
        const esp_err_t status = reply.args[1].integer;
        const uint32_t remote_id = (uint32_t)reply.args[2].integer;
        slot->pending_request = 0;
        if (info->removing && (status == ESP_OK || status == ESP_ERR_NOT_FOUND)) {
            info->id = 0;
        } else if (status == ESP_OK && remote_id &&
                   (!info->remote_id || info->remote_id == remote_id)) {
            info->remote_id = remote_id;
            info->active = true;
            info->last_error = ESP_OK;
            slot->lease_deadline_ms = now_ms + SOLAR_OS_OSC_LEASE_MS;
            slot->next_action_ms = now_ms + SOLAR_OS_OSC_LEASE_MS / 3U;
        } else {
            info->last_error = status == ESP_OK ? ESP_ERR_INVALID_RESPONSE : status;
            info->active = false;
            if (!info->removing) info->remote_id = 0;
            slot->next_action_ms = now_ms + OSC_REMOTE_RETRY_MS;
        }
        break;
    }
    solar_os_lifecycle_leave(&osc_remote_guard);
    return true;
}

static void osc_remote_release_unused(uint64_t now_ms)
{
    for (size_t i = 0; i < SOLAR_OS_OSC_REMOTE_PEER_MAX; ++i) {
        osc_remote_peer_t *peer = &osc_remote_peers[i];
        if (!peer->used) continue;
        bool used = false;
        for (size_t j = 0; j < SOLAR_OS_OSC_SUBSCRIPTION_MAX; ++j)
            if (osc_remote_slots[j].info.id && osc_remote_slots[j].peer == (int)i) used = true;
        if (!used) {
            osc_remote_close(peer, now_ms, ESP_OK);
            peer->used = false;
        }
    }
}

static void osc_remote_udp_read(osc_remote_peer_t *peer, uint64_t now_ms,
                                uint64_t *window_second, uint32_t *window_packets)
{
    uint8_t packet[SOLAR_OS_OSC_PACKET_MAX];
    const ssize_t len = recv(peer->link.fd, packet, sizeof(packet), MSG_TRUNC);
    if (len <= 0) {
        if (len < 0 && !osc_tcp_would_block()) osc_remote_close(peer, now_ms, ESP_FAIL);
        return;
    }
    const bool truncated = (size_t)len > sizeof(packet);
    if (!truncated && osc_remote_reply_packet(peer->link.fd, packet, len, now_ms)) return;
    const osc_subscription_peer_t source = {
        .fd = -1, .ipv4 = peer->link.ipv4, .port = peer->port,
    };
    const size_t reply = osc_receive_packet(packet, truncated ? sizeof(packet) : (size_t)len,
        truncated, peer->ip, &source, now_ms, window_second, window_packets);
    if (reply) (void)send(peer->link.fd, packet, reply, 0);
}

static bool osc_remote_poll(uint64_t now_ms, uint64_t *window_second, uint32_t *window_packets)
{
    fd_set reads, writes;
    FD_ZERO(&reads);
    FD_ZERO(&writes);
    int max_fd = -1;
    for (size_t i = 0; i < SOLAR_OS_OSC_REMOTE_PEER_MAX; ++i) {
        osc_remote_peer_t *peer = &osc_remote_peers[i];
        if (!peer->used || peer->link.fd < 0) continue;
        if (peer->tcp) {
            osc_tcp_watch(&peer->link, now_ms, &reads, &writes, &max_fd);
            if (peer->link.fd < 0) peer->retry_ms = now_ms + OSC_REMOTE_RETRY_MS;
        } else {
            FD_SET(peer->link.fd, &reads);
            if (peer->link.fd > max_fd) max_fd = peer->link.fd;
        }
    }
    if (max_fd < 0) return false;
    struct timeval timeout = {0};
    if (select(max_fd + 1, &reads, &writes, NULL, &timeout) <= 0) return false;
    for (size_t i = 0; i < SOLAR_OS_OSC_REMOTE_PEER_MAX; ++i) {
        osc_remote_peer_t *peer = &osc_remote_peers[i];
        if (!peer->used || peer->link.fd < 0) continue;
        if (peer->tcp) {
            osc_tcp_ready(&peer->link, now_ms, &reads, &writes, window_second, window_packets);
            if (peer->link.fd < 0) peer->retry_ms = now_ms + OSC_REMOTE_RETRY_MS;
        } else if (FD_ISSET(peer->link.fd, &reads))
            osc_remote_udp_read(peer, now_ms, window_second, window_packets);
    }
    return true;
}

static void osc_remote_step(uint64_t now_ms, uint64_t *window_second, uint32_t *window_packets)
{
    if (!solar_os_lifecycle_enter(&osc_remote_guard)) return;
    for (size_t i = 0; i < SOLAR_OS_OSC_SUBSCRIPTION_MAX; ++i)
        osc_remote_schedule(&osc_remote_slots[i], now_ms);
    osc_remote_release_unused(now_ms);
    solar_os_lifecycle_leave(&osc_remote_guard);

    /* Drain bursts without waiting on a remote peer or letting its receive
     * buffer grow indefinitely. The shared input rate limit still applies. */
    for (size_t i = 0; i < SOLAR_OS_OSC_SUBSCRIPTION_MAX; ++i)
        if (!osc_remote_poll(now_ms, window_second, window_packets)) break;
}

static void osc_remote_shutdown(void)
{
    if (!solar_os_lifecycle_enter(&osc_remote_guard)) return;
    osc_remote_accepting = false;
    const uint64_t now = solar_os_time_uptime_ms();
    for (size_t i = 0; i < SOLAR_OS_OSC_SUBSCRIPTION_MAX; ++i) {
        osc_remote_slot_t *slot = &osc_remote_slots[i];
        if (!slot->info.id || !slot->info.remote_id || slot->peer < 0) continue;
        osc_remote_peer_t *peer = &osc_remote_peers[slot->peer];
        if (!peer->tcp && peer->link.fd >= 0 && slot->generation == peer->generation) {
            slot->info.removing = true;
            slot->pending_request = osc_remote_request_id();
            (void)osc_remote_send_request(peer, slot, now);
        }
    }
    for (size_t i = 0; i < SOLAR_OS_OSC_REMOTE_PEER_MAX; ++i)
        if (osc_remote_peers[i].used) osc_remote_close(&osc_remote_peers[i], now, ESP_OK);
    memset(osc_remote_peers, 0, sizeof(osc_remote_peers));
    memset(osc_remote_slots, 0, sizeof(osc_remote_slots));
    solar_os_lifecycle_leave(&osc_remote_guard);
}
