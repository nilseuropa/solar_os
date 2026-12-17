#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Helpers for the CDTop PA1010D (MediaTek MT3333) GNSS module on I2C, as on
 * the Adafruit Mini GPS PA1010D. No ESP-IDF dependency, so the host tests can
 * check them.
 *
 * The module streams NMEA text over I2C. A read with no pending data returns
 * 0x0a filler bytes. Commands are PMTK sentences written as plain text.
 */

#define SOLAR_OS_PA1010D_ADDRESS 0x10U
#define SOLAR_OS_PA1010D_READ_MAX 32U
#define SOLAR_OS_PA1010D_COMMAND_MAX 64U

/* PMTK314 bodies: RMC and GGA once per fix, or no sentences at all. */
#define SOLAR_OS_PA1010D_OUTPUT_RMC_GGA "PMTK314,0,1,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0"
#define SOLAR_OS_PA1010D_OUTPUT_OFF "PMTK314,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0"

/* XOR of the characters between '$' and '*'. */
uint8_t solar_os_pa1010d_checksum(const char *body);

/* Write "$<body>*HH\r\n" to out. Return the length without a terminator, or 0
 * when the body is empty, holds '$' or '*', or does not fit. out gets a
 * terminating NUL when the result fits. */
size_t solar_os_pa1010d_sentence(char *out, size_t out_len, const char *body);

/* Remove filler from one I2C read in place and return the number of NMEA
 * bytes left. A 0x0a stays only when it follows a 0x0d, as the end of a
 * sentence: the NMEA parser would end a sentence at a stray 0x0a. last_byte
 * carries the previous byte across reads; it may be NULL. */
size_t solar_os_pa1010d_strip_filler(uint8_t *data, size_t len, uint8_t *last_byte);
