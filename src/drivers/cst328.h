#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

/* Hynitron capacitive touch on the T-Deck Max (I2C 0x1A). LilyGO's
 * production HynTouch driver probes three Hynitron families in order and
 * the Max documentation names both CST3530 and CST328; this driver follows
 * the same probe order and keeps each family's framing intact:
 *   CST66xx/CST3530: info 0xD0030000 with a 0xCACA marker, position frames
 *     read through 0xD0070000 with a 0x55 checksum.
 *   CST3xx: command mode 0xD101, info 0xD1F4, status frames through
 *     0xD000/0xD007 with an event nibble of 0x06 marking contact.
 *   CST226 family: checkcode 0xD1FC, chip type 0xD204, 28-byte frames from
 *     register 0x00. */
#define CST328_ADDRESS 0x1AU

typedef enum {
    CST328_PROTOCOL_CST3530,
    CST328_PROTOCOL_CST3XX,
    CST328_PROTOCOL_CST226,
} cst328_protocol_t;

typedef struct {
    bool touched;
    uint16_t x, y;
    uint8_t id;
    uint8_t pressure;
} cst328_sample_t;

esp_err_t cst328_init(const char *i2c_bus, uint8_t address, int reset_pin,
                      int irq_pin);
esp_err_t cst328_read(cst328_sample_t *sample);
void cst328_deinit(void);

/* Pure frame parsers, host-testable: return the first contact in a frame, or
 * ESP_ERR_NOT_FOUND for an idle/invalid frame.
 * - CST3530: the nine-byte status header, optionally followed by the drained
 *   trailing records; coordinates come from the first position record.
 * - CST3xx: the seven-byte status header, optionally followed by the drained
 *   trailing records.
 * - CST226: the 28-byte register 0x00 frame. */
esp_err_t cst328_parse_cst3530_frame(const uint8_t *data, size_t length,
                                     cst328_sample_t *sample);
esp_err_t cst328_parse_cst3xx_frame(const uint8_t *data, size_t length,
                                    cst328_sample_t *sample);
esp_err_t cst328_parse_cst226_frame(const uint8_t *data, size_t length,
                                    cst328_sample_t *sample);
