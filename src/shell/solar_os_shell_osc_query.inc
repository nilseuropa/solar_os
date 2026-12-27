#define OSC_QUERY_TIMEOUT_MS 1000U
#define OSC_QUERY_UDP_ATTEMPTS 3U

static esp_err_t osc_query_tcp_read(solar_os_net_session_t *session, uint32_t handle,
                                    uint8_t *buffer, size_t bytes, uint64_t deadline)
{
    size_t offset = 0;
    while (offset < bytes) {
        const uint64_t now = solar_os_time_uptime_ms();
        if (now >= deadline) return offset ? ESP_ERR_INVALID_RESPONSE : ESP_ERR_TIMEOUT;
        solar_os_net_receive_result_t result;
        const esp_err_t err = solar_os_net_session_tcp_receive(session, handle,
            buffer + offset, bytes - offset, (uint32_t)(deadline - now), &result);
        if (err != ESP_OK) return err;
        if (result.timed_out) return offset ? ESP_ERR_INVALID_RESPONSE : ESP_ERR_TIMEOUT;
        if (result.closed || result.data_len == 0U) return ESP_ERR_INVALID_STATE;
        offset += result.data_len;
    }
    return ESP_OK;
}

static esp_err_t osc_query_receive(solar_os_net_session_t *session, uint32_t handle,
                                   const osc_destination_t *destination,
                                   uint8_t *frame, size_t *bytes, uint64_t deadline)
{
    if (destination->tcp) {
        esp_err_t err = osc_query_tcp_read(session, handle, frame,
            SOLAR_OS_OSC_TCP_HEADER_BYTES, deadline);
        if (err != ESP_OK) return err;
        const uint32_t size = osc_read_u32(frame);
        if (!osc_tcp_size_valid(size)) return ESP_ERR_INVALID_RESPONSE;
        *bytes = size;
        err = osc_query_tcp_read(session, handle, frame + SOLAR_OS_OSC_TCP_HEADER_BYTES,
                                 size, solar_os_time_uptime_ms() + OSC_QUERY_TIMEOUT_MS);
        return err == ESP_ERR_TIMEOUT ? ESP_ERR_INVALID_RESPONSE : err;
    }

    const uint64_t now = solar_os_time_uptime_ms();
    if (now >= deadline) return ESP_ERR_TIMEOUT;
    solar_os_net_receive_result_t result;
    const esp_err_t err = solar_os_net_session_udp_receive(session, handle,
        frame + SOLAR_OS_OSC_TCP_HEADER_BYTES, SOLAR_OS_OSC_PACKET_MAX,
        (uint32_t)(deadline - now), &result);
    if (err != ESP_OK) return err;
    if (result.timed_out) return ESP_ERR_TIMEOUT;
    if (result.port != destination->port || strcmp(result.address, destination->ip) != 0)
        return ESP_ERR_NOT_FOUND;
    if (result.truncated) return ESP_ERR_INVALID_SIZE;
    *bytes = result.data_len;
    return ESP_OK;
}

static esp_err_t osc_query_exchange(solar_os_net_session_t *session, uint32_t handle,
                                    const osc_destination_t *destination,
                                    solar_os_osc_query_kind_t kind, int32_t request_id,
                                    int32_t index, const char *name, uint8_t *frame,
                                    solar_os_osc_query_reply_t *reply)
{
    const unsigned attempts = destination->tcp ? 1U : OSC_QUERY_UDP_ATTEMPTS;
    uint8_t *payload = frame + SOLAR_OS_OSC_TCP_HEADER_BYTES;
    for (unsigned attempt = 0; attempt < attempts; ++attempt) {
        size_t bytes;
        esp_err_t err = solar_os_osc_query_request(kind, request_id, index, name,
            payload, SOLAR_OS_OSC_PACKET_MAX, &bytes);
        if (err != ESP_OK) return err;
        err = osc_client_send_packet(session, handle, destination, frame, bytes);
        if (err != ESP_OK) return err;
        const uint64_t deadline = solar_os_time_uptime_ms() + OSC_QUERY_TIMEOUT_MS;
        do {
            err = osc_query_receive(session, handle, destination, frame, &bytes, deadline);
            if (err == ESP_OK)
                err = solar_os_osc_query_reply(kind, request_id, payload, bytes, reply);
        } while (err == ESP_ERR_NOT_FOUND);
        if (err != ESP_ERR_TIMEOUT) return err;
    }
    return ESP_ERR_TIMEOUT;
}

