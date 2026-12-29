/* Drive the production Wi-Fi TUI and check that its footer reports a failed
 * attempt and never keeps a message after the station has moved on. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include "../../src/shell/solar_os_shell_wifi_tui.c"

#define HELP "arrows select/change  enter apply  esc exits"

static solar_os_wifi_status_t wifi;
static solar_os_wifi_state_t state_after_connect;
static esp_err_t connect_result;
static char station[WIFI_TUI_STATUS_MAX];
static char footer[WIFI_TUI_STATUS_MAX];
static char reconnect_value[WIFI_TUI_STATUS_MAX];
static solar_os_wifi_reconnect_t reconnect = {.enabled = true, .max_attempts = 15U};
static esp_err_t reconnect_result;

/* Wi-Fi service: connecting only starts the attempt, as on the device. */
void solar_os_wifi_get_status(solar_os_wifi_status_t *status) { *status = wifi; }
void solar_os_wifi_get_reconnect(solar_os_wifi_reconnect_t *out) { *out = reconnect; }
esp_err_t solar_os_wifi_set_reconnect(bool enabled, uint8_t max_attempts)
{
    if (reconnect_result != ESP_OK) return reconnect_result;
    reconnect.enabled = enabled;
    reconnect.max_attempts = max_attempts;
    return ESP_OK;
}
static esp_err_t begin_connect(void)
{
    if (connect_result != ESP_OK) return connect_result;
    strcpy(wifi.ssid, "home");
    wifi.state = state_after_connect;
    return ESP_OK;
}
esp_err_t solar_os_wifi_connect(const char *ssid, const char *password)
{ (void)password; assert(!strcmp(ssid, "home")); return begin_connect(); }
esp_err_t solar_os_wifi_connect_saved(void) { return begin_connect(); }
esp_err_t solar_os_wifi_start(void)
{ wifi.started = true; wifi.state = SOLAR_OS_WIFI_STATE_IDLE; return ESP_OK; }
esp_err_t solar_os_wifi_scan_start_async(void) { return ESP_OK; }
esp_err_t solar_os_wifi_scan_results(solar_os_wifi_ap_t *aps, size_t max_aps, size_t *found)
{
    assert(max_aps > 0U);
    aps[0] = (solar_os_wifi_ap_t){.ssid = "home"};
    *found = 1U;
    return ESP_OK;
}
const char *solar_os_wifi_state_name(solar_os_wifi_state_t state)
{
    return state == SOLAR_OS_WIFI_STATE_SCANNING ? "scanning" :
        state == SOLAR_OS_WIFI_STATE_DISCONNECTED ? "disconnected" : "other";
}
esp_err_t solar_os_wifi_stop(void) { return ESP_OK; }
esp_err_t solar_os_wifi_disconnect(void) { return ESP_OK; }
esp_err_t solar_os_wifi_scan_cancel_async(void) { return ESP_OK; }
esp_err_t solar_os_wifi_repeater_start(void)
{
    if (!wifi.connected && wifi.state != SOLAR_OS_WIFI_STATE_CONNECTING) {
        const esp_err_t err = begin_connect();
        if (err != ESP_OK) return err;
    }
    wifi.repeater_enabled = true;
    return ESP_OK;
}
esp_err_t solar_os_wifi_repeater_stop(void)
{ wifi.repeater_enabled = false; return ESP_OK; }
esp_err_t solar_os_wifi_ap_stop(void) { return ESP_OK; }
esp_err_t solar_os_wifi_ap_forget(void) { return ESP_OK; }
esp_err_t solar_os_wifi_forget_ssid(const char *ssid) { (void)ssid; return ESP_OK; }
bool solar_os_wifi_is_known_ssid(const char *ssid) { (void)ssid; return false; }
esp_err_t solar_os_wifi_ap_saved_get(solar_os_wifi_ap_config_t *config)
{ (void)config; return ESP_ERR_NOT_FOUND; }
esp_err_t solar_os_wifi_ap_start(const char *ssid, const char *password, const char *auth)
{ (void)ssid; (void)password; (void)auth; return ESP_OK; }
esp_err_t solar_os_wifi_ap_save(const char *ssid, const char *password, const char *auth)
{ (void)ssid; (void)password; (void)auth; return ESP_OK; }
esp_err_t solar_os_wifi_known(solar_os_wifi_profile_t *profiles, size_t max_profiles, size_t *count)
{ (void)profiles; (void)max_profiles; *count = 0U; return ESP_OK; }

