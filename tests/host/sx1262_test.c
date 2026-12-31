#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <freertos/semphr.h>

static SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    static StaticSemaphore_t mutex;
    return xSemaphoreCreateMutexStatic(&mutex);
}

#include "../../src/drivers/sx1262.c"

static int64_t now_us;
static int64_t sleep_us;
static bool asleep, stuck_busy, fail_wake;
static bool retained;
static unsigned transfers, wakes;
static uint8_t opcodes[1024];
static uint8_t rx_gain = 0x94;
static uint8_t lora_sync[2];
static bool fail_gain;
static uint8_t gfsk_bw;
static uint8_t lora_ldro = 0xff;
static uint8_t lora_sf, lora_length, standby_mode;
static bool fail_packet_params;
static bool fail_tx_abort;
static uint8_t fail_opcode;
static int regulator = -1;
static bool antenna_tx, fail_antenna;
static unsigned antenna_calls;
static bool uses_rx_enable, rx_enabled, fail_rx_enable;
static unsigned tcxo_commands;
static uint16_t irq_flags = SX1262_IRQ_TX_DONE, irq_mask, dio1_mask, before_clear, during_read;
static bool fail_irq_mask;
static bool fail_irq;
static uint16_t at_standby;
static uint32_t fifo_delay_us;
static unsigned tx_commands;
static uint16_t lora_preamble;
static bool fail_tx, drop_tx_done;
static bool fail_tx_clear, fail_tx_standby;
static int64_t extra_delay_us;

static esp_err_t set_antenna(void *ctx, bool tx)
{
    assert(ctx == &antenna_tx);
    antenna_calls++;
    if (fail_antenna) return ESP_FAIL;
    antenna_tx = tx;
    return ESP_OK;
}

static esp_err_t set_rx_enable(void *ctx, bool enabled)
{
    assert(ctx == &rx_enabled);
    if (enabled && fail_rx_enable) return ESP_FAIL;
    rx_enabled = enabled;
    return ESP_OK;
}

int64_t esp_timer_get_time(void) { return now_us; }
void esp_rom_delay_us(uint32_t us) { now_us += us; }
void vTaskDelay(TickType_t ticks)
{
    now_us += (int64_t)ticks * 1000 + extra_delay_us;
    extra_delay_us = 0;
}
int gpio_get_level(gpio_num_t pin) { assert(pin == 13); return asleep || stuck_busy; }
esp_err_t gpio_config(const gpio_config_t *config) { (void)config; return ESP_OK; }
esp_err_t gpio_set_level(gpio_num_t pin, uint32_t level)
{ (void)pin; (void)level; return ESP_OK; }

esp_err_t solar_os_bus_spi_transfer(const char *name, int cs, uint8_t mode,
    uint32_t hz, const uint8_t *tx, uint8_t *rx, size_t len)
{
    assert(strcmp(name, "spi0") == 0 && cs == 9 && mode == 0 && hz != 0);
    assert(transfers < sizeof(opcodes));
    opcodes[transfers++] = tx[0];
    if (rx != NULL) memset(rx, 0, len);
    if (tx[0] == SX1262_OP_GET_STATUS && (asleep || fail_wake)) {
        wakes++;
        assert(now_us - sleep_us >= 500);
        if (fail_wake) return ESP_FAIL;
        asleep = false;
        /* SDO is undefined during wake; the driver must ignore this byte. */
        if (rx != NULL) memset(rx, 0xff, len);
        return ESP_OK;
    }
    assert(!asleep && !stuck_busy);
    if (tx[0] == SX1262_OP_SET_DIO3_AS_TCXO_CTRL) tcxo_commands++;
    if (tx[0] == SX1262_OP_SET_MODULATION_PARAMS && len == 9) gfsk_bw = tx[5];
    if (tx[0] == SX1262_OP_SET_STANDBY) {
        if (fail_tx_abort || (fail_tx_standby && tx[1] == SX1262_STANDBY_RC)) return ESP_FAIL;
        standby_mode = tx[1];
        irq_flags |= at_standby;
        at_standby = 0;
    }
    if (tx[0] == SX1262_OP_SET_MODULATION_PARAMS && len == 5) {
        lora_sf = tx[1];
        lora_ldro = tx[4];
    }
    if (tx[0] == SX1262_OP_SET_PACKET_PARAMS && len == 7) {
        if (fail_packet_params) return ESP_FAIL;
        lora_preamble = (tx[1] << 8) | tx[2];
        lora_length = tx[4];
    }
    if (tx[0] == SX1262_OP_WRITE_BUFFER) now_us += fifo_delay_us;
    if (tx[0] == SX1262_OP_SET_REGULATOR_MODE) { assert(len == 2); regulator = tx[1]; }
    if (tx[0] == SX1262_OP_GET_RSSI_INST) {
        assert(len == 3 && tx[1] == 0 && tx[2] == 0);
        rx[1] = 0x24; /* Status is not RSSI. */
        rx[2] = 201;
    }
    if (tx[0] == SX1262_OP_WRITE_REGISTER && tx[1] == 0x08 && tx[2] == 0xac) {
        assert(len == 4);
        if (fail_gain) return ESP_FAIL;
        rx_gain = tx[3];
    }
    if (tx[0] == SX1262_OP_WRITE_REGISTER && tx[1] == 0x07 && (tx[2] == 0x40 || tx[2] == 0x41)) {
        assert(len == 4);
        lora_sync[tx[2] - 0x40] = tx[3];
    }
    if (tx[0] == SX1262_OP_SET_RX) {
        assert(rx_gain == 0x94 || rx_gain == 0x96);
        assert(!antenna_tx);
        assert(!uses_rx_enable || rx_enabled);
    }
    if (fail_opcode && tx[0] == fail_opcode) return ESP_FAIL;
    if (tx[0] == SX1262_OP_SET_SLEEP) {
        assert(len == 2);
        retained = (tx[1] & 0x04U) != 0U;
        asleep = true;
        rx_gain = 0x94; /* Gain is not in the default warm-sleep retention list. */
        sleep_us = now_us;
    }
    if (tx[0] == SX1262_OP_SET_DIO_IRQ_PARAMS) {
        irq_mask = (tx[1] << 8) | tx[2];
        dio1_mask = (tx[3] << 8) | tx[4];
        if (fail_irq_mask) return ESP_FAIL;
    }
    if (tx[0] == SX1262_OP_SET_TX) {
        assert(!rx_enabled);
        tx_commands++;
        if (fail_tx) return ESP_FAIL;
        irq_flags = drop_tx_done ? 0 : SX1262_IRQ_TX_DONE;
    }
    if (tx[0] == SX1262_OP_GET_IRQ_STATUS) {
        assert(len == 4);
        if (fail_irq) return ESP_FAIL;
        rx[2] = irq_flags >> 8;
        rx[3] = fail_tx_abort ? 0 : irq_flags;
    }
    if (tx[0] == SX1262_OP_CLEAR_IRQ_STATUS) {
        if (fail_tx_clear && (irq_flags & SX1262_IRQ_TX_DONE)) return ESP_FAIL;
        irq_flags |= before_clear;
        before_clear = 0;
        irq_flags &= ~((tx[1] << 8) | tx[2]);
    }
    if (tx[0] == SX1262_OP_GET_RX_BUFFER_STATUS) rx[2] = 1;
    if (tx[0] == SX1262_OP_READ_BUFFER) {
        rx[3] = 0x42;
        irq_flags |= during_read;
        during_read = 0;
    }
    return ESP_OK;
}

