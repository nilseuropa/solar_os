/* Each subscription belongs to a requesting UDP endpoint or TCP connection.
 * All table access and sampling take place on the OSC worker. */
typedef struct {
    int fd; /* -1 for UDP */
    uint32_t ipv4;
    uint16_t port;
} osc_subscription_peer_t;

typedef struct {
    uint32_t id;
    int32_t request;
    uint64_t expires_ms;
    osc_subscription_peer_t peer;
    solar_os_osc_binding_info_t binding;
    char source[SOLAR_OS_PARAMETER_PATH_MAX];
    uint32_t named_binding;
    osc_record_cache_t record_cache;
} osc_subscription_t;

static EXT_RAM_BSS_ATTR osc_subscription_t osc_subscriptions[SOLAR_OS_OSC_SUBSCRIPTION_MAX];
static uint32_t osc_subscription_next_id;
/* The worker publishes a copy for shell inspection. A shell never holds
 * the server table lock across stream reads or socket operations. */
static EXT_RAM_BSS_ATTR solar_os_osc_served_info_t osc_served_snapshot[SOLAR_OS_OSC_SUBSCRIPTION_MAX];
static solar_os_lifecycle_t osc_served_guard;
static size_t osc_served_count;

bool solar_os_osc_job_served_subscription_at(size_t index, solar_os_osc_served_info_t *info)
{
    if (!info || !solar_os_lifecycle_enter(&osc_served_guard)) return false;
    const bool found = index < osc_served_count;
    if (found) *info = osc_served_snapshot[index];
    solar_os_lifecycle_leave(&osc_served_guard);
    return found;
}

static void osc_subscription_publish(void)
{
    if (!solar_os_lifecycle_enter(&osc_served_guard)) return;
    osc_served_count = 0;
    for (size_t i = 0; i < SOLAR_OS_OSC_SUBSCRIPTION_MAX; ++i) {
        const osc_subscription_t *sub = &osc_subscriptions[i];
        if (!sub->id) continue;
        const solar_os_osc_binding_config_t *c = &sub->binding.config;
        solar_os_osc_served_info_t *info = &osc_served_snapshot[osc_served_count++];
        *info = (solar_os_osc_served_info_t){
            .id = sub->id, .port = sub->peer.port, .tcp = sub->peer.fd >= 0,
            .source_type = c->source_type, .value_type = c->value_type,
            .interval_ms = c->interval_ms, .delta = c->delta, .send_always = c->send_always,
            .edge = c->edge, .sent = sub->binding.sent,
            .source_available = sub->binding.source_available, .last_error = sub->binding.last_error,
        };
        struct in_addr address = {.s_addr = sub->peer.ipv4};
        if (!inet_ntop(AF_INET, &address, info->ip, sizeof(info->ip))) strcpy(info->ip, "?");
        strcpy(info->source, sub->source);
        strcpy(info->address, c->address);
    }
    solar_os_lifecycle_leave(&osc_served_guard);
}

static bool osc_tcp_subscription_ready(int fd);
static esp_err_t osc_tcp_send_subscription(int fd, uint64_t now_ms,
                                            const uint8_t *packet, size_t bytes);

#define OSC_SUB_INT(v) { .type = 'i', .integer = (int32_t)(v) }
#define OSC_SUB_FLOAT(v) { .type = 'f', .real = (v) }
#define OSC_SUB_STRING(v) { .type = 's', .string = (v) }

static bool osc_subscription_peer_equal(const osc_subscription_peer_t *a,
                                        const osc_subscription_peer_t *b)
{
    return a->fd >= 0 ? a->fd == b->fd :
        b->fd < 0 && a->ipv4 == b->ipv4 && a->port == b->port;
}

static void osc_subscription_disconnect(int fd)
{
    for (size_t i = 0; i < SOLAR_OS_OSC_SUBSCRIPTION_MAX; ++i)
        if (osc_subscriptions[i].id && osc_subscriptions[i].peer.fd == fd)
            osc_subscriptions[i].id = 0;
}

