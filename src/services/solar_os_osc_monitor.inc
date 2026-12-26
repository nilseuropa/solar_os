/* Capture accepted packets before the job overwrites them with query replies.
 * No processing or console I/O takes place on the receive worker. */
#define OSC_MONITOR_DEPTH 16U
static EXT_RAM_BSS_ATTR solar_os_osc_observation_t osc_monitor_queue[OSC_MONITOR_DEPTH];
static bool osc_monitor_active;
static size_t osc_monitor_head, osc_monitor_count;
static uint32_t osc_monitor_dropped;

esp_err_t solar_os_osc_monitor_start(void)
{
    if (osc_ensure_mutex() != ESP_OK) return ESP_ERR_NO_MEM;
    xSemaphoreTake(osc_mutex, portMAX_DELAY);
    const bool busy = osc_monitor_active;
    if (!busy) {
        osc_monitor_active = true;
        osc_monitor_head = osc_monitor_count = osc_monitor_dropped = 0;
    }
    xSemaphoreGive(osc_mutex);
    return busy ? ESP_ERR_INVALID_STATE : ESP_OK;
}

void solar_os_osc_monitor_stop(void)
{
    if (osc_ensure_mutex() != ESP_OK) return;
    xSemaphoreTake(osc_mutex, portMAX_DELAY);
    osc_monitor_active = false;
    osc_monitor_count = 0;
    xSemaphoreGive(osc_mutex);
}

bool solar_os_osc_monitor_read(solar_os_osc_observation_t *observation, uint32_t *dropped)
{
    if (!observation || !dropped || osc_ensure_mutex() != ESP_OK) return false;
    xSemaphoreTake(osc_mutex, portMAX_DELAY);
    const bool ready = osc_monitor_active && osc_monitor_count != 0;
    *dropped = osc_monitor_dropped;
    osc_monitor_dropped = 0;
    if (ready) {
        *observation = osc_monitor_queue[osc_monitor_head];
        osc_monitor_head = (osc_monitor_head + 1U) % OSC_MONITOR_DEPTH;
        --osc_monitor_count;
    }
    xSemaphoreGive(osc_mutex);
    return ready;
}

void solar_os_osc_monitor_packet(const uint8_t *packet, size_t bytes,
    const char *peer, uint16_t port, uint64_t time_ms)
{
    if (!packet || !peer || !bytes || bytes > SOLAR_OS_OSC_PACKET_MAX ||
        osc_ensure_mutex() != ESP_OK) return;
    xSemaphoreTake(osc_mutex, portMAX_DELAY);
    if (osc_monitor_active) {
        if (osc_monitor_count == OSC_MONITOR_DEPTH) {
            osc_monitor_head = (osc_monitor_head + 1U) % OSC_MONITOR_DEPTH;
            --osc_monitor_count;
            ++osc_monitor_dropped;
        }
        solar_os_osc_observation_t *entry =
            &osc_monitor_queue[(osc_monitor_head + osc_monitor_count++) % OSC_MONITOR_DEPTH];
        entry->time_ms = time_ms;
        entry->port = port;
        strlcpy(entry->peer, peer, sizeof(entry->peer));
        entry->bytes = bytes;
        memcpy(entry->packet, packet, bytes);
    }
    xSemaphoreGive(osc_mutex);
}
