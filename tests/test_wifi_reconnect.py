from pathlib import Path
import unittest

from tests.test_foreground_presenter import production_functions
from tests.test_shutdown_policy import run_c

ROOT = Path(__file__).resolve().parents[1]


def event_case(source, name, following):
    body = source.split(f"case {name}:", 1)[1].split(f"case {following}:", 1)[0]
    return body.rsplit("break;", 1)[0]


class WifiReconnectTest(unittest.TestCase):
    def test_dropped_station_reconnects_until_the_user_leaves(self):
        source = (ROOT / "src/services/solar_os_wifi.c").read_text()
        dropped = event_case(source, "WIFI_EVENT_STA_DISCONNECTED", "IP_EVENT_STA_GOT_IP")
        dropped = dropped.split("wifi_repeater_schedule_reconnect();", 1)[0]
        got_ip = event_case(source, "IP_EVENT_STA_GOT_IP", "IP_EVENT_STA_LOST_IP")
        self.assertIn("wifi_station_established = wifi_station_wanted;", got_ip)
        harness = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "esp_err.h"
#define ESP_ERR_WIFI_NOT_STARTED 0x3002
#define ESP_ERR_WIFI_NOT_CONNECT 0x300f
#define WIFI_REPEATER_RECONNECT_INITIAL_MS 1000U
#define WIFI_REPEATER_RECONNECT_MAX_MS 30000U
#define WIFI_STATION_RECONNECT_MAX_MS 60000U
#define SOLAR_OS_WIFI_SSID_MAX 32
#define SOLAR_OS_WIFI_PASSWORD_MAX 64
#define pdMS_TO_TICKS(ms) (ms)
enum { SOLAR_OS_WIFI_STATE_OFF, SOLAR_OS_WIFI_STATE_IDLE, SOLAR_OS_WIFI_STATE_SCANNING,
       SOLAR_OS_WIFI_STATE_CONNECTING, SOLAR_OS_WIFI_STATE_CONNECTED,
       SOLAR_OS_WIFI_STATE_DISCONNECTED, SOLAR_OS_WIFI_STATE_FAILED };
typedef struct { char ssid[33], password[64]; } wifi_profile_t;
typedef struct { uint8_t ssid[33], ssid_len, reason; } wifi_event_sta_disconnected_t;
static bool locked, repeater, timer_active, connect_fails;
static bool wifi_initialized = true, wifi_started = true, wifi_sta_enabled = true;
static bool wifi_suspended, wifi_connected, wifi_has_ip;
static bool wifi_saved_scan_running, wifi_saved_scan_cancelled;
static bool wifi_async_scan_running, wifi_sync_scan_running;
static bool wifi_connectionless_active, wifi_connectionless_channel_auto;
static bool wifi_station_wanted, wifi_station_established, wifi_reconnect_in_flight;
static uint8_t wifi_resume_reconnect_attempts, wifi_disconnect_reason;
static uint32_t wifi_repeater_reconnect_delay_ms = WIFI_REPEATER_RECONNECT_INITIAL_MS;
static void *wifi_repeater_reconnect_timer = (void *)1;
static void *wifi_sta_netif;
static int wifi_state;
static char wifi_ssid[33];
static wifi_profile_t wifi_profiles[2];
static size_t wifi_profile_count;
static unsigned connects, disconnects;
static uint64_t delay_us;

static void wifi_lock(void) { assert(!locked); locked = true; }
static void wifi_unlock(void) { assert(locked); locked = false; }
static bool solar_os_wifi_repeater_is_enabled(void) { return repeater; }
static void solar_os_wifi_repeater_clear_clients(void) {}
static bool wifi_connectionless_fixed(void)
{ return wifi_connectionless_active && !wifi_connectionless_channel_auto; }
static esp_err_t solar_os_network_path_set_ready(void *netif, bool ready)
{ (void)netif; (void)ready; return ESP_OK; }
static void wifi_clear_link_state(void) { assert(locked); wifi_connected = wifi_has_ip = false; }
static void wifi_copy_ssid(char *dst, size_t size, const uint8_t *src, size_t len)
{ (void)size; memcpy(dst, src, len); dst[len] = 0; }
static esp_err_t wifi_validate_station_settings(const char *ssid, const char *password)
{ (void)ssid; (void)password; return ESP_OK; }
static esp_err_t solar_os_wifi_init(void) { return ESP_OK; }
static esp_err_t solar_os_wifi_start(void) { return ESP_OK; }
static esp_err_t wifi_program_station_config(const wifi_profile_t *profile)
{ (void)profile; return ESP_OK; }
static esp_err_t wifi_upsert_profile(const char *ssid, const char *password) {
    (void)password; strcpy(wifi_profiles[0].ssid, ssid); wifi_profile_count = 1; return ESP_OK;
}
static void wifi_refresh_saved_config_locked(void) {}
static void wifi_clear_profiles_locked(void) { wifi_profile_count = 0; }
static esp_err_t wifi_save_profiles(void) { return ESP_OK; }
static void vTaskDelay(unsigned ticks) { assert(!locked && ticks == 100); }
static esp_err_t esp_wifi_disconnect(void) { disconnects++; return ESP_OK; }
static esp_err_t esp_wifi_connect(void) { connects++; return connect_fails ? ESP_FAIL : ESP_OK; }
static bool esp_timer_is_active(void *timer) { assert(timer); return timer_active; }
static esp_err_t esp_timer_stop(void *timer) { assert(timer); timer_active = false; return ESP_OK; }
static esp_err_t esp_timer_start_once(void *timer, uint64_t delay)
{ assert(timer && !timer_active); timer_active = true; delay_us = delay; return ESP_OK; }
#define strlcpy test_strlcpy
static size_t strlcpy(char *dst, const char *src, size_t size)
{ size_t n = strlen(src); assert(n < size); memcpy(dst, src, n + 1); return n; }
static void wifi_repeater_schedule_reconnect(void);
'''
        harness += production_functions(source, (
            "wifi_scan_running_locked", "wifi_cancel_saved_scan",
            "wifi_find_profile_index_locked", "wifi_repeater_cancel_reconnect",
            "wifi_station_leave_locked", "wifi_station_leave", "wifi_yield_reconnect_to_scan",
            "wifi_repeater_reconnect_callback", "wifi_repeater_schedule_reconnect",
            "wifi_disconnect_for_reconfig", "solar_os_wifi_connect",
            "solar_os_wifi_disconnect", "solar_os_wifi_forget_ssid",
            "solar_os_wifi_forget_all"))
        harness += "\nstatic void drop(void) {\n    const void *event_data = NULL;\n" + \
            dropped.strip().lstrip("{") + "\n    wifi_repeater_schedule_reconnect();\n}\n"
        harness += r'''