static uint32_t osc_subscription_count(void)
{
    uint32_t count = 0;
    for (size_t i = 0; i < SOLAR_OS_OSC_SUBSCRIPTION_MAX; ++i)
        if (osc_subscriptions[i].id) ++count;
    return count;
}

static void osc_subscription_expire(uint64_t now_ms)
{
    for (size_t i = 0; i < SOLAR_OS_OSC_SUBSCRIPTION_MAX; ++i)
        if (osc_subscriptions[i].id && now_ms >= osc_subscriptions[i].expires_ms)
            osc_subscriptions[i].id = 0;
}

static esp_err_t osc_subscription_configure(osc_subscription_t *sub,
                                             const solar_os_osc_query_arg_t *a,size_t count)
{
    solar_os_osc_binding_config_t *c = &sub->binding.config;
    const char *kind = a[1].string, *source = a[2].string, *address = a[3].string;
    if (!source[0] || strlen(source) >= sizeof(sub->source)) return ESP_ERR_INVALID_ARG;
    if (!strcmp(kind, "binding")) {
        solar_os_osc_binding_info_t info;
        if (!solar_os_osc_binding_find(source, &info)) return ESP_ERR_NOT_FOUND;
        if (info.config.direction != SOLAR_OS_OSC_SEND ||
            solar_os_osc_management_address(info.config.address) ||
            info.config.interval_ms < 10 || info.config.interval_ms > 10000)
            return ESP_ERR_NOT_SUPPORTED;
        sub->named_binding = info.id;
        *c = info.config;
        strcpy(sub->source, c->source);
        return ESP_OK;
    }
    if (!solar_os_osc_address_valid(address) || solar_os_osc_management_address(address) ||
        a[4].integer < 10 || a[4].integer > 10000 || a[5].real < 0 ||
        (a[6].integer != 0 && a[6].integer != 1) || a[7].integer < -1 ||
        a[7].integer > (int32_t)SOLAR_OS_OSC_EDGE_BOTH) return ESP_ERR_INVALID_ARG;
    strcpy(sub->source, source);
    strcpy(c->address, address);
    c->interval_ms = (uint32_t)a[4].integer;
    c->delta = a[5].real;
    c->send_always = a[6].integer != 0;
    c->edge = a[7].integer < 0 ? SOLAR_OS_OSC_EDGE_BOTH : (uint32_t)a[7].integer;
    if (!strcmp(kind, "stream") || !strcmp(kind,"record")) {
        solar_os_stream_info_t info;
        esp_err_t err = solar_os_stream_get_info(source, &info);
        if (err != ESP_OK) return err;
        if (info.direction == SOLAR_OS_STREAM_DIRECTION_SINK ||
            (info.type != SOLAR_OS_STREAM_TYPE_SCALAR && info.type != SOLAR_OS_STREAM_TYPE_EVENT &&
             info.type != SOLAR_OS_STREAM_TYPE_RECORD))
            return ESP_ERR_NOT_SUPPORTED;
        c->source_type = SOLAR_OS_OSC_SOURCE_STREAM;
        c->value_type = info.type == SOLAR_OS_STREAM_TYPE_RECORD ? SOLAR_OS_OSC_VALUE_RECORD :
            info.type == SOLAR_OS_STREAM_TYPE_EVENT ? SOLAR_OS_OSC_VALUE_EVENT : SOLAR_OS_OSC_VALUE_SCALAR;
        if(!strcmp(kind,"record") && c->value_type!=SOLAR_OS_OSC_VALUE_RECORD)return ESP_ERR_INVALID_ARG;
        if(count==10) {
            if(c->value_type!=SOLAR_OS_OSC_VALUE_RECORD || ((uint32_t)a[9].integer & ~SOLAR_OS_OSC_RECORD_OPTIONS))return ESP_ERR_INVALID_ARG;
            c->argument=(uint32_t)a[9].integer;
        }
        if(c->value_type==SOLAR_OS_OSC_VALUE_RECORD) {
            solar_os_stream_record_schema_t schema;
            if(solar_os_stream_record_schema(source,&schema)!=ESP_OK ||
                ((c->argument&SOLAR_OS_OSC_RECORD_FIELDS) & ~((1u<<schema.count)-1u)))return ESP_ERR_INVALID_ARG;
        }
        if (c->value_type == SOLAR_OS_OSC_VALUE_EVENT && (c->delta || c->send_always))
            return ESP_ERR_INVALID_ARG;
        if (c->value_type != SOLAR_OS_OSC_VALUE_EVENT && a[7].integer >= 0)
            return ESP_ERR_INVALID_ARG;
    } else if (!strcmp(kind, "parameter") || !strcmp(kind, "parameter-normalized")) {
        solar_os_parameter_info_t info;
        esp_err_t err = solar_os_parameter_find(source, &info);
        if (err != ESP_OK) return err;
        if (a[7].integer >= 0) return ESP_ERR_INVALID_ARG;
        c->source_type = !strcmp(kind, "parameter") ? SOLAR_OS_OSC_SOURCE_PARAMETER :
            SOLAR_OS_OSC_SOURCE_PARAMETER_NORMALIZED;
    } else return ESP_ERR_INVALID_ARG;
    return ESP_OK;
}

