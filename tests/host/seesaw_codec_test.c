#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "solar_os_seesaw_codec.h"

static void test_hw_ids(void)
{
    const uint8_t known[] = {0x55, 0x46, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x90, 0x91, 0x92, 0x93};
    for (size_t i = 0; i < sizeof(known); i++) {
        assert(solar_os_seesaw_hw_id_known(known[i]));
    }
    assert(!solar_os_seesaw_hw_id_known(0x00));
    assert(!solar_os_seesaw_hw_id_known(0xff));
    assert(!solar_os_seesaw_hw_id_known(0x83));
}

static void test_be32_and_product(void)
{
    uint8_t data[4];
    solar_os_seesaw_put_be32(data, 0x137f1234UL);
    assert(data[0] == 0x13 && data[1] == 0x7f && data[2] == 0x12 && data[3] == 0x34);
    assert(solar_os_seesaw_get_be32(data) == 0x137f1234UL);
    /* 4991 = 0x137f in the upper half of VERSION. */
    assert(solar_os_seesaw_product_id(0x137f1234UL) == 4991U);
    /* A negative DELTA arrives as two's complement. */
    const uint8_t minus_two[4] = {0xff, 0xff, 0xff, 0xfe};
    assert((int32_t)solar_os_seesaw_get_be32(minus_two) == -2);
    assert(solar_os_seesaw_get_be32(NULL) == 0);
}

static void test_command(void)
{
    uint8_t out[SOLAR_OS_SEESAW_COMMAND_MAX];
    memset(out, 0xaa, sizeof(out));
    assert(solar_os_seesaw_command(out, sizeof(out), 0x11, 0x40, NULL, 0) == 2);
    assert(out[0] == 0x11 && out[1] == 0x40 && out[2] == 0xaa);

    const uint8_t mask[4] = {0x01, 0x00, 0x00, 0x00};
    assert(solar_os_seesaw_command(out, sizeof(out), 0x01, 0x0b, mask, 4) == 6);
    assert(out[0] == 0x01 && out[1] == 0x0b && out[2] == 0x01 && out[5] == 0x00);

    const uint8_t longest[6] = {0x00, 0x00, 0x10, 0x20, 0x30, 0x40};
    assert(solar_os_seesaw_command(out, sizeof(out), 0x0e, 0x04, longest, 6) == 8);
    assert(out[0] == 0x0e && out[1] == 0x04 && out[7] == 0x40);
    const uint8_t too_long[7] = {0};
    assert(solar_os_seesaw_command(out, sizeof(out), 0x01, 0x05, too_long, 7) == 0);
    assert(solar_os_seesaw_command(out, 3, 0x01, 0x05, mask, 4) == 0);
    assert(solar_os_seesaw_command(out, sizeof(out), 0x01, 0x05, NULL, 1) == 0);
    assert(solar_os_seesaw_command(NULL, 6, 0x01, 0x05, NULL, 0) == 0);
}

static void test_pixel_payload(void)
{
    uint8_t out[8];
    const uint8_t grb[3] = {0x40, 0x10, 0x20};
    assert(solar_os_seesaw_pixel_payload(out, sizeof(out), 0x0000, grb, 3) == 5);
    assert(out[0] == 0x00 && out[1] == 0x00 && out[2] == 0x40 && out[3] == 0x10 && out[4] == 0x20);
    assert(solar_os_seesaw_pixel_payload(out, sizeof(out), 0x0102, grb, 3) == 5);
    assert(out[0] == 0x01 && out[1] == 0x02);
    const uint8_t chunk[5] = {0};
    assert(solar_os_seesaw_pixel_payload(out, sizeof(out), 0, chunk, 5) == 0);
    assert(solar_os_seesaw_pixel_payload(out, 4, 0, grb, 3) == 0);
    assert(solar_os_seesaw_pixel_payload(out, sizeof(out), 0, grb, 0) == 0);
    assert(solar_os_seesaw_pixel_payload(out, sizeof(out), 0, NULL, 3) == 0);
    /* A full pixel write fits in one command frame. */
    uint8_t frame[SOLAR_OS_SEESAW_COMMAND_MAX];
    const size_t len = solar_os_seesaw_pixel_payload(out, sizeof(out), 0, grb, 3);
    assert(solar_os_seesaw_command(frame, sizeof(frame), SOLAR_OS_SEESAW_NEOPIXEL_BASE,
                                   SOLAR_OS_SEESAW_NEOPIXEL_BUF, out, len) == 7);
    assert(frame[0] == 0x0e && frame[1] == 0x04 && frame[4] == 0x40 && frame[6] == 0x20);
}

