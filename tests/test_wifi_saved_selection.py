from pathlib import Path
import unittest

from tests.test_foreground_presenter import production_functions
from tests.test_shutdown_policy import run_c


ROOT = Path(__file__).resolve().parents[1]


class WifiSavedSelectionTest(unittest.TestCase):
    def test_direct_single_profile_and_background_strongest_known_selection(self):
        source = (ROOT / "src/services/solar_os_wifi.c").read_text()
        functions = production_functions(source, (
            "wifi_scan_running_locked", "wifi_cancel_saved_scan", "wifi_station_leave_locked",
            "wifi_yield_reconnect_to_scan", "wifi_find_profile_index_locked",
            "wifi_connect_saved_profile_locked", "wifi_saved_scan_can_connect_locked",
            "wifi_strongest_saved_profile_locked", "wifi_saved_scan_worker",
            "wifi_connect_saved", "solar_os_wifi_connect_saved",
        ))
        run_c(r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "esp_err.h"

#define SOLAR_OS_WIFI_SSID_MAX 32
#define WIFI_SAVED_SCAN_STACK 4096U
#define SOLAR_OS_LOGW(...) ((void)0)
#define pdMS_TO_TICKS(ms) (ms)
#define pdPASS 1
#define tskIDLE_PRIORITY 0
#define tskNO_AFFINITY 0
#define SOLAR_OS_TASK_ROLE_BACKGROUND 0
enum { SOLAR_OS_WIFI_STATE_CONNECTING, SOLAR_OS_WIFI_STATE_FAILED };
typedef struct { char ssid[33], password[64]; } wifi_profile_t;
typedef struct { uint8_t ssid[33]; int8_t rssi; } wifi_ap_record_t;
static bool locked, wifi_async_scan_running, wifi_sync_scan_running;
static bool wifi_saved_scan_running, wifi_saved_scan_cancelled, wifi_suspended;
static bool wifi_started, wifi_sta_enabled, wifi_has_ip, wifi_connectionless_active, repeater;
static bool scan_fails, task_fails, cancel_during_scan, cancel_during_disconnect_wait;
static bool wifi_station_wanted, wifi_station_established, wifi_reconnect_in_flight;
static bool wifi_reconnect_from_resume;
static uint8_t wifi_reconnect_attempts, wifi_resume_reconnect_attempts;
static int wifi_state;
static wifi_profile_t wifi_profiles[] = {
    {.ssid = "preferred", .password = "first-password"},
    {.ssid = "strong", .password = "second-password"},
    {.ssid = "third", .password = "third-password"},
};
static size_t wifi_profile_count;
static char wifi_ssid[33];
static wifi_profile_t programmed;
static wifi_ap_record_t records[20];
static size_t record_count, record_index;
static unsigned scans, connects, clears;
static void (*pending_task)(void *);

static void wifi_lock(void) { assert(!locked); locked = true; }
static void wifi_unlock(void) { assert(locked); locked = false; }
static void wifi_cancel_saved_scan(void);
static bool wifi_connectionless_fixed(void) { return false; }
static bool solar_os_wifi_repeater_is_enabled(void) { return repeater; }
static void wifi_repeater_cancel_reconnect(void) {}
static void wifi_repeater_schedule_reconnect(void) {}
static esp_err_t solar_os_wifi_start(void)
{
    wifi_started = wifi_sta_enabled = true;
    return ESP_OK;
}
static void wifi_disconnect_for_reconfig(void) { assert(!locked); }
static esp_err_t esp_wifi_disconnect(void) { return ESP_OK; }
static void vTaskDelay(unsigned ticks)
{
    assert(!locked && ticks == 100);
    if (cancel_during_disconnect_wait) wifi_cancel_saved_scan();
}
#define strlcpy solar_os_local_strlcpy
static size_t strlcpy(char *dst, const char *src, size_t size)
{
    const size_t len = strlen(src);
    assert(len < size);
    memcpy(dst, src, len + 1);
    return len;
}
static void wifi_copy_ssid(char *dst, size_t dst_size, const uint8_t *src, size_t src_size)
{
    assert(dst_size == 33 && src_size == 33);
    memcpy(dst, src, dst_size);
}
static esp_err_t wifi_program_station_config(const wifi_profile_t *profile)
{
    assert(locked);
    programmed = *profile;
    return ESP_OK;
}
static esp_err_t esp_wifi_connect(void)
{
    assert(locked && wifi_state == SOLAR_OS_WIFI_STATE_CONNECTING);
    connects++;
    return ESP_OK;
}
static esp_err_t esp_wifi_scan_start(const void *config, bool block)
{
    assert(!locked && config == NULL && block && wifi_saved_scan_running);
    scans++;
    record_index = 0;
    if (cancel_during_scan) wifi_cancel_saved_scan();
    return scan_fails ? ESP_FAIL : ESP_OK;
}
static esp_err_t esp_wifi_scan_get_ap_record(wifi_ap_record_t *out)
{
    assert(locked && wifi_saved_scan_running);
    if (record_index == record_count) return ESP_FAIL;
    *out = records[record_index++];
    return ESP_OK;
}
static esp_err_t esp_wifi_clear_ap_list(void)
{
    clears++;
    return ESP_OK;
}
static int solar_os_task_create_pinned_internal(void (*task)(void *), const char *name,
    unsigned stack, void *arg, unsigned priority, void *handle, int core, int role)
{
    (void)name; (void)stack; (void)arg; (void)priority; (void)handle; (void)core; (void)role;
    assert(!locked && !pending_task);
    if (task_fails) return 0;
    pending_task = task;
    return pdPASS;
}
static void solar_os_task_delete_internal(void *task)
{
    assert(!task && !locked && !wifi_saved_scan_running);
}
''' + functions + r'''
static void run_worker(void)
{
    assert(wifi_saved_scan_running && pending_task);
    void (*task)(void *) = pending_task;
    pending_task = NULL;
    task(NULL);
}

int main(void)
{
    assert(solar_os_wifi_connect_saved() == ESP_ERR_NOT_FOUND);
    assert(!scans && !pending_task && !connects);
    wifi_profile_count = 1;
    assert(solar_os_wifi_connect_saved() == ESP_OK);
    assert(!scans && !pending_task && connects == 1);
    assert(!strcmp(wifi_ssid, "preferred"));

    wifi_profile_count = 3;
    wifi_async_scan_running = true;
    assert(solar_os_wifi_connect_saved() == ESP_ERR_INVALID_STATE);
    wifi_async_scan_running = false;
    for (unsigned i = 0; i < 15; i++)
        records[i] = (wifi_ap_record_t){.ssid = "unsaved", .rssi = -20};
    records[15] = (wifi_ap_record_t){.ssid = "preferred", .rssi = -75};
    records[16] = (wifi_ap_record_t){.ssid = "strong", .rssi = -65};
    records[17] = (wifi_ap_record_t){.ssid = "third", .rssi = -60};
    records[18] = (wifi_ap_record_t){.ssid = "strong", .rssi = -55};
    record_count = 19;
    assert(solar_os_wifi_connect_saved() == ESP_OK && connects == 1 && !scans);
    assert(solar_os_wifi_connect_saved() == ESP_OK);
    run_worker();
    assert(scans == 1 && clears == 1 && connects == 2 && record_index == record_count);
    assert(!strcmp(wifi_ssid, "strong") && !strcmp(programmed.password, "second-password"));
    assert(!strcmp(wifi_profiles[0].ssid, "preferred"));

    records[15].rssi = -55;
    assert(solar_os_wifi_connect_saved() == ESP_OK);
    run_worker();
    assert(!strcmp(wifi_ssid, "preferred") && connects == 3);

    record_count = 15;
    assert(solar_os_wifi_connect_saved() == ESP_OK);
    run_worker();
    assert(!strcmp(wifi_ssid, "preferred") && connects == 4);
    scan_fails = true;
    assert(solar_os_wifi_connect_saved() == ESP_OK);
    run_worker();
    assert(!strcmp(wifi_ssid, "preferred") && connects == 5);
    scan_fails = false;

    cancel_during_scan = true;
    assert(solar_os_wifi_connect_saved() == ESP_OK);
    run_worker();
    assert(scans == 5 && clears == 5 && connects == 5);
    cancel_during_scan = false;
    cancel_during_disconnect_wait = true;
    assert(solar_os_wifi_connect_saved() == ESP_OK);
    run_worker();
    assert(scans == 6 && clears == 6 && connects == 5);
    cancel_during_disconnect_wait = false;

    task_fails = true;
    assert(solar_os_wifi_connect_saved() == ESP_OK && !pending_task);
    assert(scans == 6 && connects == 6 && !strcmp(wifi_ssid, "preferred"));
    task_fails = false;
    repeater = true;
    assert(solar_os_wifi_connect_saved() == ESP_OK && !pending_task);
    assert(scans == 6 && connects == 7 && !strcmp(wifi_ssid, "preferred"));
}
''')