static esp_err_t osc_subscription_query(const solar_os_osc_query_arg_t *a, const char *types,
                                         uint8_t *packet, uint64_t now_ms, size_t *bytes)
{
    if (strcmp(types, ",ii") && strcmp(types, ",is")) return ESP_ERR_INVALID_RESPONSE;
    const bool named = types[2] == 's';
    const int32_t index = named ? -1 : a[1].integer;
    if (!named && index < 0) return ESP_ERR_INVALID_RESPONSE;
    size_t count = 0;
    osc_subscription_t *found = NULL;
    char id[16];
    for (size_t i = 0; i < SOLAR_OS_OSC_SUBSCRIPTION_MAX; ++i) {
        osc_subscription_t *sub = &osc_subscriptions[i];
        if (!sub->id) continue;
        snprintf(id, sizeof(id), "%u", (unsigned)sub->id);
        if (named ? !strcmp(id, a[1].string) : index == (int32_t)count) found = sub;
        ++count;
    }
    if (!found) {
        const solar_os_osc_query_arg_t result[] = {
            OSC_SUB_INT(a[0].integer), OSC_SUB_INT(index), OSC_SUB_INT(count),
        };
        return solar_os_osc_message_encode(SOLAR_OS_OSC_REPLY_SUBSCRIPTION_PATH,
            result, 3, packet, SOLAR_OS_OSC_PACKET_MAX, bytes);
    }
    snprintf(id, sizeof(id), "%u", (unsigned)found->id);
    char ip[16], endpoint[24];
    struct in_addr address = {.s_addr = found->peer.ipv4};
    if (!inet_ntop(AF_INET, &address, ip, sizeof(ip))) strcpy(ip, "?");
    snprintf(endpoint, sizeof(endpoint), "%s:%u", ip, (unsigned)found->peer.port);
    const solar_os_osc_binding_config_t *c = &found->binding.config;
    const solar_os_osc_query_arg_t result[] = {
        OSC_SUB_INT(a[0].integer), OSC_SUB_INT(index), OSC_SUB_INT(count),
        OSC_SUB_STRING(id), OSC_SUB_STRING(solar_os_osc_source_name(c->source_type)),
        OSC_SUB_STRING(found->source), OSC_SUB_STRING(c->address), OSC_SUB_STRING(endpoint),
        OSC_SUB_STRING(solar_os_osc_value_name(c->value_type)), OSC_SUB_STRING(solar_os_osc_edge_name(c->edge)),
        OSC_SUB_INT(c->interval_ms), OSC_SUB_FLOAT(c->delta), OSC_SUB_INT(c->send_always),
        OSC_SUB_INT(found->expires_ms - now_ms), OSC_SUB_INT(found->binding.sent),
        OSC_SUB_INT(found->binding.last_error),
    };
    return solar_os_osc_message_encode(SOLAR_OS_OSC_REPLY_SUBSCRIPTION_PATH, result,
        sizeof(result)/sizeof(result[0]), packet, SOLAR_OS_OSC_PACKET_MAX, bytes);
}

