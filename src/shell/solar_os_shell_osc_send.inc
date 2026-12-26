typedef struct {
    solar_os_context_t *ctx;
    solar_os_shell_io_t *io;
    bool cancelled;
    bool cleanup;
} osc_send_context_t;

static bool osc_send_cancelled(void *user)
{
    osc_send_context_t *s = user;
    if (s->cleanup) return false;
    if (s->cancelled) return true;
    if (s->ctx->exit_requested || s->ctx->sleep_requested || s->ctx->deep_sleep_requested)
        return s->cancelled = true;
    char chars[16]; size_t count = 0;
    if (solar_os_shell_io_kind(s->io) == SOLAR_OS_SHELL_IO_KIND_PORT) {
        esp_err_t err = solar_os_port_read(&s->io->port, (uint8_t *)chars, sizeof(chars), 0, &count);
        if (err != ESP_OK && err != ESP_ERR_TIMEOUT) return s->cancelled = true;
    } else count = solar_os_input_read_chars(chars, sizeof(chars));
    for (size_t i = 0; i < count; ++i)
        if ((uint8_t)chars[i] == SOLAR_OS_KEY_APP_EXIT || chars[i] == 0x1d || chars[i] == 0x03 || chars[i] == 0x1b)
            return s->cancelled = true;
    return false;
}

typedef struct {
    char host[SOLAR_OS_NET_HOST_MAX];
    char ip[SOLAR_OS_NET_ADDR_MAX];
    uint16_t port;
    bool tcp;
} osc_destination_t;

static bool osc_parse_destination(const char *text, osc_destination_t *destination)
{
    memset(destination, 0, sizeof(*destination));
    if (!strncmp(text, "osc.tcp://", 10)) { destination->tcp = true; text += 10; }
    else if (!strncmp(text, "tcp://", 6)) { destination->tcp = true; text += 6; }
    else if (!strncmp(text, "osc.udp://", 10)) text += 10;
    else if (!strncmp(text, "udp://", 6)) text += 6;

    const char *colon = strrchr(text, ':');
    size_t port;
    if (!colon || colon == text || strchr(text, ':') != colon ||
        (size_t)(colon - text) >= sizeof(destination->host) ||
        !solar_os_shell_parse_size_arg(colon + 1, 1, UINT16_MAX, &port)) return false;
    memcpy(destination->host, text, (size_t)(colon - text));
    destination->port = (uint16_t)port;
    return true;
}

static esp_err_t osc_open_client(const char *owner, osc_destination_t *destination,
                                 osc_send_context_t *state, solar_os_net_session_t **session,
                                 uint32_t *handle, const char **operation)
{
    *operation = "resolve host";
    esp_err_t err = solar_os_net_resolve_host(destination->host, destination->ip, sizeof(destination->ip));
    if (err != ESP_OK) return err;
    *operation = destination->tcp ? "create TCP session" : "create UDP session";
    err = solar_os_net_session_create(owner, osc_send_cancelled, state, session);
    if (err != ESP_OK) return err;
    if (!destination->tcp) {
        *operation = "open UDP socket";
        return solar_os_net_session_udp_open(*session, 0, handle);
    }

    *operation = "connect TCP socket";
    err = solar_os_net_session_tcp_begin(*session, destination->ip, destination->port, true, true, handle);
    const uint64_t deadline = solar_os_time_uptime_ms() + SOLAR_OS_NET_DEFAULT_CONNECT_TIMEOUT_MS;
    while (err == ESP_OK) {
        bool connected;
        err = solar_os_net_session_tcp_poll(*session, *handle, &connected);
        if (err != ESP_OK || connected) break;
        if (solar_os_time_uptime_ms() >= deadline) return ESP_ERR_TIMEOUT;
        const TickType_t ticks = pdMS_TO_TICKS(10U);
        vTaskDelay(ticks ? ticks : 1);
    }
    return err;
}

/* The caller reserves four bytes before each OSC payload for TCP framing. */
static esp_err_t osc_client_send_packet(solar_os_net_session_t *session, uint32_t handle,
                                       const osc_destination_t *destination,
                                       uint8_t *frame, size_t bytes)
{
    if (destination->tcp) {
        osc_write_u32(frame, (uint32_t)bytes);
        return solar_os_net_session_tcp_send(session, handle, frame,
            bytes + SOLAR_OS_OSC_TCP_HEADER_BYTES, 100);
    }
    return solar_os_net_session_udp_send(session, handle, destination->ip, destination->port,
        frame + SOLAR_OS_OSC_TCP_HEADER_BYTES, bytes, 100);
}