/* Screen: keep only the station value and the footer. */
size_t solar_os_tui_rows(const solar_os_tui_t *tui) { (void)tui; return 15U; }
size_t solar_os_tui_cols(const solar_os_tui_t *tui) { (void)tui; return 60U; }
esp_err_t solar_os_tui_write_cell(solar_os_tui_t *tui, size_t row, size_t col, size_t width,
                                  const char *text, uint8_t attr)
{
    (void)tui; (void)width; (void)attr;
    if (row == WIFI_TUI_STATION + 1U && col > 0U) strlcpy(station, text, sizeof(station));
    if (row == WIFI_TUI_RECONNECT + 1U && col > 0U) {
        strlcpy(reconnect_value, text, sizeof(reconnect_value));
    }
    return ESP_OK;
}
esp_err_t solar_os_tui_draw_footer(solar_os_tui_t *tui, const char *status, const char *help)
{
    (void)tui;
    strlcpy(footer, status[0] != '\0' ? status : help, sizeof(footer));
    return ESP_OK;
}
solar_os_tui_input_action_t solar_os_tui_input_key(
    char *text, size_t capacity, solar_os_tui_input_state_t *state, uint32_t key, size_t cells)
{
    (void)text; (void)capacity; (void)state; (void)cells;
    return key == '\r' ? SOLAR_OS_TUI_INPUT_SUBMIT : SOLAR_OS_TUI_INPUT_NONE;
}
solar_os_tui_input_action_t solar_os_tui_input_text(
    char *text, size_t capacity, solar_os_tui_input_state_t *state,
    const char *input, size_t length, size_t cells)
{
    (void)text; (void)capacity; (void)state; (void)input; (void)length; (void)cells;
    return SOLAR_OS_TUI_INPUT_NONE;
}
esp_err_t solar_os_tui_screen_begin(solar_os_tui_t *tui, solar_os_context_t *ctx)
{ (void)tui; (void)ctx; return ESP_OK; }
void solar_os_tui_end(solar_os_tui_t *tui) { (void)tui; }
void solar_os_tui_clear(solar_os_tui_t *tui) { (void)tui; }
void solar_os_tui_refresh(solar_os_tui_t *tui) { (void)tui; }
esp_err_t solar_os_tui_set_cursor_visible(solar_os_tui_t *tui, bool visible)
{ (void)tui; (void)visible; return ESP_OK; }
esp_err_t solar_os_tui_vrule(solar_os_tui_t *tui, size_t row, size_t col, size_t height,
                             uint8_t width, uint8_t attr)
{ (void)tui; (void)row; (void)col; (void)height; (void)width; (void)attr; return ESP_OK; }
esp_err_t solar_os_tui_text_popup(solar_os_tui_t *tui, const solar_os_tui_rect_t *bounds,
                                  const char *title, const char *text, solar_os_tui_rect_t *popup)
{ (void)tui; (void)bounds; (void)title; (void)text; (void)popup; return ESP_OK; }
esp_err_t solar_os_tui_draw_title(solar_os_tui_t *tui, const char *title, const char *detail)
{ (void)tui; (void)title; (void)detail; return ESP_OK; }
esp_err_t solar_os_tui_draw_input(solar_os_tui_t *tui, size_t row, size_t col, size_t width,
                                  const char *label, const char *text,
                                  solar_os_tui_input_state_t *state, uint8_t attr)
{
    (void)tui; (void)row; (void)col; (void)width;
    (void)label; (void)text; (void)state; (void)attr;
    return ESP_OK;
}
size_t solar_os_tui_screen_content_rows(const solar_os_tui_t *tui, size_t top, size_t bottom)
{ (void)tui; return 15U - top - bottom; }
size_t solar_os_tui_screen_content_end(const solar_os_tui_t *tui, size_t bottom)
{ (void)tui; return 15U - bottom; }
void solar_os_tui_viewport_reconcile(solar_os_tui_viewport_t *viewport, size_t count, size_t rows)
{ (void)viewport; (void)count; (void)rows; }
bool solar_os_tui_viewport_key(solar_os_tui_viewport_t *viewport, uint8_t key, size_t count,
                               size_t rows, bool wrap)
{ (void)viewport; (void)key; (void)count; (void)rows; (void)wrap; return false; }
void solar_os_context_finish(solar_os_context_t *ctx, int exit_code, const char *message)
{ (void)ctx; (void)exit_code; (void)message; }
esp_err_t solar_os_context_request_launch_ex(solar_os_context_t *ctx, const solar_os_app_t *app,
                                             int argc, char **argv, solar_os_launch_policy_t policy)
{ (void)ctx; (void)app; (void)argc; (void)argv; (void)policy; return ESP_OK; }
const char *solar_os_shell_error_text(esp_err_t error) { (void)error; return "error"; }

