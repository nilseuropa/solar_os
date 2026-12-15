#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "solar_os_keys.h"
#include "solar_os_stc8h_compose.h"

static int64_t now_us;

static void message(solar_os_stc8h_compose_t *compose)
{
    solar_os_stc8h_compose_message(compose, now_us);
}

static void expect(solar_os_stc8h_compose_t *compose, uint8_t key, uint8_t sent)
{
    assert(solar_os_stc8h_compose_key(compose, key, now_us) == sent);
}

static void test_disarmed_keys_pass_through(void)
{
    solar_os_stc8h_compose_t compose = {0};

    expect(&compose, 'p', 'p');
    expect(&compose, 'c', 'c');
    expect(&compose, '\b', '\b');
    expect(&compose, SOLAR_OS_KEY_UP, SOLAR_OS_KEY_UP);
    assert(solar_os_stc8h_compose_key(NULL, 'a', now_us) == 'a');
}

static void test_symbols_are_one_shot(void)
{
    solar_os_stc8h_compose_t compose = {0};

    message(&compose);
    expect(&compose, 'p', '|');
    expect(&compose, 'p', 'p');

    message(&compose);
    expect(&compose, ' ', '\t');
    message(&compose);
    expect(&compose, '9', '[');
    message(&compose);
    expect(&compose, 'n', '~');

    /* A key with no composed form is sent as itself and ends the layer. */
    message(&compose);
    expect(&compose, SOLAR_OS_KEY_LEFT, SOLAR_OS_KEY_LEFT);
    expect(&compose, 'b', 'b');
}

static void test_message_toggles_and_times_out(void)
{
    solar_os_stc8h_compose_t compose = {0};

    message(&compose);
    message(&compose);
    expect(&compose, 'p', 'p');

    message(&compose);
    now_us += SOLAR_OS_STC8H_COMPOSE_TIMEOUT_US;
    expect(&compose, 'p', 'p');

    /* An expired layer counts as disarmed, so Message re-arms it. */
    message(&compose);
    now_us += SOLAR_OS_STC8H_COMPOSE_TIMEOUT_US;
    message(&compose);
    expect(&compose, 'p', '|');
}

static void test_control_shortcuts(void)
{
    solar_os_stc8h_compose_t compose = {0};
    const char letters[] = "acfosvxyz";

    for (const char *letter = letters; *letter != '\0'; letter++) {
        message(&compose);
        expect(&compose, (uint8_t)*letter, (uint8_t)(*letter & 0x1f));
        expect(&compose, 'b', 'b');
    }
}

static void test_control_shortcuts_are_one_shot(void)
{
    solar_os_stc8h_compose_t compose = {0};

    message(&compose);
    expect(&compose, 'a', 0x01U);
    expect(&compose, 'c', 'c');

    message(&compose);
    expect(&compose, 'c', 0x03U);
    message(&compose);
    expect(&compose, 'v', 0x16U);
    expect(&compose, 'v', 'v');
}

static void test_repeat_continues_with_the_same_key(void)
{
    solar_os_stc8h_compose_t compose = {0};

    message(&compose);
    expect(&compose, SOLAR_OS_KEY_UP, SOLAR_OS_KEY_PAGE_UP);
    expect(&compose, SOLAR_OS_KEY_UP, SOLAR_OS_KEY_PAGE_UP);
    now_us += SOLAR_OS_STC8H_COMPOSE_TIMEOUT_US - 1;
    expect(&compose, SOLAR_OS_KEY_UP, SOLAR_OS_KEY_PAGE_UP);
    now_us += SOLAR_OS_STC8H_COMPOSE_TIMEOUT_US;
    expect(&compose, SOLAR_OS_KEY_UP, SOLAR_OS_KEY_UP);

    message(&compose);
    expect(&compose, SOLAR_OS_KEY_DOWN, SOLAR_OS_KEY_PAGE_DOWN);
    expect(&compose, SOLAR_OS_KEY_DOWN, SOLAR_OS_KEY_PAGE_DOWN);
    now_us += SOLAR_OS_STC8H_COMPOSE_TIMEOUT_US;

    message(&compose);
    expect(&compose, SOLAR_OS_KEY_RIGHT, '\t');
    expect(&compose, SOLAR_OS_KEY_RIGHT, '\t');
    now_us += SOLAR_OS_STC8H_COMPOSE_TIMEOUT_US;

    /* A held backspace repeats 0x08, so it stays a held delete. */
    message(&compose);
    for (int i = 0; i < 20; i++) {
        expect(&compose, '\b', SOLAR_OS_KEY_DELETE);
    }
}

static void test_other_keys_end_a_repeat(void)
{
    solar_os_stc8h_compose_t compose = {0};

    message(&compose);
    expect(&compose, SOLAR_OS_KEY_UP, SOLAR_OS_KEY_PAGE_UP);
    expect(&compose, SOLAR_OS_KEY_DOWN, SOLAR_OS_KEY_DOWN);
    expect(&compose, SOLAR_OS_KEY_UP, SOLAR_OS_KEY_UP);

    message(&compose);
    expect(&compose, '\b', SOLAR_OS_KEY_DELETE);
    expect(&compose, 'p', 'p');
    expect(&compose, '\b', '\b');

    message(&compose);
    expect(&compose, SOLAR_OS_KEY_RIGHT, '\t');
    expect(&compose, 'c', 'c');

    /* Message during a repeat disarms the layer; another press re-arms it
     * for a new key. */
    message(&compose);
    expect(&compose, SOLAR_OS_KEY_UP, SOLAR_OS_KEY_PAGE_UP);
    message(&compose);
    expect(&compose, SOLAR_OS_KEY_UP, SOLAR_OS_KEY_UP);
    message(&compose);
    expect(&compose, SOLAR_OS_KEY_UP, SOLAR_OS_KEY_PAGE_UP);
    message(&compose);
    message(&compose);
    expect(&compose, SOLAR_OS_KEY_DOWN, SOLAR_OS_KEY_PAGE_DOWN);
}

int main(void)
{
    test_disarmed_keys_pass_through();
    test_symbols_are_one_shot();
    test_message_toggles_and_times_out();
    test_control_shortcuts();
    test_control_shortcuts_are_one_shot();
    test_repeat_continues_with_the_same_key();
    test_other_keys_end_a_repeat();
    puts("STC8H compose tests: ok");
    return 0;
}