static void osc_query_print_stream(solar_os_shell_io_t *io,
                                   const solar_os_osc_query_arg_t *a, bool detail)
{
    solar_os_shell_io_table_printf(io, "%s  %s %s  %s",
        a[3].string, a[6].string, a[7].string, a[9].string);
    if (a[10].string[0]) solar_os_shell_io_table_printf(io, " %s", a[10].string);
    if (a[14].integer) solar_os_shell_io_table_printf(io, " [%.6g..%.6g]",
        (double)a[15].real, (double)a[16].real);
    solar_os_shell_io_table_writeln(io, "");
    if (!detail) return;
    if (a[11].string[0]) solar_os_shell_io_table_printf(io, "  %s\n", a[11].string);
    solar_os_shell_io_table_printf(io, "  provider=%s device=%s sharing=%s\n",
        a[4].string, a[5].string, a[8].string);
    solar_os_shell_io_table_printf(io, "  owner=%s handles=%" PRId32 "\n",
        a[12].string[0] ? a[12].string : "-", a[13].integer);
    if (a[17].string[0]) solar_os_shell_io_table_printf(io,
        "  audio=%s %" PRId32 "Hz channels=%" PRId32 " bits=%" PRId32 " block=%" PRId32 "\n",
        a[17].string, a[18].integer, a[19].integer, a[20].integer, a[21].integer);
    if (a[22].string[0]) solar_os_shell_io_table_printf(io,
        "  video=%s %" PRId32 "x%" PRId32 " quality=%" PRId32 "\n",
        a[22].string, a[23].integer, a[24].integer, a[25].integer);
}

static void osc_query_print_parameter(solar_os_shell_io_t *io,
                                      const solar_os_osc_query_arg_t *a, bool detail)
{
    solar_os_shell_io_table_printf(io, "%s  %.6g..%.6g %s step=%.6g %s\n",
        a[3].string, (double)a[9].real, (double)a[10].real, a[7].string,
        (double)a[11].real, a[8].string);
    if (detail) solar_os_shell_io_table_printf(io, "  %s (owner=%s name=%s)\n",
        a[6].string, a[4].string, a[5].string);
}

