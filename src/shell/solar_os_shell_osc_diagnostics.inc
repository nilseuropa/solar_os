/* Message visitor for the supported OSC argument types and nested bundles.
 * Diagnostics run on the shell task and never consume the job's input. */
typedef void (*osc_message_visitor_t)(void *user, const char *address, const char *types,
                                      const solar_os_osc_query_reply_t *message);

static void osc_visit_packet(const uint8_t *packet, size_t bytes, unsigned depth,
                             osc_message_visitor_t visit, void *user)
{
    if (bytes >= 16U && !memcmp(packet, "#bundle\0", 8U)) {
        if (depth >= SOLAR_OS_OSC_BUNDLE_DEPTH_MAX) return;
        for (size_t offset = 16U; offset + 4U <= bytes;) {
            const size_t size = osc_read_u32(packet + offset);
            offset += 4U;
            if (!size || size > bytes - offset || size % 4U) return;
            osc_visit_packet(packet + offset, size, depth + 1U, visit, user);
            offset += size;
        }
        return;
    }
    const char *address, *types;
    solar_os_osc_query_reply_t message;
    const esp_err_t err = solar_os_osc_message_decode(packet, bytes, &address, &types, &message);
    if (err == ESP_OK || err == ESP_ERR_NOT_SUPPORTED)
        visit(user, address, types, &message);
}

#define OSC_HZ_WINDOW_MAX 10U
typedef struct {
    uint64_t second;
    unsigned count, intervals;
    double sum, squares, minimum, maximum;
} osc_hz_bucket_t;

typedef struct {
    solar_os_shell_io_t *io;
    const char *filter;
    bool hz;
    unsigned window;
    const solar_os_osc_observation_t *observation;
    osc_hz_bucket_t buckets[OSC_HZ_WINDOW_MAX + 1U];
    bool has_previous;
    uint64_t previous_ms;
} osc_diagnostic_t;

static void osc_print_string(solar_os_shell_io_t *io, const char *s)
{
    /* A message string is untrusted terminal data. Render control bytes visibly. */
    char safe[SOLAR_OS_OSC_PACKET_MAX];
    size_t i = 0;
    for (; s[i] && i + 1U < sizeof(safe); ++i) {
        const unsigned char ch = (unsigned char)s[i];
        safe[i] = ch < 0x20U || ch >= 0x7fU ? '?' : (char)ch;
    }
    safe[i] = 0;
    solar_os_shell_io_printf(io, " \"%s\"", safe);
}

static void osc_print_message(solar_os_shell_io_t *io, const char *peer, uint16_t port,
                              const char *address, const char *types,
                              const solar_os_osc_query_reply_t *message)
{
    solar_os_shell_io_printf(io, "%s:%u  %s  %s", peer, (unsigned)port, address, types);
    if (message->count == 0 && types[1] != '\0')
        solar_os_shell_io_printf(io, " [unsupported arguments]");
    for (size_t i = 0; i < message->count; ++i) {
        const solar_os_osc_query_arg_t *a = &message->args[i];
        switch (a->type) {
        case 's': osc_print_string(io, a->string); break;
        case 'f': solar_os_shell_io_printf(io, " %.6g", (double)a->real); break;
        case 'i': solar_os_shell_io_printf(io, " %" PRId32, a->integer); break;
        case 'h': solar_os_shell_io_printf(io, " %" PRId64, a->integer64); break;
        case 'T': solar_os_shell_io_printf(io, " true"); break;
        case 'F': solar_os_shell_io_printf(io, " false"); break;
        }
    }
    solar_os_shell_io_writeln(io, "");
}

static void osc_diagnostic_message(void *user, const char *address, const char *types,
                                   const solar_os_osc_query_reply_t *message)
{
    osc_diagnostic_t *diag = user;
    if (diag->filter && strcmp(diag->filter, address)) return;
    const solar_os_osc_observation_t *obs = diag->observation;
    if (!diag->hz) {
        osc_print_message(diag->io, obs->peer, obs->port, address, types, message);
        return;
    }
    const uint64_t second = obs->time_ms / 1000U;
    osc_hz_bucket_t *b = &diag->buckets[second % (OSC_HZ_WINDOW_MAX + 1U)];
    if (b->second != second) *b = (osc_hz_bucket_t){.second = second};
    ++b->count;
    if (diag->has_previous && obs->time_ms >= diag->previous_ms) {
        const double interval = (double)(obs->time_ms - diag->previous_ms);
        if (!b->intervals || interval < b->minimum) b->minimum = interval;
        if (!b->intervals || interval > b->maximum) b->maximum = interval;
        ++b->intervals;
        b->sum += interval;
        b->squares += interval * interval;
    }
    diag->has_previous = true;
    diag->previous_ms = obs->time_ms;
}