static void test_grb(void)
{
    uint8_t out[3];
    solar_os_seesaw_grb(0xff8000UL, 255, out);
    assert(out[0] == 0x80 && out[1] == 0xff && out[2] == 0x00);
    solar_os_seesaw_grb(0xff8000UL, 32, out);
    assert(out[0] == 16 && out[1] == 32 && out[2] == 0);
    solar_os_seesaw_grb(0xffffffUL, 0, out);
    assert(out[0] == 0 && out[1] == 0 && out[2] == 0);
    solar_os_seesaw_grb(0x000001UL, 255, out);
    assert(out[2] == 1);
    solar_os_seesaw_grb(0, 255, NULL);
}

static void test_steps(void)
{
    /* Clockwise makes the raw count fall. */
    assert(solar_os_seesaw_clockwise_steps(-3, false, 16) == 3);
    assert(solar_os_seesaw_clockwise_steps(2, false, 16) == -2);
    assert(solar_os_seesaw_clockwise_steps(-3, true, 16) == -3);
    assert(solar_os_seesaw_clockwise_steps(0, false, 16) == 0);
    assert(solar_os_seesaw_clockwise_steps(-100, false, 16) == 16);
    assert(solar_os_seesaw_clockwise_steps(100, false, 16) == -16);
    assert(solar_os_seesaw_clockwise_steps(INT32_MIN, false, INT32_MAX) == INT32_MAX);
    assert(solar_os_seesaw_clockwise_steps(5, false, 0) == 0);
}

static void test_button_bits(void)
{
    assert(solar_os_seesaw_button_pressed(0x00000000UL, 24));
    assert(!solar_os_seesaw_button_pressed(0x01000000UL, 24));
    assert(solar_os_seesaw_button_pressed(0xfeffffffUL, 24));
    assert(!solar_os_seesaw_button_pressed(0, 32));
}

static solar_os_seesaw_button_event_t feed(solar_os_seesaw_button_t *button, bool pressed, uint32_t t)
{
    return solar_os_seesaw_button_update(button, pressed, t, 25, 600);
}

static void test_button_click_and_long(void)
{
    solar_os_seesaw_button_t button;
    solar_os_seesaw_button_init(&button, false, 0);

    /* Bounce shorter than the debounce time gives nothing. */
    assert(feed(&button, true, 10) == SOLAR_OS_SEESAW_BUTTON_NONE);
    assert(feed(&button, false, 15) == SOLAR_OS_SEESAW_BUTTON_NONE);
    assert(feed(&button, false, 60) == SOLAR_OS_SEESAW_BUTTON_NONE);
    assert(!button.stable);

    /* A short press gives one click on release. */
    assert(feed(&button, true, 100) == SOLAR_OS_SEESAW_BUTTON_NONE);
    assert(feed(&button, true, 130) == SOLAR_OS_SEESAW_BUTTON_NONE);
    assert(button.stable);
    assert(feed(&button, false, 300) == SOLAR_OS_SEESAW_BUTTON_NONE);
    assert(feed(&button, false, 330) == SOLAR_OS_SEESAW_BUTTON_CLICK);
    assert(feed(&button, false, 400) == SOLAR_OS_SEESAW_BUTTON_NONE);

    /* A long press gives one LONG event and no click on release. */
    assert(feed(&button, true, 1000) == SOLAR_OS_SEESAW_BUTTON_NONE);
    assert(feed(&button, true, 1030) == SOLAR_OS_SEESAW_BUTTON_NONE);
    assert(feed(&button, true, 1500) == SOLAR_OS_SEESAW_BUTTON_NONE);
    assert(feed(&button, true, 1630) == SOLAR_OS_SEESAW_BUTTON_LONG);
    assert(feed(&button, true, 2000) == SOLAR_OS_SEESAW_BUTTON_NONE);
    assert(feed(&button, false, 2100) == SOLAR_OS_SEESAW_BUTTON_NONE);
    assert(feed(&button, false, 2130) == SOLAR_OS_SEESAW_BUTTON_NONE);
    assert(!button.stable);

    /* long_ms 0 turns a long hold into a normal click. */
    assert(solar_os_seesaw_button_update(&button, true, 3000, 25, 0) == SOLAR_OS_SEESAW_BUTTON_NONE);
    assert(solar_os_seesaw_button_update(&button, true, 3030, 25, 0) == SOLAR_OS_SEESAW_BUTTON_NONE);
    assert(solar_os_seesaw_button_update(&button, true, 9000, 25, 0) == SOLAR_OS_SEESAW_BUTTON_NONE);
    assert(solar_os_seesaw_button_update(&button, false, 9100, 25, 0) == SOLAR_OS_SEESAW_BUTTON_NONE);
    assert(solar_os_seesaw_button_update(&button, false, 9130, 25, 0) == SOLAR_OS_SEESAW_BUTTON_CLICK);
}