static esp_err_t osc_subscription_request(uint8_t *packet, size_t packet_len,
    const osc_subscription_peer_t *peer, uint64_t now_ms, size_t *bytes)
{
    /* The address is NUL-terminated within the packet before comparing it. */
    if (!memchr(packet, 0, packet_len)) return ESP_ERR_NOT_FOUND;
    const char *path = (const char *)packet;
    const bool create = !strcmp(path, SOLAR_OS_OSC_SUBSCRIBE);
    const bool renew = !strcmp(path, SOLAR_OS_OSC_RENEW);
    const bool remove = !strcmp(path, SOLAR_OS_OSC_UNSUBSCRIBE);
    const bool query = !strcmp(path, SOLAR_OS_OSC_QUERY_SUBSCRIPTION_PATH);
    if (!create && !renew && !remove && !query) return ESP_ERR_NOT_FOUND;
    solar_os_osc_query_reply_t message;
    const char *address, *types;
    esp_err_t err = solar_os_osc_message_decode(packet, packet_len, &address, &types, &message);
    if (err != ESP_OK) return err;
    osc_subscription_expire(now_ms);
    const solar_os_osc_query_arg_t *a = message.args;
    if (query) return osc_subscription_query(a, types, packet, now_ms, bytes);
    if (strcmp(types, create ? ",isssifiii" : renew ? ",iii" : ",ii") &&
        !(create && !strcmp(types,",isssifiiii"))) return ESP_ERR_INVALID_RESPONSE;
    const int32_t request = a[0].integer;
    const int32_t lease = create ? a[8].integer : renew ? a[2].integer : 0;
    uint32_t id = 0;
    osc_subscription_t *slot = NULL, *empty = NULL;
    for (size_t i = 0; i < SOLAR_OS_OSC_SUBSCRIPTION_MAX; ++i) {
        osc_subscription_t *sub = &osc_subscriptions[i];
        if (!sub->id) { if (!empty) empty = sub; continue; }
        if (osc_subscription_peer_equal(&sub->peer, peer) &&
            (create ? sub->request == request : sub->id == (uint32_t)a[1].integer)) slot = sub;
    }
    if (!remove && (lease < 1000 || lease > 60000)) err = ESP_ERR_INVALID_ARG;
    else if (create && !slot) {
        if (!empty) err = ESP_ERR_NO_MEM;
        else {
            memset(empty, 0, sizeof(*empty));
            err = osc_subscription_configure(empty, a,message.count);
            if (err == ESP_OK) {
                if (++osc_subscription_next_id == 0) ++osc_subscription_next_id;
                empty->id = osc_subscription_next_id;
                empty->request = request;
                empty->peer = *peer;
                slot = empty;
            }
        }
    } else if (!slot) err = ESP_ERR_NOT_FOUND;
    else if (create) {
        /* Retrying a request ID must refer to the same subscription. */
        osc_subscription_t candidate = {0};
        err = osc_subscription_configure(&candidate, a,message.count);
        const solar_os_osc_binding_config_t *old = &slot->binding.config;
        const solar_os_osc_binding_config_t *new_config = &candidate.binding.config;
        if (err == ESP_OK && (candidate.named_binding != slot->named_binding ||
            strcmp(candidate.source, slot->source) || strcmp(new_config->address, old->address) ||
            new_config->source_type != old->source_type || new_config->value_type != old->value_type ||
            new_config->interval_ms != old->interval_ms || new_config->delta != old->delta ||
            new_config->send_always != old->send_always || new_config->edge != old->edge || new_config->argument!=old->argument))
            err = ESP_ERR_INVALID_STATE;
    }
    if (err == ESP_OK) {
        id = slot->id;
        if (remove) slot->id = 0;
        else {
            slot->expires_ms = now_ms + (uint32_t)lease;
            if (create) {
                slot->binding.has_sent_value = false;
                slot->binding.last_sample_ms = 0;
            }
        }
    }
    const solar_os_osc_query_arg_t result[] = {
        OSC_SUB_INT(request), OSC_SUB_INT(err), OSC_SUB_INT(id),
    };
    return solar_os_osc_message_encode(SOLAR_OS_OSC_SUBSCRIPTION_REPLY, result, 3,
        packet, SOLAR_OS_OSC_PACKET_MAX, bytes);
}