static void osc_hz_report(osc_diagnostic_t *diag, uint64_t now_ms, uint64_t started_ms)
{
    const uint64_t second = now_ms / 1000U;
    osc_hz_bucket_t total = {0};
    for (size_t i = 0; i < OSC_HZ_WINDOW_MAX + 1U; ++i) {
        const osc_hz_bucket_t *b = &diag->buckets[i];
        if (!b->count || b->second >= second || second - b->second > diag->window) continue;
        total.count += b->count;
        if (!b->intervals) continue;
        if (!total.intervals || b->minimum < total.minimum) total.minimum = b->minimum;
        if (!total.intervals || b->maximum > total.maximum) total.maximum = b->maximum;
        total.intervals += b->intervals;
        total.sum += b->sum;
        total.squares += b->squares;
    }
    const uint64_t end = second * 1000U;
    double duration = end > started_ms ? (end - started_ms) / 1000.0 : 0.0;
    if (duration > diag->window) duration = diag->window;
    solar_os_shell_io_printf(diag->io, "%s rate: %.2f Hz (%u messages)",
        diag->filter, duration > 0 ? total.count / duration : 0.0, total.count);
    if (total.intervals) {
        const double mean = total.sum / total.intervals;
        const double variance = fmax(0.0, total.squares / total.intervals - mean * mean);
        solar_os_shell_io_printf(diag->io, " min: %.1f ms max: %.1f ms jitter: %.1f ms",
            total.minimum, total.maximum, sqrt(variance));
    }
    solar_os_shell_io_writeln(diag->io, "");
}

static void osc_diagnostics_command(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *io = solar_os_shell_command_io(ctx);
    osc_diagnostic_t diag = {.io = io, .hz = !strcmp(argv[1], "hz"), .window = 5U};
    if (argc > 2) diag.filter = argv[2];
    size_t window = 5U;
    if ((diag.hz && (argc < 3 || argc > 4)) || (!diag.hz && argc > 3) ||
        (diag.filter && !solar_os_osc_address_valid(diag.filter)) ||
        (argc == 4 && (strncmp(argv[3], "window=", 7) ||
        !solar_os_shell_parse_size_arg(argv[3] + 7, 1, OSC_HZ_WINDOW_MAX, &window)))) {
        solar_os_shell_io_writeln(io, "osc monitor [address] | osc hz <address> [window=1..10]");
        return;
    }
    diag.window = (unsigned)window;
    if (solar_os_osc_monitor_start() != ESP_OK) {
        solar_os_shell_io_writeln(io, "osc: a diagnostic session is already active");
        return;
    }
    solar_os_shell_io_writeln(io, "Observing incoming OSC traffic; Ctrl+C stops");
    osc_send_context_t state = {.ctx = ctx, .io = io};
    const uint64_t started = solar_os_time_uptime_ms();
    uint64_t reported = started / 1000U;
    while (!osc_send_cancelled(&state)) {
        solar_os_osc_observation_t observation;
        uint32_t dropped;
        const bool ready = solar_os_osc_monitor_read(&observation, &dropped);
        if (dropped) {
            solar_os_shell_io_printf(io, "osc: %u diagnostic packets dropped\n", (unsigned)dropped);
            diag.has_previous = false;
        }
        if (ready) {
            diag.observation = &observation;
            osc_visit_packet(observation.packet, observation.bytes, 0, osc_diagnostic_message, &diag);
        }
        const uint64_t now = solar_os_time_uptime_ms();
        if (diag.hz && !ready && now / 1000U > reported) {
            osc_hz_report(&diag, now, started);
            reported = now / 1000U;
        }
        if (!ready) {
            const TickType_t ticks = pdMS_TO_TICKS(10U);
            vTaskDelay(ticks ? ticks : 1);
        }
    }
    solar_os_osc_monitor_stop();
}