static void osc_query_command(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *io = solar_os_shell_command_io(ctx);
    solar_os_osc_query_kind_t kind;
    if (argc < 4 || argc > 5) {
        solar_os_shell_io_writeln(io, "osc query <host:port> node|streams|parameters|bindings|subscriptions [name] | records <stream>");
        return;
    }
    if (!strcmp(argv[3], "node") && argc == 4) kind = SOLAR_OS_OSC_QUERY_NODE;
    else if (!strcmp(argv[3], "streams")) kind = SOLAR_OS_OSC_QUERY_STREAMS;
    else if (!strcmp(argv[3], "parameters")) kind = SOLAR_OS_OSC_QUERY_PARAMETERS;
    else if (!strcmp(argv[3], "bindings")) kind = SOLAR_OS_OSC_QUERY_BINDINGS;
    else if (!strcmp(argv[3], "subscriptions")) kind = SOLAR_OS_OSC_QUERY_SUBSCRIPTIONS;
    else if (!strcmp(argv[3], "records") && argc==5) kind = SOLAR_OS_OSC_QUERY_RECORDS;
    else {
        solar_os_shell_io_writeln(io, "osc query: expected node, streams, records, parameters, bindings or subscriptions");
        return;
    }
    osc_destination_t destination;
    if (!osc_parse_destination(argv[2], &destination)) {
        solar_os_shell_io_writeln(io, "osc query: invalid destination; expected [tcp://]host:port");
        return;
    }

    solar_os_net_session_t *session = NULL;
    uint32_t handle = 0;
    const char *operation;
    osc_send_context_t state = {.ctx = ctx, .io = io};
    esp_err_t err = osc_open_client("osc-query", &destination, &state, &session, &handle, &operation);
    const char *name = argc == 5 ? argv[4] : NULL;
    uint8_t frame[SOLAR_OS_OSC_TCP_HEADER_BYTES + SOLAR_OS_OSC_PACKET_MAX];
    solar_os_osc_query_reply_t reply;
    if (err == ESP_OK) operation = "request registry";
    for (int32_t index = name && kind!=SOLAR_OS_OSC_QUERY_RECORDS ? -1 : 0, request_id = 1; err == ESP_OK; ++index, ++request_id) {
        err = osc_query_exchange(session, handle, &destination, kind, request_id,
                                 index, name, frame, &reply);
        if (err != ESP_OK) break;
        const solar_os_osc_query_arg_t *a = reply.args;
        if (kind == SOLAR_OS_OSC_QUERY_NODE) {
            solar_os_shell_io_table_printf(io, "%s  query-version=%" PRId32
                " streams=%" PRId32 " parameters=%" PRId32 "\n",
                a[2].string, a[1].integer, a[3].integer, a[4].integer);
            break;
        }
        if (a[1].integer != index || a[2].integer < 0 ||
            (name != NULL && reply.count > 3 && strcmp(a[3].string, name) != 0)) {
            err = ESP_ERR_INVALID_RESPONSE;
            break;
        }
        if (reply.count == 3U) {
            if (name) solar_os_shell_io_writeln(io, "OSC query: entry not found");
            else if (index == 0) solar_os_shell_io_writeln(io, "OSC query: registry is empty");
            break;
        }
        if (kind == SOLAR_OS_OSC_QUERY_STREAMS) osc_query_print_stream(io, a, name != NULL);
        else if (kind == SOLAR_OS_OSC_QUERY_RECORDS) solar_os_shell_io_table_printf(io,"%" PRId32 " %s %s %s\n",a[1].integer,a[4].string,a[5].string,a[6].string);
        else if (kind == SOLAR_OS_OSC_QUERY_PARAMETERS) osc_query_print_parameter(io, a, name != NULL);
        else if (kind == SOLAR_OS_OSC_QUERY_BINDINGS && !strcmp(a[7].string, "receive")) {
            solar_os_shell_io_table_printf(io, "%s  receive %s arg=%" PRId32 " -> %s id=%" PRId32 "\n",
                a[3].string, a[6].string, a[13].integer, a[5].string, a[14].integer);
        } else {
            solar_os_shell_io_table_printf(io, "%s  %s %s -> %s %s %s rate=%.3gHz delta=%.6g send=%s",
                a[3].string, a[4].string, a[5].string, a[6].string, a[7].string, a[8].string,
                a[10].integer > 0 ? 1000.0 / a[10].integer : 0.0,
                (double)a[11].real, a[12].integer ? "always" : "change");
            if (!strcmp(a[8].string, "event")) solar_os_shell_io_table_printf(io, " edge=%s", a[9].string);
            if (kind == SOLAR_OS_OSC_QUERY_BINDINGS)
                solar_os_shell_io_table_printf(io, " arg=%" PRId32 " id=%" PRId32 "\n", a[13].integer, a[14].integer);
            else solar_os_shell_io_table_printf(io, " lease=%" PRId32 "ms sent=%" PRId32 " error=%s\n",
                a[13].integer, a[14].integer, solar_os_shell_error_text(a[15].integer));
        }
        if ((name && kind!=SOLAR_OS_OSC_QUERY_RECORDS) || index >= a[2].integer - 1) break;
    }
    solar_os_net_session_destroy(session);
    if (state.cancelled) solar_os_shell_io_writeln(io, "OSC query cancelled");
    else if (err != ESP_OK) solar_os_shell_io_printf(io, "osc query: %s to %s failed: %s\n",
        operation, argv[2], solar_os_shell_error_text(err));
}