static void sleep_radio(sx1262_t *dev)
{
    assert(sx1262_set_state(dev, SOLAR_OS_RADIO_STATE_SLEEP) == ESP_OK);
    assert(asleep && dev->state == SOLAR_OS_RADIO_STATE_SLEEP);
}

static void test_activity(sx1262_t *dev)
{
    solar_os_radio_packet_t packet;
    solar_os_radio_activity_t a;
    const uint16_t starts = SX1262_IRQ_PREAMBLE_DETECTED | SX1262_IRQ_HEADER_VALID;
    const uint16_t normal = SX1262_IRQ_TX_DONE | SX1262_IRQ_RX_DONE | SX1262_IRQ_TIMEOUT |
        SX1262_IRQ_CRC_ERR | SX1262_IRQ_HEADER_ERR;
    assert(irq_mask == normal && dio1_mask == normal);
    /* Opting in while already listening must preserve pending RX. */
    irq_flags = SX1262_IRQ_RX_DONE;
    assert(sx1262_receive_activity(dev, 1, &packet, &a) == ESP_OK && packet.crc_ok);
    assert(a.state == SOLAR_OS_RADIO_ACTIVITY_UNKNOWN && a.lost && !a.packet_sequence);
    assert(irq_mask == (normal | starts) && dio1_mask == normal);
    assert(sx1262_set_state(dev, SOLAR_OS_RADIO_STATE_STANDBY) == ESP_OK);
    assert(sx1262_receive_activity(dev, 1, &packet, &a) == ESP_ERR_TIMEOUT);
    assert(a.state == SOLAR_OS_RADIO_ACTIVITY_CLEAR && a.sequence && !a.lost);
    const uint32_t clear = a.sequence;
    irq_flags = SX1262_IRQ_PREAMBLE_DETECTED;
    now_us += 1000;
    assert(sx1262_receive_activity(dev, 1, &packet, &a) == ESP_ERR_TIMEOUT);
    assert(a.state == SOLAR_OS_RADIO_ACTIVITY_BUSY && a.sequence != clear && !a.lost);
    const uint32_t interval = a.sequence;
    const int64_t since = a.since_us;
    irq_flags = SX1262_IRQ_HEADER_VALID;
    now_us += 1000;
    assert(sx1262_receive_activity(dev, 1, &packet, &a) == ESP_ERR_TIMEOUT);
    assert(a.sequence == interval && a.since_us == since && !a.packet_sequence);
    irq_flags = SX1262_IRQ_RX_DONE;
    assert(sx1262_receive_activity(dev, 1, &packet, &a) == ESP_OK);
    assert(packet.crc_ok && packet.len == 1 && packet.data[0] == 0x42);
    assert(a.packet_sequence == interval && a.sequence != interval && !a.lost);
    assert(a.state == SOLAR_OS_RADIO_ACTIVITY_CLEAR && a.since_us == now_us);
    assert(sx1262_receive_activity(dev, 1, &packet, &a) == ESP_ERR_TIMEOUT);
    assert(!packet.len && !a.packet_sequence);

    /* A second preamble 8 ms after completion, with no intervening poll. */
    irq_flags = starts;
    assert(sx1262_receive_activity(dev, 1, &packet, &a) == ESP_ERR_TIMEOUT);
    irq_flags = SX1262_IRQ_RX_DONE;
    now_us += 8000;
    irq_flags |= SX1262_IRQ_PREAMBLE_DETECTED;
    assert(sx1262_receive_activity(dev, 1, &packet, &a) == ESP_OK);
    assert(a.lost && !a.packet_sequence && a.state == SOLAR_OS_RADIO_ACTIVITY_UNKNOWN);
    assert(sx1262_receive_activity(dev, 1, &packet, &a) == ESP_ERR_TIMEOUT);
    assert(a.lost && a.state == SOLAR_OS_RADIO_ACTIVITY_UNKNOWN);

    irq_flags = starts;
    assert(sx1262_receive_activity(dev, 1, &packet, &a) == ESP_ERR_TIMEOUT);
    irq_flags = SX1262_IRQ_RX_DONE | SX1262_IRQ_CRC_ERR;
    assert(sx1262_receive_activity(dev, 1, &packet, &a) == ESP_OK);
    assert(!packet.crc_ok && !a.packet_sequence);

    irq_flags = starts;
    assert(sx1262_receive_activity(dev, 1, &packet, &a) == ESP_ERR_TIMEOUT);
    fail_irq = true;
    assert(sx1262_receive_activity(dev, 1, &packet, &a) == ESP_FAIL);
    fail_irq = false;
    assert(sx1262_receive_activity(dev, 2, &packet, &a) == ESP_ERR_TIMEOUT);
    assert(a.lost && a.state == SOLAR_OS_RADIO_ACTIVITY_UNKNOWN);
    uint32_t settle, old = a.sequence;
    assert(sx1262_tune_rx(dev, dev->config.frequency_hz, &settle) == ESP_OK);
    assert(sx1262_receive_activity(dev, 2, &packet, &a) == ESP_ERR_TIMEOUT);
    assert(a.sequence != old && a.state == SOLAR_OS_RADIO_ACTIVITY_CLEAR);

    stuck_busy = true;
    assert(sx1262_tune_rx(dev, dev->config.frequency_hz, &settle) == ESP_ERR_TIMEOUT);
    stuck_busy = false;
    assert(sx1262_receive_activity(dev, 2, &packet, &a) == ESP_ERR_TIMEOUT);
    assert(a.lost && a.state == SOLAR_OS_RADIO_ACTIVITY_UNKNOWN);

    irq_flags = starts;
    assert(sx1262_receive_activity(dev, 2, &packet, &a) == ESP_ERR_TIMEOUT);
    irq_flags = SX1262_IRQ_RX_DONE;
    during_read = starts | SX1262_IRQ_RX_DONE;
    assert(sx1262_receive_activity(dev, 2, &packet, &a) == ESP_ERR_TIMEOUT);
    assert(a.lost && !a.packet_sequence && !packet.len);
    assert(sx1262_receive_activity(dev, 2, &packet, &a) == ESP_OK);
    assert(a.lost && !a.packet_sequence && packet.len == 1);
    assert(sx1262_receive_activity(dev, 2, &packet, &a) == ESP_ERR_TIMEOUT);

    /* A ends and B starts between reading and clearing A's start flags.
     * The next poll can be either during B or after B replaced A. */
    for (int late = 0; late <= 1; late++) {
        irq_flags = starts;
        before_clear = SX1262_IRQ_RX_DONE | SX1262_IRQ_PREAMBLE_DETECTED;
        assert(sx1262_receive_activity(dev, 2, &packet, &a) == ESP_ERR_TIMEOUT);
        assert(a.lost && a.state == SOLAR_OS_RADIO_ACTIVITY_UNKNOWN);
        if (late) irq_flags |= SX1262_IRQ_HEADER_VALID | SX1262_IRQ_RX_DONE;
        assert(sx1262_receive_activity(dev, 2, &packet, &a) == ESP_OK && packet.crc_ok);
        assert(a.lost && !a.packet_sequence && a.state == SOLAR_OS_RADIO_ACTIVITY_UNKNOWN);
    }

    /* B replaces A before A's RX_DONE is cleared. B's CRC error survives. */
    irq_flags = starts;
    assert(sx1262_receive_activity(dev, 2, &packet, &a) == ESP_ERR_TIMEOUT);
    irq_flags = SX1262_IRQ_RX_DONE;
    before_clear = starts | SX1262_IRQ_RX_DONE | SX1262_IRQ_CRC_ERR;
    assert(sx1262_receive_activity(dev, 2, &packet, &a) == ESP_ERR_TIMEOUT);
    assert(a.lost && !a.packet_sequence && !packet.len && !packet.crc_ok);
    assert(sx1262_receive_activity(dev, 2, &packet, &a) == ESP_ERR_TIMEOUT && !packet.len);

    /* A failed transfer may already have changed the mask on the radio. */
    fail_irq_mask = true;
    assert(sx1262_receive(dev, &packet, 0) == ESP_FAIL);
    fail_irq_mask = false;
    assert(sx1262_set_state(dev, SOLAR_OS_RADIO_STATE_STANDBY) == ESP_OK);
    assert(sx1262_receive_activity(dev, 3, &packet, &a) == ESP_ERR_TIMEOUT);
    assert(irq_mask == (normal | starts) && a.state == SOLAR_OS_RADIO_ACTIVITY_CLEAR);

    /* A legacy client can immediately take over and consume pending RX. */
    irq_flags = SX1262_IRQ_RX_DONE;
    assert(sx1262_receive(dev, &packet, 0) == ESP_OK && packet.crc_ok);
    assert(irq_mask == normal && dio1_mask == normal);
    fail_irq_mask = true;
    assert(sx1262_receive_activity(dev, 3, &packet, &a) == ESP_FAIL);
    fail_irq_mask = false;
    assert(sx1262_receive(dev, &packet, 0) == ESP_ERR_TIMEOUT && irq_mask == normal);
    const unsigned before = transfers;
    assert(sx1262_receive(dev, &packet, 0) == ESP_ERR_TIMEOUT);
    assert(transfers == before + 1 && opcodes[before] == SX1262_OP_GET_IRQ_STATUS);
}