static void press_enter(void)
{
    solar_os_event_t event = {.type = SOLAR_OS_EVENT_CHAR};
    event.data.ch = '\r';
    assert(wifi_tui_event(NULL, &event));
}

static void tick(void)
{
    static uint32_t now_ms = 1U;
    solar_os_event_t event = {.type = SOLAR_OS_EVENT_TICK};
    event.data.tick_ms = now_ms += WIFI_TUI_REFRESH_MS;
    assert(wifi_tui_event(NULL, &event));
}

static void expect(const char *route, const char *want_station, const char *want_footer)
{
    if (strcmp(station, want_station) != 0 || strcmp(footer, want_footer) != 0) {
        fprintf(stderr, "%s: station \"%s\" (want \"%s\"), footer \"%s\" (want \"%s\")\n",
                route, station, want_station, footer, want_footer);
        exit(1);
    }
}

static void begin(wifi_tui_item_t item)
{
    wifi = (solar_os_wifi_status_t){
        .started = item != WIFI_TUI_RADIO,
        .state = item != WIFI_TUI_RADIO ? SOLAR_OS_WIFI_STATE_IDLE : SOLAR_OS_WIFI_STATE_OFF,
        .has_saved_config = true,
        .saved_ssid = "home",
    };
    assert(wifi_tui_start(NULL) == ESP_OK);
    wifi_tui.selected = item;
    press_enter();
    if (item == WIFI_TUI_SCAN) {
        tick();        /* results arrive */
        press_enter(); /* pick the network */
        press_enter(); /* submit the password */
    }
    tick();
    tick();
}

static void check(const char *route, wifi_tui_item_t item, bool scans, bool connects)
{
    connect_result = ESP_OK;
    state_after_connect = scans ? SOLAR_OS_WIFI_STATE_SCANNING : SOLAR_OS_WIFI_STATE_CONNECTING;
    begin(item);
    assert(wifi_tui.view == WIFI_TUI_VIEW_MAIN);
    assert(!strcmp(station, scans ? "scanning" : "connecting home"));

    wifi.connected = wifi.has_ip = connects;
    wifi.state = connects ? SOLAR_OS_WIFI_STATE_CONNECTED : SOLAR_OS_WIFI_STATE_DISCONNECTED;
    wifi.disconnect_reason = connects ? 0U : WIFI_REASON_NO_AP_FOUND;
    strcpy(wifi.ip, connects ? "192.0.2.10" : "");
    tick();
    expect(route, connects ? "home 192.0.2.10" : "disconnected",
           connects ? HELP : "connect failed: network not found");
}

static void check_reason(solar_os_wifi_state_t state, uint8_t reason, const char *want_footer)
{
    wifi.state = state;
    wifi.disconnect_reason = reason;
    tick();
    if (strcmp(footer, want_footer) != 0) {
        fprintf(stderr, "reason %u: footer \"%s\" (want \"%s\")\n",
                (unsigned)reason, footer, want_footer);
        exit(1);
    }
}