/* The parts of STA_CONNECTED and GOT_IP that this policy depends on. */
static void online(void) {
    wifi_lock();
    wifi_connected = wifi_has_ip = true;
    wifi_reconnect_in_flight = false;
    wifi_station_established = wifi_station_wanted;
    wifi_state = SOLAR_OS_WIFI_STATE_CONNECTED;
    wifi_unlock();
    wifi_repeater_cancel_reconnect();
}
static void fire(void)
{ assert(timer_active); timer_active = false; wifi_repeater_reconnect_callback(NULL); }
static void join(void) { assert(solar_os_wifi_connect("home", "password") == ESP_OK); }

int main(void)
{
    /* A network that never worked is not retried: the password may be wrong. */
    join(); drop();
    assert(!timer_active);

    /* A working link that drops comes back, with growing delays. */
    join(); online();
    unsigned before = connects;
    static const unsigned seconds[] = {1, 2, 4, 8, 16, 32, 60, 60};
    drop();
    for (unsigned i = 0; i < sizeof(seconds) / sizeof(seconds[0]); i++) {
        assert(timer_active && delay_us == seconds[i] * 1000000ULL);
        fire();
        assert(connects == before + i + 1 && wifi_state == SOLAR_OS_WIFI_STATE_CONNECTING);
        assert(!timer_active);
        drop();
    }
    /* Success resets the delay. */
    fire(); online();
    drop(); assert(timer_active && delay_us == 1000000);
    /* A connect call that fails at once is retried too. */
    connect_fails = true; fire(); assert(timer_active && !wifi_reconnect_in_flight);
    connect_fails = false; fire(); online();

    /* A disconnect event that arrives after a new connection changes nothing. */
    before = connects;
    wifi_repeater_schedule_reconnect(); assert(!timer_active);

    /* The user's disconnect is final: connected, waiting, or mid-attempt. */
    assert(solar_os_wifi_disconnect() == ESP_OK); drop(); assert(!timer_active);
    join(); online(); drop();
    assert(solar_os_wifi_disconnect() == ESP_OK && !timer_active); drop(); assert(!timer_active);
    join(); online(); drop(); fire();
    assert(solar_os_wifi_disconnect() == ESP_OK); drop(); assert(!timer_active);
    /* Even when the timer already fired, or an address arrives late. */
    before = connects;
    wifi_repeater_reconnect_callback(NULL); assert(connects == before && !timer_active);
    online(); drop(); assert(!timer_active);

    /* So is forgetting the network. */
    join(); online(); assert(solar_os_wifi_forget_ssid("home") == ESP_OK);
    drop(); assert(!timer_active);
    join(); online(); drop(); assert(timer_active);
    assert(solar_os_wifi_forget_all() == ESP_OK && !timer_active);
    drop(); assert(!timer_active);

    /* A scan delays the retry without losing it, whatever state it leaves. */
    join(); online(); drop();
    before = connects;
    wifi_async_scan_running = true; wifi_state = SOLAR_OS_WIFI_STATE_SCANNING;
    fire(); assert(connects == before && timer_active);
    wifi_async_scan_running = false; wifi_state = SOLAR_OS_WIFI_STATE_IDLE;
    fire(); assert(connects == before + 1 && wifi_reconnect_in_flight);
    /* A scan the user asks for wins over the attempt in progress. */
    unsigned left = disconnects;
    wifi_yield_reconnect_to_scan(); assert(disconnects == left + 1);
    assert(timer_active && !wifi_reconnect_in_flight);
    drop(); assert(timer_active);
    wifi_yield_reconnect_to_scan(); assert(disconnects == left + 1);
    /* But never interrupts a connection the user started. */
    join(); left = disconnects;
    wifi_yield_reconnect_to_scan(); assert(disconnects == left);

    /* A fixed-channel radio user keeps its channel; the retry waits. */
    online(); drop(); before = connects;
    wifi_connectionless_active = true;
    fire(); assert(connects == before && timer_active);
    wifi_connectionless_active = false;
    fire(); assert(connects == before + 1);

    /* Nothing runs while asleep or with the station off. */
    drop(); before = connects;
    wifi_suspended = true; fire(); assert(connects == before && !timer_active);
    wifi_suspended = false; wifi_sta_enabled = false;
    wifi_repeater_schedule_reconnect(); fire(); assert(connects == before && !timer_active);
    assert(!locked);
}
'''
        run_c(harness)


if __name__ == "__main__":
    unittest.main()
