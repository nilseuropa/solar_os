#define OSC_REMOTE_INT(v) { .type = 'i', .integer = (int32_t)(v) }
#define OSC_REMOTE_STRING(v) { .type = 's', .string = (v) }
#define OSC_REMOTE_FLOAT(v) { .type = 'f', .real = (v) }

static esp_err_t osc_remote_send(solar_os_net_session_t *session, uint32_t handle,
    const osc_destination_t *destination, const char *path, const solar_os_osc_query_arg_t *args,
    size_t count, uint8_t *frame)
{
    size_t bytes;
    esp_err_t err = solar_os_osc_message_encode(path, args, count,
        frame + SOLAR_OS_OSC_TCP_HEADER_BYTES, SOLAR_OS_OSC_PACKET_MAX, &bytes);
    if (err == ESP_OK) err = osc_client_send_packet(session, handle, destination, frame, bytes);
    return err;
}

static esp_err_t osc_remote_exchange(solar_os_net_session_t *session, uint32_t handle,
    const osc_destination_t *destination, const char *path, const solar_os_osc_query_arg_t *args,
    size_t count, const char *reply_path, bool retry, uint8_t *frame,
    solar_os_osc_query_reply_t *reply, solar_os_shell_io_t *telemetry)
{
    const unsigned attempts = retry && !destination->tcp ? OSC_QUERY_UDP_ATTEMPTS : 1U;
    for (unsigned attempt = 0; attempt < attempts; ++attempt) {
        esp_err_t err = osc_remote_send(session, handle, destination, path, args, count, frame);
        if (err != ESP_OK) return err;
        const uint64_t deadline = solar_os_time_uptime_ms() + OSC_QUERY_TIMEOUT_MS;
        do {
            size_t bytes;
            err = osc_query_receive(session, handle, destination, frame, &bytes, deadline);
            if (err == ESP_OK) {
                const char *address, *types;
                err = solar_os_osc_message_decode(frame + SOLAR_OS_OSC_TCP_HEADER_BYTES,
                    bytes, &address, &types, reply);
                if (err != ESP_OK) return err;
                if (strcmp(address, reply_path)) {
                    if (telemetry) osc_print_message(telemetry, destination->ip, destination->port,
                        address, types, reply);
                    err = ESP_ERR_NOT_FOUND;
                } else if (reply->count == 0 || reply->args[0].type != 'i')
                    return ESP_ERR_INVALID_RESPONSE;
                else if (reply->args[0].integer != args[0].integer) err = ESP_ERR_NOT_FOUND;
            }
        } while (err == ESP_ERR_NOT_FOUND);
        if (err != ESP_ERR_TIMEOUT) return err;
    }
    return ESP_ERR_TIMEOUT;
}

static void osc_parameter_command(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *io = solar_os_shell_command_io(ctx);
    const bool write = !strcmp(argv[1], "set");
    const int required = write ? 5 : 4;
    osc_destination_t destination;
    float value = 0;
    if (argc < required || argc > required + 1 ||
        (argc > required && strcmp(argv[required], "--normalized")) ||
        !osc_parse_destination(argv[2], &destination) ||
        !argv[3][0] || strlen(argv[3]) >= SOLAR_OS_PARAMETER_PATH_MAX ||
        (write && !osc_parse_float(argv[4], &value))) {
        solar_os_shell_io_writeln(io, "osc get <host:port> <path> [--normalized] | osc set <host:port> <path> <value> [--normalized]");
        return;
    }
    const solar_os_osc_query_arg_t args[] = {
        OSC_REMOTE_INT(1), OSC_REMOTE_STRING(argv[3]), OSC_REMOTE_INT(argc > required), OSC_REMOTE_FLOAT(value),
    };
    osc_send_context_t state = {.ctx = ctx, .io = io};
    solar_os_net_session_t *session = NULL;
    uint32_t handle = 0;
    const char *operation;
    esp_err_t err = osc_open_client("osc-parameter", &destination, &state, &session, &handle, &operation);
    uint8_t frame[SOLAR_OS_OSC_TCP_HEADER_BYTES + SOLAR_OS_OSC_PACKET_MAX];
    solar_os_osc_query_reply_t reply;
    if (err == ESP_OK) err = osc_remote_exchange(session, handle, &destination,
        write ? SOLAR_OS_OSC_PARAMETER_SET : SOLAR_OS_OSC_PARAMETER_GET,
        args, write ? 4 : 3, SOLAR_OS_OSC_PARAMETER_REPLY, !write, frame, &reply, NULL);
    if (err == ESP_OK) {
        const solar_os_osc_query_arg_t *a = reply.args;
        if (reply.count < 3 || a[1].type != 'i' || a[2].type != 's' ||
            strcmp(a[2].string, argv[3])) err = ESP_ERR_INVALID_RESPONSE;
        else if (a[1].integer != ESP_OK) err = a[1].integer;
        else if (reply.count != 4 || a[3].type != 'f') err = ESP_ERR_INVALID_RESPONSE;
        else solar_os_shell_io_printf(io, "%s = %.6g%s\n", argv[3], (double)a[3].real,
            argc > required ? " (normalized)" : "");
    }
    solar_os_net_session_destroy(session);
    if (state.cancelled) solar_os_shell_io_writeln(io, "OSC parameter request cancelled");
    else if (err != ESP_OK) solar_os_shell_io_printf(io, "osc %s: %s\n", argv[1], solar_os_shell_error_text(err));
}