static void test_guarded_send(sx1262_t *dev)
{
    const solar_os_radio_packet_t tx = {.len = 1, .data = {0x21}};
    solar_os_radio_packet_t rx;
    solar_os_radio_activity_t a;
    solar_os_radio_tx_outcome_t outcome = SOLAR_OS_RADIO_TX_DONE;
    const unsigned before = tx_commands;
    solar_os_radio_config_t config = dev->config;
    config.preamble_len = 0;
    assert(sx1262_configure(dev, &config) == ESP_OK && lora_preamble == 8);
    assert(sx1262_receive_activity(dev, 3, &rx, &a) == ESP_ERR_TIMEOUT);
    assert(a.state == SOLAR_OS_RADIO_ACTIVITY_CLEAR);
    solar_os_radio_tx_guard_t guard = {.latest_start_us = now_us, .clear_sequence = a.sequence, .timeout_ms = 8};
    assert(sx1262_send_guarded(dev, 3, &tx, &guard, &outcome) == ESP_ERR_TIMEOUT);
    assert(outcome == SOLAR_OS_RADIO_TX_NOT_STARTED);
    guard.latest_start_us = now_us + 1000;
    assert(sx1262_send_guarded(dev, 4, &tx, &guard, &outcome) == ESP_ERR_INVALID_STATE);

    /* A new preamble and a pending packet both belong to the receiver. */
    irq_flags = SX1262_IRQ_PREAMBLE_DETECTED;
    assert(sx1262_send_guarded(dev, 3, &tx, &guard, &outcome) == ESP_ERR_INVALID_STATE);
    assert(sx1262_receive_activity(dev, 3, &rx, &a) == ESP_ERR_TIMEOUT && a.state == SOLAR_OS_RADIO_ACTIVITY_BUSY);
    irq_flags = SX1262_IRQ_RX_DONE;
    assert(sx1262_receive_activity(dev, 3, &rx, &a) == ESP_OK && a.state == SOLAR_OS_RADIO_ACTIVITY_CLEAR);
    assert(sx1262_send_guarded(dev, 3, &tx, &guard, &outcome) == ESP_ERR_INVALID_STATE);
    guard.clear_sequence = a.sequence;
    at_standby = SX1262_IRQ_RX_DONE;
    assert(sx1262_send_guarded(dev, 3, &tx, &guard, &outcome) == ESP_ERR_INVALID_STATE);
    assert(outcome == SOLAR_OS_RADIO_TX_NOT_STARTED && irq_flags == SX1262_IRQ_RX_DONE);
    assert(sx1262_receive_activity(dev, 3, &rx, &a) == ESP_OK && rx.len == 1 && rx.data[0] == 0x42);
    assert(a.lost && !a.packet_sequence);
    const uint32_t interrupted = a.sequence;
    assert(sx1262_receive_activity(dev, 3, &rx, &a) == ESP_ERR_TIMEOUT && !rx.len);
    assert(a.state == SOLAR_OS_RADIO_ACTIVITY_CLEAR && !a.lost && a.sequence != interrupted);

    /* A preamble cut short by standby cannot establish quiet. */
    guard.clear_sequence = a.sequence;
    at_standby = SX1262_IRQ_PREAMBLE_DETECTED;
    assert(sx1262_send_guarded(dev, 3, &tx, &guard, &outcome) == ESP_ERR_INVALID_STATE);
    assert(sx1262_receive_activity(dev, 3, &rx, &a) == ESP_ERR_TIMEOUT);
    assert(a.lost && a.state == SOLAR_OS_RADIO_ACTIVITY_UNKNOWN);
    assert(!dev->check_pending_rx);
    assert(sx1262_set_state(dev, SOLAR_OS_RADIO_STATE_STANDBY) == ESP_OK);
    assert(sx1262_receive_activity(dev, 3, &rx, &a) == ESP_ERR_TIMEOUT);

    /* The FIFO write takes longer than the time left to submit SetTx. */
    guard.clear_sequence = a.sequence;
    fifo_delay_us = 7000;
    assert(sx1262_send_guarded(dev, 3, &tx, &guard, &outcome) == ESP_ERR_TIMEOUT);
    assert(outcome == SOLAR_OS_RADIO_TX_NOT_STARTED && tx_commands == before);
    fifo_delay_us = 0;
    assert(sx1262_receive_activity(dev, 3, &rx, &a) == ESP_ERR_TIMEOUT && rx_enabled);
    assert(lora_length == dev->config.payload_length);

    /* A failed transfer or missing completion cannot rule out transmission. */
    guard.clear_sequence = a.sequence;
    guard.latest_start_us = now_us + 1000;
    fail_tx = true;
    assert(sx1262_send_guarded(dev, 3, &tx, &guard, &outcome) == ESP_FAIL);
    assert(outcome == SOLAR_OS_RADIO_TX_UNCERTAIN && tx_commands == before + 1);
    fail_tx = false;
    assert(sx1262_receive_activity(dev, 3, &rx, &a) == ESP_ERR_TIMEOUT && rx_enabled);
    guard.clear_sequence = a.sequence;
    drop_tx_done = true;
    const int64_t start = now_us;
    assert(sx1262_send_guarded(dev, 3, &tx, &guard, &outcome) == ESP_ERR_TIMEOUT);
    assert(outcome == SOLAR_OS_RADIO_TX_UNCERTAIN && tx_commands == before + 2 && now_us - start == 8000);
    drop_tx_done = false;
    assert(sx1262_receive_activity(dev, 3, &rx, &a) == ESP_ERR_TIMEOUT && rx_enabled);
    guard.clear_sequence = a.sequence;
    guard.latest_start_us = now_us + 1;
    assert(sx1262_send_guarded(dev, 3, &tx, &guard, &outcome) == ESP_OK);
    assert(outcome == SOLAR_OS_RADIO_TX_DONE && tx_commands == before + 3);
    assert(lora_preamble == 8);
    assert(sx1262_receive_activity(dev, 3, &rx, &a) == ESP_ERR_TIMEOUT && rx_enabled);

    /* A cleanup failure must not make a completed packet look unsent. */
    for (unsigned i = 0; i < 2; i++) {
        guard.clear_sequence = a.sequence;
        guard.latest_start_us = now_us + 1000;
        fail_tx_clear = i == 0;
        fail_tx_standby = i == 1;
        assert(sx1262_send_guarded(dev, 3, &tx, &guard, &outcome) == ESP_FAIL);
        assert(outcome == SOLAR_OS_RADIO_TX_DONE && tx_commands == before + 4 + i);
        assert(dev->state == (fail_tx_standby ? SOLAR_OS_RADIO_STATE_UNKNOWN : SOLAR_OS_RADIO_STATE_STANDBY));
        fail_tx_clear = fail_tx_standby = false;
        assert(sx1262_receive_activity(dev, 3, &rx, &a) == ESP_ERR_TIMEOUT && rx_enabled);
    }

    /* A delayed poll can skip past the largest 32-bit millisecond value. */
    guard.clear_sequence = a.sequence;
    guard.timeout_ms = UINT32_MAX;
    drop_tx_done = true;
    extra_delay_us = (int64_t)UINT32_MAX * 1000;
    assert(sx1262_send_guarded(dev, 3, &tx, &guard, &outcome) == ESP_ERR_TIMEOUT);
    assert(outcome == SOLAR_OS_RADIO_TX_UNCERTAIN && tx_commands == before + 6);
    drop_tx_done = false;
    assert(sx1262_receive_activity(dev, 3, &rx, &a) == ESP_ERR_TIMEOUT && rx_enabled);
}

