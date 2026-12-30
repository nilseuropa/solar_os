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
    solar_os_osc_query_reply_t *reply)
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
        args, write ? 4 : 3, SOLAR_OS_OSC_PARAMETER_REPLY, !write, frame, &reply);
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

#if SOLAR_OS_PACKAGE_JOB_OSC
static bool osc_subscription_options(int argc, char **argv, uint32_t *interval,
                                      float *delta, bool *always, int32_t *edge, uint32_t *layout)
{
    *interval = 20;
    *delta = 0;
    bool record=argc>3 && !strcmp(argv[3],"record");
    *always = record;
    *edge = -1;
    *layout=record?(SOLAR_OS_OSC_RECORD_EXPLICIT|SOLAR_OS_OSC_RECORD_DEFAULT):0;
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
        else if(record && !strncmp(argv[i],"mask=",5)) {
            size_t mask;if(!solar_os_shell_parse_size_arg(argv[i]+5,0,SOLAR_OS_OSC_RECORD_FIELDS,&mask))return false;
            *layout=(*layout&~SOLAR_OS_OSC_RECORD_FIELDS)|(uint32_t)mask;
        } else if(record && !strncmp(argv[i],"timestamp=",10)) {
            const char *value=argv[i]+10;*layout&=~(SOLAR_OS_OSC_RECORD_TIME_ARG|SOLAR_OS_OSC_RECORD_TIMETAG);
            if(!strcmp(value,"arg") || !strcmp(value,"both"))*layout|=SOLAR_OS_OSC_RECORD_TIME_ARG;
            if(!strcmp(value,"bundle") || !strcmp(value,"both"))*layout|=SOLAR_OS_OSC_RECORD_TIMETAG;
            if(strcmp(value,"none") && strcmp(value,"arg") && strcmp(value,"bundle") && strcmp(value,"both"))return false;
        } else if(record && !strcmp(argv[i],"validity=off"))*layout&=~SOLAR_OS_OSC_RECORD_VALIDITY;
        else if(record && !strcmp(argv[i],"validity=on"))*layout|=SOLAR_OS_OSC_RECORD_VALIDITY;
        else return false;
    }
    return true;
}

static const char *osc_remote_state(const solar_os_osc_remote_info_t *info)
{
    return info->removing ? "removing" : info->active ? "active" : "pending";
}

static bool osc_list_remote_subscriptions(solar_os_shell_io_t *io)
{
    solar_os_osc_remote_info_t info;
    size_t index = 0;
    while (solar_os_osc_job_subscription_at(index++, &info)) {
        const solar_os_osc_remote_config_t *c = &info.config;
        solar_os_shell_io_table_printf(io,
            "subscription %" PRIu32 ": receive %s %s from %s%s:%u",
            info.id, solar_os_osc_remote_kind_name(c->kind), c->source,
            c->tcp ? "tcp://" : "", c->ip, (unsigned)c->port);
        if (c->address[0]) solar_os_shell_io_table_printf(io, " -> %s", c->address);
        solar_os_shell_io_table_printf(io, " state=%s remote-id=%" PRIu32 " error=%s\n",
            osc_remote_state(&info), info.remote_id, solar_os_shell_error_text(info.last_error));
    }
    return index > 1;
}

static bool osc_list_served_subscriptions(solar_os_shell_io_t *io)
{
    solar_os_osc_served_info_t info;
    size_t index = 0;
    while (solar_os_osc_job_served_subscription_at(index++, &info)) {
        solar_os_shell_io_table_printf(io,
            "served subscription %" PRIu32 ": send %s %s -> %s peer=%s%s:%u rate=%.3gHz",
            info.id, solar_os_osc_source_name(info.source_type), info.source, info.address,
            info.tcp ? "tcp://" : "", info.ip, (unsigned)info.port,
            1000.0 / info.interval_ms);
        if (info.value_type == SOLAR_OS_OSC_VALUE_EVENT)
            solar_os_shell_io_table_printf(io, " edge=%s", solar_os_osc_edge_name(info.edge));
        else solar_os_shell_io_table_printf(io, " delta=%.6g send=%s",
            (double)info.delta, info.send_always ? "always" : "change");
        solar_os_shell_io_table_printf(io, " state=%s sent=%" PRIu32 " error=%s\n",
            info.source_available ? "ready" : "missing", info.sent,
            solar_os_shell_error_text(info.last_error));
    }
    return index > 1;
}