static bool osc_subscription_options(int argc, char **argv, uint32_t *interval,
                                      float *delta, bool *always, int32_t *edge)
{
    *interval = 20;
    *delta = 0;
    *always = false;
    *edge = -1;
    for (int i = 6; i < argc; ++i) {
        if (!strncmp(argv[i], "rate=", 5)) {
            float rate;
            if (!osc_parse_float(argv[i] + 5, &rate) || rate < 0.1f || rate > 100.0f) return false;
            *interval = (uint32_t)lroundf(1000.0f / rate);
        } else if (!strncmp(argv[i], "delta=", 6)) {
            if (!osc_parse_float(argv[i] + 6, delta) || *delta < 0) return false;
        } else if (!strcmp(argv[i], "send=always")) *always = true;
        else if (!strcmp(argv[i], "send=change")) *always = false;
        else if (!strcmp(argv[i], "edge=rising")) *edge = SOLAR_OS_OSC_EDGE_RISING;
        else if (!strcmp(argv[i], "edge=falling")) *edge = SOLAR_OS_OSC_EDGE_FALLING;
        else if (!strcmp(argv[i], "edge=both")) *edge = SOLAR_OS_OSC_EDGE_BOTH;
        else return false;
    }
    return true;
}

static esp_err_t osc_subscription_status(const solar_os_osc_query_reply_t *reply, uint32_t *id)
{
    if (reply->count != 3 || reply->args[1].type != 'i' || reply->args[2].type != 'i')
        return ESP_ERR_INVALID_RESPONSE;
    if (reply->args[1].integer != ESP_OK) return reply->args[1].integer;
    if (!reply->args[2].integer) return ESP_ERR_INVALID_RESPONSE;
    *id = (uint32_t)reply->args[2].integer;
    return ESP_OK;
}

