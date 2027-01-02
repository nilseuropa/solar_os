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
#define WIFI_STATION_RECONNECT_DEFAULT_ATTEMPTS 15U
#define WIFI_POLICY_NVS_NAMESPACE "policy"
#define WIFI_POLICY_NVS_RECONNECT_KEY "on"
#define WIFI_POLICY_NVS_RECONNECT_MAX_KEY "max"
#define ESP_ERR_NVS_NOT_FOUND 0x1102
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
static bool wifi_reconnect_from_resume;
static bool wifi_reconnect_loaded, wifi_reconnect_enabled = true;
static uint8_t wifi_reconnect_max_attempts = WIFI_STATION_RECONNECT_DEFAULT_ATTEMPTS;
static uint8_t wifi_reconnect_attempts;
static uint8_t wifi_resume_reconnect_attempts, wifi_disconnect_reason;
static uint32_t wifi_repeater_reconnect_delay_ms = WIFI_REPEATER_RECONNECT_INITIAL_MS;
static void *wifi_repeater_reconnect_timer = (void *)1;
static void *wifi_sta_netif;
static int wifi_state;
static char wifi_ssid[33];
static wifi_profile_t wifi_profiles[3];
static size_t wifi_profile_count;
static unsigned connects, disconnects;
static char programmed[33], target[33]; /* Driver configuration and last connect. */
static uint64_t delay_us;