static void osc_send_command(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *io = solar_os_shell_command_io(ctx);
    if (argc < 5) {
        solar_os_shell_io_printf(io, "osc send: %s\n", argc < 3 ? "missing destination host:port" :
            argc < 4 ? "missing OSC address" : "at least one value is required");
        solar_os_shell_io_writeln(io, osc_usage); return;
    }
    osc_destination_t destination;
    if (!osc_parse_destination(argv[2], &destination)) {
        solar_os_shell_io_printf(io, "osc send: invalid destination '%s'; expected [tcp://]host:port\n", argv[2]); return;
    }
    float values[SOLAR_OS_OSC_ARGUMENT_MAX]; size_t count = 0;
    unsigned rate = 0; uint64_t duration_ms = 0;
    for (int i = 4; i < argc; ++i) {
        if (!strcmp(argv[i], "--rate")) {
            size_t parsed;
            if (rate || i + 1 >= argc) { solar_os_shell_io_writeln(io, "osc send: --rate requires one integer from 1 to 100 Hz"); return; }
            if (!solar_os_shell_parse_size_arg(argv[++i], 1, 100, &parsed)) {
                solar_os_shell_io_printf(io, "osc send: invalid rate '%s'; expected an integer from 1 to 100 Hz\n", argv[i]); return;
            }
            rate = (unsigned)parsed; continue;
        }
        if (!strcmp(argv[i], "--duration")) {
            if (duration_ms || i + 1 >= argc) { solar_os_shell_io_writeln(io, "osc send: --duration requires one value in seconds"); return; }
            char *end; errno = 0; double seconds = strtod(argv[++i], &end);
            if (errno || end == argv[i] || *end || !isfinite(seconds) || seconds < .001 || seconds > 86400) {
                solar_os_shell_io_printf(io, "osc send: invalid duration '%s'; expected 0.001..86400 seconds\n", argv[i]); return;
            }
            duration_ms = (uint64_t)(seconds * 1000 + .5); continue;
        }
        if (!strncmp(argv[i], "--", 2)) { solar_os_shell_io_printf(io, "osc send: unknown option '%s'\n", argv[i]); return; }
        if (count == SOLAR_OS_OSC_ARGUMENT_MAX) {
            solar_os_shell_io_printf(io, "osc send: at most %u values per message\n", (unsigned)SOLAR_OS_OSC_ARGUMENT_MAX); return;
        }
        if (!osc_parse_float(argv[i], &values[count])) {
            solar_os_shell_io_printf(io, "osc send: invalid value %u '%s'; expected a finite float32 number\n", (unsigned)count + 1, argv[i]); return;
        }
        ++count;
    }
    if (!count) { solar_os_shell_io_writeln(io, "osc send: at least one value is required"); return; }
    if (duration_ms && !rate) { solar_os_shell_io_writeln(io, "osc send: --duration requires --rate"); return; }
    uint8_t frame[SOLAR_OS_OSC_TCP_HEADER_BYTES + SOLAR_OS_OSC_PACKET_MAX]; size_t bytes = 0;
    esp_err_t err = solar_os_osc_encode_floats(argv[3], values, count,
        frame + SOLAR_OS_OSC_TCP_HEADER_BYTES, SOLAR_OS_OSC_PACKET_MAX, &bytes);
    if (err != ESP_OK) {
        solar_os_shell_io_printf(io, "osc send: invalid address '%s'; expected an exact OSC address starting with /\n", argv[3]); return;
    }
    const char *operation;
    solar_os_net_session_t *session = NULL; uint32_t handle = 0; uint64_t sent = 0;
    osc_send_context_t state = {.ctx=ctx, .io=io};
    err = osc_open_client("osc-send", &destination, &state, &session, &handle, &operation);
    if (err == ESP_OK && rate)
        solar_os_shell_io_printf(io, "Publishing OSC %s to %s at %u Hz; Ctrl+C stops\n", argv[3], argv[2], rate);
    uint64_t started = solar_os_time_uptime_ms();
    if (err == ESP_OK) operation = destination.tcp ? "send TCP message" : "send UDP message";
    while (err == ESP_OK && !osc_send_cancelled(&state)) {
        if (duration_ms && solar_os_time_uptime_ms() - started >= duration_ms) break;
        err = osc_client_send_packet(session, handle, &destination, frame, bytes);
        if (err != ESP_OK) break;
        ++sent;
        if (!rate) break;
        uint64_t elapsed = solar_os_time_uptime_ms() - started;
        /* Match stream write: skip missed periods instead of sending a burst. */
        uint64_t due = started + (((elapsed * rate / 1000 + 1) * 1000 + rate - 1) / rate);
        if (duration_ms && due > started + duration_ms) due = started + duration_ms;
        uint64_t current;
        while ((current = solar_os_time_uptime_ms()) < due && !osc_send_cancelled(&state)) {
            uint32_t chunk = due - current > 10 ? 10 : (uint32_t)(due - current);
            TickType_t ticks = pdMS_TO_TICKS(chunk); vTaskDelay(ticks ? ticks : 1);
        }
    }
    solar_os_net_session_destroy(session);
    if (err != ESP_OK && !state.cancelled)
        solar_os_shell_io_printf(io, "osc send: %s to %s failed: %s\n", operation, argv[2], solar_os_shell_error_text(err));
    else solar_os_shell_io_printf(io, "OSC sent %llu message%s to %s%s\n",
        (unsigned long long)sent, sent == 1 ? "" : "s", argv[2], state.cancelled ? "; cancelled" : "");
}
