#include "cst328.h"

#include <string.h>

#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "solar_os_buses.h"

#define CST328_XFER_TIMEOUT_MS 100
/* Hynitron stretches SCL while preparing command responses. */
#define CST328_SCL_WAIT_US 50000U
#define CST3XX_HEADER_BYTES 7U
#define CST3XX_MAX_POINTS 5U
#define CST3530_HEADER_BYTES 9U
#define CST3530_MAX_POINTS 5U
#define CST3530_INFO_BYTES 50U
#define CST226_FRAME_BYTES 28U
#define CST226_MAX_POINTS 5U

static const char *TAG = "cst328";
static bool cst328_ready;
static char cst328_i2c_bus[SOLAR_OS_BUS_NAME_MAX];
static uint8_t cst328_address;
static cst328_protocol_t cst328_protocol;

/* Chip I/O runs with the selected I2C bus pinned and locked, so a concurrent bus
 * user cannot invalidate the chip's command context between commands. Reads
 * run as ONE transaction: splitting a streaming read into chunks at the bus
 * layer breaks the chip's answer (verified on the device). */
static esp_err_t command_write(i2c_master_dev_handle_t dev, const uint8_t *data, size_t length)
{
    return i2c_master_transmit(dev, data, length, CST328_XFER_TIMEOUT_MS);
}

/* Chip I/O: Hynitron commands use a two- or four-byte register address
 * followed by the payload or the response. The address write must finish
 * with a stop before the read starts: with a repeated start this chip
 * returns garbage (observed on the device, see the Phone-OS issue notes),
 * so the identify read is a separate transaction after a short delay. */
static esp_err_t command_read(i2c_master_dev_handle_t dev,
                              const uint8_t *reg, size_t reg_length,
                              uint8_t *data, size_t length)
{
    esp_err_t ret = command_write(dev, reg, reg_length);
    if (ret != ESP_OK) return ret;
    esp_rom_delay_us(200);
    return i2c_master_receive(dev, data, length, CST328_XFER_TIMEOUT_MS);
}


/* CST66xx/CST3530: records start at byte 4, hardware keys first. x spans the
 * low byte plus the top nibble of the detail byte, y the next byte plus the
 * bottom nibble; only event values other than zero count as contact. */
esp_err_t cst328_parse_cst3530_frame(const uint8_t *data, size_t length,
                                     cst328_sample_t *sample)
{
    if (data == NULL || sample == NULL || length < CST3530_HEADER_BYTES) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(sample, 0, sizeof(*sample));
    if (data[2] != 0xFF || data[3] == 0) {
        return ESP_ERR_NOT_FOUND;
    }
    const unsigned fingers = data[3] & 0x0FU;
    const unsigned keys = (data[3] >> 4) & 0x0FU;
    if (fingers == 0 || fingers > CST3530_MAX_POINTS) {
        return ESP_ERR_NOT_FOUND;
    }
    if ((size_t)4 + (fingers + keys) * 5U > length) {
        return ESP_ERR_INVALID_ARG;
    }
    uint16_t sum = 0x55;
    for (unsigned i = 0; i < (fingers + keys) * 5U; ++i) {
        sum += data[4 + i];
    }
    const uint16_t stored = (uint16_t)(data[0] | ((uint16_t)data[1] << 8));
    if (sum != stored) {
        return ESP_ERR_NOT_FOUND;
    }
    const unsigned record = 4U + keys * 5U;
    const uint8_t id_event = data[record + 4];
    if ((id_event >> 4) == 0) {
        return ESP_ERR_NOT_FOUND;
    }
    sample->touched = true;
    sample->x = (uint16_t)(data[record] +
        ((uint16_t)(data[record + 3] & 0x0FU) << 8));
    sample->y = (uint16_t)(data[record + 1] +
        ((uint16_t)(data[record + 3] & 0xF0U) << 4));
    sample->pressure = data[record + 2];
    sample->id = (uint8_t)(id_event & 0x0FU);
    return ESP_OK;
}

