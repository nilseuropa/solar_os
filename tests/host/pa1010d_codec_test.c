#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "nmea.h"
#include "solar_os_pa1010d_codec.h"

static void test_sentences_match_adafruit(void)
{
    char out[SOLAR_OS_PA1010D_COMMAND_MAX];
    /* Reference strings from Adafruit_PMTK.h. */
    assert(solar_os_pa1010d_sentence(out, sizeof(out), SOLAR_OS_PA1010D_OUTPUT_RMC_GGA) ==
           strlen("$PMTK314,0,1,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0*28\r\n"));
    assert(strcmp(out, "$PMTK314,0,1,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0*28\r\n") == 0);
    assert(solar_os_pa1010d_sentence(out, sizeof(out), SOLAR_OS_PA1010D_OUTPUT_OFF) != 0);
    assert(strcmp(out, "$PMTK314,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0*28\r\n") == 0);
    assert(solar_os_pa1010d_sentence(out, sizeof(out), "PMTK161,0") != 0);
    assert(strcmp(out, "$PMTK161,0*28\r\n") == 0);
    assert(solar_os_pa1010d_sentence(out, sizeof(out), "PMTK301,2") != 0);
    assert(strcmp(out, "$PMTK301,2*2E\r\n") == 0);
    /* Restore the default sentence set (MTK command manual). */
    assert(solar_os_pa1010d_sentence(out, sizeof(out), "PMTK314,-1") != 0);
    assert(strcmp(out, "$PMTK314,-1*04\r\n") == 0);
}

static void test_sentence_limits(void)
{
    char out[16];
    assert(solar_os_pa1010d_sentence(out, sizeof(out), "") == 0);
    assert(solar_os_pa1010d_sentence(out, sizeof(out), "A*B") == 0);
    assert(solar_os_pa1010d_sentence(out, sizeof(out), "$AB") == 0);
    assert(solar_os_pa1010d_sentence(NULL, sizeof(out), "AB") == 0);
    assert(solar_os_pa1010d_sentence(out, sizeof(out), NULL) == 0);
    /* "$" + 9 + "*HH\r\n" + NUL = 16 fits exactly; 10 does not. */
    assert(solar_os_pa1010d_sentence(out, sizeof(out), "PMTK161,0") == 15);
    assert(solar_os_pa1010d_sentence(out, sizeof(out), "PMTK161,00") == 0);
    assert(solar_os_pa1010d_checksum(NULL) == 0);
}

static void test_filler(void)
{
    uint8_t last = 0;
    uint8_t empty[8] = {0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a};
    assert(solar_os_pa1010d_strip_filler(empty, sizeof(empty), &last) == 0);

    uint8_t tail[] = {'*', '6', 0x0a, 'A', 0x0d, 0x0a, 0x0a, 0x0a};
    last = 0;
    assert(solar_os_pa1010d_strip_filler(tail, sizeof(tail), &last) == 5);
    assert(memcmp(tail, "*6A\r\n", 5) == 0);

    /* CR at the end of one read, LF at the start of the next. */
    uint8_t first[] = {'G', 0x0d};
    uint8_t second[] = {0x0a, 0x0a, '$'};
    last = 0;
    assert(solar_os_pa1010d_strip_filler(first, sizeof(first), &last) == 2);
    assert(solar_os_pa1010d_strip_filler(second, sizeof(second), &last) == 2);
    assert(second[0] == 0x0a && second[1] == '$');
    assert(solar_os_pa1010d_strip_filler(NULL, 4, NULL) == 0);
}

/* Feed text through the filler filter into the real NMEA parser, with
 * filler bytes after every character, as an I2C read can return. */
static void feed(nmea_parser_t *parser, nmea_fix_state_t *state, uint8_t *last, const char *text, size_t filler)
{
    for (const char *p = text; *p != '\0'; p++) {
        uint8_t chunk[8];
        size_t len = 0;
        chunk[len++] = (uint8_t)*p;
        for (size_t i = 0; i < filler && len < sizeof(chunk); i++) {
            chunk[len++] = 0x0a;
        }
        len = solar_os_pa1010d_strip_filler(chunk, len, last);
        for (size_t i = 0; i < len; i++) {
            (void)nmea_parser_feed(parser, chunk[i], state);
        }
    }
}

static void test_parser_with_filler(void)
{
    nmea_parser_t parser;
    nmea_fix_state_t state;
    uint8_t last = 0;
    nmea_parser_reset(&parser);
    nmea_fix_state_reset(&state);
    char line[SOLAR_OS_PA1010D_COMMAND_MAX * 2];
    assert(solar_os_pa1010d_sentence(line, sizeof(line),
                                     "GNRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W") != 0);
    feed(&parser, &state, &last, line, 3);
    feed(&parser, &state, &last, "\n\n\n", 0);
    assert(solar_os_pa1010d_sentence(line, sizeof(line),
                                     "GNGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,") != 0);
    feed(&parser, &state, &last, line, 0);
    assert(state.rmc_count == 1);
    assert(state.gga_count == 1);
    assert(state.valid);
    assert(state.satellites == 8);
    assert(state.latitude_deg_e7 == 481173000);

    /* Without the filter, filler inside a sentence loses it. */
    nmea_parser_reset(&parser);
    nmea_fix_state_reset(&state);
    assert(solar_os_pa1010d_sentence(line, sizeof(line),
                                     "GNRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W") != 0);
    for (const char *p = line; *p != '\0'; p++) {
        (void)nmea_parser_feed(&parser, (uint8_t)*p, &state);
        (void)nmea_parser_feed(&parser, 0x0a, &state);
    }
    assert(state.rmc_count == 0);
}

int main(void)
{
    test_sentences_match_adafruit();
    test_sentence_limits();
    test_filler();
    test_parser_with_filler();
    puts("pa1010d codec tests passed");
    return 0;
}
