#include "sx1262.h"

#include <string.h>

#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/task.h"
#include "solar_os_buses.h"

/*
 * Semtech SX1262 command-set driver. Unlike the SX127x family (see rfm95.c),
 * the SX126x series is not a plain SPI register file: every transaction is a
 * fixed-format command (opcode + parameter bytes [+ response bytes]),
 * gated by the BUSY pin going low before *and* settling high then low again
 * after each command completes. Commands, IRQ bit positions, the LoRa
 * bandwidth/sync-word register quirks, and the TCXO/DIO2-RF-switch
 * configuration below follow the public Semtech SX1261/2 datasheet, cross
 * checked against LilyGO's own T-LoRa-Pager firmware (which calls
 * radio.setTCXO(3.0) and radio.setDio2AsRfSwitch() for this exact module).
 */

#define SX1262_OP_SET_SLEEP 0x84U
#define SX1262_OP_SET_STANDBY 0x80U
#define SX1262_OP_SET_TX 0x83U
#define SX1262_OP_SET_RX 0x82U
#define SX1262_OP_SET_RF_FREQUENCY 0x86U
#define SX1262_OP_SET_PACKET_TYPE 0x8AU
#define SX1262_OP_SET_TX_PARAMS 0x8EU
#define SX1262_OP_SET_PA_CONFIG 0x95U
#define SX1262_OP_SET_MODULATION_PARAMS 0x8BU
#define SX1262_OP_SET_PACKET_PARAMS 0x8CU
#define SX1262_OP_SET_BUFFER_BASE_ADDRESS 0x8FU
#define SX1262_OP_SET_DIO_IRQ_PARAMS 0x08U
#define SX1262_OP_GET_IRQ_STATUS 0x12U
#define SX1262_OP_CLEAR_IRQ_STATUS 0x02U
#define SX1262_OP_CALIBRATE 0x89U
#define SX1262_OP_CALIBRATE_IMAGE 0x98U
#define SX1262_OP_SET_REGULATOR_MODE 0x96U
#define SX1262_OP_GET_STATUS 0xC0U
#define SX1262_OP_GET_RX_BUFFER_STATUS 0x13U
#define SX1262_OP_GET_PACKET_STATUS 0x14U
#define SX1262_OP_GET_RSSI_INST 0x15U
#define SX1262_OP_WRITE_REGISTER 0x0DU
#define SX1262_OP_WRITE_BUFFER 0x0EU
#define SX1262_OP_READ_BUFFER 0x1EU
#define SX1262_OP_SET_DIO3_AS_TCXO_CTRL 0x97U
#define SX1262_OP_SET_DIO2_AS_RF_SWITCH_CTRL 0x9DU
#define SX1262_OP_SET_STOP_RX_TIMER_ON_PREAMBLE 0x9FU

#define SX1262_STANDBY_RC 0x00U
#define SX1262_STANDBY_XOSC 0x01U
#define SX1262_REGULATOR_LDO 0x00U
#define SX1262_REGULATOR_DC_DC 0x01U
#define SX1262_TCXO_VOLTAGE_3V0 0x06U
#define SX1262_TCXO_DELAY_15625NS_UNITS 320U /* ~5 ms startup delay */

#define SX1262_PACKET_TYPE_GFSK 0x00U
#define SX1262_PACKET_TYPE_LORA 0x01U

#define SX1262_IRQ_TX_DONE 0x0001U
#define SX1262_IRQ_RX_DONE 0x0002U
#define SX1262_IRQ_PREAMBLE_DETECTED 0x0004U
#define SX1262_IRQ_SYNC_WORD_VALID 0x0008U
#define SX1262_IRQ_HEADER_VALID 0x0010U
#define SX1262_IRQ_HEADER_ERR 0x0020U
#define SX1262_IRQ_CRC_ERR 0x0040U
#define SX1262_IRQ_TIMEOUT 0x0200U
#define SX1262_IRQ_ALL 0xFFFFU

#define SX1262_REG_LORA_SYNC_WORD_MSB 0x0740U
#define SX1262_REG_LORA_SYNC_WORD_LSB 0x0741U
#define SX1262_REG_RX_GAIN 0x08ACU

#define SX1262_BUSY_TIMEOUT_US 1000000ULL
#define SX1262_POLL_INTERVAL_MS 4U
#define SX1262_FXTAL_HZ 32000000ULL