/* CST3xx: contact is the event nibble 0x06 inside the first record's
 * id/event byte; the trailing bytes of a multi-point frame are drained
 * before the pointer clear. */
esp_err_t cst328_parse_cst3xx_frame(const uint8_t *data, size_t length,
                                    cst328_sample_t *sample)
{
    if (data == NULL || sample == NULL || length < CST3XX_HEADER_BYTES) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(sample, 0, sizeof(*sample));
    if (data[6] != 0xAB || data[0] == 0xAB) {
        return ESP_ERR_NOT_FOUND;
    }
    if ((data[5] & 0x80) != 0) {
        return ESP_ERR_NOT_FOUND;
    }
    const unsigned fingers = data[5] & 0x7FU;
    if (fingers == 0 || fingers > CST3XX_MAX_POINTS) {
        return ESP_ERR_NOT_FOUND;
    }
    const unsigned index = 0;
    const uint8_t id_event = data[index];
    if ((id_event & 0x0FU) != 0x06) {
        return ESP_ERR_NOT_FOUND;
    }
    sample->touched = true;
    sample->x = (uint16_t)(((uint16_t)data[index + 1] << 4) +
        ((data[index + 3] >> 4) & 0x0FU));
    sample->y = (uint16_t)(((uint16_t)data[index + 2] << 4) +
        (data[index + 3] & 0x0FU));
    sample->pressure = data[index + 4];
    sample->id = (uint8_t)((id_event >> 4) & 0x0FU);
    return ESP_OK;
}

/* CST226 family: idle frames carry 0xAB markers; the first record is seven
 * bytes and contact is any event nibble other than zero. */
esp_err_t cst328_parse_cst226_frame(const uint8_t *data, size_t length,
                                    cst328_sample_t *sample)
{
    if (data == NULL || sample == NULL || length < CST226_FRAME_BYTES) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(sample, 0, sizeof(*sample));
    if (data[0] == 0x83 && data[1] == 0x17 && data[5] == 0xAB) {
        return ESP_ERR_NOT_FOUND;
    }
    if (data[6] == 0xAB || data[0] == 0xAB ||
        data[0] == 0x00 || data[5] == 0x80) {
        return ESP_ERR_NOT_FOUND;
    }
    const unsigned count = data[5] & 0x7FU;
    if (count == 0 || count > CST226_MAX_POINTS) {
        return ESP_ERR_NOT_FOUND;
    }
    const unsigned index = 0;
    sample->touched = true;
    sample->x = (uint16_t)(((uint16_t)data[index + 1] << 4) +
        ((data[index + 3] >> 4) & 0x0FU));
    sample->y = (uint16_t)(((uint16_t)data[index + 2] << 4) +
        (data[index + 3] & 0x0FU));
    sample->pressure = data[index + 4];
    sample->id = (uint8_t)((data[index] & 0xF0U) >> 4);
    return ESP_OK;
}

static bool plausible_resolution(uint16_t x, uint16_t y)
{
    return x >= 16 && x <= 2048 && y >= 16 && y <= 2048;
}

/* CST66xx/CST3530: after the 0xCACA identity, the normal-mode sequence
 * enables the sensor keys as well as fingers (confirmed on the device;
 * nobody documents the individual commands, so the vendor sequence stands). */
static esp_err_t normal_mode_sequence(i2c_master_dev_handle_t dev)
{
    const uint8_t leave_bootloader[4] = {0xD0, 0x00, 0x04, 0x00};
    esp_err_t err = command_write(dev, leave_bootloader, sizeof(leave_bootloader));
    vTaskDelay(pdMS_TO_TICKS(1));
    if (err == ESP_OK) err = command_write(dev, leave_bootloader, sizeof(leave_bootloader));
    if (err == ESP_OK) err = command_write(dev, (uint8_t[4]){0xD0, 0x00, 0x00, 0x00}, 4);
    if (err == ESP_OK) err = command_write(dev, (uint8_t[4]){0xD0, 0x00, 0x0C, 0x00}, 4);
    if (err == ESP_OK) err = command_write(dev, (uint8_t[4]){0xD0, 0x00, 0x01, 0x00}, 4);
    return err;
}