static void osc_subscribe_command(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *io = solar_os_shell_command_io(ctx);
    osc_destination_t destination;
    const bool binding = argc > 3 && !strcmp(argv[3], "binding");
    uint32_t interval;
    float delta;
    bool always;
    int32_t edge;
    if (argc < 5 || (binding ? argc != 5 : argc < 6) ||
        !osc_parse_destination(argv[2], &destination) ||
        (!binding && (strcmp(argv[3], "stream") && strcmp(argv[3], "parameter") &&
                      strcmp(argv[3], "parameter-normalized"))) ||
        (!binding && !solar_os_osc_address_valid(argv[5])) ||
        !osc_subscription_options(argc, argv, &interval, &delta, &always, &edge)) {
        solar_os_shell_io_writeln(io, "osc subscribe <host:port> binding <name> | stream|parameter|parameter-normalized <source> <address> [rate=hz] [delta=value] [send=change|always] [edge=rising|falling|both]");
        return;
    }
    const solar_os_osc_query_arg_t args[] = {
        OSC_REMOTE_INT(1), OSC_REMOTE_STRING(argv[3]), OSC_REMOTE_STRING(argv[4]),
        OSC_REMOTE_STRING(binding ? "" : argv[5]), OSC_REMOTE_INT(interval), OSC_REMOTE_FLOAT(delta),
        OSC_REMOTE_INT(always), OSC_REMOTE_INT(edge), OSC_REMOTE_INT(SOLAR_OS_OSC_LEASE_MS),
    };
    osc_send_context_t state = {.ctx = ctx, .io = io};
    solar_os_net_session_t *session = NULL;
    uint32_t handle = 0, id = 0;
    const char *operation;
    esp_err_t err = osc_open_client("osc-subscribe", &destination, &state, &session, &handle, &operation);
    uint8_t frame[SOLAR_OS_OSC_TCP_HEADER_BYTES + SOLAR_OS_OSC_PACKET_MAX];
    solar_os_osc_query_reply_t reply;
    if (err == ESP_OK) err = osc_remote_exchange(session, handle, &destination,
        SOLAR_OS_OSC_SUBSCRIBE, args, sizeof(args)/sizeof(args[0]), SOLAR_OS_OSC_SUBSCRIPTION_REPLY,
        true, frame, &reply, io);
    if (err == ESP_OK) err = osc_subscription_status(&reply, &id);
    if (err == ESP_OK) solar_os_shell_io_printf(io, "OSC subscription %u; Ctrl+C stops\n", (unsigned)id);
    uint64_t renew_at = solar_os_time_uptime_ms() + SOLAR_OS_OSC_LEASE_MS / 3U;
    int32_t request = 2;
    while (err == ESP_OK && !osc_send_cancelled(&state)) {
        const uint64_t now = solar_os_time_uptime_ms();
        if (now >= renew_at) {
            const solar_os_osc_query_arg_t renew[] = {
                OSC_REMOTE_INT(request++), OSC_REMOTE_INT(id), OSC_REMOTE_INT(SOLAR_OS_OSC_LEASE_MS),
            };
            err = osc_remote_exchange(session, handle, &destination, SOLAR_OS_OSC_RENEW, renew, 3,
                SOLAR_OS_OSC_SUBSCRIPTION_REPLY, true, frame, &reply, io);
            uint32_t returned = 0;
            if (err == ESP_OK) err = osc_subscription_status(&reply, &returned);
            if (err == ESP_OK && returned != id) err = ESP_ERR_INVALID_RESPONSE;
            renew_at = now + SOLAR_OS_OSC_LEASE_MS / 3U;
            continue;
        }
        size_t bytes;
        err = osc_query_receive(session, handle, &destination, frame, &bytes, now + 1000U);
        if (err == ESP_ERR_TIMEOUT || err == ESP_ERR_NOT_FOUND) { err = ESP_OK; continue; }
        if (err == ESP_OK) {
            const char *address, *types;
            if (solar_os_osc_message_decode(frame + SOLAR_OS_OSC_TCP_HEADER_BYTES,
                    bytes, &address, &types, &reply) == ESP_OK &&
                strcmp(address, SOLAR_OS_OSC_SUBSCRIPTION_REPLY))
                osc_print_message(io, destination.ip, destination.port, address, types, &reply);
        }
    }
    if (id && session && !destination.tcp) {
        const solar_os_osc_query_arg_t remove[] = { OSC_REMOTE_INT(request), OSC_REMOTE_INT(id) };
        state.cleanup = true; /* Best-effort, bounded send using the owning UDP socket. */
        (void)osc_remote_send(session, handle, &destination, SOLAR_OS_OSC_UNSUBSCRIBE, remove, 2, frame);
    }
    solar_os_net_session_destroy(session);
    if (state.cancelled) solar_os_shell_io_writeln(io, "OSC subscription stopped");
    else if (err != ESP_OK) solar_os_shell_io_printf(io, "osc subscribe: %s\n", solar_os_shell_error_text(err));
}

#undef OSC_REMOTE_INT
#undef OSC_REMOTE_STRING
#undef OSC_REMOTE_FLOAT