static void osc_sample_subscriptions(uint64_t now_ms)
{
    osc_subscription_expire(now_ms);
    for (size_t i = 0; i < SOLAR_OS_OSC_SUBSCRIPTION_MAX; ++i) {
        osc_subscription_t *sub = &osc_subscriptions[i];
        solar_os_osc_binding_info_t *info = &sub->binding;
        if (!sub->id || !solar_os_osc_binding_due(info, now_ms) ||
            (sub->peer.fd >= 0 && !osc_tcp_subscription_ready(sub->peer.fd))) continue;
        if (sub->named_binding) {
            solar_os_osc_binding_info_t original;
            if (!solar_os_osc_binding_find(info->config.name, &original) ||
                original.id != sub->named_binding) {
                sub->id = 0;
                continue;
            }
        }
        float value=0;
        uint8_t packet[SOLAR_OS_OSC_PACKET_MAX];size_t bytes=0;bool send=false,integer=false;
        solar_os_stream_record_t record;
        bool composed=info->config.value_type==SOLAR_OS_OSC_VALUE_RECORD;
        esp_err_t err=composed?osc_record_packet(&info->config,sub->source,&sub->record_cache,packet,&bytes,&record,&send):
            osc_read_source(info, sub->source, true, &value);
        if (err == ESP_OK && !isfinite(value)) err = ESP_ERR_INVALID_RESPONSE;
        if (err != ESP_OK) {
            if(composed)sub->record_cache.sent=false;
            info->last_sample_ms = now_ms;
            info->source_available = false;
            info->has_sent_value = false;
            info->has_value = false;
            info->last_error = err;
            ++info->source_errors;
            ++osc_job.source_failures;
            continue;
        }
        if(composed) {
            info->last_sample_ms=now_ms;info->source_available=true;info->has_value=true;
        } else solar_os_osc_sample_prepare(info, now_ms, value, &send, &integer);
        if (!send) continue;
        if(!composed)err = integer ? solar_os_osc_encode_int(info->config.address, value != 0,
            packet, sizeof(packet), &bytes) : solar_os_osc_encode_float(info->config.address,
            value, packet, sizeof(packet), &bytes);
        if (err == ESP_OK && sub->peer.fd >= 0)
            err = osc_tcp_send_subscription(sub->peer.fd, now_ms, packet, bytes);
        else if (err == ESP_OK) {
            struct sockaddr_in target = {.sin_family = AF_INET, .sin_port = htons(sub->peer.port),
                .sin_addr.s_addr = sub->peer.ipv4};
            err = sendto(osc_job.socket_fd, packet, bytes, 0,
                (struct sockaddr *)&target, sizeof(target)) == (ssize_t)bytes ? ESP_OK : ESP_FAIL;
        }
        info->last_error = err;
        if (err == ESP_OK) {
            if(composed) { sub->record_cache.last=record;sub->record_cache.sent=true; }
            if (sub->peer.fd < 0) ++osc_job.outbound_messages;
            info->has_sent_value = true;
            info->last_sent_value = value;
            info->last_send_ms = now_ms;
            ++info->sent;
        } else {
            ++info->send_errors;
            ++osc_job.outbound_failures;
        }
    }
}

#undef OSC_SUB_INT
#undef OSC_SUB_FLOAT
#undef OSC_SUB_STRING