typedef struct { bool enabled; uint8_t max_attempts, attempts; } solar_os_wifi_reconnect_t;
/* Two saved values; -1 is absent. Writes count only once committed. */
typedef int nvs_handle_t;
enum { NVS_READONLY, NVS_READWRITE };
static int saved[2] = {-1, -1}, pending[2];
static bool commit_fails;
static esp_err_t nvs_open(const char *name, int mode, nvs_handle_t *nvs) {
    (void)name; *nvs = 1;
    if (mode == NVS_READONLY && saved[0] < 0 && saved[1] < 0) return ESP_ERR_NVS_NOT_FOUND;
    pending[0] = saved[0]; pending[1] = saved[1]; return ESP_OK;
}
static esp_err_t nvs_get_u8(nvs_handle_t nvs, const char *key, uint8_t *value) {
    (void)nvs; const int found = saved[strcmp(key, "max") == 0];
    if (found < 0) return ESP_ERR_NVS_NOT_FOUND;
    *value = (uint8_t)found; return ESP_OK;
}
static esp_err_t nvs_set_u8(nvs_handle_t nvs, const char *key, uint8_t value)
{ (void)nvs; pending[strcmp(key, "max") == 0] = value; return ESP_OK; }
static esp_err_t nvs_commit(nvs_handle_t nvs) {
    (void)nvs; if (commit_fails) return ESP_FAIL;
    saved[0] = pending[0]; saved[1] = pending[1]; return ESP_OK;
}
static void nvs_close(nvs_handle_t nvs) { (void)nvs; }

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
{ strcpy(programmed, profile != NULL ? profile->ssid : ""); return ESP_OK; }
static esp_err_t wifi_upsert_profile(const char *ssid, const char *password) {
    (void)password; strcpy(wifi_profiles[0].ssid, ssid); wifi_profile_count = 1; return ESP_OK;
}
static void wifi_refresh_saved_config_locked(void) {}
static void wifi_clear_profiles_locked(void) { wifi_profile_count = 0; }
static esp_err_t wifi_save_profiles(void) { return ESP_OK; }
static void vTaskDelay(unsigned ticks) { assert(!locked && ticks == 100); }
static esp_err_t esp_wifi_disconnect(void) { disconnects++; return ESP_OK; }
static esp_err_t esp_wifi_connect(void) { connects++; strcpy(target, programmed); return connect_fails ? ESP_FAIL : ESP_OK; }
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
            "wifi_reconnect_restore_locked", "wifi_reconnect_station_locked",
            "wifi_station_leave_locked", "wifi_station_leave", "wifi_yield_reconnect_to_scan",
            "wifi_repeater_reconnect_callback", "wifi_repeater_schedule_reconnect",
            "wifi_load_reconnect", "solar_os_wifi_get_reconnect", "solar_os_wifi_set_reconnect",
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
/* Fails every attempt until none is scheduled and returns how many were made. */
static unsigned give_up(void) {
    const unsigned before = connects;
    while (timer_active) { fire(); drop(); assert(connects - before <= 300U); }
    return connects - before;
}
static solar_os_wifi_reconnect_t setting(void)
{ solar_os_wifi_reconnect_t r; solar_os_wifi_get_reconnect(&r); return r; }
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

    /* Forgetting another saved network keeps retrying the current one, even
     * when a different network is first in the saved order. */
    join(); online(); drop();
    strcpy(wifi_profiles[0].ssid, "preferred"); strcpy(wifi_profiles[1].ssid, "home");
    strcpy(wifi_profiles[2].ssid, "other"); wifi_profile_count = 3;
    assert(solar_os_wifi_forget_ssid("other") == ESP_OK && wifi_profile_count == 2);
    assert(timer_active && strcmp(wifi_ssid, "home") == 0);
    fire(); assert(strcmp(target, "home") == 0);
    online(); drop();
    assert(solar_os_wifi_forget_ssid("preferred") == ESP_OK && timer_active);
    fire(); assert(strcmp(target, "home") == 0); online();
    /* Forgetting the current one leaves no trace of it in the driver. */
    strcpy(wifi_profiles[1].ssid, "other"); wifi_profile_count = 2;
    assert(solar_os_wifi_forget_ssid("home") == ESP_OK);
    drop(); assert(!timer_active && strcmp(programmed, "other") == 0);
    /* With none in use, the driver must not keep a forgotten one either. */
    strcpy(wifi_ssid, ""); strcpy(wifi_profiles[1].ssid, "next"); wifi_profile_count = 2;
    assert(solar_os_wifi_forget_ssid("other") == ESP_OK && strcmp(programmed, "next") == 0);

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
    wifi_sta_enabled = true;

    /* By default it gives up after 15 attempts. */
    assert(setting().enabled && setting().max_attempts == 15U);
    join(); online(); drop();
    assert(give_up() == 15U && setting().attempts == 15U);
    /* Connecting again starts a new count. */
    join(); online(); assert(setting().attempts == 0U);
    /* A scan is not an attempt, nor is an attempt that a scan interrupts. */
    drop(); wifi_async_scan_running = true; fire(); wifi_async_scan_running = false;
    assert(setting().attempts == 0U);
    for (unsigned i = 0; i < 15U; i++) { fire(); drop(); if (i < 14U) assert(timer_active); }
    assert(!timer_active);
    join(); online(); drop();
    for (unsigned i = 0; i < 14U; i++) { fire(); drop(); }
    fire(); wifi_yield_reconnect_to_scan(); assert(timer_active);
    drop(); assert(give_up() == 1U);

    /* A new limit applies at once to a link that is down, and is saved. */
    assert(solar_os_wifi_set_reconnect(true, 2U) == ESP_OK && timer_active);
    assert(delay_us == 1000000 && give_up() == 2U);
    wifi_reconnect_loaded = false; wifi_reconnect_max_attempts = 15U;
    assert(setting().enabled && setting().max_attempts == 2U);
    /* Off stops a waiting retry and keeps the limit. */
    join(); online(); drop(); assert(timer_active);
    assert(solar_os_wifi_set_reconnect(false, 2U) == ESP_OK && !timer_active);
    drop(); assert(!timer_active);
    wifi_reconnect_loaded = false; wifi_reconnect_enabled = true;
    assert(!setting().enabled && setting().max_attempts == 2U);
    /* Repeater mode and waking from sleep restore the link even so. */
    repeater = true; drop(); assert(timer_active);
    for (unsigned i = 0; i < 20U; i++) { fire(); drop(); assert(timer_active); }
    assert(solar_os_wifi_set_reconnect(false, 2U) == ESP_OK && timer_active);
    repeater = false; assert(give_up() == 0U);
    wifi_resume_reconnect_attempts = 3U; drop(); assert(give_up() == 3U);
    /* A scan during the last wake retry does not use it up. */
    wifi_resume_reconnect_attempts = 1U; drop(); fire();
    assert(wifi_resume_reconnect_attempts == 0U && wifi_reconnect_in_flight);
    wifi_yield_reconnect_to_scan(); assert(timer_active);
    drop(); assert(give_up() == 1U);
    /* A setting that cannot be saved is not applied. */
    commit_fails = true;
    assert(solar_os_wifi_set_reconnect(true, 9U) == ESP_FAIL && !timer_active);
    assert(!setting().enabled && setting().max_attempts == 2U);
    commit_fails = false;
    /* Zero means no limit. */
    assert(solar_os_wifi_set_reconnect(true, 0U) == ESP_OK && timer_active);
    for (unsigned i = 0; i < 300U; i++) { fire(); drop(); assert(timer_active); }
    /* Turning it on does not revive a link the user closed. */
    assert(solar_os_wifi_disconnect() == ESP_OK);
    assert(solar_os_wifi_set_reconnect(true, 15U) == ESP_OK && !timer_active);
    assert(!locked);
}
'''
        run_c(harness)


if __name__ == "__main__":
    unittest.main()