static void test_button_held_at_attach(void)
{
    solar_os_seesaw_button_t button;
    solar_os_seesaw_button_init(&button, true, 0);
    assert(feed(&button, true, 2000) == SOLAR_OS_SEESAW_BUTTON_NONE);
    assert(feed(&button, false, 2100) == SOLAR_OS_SEESAW_BUTTON_NONE);
    assert(feed(&button, false, 2200) == SOLAR_OS_SEESAW_BUTTON_NONE);
    /* The next real press works. */
    assert(feed(&button, true, 3000) == SOLAR_OS_SEESAW_BUTTON_NONE);
    assert(feed(&button, true, 3030) == SOLAR_OS_SEESAW_BUTTON_NONE);
    assert(feed(&button, false, 3100) == SOLAR_OS_SEESAW_BUTTON_NONE);
    assert(feed(&button, false, 3130) == SOLAR_OS_SEESAW_BUTTON_CLICK);
    assert(solar_os_seesaw_button_update(NULL, true, 0, 25, 600) == SOLAR_OS_SEESAW_BUTTON_NONE);
}

static void test_settle_ticks(void)
{
    /* 1 kHz tick: one full period covers 250 us, plus one tick for the
     * partial first period. */
    assert(solar_os_seesaw_settle_ticks(SOLAR_OS_SEESAW_READ_SETTLE_US, 1000U) == 2U);
    assert(solar_os_seesaw_settle_ticks(1000U, 1000U) == 2U);
    assert(solar_os_seesaw_settle_ticks(1001U, 1000U) == 3U);
    assert(solar_os_seesaw_settle_ticks(SOLAR_OS_SEESAW_READ_SETTLE_US, 10000U) == 2U);
    assert(solar_os_seesaw_settle_ticks(SOLAR_OS_SEESAW_READ_SETTLE_US, 100U) == 4U);
    assert(solar_os_seesaw_settle_ticks(0U, 1000U) == 1U);
    assert(solar_os_seesaw_settle_ticks(SOLAR_OS_SEESAW_READ_SETTLE_US, 0U) == 0U);
    /* The guaranteed sleep, (ticks - 1) periods, is never below the request. */
    for (uint32_t period = 100U; period <= 10000U; period += 100U) {
        for (uint32_t settle = 0U; settle <= 3000U; settle += 50U) {
            assert((solar_os_seesaw_settle_ticks(settle, period) - 1U) * period >= settle);
        }
    }
}

static void test_tick_wrap(void)
{
    solar_os_seesaw_button_t button;
    const uint32_t start = UINT32_MAX - 10U;
    solar_os_seesaw_button_init(&button, false, start);
    assert(feed(&button, true, start + 1U) == SOLAR_OS_SEESAW_BUTTON_NONE);
    assert(feed(&button, true, start + 30U) == SOLAR_OS_SEESAW_BUTTON_NONE);
    assert(button.stable);
    assert(feed(&button, false, start + 60U) == SOLAR_OS_SEESAW_BUTTON_NONE);
    assert(feed(&button, false, start + 90U) == SOLAR_OS_SEESAW_BUTTON_CLICK);
}

int main(void)
{
    test_hw_ids();
    test_be32_and_product();
    test_command();
    test_pixel_payload();
    test_grb();
    test_steps();
    test_button_bits();
    test_button_click_and_long();
    test_button_held_at_attach();
    test_tick_wrap();
    test_settle_ticks();
    puts("seesaw codec tests passed");
    return 0;
}