/* Probe order and framing follow LilyGO's production HynTouch driver. */
static esp_err_t probe_cst3530(i2c_master_dev_handle_t dev, uint16_t *resolution_x, uint16_t *resolution_y)
{
    /* Manual-exact identify (verified on the device): the exit-boot prefix
     * twice, then the info read as one transaction. The three normal-mode
     * commands only run AFTER the signature; sent before the read they
     * break it. */
    const uint8_t disable_lp[4] = {0xD0, 0x00, 0x04, 0x00};
    const uint8_t info[4] = {0xD0, 0x03, 0x00, 0x00};
    uint8_t last_read[6] = {0};
    esp_err_t last_err = ESP_OK;
    for (unsigned attempt = 0; attempt < 5; ++attempt) {
        esp_err_t err = command_write(dev, disable_lp, sizeof(disable_lp));
        vTaskDelay(pdMS_TO_TICKS(1));
        if (err == ESP_OK) err = command_write(dev, disable_lp, sizeof(disable_lp));
        vTaskDelay(pdMS_TO_TICKS(1));
        if (err == ESP_OK) {
            uint8_t data[CST3530_INFO_BYTES] = {0};
            err = command_read(dev, info, sizeof(info), data, sizeof(data));
            last_err = err;
            if (err == ESP_OK) memcpy(last_read, data, sizeof(last_read));
            if (err == ESP_OK && data[2] == 0xCA && data[3] == 0xCA) {
                *resolution_x = (uint16_t)(((uint16_t)data[29] << 8) | data[28]);
                *resolution_y = (uint16_t)(((uint16_t)data[31] << 8) | data[30]);
                return normal_mode_sequence(dev);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
        (void)command_write(dev, disable_lp, sizeof(disable_lp));
    }
    ESP_LOGW(TAG, "cst66xx identify failed (last err %s), last info read: %02x %02x %02x %02x %02x %02x",
             esp_err_to_name(last_err),
             last_read[0], last_read[1], last_read[2], last_read[3], last_read[4], last_read[5]);
    return ESP_ERR_NOT_FOUND;
}

static esp_err_t probe_cst3xx(i2c_master_dev_handle_t dev, uint16_t *resolution_x, uint16_t *resolution_y,
                              uint16_t *chip_type)
{
    const uint8_t mode_enter[2] = {0xD1, 0x01};
    const uint8_t info[2] = {0xD1, 0xF4};
    const uint8_t soft_reset[2] = {0xD1, 0x0E};
    uint8_t last_read[8] = {0};
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        /* The factory HynTouch dance restarts the chip firmware (soft reset,
         * then the boot wait) before the tpinfo read; without it a chip
         * wedged by other framing probes answers garbage. */
        if (attempt > 0) {
            esp_err_t reset_err = command_write(dev, soft_reset, sizeof(soft_reset));
            if (reset_err != ESP_OK) return reset_err;
            vTaskDelay(pdMS_TO_TICKS(50));
        }
        esp_err_t err = command_write(dev, mode_enter, sizeof(mode_enter));
        vTaskDelay(pdMS_TO_TICKS(2));
        if (err == ESP_OK) {
            uint8_t data[CST226_FRAME_BYTES] = {0};
            err = command_read(dev, info, sizeof(info), data, sizeof(data));
            if (err == ESP_OK) {
                memcpy(last_read, data, 6);
                last_read[6] = data[18];
                last_read[7] = data[19];
            }
            if (err == ESP_OK) {
                const uint16_t x = (uint16_t)(((uint16_t)data[5] << 8) | data[4]);
                const uint16_t y = (uint16_t)(((uint16_t)data[7] << 8) | data[6]);
                const uint16_t type = (uint16_t)(((uint16_t)data[19] << 8) | data[18]);
                if (type != 0 && type != 0xFFFF &&
                    plausible_resolution(x, y)) {
                    *resolution_x = x;
                    *resolution_y = y;
                    *chip_type = type;
                    return ESP_OK;
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    ESP_LOGW(TAG, "cst3xx identify failed, tpinfo: %02x %02x %02x %02x %02x %02x .. %02x %02x",
             last_read[0], last_read[1], last_read[2], last_read[3], last_read[4], last_read[5], last_read[6], last_read[7]);
    return ESP_ERR_NOT_FOUND;
}

static esp_err_t probe_cst226(i2c_master_dev_handle_t dev, uint16_t *resolution_x, uint16_t *resolution_y,
                              uint16_t *chip_type)
{
    const uint8_t mode_enter[2] = {0xD1, 0x01};
    const uint8_t checkcode[2] = {0xD1, 0xFC};
    const uint8_t type_cmd[2] = {0xD2, 0x04};
    const uint8_t mode_exit[2] = {0xD1, 0x09};
    uint8_t last_read[4] = {0};
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        esp_err_t err = command_write(dev, mode_enter, sizeof(mode_enter));
        if (err == ESP_OK) vTaskDelay(pdMS_TO_TICKS(10));
        uint8_t data[4] = {0};
        if (err == ESP_OK) err = command_read(dev, checkcode, sizeof(checkcode),
                                              data, sizeof(data));
        if (err == ESP_OK) memcpy(last_read, data, sizeof(last_read));
        if (err == ESP_OK) {
            const uint32_t code = ((uint32_t)data[3] << 24) |
                ((uint32_t)data[2] << 16) | ((uint32_t)data[1] << 8) | data[0];
            if ((code & 0xFFFF0000U) != 0xCACA0000U) {
                err = ESP_ERR_NOT_FOUND;
            }
        }
        if (err == ESP_OK) err = command_read(dev, type_cmd, sizeof(type_cmd),
                                              data, sizeof(data));
        if (err == ESP_OK) {
            const uint16_t type = (uint16_t)(((uint16_t)data[3] << 8) | data[2]);
            if (type == 0x48 || type == 0xA8 || type == 0x3240) {
                *chip_type = type;
            } else {
                err = ESP_ERR_NOT_FOUND;
            }
        }
        if (err == ESP_OK) {
            uint8_t resolution[4] = {0};
            err = command_read(dev, (uint8_t[2]){0xD1, 0xF8}, 2,
                               resolution, sizeof(resolution));
            if (err == ESP_OK) {
                *resolution_x = (uint16_t)(((uint16_t)resolution[1] << 8) | resolution[0]);
                *resolution_y = (uint16_t)(((uint16_t)resolution[3] << 8) | resolution[2]);
            }
        }
        (void)command_write(dev, mode_exit, sizeof(mode_exit));
        if (err == ESP_OK) {
            return ESP_OK;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    ESP_LOGW(TAG, "cst226se identify failed, checkcode: %02x %02x %02x %02x",
             last_read[0], last_read[1], last_read[2], last_read[3]);
    return ESP_ERR_NOT_FOUND;
}

static esp_err_t identify_device(i2c_master_dev_handle_t dev, void *context)
{
    (void)context;
    uint16_t resolution_x = 0, resolution_y = 0, chip_type = 0;
    /* Probe order mirrors the factory HynTouch driver: the T-Deck Max part is
     * a CST66xx-family Hynitron (cst66xx is first in the vendor's probe list
     * and its identify carries the full normal-mode entry). The whole
     * identify holds the I2C bus mutex: the command sequence is
     * timing-sensitive and a concurrent bus user (the IMU's firmware upload)
     * interleaving between its commands invalidates the chip's command
     * context. The bus service owns the lock and device handle. */
    esp_err_t err = probe_cst3530(dev, &resolution_x, &resolution_y);
    if (err == ESP_OK) {
        cst328_protocol = CST328_PROTOCOL_CST3530;
    } else {
        err = probe_cst3xx(dev, &resolution_x, &resolution_y, &chip_type);
        if (err == ESP_OK) {
            cst328_protocol = CST328_PROTOCOL_CST3XX;
        } else {
            err = probe_cst226(dev, &resolution_x, &resolution_y, &chip_type);
            if (err == ESP_OK) cst328_protocol = CST328_PROTOCOL_CST226;
        }
    }
    if (err != ESP_OK) {
        return err;
    }
    ESP_LOGI(TAG, "Hynitron touch ready (protocol %d): chip type 0x%02x, sensor %" PRIu16 "x%" PRIu16,
             (int)cst328_protocol, chip_type, resolution_x, resolution_y);
    return ESP_OK;
}

esp_err_t cst328_init(const char *i2c_bus, uint8_t address, int reset_pin,
                      int irq_pin)
{
    if (i2c_bus == NULL || i2c_bus[0] == '\0' ||
        address != CST328_ADDRESS ||
        reset_pin < -1 || reset_pin >= 64 ||
        irq_pin < 0 || irq_pin >= 64) {
        return ESP_ERR_INVALID_ARG;
    }
    if (cst328_ready) {
        return strcmp(cst328_i2c_bus, i2c_bus) == 0 &&
                cst328_address == address
            ? ESP_OK
            : ESP_ERR_INVALID_STATE;
    }
    /* Bind the target bus and address BEFORE probing: the probe helpers
     * address the chip through these globals, and leaving them unset until
     * the successful attach sent every identify command to address 0. */
    strlcpy(cst328_i2c_bus, i2c_bus, sizeof(cst328_i2c_bus));
    cst328_address = address;

    if (reset_pin >= 0) {
        const gpio_config_t output = {
            .pin_bit_mask = 1ULL << (uint32_t)reset_pin,
            .mode = GPIO_MODE_OUTPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        ESP_RETURN_ON_ERROR(gpio_config(&output), TAG, "reset pin config failed");
        ESP_RETURN_ON_ERROR(gpio_set_level(reset_pin, 0),
                            TAG,
                            "reset low failed");
        vTaskDelay(pdMS_TO_TICKS(10));
        ESP_RETURN_ON_ERROR(gpio_set_level(reset_pin, 1),
                            TAG,
                            "reset high failed");
        vTaskDelay(pdMS_TO_TICKS(200));
    }

    const gpio_config_t input = {
        .pin_bit_mask = 1ULL << (uint32_t)irq_pin,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&input), TAG, "interrupt pin config failed");

    ESP_RETURN_ON_ERROR(solar_os_bus_i2c_probe(i2c_bus, address), TAG,
                        "probe failed");
    ESP_RETURN_ON_ERROR(solar_os_bus_i2c_with_device(i2c_bus, address,
        CST328_SCL_WAIT_US, identify_device, NULL), TAG, "identify failed");
    cst328_ready = true;
    return ESP_OK;
}

/* The polling worker also keeps its command and response in one locked sequence. */
static esp_err_t bus_command_read(i2c_master_dev_handle_t dev,
                                  const uint8_t *reg, size_t reg_length,
                                  uint8_t *data, size_t length)
{
    esp_err_t ret = command_write(dev, reg, reg_length);
    if (ret != ESP_OK) return ret;
    esp_rom_delay_us(200);
    while (length) {
        const size_t chunk = length < 32U ? length : 32U;
        ret = i2c_master_receive(dev, data, chunk, CST328_XFER_TIMEOUT_MS);
        if (ret != ESP_OK) return ret;
        data += chunk;
        length -= chunk;
    }
    return ESP_OK;
}

static esp_err_t read_cst3530(i2c_master_dev_handle_t dev, cst328_sample_t *sample)
{
    const uint8_t read_cmd[4] = {0xD0, 0x07, 0x00, 0x00};
    uint8_t frame[64] = {0};
    for (unsigned attempt = 0; attempt < 2; ++attempt) {
        esp_err_t err = bus_command_read(dev, read_cmd, sizeof(read_cmd),
                                         frame, CST3530_HEADER_BYTES);
        if (err != ESP_OK) return err;
        const unsigned fingers = frame[3] & 0x0FU;
        const unsigned keys = (frame[3] >> 4) & 0x0FU;
        const unsigned total = fingers + keys;
        if (total > CST3530_MAX_POINTS) {
            (void)command_write(dev, (uint8_t[4]){0xD0, 0x00, 0x02, 0xAB}, 4);
            return ESP_ERR_INVALID_RESPONSE;
        }
        if (total > 1) {
            err = i2c_master_receive(dev, frame + CST3530_HEADER_BYTES,
                                     (size_t)(total - 1U) * 5U, CST328_XFER_TIMEOUT_MS);
            if (err != ESP_OK) return err;
        }
        const esp_err_t parsed = cst328_parse_cst3530_frame(frame,
            (size_t)CST3530_HEADER_BYTES + (total > 1 ? (size_t)(total - 1U) * 5U : 0),
            sample);
        (void)command_write(dev, (uint8_t[4]){0xD0, 0x00, 0x02, 0xAB}, 4);
        if (parsed != ESP_ERR_NOT_FOUND) return parsed;
    }
    return ESP_OK;
}

static esp_err_t read_cst3xx(i2c_master_dev_handle_t dev, cst328_sample_t *sample)
{
    const uint8_t status[2] = {0xD0, 0x00};
    const uint8_t points[2] = {0xD0, 0x07};
    uint8_t frame[CST3XX_HEADER_BYTES + 4U * 5U + 1U] = {0};
    esp_err_t err = bus_command_read(dev, status, sizeof(status),
                                     frame, CST3XX_HEADER_BYTES);
    if (err != ESP_OK) return err;
    const unsigned fingers = frame[5] & 0x7FU;
    if (fingers > 1 && fingers <= CST3XX_MAX_POINTS) {
        uint8_t tail[4U * 5U + 1U];
        err = bus_command_read(dev, points, sizeof(points), tail,
                               (size_t)(fingers - 1U) * 5U + 1U);
        if (err != ESP_OK) return err;
        memcpy(frame + 5U, tail, (size_t)(fingers - 1U) * 5U + 1U);
    }
    const esp_err_t parsed = cst328_parse_cst3xx_frame(frame, sizeof(frame), sample);
    /* The clear covers both idle and reported frames, matching the vendor. */
    (void)command_write(dev, (uint8_t[3]){0xD0, 0x00, 0xAB}, 3);
    return parsed == ESP_OK || parsed == ESP_ERR_NOT_FOUND ? ESP_OK : parsed;
}

static esp_err_t read_cst226(i2c_master_dev_handle_t dev, cst328_sample_t *sample)
{
    uint8_t data[CST226_FRAME_BYTES] = {0};
    const uint8_t reg = 0x00;
    ESP_RETURN_ON_ERROR(i2c_master_transmit_receive(dev, &reg, 1, data,
                                                   sizeof(data), CST328_XFER_TIMEOUT_MS),
                        TAG,
                        "touch read failed");
    const esp_err_t parsed = cst328_parse_cst226_frame(data, sizeof(data), sample);
    if (parsed == ESP_ERR_NOT_FOUND) {
        (void)command_write(dev, (uint8_t[]){0x00, 0xAB}, 2);
        return ESP_OK;
    }
    return parsed;
}

static esp_err_t read_sample(i2c_master_dev_handle_t dev, void *context)
{
    cst328_sample_t *sample = context;
    switch (cst328_protocol) {
    case CST328_PROTOCOL_CST3530: return read_cst3530(dev, sample);
    case CST328_PROTOCOL_CST3XX: return read_cst3xx(dev, sample);
    default: return read_cst226(dev, sample);
    }
}

esp_err_t cst328_read(cst328_sample_t *sample)
{
    if (sample == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!cst328_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    memset(sample, 0, sizeof(*sample));
    return solar_os_bus_i2c_with_device(cst328_i2c_bus, cst328_address,
                                        CST328_SCL_WAIT_US, read_sample, sample);
}

void cst328_deinit(void)
{
    cst328_ready = false;
    cst328_i2c_bus[0] = '\0';
    cst328_address = 0;
}