static void osc_subscribe_command(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *io = solar_os_shell_command_io(ctx);
    osc_destination_t destination;
    const bool binding = argc > 3 && !strcmp(argv[3], "binding");
    solar_os_osc_remote_config_t config = {0};
    if (argc < 5 || (binding ? argc != 5 : argc < 6) ||
        !osc_parse_destination(argv[2], &destination) ||
        (!binding && (strcmp(argv[3], "stream") && strcmp(argv[3], "record") && strcmp(argv[3], "parameter") &&
                      strcmp(argv[3], "parameter-normalized"))) ||
        strlen(argv[4]) >= sizeof(config.source) ||
        (!binding && !solar_os_osc_address_valid(argv[5])) ||
        !osc_subscription_options(argc, argv, &config.interval_ms, &config.delta,
            &config.send_always, &config.edge,&config.layout)) {
        solar_os_shell_io_writeln(io, "osc subscribe <host:port> binding <name> | stream|record|parameter|parameter-normalized <source> <address> [rate=hz] [delta=value] [send=change|always] [edge=rising|falling|both]");
        return;
    }
    config.kind = binding ? SOLAR_OS_OSC_REMOTE_BINDING :
        !strcmp(argv[3], "record") ? SOLAR_OS_OSC_REMOTE_RECORD :
        !strcmp(argv[3], "stream") ? SOLAR_OS_OSC_REMOTE_STREAM :
        !strcmp(argv[3], "parameter") ? SOLAR_OS_OSC_REMOTE_PARAMETER :
        SOLAR_OS_OSC_REMOTE_PARAMETER_NORMALIZED;
    config.tcp = destination.tcp;
    config.port = destination.port;
    strcpy(config.source, argv[4]);
    if (!binding) strcpy(config.address, argv[5]);
    esp_err_t err = solar_os_net_resolve_host(destination.host, config.ip, sizeof(config.ip));
    uint32_t id = 0;
    /* Subscribing requires a receiver job. Start it with the normal defaults
     * only when stopped; an existing job retains its transport and peer. */
    if (err == ESP_OK) {
        solar_os_job_status_t status;
        if (solar_os_jobs_get_by_name("osc", &status) && status.state == SOLAR_OS_JOB_STOPPED) {
            char *job_argv[] = {"osc"};
            err = solar_os_jobs_start(ctx, "osc", 1, job_argv);
        }
    }
    if (err == ESP_OK) err = solar_os_osc_job_subscribe(&config, &id);
    if (err != ESP_OK) {
        solar_os_shell_io_printf(io, "osc subscribe: %s%s\n", solar_os_shell_error_text(err),
            err == ESP_ERR_INVALID_STATE ? "; check the local OSC job status and peer= restriction" : "");
        return;
    }
    /* Leave the binding with the job even if the remote has not yet replied.
     * The bounded wait gives the shell a useful initial status. */
    osc_send_context_t state = {.ctx = ctx, .io = io};
    const uint64_t deadline = solar_os_time_uptime_ms() + 2000U;
    solar_os_osc_remote_info_t info;
    while (solar_os_osc_job_subscription_get(id, &info)) {
        if (info.active || info.last_error != ESP_OK || solar_os_time_uptime_ms() >= deadline) {
            solar_os_shell_io_printf(io, "OSC subscription %" PRIu32 " %s remote-id=%" PRIu32 " error=%s\n",
                id, osc_remote_state(&info), info.remote_id, solar_os_shell_error_text(info.last_error));
            return;
        }
        if (osc_send_cancelled(&state)) {
            (void)solar_os_osc_job_unsubscribe(id);
            solar_os_shell_io_writeln(io, "OSC subscription cancelled");
            return;
        }
        const TickType_t ticks = pdMS_TO_TICKS(10U);
        vTaskDelay(ticks ? ticks : 1);
    }
    solar_os_shell_io_writeln(io, "OSC subscription was removed");
}

static void osc_unsubscribe_command(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *io = solar_os_shell_command_io(ctx);
    size_t id;
    if (argc != 3 || !solar_os_shell_parse_size_arg(argv[2], 1, UINT32_MAX, &id)) {
        solar_os_shell_io_writeln(io, "osc unsubscribe <subscription-id>");
        return;
    }
    const esp_err_t err = solar_os_osc_job_unsubscribe((uint32_t)id);
    if (err != ESP_OK) solar_os_shell_io_printf(io, "osc unsubscribe: %s\n", solar_os_shell_error_text(err));
    else solar_os_shell_io_printf(io, "OSC subscription %u removal requested\n", (unsigned)id);
}
#endif

#undef OSC_REMOTE_INT
#undef OSC_REMOTE_STRING
#undef OSC_REMOTE_FLOAT