static esp_err_t sx1262_lock(sx1262_t *dev)
{
    if (dev == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (dev->mutex == NULL) {
        dev->mutex = xSemaphoreCreateMutex();
        if (dev->mutex == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    xSemaphoreTake(dev->mutex, portMAX_DELAY);
    return ESP_OK;
}

static void sx1262_unlock(sx1262_t *dev)
{
    if (dev != NULL && dev->mutex != NULL) {
        xSemaphoreGive(dev->mutex);
    }
}

static esp_err_t sx1262_wait_busy(sx1262_t *dev)
{
    const int64_t start = esp_timer_get_time();
    while (gpio_get_level(dev->busy_pin) != 0) {
        if ((uint64_t)(esp_timer_get_time() - start) > SX1262_BUSY_TIMEOUT_US) {
            return ESP_ERR_TIMEOUT;
        }
        esp_rom_delay_us(5);
    }
    return ESP_OK;
}

static esp_err_t sx1262_prepare_command(sx1262_t *dev)
{
    if (dev->state == SOLAR_OS_RADIO_STATE_SLEEP) {
        /* BUSY stays high in sleep. The NSS falling edge of this write-only
         * GetStatus wakes the chip; its response is undefined and ignored.
         * Use the bus service so CS and the shared SPI bus stay serialized. */
        const uint8_t wake[] = {SX1262_OP_GET_STATUS, 0x00U};
        esp_err_t err = solar_os_bus_spi_transfer(dev->spi_bus, dev->cs_pin,
            0, dev->speed_hz, wake, NULL, sizeof(wake));
        if (err != ESP_OK) return err;
        err = sx1262_wait_busy(dev);
        if (err != ESP_OK) return err;
        dev->state = SOLAR_OS_RADIO_STATE_STANDBY;
        return ESP_OK;
    }
    return sx1262_wait_busy(dev);
}

/* One full command transaction: opcode + params out, with `resp_len` extra
 * clock cycles appended to fetch a response (0 for pure "set" commands).
 * `resp` receives the response bytes, if any, with the always-present
 * leading status byte already stripped. */
static esp_err_t sx1262_transact(sx1262_t *dev,
                                 uint8_t opcode,
                                 const uint8_t *params,
                                 size_t param_len,
                                 uint8_t *resp,
                                 size_t resp_len)
{
    uint8_t tx[3 + SX1262_MAX_PACKET_LEN];
    uint8_t rx[3 + SX1262_MAX_PACKET_LEN];
    const size_t total = 1 + param_len + resp_len;

    if (total > sizeof(tx) || (resp_len > 0 && resp == NULL)) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = sx1262_prepare_command(dev);
    if (err != ESP_OK) {
        return err;
    }
    memset(tx, 0, total);
    tx[0] = opcode;
    if (param_len > 0) {
        memcpy(&tx[1], params, param_len);
    }
    err = solar_os_bus_spi_transfer(dev->spi_bus, dev->cs_pin, 0, dev->speed_hz, tx, rx, total);
    if (err != ESP_OK) {
        /* The radio may have changed mode despite the transfer error. */
        if (opcode == SX1262_OP_SET_TX || opcode == SX1262_OP_SET_RX) {
            dev->state = SOLAR_OS_RADIO_STATE_UNKNOWN;
        }
        return err;
    }
    if (resp_len > 0) {
        memcpy(resp, &rx[1 + param_len], resp_len);
    }
    if (opcode == SX1262_OP_SET_SLEEP) {
        /* Complete the sleep entry before another NSS edge may wake it. */
        esp_rom_delay_us(500);
    }
    return ESP_OK;
}

static esp_err_t sx1262_write_register(sx1262_t *dev, uint16_t addr, const uint8_t *data, size_t len)
{
    uint8_t params[2 + 16];
    if (len > sizeof(params) - 2) {
        return ESP_ERR_INVALID_ARG;
    }
    params[0] = (uint8_t)(addr >> 8);
    params[1] = (uint8_t)(addr & 0xFFU);
    memcpy(&params[2], data, len);
    return sx1262_transact(dev, SX1262_OP_WRITE_REGISTER, params, 2 + len, NULL, 0);
}

static esp_err_t sx1262_write_buffer(sx1262_t *dev, uint8_t offset, const uint8_t *data, size_t len)
{
    uint8_t params[1 + SX1262_MAX_PACKET_LEN];
    if (len > SX1262_MAX_PACKET_LEN) {
        return ESP_ERR_INVALID_ARG;
    }
    params[0] = offset;
    memcpy(&params[1], data, len);
    return sx1262_transact(dev, SX1262_OP_WRITE_BUFFER, params, 1 + len, NULL, 0);
}

static esp_err_t sx1262_read_buffer(sx1262_t *dev, uint8_t offset, uint8_t *data, size_t len)
{
    /* ReadBuffer clocks: opcode, offset, one status/NOP byte, then `len`
     * data bytes - the status byte is part of the "response" window here,
     * not the generic single leading status byte the other commands use. */
    uint8_t tx[3 + SX1262_MAX_PACKET_LEN];
    uint8_t rx[3 + SX1262_MAX_PACKET_LEN];
    const size_t total = 2 + 1 + len;

    if (len > SX1262_MAX_PACKET_LEN || total > sizeof(tx)) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = sx1262_prepare_command(dev);
    if (err != ESP_OK) {
        return err;
    }
    memset(tx, 0, total);
    tx[0] = SX1262_OP_READ_BUFFER;
    tx[1] = offset;
    err = solar_os_bus_spi_transfer(dev->spi_bus, dev->cs_pin, 0, dev->speed_hz, tx, rx, total);
    if (err != ESP_OK) {
        return err;
    }
    memcpy(data, &rx[3], len);
    return ESP_OK;
}

static esp_err_t sx1262_rx_enable(sx1262_t *dev, bool enabled)
{
    return dev->set_rx_enable ? dev->set_rx_enable(dev->rx_enable_ctx, enabled) : ESP_OK;
}

/* A failed transition may leave the old receiver running. Only a
 * successful RX start establishes a new baseline. */
static void sx1262_invalidate_activity(sx1262_t *dev)
{
    dev->activity_token = 0;
    dev->activity.state = SOLAR_OS_RADIO_ACTIVITY_UNKNOWN;
}

static esp_err_t sx1262_set_standby(sx1262_t *dev, uint8_t mode)
{
    sx1262_invalidate_activity(dev);
    dev->check_pending_rx = false;
    esp_err_t err = sx1262_transact(dev, SX1262_OP_SET_STANDBY, &mode, 1, NULL, 0);
    if (err != ESP_OK) return err;
    dev->state = SOLAR_OS_RADIO_STATE_STANDBY;
    return sx1262_rx_enable(dev, false);
}

static uint16_t sx1262_preamble_len(const solar_os_radio_config_t *config)
{
    return config->preamble_len ? config->preamble_len : 8U;
}

static esp_err_t sx1262_lora_packet_params(sx1262_t *dev, const solar_os_radio_config_t *config,
                                           uint16_t preamble, uint8_t length)
{
    const uint8_t params[6] = {
        (uint8_t)(preamble >> 8), (uint8_t)preamble,
        config->variable_length ? 0x00U : 0x01U,
        length, config->crc_enabled ? 0x01U : 0x00U, 0x00U, /* standard IQ */
    };
    return sx1262_transact(dev, SX1262_OP_SET_PACKET_PARAMS, params, sizeof(params), NULL, 0);
}

static esp_err_t sx1262_clear_irq_status(sx1262_t *dev, uint16_t mask)
{
    const uint8_t params[2] = {(uint8_t)(mask >> 8), (uint8_t)(mask & 0xFFU)};
    return sx1262_transact(dev, SX1262_OP_CLEAR_IRQ_STATUS, params, 2, NULL, 0);
}

static esp_err_t sx1262_enter_rx(sx1262_t *dev)
{
    /* After an uncertain FIFO write, discard stale RX flags in standby. */
    if (dev->discard_rx) {
        esp_err_t error = sx1262_clear_irq_status(dev, SX1262_IRQ_ALL);
        if (error != ESP_OK) return error;
        dev->discard_rx = false;
    }
    /* LoRa TX and RX share the payload length in SetPacketParams. */
    if (dev->restore_rx_length) {
        const solar_os_radio_config_t *config = &dev->config;
        esp_err_t error = sx1262_lora_packet_params(dev, config, sx1262_preamble_len(config),
            config->payload_length ? config->payload_length : 1U);
        if (error != ESP_OK) return error;
        dev->restore_rx_length = false;
    }
    esp_err_t err = sx1262_rx_enable(dev, true);
    if (err == ESP_OK) {
        const uint8_t params[3] = {0xFFU, 0xFFU, 0xFFU};
        err = sx1262_transact(dev, SX1262_OP_SET_RX, params, sizeof(params), NULL, 0);
        if (err == ESP_OK) {
            /* A new RX window is fresh even when already in standby. */
            dev->check_pending_rx = false;
            dev->activity_token = 0;
            dev->activity.state = SOLAR_OS_RADIO_ACTIVITY_CLEAR;
        } else {
            (void)sx1262_rx_enable(dev, false);
        }
    }
    return err;
}

static esp_err_t sx1262_enter_tx(sx1262_t *dev, const solar_os_radio_tx_guard_t *guard,
                                 solar_os_radio_tx_outcome_t *outcome)
{
    esp_err_t err = sx1262_rx_enable(dev, false);
    if (err == ESP_OK && dev->set_antenna_tx != NULL) {
        err = dev->set_antenna_tx(dev->antenna_ctx, true);
    }
    if (err == ESP_OK && guard) {
        /* Check after antenna switching and the BUSY wait. A transfer
         * error after this point cannot prove that SetTx was ignored. */
        const uint8_t tx[] = {SX1262_OP_SET_TX, 0, 0, 0};
        err = sx1262_prepare_command(dev);
        if (err != ESP_OK) return err;
        if (esp_timer_get_time() >= guard->latest_start_us) return ESP_ERR_TIMEOUT;
        *outcome = SOLAR_OS_RADIO_TX_UNCERTAIN;
        return solar_os_bus_spi_transfer(dev->spi_bus, dev->cs_pin, 0, dev->speed_hz, tx, NULL, sizeof(tx));
    }
    if (err == ESP_OK) {
        const uint8_t params[3] = {0x00U, 0x00U, 0x00U}; /* No hardware timeout. */
        err = sx1262_transact(dev, SX1262_OP_SET_TX, params, sizeof(params), NULL, 0);
    }
    if (err != ESP_OK && dev->set_rx_enable != NULL && dev->state == SOLAR_OS_RADIO_STATE_RX) {
        /* RXEN may already be off even if SetTx was never issued. */
        dev->state = SOLAR_OS_RADIO_STATE_UNKNOWN;
    }
    return err;
}

static esp_err_t sx1262_start_rx(sx1262_t *dev)
{
    /* Don't switch back to RC standby after a fast SF change.
     * RxGain is outside the default warm-sleep retention list. Restore it once
     * when arming RX, without interrupting subsequent nonblocking RX polls. */
    esp_err_t err = dev->state == SOLAR_OS_RADIO_STATE_STANDBY ? ESP_OK :
        sx1262_set_standby(dev, SX1262_STANDBY_RC);
    if (err == ESP_OK) {
        const uint8_t gain = dev->config.rx_gain == SOLAR_OS_RADIO_RX_GAIN_BOOSTED ? 0x96U : 0x94U;
        err = sx1262_write_register(dev, SX1262_REG_RX_GAIN, &gain, 1);
    }
    return err == ESP_OK ? sx1262_enter_rx(dev) : err;
}

static esp_err_t sx1262_get_irq_status(sx1262_t *dev, uint16_t *irq)
{
    /* Response window is [status, irqMSB, irqLSB] - the status byte is not
     * a leading artifact stripped by sx1262_transact() the way it is for
     * single-byte GetStatus; here it occupies the first response slot and
     * must be skipped explicitly. */
    uint8_t resp[3] = {0};
    const esp_err_t err = sx1262_transact(dev, SX1262_OP_GET_IRQ_STATUS, NULL, 0, resp, 3);
    if (err == ESP_OK && irq != NULL) {
        *irq = (uint16_t)((resp[1] << 8) | resp[2]);
    }
    return err;
}

static esp_err_t sx1262_set_dio_irq_params(sx1262_t *dev, bool activity)
{
    /* Latch extra flags only for activity polls. DIO1 stays unchanged. */
    const uint16_t dio1_mask = SX1262_IRQ_TX_DONE | SX1262_IRQ_RX_DONE | SX1262_IRQ_TIMEOUT |
        SX1262_IRQ_CRC_ERR | SX1262_IRQ_HEADER_ERR;
    const uint16_t irq_mask = dio1_mask |
        (activity ? SX1262_IRQ_PREAMBLE_DETECTED | SX1262_IRQ_HEADER_VALID : 0);
    const uint8_t params[8] = {
        (uint8_t)(irq_mask >> 8), (uint8_t)(irq_mask & 0xFFU),
        (uint8_t)(dio1_mask >> 8), (uint8_t)(dio1_mask & 0xFFU),
        0x00U, 0x00U,
        0x00U, 0x00U,
    };
    esp_err_t err = sx1262_transact(dev, SX1262_OP_SET_DIO_IRQ_PARAMS, params, sizeof(params), NULL, 0);
    /* A failed transfer may have applied the mask. Retry either mode. */
    dev->irq_mask_unknown = err != ESP_OK;
    if (err == ESP_OK) dev->activity_enabled = activity;
    return err;
}

esp_err_t sx1262_init(sx1262_t *dev,
                      const char *spi_bus,
                      int cs_pin,
                      int busy_pin,
                      int reset_pin,
                      int irq_pin,
                      uint32_t speed_hz)
{
    if (dev == NULL || spi_bus == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(dev, 0, sizeof(*dev));
    strlcpy(dev->spi_bus, spi_bus, sizeof(dev->spi_bus));
    dev->cs_pin = cs_pin;
    dev->busy_pin = busy_pin;
    dev->reset_pin = reset_pin;
    dev->irq_pin = irq_pin;
    dev->speed_hz = speed_hz;
    dev->state = SOLAR_OS_RADIO_STATE_UNKNOWN;

    const gpio_config_t busy_config = {
        .pin_bit_mask = 1ULL << (uint32_t)busy_pin,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&busy_config);
    if (err != ESP_OK) {
        return err;
    }

    if (irq_pin >= 0) {
        const gpio_config_t irq_config = {
            .pin_bit_mask = 1ULL << (uint32_t)irq_pin,
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        err = gpio_config(&irq_config);
        if (err != ESP_OK) {
            return err;
        }
    }

    if (reset_pin >= 0) {
        const gpio_config_t reset_config = {
            .pin_bit_mask = 1ULL << (uint32_t)reset_pin,
            .mode = GPIO_MODE_OUTPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        err = gpio_config(&reset_config);
        if (err != ESP_OK) {
            return err;
        }
        gpio_set_level(reset_pin, 1);
        vTaskDelay(pdMS_TO_TICKS(2));
        gpio_set_level(reset_pin, 0);
        esp_rom_delay_us(200);
        gpio_set_level(reset_pin, 1);
        vTaskDelay(pdMS_TO_TICKS(5));
    }

    return sx1262_wait_busy(dev);
}

esp_err_t sx1262_probe(sx1262_t *dev, uint8_t *chip_mode)
{
    if (dev == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    uint8_t status = 0U;
    /* GetStatus response is a single status byte; bits [6:4] are chip mode
     * (2 = STBY_RC after reset, among other valid values). Any successful,
     * non-garbage transfer here is treated as "chip present" - a genuinely
     * absent/dead module tends to read back 0x00 or 0xFF continuously. */
    const esp_err_t err = sx1262_transact(dev, SX1262_OP_GET_STATUS, NULL, 0, &status, 1);
    if (err != ESP_OK) {
        return err;
    }
    if (status == 0x00U || status == 0xFFU) {
        return ESP_ERR_NOT_FOUND;
    }
    if (chip_mode != NULL) {
        *chip_mode = status;
    }
    return ESP_OK;
}

static uint8_t sx1262_lora_bandwidth_code(uint32_t bw_hz)
{
    if (bw_hz <= 7800U) return 0x00U;
    if (bw_hz <= 10400U) return 0x08U;
    if (bw_hz <= 15600U) return 0x01U;
    if (bw_hz <= 20800U) return 0x09U;
    if (bw_hz <= 31250U) return 0x02U;
    if (bw_hz <= 41700U) return 0x0AU;
    if (bw_hz <= 62500U) return 0x03U;
    if (bw_hz <= 125000U) return 0x04U;
    if (bw_hz <= 250000U) return 0x05U;
    return 0x06U; /* 500 kHz */
}

/* The bandwidth a LoRa bandwidth code selects, in Hz, as
 * sx1262_lora_bandwidth_code() names it. */
static uint32_t sx1262_lora_bandwidth_hz(uint8_t code)
{
    switch (code) {
    case 0x00U: return 7800U;
    case 0x08U: return 10400U;
    case 0x01U: return 15600U;
    case 0x09U: return 20800U;
    case 0x02U: return 31250U;
    case 0x0AU: return 41700U;
    case 0x03U: return 62500U;
    case 0x04U: return 125000U;
    case 0x05U: return 250000U;
    default: return 500000U;
    }
}

static bool sx1262_gfsk_bandwidth(uint32_t requested, uint32_t *actual, uint8_t *code)
{
    /* Semtech sx126x_gfsk_bw_t encodings; choose the narrowest filter that
     * covers the requested bandwidth. Do not silently use a fixed filter. */
    static const uint32_t widths[] = {
        4800, 5800, 7300, 9700, 11700, 14600, 19500, 23400, 29300,
        39000, 46900, 58600, 78200, 93800, 117300, 156200, 187200,
        234300, 312000, 373600, 467000,
    };
    static const uint8_t codes[] = {
        0x1f, 0x17, 0x0f, 0x1e, 0x16, 0x0e, 0x1d, 0x15, 0x0d,
        0x1c, 0x14, 0x0c, 0x1b, 0x13, 0x0b, 0x1a, 0x12,
        0x0a, 0x19, 0x11, 0x09,
    };
    if (requested == 0) requested = 234300U;
    for (size_t i = 0; i < sizeof(widths) / sizeof(widths[0]); i++) {
        if (widths[i] >= requested) { *actual = widths[i]; *code = codes[i]; return true; }
    }
    return false;
}

static void sx1262_image_calibration_bytes(uint32_t freq_hz, uint8_t *freq1, uint8_t *freq2)
{
    if (freq_hz >= 902000000U && freq_hz <= 928000000U) {
        *freq1 = 0xE1U; *freq2 = 0xE9U; /* US915 / AU915 */
    } else if (freq_hz >= 863000000U && freq_hz <= 870000000U) {
        *freq1 = 0xD7U; *freq2 = 0xDBU; /* EU868 */
    } else if (freq_hz >= 779000000U && freq_hz <= 787000000U) {
        *freq1 = 0xC1U; *freq2 = 0xC5U; /* CN779 */
    } else if (freq_hz >= 470000000U && freq_hz <= 510000000U) {
        *freq1 = 0x75U; *freq2 = 0x81U; /* CN470 */
    } else if (freq_hz >= 430000000U && freq_hz <= 440000000U) {
        *freq1 = 0x6BU; *freq2 = 0x6FU; /* 433 MHz ISM */
    } else {
        /* Calibrate a local window for frequencies outside the common plans.
         * Parameters are 4 MHz steps; use odd endpoints around the carrier. */
        uint32_t lower = (freq_hz - 4000000U) / 4000000U;
        uint32_t upper = (freq_hz + 4000000U + 3999999U) / 4000000U;
        *freq1 = (uint8_t)((lower & 1U) ? lower : lower - 1U);
        *freq2 = (uint8_t)((upper & 1U) ? upper : upper + 1U);
    }
}

static esp_err_t sx1262_set_lora_sync_word(sx1262_t *dev, uint8_t sync_word)
{
    /* Each register carries one sync nibble above the control bits (0x4). */
    const uint8_t msb = (sync_word & 0xF0U) | 0x04U;
    const uint8_t lsb = ((sync_word & 0x0FU) << 4) | 0x04U;
    esp_err_t err = sx1262_write_register(dev, SX1262_REG_LORA_SYNC_WORD_MSB, &msb, 1);
    if (err != ESP_OK) {
        return err;
    }
    return sx1262_write_register(dev, SX1262_REG_LORA_SYNC_WORD_LSB, &lsb, 1);
}

static bool sx1262_is_lora(const solar_os_radio_config_t *config)
{
    return config != NULL && config->modulation == SOLAR_OS_RADIO_MODULATION_LORA;
}

static bool sx1262_sf_only(const sx1262_t *dev, const solar_os_radio_config_t *config)
{
    if (!dev->config_valid || !sx1262_is_lora(config) ||
        (dev->state != SOLAR_OS_RADIO_STATE_RX && dev->state != SOLAR_OS_RADIO_STATE_STANDBY) ||
        config->spreading_factor == dev->config.spreading_factor ||
        config->spreading_factor < 5 || config->spreading_factor > 12) {
        return false;
    }
    solar_os_radio_config_t next = *config;
    next.spreading_factor = dev->config.spreading_factor;
    if (next.rx_gain == SOLAR_OS_RADIO_RX_GAIN_DEFAULT) {
        next.rx_gain = SOLAR_OS_RADIO_RX_GAIN_POWER_SAVING;
    }
    return memcmp(&next, &dev->config, sizeof(next)) == 0;
}

esp_err_t sx1262_configure(sx1262_t *dev, const solar_os_radio_config_t *config)
{
    if (dev == NULL || config == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    uint32_t gfsk_bandwidth_hz = 0;
    uint8_t gfsk_bandwidth_code = 0;
    if (config->frequency_hz < 150000000U || config->frequency_hz > 960000000U ||
        (!sx1262_is_lora(config) &&
         !sx1262_gfsk_bandwidth(config->rx_bandwidth_hz, &gfsk_bandwidth_hz, &gfsk_bandwidth_code))) {
        return ESP_ERR_INVALID_ARG;
    }
    if (config->rx_gain != SOLAR_OS_RADIO_RX_GAIN_DEFAULT &&
        config->rx_gain != SOLAR_OS_RADIO_RX_GAIN_POWER_SAVING &&
        config->rx_gain != SOLAR_OS_RADIO_RX_GAIN_BOOSTED) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    esp_err_t err = sx1262_lock(dev);
    if (err != ESP_OK) {
        return err;
    }

    const bool lora = sx1262_is_lora(config);
    const bool sf_only = sx1262_sf_only(dev, config);
    /* Keep the oscillator running between RX windows. */
    const bool keep_xosc = sf_only && dev->state == SOLAR_OS_RADIO_STATE_RX;
    /* A partial write forces a complete configuration on the next try. */
    dev->config_valid = false;
    err = sx1262_set_standby(dev, keep_xosc ? SX1262_STANDBY_XOSC : SX1262_STANDBY_RC);
    if (sf_only) goto modulation;
    if (err == ESP_OK) {
        const uint8_t gain = config->rx_gain == SOLAR_OS_RADIO_RX_GAIN_BOOSTED ? 0x96U : 0x94U;
        err = sx1262_write_register(dev, SX1262_REG_RX_GAIN, &gain, 1);
    }
    if (err == ESP_OK) {
        const uint8_t regulator = dev->regulator_ldo ? SX1262_REGULATOR_LDO :
                                                       SX1262_REGULATOR_DC_DC;
        err = sx1262_transact(dev, SX1262_OP_SET_REGULATOR_MODE, &regulator, 1, NULL, 0);
    }
    if (err == ESP_OK && !dev->passive_crystal) {
        const uint8_t tcxo_params[4] = {
            SX1262_TCXO_VOLTAGE_3V0,
            (uint8_t)(SX1262_TCXO_DELAY_15625NS_UNITS >> 16),
            (uint8_t)(SX1262_TCXO_DELAY_15625NS_UNITS >> 8),
            (uint8_t)(SX1262_TCXO_DELAY_15625NS_UNITS & 0xFFU),
        };
        err = sx1262_transact(dev, SX1262_OP_SET_DIO3_AS_TCXO_CTRL, tcxo_params, sizeof(tcxo_params), NULL, 0);
    }
    if (err == ESP_OK) {
        const uint8_t calib_param = 0x7FU;
        err = sx1262_transact(dev, SX1262_OP_CALIBRATE, &calib_param, 1, NULL, 0);
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    if (err == ESP_OK) {
        uint8_t freq1 = 0U, freq2 = 0U;
        sx1262_image_calibration_bytes(config->frequency_hz, &freq1, &freq2);
        const uint8_t params[2] = {freq1, freq2};
        err = sx1262_transact(dev, SX1262_OP_CALIBRATE_IMAGE, params, sizeof(params), NULL, 0);
        if (err == ESP_OK) {
            dev->image_cal_min_hz = (uint32_t)freq1 * 4000000U;
            dev->image_cal_max_hz = (uint32_t)freq2 * 4000000U;
        }
    }
    if (err == ESP_OK) {
        const uint32_t freq_reg =
            (uint32_t)((((uint64_t)config->frequency_hz << 25) + (SX1262_FXTAL_HZ / 2)) / SX1262_FXTAL_HZ);
        const uint8_t params[4] = {
            (uint8_t)(freq_reg >> 24), (uint8_t)(freq_reg >> 16),
            (uint8_t)(freq_reg >> 8), (uint8_t)(freq_reg & 0xFFU),
        };
        err = sx1262_transact(dev, SX1262_OP_SET_RF_FREQUENCY, params, sizeof(params), NULL, 0);
    }
    if (err == ESP_OK) {
        const uint8_t packet_type = lora ? SX1262_PACKET_TYPE_LORA : SX1262_PACKET_TYPE_GFSK;
        err = sx1262_transact(dev, SX1262_OP_SET_PACKET_TYPE, &packet_type, 1, NULL, 0);
    }

modulation:
    /* Always recalculate LDRO and restore the receive length after TX. */
    if (err == ESP_OK) {
        if (lora) {
            const uint8_t sf = (config->spreading_factor >= 5 && config->spreading_factor <= 12)
                ? config->spreading_factor : 7U;
            const uint8_t bw = sx1262_lora_bandwidth_code(
                config->rx_bandwidth_hz != 0 ? config->rx_bandwidth_hz : 125000U);
            const uint8_t cr = (config->coding_rate_denominator >= 5 && config->coding_rate_denominator <= 8)
                ? (uint8_t)(config->coding_rate_denominator - 4U) : 1U;
            /* AUTO enables low-data-rate optimize wherever a symbol lasts longer
             * than 16 ms, the rule the other LoRa drivers use: SF11 and
             * SF12 at 125 kHz, SF12 at 250 kHz, and more as it narrows. */
            const uint64_t symbol_us = ((uint64_t)1U << sf) * 1000000ULL /
                sx1262_lora_bandwidth_hz(bw);
            const uint8_t low_dr_opt = solar_os_radio_low_data_rate(
                config, symbol_us > 16000ULL) ? 1U : 0U;
            const uint8_t params[4] = {sf, bw, cr, low_dr_opt};
            err = sx1262_transact(dev, SX1262_OP_SET_MODULATION_PARAMS, params, sizeof(params), NULL, 0);
        } else {
            const uint32_t bitrate_hz = config->bitrate_bps != 0 ? config->bitrate_bps : 4800U;
            const uint32_t br_reg = (uint32_t)((32ULL * SX1262_FXTAL_HZ) / bitrate_hz);
            const uint32_t fdev_hz = config->deviation_hz != 0 ? config->deviation_hz : 5000U;
            const uint32_t fdev_reg =
                (uint32_t)(((uint64_t)fdev_hz << 25) / SX1262_FXTAL_HZ);
            const uint8_t params[8] = {
                (uint8_t)(br_reg >> 16), (uint8_t)(br_reg >> 8), (uint8_t)(br_reg & 0xFFU),
                0x00U, /* no pulse shaping */
                gfsk_bandwidth_code,
                (uint8_t)(fdev_reg >> 16), (uint8_t)(fdev_reg >> 8), (uint8_t)(fdev_reg & 0xFFU),
            };
            err = sx1262_transact(dev, SX1262_OP_SET_MODULATION_PARAMS, params, sizeof(params), NULL, 0);
        }
    }
    if (err == ESP_OK) {
        const uint16_t preamble = sx1262_preamble_len(config);
        const uint8_t payload_len = (uint8_t)(config->payload_length != 0 ? config->payload_length : 1U);
        if (lora) {
            err = sx1262_lora_packet_params(dev, config, preamble, payload_len);
        } else {
            const uint16_t preamble_bits = (uint16_t)(preamble * 8U);
            const uint8_t sync_len_bits = (uint8_t)((config->sync_word_len != 0 ? config->sync_word_len : 1U) * 8U);
            const uint8_t params[9] = {
                (uint8_t)(preamble_bits >> 8), (uint8_t)(preamble_bits & 0xFFU),
                0x04U, /* 8-bit preamble detector */
                sync_len_bits,
                0x00U, /* no address filtering */
                config->variable_length ? 0x01U : 0x00U,
                payload_len,
                config->crc_enabled ? 0x02U : 0x00U, /* 2-byte CRC when enabled */
                0x00U, /* no whitening */
            };
            err = sx1262_transact(dev, SX1262_OP_SET_PACKET_PARAMS, params, sizeof(params), NULL, 0);
        }
    }
    if (sf_only) goto clear_irq;
    if (err == ESP_OK) {
        const uint8_t params[2] = {0x00U, 0x00U};
        err = sx1262_transact(dev, SX1262_OP_SET_BUFFER_BASE_ADDRESS, params, sizeof(params), NULL, 0);
    }
    int8_t power = (int8_t)config->tx_power_dbm;
    if (power > 22) power = 22;
    if (power < -17) power = -17;
    if (err == ESP_OK) {
        /* Datasheet Table "PA operating modes with optimal settings for SX1262":
         * paDutyCycle/hpMax must be picked per target power, not left at the
         * POR default, or output power (and PA operating margin) is wrong.
         * deviceSel=0x00 selects the SX1262 PA; paLut=0x01 is the only
         * defined value. */
        uint8_t pa_duty_cycle = 0x02U, hp_max = 0x02U;
        if (power >= 22) { pa_duty_cycle = 0x04U; hp_max = 0x07U; }
        else if (power >= 20) { pa_duty_cycle = 0x03U; hp_max = 0x05U; }
        else if (power >= 17) { pa_duty_cycle = 0x02U; hp_max = 0x03U; }
        const uint8_t pa_params[4] = {pa_duty_cycle, hp_max, 0x00U, 0x01U};
        err = sx1262_transact(dev, SX1262_OP_SET_PA_CONFIG, pa_params, sizeof(pa_params), NULL, 0);
    }
    if (err == ESP_OK) {
        const uint8_t params[2] = {(uint8_t)power, 0x04U /* 200 us ramp */};
        err = sx1262_transact(dev, SX1262_OP_SET_TX_PARAMS, params, sizeof(params), NULL, 0);
    }
    if (err == ESP_OK) {
        const uint8_t enable = 0x01U;
        err = sx1262_transact(dev, SX1262_OP_SET_DIO2_AS_RF_SWITCH_CTRL, &enable, 1, NULL, 0);
    }
    if (err == ESP_OK) {
        err = sx1262_set_dio_irq_params(dev, false);
    }
    if (err == ESP_OK && lora) {
        err = sx1262_set_lora_sync_word(dev, config->sync_word_len != 0 ? config->sync_word[0] : 0x12U);
    }

clear_irq:
    if (err == ESP_OK) {
        err = sx1262_clear_irq_status(dev, SX1262_IRQ_ALL);
    }
    if (err == ESP_OK) {
        dev->config = *config;
        dev->restore_rx_length = false;
        dev->discard_rx = false;
        dev->config_valid = true;
        if (!lora) dev->config.rx_bandwidth_hz = gfsk_bandwidth_hz;
        if (dev->config.rx_gain == SOLAR_OS_RADIO_RX_GAIN_DEFAULT) {
            dev->config.rx_gain = SOLAR_OS_RADIO_RX_GAIN_POWER_SAVING;
        }
        dev->state = SOLAR_OS_RADIO_STATE_STANDBY;
    }

    sx1262_unlock(dev);
    return err;
}

esp_err_t sx1262_set_state(sx1262_t *dev, solar_os_radio_state_t state)
{
    if (dev == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = sx1262_lock(dev);
    if (err != ESP_OK) {
        return err;
    }

    sx1262_invalidate_activity(dev);
    dev->check_pending_rx = false;
    if (state == SOLAR_OS_RADIO_STATE_SLEEP && dev->state == state) {
        err = sx1262_rx_enable(dev, false);
        sx1262_unlock(dev);
        return err;
    }

    switch (state) {
    case SOLAR_OS_RADIO_STATE_SLEEP: {
        const uint8_t param = 0x04U; /* warm start, retain config, no RTC wakeup */
        err = sx1262_transact(dev, SX1262_OP_SET_SLEEP, &param, 1, NULL, 0);
        if (err == ESP_OK) {
            dev->config_valid = false; /* Warm sleep does not retain RxGain. */
            dev->state = SOLAR_OS_RADIO_STATE_SLEEP;
            err = sx1262_rx_enable(dev, false);
        }
        break;
    }
    case SOLAR_OS_RADIO_STATE_STANDBY:
        err = sx1262_set_standby(dev, SX1262_STANDBY_RC);
        break;
    case SOLAR_OS_RADIO_STATE_RX: {
        if (dev->set_antenna_tx != NULL) {
            err = dev->set_antenna_tx(dev->antenna_ctx, false);
        }
        if (err == ESP_OK) {
            err = sx1262_start_rx(dev);
        }
        break;
    }
    case SOLAR_OS_RADIO_STATE_TX:
        err = sx1262_enter_tx(dev, NULL, NULL);
        break;
    case SOLAR_OS_RADIO_STATE_UNKNOWN:
    default:
        err = ESP_ERR_INVALID_ARG;
        break;
    }
    if (err == ESP_OK) {
        dev->state = state;
    }

    sx1262_unlock(dev);
    return err;
}

esp_err_t sx1262_get_status(sx1262_t *dev, solar_os_radio_status_t *status)
{
    if (dev == NULL || status == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = sx1262_lock(dev);
    if (err != ESP_OK) {
        return err;
    }
    memset(status, 0, sizeof(*status));
    status->state = dev->state;
    status->config = dev->config;
    if (dev->has_last_packet) {
        status->has_rssi = true;
        status->rssi_dbm = dev->last_rssi_dbm;
        status->has_snr = true;
        status->snr_db = dev->last_snr_db;
    }
    sx1262_unlock(dev);
    return ESP_OK;
}

esp_err_t sx1262_tune_rx(sx1262_t *dev, uint32_t frequency_hz, uint32_t *settle_ms)
{
    if (dev == NULL || settle_ms == NULL || frequency_hz < 150000000U ||
        frequency_hz > 960000000U) return ESP_ERR_INVALID_ARG;
    esp_err_t err = sx1262_lock(dev);
    if (err != ESP_OK) return err;
    if ((dev->state != SOLAR_OS_RADIO_STATE_RX && dev->state != SOLAR_OS_RADIO_STATE_STANDBY) ||
        dev->config.frequency_hz == 0) {
        sx1262_unlock(dev);
        return ESP_ERR_INVALID_STATE;
    }
    bool calibrate = dev->image_cal_min_hz == 0 ||
        frequency_hz < dev->image_cal_min_hz + 1000000U ||
        frequency_hz > dev->image_cal_max_hz - 1000000U;
    /* XOSC standby keeps the TCXO running between bins. RC standby and image
     * calibration are needed only when leaving the calibrated RF window. */
    err = sx1262_set_standby(dev, calibrate ? SX1262_STANDBY_RC : SX1262_STANDBY_XOSC);
    if (err == ESP_OK && calibrate) {
        uint8_t params[2];
        sx1262_image_calibration_bytes(frequency_hz, &params[0], &params[1]);
        err = sx1262_transact(dev, SX1262_OP_CALIBRATE_IMAGE, params, 2, NULL, 0);
        if (err == ESP_OK) {
            dev->image_cal_min_hz = (uint32_t)params[0] * 4000000U;
            dev->image_cal_max_hz = (uint32_t)params[1] * 4000000U;
            err = sx1262_set_standby(dev, SX1262_STANDBY_XOSC);
        }
    }
    if (err == ESP_OK) {
        uint32_t reg = (uint32_t)((((uint64_t)frequency_hz << 25) + SX1262_FXTAL_HZ / 2) / SX1262_FXTAL_HZ);
        uint8_t params[4] = {reg >> 24, reg >> 16, reg >> 8, reg};
        err = sx1262_transact(dev, SX1262_OP_SET_RF_FREQUENCY, params, 4, NULL, 0);
    }
    if (err == ESP_OK) err = sx1262_clear_irq_status(dev, SX1262_IRQ_ALL);
    if (err == ESP_OK && dev->set_antenna_tx != NULL) {
        err = dev->set_antenna_tx(dev->antenna_ctx, false);
    }
    if (err == ESP_OK) err = sx1262_enter_rx(dev);
    if (err == ESP_OK) {
        dev->config.frequency_hz = frequency_hz;
        dev->state = SOLAR_OS_RADIO_STATE_RX;
        uint32_t bw = dev->config.rx_bandwidth_hz ? dev->config.rx_bandwidth_hz : 125000U;
        uint32_t filter_ms = (32000U + bw - 1U) / bw;
        *settle_ms = filter_ms < 2U ? 2U : filter_ms;
    } else {
        dev->config_valid = false;
    }
    sx1262_unlock(dev);
    return err;
}

esp_err_t sx1262_read_rssi(sx1262_t *dev, int16_t *dbm)
{
    if (dev == NULL || dbm == NULL) return ESP_ERR_INVALID_ARG;
    esp_err_t err = sx1262_lock(dev);
    if (err != ESP_OK) return err;
    if (dev->state != SOLAR_OS_RADIO_STATE_RX) {
        err = ESP_ERR_INVALID_STATE;
    } else {
        /* opcode, status/NOP, RssiInst: one status byte precedes the value. */
        uint8_t response[2] = {0};
        err = sx1262_transact(dev, SX1262_OP_GET_RSSI_INST, NULL, 0, response, 2);
        if (err == ESP_OK) *dbm = -(int16_t)(response[1] / 2U);
    }
    sx1262_unlock(dev);
    return err;
}

static esp_err_t sx1262_guard_rx(sx1262_t *dev, uint32_t token, const solar_os_radio_tx_guard_t *guard)
{
    if (!sx1262_is_lora(&dev->config)) return ESP_ERR_NOT_SUPPORTED;
    if (dev->state != SOLAR_OS_RADIO_STATE_RX || !dev->activity_enabled ||
        dev->activity_token != token || dev->activity.state != SOLAR_OS_RADIO_ACTIVITY_CLEAR ||
        dev->activity.lost || dev->activity.sequence != guard->clear_sequence) {
        return ESP_ERR_INVALID_STATE;
    }
    if (esp_timer_get_time() >= guard->latest_start_us) return ESP_ERR_TIMEOUT;

    /* Check before stopping RX, then close the race with a second read
     * in standby. Never clear a pending IRQ or overwrite its shared FIFO. */
    uint16_t irq = 0;
    esp_err_t err = sx1262_get_irq_status(dev, &irq);
    if (err != ESP_OK) {
        sx1262_invalidate_activity(dev);
        return err;
    }
    if (irq) return ESP_ERR_INVALID_STATE;
    if (esp_timer_get_time() >= guard->latest_start_us) return ESP_ERR_TIMEOUT;
    err = sx1262_set_standby(dev, SX1262_STANDBY_XOSC);
    dev->check_pending_rx = true;
    if (err != ESP_OK) {
        dev->state = SOLAR_OS_RADIO_STATE_UNKNOWN;
        return err;
    }
    err = sx1262_get_irq_status(dev, &irq);
    if (err != ESP_OK) return err;
    if (irq) return ESP_ERR_INVALID_STATE;
    dev->check_pending_rx = false;
    return esp_timer_get_time() < guard->latest_start_us ? ESP_OK : ESP_ERR_TIMEOUT;
}

static esp_err_t sx1262_send_packet(sx1262_t *dev, const solar_os_radio_packet_t *packet,
                                    uint32_t timeout_ms, uint32_t token,
                                    const solar_os_radio_tx_guard_t *guard, solar_os_radio_tx_outcome_t *outcome)
{
    if (dev == NULL || packet == NULL || packet->len == 0 || packet->len > SX1262_MAX_PACKET_LEN) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = sx1262_lock(dev);
    if (err != ESP_OK) {
        return err;
    }

    if (guard) {
        err = sx1262_guard_rx(dev, token, guard);
        if (err != ESP_OK) {
            sx1262_unlock(dev);
            return err;
        }
    }
    dev->check_pending_rx = false;
    sx1262_invalidate_activity(dev);
    const bool lora = sx1262_is_lora(&dev->config);
    const uint8_t payload_len = (uint8_t)packet->len;
    if (err == ESP_OK) {
        if (lora) {
            const uint16_t preamble = guard ? sx1262_preamble_len(&dev->config) : dev->config.preamble_len;
            if (payload_len != dev->config.payload_length) dev->restore_rx_length = true;
            err = sx1262_lora_packet_params(dev, &dev->config, preamble, payload_len);
        } else {
            const uint16_t preamble_bits = (uint16_t)(dev->config.preamble_len * 8U);
            const uint8_t sync_len_bits = (uint8_t)((dev->config.sync_word_len != 0 ? dev->config.sync_word_len : 1U) * 8U);
            const uint8_t params[9] = {
                (uint8_t)(preamble_bits >> 8), (uint8_t)(preamble_bits & 0xFFU),
                0x04U, sync_len_bits, 0x00U,
                dev->config.variable_length ? 0x01U : 0x00U,
                payload_len,
                dev->config.crc_enabled ? 0x02U : 0x00U,
                0x00U,
            };
            err = sx1262_transact(dev, SX1262_OP_SET_PACKET_PARAMS, params, sizeof(params), NULL, 0);
        }
    }
    if (err == ESP_OK) {
        err = sx1262_clear_irq_status(dev, SX1262_IRQ_ALL);
    }
    const bool fifo_attempted = err == ESP_OK;
    if (fifo_attempted) {
        err = sx1262_write_buffer(dev, 0x00U, packet->data, packet->len);
    }
    if (err == ESP_OK) err = sx1262_enter_tx(dev, guard, outcome);
    const bool submitted = err == ESP_OK || (outcome && *outcome == SOLAR_OS_RADIO_TX_UNCERTAIN);
    if (err == ESP_OK) {
        dev->state = SOLAR_OS_RADIO_STATE_TX;
        const int64_t start = esp_timer_get_time();
        while (true) {
            uint16_t irq = 0U;
            err = sx1262_get_irq_status(dev, &irq);
            if (err != ESP_OK) {
                break;
            }
            if (irq & SX1262_IRQ_TX_DONE) {
                /* TxDone is conclusive even if cleanup subsequently fails. */
                if (outcome) *outcome = SOLAR_OS_RADIO_TX_DONE;
                const esp_err_t clear = sx1262_clear_irq_status(dev, SX1262_IRQ_ALL);
                if (outcome) err = clear;
                break;
            }
            if (irq & SX1262_IRQ_TIMEOUT) {
                (void)sx1262_clear_irq_status(dev, SX1262_IRQ_ALL);
                err = ESP_ERR_TIMEOUT;
                break;
            }
            if (esp_timer_get_time() - start >= (int64_t)timeout_ms * 1000) {
                err = ESP_ERR_TIMEOUT;
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(SX1262_POLL_INTERVAL_MS));
        }
    }
    if (submitted) {
        const esp_err_t standby = sx1262_set_standby(dev, SX1262_STANDBY_RC);
        if (standby != ESP_OK) dev->state = SOLAR_OS_RADIO_STATE_UNKNOWN;
        if (outcome && err == ESP_OK) err = standby;
    } else if (lora && (dev->state == SOLAR_OS_RADIO_STATE_RX || dev->state == SOLAR_OS_RADIO_STATE_UNKNOWN)) {
        /* TX and RX share the FIFO. Even a failed write may have overwritten RX data. */
        if (fifo_attempted) dev->discard_rx = true;
        dev->check_pending_rx = !dev->discard_rx && dev->state == SOLAR_OS_RADIO_STATE_RX;
        dev->state = SOLAR_OS_RADIO_STATE_UNKNOWN;
    }

    sx1262_unlock(dev);
    return err;
}

esp_err_t sx1262_send(sx1262_t *dev, const solar_os_radio_packet_t *packet, uint32_t timeout_ms)
{
    return sx1262_send_packet(dev, packet, timeout_ms, 0, NULL, NULL);
}

esp_err_t sx1262_send_guarded(sx1262_t *dev, uint32_t token, const solar_os_radio_packet_t *packet,
                              const solar_os_radio_tx_guard_t *guard, solar_os_radio_tx_outcome_t *outcome)
{
    if (!outcome) return ESP_ERR_INVALID_ARG;
    *outcome = SOLAR_OS_RADIO_TX_NOT_STARTED;
    if (!guard || !token || !guard->clear_sequence) return ESP_ERR_INVALID_ARG;
    return sx1262_send_packet(dev, packet, guard->timeout_ms, token, guard, outcome);
}

esp_err_t sx1262_send_stream(sx1262_t *dev, const uint8_t *data, size_t len, uint32_t timeout_ms)
{
    if (data == NULL || len == 0 || len > SX1262_MAX_PACKET_LEN) {
        return ESP_ERR_INVALID_ARG;
    }
    solar_os_radio_packet_t packet = {0};
    packet.len = len;
    memcpy(packet.data, data, len);
    return sx1262_send(dev, &packet, timeout_ms);
}

/* IRQ bits latch events, not their order or count. Only associate a packet
 * with a start observed on an earlier poll. Never infer idle from silence
 * after a lost observation or an unfinished preamble. */
static void sx1262_observe(sx1262_t *dev, uint32_t token, uint16_t irq, bool failed)
{
    solar_os_radio_activity_t *a = &dev->activity;
    const bool fresh = dev->activity_token != token;
    const bool busy = !fresh && a->state == SOLAR_OS_RADIO_ACTIVITY_BUSY;
    const bool preamble = (irq & SX1262_IRQ_PREAMBLE_DETECTED) != 0;
    const bool start = preamble || (irq & SX1262_IRQ_HEADER_VALID);
    const bool done = (irq & SX1262_IRQ_RX_DONE) != 0;
    const bool aborted = (irq & (SX1262_IRQ_HEADER_ERR | SX1262_IRQ_TIMEOUT)) != 0;
    const bool end = done || aborted || (irq & SX1262_IRQ_CRC_ERR);
    solar_os_radio_activity_state_t state = a->state;
    if (fresh && state == SOLAR_OS_RADIO_ACTIVITY_BUSY) state = SOLAR_OS_RADIO_ACTIVITY_UNKNOWN;
    a->packet_sequence = 0;
    if (failed || (end && (preamble || !busy)) || (done && aborted)) {
        state = SOLAR_OS_RADIO_ACTIVITY_UNKNOWN;
    } else if (end) {
        state = SOLAR_OS_RADIO_ACTIVITY_CLEAR;
        if (done && !(irq & SX1262_IRQ_CRC_ERR)) a->packet_sequence = a->sequence;
    } else if (start) {
        state = SOLAR_OS_RADIO_ACTIVITY_BUSY;
    }
    if (fresh || state != a->state || preamble || end || failed) {
        a->lost = state == SOLAR_OS_RADIO_ACTIVITY_UNKNOWN || (busy && preamble);
        a->state = state;
        a->since_us = esp_timer_get_time();
        if (++a->sequence == 0) a->sequence++;
        dev->activity_token = token;
    }
}

static esp_err_t sx1262_receive_packet(sx1262_t *dev, solar_os_radio_packet_t *packet,
                                       uint32_t timeout_ms, uint32_t token,
                                       solar_os_radio_activity_t *activity)
{
    if (dev == NULL || packet == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = sx1262_lock(dev);
    if (err != ESP_OK) {
        return err;
    }
    memset(packet, 0, sizeof(*packet));
    if (activity && !sx1262_is_lora(&dev->config)) {
        sx1262_unlock(dev);
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (dev->irq_mask_unknown || dev->activity_enabled != (activity != NULL)) {
        /* Opting in during RX cannot establish when a pending packet began.
         * Preserve RX and its flags until we observe a complete interval. */
        sx1262_invalidate_activity(dev);
        err = sx1262_set_dio_irq_params(dev, activity != NULL);
        if (err != ESP_OK) {
            sx1262_unlock(dev);
            return err;
        }
    }

    /* A packet may have completed during TX setup. Drain it once before rearming RX. */
    const bool interrupted = dev->check_pending_rx;
    uint16_t irq = 0;
    if (interrupted) {
        err = sx1262_get_irq_status(dev, &irq);
        if (err != ESP_OK) {
            sx1262_unlock(dev);
            return err;
        }
    }
    const bool drain = (irq & SX1262_IRQ_RX_DONE) != 0;

    /* This is a poll, not a session: the meshcore job (and any other caller
     * doing continuous listening) calls receive() repeatedly, typically with
     * timeout_ms == 0 meaning "check right now, don't block". Only the first
     * such call after attach/send/etc should arm the radio - re-issuing
     * SetRx on every poll, or dropping to standby whenever nothing arrived,
     * would make the chip spend nearly all of its time NOT listening and it
     * would rarely if ever get far enough into a preamble to decode a
     * packet. SX126x Rx Continuous mode automatically re-arms after each
     * received packet in hardware, so once armed here we only touch the
     * operating mode again if the caller (via set_state) asks us to. This
     * mirrors rfm95_receive_lora_locked's "only enter RX if not already
     * there, never fall back to standby" contract. */
    if (!drain && dev->state != SOLAR_OS_RADIO_STATE_RX) {
        if (!dev->discard_rx) err = sx1262_clear_irq_status(dev, SX1262_IRQ_ALL);
        if (err == ESP_OK && dev->set_antenna_tx != NULL) {
            err = dev->set_antenna_tx(dev->antenna_ctx, false);
        }
        if (err == ESP_OK) {
            err = sx1262_start_rx(dev);
        }
        if (err != ESP_OK) {
            sx1262_unlock(dev);
            return err;
        }
        dev->state = SOLAR_OS_RADIO_STATE_RX;
    }

    const int64_t start = esp_timer_get_time();
    bool rx_done = false;
    while (true) {
        if (!drain) err = sx1262_get_irq_status(dev, &irq);
        if (err != ESP_OK) {
            break;
        }
        /* Acknowledge only the observed flags. Recheck below for races. */
        if (activity && irq) {
            err = sx1262_clear_irq_status(dev, irq);
            if (err != ESP_OK) break;
        }
        if (irq & SX1262_IRQ_RX_DONE) {
            dev->check_pending_rx = false;
            rx_done = true;
            packet->crc_ok = (irq & SX1262_IRQ_CRC_ERR) == 0U;
            if (!activity) (void)sx1262_clear_irq_status(dev, SX1262_IRQ_ALL);
            break;
        }
        if (activity) break;
        if ((uint32_t)((esp_timer_get_time() - start) / 1000) >= timeout_ms) {
            err = ESP_ERR_TIMEOUT;
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(SX1262_POLL_INTERVAL_MS));
    }
    /* Deliberately no SetStandby here on any path, success or timeout: the
     * radio stays in Rx Continuous, ready for the next poll or the next
     * packet, exactly as it was before this call. */

    if (rx_done && err == ESP_OK) {
        /* Both "Get" responses below carry a leading status byte before the
         * real data, same as GetIrqStatus - see sx1262_get_irq_status(). */
        uint8_t status_resp[3] = {0};
        err = sx1262_transact(dev, SX1262_OP_GET_RX_BUFFER_STATUS, NULL, 0, status_resp, 3);
        size_t payload_len = 0;
        uint8_t start_ptr = 0;
        if (err == ESP_OK) {
            payload_len = status_resp[1];
            start_ptr = status_resp[2];
            if (payload_len > SOLAR_OS_RADIO_PACKET_MAX) {
                payload_len = SOLAR_OS_RADIO_PACKET_MAX;
            }
            err = sx1262_read_buffer(dev, start_ptr, packet->data, payload_len);
        }
        if (err == ESP_OK) {
            packet->len = payload_len;
            uint8_t pkt_status[4] = {0};
            if (sx1262_transact(dev, SX1262_OP_GET_PACKET_STATUS, NULL, 0, pkt_status, 4) == ESP_OK) {
                if (sx1262_is_lora(&dev->config)) {
                    packet->has_rssi = true;
                    packet->rssi_dbm = (int16_t)(-((int16_t)pkt_status[1]) / 2);
                    packet->has_snr = true;
                    packet->snr_db = (int16_t)(((int8_t)pkt_status[2]) / 4);
                    dev->last_rssi_dbm = packet->rssi_dbm;
                    dev->last_snr_db = packet->snr_db;
                    dev->has_last_packet = true;
                } else {
                    packet->has_rssi = true;
                    packet->rssi_dbm = (int16_t)(-((int16_t)pkt_status[1]) / 2);
                    dev->last_rssi_dbm = packet->rssi_dbm;
                    dev->has_last_packet = true;
                }
            }
        }
    }

    if (activity) {
        /* A second start can share a bit being cleared. Recheck for a
         * completion across the acknowledgement and for FIFO replacement
         * during a read. Leave new flags for the next poll. */
        uint16_t pending = 0;
        if (irq && err == ESP_OK) {
            err = sx1262_get_irq_status(dev, &pending);
        }
        if (err != ESP_OK || (pending & (SX1262_IRQ_RX_DONE | SX1262_IRQ_CRC_ERR))) {
            memset(packet, 0, sizeof(*packet));
            rx_done = false;
        }
        sx1262_observe(dev, token, irq, interrupted || err != ESP_OK || pending != 0);
        *activity = dev->activity;
        if (err == ESP_OK && !rx_done) err = ESP_ERR_TIMEOUT;
    }
    sx1262_unlock(dev);
    return err;
}

esp_err_t sx1262_receive(sx1262_t *dev, solar_os_radio_packet_t *packet, uint32_t timeout_ms)
{
    return sx1262_receive_packet(dev, packet, timeout_ms, 0, NULL);
}

esp_err_t sx1262_receive_activity(sx1262_t *dev, uint32_t token, solar_os_radio_packet_t *packet,
                                  solar_os_radio_activity_t *activity)
{
    if (!token || !activity) return ESP_ERR_INVALID_ARG;
    *activity = (solar_os_radio_activity_t){0};
    return sx1262_receive_packet(dev, packet, 0, token, activity);
}