int main(void)
{
    sx1262_t dev = {.spi_bus = "spi0", .cs_pin = 9, .busy_pin = 13,
        .speed_hz = 2000000, .state = SOLAR_OS_RADIO_STATE_STANDBY,
        .config = {.frequency_hz = 868000000, .modulation = SOLAR_OS_RADIO_MODULATION_LORA,
            .preamble_len = 8, .spreading_factor = 7, .rx_bandwidth_hz = 125000,
            .coding_rate_denominator = 5, .sync_word_len = 1, .sync_word = {0x12},
            .tx_power_dbm = 14, .variable_length = true, .payload_length = 255}};
    int16_t dbm = 0;
    assert(sx1262_read_rssi(&dev, &dbm) == ESP_ERR_INVALID_STATE);
    assert(sx1262_set_state(&dev, SOLAR_OS_RADIO_STATE_RX) == ESP_OK);
    dev.has_last_packet = true; dev.last_rssi_dbm = -75;
    assert(sx1262_read_rssi(&dev, &dbm) == ESP_OK && dbm == -100);
    assert(dev.last_rssi_dbm == -75 && dev.state == SOLAR_OS_RADIO_STATE_RX);
    sleep_radio(&dev);
    unsigned no_wake = transfers;
    assert(sx1262_read_rssi(&dev, &dbm) == ESP_ERR_INVALID_STATE && transfers == no_wake);
    assert(sx1262_set_state(&dev, SOLAR_OS_RADIO_STATE_STANDBY) == ESP_OK);
    assert(!asleep && dev.state == SOLAR_OS_RADIO_STATE_STANDBY && wakes == 1);
    assert(retained && dev.config.frequency_hz == 868000000);

    sleep_radio(&dev);
    unsigned before = transfers;
    assert(sx1262_set_state(&dev, SOLAR_OS_RADIO_STATE_SLEEP) == ESP_OK);
    assert(transfers == before && asleep); /* Repeated sleep must not wake. */
    assert(sx1262_set_state(&dev, SOLAR_OS_RADIO_STATE_RX) == ESP_OK);
    assert(!asleep && dev.state == SOLAR_OS_RADIO_STATE_RX && retained);
    assert(opcodes[before] == SX1262_OP_GET_STATUS && opcodes[before + 1] == SX1262_OP_SET_STANDBY);
    assert(opcodes[before + 2] == SX1262_OP_WRITE_REGISTER && opcodes[before + 3] == SX1262_OP_SET_RX);

    sleep_radio(&dev);
    fail_wake = true;
    assert(sx1262_set_state(&dev, SOLAR_OS_RADIO_STATE_STANDBY) == ESP_FAIL);
    assert(dev.state == SOLAR_OS_RADIO_STATE_SLEEP && asleep);
    fail_wake = false;
    stuck_busy = true;
    assert(sx1262_set_state(&dev, SOLAR_OS_RADIO_STATE_STANDBY) == ESP_ERR_TIMEOUT);
    assert(dev.state == SOLAR_OS_RADIO_STATE_SLEEP);
    stuck_busy = false;
    assert(sx1262_set_state(&dev, SOLAR_OS_RADIO_STATE_STANDBY) == ESP_OK);

    /* Packet I/O and configuration also wake through the common command path. */
    sleep_radio(&dev);
    solar_os_radio_packet_t packet = {.len = 1, .data = {0x42}};
    assert(sx1262_send(&dev, &packet, 100) == ESP_OK);
    assert(!asleep && dev.state == SOLAR_OS_RADIO_STATE_STANDBY && retained);
    sleep_radio(&dev);
    solar_os_radio_config_t config = dev.config;
    config.frequency_hz = 915000000;
    assert(sx1262_configure(&dev, &config) == ESP_OK);
    assert(tcxo_commands == 1);
    assert(!asleep && dev.state == SOLAR_OS_RADIO_STATE_STANDBY);
    assert(dev.config.frequency_hz == 915000000);
    assert(regulator == SX1262_REGULATOR_DC_DC); /* Default: DC-DC. */

    /* Check the actual sync registers for private, public, custom and omitted words. */
    assert(lora_sync[0] == 0x14 && lora_sync[1] == 0x24);
    solar_os_radio_config_t sync = config;
    sync.sync_word[0] = 0x34;
    assert(sx1262_configure(&dev, &sync) == ESP_OK && lora_sync[0] == 0x34 && lora_sync[1] == 0x44);
    sync.sync_word[0] = 0x4d;
    assert(sx1262_configure(&dev, &sync) == ESP_OK && lora_sync[0] == 0x44 && lora_sync[1] == 0xd4);
    sync.sync_word_len = 0;
    assert(sx1262_configure(&dev, &sync) == ESP_OK && lora_sync[0] == 0x14 && lora_sync[1] == 0x24);

    dev.regulator_ldo = true;
    sleep_radio(&dev);
    assert(sx1262_configure(&dev, &config) == ESP_OK && regulator == SX1262_REGULATOR_LDO);
    dev.regulator_ldo = false;
    sleep_radio(&dev);
    assert(sx1262_receive(&dev, &packet, 8) == ESP_ERR_TIMEOUT);
    assert(!asleep && dev.state == SOLAR_OS_RADIO_STATE_RX && retained);
    config = dev.config;
    config.rx_gain = SOLAR_OS_RADIO_RX_GAIN_BOOSTED;
    assert(sx1262_configure(&dev, &config) == ESP_OK && rx_gain == 0x96);
    sleep_radio(&dev);
    assert(rx_gain == 0x94);
    assert(sx1262_set_state(&dev, SOLAR_OS_RADIO_STATE_RX) == ESP_OK && rx_gain == 0x96);
    sleep_radio(&dev);
    assert(sx1262_receive(&dev, &packet, 0) == ESP_ERR_TIMEOUT && rx_gain == 0x96);
    before = transfers;
    assert(sx1262_receive(&dev, &packet, 0) == ESP_ERR_TIMEOUT);
    assert(transfers == before + 1); /* Polling does not re-arm or rewrite gain. */
    config.rx_gain = SOLAR_OS_RADIO_RX_GAIN_POWER_SAVING;
    assert(sx1262_configure(&dev, &config) == ESP_OK && rx_gain == 0x94);
    config.rx_gain = SOLAR_OS_RADIO_RX_GAIN_G1;
    before = transfers;
    assert(sx1262_configure(&dev, &config) == ESP_ERR_NOT_SUPPORTED && transfers == before);
    config.rx_gain = SOLAR_OS_RADIO_RX_GAIN_BOOSTED;
    assert(sx1262_set_state(&dev, SOLAR_OS_RADIO_STATE_RX) == ESP_OK);
    fail_gain = true;
    assert(sx1262_configure(&dev, &config) == ESP_FAIL);
    assert(dev.state == SOLAR_OS_RADIO_STATE_STANDBY);
    assert(dev.config.rx_gain == SOLAR_OS_RADIO_RX_GAIN_POWER_SAVING);
    fail_gain = false;
    assert(sx1262_receive(&dev, &packet, 0) == ESP_ERR_TIMEOUT && rx_gain == 0x94);
    assert(sx1262_configure(&dev, &config) == ESP_OK);
    uint32_t settle_ms = 0;
    const uint8_t saved_rx_gain = rx_gain;
    before = transfers;
    assert(sx1262_tune_rx(&dev, config.frequency_hz + 125000, &settle_ms) == ESP_OK);
    assert(settle_ms == 2 && dev.state == SOLAR_OS_RADIO_STATE_RX);
    assert(transfers == before + 4); /* XOSC standby, frequency, IRQ clear, RX. */
    assert(opcodes[before] == SX1262_OP_SET_STANDBY);
    assert(opcodes[before + 1] == SX1262_OP_SET_RF_FREQUENCY);
    assert(opcodes[before + 2] == SX1262_OP_CLEAR_IRQ_STATUS);
    assert(opcodes[before + 3] == SX1262_OP_SET_RX);
    before = transfers;
    assert(sx1262_tune_rx(&dev, 433000000, &settle_ms) == ESP_OK);
    assert(transfers == before + 6 && opcodes[before + 1] == SX1262_OP_CALIBRATE_IMAGE);
    assert(dev.image_cal_min_hz <= 433000000 && dev.image_cal_max_hz >= 433000000);
    assert(sx1262_tune_rx(&dev, 800000000, &settle_ms) == ESP_OK);
    assert(dev.image_cal_min_hz <= 800000000 && dev.image_cal_max_hz >= 800000000);
    assert(dev.config.rx_gain == config.rx_gain && rx_gain == saved_rx_gain);
    assert(sx1262_tune_rx(&dev, config.frequency_hz, &settle_ms) == ESP_OK);
    sleep_radio(&dev);
    fail_gain = true;
    assert(sx1262_set_state(&dev, SOLAR_OS_RADIO_STATE_RX) == ESP_FAIL);
    assert(dev.state == SOLAR_OS_RADIO_STATE_STANDBY);
    assert(dev.config.rx_gain == SOLAR_OS_RADIO_RX_GAIN_BOOSTED);
    fail_gain = false;
    assert(sx1262_set_state(&dev, SOLAR_OS_RADIO_STATE_RX) == ESP_OK);
    assert(rx_gain == 0x96);

    /* Warm sleep loses boosted gain. A retune enters RX without rewriting it. */
    sleep_radio(&dev);
    assert(sx1262_set_state(&dev, SOLAR_OS_RADIO_STATE_STANDBY) == ESP_OK);
    config.spreading_factor = 9;
    assert(sx1262_configure(&dev, &config) == ESP_OK);
    config.frequency_hz += 125000;
    assert(sx1262_tune_rx(&dev, config.frequency_hz, &settle_ms) == ESP_OK);
    assert(rx_gain == saved_rx_gain && dev.config.rx_gain == config.rx_gain);

    /* Changing only SF keeps the oscillator running and recalculates LDRO. */
    config.spreading_factor = 11;
    before = transfers;
    assert(sx1262_configure(&dev, &config) == ESP_OK);
    assert(dev.state == SOLAR_OS_RADIO_STATE_STANDBY && standby_mode == SX1262_STANDBY_XOSC);
    assert(transfers == before + 4 && opcodes[before] == SX1262_OP_SET_STANDBY);
    assert(opcodes[before + 1] == SX1262_OP_SET_MODULATION_PARAMS && lora_sf == 11 && lora_ldro == 1);
    assert(opcodes[before + 2] == SX1262_OP_SET_PACKET_PARAMS);
    assert(opcodes[before + 3] == SX1262_OP_CLEAR_IRQ_STATUS);
    assert(sx1262_set_state(&dev, SOLAR_OS_RADIO_STATE_RX) == ESP_OK);
    assert(standby_mode == SX1262_STANDBY_XOSC && rx_gain == saved_rx_gain);

    /* TX programmed a short packet. Restore the receive length on the way back. */
    const solar_os_radio_packet_t tx_packet = {.len = 1, .data = {0x42}};
    assert(sx1262_send(&dev, &tx_packet, 100) == ESP_OK && lora_length == 1);
    config.spreading_factor = 7;
    before = transfers;
    assert(sx1262_configure(&dev, &config) == ESP_OK && transfers == before + 4);
    assert(lora_sf == 7 && lora_ldro == 0 && lora_length == config.payload_length);

    /* A failed mode command can leave the chip out of standby. */
    fail_opcode = SX1262_OP_SET_TX;
    assert(sx1262_send(&dev, &tx_packet, 100) == ESP_FAIL);
    assert(dev.state == SOLAR_OS_RADIO_STATE_UNKNOWN);
    before = transfers;
    fail_opcode = SX1262_OP_SET_RX;
    assert(sx1262_set_state(&dev, SOLAR_OS_RADIO_STATE_RX) == ESP_FAIL);
    assert(opcodes[before] == SX1262_OP_SET_STANDBY);
    assert(dev.state == SOLAR_OS_RADIO_STATE_UNKNOWN);
    before = transfers;
    fail_opcode = 0;
    assert(sx1262_set_state(&dev, SOLAR_OS_RADIO_STATE_RX) == ESP_OK);
    assert(opcodes[before] == SX1262_OP_SET_STANDBY);

    /* If aborting a timed-out TX fails, RX must retry standby before writing gain. */
    fail_tx_abort = true;
    assert(sx1262_send(&dev, &tx_packet, 1) == ESP_ERR_TIMEOUT);
    fail_tx_abort = false;
    assert(dev.state == SOLAR_OS_RADIO_STATE_UNKNOWN);
    before = transfers;
    assert(sx1262_set_state(&dev, SOLAR_OS_RADIO_STATE_RX) == ESP_OK);
    assert(opcodes[before] == SX1262_OP_SET_STANDBY);

    /* A partial write leaves the old status intact but forces a full retry. */
    fail_packet_params = true;
    config.spreading_factor = 9;
    assert(sx1262_configure(&dev, &config) == ESP_FAIL && dev.config.spreading_factor == 7);
    fail_packet_params = false;
    const unsigned calibrations = tcxo_commands;
    assert(sx1262_configure(&dev, &config) == ESP_OK && tcxo_commands == calibrations + 1);
    config.spreading_factor = 11;
    config.low_data_rate = SOLAR_OS_RADIO_LOW_DATA_RATE_OFF;
    assert(sx1262_configure(&dev, &config) == ESP_OK && tcxo_commands == calibrations + 2);
    assert(lora_ldro == 0);
    config.low_data_rate = SOLAR_OS_RADIO_LOW_DATA_RATE_AUTO;

    /* Low-data-rate optimize is on wherever a LoRa symbol lasts longer than
     * 16 ms, as the other LoRa drivers and LoRa peers decide it. */
    static const struct { uint8_t sf; uint32_t bw_hz; uint8_t ldro; } ldro_cases[] = {
        {7, 125000, 0}, {10, 125000, 0}, {11, 125000, 1}, {12, 125000, 1},
        {11, 250000, 0}, {12, 250000, 1}, {12, 500000, 0},
        {9, 62500, 0}, {10, 62500, 1}, {7, 15600, 0}, {8, 15600, 1},
        {6, 7800, 0}, {7, 7800, 1},
    };
    for (size_t i = 0; i < sizeof(ldro_cases) / sizeof(ldro_cases[0]); i++) {
        config.spreading_factor = ldro_cases[i].sf;
        config.rx_bandwidth_hz = ldro_cases[i].bw_hz;
        lora_ldro = 0xff;
        assert(sx1262_configure(&dev, &config) == ESP_OK);
        assert(lora_ldro == ldro_cases[i].ldro);
    }
    config.spreading_factor = 7;
    config.modulation = SOLAR_OS_RADIO_MODULATION_GFSK;
    config.rx_bandwidth_hz = 62500;
    assert(sx1262_configure(&dev, &config) == ESP_OK && gfsk_bw == 0x1b);
    assert(dev.config.rx_bandwidth_hz == 78200);
    solar_os_radio_activity_t activity;
    before = transfers;
    assert(sx1262_receive_activity(&dev, 1, &packet, &activity) == ESP_ERR_NOT_SUPPORTED);
    assert(transfers == before);
    config.rx_bandwidth_hz = 250000;
    assert(sx1262_configure(&dev, &config) == ESP_OK && gfsk_bw == 0x19);
    assert(dev.config.rx_bandwidth_hz == 312000);
    config.rx_bandwidth_hz = 500000;
    before = transfers;
    assert(sx1262_configure(&dev, &config) == ESP_ERR_INVALID_ARG && transfers == before);
    config.frequency_hz = 1000000000;
    assert(sx1262_configure(&dev, &config) == ESP_ERR_INVALID_ARG && transfers == before);
    assert(sx1262_set_state(&dev, SOLAR_OS_RADIO_STATE_RX) == ESP_OK);
    /* A fast band scan can start directly after transmitting in standby. */
    dev.set_antenna_tx = set_antenna;
    dev.antenna_ctx = &antenna_tx;
    assert(sx1262_send(&dev, &tx_packet, 100) == ESP_OK);
    assert(antenna_tx && antenna_calls == 1 && dev.state == SOLAR_OS_RADIO_STATE_STANDBY);
    const uint32_t scan_frequency = dev.config.frequency_hz + 125000U;
    assert(sx1262_tune_rx(&dev, scan_frequency, &settle_ms) == ESP_OK);
    assert(!antenna_tx && antenna_calls == 2 && dev.state == SOLAR_OS_RADIO_STATE_RX);
    assert(dev.config.frequency_hz == scan_frequency);

    assert(sx1262_send(&dev, &tx_packet, 100) == ESP_OK && antenna_tx);
    fail_antenna = true;
    before = transfers;
    settle_ms = 1234;
    assert(sx1262_tune_rx(&dev, scan_frequency + 125000U, &settle_ms) == ESP_FAIL);
    assert(antenna_tx && dev.state == SOLAR_OS_RADIO_STATE_STANDBY);
    assert(dev.config.frequency_hz == scan_frequency && settle_ms == 1234);
    for (unsigned i = before; i < transfers; i++) assert(opcodes[i] != SX1262_OP_SET_RX);
    fail_antenna = false;
    assert(sx1262_tune_rx(&dev, scan_frequency + 125000U, &settle_ms) == ESP_OK);
    assert(!antenna_tx && dev.state == SOLAR_OS_RADIO_STATE_RX);

    dev.set_antenna_tx = NULL;
    dev.set_rx_enable = set_rx_enable;
    dev.rx_enable_ctx = &rx_enabled;
    dev.passive_crystal = true;
    uses_rx_enable = true;
    config = dev.config;
    config.modulation = SOLAR_OS_RADIO_MODULATION_LORA;
    config.rx_bandwidth_hz = 125000;
    const unsigned before_tcxo = tcxo_commands;
    assert(sx1262_configure(&dev, &config) == ESP_OK);
    assert(tcxo_commands == before_tcxo && !rx_enabled);
    fail_rx_enable = true;
    before = transfers;
    assert(sx1262_set_state(&dev, SOLAR_OS_RADIO_STATE_RX) == ESP_FAIL);
    for (unsigned i = before; i < transfers; i++) assert(opcodes[i] != SX1262_OP_SET_RX);
    fail_rx_enable = false;
    assert(sx1262_set_state(&dev, SOLAR_OS_RADIO_STATE_RX) == ESP_OK && rx_enabled);
    assert(sx1262_send(&dev, &tx_packet, 100) == ESP_OK && !rx_enabled);
    assert(sx1262_tune_rx(&dev, config.frequency_hz + 125000U, &settle_ms) == ESP_OK && rx_enabled);
    assert(sx1262_set_state(&dev, SOLAR_OS_RADIO_STATE_STANDBY) == ESP_OK && !rx_enabled);
    assert(sx1262_receive(&dev, &packet, 0) == ESP_ERR_TIMEOUT && rx_enabled);
    sleep_radio(&dev);
    assert(!rx_enabled);
    assert(sx1262_set_state(&dev, SOLAR_OS_RADIO_STATE_RX) == ESP_OK && rx_enabled);

    /* A short ordinary TX must not limit the next RX window on either API. */
    assert(sx1262_send(&dev, &tx_packet, 100) == ESP_OK && lora_length == 1);
    assert(sx1262_receive_activity(&dev, 1, &packet, &activity) == ESP_ERR_TIMEOUT);
    assert(lora_length == config.payload_length);
    assert(sx1262_send(&dev, &tx_packet, 100) == ESP_OK && lora_length == 1);
    assert(sx1262_receive(&dev, &packet, 0) == ESP_ERR_TIMEOUT);
    assert(lora_length == config.payload_length);

    /* Before a FIFO write, a completed RX packet is still safe to drain. */
    fail_opcode = SX1262_OP_SET_PACKET_PARAMS;
    assert(sx1262_send(&dev, &tx_packet, 100) == ESP_FAIL && lora_length == 1);
    fail_opcode = 0;
    irq_flags = SX1262_IRQ_RX_DONE;
    assert(sx1262_receive(&dev, &packet, 0) == ESP_OK && packet.data[0] == 0x42);
    assert(sx1262_receive(&dev, &packet, 0) == ESP_ERR_TIMEOUT);
    assert(lora_length == config.payload_length);

    /* After attempting WriteBuffer, RX_DONE may refer to overwritten data. */
    fail_opcode = SX1262_OP_WRITE_BUFFER;
    assert(sx1262_send(&dev, &tx_packet, 100) == ESP_FAIL);
    irq_flags = SX1262_IRQ_RX_DONE;
    fail_opcode = SX1262_OP_CLEAR_IRQ_STATUS;
    assert(sx1262_set_state(&dev, SOLAR_OS_RADIO_STATE_RX) == ESP_FAIL);
    fail_opcode = 0;
    assert(sx1262_receive_activity(&dev, 1, &packet, &activity) == ESP_ERR_TIMEOUT);
    assert(!packet.len && !packet.crc_ok && lora_length == config.payload_length);
    assert(sx1262_receive(&dev, &packet, 0) == ESP_ERR_TIMEOUT);

    test_activity(&dev);
    test_guarded_send(&dev);

    /* Ordinary BUSY waits still apply when the radio is already awake. */
    stuck_busy = true;
    before = transfers;
    assert(sx1262_set_state(&dev, SOLAR_OS_RADIO_STATE_STANDBY) == ESP_ERR_TIMEOUT);
    assert(transfers == before && dev.state == SOLAR_OS_RADIO_STATE_RX);
    puts("SX1262 sleep/wake, retained configuration, failure retry, packet I/O and LoRa low-data-rate optimize: ok");
    return 0;
}