static void check_failures(void)
{
    const solar_os_wifi_state_t down = SOLAR_OS_WIFI_STATE_DISCONNECTED;
    state_after_connect = SOLAR_OS_WIFI_STATE_CONNECTING;
    begin(WIFI_TUI_STATION);
    /* Leaving the previous network is not a failure of the new attempt. */
    check_reason(down, WIFI_REASON_ASSOC_LEAVE, HELP);
    check_reason(down, WIFI_REASON_STA_LEAVING, HELP);
    check_reason(down, WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT, "connect failed: check the password");
    check_reason(down, WIFI_REASON_AUTH_FAIL, "connect failed: check the password");
    check_reason(down, WIFI_REASON_HANDSHAKE_TIMEOUT, "connect failed: check the password");
    check_reason(down, WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD,
                 "connect failed: security mismatch");
    check_reason(down, WIFI_REASON_ASSOC_TOOMANY, "connect failed: reason 5");
    check_reason(SOLAR_OS_WIFI_STATE_FAILED, 0U, "connect failed");

    /* An automatic retry replaces the message, also when it succeeds. */
    check_reason(SOLAR_OS_WIFI_STATE_CONNECTING, WIFI_REASON_AUTH_FAIL, HELP);
    check_reason(down, WIFI_REASON_AUTH_FAIL, "connect failed: check the password");
    check_reason(SOLAR_OS_WIFI_STATE_CONNECTED, 0U, HELP);
    /* The attempt is over, so losing the link later is not its failure. */
    check_reason(down, WIFI_REASON_BEACON_TIMEOUT, HELP);

    /* Moving to another row clears the message, like any other one. */
    begin(WIFI_TUI_STATION);
    check_reason(down, WIFI_REASON_AUTH_FAIL, "connect failed: check the password");
    solar_os_event_t event = {.type = SOLAR_OS_EVENT_CHAR};
    event.data.ch = SOLAR_OS_KEY_DOWN;
    assert(wifi_tui_event(NULL, &event));
    assert(!strcmp(footer, HELP));
}

static void check_repeater(void)
{
    connect_result = ESP_OK;
    state_after_connect = SOLAR_OS_WIFI_STATE_CONNECTING;
    begin(WIFI_TUI_REPEATER);
    expect("repeater connecting", "connecting home", HELP);
    check_reason(SOLAR_OS_WIFI_STATE_DISCONNECTED, WIFI_REASON_AUTH_FAIL,
                 "connect failed: check the password");
    check_reason(SOLAR_OS_WIFI_STATE_CONNECTING, WIFI_REASON_AUTH_FAIL, HELP);
    check_reason(SOLAR_OS_WIFI_STATE_CONNECTED, 0U, HELP);

    /* Enabling the repeater when the station is already online is a completed action. */
    wifi.repeater_enabled = false;
    wifi.connected = wifi.has_ip = true;
    press_enter();
    assert(!strcmp(footer, "repeater on"));
    press_enter();
    assert(!strcmp(footer, "repeater off; station retained"));

    /* Stopping a repeater clears an outstanding upstream failure. */
    begin(WIFI_TUI_REPEATER);
    check_reason(SOLAR_OS_WIFI_STATE_DISCONNECTED, WIFI_REASON_AUTH_FAIL,
                 "connect failed: check the password");
    press_enter();
    assert(!strcmp(footer, "repeater off; station retained"));
}

/* The row turns reconnecting off and on, and keeps the limit set in the shell. */
static void check_reconnect(void)
{
    connect_result = ESP_OK;
    begin(WIFI_TUI_RECONNECT);
    assert(!reconnect.enabled && !strcmp(reconnect_value, "off"));
    assert(!strcmp(footer, "auto reconnect off"));
    press_enter();
    assert(reconnect.enabled && reconnect.max_attempts == 15U);
    assert(!strcmp(reconnect_value, "backoff, 15 tries"));
    assert(!strcmp(footer, "auto reconnect on"));
    reconnect.max_attempts = 0U;
    tick();
    assert(!strcmp(reconnect_value, "backoff, no limit"));
    reconnect_result = ESP_FAIL;
    press_enter();
    assert(reconnect.enabled && !strcmp(footer, "error"));
}

int main(void)
{
    wifi_tui_state = calloc(1U, sizeof(wifi_tui_state_t));
    assert(wifi_tui_state != NULL);
    for (int connects = 0; connects <= 1; connects++) {
        check("scan list", WIFI_TUI_SCAN, false, connects);
        for (int scans = 0; scans <= 1; scans++) {
            check("station row", WIFI_TUI_STATION, scans, connects);
            check("radio row", WIFI_TUI_RADIO, scans, connects);
        }
    }

    check_failures();
    check_repeater();
    check_reconnect();

    /* An attempt that cannot start is a result, so it stays on screen. */
    connect_result = ESP_FAIL;
    begin(WIFI_TUI_STATION);
    assert(!strcmp(footer, "connect failed: error"));
    free(wifi_tui_state);
    puts("wifi_tui_footer_test: PASS");
    return 0;
}
