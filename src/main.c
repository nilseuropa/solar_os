#include "drivers/solar_os_gpio_isr.h"
#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "esp_attr.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "sdkconfig.h"
#include "nvs_flash.h"
#if SOLAR_OS_BOARD_HAS_DISPLAY
#include "solar_os_board_display.h"
#endif
#include "solar_os_board_caps.h"
#include "solar_os_board_boot.h"
#include "solar_os_boot_services.h"
#include "solar_os.h"
#include "solar_os_app_registry.h"
#include "solar_os_adc_dpad.h"
#include "solar_os_audio.h"
#include "solar_os_battery.h"
#include "solar_os_ble_keyboard.h"
#include "solar_os_buttons.h"
#include "solar_os_cdc.h"
#include "solar_os_config.h"
#if SOLAR_OS_PACKAGE_SERVICE_USB_HOST
#include "solar_os_usb.h"
#endif
#if SOLAR_OS_PACKAGE_JOB_SCREEN_KEYBOARD
#include "solar_os_screen_keyboard_job.h"
#endif
#include "solar_os_display.h"
#if SOLAR_OS_PACKAGE_SERVICE_EXPANSION
#include "solar_os_expansion.h"
#endif
#if SOLAR_OS_PACKAGE_SERVICE_ESPNOW
#include "solar_os_espnow.h"
#endif
#include "solar_os_gfx_internal.h"
#include "solar_os_fonts.h"
#include "solar_os_input.h"
#include "solar_os_input_actions.h"
#ifdef SOLAR_OS_BOARD_KEY_GPIO_LINE
#include "solar_os_gpio_controller.h"
#endif
#if SOLAR_OS_PACKAGE_EXPANSION_TDECK_KEYBOARD
#include "solar_os_tdeck_keyboard.h"
#endif
#if SOLAR_OS_PACKAGE_EXPANSION_TRACKBALL
#include "solar_os_trackball.h"
#endif
#if SOLAR_OS_PACKAGE_SERVICE_INBOX
#include "solar_os_inbox.h"
#endif
#include "solar_os_jobs.h"
#include "solar_os_font_packs.h"
#include "solar_os_log.h"
#include "solar_os_memory.h"
#include "solar_os_port_shell.h"
#include "solar_os_power.h"
#include "solar_os_shutdown.h"
#if SOLAR_OS_PACKAGE_SERVICE_SC2_RELAY
#include "solar_os_sc2_sync.h"
#endif
#if SOLAR_OS_PACKAGE_SERVICE_GNSS
#include "solar_os_gnss.h"
#endif
#if SOLAR_OS_PACKAGE_SERVICE_NFC
#include "solar_os_nfc.h"
#endif
#if SOLAR_OS_PACKAGE_SERVICE_MODEM
#include "solar_os_modem.h"
#endif
#include "solar_os_radio.h"
#if SOLAR_OS_PACKAGE_SERVICE_MESHCORE_BLE
#include "solar_os_messaging.h"
#endif
#include "solar_os_rtc.h"
#include "solar_os_schedule.h"
#include "solar_os_sessions.h"
#include "solar_os_shell.h"
#include "solar_os_scheduler.h"
#include "solar_os_splash.h"
#include "solar_os_storage.h"
#include "solar_os_terminal_internal.h"
#include "solar_os_time.h"
#include "solar_os_uart.h"
#include "solar_os_wifi.h"
#if SOLAR_OS_PACKAGE_SERVICE_WIREGUARD
#include "solar_os_wireguard.h"
#endif
#include "solar_os_board.h"

#ifndef SOLAR_OS_BOARD_PIN_KEY
#define SOLAR_OS_BOARD_PIN_KEY 0
#endif
#ifndef SOLAR_OS_BOARD_KEY_ACTIVE_LEVEL
#define SOLAR_OS_BOARD_KEY_ACTIVE_LEVEL 0
#endif
#ifndef SOLAR_OS_BOARD_KEY_PULL_UP
#define SOLAR_OS_BOARD_KEY_PULL_UP 0
#endif
#ifndef SOLAR_OS_BOARD_KEY_PULL_DOWN
#define SOLAR_OS_BOARD_KEY_PULL_DOWN 0
#endif

#define KEY_SHORT_PRESS_MIN_MS 30
#define KEY_LONG_PRESS_MS 1200
#define KEY_RELEASE_STABLE_MS 60
#define KEY_RELEASE_STABLE_TIMEOUT_MS 600
#ifndef SOLAR_OS_BOARD_SLEEP_SUSPEND_DISPLAY
#define SOLAR_OS_BOARD_SLEEP_SUSPEND_DISPLAY 0
#endif
#ifdef SOLAR_OS_BOARD_KEY_GPIO_LINE
#define KEY_LINE_POLL_MS 10U
#define KEY_LINE_DEBOUNCE_MS 25U
#endif
#ifdef SOLAR_OS_BOARD_PIN_KEY_WAKE
#define KEY_WAKE_GPIO SOLAR_OS_BOARD_PIN_KEY_WAKE
#define KEY_WAKE_AVAILABLE SOLAR_OS_BOARD_HAS_KEY
#elif defined(SOLAR_OS_BOARD_KEY_GPIO_LINE) || defined(SOLAR_OS_BOARD_KEY_NO_RTC_WAKE)
#define KEY_WAKE_GPIO SOLAR_OS_BOARD_PIN_KEY
#define KEY_WAKE_AVAILABLE 0
#else
#define KEY_WAKE_GPIO SOLAR_OS_BOARD_PIN_KEY
#define KEY_WAKE_AVAILABLE SOLAR_OS_BOARD_HAS_KEY
#endif
#if KEY_WAKE_AVAILABLE
#define KEY_WAKE_MASK (1ULL << KEY_WAKE_GPIO)
#else
#define KEY_WAKE_MASK 0ULL
#endif
#ifndef SOLAR_OS_BOARD_KEY_WAKE_ACTIVE_LEVEL
#define SOLAR_OS_BOARD_KEY_WAKE_ACTIVE_LEVEL SOLAR_OS_BOARD_KEY_ACTIVE_LEVEL
#endif
#ifndef SOLAR_OS_BOARD_KEY_WAKE_PULL_UP
#define SOLAR_OS_BOARD_KEY_WAKE_PULL_UP SOLAR_OS_BOARD_KEY_PULL_UP
#endif
#ifndef SOLAR_OS_BOARD_KEY_WAKE_PULL_DOWN
#define SOLAR_OS_BOARD_KEY_WAKE_PULL_DOWN SOLAR_OS_BOARD_KEY_PULL_DOWN
#endif
#if SOLAR_OS_BOARD_KEY_WAKE_ACTIVE_LEVEL == 0
#if CONFIG_IDF_TARGET_ESP32
#define KEY_WAKE_MODE ESP_EXT1_WAKEUP_ALL_LOW
#else
#define KEY_WAKE_MODE ESP_EXT1_WAKEUP_ANY_LOW
#endif
#else
#define KEY_WAKE_MODE ESP_EXT1_WAKEUP_ANY_HIGH
#endif
#ifdef SOLAR_OS_BOARD_PIN_SLEEP_WAKE
#define SLEEP_WAKE_AVAILABLE 1
#else
#define SLEEP_WAKE_AVAILABLE KEY_WAKE_AVAILABLE
#define SOLAR_OS_BOARD_PIN_SLEEP_WAKE KEY_WAKE_GPIO
#endif
#ifndef SOLAR_OS_BOARD_SLEEP_WAKE_ACTIVE_LEVEL
#define SOLAR_OS_BOARD_SLEEP_WAKE_ACTIVE_LEVEL SOLAR_OS_BOARD_KEY_WAKE_ACTIVE_LEVEL
#endif
#ifndef SOLAR_OS_BOARD_SLEEP_WAKE_PULL_UP
#define SOLAR_OS_BOARD_SLEEP_WAKE_PULL_UP SOLAR_OS_BOARD_KEY_WAKE_PULL_UP
#endif
#ifndef SOLAR_OS_BOARD_SLEEP_WAKE_PULL_DOWN
#define SOLAR_OS_BOARD_SLEEP_WAKE_PULL_DOWN SOLAR_OS_BOARD_KEY_WAKE_PULL_DOWN
#endif
#if SLEEP_WAKE_AVAILABLE
#define SLEEP_WAKE_MASK (1ULL << SOLAR_OS_BOARD_PIN_SLEEP_WAKE)
#else
#define SLEEP_WAKE_MASK 0ULL
#endif
/* A keyboard command can still have Enter held, with a release event and
 * shared peripheral IRQ acknowledgement pending in its polling worker. */
#define SLEEP_WAKE_RELEASE_TIMEOUT_MS \
    (SOLAR_OS_BOARD_HAS_WIRED_KEYBOARD ? 3000U : KEY_RELEASE_STABLE_TIMEOUT_MS)
#if SOLAR_OS_BOARD_SLEEP_WAKE_ACTIVE_LEVEL == 0
#if CONFIG_IDF_TARGET_ESP32
#define SLEEP_WAKE_MODE ESP_EXT1_WAKEUP_ALL_LOW
#else
#define SLEEP_WAKE_MODE ESP_EXT1_WAKEUP_ANY_LOW
#endif
#else
#define SLEEP_WAKE_MODE ESP_EXT1_WAKEUP_ANY_HIGH
#endif
#define BLE_SLEEP_DISCONNECT_TIMEOUT_MS 1500
#define RADIO_RESUME_PM_HOLDOFF_MS 15000
#define STATUS_UPDATE_INTERVAL_MS 1000
#define RUNTIME_CADENCE_LOG_INTERVAL_MS 60000U
#define SESSION_OVERLAY_TITLE_MAX 48
#define SESSION_OVERLAY_MS 900
#define BLE_PAIRING_RESULT_MS 4000U
#define SLEEP_REASON_MAX 32

static const char *TAG = "solar_os";

static void log_runtime_memory(void)
{
    ESP_LOGI(TAG,
             "runtime memory: internal free=%u largest=%u dma free=%u largest=%u psram free=%u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA | MALLOC_CAP_8BIT),
             (unsigned)solar_os_memory_dl_free_bytes(true));
}

#if SOLAR_OS_BOARD_HAS_DISPLAY
static solar_os_board_display_t board_display;
#endif
static solar_os_terminal_t *terminal;
static solar_os_terminal_t *shell_terminal;
static u8g2_t *display_u8g2;
static solar_os_gfx_t gfx;
static EXT_RAM_BSS_ATTR solar_os_context_t os_ctx;
static bool alt_prefix_pending;
/* Dead key typed into the current input focus, waiting for its character. */
static solar_os_input_compose_t text_compose;
typedef struct {
    const solar_os_app_t *app;
    uint8_t session_id;
    char target[SOLAR_OS_DISPLAY_TARGET_NAME_MAX];
} text_compose_focus_t;
static text_compose_focus_t text_compose_focus;

/* A pending dead key belongs to the focus it was typed in. */
static void clear_text_compose(void)
{
    text_compose = (solar_os_input_compose_t){0};
}
static uint32_t session_overlay_until_ms;
static char session_overlay_title[SESSION_OVERLAY_TITLE_MAX];
static u8g2_t *session_overlay_u8g2;
static volatile bool key_irq_pending;
static bool key_interrupt_ready;
static bool key_pressed;
static bool key_long_press_fired;
static bool key_ignore_until_released;
static solar_os_power_key_action_t key_release_action = SOLAR_OS_POWER_KEY_ACTION_OFF;
static solar_os_input_source_t key_input_source;
static bool deferred_sleep_pending;
static bool deferred_sleep_deep;
static char deferred_sleep_reason[SLEEP_REASON_MAX];
static uint32_t suspend_input_key_press_generation;
#if SOLAR_OS_PACKAGE_SERVICE_BLE
static uint32_t suspend_ble_wake_generation;
#endif
static uint32_t key_pressed_ms;
#ifdef SOLAR_OS_BOARD_KEY_GPIO_LINE
static solar_os_gpio_line_ref_t key_line;
static bool key_line_ready, key_line_raw, key_line_pressed;
static uint32_t key_line_polled_ms, key_line_changed_ms;
#endif
static uint32_t last_status_update_ms;
static uint32_t last_terminal_draw_ms;
static uint32_t last_session_overlay_draw_ms;
static bool session_overlay_persistent;
static bool session_overlay_after_next_frame;
#if SOLAR_OS_PACKAGE_SERVICE_BLE
static u8g2_t *pairing_overlay_u8g2;
#endif
static bool session_switch_alt_held;
static uint8_t session_switch_nav_held;
static solar_os_runtime_loop_stats_t runtime_loop_stats;

static void process_app_requests(void);
static void maybe_enter_deferred_sleep(void);
static void maybe_enter_idle_sleep(void);
static void update_status(void);
static void exit_suspend(const char *reason);

static uint32_t millis_u32(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000ULL);
}

static bool board_has(solar_os_board_capability_t capability)
{
    return solar_os_board_has(capability);
}

static bool key_level_is_pressed(int level)
{
    return level == SOLAR_OS_BOARD_KEY_ACTIVE_LEVEL;
}

static bool key_button_is_pressed(void)
{
#ifdef SOLAR_OS_BOARD_KEY_GPIO_LINE
    if (!board_has(SOLAR_OS_BOARD_CAP_KEY) || !key_line_ready) return false;
    const uint32_t now_ms = millis_u32();
    if ((uint32_t)(now_ms - key_line_polled_ms) >= KEY_LINE_POLL_MS) {
        key_line_polled_ms = now_ms;
        bool level;
        if (solar_os_gpio_line_read(&key_line, &level) == ESP_OK) {
            const bool down = key_level_is_pressed(level);
            if (down != key_line_raw) {
                key_line_raw = down;
                key_line_changed_ms = now_ms;
            } else if ((uint32_t)(now_ms - key_line_changed_ms) >= KEY_LINE_DEBOUNCE_MS) {
                key_line_pressed = down;
            }
        }
    }
    return key_line_pressed;
#else
    return board_has(SOLAR_OS_BOARD_CAP_KEY) &&
        key_level_is_pressed(gpio_get_level(SOLAR_OS_BOARD_PIN_KEY));
#endif
}

static bool key_rtc_is_pressed(void)
{
#if KEY_WAKE_AVAILABLE
    return rtc_gpio_get_level(KEY_WAKE_GPIO) == SOLAR_OS_BOARD_KEY_WAKE_ACTIVE_LEVEL;
#else
    return false;
#endif
}

static bool key_wake_released(bool rtc)
{
    if (!KEY_WAKE_AVAILABLE) return false;
    const bool pending = rtc ? key_rtc_is_pressed() :
        gpio_get_level(KEY_WAKE_GPIO) == SOLAR_OS_BOARD_KEY_WAKE_ACTIVE_LEVEL;
#ifdef SOLAR_OS_BOARD_KEY_GPIO_LINE
    bool level;
    if (!key_line_ready || solar_os_gpio_line_read(&key_line, &level) != ESP_OK) return false;
    const bool released = !key_level_is_pressed(level);
    if (solar_os_gpio_line_acknowledge_interrupt(&key_line) != ESP_OK || !released) return false;
#endif
    /* Reading a held button can clear its IRQ. Check the actual button too,
     * and require the acknowledged interrupt line to stay quiet. */
    return !pending && !(rtc ? key_rtc_is_pressed() :
        gpio_get_level(KEY_WAKE_GPIO) == SOLAR_OS_BOARD_KEY_WAKE_ACTIVE_LEVEL);
}

static uint8_t wifi_level_from_rssi(int8_t rssi)
{
    if (rssi >= -60) {
        return 3;
    }
    if (rssi >= -75) {
        return 2;
    }
    if (rssi >= -90) {
        return 1;
    }
    return 0;
}

static esp_err_t init_nvs(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_INVALID_STATE) {
        return ESP_OK;
    }
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
        if (ret == ESP_ERR_INVALID_STATE) {
            return ESP_OK;
        }
    }
    return ret;
}

static void print_boot_summary(void)
{
    esp_chip_info_t chip_info;
    uint32_t flash_size = 0;

    esp_chip_info(&chip_info);
    ESP_ERROR_CHECK(esp_flash_get_size(NULL, &flash_size));

    SOLAR_OS_LOGI(TAG, "%s starter", SOLAR_OS_BOARD_NAME);
    SOLAR_OS_LOGI(TAG, "Board target: %s", SOLAR_OS_BOARD_ID);
#ifdef SOLAR_OS_BOARD_MODULE_NAME
    SOLAR_OS_LOGI(TAG, "Module: %s", SOLAR_OS_BOARD_MODULE_NAME);
#endif
    SOLAR_OS_LOGI(TAG, "Cores: %d, revision: %d", chip_info.cores, chip_info.revision);
    SOLAR_OS_LOGI(TAG,
                  "Features: Wi-Fi=%s BLE=%s",
                  (chip_info.features & CHIP_FEATURE_WIFI_BGN) ? "yes" : "no",
                  (chip_info.features & CHIP_FEATURE_BLE) ? "yes" : "no");
    SOLAR_OS_LOGI(TAG, "Flash: %" PRIu32 " MB", flash_size / (1024 * 1024));
#if SOLAR_OS_BOARD_HAS_PSRAM
    SOLAR_OS_LOGI(TAG,
                  "PSRAM: declared %u bytes, heap %u bytes",
                  (unsigned)SOLAR_OS_BOARD_PSRAM_BYTES,
                  (unsigned)heap_caps_get_total_size(MALLOC_CAP_SPIRAM));
#else
    SOLAR_OS_LOGI(TAG,
                  "PSRAM: not declared, heap %u bytes",
                  (unsigned)heap_caps_get_total_size(MALLOC_CAP_SPIRAM));
#endif

    char caps[SOLAR_OS_BOARD_CAPABILITIES_TEXT_MAX];
    solar_os_board_capabilities_format(caps, sizeof(caps));
    SOLAR_OS_LOGI(TAG, "Board capabilities: %s", caps);

#ifdef SOLAR_OS_BOARD_DISPLAY_CONTROLLER
    SOLAR_OS_LOGI(TAG,
                  "Display: %s %dx%d",
                  SOLAR_OS_BOARD_DISPLAY_CONTROLLER,
                  SOLAR_OS_BOARD_DISPLAY_WIDTH,
                  SOLAR_OS_BOARD_DISPLAY_HEIGHT);
#endif
#ifdef SOLAR_OS_BOARD_I2C_PORT
    SOLAR_OS_LOGI(TAG,
                  "I2C%d pins: SDA=%d SCL=%d",
                  (int)SOLAR_OS_BOARD_I2C_PORT,
                  SOLAR_OS_BOARD_PIN_I2C_SDA,
                  SOLAR_OS_BOARD_PIN_I2C_SCL);
#endif
#ifdef SOLAR_OS_BOARD_SPI_HOST
#ifdef SOLAR_OS_BOARD_SPI_NAME
    SOLAR_OS_LOGI(TAG,
                  "%s pins: SCK=%d MISO=%d MOSI=%d",
                  SOLAR_OS_BOARD_SPI_NAME,
                  SOLAR_OS_BOARD_PIN_SPI_SCLK,
                  SOLAR_OS_BOARD_PIN_SPI_MISO,
                  SOLAR_OS_BOARD_PIN_SPI_MOSI);
#else
    SOLAR_OS_LOGI(TAG,
                  "SPI%d pins: SCK=%d MISO=%d MOSI=%d",
                  (int)SOLAR_OS_BOARD_SPI_HOST,
                  SOLAR_OS_BOARD_PIN_SPI_SCLK,
                  SOLAR_OS_BOARD_PIN_SPI_MISO,
                  SOLAR_OS_BOARD_PIN_SPI_MOSI);
#endif
#endif
#ifdef SOLAR_OS_BOARD_PIN_SDMMC_CLK
    SOLAR_OS_LOGI(TAG,
                  "SDMMC pins: CLK=%d CMD=%d D0=%d",
                  SOLAR_OS_BOARD_PIN_SDMMC_CLK,
                  SOLAR_OS_BOARD_PIN_SDMMC_CMD,
                  SOLAR_OS_BOARD_PIN_SDMMC_D0);
#endif
#ifdef SOLAR_OS_BOARD_UART_PORT
    SOLAR_OS_LOGI(TAG,
                  "UART%d pins: TX=%d RX=%d",
                  (int)SOLAR_OS_BOARD_UART_PORT,
                  SOLAR_OS_BOARD_PIN_UART_TX,
                  SOLAR_OS_BOARD_PIN_UART_RX);
#endif
#ifdef SOLAR_OS_BOARD_EXPANSION_GPIO_LIST
    SOLAR_OS_LOGI(TAG, "Expansion GPIOs: %s", SOLAR_OS_BOARD_EXPANSION_GPIO_LIST);
#endif
#ifdef SOLAR_OS_BOARD_USER_GPIO_LIST
    SOLAR_OS_LOGI(TAG, "Runtime GPIOs: %s", SOLAR_OS_BOARD_USER_GPIO_LIST);
#endif
    if (board_has(SOLAR_OS_BOARD_CAP_KEY)) {
#ifdef SOLAR_OS_BOARD_KEY_GPIO_LINE
        SOLAR_OS_LOGI(TAG, "KEY line: %s", SOLAR_OS_BOARD_KEY_GPIO_LINE);
#else
        SOLAR_OS_LOGI(TAG, "KEY pin: %d", SOLAR_OS_BOARD_PIN_KEY);
#endif
    }
}

#ifndef SOLAR_OS_BOARD_KEY_GPIO_LINE
static void IRAM_ATTR key_button_isr(void *arg)
{
    (void)arg;
    key_irq_pending = true;
}
#endif

static void draw_terminal_if_needed(void)
{
    if (!solar_os_context_graphics_active(&os_ctx) &&
        terminal != NULL &&
        solar_os_terminal_needs_draw(terminal)) {
        const uint32_t now_ms = millis_u32();
        const uint32_t frame_interval_ms = SOLAR_OS_BOARD_DISPLAY_FRAME_INTERVAL_MS;
        if (frame_interval_ms != 0U &&
            last_terminal_draw_ms != 0U &&
            now_ms - last_terminal_draw_ms < frame_interval_ms) {
            return;
        }
        last_terminal_draw_ms = now_ms;
        solar_os_terminal_draw(terminal);
    }
}

static void draw_session_overlay_if_needed(void)
{
    if (session_overlay_u8g2 == NULL || session_overlay_until_ms == 0) {
        return;
    }

    const uint32_t now_ms = millis_u32();
    if (!session_overlay_persistent &&
        (int32_t)(now_ms - session_overlay_until_ms) >= 0) {
        session_overlay_until_ms = 0;
        session_overlay_title[0] = '\0';
        last_session_overlay_draw_ms = 0U;
        session_overlay_persistent = false;
        session_overlay_after_next_frame = false;
        (void)solar_os_display_set_overlay_active(session_overlay_u8g2, false);
        session_overlay_u8g2 = NULL;
        if (solar_os_context_graphics_active(&os_ctx)) {
            solar_os_sessions_dispatch_resume(now_ms);
        } else {
            solar_os_sessions_mark_foreground_dirty();
        }
        return;
    }

    if (last_session_overlay_draw_ms != 0U) {
        return;
    }
    last_session_overlay_draw_ms = now_ms;

    u8g2_t *u8g2 = session_overlay_u8g2;
    const int display_width = (int)u8g2_GetDisplayWidth(u8g2);
    const int display_height = (int)u8g2_GetDisplayHeight(u8g2);
    u8g2_SetFont(u8g2, u8g2_font_solar_os_default_b_14_tf);
    u8g2_SetFontMode(u8g2, 1);
    u8g2_SetFontPosBaseline(u8g2);

    int text_width = (int)u8g2_GetUTF8Width(u8g2, session_overlay_title);
    int box_width = text_width + 28;
    if (box_width < 96) {
        box_width = 96;
    }
    if (box_width > display_width - 24) {
        box_width = display_width - 24;
    }
    const int box_height = 38;
    const int box_x = (display_width - box_width) / 2;
    const int box_y = (display_height - box_height) / 2;
    int text_x = box_x + (box_width - text_width) / 2;
    if (text_x < box_x + 8) {
        text_x = box_x + 8;
    }
    const int text_y = box_y + 24;

    u8g2_SetDrawColor(u8g2, 1);
    u8g2_DrawBox(u8g2, box_x, box_y, box_width, box_height);
    u8g2_SetDrawColor(u8g2, 0);
    u8g2_DrawFrame(u8g2, box_x, box_y, box_width, box_height);
    u8g2_DrawUTF8(u8g2, text_x, text_y, session_overlay_title);
    solar_os_display_present_overlay(u8g2,
                                     (uint16_t)box_x,
                                     (uint16_t)box_y,
                                     (uint16_t)box_width,
                                     (uint16_t)box_height,
                                     session_overlay_after_next_frame);
}

static void close_session_overlay(void)
{
    if (session_overlay_until_ms == 0U) {
        return;
    }

    session_overlay_until_ms = 0U;
    session_overlay_title[0] = '\0';
    last_session_overlay_draw_ms = 0U;
    session_overlay_persistent = false;
    session_overlay_after_next_frame = false;
    (void)solar_os_display_set_overlay_active(session_overlay_u8g2, false);
    session_overlay_u8g2 = NULL;
    const uint32_t now_ms = millis_u32();
    if (solar_os_context_graphics_active(&os_ctx)) {
        solar_os_sessions_dispatch_resume(now_ms);
    } else {
        solar_os_sessions_mark_foreground_dirty();
    }
}

#if SOLAR_OS_PACKAGE_SERVICE_BLE
static void draw_pairing_line(u8g2_t *u8g2, const char *text, int x, int y, int width)
{
    const int text_width = u8g2_GetUTF8Width(u8g2, text);
    u8g2_DrawUTF8(u8g2, text_width < width ? x + (width - text_width) / 2 : x, y, text);
}

static void draw_pairing_overlay(u8g2_t *u8g2, const solar_os_ble_pairing_progress_t *progress)
{
    u8g2_t canvas = *u8g2;
    const int width = u8g2_GetDisplayWidth(&canvas);
    const int height = u8g2_GetDisplayHeight(&canvas);
    const bool compact = height < 80 || width < 160;
    const int box_width = width > 276 ? 260 : width - (compact ? 4 : 16);
    const int box_height = compact ? 30 : 74;
    const int x = (width - box_width) / 2;
    const int y = (height - box_height) / 2;
    if (box_width < 8 || y < 0) return;

    u8g2_SetMaxClipWindow(&canvas);
    u8g2_SetDrawColor(&canvas, 1);
    u8g2_DrawBox(&canvas, x, y, box_width, box_height);
    u8g2_SetDrawColor(&canvas, 0);
    u8g2_DrawFrame(&canvas, x, y, box_width, box_height);
    u8g2_SetFontMode(&canvas, 1);
    u8g2_SetFontPosBaseline(&canvas);
    const int inset = compact ? 3 : 8;
    const int left = x + inset;
    const int text_width = box_width - 2 * inset;
    u8g2_SetClipWindow(&canvas, left, y + 1, left + text_width, y + box_height - 1);
    const char *stage = solar_os_ble_pairing_stage_text(progress->stage);
    char detail[sizeof(progress->keyboard) + 8U] = "";
    if (progress->keyboard[0]) {
        snprintf(detail, sizeof(detail), "Found: %s", progress->keyboard);
    } else if (progress->stage == SOLAR_OS_BLE_PAIR_SCANNING ||
               progress->stage == SOLAR_OS_BLE_PAIR_NOT_FOUND) {
        strlcpy(detail, compact ? "Use pairing mode" : "Put keyboard in pairing mode",
                sizeof(detail));
    }
    if (compact && progress->stage == SOLAR_OS_BLE_PAIR_SCANNING) stage = "Scanning for BLE";
    if (progress->stage == SOLAR_OS_BLE_PAIR_CONNECTING) stage = "Connecting...";

    u8g2_SetFont(&canvas, compact ? u8g2_font_5x8_tf : u8g2_font_solar_os_default_b_14_tf);
    draw_pairing_line(&canvas, compact ? "Pair BLE keyboard" : "BLE keyboard pairing",
                      left, y + (compact ? 9 : 18), text_width);
    if (progress->stage == SOLAR_OS_BLE_PAIR_PASSKEY) {
        if (compact) {
            snprintf(detail, sizeof(detail), "%06lu on keyboard", (unsigned long)progress->passkey);
            draw_pairing_line(&canvas, detail, left, y + 18, text_width);
            draw_pairing_line(&canvas, "Then press Enter", left, y + 27, text_width);
        } else {
            snprintf(detail, sizeof(detail), "%06lu", (unsigned long)progress->passkey);
            u8g2_SetFont(&canvas, u8g2_font_solar_os_default_b_20_tf);
            draw_pairing_line(&canvas, detail, left, y + 39, text_width);
            u8g2_SetFont(&canvas, u8g2_font_solar_os_default_r_12_tf);
            draw_pairing_line(&canvas, "Type on the BLE keyboard", left, y + 54, text_width);
            draw_pairing_line(&canvas, "Then press Enter", left, y + 68, text_width);
        }
    } else {
        draw_pairing_line(&canvas, stage, left, y + (compact ? 18 : 42), text_width);
        if (!compact) u8g2_SetFont(&canvas, u8g2_font_solar_os_default_r_12_tf);
        draw_pairing_line(&canvas, detail, left, y + (compact ? 27 : 62), text_width);
    }
    solar_os_display_present_overlay(u8g2, x, y, box_width, box_height, false);
}

static void draw_pairing_overlay_if_needed(void)
{
    static uint32_t cursor;
    static uint32_t result_until_ms;
    static bool received_progress;
    static solar_os_ble_pairing_progress_t progress;
    const uint32_t now_ms = millis_u32();
    bool changed = false;
    while (solar_os_ble_keyboard_pairing_progress(&cursor, &progress)) changed = true;
    if (changed) {
        received_progress = true;
        result_until_ms = now_ms + BLE_PAIRING_RESULT_MS;
        solar_os_power_note_activity(now_ms);
    }
    if (!received_progress) return;
    const bool pending = progress.stage != SOLAR_OS_BLE_PAIR_READY &&
        (solar_os_ble_pairing_stage_active(progress.stage) ||
         (int32_t)(result_until_ms - now_ms) > 0);
    if (!pending) received_progress = false;
    u8g2_t *u8g2 = NULL;
    if (pending && !solar_os_display_primary_suspended()) {
        u8g2 = terminal != NULL && terminal->u8g2 != NULL ? terminal->u8g2 : display_u8g2;
        if (u8g2 == NULL) {
            solar_os_display_target_t target;
            if (solar_os_display_get_target(0, &target)) u8g2 = target.u8g2;
        }
    }
    if (pairing_overlay_u8g2 != NULL && pairing_overlay_u8g2 != u8g2) {
        (void)solar_os_display_set_overlay_active(pairing_overlay_u8g2, false);
        pairing_overlay_u8g2 = NULL;
        if (solar_os_context_graphics_active(&os_ctx)) {
            solar_os_sessions_dispatch_resume(now_ms);
        } else {
            solar_os_sessions_mark_foreground_dirty();
        }
    }
    if (u8g2 == NULL) return;
    if (pairing_overlay_u8g2 == NULL) {
        close_session_overlay();
#if SOLAR_OS_PACKAGE_JOB_SCREEN_KEYBOARD
        solar_os_screen_keyboard_hide();
#endif
    }
    if (pairing_overlay_u8g2 == NULL || changed) draw_pairing_overlay(u8g2, &progress);
    pairing_overlay_u8g2 = u8g2;
}
#endif

static void session_terminal_changed(solar_os_terminal_t *new_terminal, void *user)
{
    (void)user;
    terminal = new_terminal;
}

static void session_overlay_requested(const char *title,
                                      const char *target_name,
                                      bool after_next_frame,
                                      void *user)
{
    (void)user;
#if SOLAR_OS_PACKAGE_JOB_SCREEN_KEYBOARD
    solar_os_screen_keyboard_hide();
#endif

    solar_os_display_target_t target;
    u8g2_t *overlay_u8g2 = NULL;
    if (target_name != NULL && target_name[0] != '\0' &&
        solar_os_display_find_target(target_name, &target)) {
        overlay_u8g2 = target.u8g2;
    }
    if (overlay_u8g2 == NULL) {
        overlay_u8g2 = terminal != NULL ? terminal->u8g2 : display_u8g2;
    }
    if (overlay_u8g2 == NULL) {
        return;
    }
    if (title == NULL || title[0] == '\0') {
        close_session_overlay();
        return;
    }
#if SOLAR_OS_PACKAGE_SERVICE_BLE
    if (overlay_u8g2 == pairing_overlay_u8g2) return;
#endif

    const uint32_t now_ms = millis_u32();
    if (session_overlay_u8g2 != NULL &&
        session_overlay_u8g2 != overlay_u8g2) {
        (void)solar_os_display_set_overlay_active(session_overlay_u8g2, false);
    }
    session_overlay_u8g2 = overlay_u8g2;
    strlcpy(session_overlay_title, title, sizeof(session_overlay_title));
    session_overlay_persistent = session_switch_alt_held;
    session_overlay_after_next_frame = after_next_frame;
    session_overlay_until_ms = session_overlay_persistent ? UINT32_MAX :
        now_ms + SESSION_OVERLAY_MS;
    last_session_overlay_draw_ms = 0U;
    if (after_next_frame) {
        (void)solar_os_display_set_overlay_active(session_overlay_u8g2, false);
        /*
         * Discard the outgoing session's backing buffer without presenting an
         * empty frame. The incoming session supplies the next complete frame.
         */
        u8g2_ClearBuffer(session_overlay_u8g2);
    }
    draw_session_overlay_if_needed();
}

static void dispatch_app_resume(uint32_t now_ms)
{
    solar_os_sessions_dispatch_resume(now_ms);
}

static esp_err_t show_power_splash(const char *status)
{
    return solar_os_display_power_splash_enabled() ?
        solar_os_display_show_power_state(status) : ESP_OK;
}

static void resume_display_after_sleep(uint32_t now_ms)
{
    solar_os_display_clear_power_state();
#if !SOLAR_OS_BOARD_HAS_DISPLAY
    dispatch_app_resume(now_ms);
    return;
#else
    if (!solar_os_board_display_ready(&board_display)) {
        return;
    }

    const esp_err_t err = solar_os_board_display_resume(&board_display);
    if (err != ESP_OK) {
        SOLAR_OS_LOGW(TAG, "display resume failed: %s", esp_err_to_name(err));
        return;
    }

    dispatch_app_resume(now_ms);
    if (!solar_os_context_graphics_active(&os_ctx) && terminal != NULL) {
        solar_os_terminal_invalidate_render(terminal);
        draw_terminal_if_needed();
    }
#endif
}

static void enter_suspend(const char *reason)
{
#if SOLAR_OS_PACKAGE_JOB_SCREEN_KEYBOARD
    solar_os_screen_keyboard_hide();
#endif
    if (!board_has(SOLAR_OS_BOARD_CAP_KEY) && !SOLAR_OS_BOARD_HAS_WIRED_KEYBOARD) {
        SOLAR_OS_LOGW(TAG, "%s: suspend needs a key resume source", reason);
        return;
    }

    solar_os_power_status_t status;
    solar_os_power_get_status(&status);
    if (status.suspend_active) {
        return;
    }

    update_status();
    draw_terminal_if_needed();

    suspend_input_key_press_generation = solar_os_input_key_press_generation();
#if SOLAR_OS_PACKAGE_SERVICE_BLE
    if (board_has(SOLAR_OS_BOARD_CAP_BLE) &&
        solar_os_ble_keyboard_enabled_for_current_boot()) {
        suspend_ble_wake_generation =
            solar_os_ble_keyboard_wake_generation();
    }
#endif

    esp_err_t err = solar_os_power_begin_suspend();
    if (err != ESP_OK) {
        SOLAR_OS_LOGW(TAG, "%s: suspend power policy failed: %s",
                      reason, esp_err_to_name(err));
        return;
    }

    err = show_power_splash("Suspended");
    if (err == ESP_OK) err = solar_os_display_suspend_primary();
    if (err != ESP_OK && err != ESP_ERR_NOT_SUPPORTED) {
        SOLAR_OS_LOGW(TAG, "%s: display suspend failed: %s",
                      reason, esp_err_to_name(err));
        (void)solar_os_power_end_suspend();
        resume_display_after_sleep(millis_u32());
        return;
    }

    session_overlay_until_ms = 0;
    session_overlay_title[0] = '\0';
    last_session_overlay_draw_ms = 0U;
    session_overlay_persistent = false;
    session_overlay_after_next_frame = false;
    session_switch_alt_held = false;
    session_switch_nav_held = 0U;
    if (session_overlay_u8g2 != NULL) {
        (void)solar_os_display_set_overlay_active(session_overlay_u8g2, false);
        session_overlay_u8g2 = NULL;
    }
#if SOLAR_OS_PACKAGE_SERVICE_BLE
    if (pairing_overlay_u8g2 != NULL) {
        (void)solar_os_display_set_overlay_active(pairing_overlay_u8g2, false);
        pairing_overlay_u8g2 = NULL;
    }
#endif
    key_release_action = SOLAR_OS_POWER_KEY_ACTION_OFF;
    key_ignore_until_released = key_button_is_pressed();
    SOLAR_OS_LOGI(TAG,
                  "%s: suspended; profile=lowpower restore=%s",
                  reason,
                  solar_os_power_profile_name(status.profile));
}

static void maybe_exit_suspend_for_input(void)
{
    solar_os_power_status_t status;
    solar_os_power_get_status(&status);
    if (!status.suspend_active) {
        return;
    }

    if (solar_os_input_key_press_generation() != suspend_input_key_press_generation) {
        exit_suspend("key press");
        return;
    }

#if SOLAR_OS_PACKAGE_SERVICE_BLE
    if (!board_has(SOLAR_OS_BOARD_CAP_BLE) ||
        !solar_os_ble_keyboard_enabled_for_current_boot()) {
        return;
    }

    const uint32_t generation = solar_os_ble_keyboard_wake_generation();
    if (generation == suspend_ble_wake_generation) {
        return;
    }
    suspend_ble_wake_generation = generation;
    exit_suspend("BLE keyboard activity");
#endif
}

static void exit_suspend(const char *reason)
{
    solar_os_power_status_t status;
    solar_os_power_get_status(&status);
    if (!status.suspend_active) {
        return;
    }

    /* Restore shared peripheral rails before the power service restores
     * auxiliary lights whose controllers may have lost their supply. */
    const esp_err_t display_err = solar_os_display_resume_primary();
    if (display_err != ESP_OK && display_err != ESP_ERR_NOT_SUPPORTED) {
        SOLAR_OS_LOGW(TAG, "%s: display resume failed: %s",
                      reason, esp_err_to_name(display_err));
    }

    const esp_err_t power_err = solar_os_power_end_suspend();
    if (power_err != ESP_OK) {
        SOLAR_OS_LOGW(TAG, "%s: profile restore failed: %s",
                      reason, esp_err_to_name(power_err));
    }

    solar_os_display_clear_power_state();
    const uint32_t now_ms = millis_u32();
    solar_os_power_note_activity(now_ms);
    last_status_update_ms = 0;
    update_status();
    dispatch_app_resume(now_ms);
    if (!solar_os_context_graphics_active(&os_ctx) && terminal != NULL) {
        solar_os_terminal_invalidate_render(terminal);
        draw_terminal_if_needed();
    }
    SOLAR_OS_LOGI(TAG, "%s: resumed; profile=%s",
                  reason,
                  solar_os_power_profile_name(status.profile));
}

static esp_err_t key_button_configure_gpio(void)
{
#ifdef SOLAR_OS_BOARD_KEY_GPIO_LINE
    key_line_ready = false;
    if (!solar_os_gpio_line_parse(SOLAR_OS_BOARD_KEY_GPIO_LINE, &key_line)) return ESP_ERR_INVALID_ARG;
    esp_err_t err = solar_os_gpio_line_configure(&key_line, SOLAR_OS_GPIO_LINE_MODE_INPUT,
        SOLAR_OS_BOARD_KEY_PULL_UP ? SOLAR_OS_GPIO_LINE_PULL_UP :
        SOLAR_OS_BOARD_KEY_PULL_DOWN ? SOLAR_OS_GPIO_LINE_PULL_DOWN : SOLAR_OS_GPIO_LINE_PULL_NONE);
    bool level;
    if (err == ESP_OK) err = solar_os_gpio_line_read(&key_line, &level);
    if (err != ESP_OK) return err;
    key_line_raw = key_line_pressed = key_level_is_pressed(level);
    key_line_polled_ms = key_line_changed_ms = millis_u32();
    key_line_ready = true;
    return ESP_OK;
#else
    const gpio_config_t key_config = {
        .pin_bit_mask = 1ULL << SOLAR_OS_BOARD_PIN_KEY,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = SOLAR_OS_BOARD_KEY_PULL_UP ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE,
        .pull_down_en = SOLAR_OS_BOARD_KEY_PULL_DOWN ? GPIO_PULLDOWN_ENABLE : GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_ANYEDGE,
    };

    return gpio_config(&key_config);
#endif
}

static esp_err_t prepare_rtc_wake_gpio(gpio_num_t gpio, bool pull_up, bool pull_down)
{
    esp_err_t err = rtc_gpio_init(gpio);
    if (err != ESP_OK) {
        return err;
    }
    err = rtc_gpio_set_direction(gpio, RTC_GPIO_MODE_INPUT_ONLY);
    if (err != ESP_OK) {
        return err;
    }
    err = pull_up ? rtc_gpio_pullup_en(gpio) : rtc_gpio_pullup_dis(gpio);
    if (err != ESP_OK) {
        return err;
    }
    return pull_down ? rtc_gpio_pulldown_en(gpio) : rtc_gpio_pulldown_dis(gpio);
}

static esp_err_t key_prepare_rtc_wakeup(void)
{
#if KEY_WAKE_AVAILABLE
    return prepare_rtc_wake_gpio(KEY_WAKE_GPIO,
                                  SOLAR_OS_BOARD_KEY_WAKE_PULL_UP,
                                  SOLAR_OS_BOARD_KEY_WAKE_PULL_DOWN);
#else
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

static esp_err_t configure_rtc_wakeup(uint64_t mask, esp_sleep_ext1_wakeup_mode_t mode)
{
#if defined(SOLAR_OS_BOARD_KEY_WAKE_EXT0) && SOLAR_OS_BOARD_KEY_WAKE_EXT0
    if (mask == KEY_WAKE_MASK && mode == KEY_WAKE_MODE)
        return esp_sleep_enable_ext0_wakeup(KEY_WAKE_GPIO, SOLAR_OS_BOARD_KEY_WAKE_ACTIVE_LEVEL);
#endif
    return esp_sleep_enable_ext1_wakeup_io(mask, mode);
}

static bool wait_key_released_stable(uint32_t stable_ms, uint32_t timeout_ms)
{
    const uint32_t start_ms = millis_u32();
    uint32_t released_since_ms = 0;

    while ((millis_u32() - start_ms) < timeout_ms) {
        const bool released = !key_button_is_pressed();
        const uint32_t now_ms = millis_u32();
        if (released) {
            if (released_since_ms == 0) {
                released_since_ms = now_ms;
            } else if ((now_ms - released_since_ms) >= stable_ms) {
                return true;
            }
        } else {
            released_since_ms = 0;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    return false;
}

static bool wait_key_rtc_released_stable(uint32_t stable_ms, uint32_t timeout_ms)
{
    const uint32_t start_ms = millis_u32();
    uint32_t released_since_ms = 0;

    while ((millis_u32() - start_ms) < timeout_ms) {
        const bool released = key_wake_released(true);
        const uint32_t now_ms = millis_u32();
        if (released) {
            if (released_since_ms == 0) {
                released_since_ms = now_ms;
            } else if ((now_ms - released_since_ms) >= stable_ms) {
                return true;
            }
        } else {
            released_since_ms = 0;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    return false;
}

static esp_err_t sleep_wake_configure_gpio(void)
{
    if (SOLAR_OS_BOARD_PIN_SLEEP_WAKE == SOLAR_OS_BOARD_PIN_KEY) {
        return key_button_configure_gpio();
    }
    const gpio_config_t config = {
        .pin_bit_mask = SLEEP_WAKE_MASK,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = SOLAR_OS_BOARD_SLEEP_WAKE_PULL_UP ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE,
        .pull_down_en = SOLAR_OS_BOARD_SLEEP_WAKE_PULL_DOWN ? GPIO_PULLDOWN_ENABLE : GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    return gpio_config(&config);
}

static void sleep_wake_restore_gpio(void)
{
    (void)rtc_gpio_deinit(SOLAR_OS_BOARD_PIN_SLEEP_WAKE);
    const esp_err_t err = sleep_wake_configure_gpio();
    if (err != ESP_OK) {
        SOLAR_OS_LOGW(TAG, "sleep wake GPIO restore failed: %s", esp_err_to_name(err));
    }
}

static bool wait_sleep_wake_released_stable(bool rtc, uint32_t stable_ms, uint32_t timeout_ms)
{
    const uint32_t start_ms = millis_u32();
    uint32_t released_since_ms = 0;
    while ((millis_u32() - start_ms) < timeout_ms) {
        const int level = rtc ? rtc_gpio_get_level(SOLAR_OS_BOARD_PIN_SLEEP_WAKE) :
                                gpio_get_level(SOLAR_OS_BOARD_PIN_SLEEP_WAKE);
        bool released = level != SOLAR_OS_BOARD_SLEEP_WAKE_ACTIVE_LEVEL;
        if (KEY_WAKE_AVAILABLE && SOLAR_OS_BOARD_PIN_SLEEP_WAKE == KEY_WAKE_GPIO)
            released = key_wake_released(rtc) && released;
        if (SOLAR_OS_BOARD_HAS_WIRED_KEYBOARD) {
            solar_os_input_key_event_t held;
            released = released && solar_os_input_get_pressed(&held, 1) == 0;
        }
        const uint32_t now_ms = millis_u32();
        if (!released) released_since_ms = 0;
        else if (released_since_ms == 0) released_since_ms = now_ms;
        else if ((now_ms - released_since_ms) >= stable_ms) return true;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    solar_os_input_key_event_t held;
    SOLAR_OS_LOGW(TAG, "sleep wake input busy: gpio=%d level=%d rtc=%d held=%u",
        (int)SOLAR_OS_BOARD_PIN_SLEEP_WAKE,
        (int)(rtc ? rtc_gpio_get_level(SOLAR_OS_BOARD_PIN_SLEEP_WAKE) :
                    gpio_get_level(SOLAR_OS_BOARD_PIN_SLEEP_WAKE)),
        (int)rtc, (unsigned)solar_os_input_get_pressed(&held, 1));
    return false;
}

static esp_err_t shutdown_power_off(void)
{
    /* Shutdown excludes RTC alarms and scheduled timers. KEY wake always
     * starts app_main afresh; boards without a RTC KEY need RESET/power. */
    const esp_err_t wake_err = esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    if (wake_err != ESP_OK) return wake_err;
    if (KEY_WAKE_MASK != 0ULL && board_has(SOLAR_OS_BOARD_CAP_KEY) &&
        rtc_gpio_is_valid_gpio(KEY_WAKE_GPIO)) {
        esp_err_t err = key_prepare_rtc_wakeup();
        if (err == ESP_OK) err = esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);
        if (err == ESP_OK) err = configure_rtc_wakeup(KEY_WAKE_MASK, KEY_WAKE_MODE);
        if (err != ESP_OK) return err;
        if (!wait_key_rtc_released_stable(KEY_RELEASE_STABLE_MS, KEY_RELEASE_STABLE_TIMEOUT_MS)) {
            return ESP_ERR_NOT_FINISHED;
        }
    }
    (void)fflush(NULL);
    const esp_err_t err = solar_os_power_off();
    if (err != ESP_OK && err != ESP_ERR_NOT_SUPPORTED) return err;
    /* USB can keep a battery-disconnected board alive. The same cold-boot
     * fallback covers boards with no system power switch. */
    if (err == ESP_OK) vTaskDelay(pdMS_TO_TICKS(100));
    esp_deep_sleep_start();
    return ESP_FAIL;
}

static esp_err_t shutdown_step(solar_os_shutdown_stage_t stage, void *user)
{
    (void)user;
    switch (stage) {
    case SOLAR_OS_SHUTDOWN_WAKE:
        deferred_sleep_pending = false;
        if (board_has(SOLAR_OS_BOARD_CAP_KEY) &&
            !wait_key_released_stable(KEY_RELEASE_STABLE_MS, KEY_RELEASE_STABLE_TIMEOUT_MS)) {
            return ESP_ERR_NOT_FINISHED;
        }
        return ESP_OK;
    case SOLAR_OS_SHUTDOWN_PORTS:
        return solar_os_port_shell_prepare_shutdown();
    case SOLAR_OS_SHUTDOWN_APPS:
        return solar_os_sessions_prepare_shutdown();
    case SOLAR_OS_SHUTDOWN_JOBS:
        return solar_os_jobs_prepare_shutdown(&os_ctx);
    case SOLAR_OS_SHUTDOWN_RADIOS: {
        esp_err_t err = ESP_OK;
#if SOLAR_OS_PACKAGE_SERVICE_SC2_RELAY
        err = solar_os_sc2_sync_prepare_shutdown();
        if (err != ESP_OK) return err;
#endif
#if SOLAR_OS_PACKAGE_SERVICE_USB_HOST
        err = solar_os_usb_prepare_sleep();
        if (err != ESP_OK) return err;
#endif
#if SOLAR_OS_PACKAGE_SERVICE_BLE
        if (board_has(SOLAR_OS_BOARD_CAP_BLE) && solar_os_ble_keyboard_enabled_for_current_boot()) {
            err = solar_os_ble_keyboard_prepare_sleep(BLE_SLEEP_DISCONNECT_TIMEOUT_MS);
            if (err != ESP_OK) return err;
        }
#endif
#if SOLAR_OS_PACKAGE_SERVICE_ESPNOW
        err = solar_os_espnow_prepare_sleep();
        if (err != ESP_OK) return err;
#endif
#if SOLAR_OS_PACKAGE_SERVICE_WIREGUARD
        err = solar_os_wireguard_prepare_sleep();
        if (err != ESP_OK) return err;
#endif
#if SOLAR_OS_PACKAGE_SERVICE_WIFI
        if (board_has(SOLAR_OS_BOARD_CAP_WIFI)) {
            err = solar_os_wifi_prepare_sleep();
            if (err != ESP_OK) return err;
        }
#endif
#if SOLAR_OS_PACKAGE_SERVICE_MODEM
        for (size_t i = 0; i < solar_os_modem_count(); i++) {
            solar_os_modem_info_t modem;
            solar_os_modem_status_t status;
            if (!solar_os_modem_get(i, &modem)) continue;
            err = solar_os_modem_get_status(modem.name, &status);
            if (err != ESP_OK) return err;
            if (status.data_active) {
                err = solar_os_modem_set_data_active(modem.name, false);
                if (err != ESP_OK) return err;
            }
            if (status.power_control && status.powered) {
                err = solar_os_modem_set_power(modem.name, false);
                if (err != ESP_OK) return err;
            }
        }
#endif
#if SOLAR_OS_PACKAGE_SERVICE_RADIO
        for (size_t i = 0; i < solar_os_radio_count(); i++) {
            solar_os_radio_info_t radio;
            if (!solar_os_radio_get(i, &radio)) continue;
            err = solar_os_radio_set_state(radio.name, SOLAR_OS_RADIO_STATE_SLEEP);
            if (err != ESP_OK) return err;
        }
#endif
#if SOLAR_OS_PACKAGE_SERVICE_AUDIO
        solar_os_audio_deinit();
#endif
#if SOLAR_OS_PACKAGE_SERVICE_GNSS
        for (size_t i = 0; i < solar_os_gnss_count(); i++) {
            solar_os_gnss_info_t info;
            if (!solar_os_gnss_get(i, &info) || !info.power_control || !info.powered) continue;
            err = solar_os_gnss_set_power(info.name, false);
            if (err != ESP_OK) return err;
        }
#endif
#if SOLAR_OS_PACKAGE_SERVICE_NFC
        for (size_t i = 0; i < solar_os_nfc_count(); i++) {
            solar_os_nfc_info_t info;
            if (!solar_os_nfc_get(i, &info) || !info.power_control || !info.powered) continue;
            err = solar_os_nfc_set_power(info.name, false);
            if (err != ESP_OK) return err;
        }
#endif
        return err;
    }
    case SOLAR_OS_SHUTDOWN_STORAGE:
        return solar_os_storage_prepare_shutdown();
    case SOLAR_OS_SHUTDOWN_DISPLAY: {
        /* A remote shutdown may arrive while the primary display is suspended. */
        if (solar_os_display_primary_suspended()) {
            const esp_err_t err = solar_os_display_resume_primary();
            if (err != ESP_OK) return err;
        }
        const esp_err_t err = show_power_splash("Powered off");
        if (err != ESP_OK) return err;
        const esp_err_t display_err = solar_os_display_shutdown();
        if (display_err != ESP_OK) return display_err;
        return solar_os_storage_shutdown_hardware();
    }
    case SOLAR_OS_SHUTDOWN_POWER: {
#if CONFIG_PM_ENABLE && CONFIG_FREERTOS_USE_TICKLESS_IDLE
        /* Idle light sleep can re-arm the shared wake timer during the KEY
         * release check or the power-latch delay. Hold off until deep sleep. */
        esp_pm_lock_handle_t sleep_lock;
        esp_err_t err = esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "shutdown", &sleep_lock);
        if (err != ESP_OK) return err;
        err = esp_pm_lock_acquire(sleep_lock);
        if (err == ESP_OK) {
            err = shutdown_power_off();
            (void)esp_pm_lock_release(sleep_lock);
        }
        (void)esp_pm_lock_delete(sleep_lock);
        return err;
#else
        return shutdown_power_off();
#endif
    }
    default:
        return ESP_ERR_INVALID_STATE;
    }
}

static bool usb_host_connected(void)
{
    solar_os_cdc_status_t status = {0};
    solar_os_cdc_get_status(&status);
    return status.connected;
}

static void enter_sleep(const char *reason, bool deep_sleep)
{
    if (!deep_sleep && usb_host_connected()) {
        SOLAR_OS_LOGI(TAG, "%s: light sleep refused: USB host connected", reason);
        return;
    }
    if (!SLEEP_WAKE_AVAILABLE) {
        SOLAR_OS_LOGW(TAG,
                      "%s: %s needs a configured wake source",
                      reason,
                      deep_sleep ? "deep sleep" : "light sleep");
        return;
    }

    key_release_action = SOLAR_OS_POWER_KEY_ACTION_OFF;
    esp_err_t err = sleep_wake_configure_gpio();
    if (err != ESP_OK) {
        SOLAR_OS_LOGW(TAG, "%s: wake GPIO setup failed: %s", reason, esp_err_to_name(err));
        return;
    }
    if (!wait_sleep_wake_released_stable(false, KEY_RELEASE_STABLE_MS, SLEEP_WAKE_RELEASE_TIMEOUT_MS)) {
        SOLAR_OS_LOGW(TAG, "%s: sleep cancelled, key release was not stable", reason);
        key_pressed = key_button_is_pressed();
        key_long_press_fired = false;
        key_pressed_ms = millis_u32();
        solar_os_power_note_activity(key_pressed_ms);
        return;
    }

    update_status();
    draw_terminal_if_needed();
    key_irq_pending = false;

    SOLAR_OS_LOGI(TAG,
                  "%s: preparing %s",
                  reason,
                  deep_sleep ? "deep sleep" : "light sleep");

    err = solar_os_power_begin_explicit_sleep();
    if (err != ESP_OK) {
        SOLAR_OS_LOGW(TAG,
                      "%s: explicit sleep power policy failed: %s",
                      reason,
                      esp_err_to_name(err));
        return;
    }

    (void)esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);

    err = prepare_rtc_wake_gpio(SOLAR_OS_BOARD_PIN_SLEEP_WAKE,
                                SOLAR_OS_BOARD_SLEEP_WAKE_PULL_UP,
                                SOLAR_OS_BOARD_SLEEP_WAKE_PULL_DOWN);
    if (err != ESP_OK) {
        SOLAR_OS_LOGW(TAG, "sleep RTC wake GPIO setup failed: %s", esp_err_to_name(err));
        sleep_wake_restore_gpio();
        (void)solar_os_power_end_explicit_sleep();
        return;
    }

    if (!wait_sleep_wake_released_stable(true, KEY_RELEASE_STABLE_MS, SLEEP_WAKE_RELEASE_TIMEOUT_MS)) {
        SOLAR_OS_LOGW(TAG, "%s: sleep cancelled, wake input was not stable", reason);
        sleep_wake_restore_gpio();
        (void)solar_os_power_end_explicit_sleep();
        key_pressed = key_button_is_pressed();
        key_long_press_fired = false;
        key_pressed_ms = millis_u32();
        solar_os_power_note_activity(key_pressed_ms);
        return;
    }

    err = esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);
    if (err != ESP_OK) {
        SOLAR_OS_LOGW(TAG, "sleep RTC power setup failed: %s", esp_err_to_name(err));
        sleep_wake_restore_gpio();
        (void)solar_os_power_end_explicit_sleep();
        return;
    }

    uint64_t wake_mask = SLEEP_WAKE_MASK;
    int rtc_wake_gpio = SOLAR_OS_RTC_INTERRUPT_GPIO_NONE;
    solar_os_rtc_info_t rtc_info;
    if (solar_os_rtc_get_info(&rtc_info) == ESP_OK &&
        rtc_info.interrupt_gpio >= 0 && rtc_info.interrupt_gpio < 64 &&
        rtc_info.interrupt_active_level == SOLAR_OS_BOARD_SLEEP_WAKE_ACTIVE_LEVEL
#if CONFIG_IDF_TARGET_ESP32
        /* Classic ESP32 only supports ALL_LOW, which cannot combine two
         * independent active-low wake inputs. */
        && rtc_info.interrupt_active_level != 0
#endif
        ) {
        rtc_wake_gpio = rtc_info.interrupt_gpio;
        const gpio_num_t gpio = (gpio_num_t)rtc_wake_gpio;
        const esp_err_t rtc_gpio_err = rtc_gpio_init(gpio);
        if (rtc_gpio_err == ESP_OK) {
            (void)rtc_gpio_set_direction(gpio, RTC_GPIO_MODE_INPUT_ONLY);
            if (rtc_info.interrupt_active_level == 0) {
                (void)rtc_gpio_pullup_en(gpio);
                (void)rtc_gpio_pulldown_dis(gpio);
            } else {
                (void)rtc_gpio_pulldown_en(gpio);
                (void)rtc_gpio_pullup_dis(gpio);
            }
            wake_mask |= 1ULL << rtc_wake_gpio;
        } else {
            rtc_wake_gpio = SOLAR_OS_RTC_INTERRUPT_GPIO_NONE;
            SOLAR_OS_LOGW(TAG, "RTC interrupt wake GPIO setup failed: %s",
                          esp_err_to_name(rtc_gpio_err));
        }
    }

    err = configure_rtc_wakeup(wake_mask, SLEEP_WAKE_MODE);
    if (err != ESP_OK) {
        SOLAR_OS_LOGW(TAG, "sleep wake source setup failed: %s", esp_err_to_name(err));
        (void)esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
        if (rtc_wake_gpio != SOLAR_OS_RTC_INTERRUPT_GPIO_NONE) {
            (void)rtc_gpio_deinit((gpio_num_t)rtc_wake_gpio);
        }
        (void)esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_AUTO);
        sleep_wake_restore_gpio();
        (void)solar_os_power_end_explicit_sleep();
        return;
    }

    uint64_t schedule_wake_us = 0;
    if (solar_os_schedule_next_wake_us(&schedule_wake_us)) {
        const esp_err_t timer_err = esp_sleep_enable_timer_wakeup(schedule_wake_us);
        if (timer_err != ESP_OK) {
            SOLAR_OS_LOGW(TAG, "schedule timer wake setup failed: %s",
                          esp_err_to_name(timer_err));
        }
    }

#if SOLAR_OS_PACKAGE_SERVICE_BLE
    if (board_has(SOLAR_OS_BOARD_CAP_BLE)) {
        const esp_err_t ble_sleep_err =
            solar_os_ble_keyboard_prepare_sleep(BLE_SLEEP_DISCONNECT_TIMEOUT_MS);
        if (ble_sleep_err != ESP_OK) {
            if (ble_sleep_err == ESP_ERR_NOT_FINISHED) {
                deferred_sleep_pending = true;
                deferred_sleep_deep = deep_sleep;
                strlcpy(deferred_sleep_reason,
                        reason != NULL ? reason : "deferred sleep",
                        sizeof(deferred_sleep_reason));
                SOLAR_OS_LOGI(TAG,
                              "BLE keyboard reconnect is stopping; sleep deferred");
            } else {
                SOLAR_OS_LOGW(TAG,
                              "BLE keyboard sleep prepare failed, cancelling sleep: %s",
                              esp_err_to_name(ble_sleep_err));
            }
            (void)esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
            if (rtc_wake_gpio != SOLAR_OS_RTC_INTERRUPT_GPIO_NONE) {
                (void)rtc_gpio_deinit((gpio_num_t)rtc_wake_gpio);
            }
            (void)esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_AUTO);
            sleep_wake_restore_gpio();
            (void)solar_os_power_end_explicit_sleep();
            return;
        }
    }
#endif

#if SOLAR_OS_PACKAGE_SERVICE_ESPNOW
    const esp_err_t espnow_sleep_err = solar_os_espnow_prepare_sleep();
    if (espnow_sleep_err != ESP_OK) {
        SOLAR_OS_LOGW(TAG,
                      "ESP-NOW sleep prepare failed: %s",
                      esp_err_to_name(espnow_sleep_err));
    }
#endif

#if SOLAR_OS_PACKAGE_SERVICE_WIREGUARD
    const esp_err_t wireguard_sleep_err = solar_os_wireguard_prepare_sleep();
    if (wireguard_sleep_err != ESP_OK) {
        SOLAR_OS_LOGW(TAG,
                      "WireGuard sleep prepare failed: %s",
                      esp_err_to_name(wireguard_sleep_err));
    }
#endif

#if SOLAR_OS_PACKAGE_SERVICE_WIFI
    if (board_has(SOLAR_OS_BOARD_CAP_WIFI)) {
        const esp_err_t wifi_sleep_err = solar_os_wifi_prepare_sleep();
        if (wifi_sleep_err != ESP_OK) {
            SOLAR_OS_LOGW(TAG,
                          "Wi-Fi sleep prepare failed: %s",
                          esp_err_to_name(wifi_sleep_err));
        }
    }
#endif

    const esp_err_t splash_err = show_power_splash("Sleeping");
    if (splash_err != ESP_OK) {
        SOLAR_OS_LOGW(TAG, "sleep splash failed: %s", esp_err_to_name(splash_err));
    }
    solar_os_power_note_sleep_enter(millis_u32());
    if (deep_sleep || SOLAR_OS_BOARD_SLEEP_SUSPEND_DISPLAY) {
        const esp_err_t display_err = solar_os_display_suspend_primary();
        if (display_err != ESP_OK && display_err != ESP_ERR_NOT_SUPPORTED) {
            SOLAR_OS_LOGW(TAG,
                          "display sleep prepare failed: %s",
                          esp_err_to_name(display_err));
        }
    }
    if (deep_sleep) {
        if (wait_sleep_wake_released_stable(true, KEY_RELEASE_STABLE_MS, SLEEP_WAKE_RELEASE_TIMEOUT_MS)) {
            SOLAR_OS_LOGI(TAG, "%s: entering deep sleep", reason);
            (void)fflush(NULL);
            esp_deep_sleep_start();
        }
        err = ESP_ERR_SLEEP_REJECT;
    } else {
        /* Radio shutdown and display power changes can assert a shared IRQ.
         * Acknowledge it and require a released key immediately before entry. */
        err = wait_sleep_wake_released_stable(true, KEY_RELEASE_STABLE_MS,
            SLEEP_WAKE_RELEASE_TIMEOUT_MS) ? esp_light_sleep_start() : ESP_ERR_SLEEP_REJECT;
    }

    const esp_sleep_wakeup_cause_t wake_cause = esp_sleep_get_wakeup_cause();
    const uint64_t wake_ext1 = esp_sleep_get_ext1_wakeup_status();
    (void)esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    (void)esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_AUTO);
    if (rtc_wake_gpio != SOLAR_OS_RTC_INTERRUPT_GPIO_NONE) {
        (void)rtc_gpio_deinit((gpio_num_t)rtc_wake_gpio);
    }
    sleep_wake_restore_gpio();

    const uint32_t now_ms = millis_u32();
    last_status_update_ms = 0;
    key_irq_pending = false;
    key_pressed = false;
    key_long_press_fired = false;
#ifdef SOLAR_OS_BOARD_KEY_GPIO_LINE
    /* Refresh the cached pre-sleep input. If the first read fails, consume the
     * gesture until normal polling observes a stable release. */
    if (key_line_ready) {
        bool level;
        const bool sampled = solar_os_gpio_line_read(&key_line, &level) == ESP_OK;
        key_line_raw = key_line_pressed = !sampled || key_level_is_pressed(level);
        key_line_polled_ms = key_line_changed_ms = now_ms;
    }
#endif
    key_ignore_until_released = key_button_is_pressed();

    if (err == ESP_OK) {
        SOLAR_OS_LOGI(TAG,
                      "wake from light sleep: cause=%d ext1=0x%016" PRIx64,
                      (int)wake_cause,
                      wake_ext1);
        solar_os_power_note_sleep_exit(now_ms, (int)wake_cause, wake_ext1, true);
    } else {
        SOLAR_OS_LOGW(TAG, "light sleep rejected: %s", esp_err_to_name(err));
        solar_os_power_note_sleep_exit(now_ms, (int)wake_cause, wake_ext1, false);
    }
    bool radio_resumed = false;
#if SOLAR_OS_PACKAGE_SERVICE_WIFI
    if (board_has(SOLAR_OS_BOARD_CAP_WIFI)) {
        esp_err_t wifi_resume_err = ESP_OK;
        for (unsigned attempt = 0; attempt < 3U; attempt++) {
            wifi_resume_err = solar_os_wifi_resume();
            if (wifi_resume_err == ESP_OK) break;
            if (attempt < 2U) vTaskDelay(pdMS_TO_TICKS(100));
        }
        if (wifi_resume_err != ESP_OK) {
            SOLAR_OS_LOGW(TAG, "Wi-Fi resume failed: %s", esp_err_to_name(wifi_resume_err));
        } else {
            radio_resumed = true;
        }
    }
#endif
#if SOLAR_OS_PACKAGE_SERVICE_BLE
    if (board_has(SOLAR_OS_BOARD_CAP_BLE)) {
        if (solar_os_ble_keyboard_enabled_for_current_boot()) {
            solar_os_ble_keyboard_resume();
            radio_resumed = true;
        }
    }
#endif
#if SOLAR_OS_PACKAGE_SERVICE_WIREGUARD
    const esp_err_t wireguard_resume_err = solar_os_wireguard_resume();
    if (wireguard_resume_err != ESP_OK) {
        SOLAR_OS_LOGW(TAG,
                      "WireGuard resume failed: %s",
                      esp_err_to_name(wireguard_resume_err));
    }
#endif
#if SOLAR_OS_PACKAGE_SERVICE_ESPNOW
    const esp_err_t espnow_resume_err = solar_os_espnow_resume();
    if (espnow_resume_err != ESP_OK) {
        SOLAR_OS_LOGW(TAG,
                      "ESP-NOW resume failed: %s",
                      esp_err_to_name(espnow_resume_err));
    }
#endif
    if (radio_resumed) {
        (void)solar_os_power_hold_automatic_light_sleep(RADIO_RESUME_PM_HOLDOFF_MS);
    }
    /* Bring shared display/peripheral rails back before auxiliary controllers
     * receive their restored settings. */
    const esp_err_t display_resume_err = solar_os_display_resume_primary();
    if (display_resume_err != ESP_OK && display_resume_err != ESP_ERR_NOT_SUPPORTED) {
        SOLAR_OS_LOGW(TAG, "display sleep restore failed: %s", esp_err_to_name(display_resume_err));
    }
    resume_display_after_sleep(now_ms);
    (void)solar_os_power_end_explicit_sleep();
#if SOLAR_OS_PACKAGE_EXPANSION_TDECK_KEYBOARD
    solar_os_tdeck_keyboard_resume();
#endif
    update_status();
}

static void enter_light_sleep(const char *reason)
{
    if (usb_host_connected()) {
        SOLAR_OS_LOGI(TAG, "%s: light sleep refused: USB host connected", reason);
        return;
    }
#if SOLAR_OS_PACKAGE_JOB_SCREEN_KEYBOARD
    solar_os_screen_keyboard_hide();
#endif
    enter_sleep(reason, false);
}

static void enter_deep_sleep(const char *reason)
{
    enter_sleep(reason, true);
}

static void maybe_enter_deferred_sleep(void)
{
    if (!deferred_sleep_pending) {
        return;
    }

#if SOLAR_OS_PACKAGE_SERVICE_BLE
    if (board_has(SOLAR_OS_BOARD_CAP_BLE) &&
        !solar_os_ble_keyboard_sleep_prepare_ready()) {
        return;
    }
#endif

    char reason[SLEEP_REASON_MAX];
    const bool deep_sleep = deferred_sleep_deep;
    strlcpy(reason, deferred_sleep_reason, sizeof(reason));
    deferred_sleep_pending = false;
    deferred_sleep_deep = false;
    deferred_sleep_reason[0] = '\0';
    SOLAR_OS_LOGI(TAG, "%s: deferred sleep is ready", reason);
    enter_sleep(reason, deep_sleep);
}

static void handle_key_pairing(void)
{
#if SOLAR_OS_PACKAGE_SERVICE_BLE
    if (board_has(SOLAR_OS_BOARD_CAP_BLE) &&
        solar_os_ble_keyboard_enabled_for_current_boot()) {
        const esp_err_t pairing_err = solar_os_ble_keyboard_start_pairing();
        last_status_update_ms = 0;
        update_status();
        draw_terminal_if_needed();
        if (pairing_err == ESP_OK) {
            SOLAR_OS_LOGI(TAG, "KEY: BLE keyboard pairing requested");
        } else {
            SOLAR_OS_LOGW(TAG,
                          "KEY: BLE keyboard pairing failed: %s",
                          esp_err_to_name(pairing_err));
        }
    }
#endif
}

static void handle_key_input(uint8_t key)
{
    const esp_err_t err = solar_os_input_write_char(key_input_source, (char)key);
    if (err != ESP_OK) {
        SOLAR_OS_LOGW(TAG, "KEY input failed: %s", esp_err_to_name(err));
    }
}

#if SOLAR_OS_PACKAGE_SERVICE_BUTTONS && \
    (defined(SOLAR_OS_BOARD_PIN_BLE_PAIR) || defined(SOLAR_OS_BOARD_PIN_APP_EXIT) || \
     defined(SOLAR_OS_BOARD_PIN_ESCAPE))
static bool board_button_long_press(gpio_num_t pin, void *user)
{
    (void)user;
#ifdef SOLAR_OS_BOARD_PIN_BLE_PAIR
    if (pin == SOLAR_OS_BOARD_PIN_BLE_PAIR) {
        handle_key_pairing();
        return true;
    }
#endif
#ifdef SOLAR_OS_BOARD_PIN_APP_EXIT
    if (pin == SOLAR_OS_BOARD_PIN_APP_EXIT) {
        handle_key_input(SOLAR_OS_KEY_APP_EXIT);
        return true;
    }
#endif
#ifdef SOLAR_OS_BOARD_PIN_ESCAPE
    if (pin == SOLAR_OS_BOARD_PIN_ESCAPE) {
        handle_key_input(SOLAR_OS_KEY_ESCAPE);
        return true;
    }
#endif
    return false;
}
#endif

static void handle_key_action(solar_os_power_key_action_t action, const char *reason)
{
    switch (action) {
    case SOLAR_OS_POWER_KEY_ACTION_OFF:
        break;
    case SOLAR_OS_POWER_KEY_ACTION_ENTER:
        handle_key_input(SOLAR_OS_KEY_ENTER);
        break;
    case SOLAR_OS_POWER_KEY_ACTION_APP_EXIT:
        handle_key_input(SOLAR_OS_KEY_APP_EXIT);
        break;
    case SOLAR_OS_POWER_KEY_ACTION_DEFAULT:
#ifdef SOLAR_OS_BOARD_KEY_SHORT_INPUT_KEY
        /* Custom board profiles may supply any logical key as their default. */
        handle_key_input(SOLAR_OS_BOARD_KEY_SHORT_INPUT_KEY);
#endif
        break;
    case SOLAR_OS_POWER_KEY_ACTION_SLEEP:
        enter_light_sleep(reason);
        break;
    case SOLAR_OS_POWER_KEY_ACTION_SUSPEND:
        enter_suspend(reason);
        break;
    case SOLAR_OS_POWER_KEY_ACTION_DEEPSLEEP:
        enter_deep_sleep(reason);
        break;
    case SOLAR_OS_POWER_KEY_ACTION_BLE_PAIR:
        handle_key_pairing();
        break;
    case SOLAR_OS_POWER_KEY_ACTION_SHUTDOWN: {
        const esp_err_t err = solar_os_shutdown_request();
        if (err != ESP_OK) SOLAR_OS_LOGW(TAG, "KEY shutdown request failed: %s", esp_err_to_name(err));
        break;
    }
    default:
        SOLAR_OS_LOGW(TAG, "KEY action invalid");
        break;
    }
}

static void handle_key_short_press(void)
{
    solar_os_power_status_t status;
    solar_os_power_get_status(&status);
    handle_key_action(status.key_action, "KEY short press");
}

static void key_button_init(void)
{
    if (!board_has(SOLAR_OS_BOARD_CAP_KEY)) {
        return;
    }

    const esp_err_t input_err = solar_os_input_key_source_open(
        "system-key",
        SOLAR_OS_INPUT_SOURCE_BUTTONS,
        &key_input_source);
    if (input_err != ESP_OK) {
        SOLAR_OS_LOGW(TAG,
                      "KEY input source unavailable: %s",
                      esp_err_to_name(input_err));
    }

    ESP_ERROR_CHECK(key_button_configure_gpio());
    /* Consume the wake/boot press even when it remains held past the hold threshold. */
    key_ignore_until_released = key_button_is_pressed();

#ifndef SOLAR_OS_BOARD_KEY_GPIO_LINE
    esp_err_t err = solar_os_gpio_isr_service_ensure();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        SOLAR_OS_LOGW(TAG, "KEY interrupt service unavailable: %s", esp_err_to_name(err));
        return;
    }

    err = gpio_isr_handler_add(SOLAR_OS_BOARD_PIN_KEY, key_button_isr, NULL);
    if (err != ESP_OK) {
        SOLAR_OS_LOGW(TAG, "KEY interrupt handler unavailable: %s", esp_err_to_name(err));
        return;
    }

    key_interrupt_ready = true;
#endif
}

static void poll_key_button(void)
{
    if (!board_has(SOLAR_OS_BOARD_CAP_KEY)) {
        return;
    }

    if (key_interrupt_ready && !key_irq_pending && !key_pressed && !key_ignore_until_released) {
        return;
    }
    key_irq_pending = false;

    const bool down = key_button_is_pressed();
    const uint32_t now_ms = millis_u32();

    if (key_ignore_until_released) {
        if (!down) {
            const solar_os_power_key_action_t action = key_release_action;
            key_release_action = SOLAR_OS_POWER_KEY_ACTION_OFF;
            key_ignore_until_released = false;
            key_pressed = false;
            key_long_press_fired = false;
            solar_os_power_note_activity(now_ms);
            if (action != SOLAR_OS_POWER_KEY_ACTION_OFF) {
                handle_key_action(action, "KEY long press");
            }
        }
        return;
    }

    /* Resume on the press edge, regardless of its eventual duration. Consume
     * the whole gesture so a wake hold cannot pair, select, or suspend again. */
    if (down) {
        solar_os_power_status_t status;
        solar_os_power_get_status(&status);
        if (status.suspend_active) {
            key_ignore_until_released = true;
            key_pressed = false;
            key_long_press_fired = false;
            exit_suspend("KEY wake");
            return;
        }
    }

    if (down && !key_pressed) {
        key_pressed = true;
        key_long_press_fired = false;
        key_pressed_ms = now_ms;
        solar_os_power_note_activity(now_ms);
    } else if (!down && key_pressed) {
        const uint32_t press_ms = now_ms - key_pressed_ms;
        const bool short_press = !key_long_press_fired &&
            press_ms >= KEY_SHORT_PRESS_MIN_MS &&
            press_ms < KEY_LONG_PRESS_MS;
        key_pressed = false;
        solar_os_power_note_activity(now_ms);
        if (short_press) {
            handle_key_short_press();
        }
    }

    if (!down || key_long_press_fired || (now_ms - key_pressed_ms) < KEY_LONG_PRESS_MS) {
        return;
    }

    key_long_press_fired = true;
    key_ignore_until_released = true;
    solar_os_power_status_t status;
    solar_os_power_get_status(&status);
    if (status.key_long_action == SOLAR_OS_POWER_KEY_ACTION_SLEEP ||
        status.key_long_action == SOLAR_OS_POWER_KEY_ACTION_DEEPSLEEP ||
        status.key_long_action == SOLAR_OS_POWER_KEY_ACTION_SHUTDOWN) {
        /* RTC wake is level-triggered. Wait for release without blocking the
         * runtime or expiring the sleep path's stable-release timeout. */
        key_release_action = status.key_long_action;
    } else {
        handle_key_action(status.key_long_action, "KEY long press");
    }
}

static void dispatch_char_to_input_focus(char ch)
{
    const solar_os_app_t *input_app = solar_os_sessions_input_app();
    if (input_app == NULL || input_app->event == NULL) {
        return;
    }

    const solar_os_event_t event = {
        .type = SOLAR_OS_EVENT_CHAR,
        .data.ch = ch,
    };

    if ((uint8_t)ch == SOLAR_OS_KEY_APP_EXIT) {
        SOLAR_OS_LOGI(TAG,
                      "dispatch app-exit key to %s",
                      input_app->name != NULL ? input_app->name : "?");
    }
    (void)solar_os_sessions_dispatch_input_event(&event);
}

static void dispatch_input_chars(const char *chars, size_t count)
{
    if (chars == NULL || count == 0) {
        return;
    }

    solar_os_power_note_activity(millis_u32());
    for (size_t i = 0; i < count; i++) {
        const char ch = chars[i];

        if ((uint8_t)ch == SOLAR_OS_KEY_AUDIO_MUTE_TOGGLE) {
#if SOLAR_OS_PACKAGE_SERVICE_AUDIO
            uint8_t volume = 0;
            const esp_err_t err = solar_os_audio_toggle_mute(&volume);
            if (err == ESP_OK) {
                SOLAR_OS_LOGI(TAG, "audio mute toggle: volume=%u", (unsigned)volume);
                last_status_update_ms = 0;
                update_status();
                draw_terminal_if_needed();
            } else if (err != ESP_ERR_NOT_SUPPORTED) {
                SOLAR_OS_LOGW(TAG, "audio mute toggle failed: %s", esp_err_to_name(err));
            }
#endif
            continue;
        }

        if ((uint8_t)ch == SOLAR_OS_KEY_ALT_PREFIX) {
            if (alt_prefix_pending) {
                dispatch_char_to_input_focus((char)SOLAR_OS_KEY_ALT_PREFIX);
            }
            alt_prefix_pending = true;
            continue;
        }

        if (alt_prefix_pending) {
            alt_prefix_pending = false;
            if (ch == '\t') {
                (void)solar_os_sessions_cycle_input_focus();
                clear_text_compose();
                process_app_requests();
                continue;
            }
            dispatch_char_to_input_focus((char)SOLAR_OS_KEY_ALT_PREFIX);
        }

        dispatch_char_to_input_focus(ch);
        process_app_requests();
    }
}

static bool input_focus_accepts_key_events(void)
{
    const solar_os_app_t *input_app = solar_os_sessions_input_app();
    return input_app != NULL &&
        (input_app->flags & SOLAR_OS_APP_FLAG_KEY_EVENTS) != 0;
}

static void dispatch_key_to_input_focus(const solar_os_input_key_event_t *key)
{
    if (key == NULL) {
        return;
    }
    const solar_os_event_t event = {
        .type = SOLAR_OS_EVENT_KEY,
        .data.key = *key,
    };
    (void)solar_os_sessions_dispatch_input_event(&event);
    process_app_requests();
}

static bool input_focus_accepts_text_events(void)
{
    const solar_os_app_t *input_app = solar_os_sessions_input_app();
    return input_app != NULL &&
        (input_app->flags & SOLAR_OS_APP_FLAG_TEXT_EVENTS) != 0;
}

static void dispatch_codepoint_to_input_focus(uint16_t codepoint)
{
    solar_os_event_t event = {
        .type = SOLAR_OS_EVENT_TEXT,
    };
    if (codepoint < 0x80U) {
        event.data.text[0] = (char)codepoint;
    } else if (codepoint < 0x800U) {
        event.data.text[0] = (char)(0xc0U | (codepoint >> 6));
        event.data.text[1] = (char)(0x80U | (codepoint & 0x3fU));
    } else {
        event.data.text[0] = (char)(0xe0U | (codepoint >> 12));
        event.data.text[1] = (char)(0x80U | ((codepoint >> 6) & 0x3fU));
        event.data.text[2] = (char)(0x80U | (codepoint & 0x3fU));
    }
    (void)solar_os_sessions_dispatch_input_event(&event);
}

static bool dispatch_layout_text_to_input_focus(solar_os_input_text_t text)
{
    if (alt_prefix_pending || !input_focus_accepts_text_events() ||
        (text.codepoint < 0x20U && text.dead == 0U) ||
        (text.codepoint >= 0xd800U && text.codepoint <= 0xdfffU)) {
        return false;
    }
    /* Another app, display or session drops a pending dead key; so do the
     * focus shortcuts in dispatch_input_key(), which can return to the same one. */
    text_compose_focus_t focus = {.app = solar_os_sessions_input_app()};
    if (solar_os_sessions_input_focus(focus.target, sizeof(focus.target))) {
        (void)solar_os_sessions_active_for_display(focus.target, &focus.session_id);
    }
    if (focus.app != text_compose_focus.app ||
        focus.session_id != text_compose_focus.session_id ||
        strcmp(focus.target, text_compose_focus.target) != 0) {
        clear_text_compose();
        text_compose_focus = focus;
    }
    uint16_t typed[2];
    const size_t count = solar_os_input_compose_feed(&text_compose, text, typed);
    for (size_t i = 0; i < count; i++) {
        dispatch_codepoint_to_input_focus(typed[i]);
    }
    process_app_requests();
    return true;
}

static bool dispatch_text_to_input_focus(uint8_t ch)
{
    return dispatch_layout_text_to_input_focus(solar_os_input_key_text(ch));
}

static void dispatch_input_key(const solar_os_input_key_event_t *raw_event)
{
    if (raw_event == NULL) {
        return;
    }
    /* Consumers get the byte key; layout text that it cannot carry (Cyrillic,
     * dead keys) is kept for text events. */
    solar_os_input_key_event_t resolved = *raw_event;
    const solar_os_input_text_t layout_text = solar_os_input_resolve_layout_key(&resolved);
    const bool layout_key = raw_event->key == SOLAR_OS_KEY_LAYOUT_TEXT ||
        raw_event->key == SOLAR_OS_KEY_LAYOUT_TEXT_CAPS;
    const solar_os_input_key_event_t *event = &resolved;

    maybe_exit_suspend_for_input();
    solar_os_power_note_activity(millis_u32());
    if (event->layout_switch) {
        if (event->action == SOLAR_OS_INPUT_KEY_PRESS) clear_text_compose();
        return;
    }
    if (solar_os_input_capture_key_event(event)) {
        return;
    }
    const bool alt_active =
        (event->modifiers & SOLAR_OS_INPUT_MOD_ALT) != 0U;
    const bool ctrl_active =
        (event->modifiers & SOLAR_OS_INPUT_MOD_CTRL) != 0U;
    if (event->key == SOLAR_OS_KEY_APP_EXIT &&
        event->action == SOLAR_OS_INPUT_KEY_PRESS) {
        /* Ctrl+Alt+Delete can arrive after Alt opened a persistent switcher.
         * Release that display overlay before the app hands back to its shell,
         * even while the keyboard still reports the shortcut modifiers held. */
        session_switch_alt_held = false;
        session_switch_nav_held = 0U;
        close_session_overlay();
    }
    const bool navigation_left =
        event->key == SOLAR_OS_KEY_LEFT ||
        event->key == SOLAR_OS_KEY_CTRL_LEFT;
    const bool navigation_right =
        event->key == SOLAR_OS_KEY_RIGHT ||
        event->key == SOLAR_OS_KEY_CTRL_RIGHT;
    const bool navigation_up =
        event->key == SOLAR_OS_KEY_UP ||
        event->key == SOLAR_OS_KEY_CTRL_UP;
    const bool navigation_down =
        event->key == SOLAR_OS_KEY_DOWN ||
        event->key == SOLAR_OS_KEY_CTRL_DOWN;
    uint8_t navigation_bit = 0U;
    if (navigation_left) {
        navigation_bit = 1U;
    } else if (navigation_right) {
        navigation_bit = 2U;
    } else if (event->key == '\t') {
        navigation_bit = 4U;
    } else if (navigation_up) {
        navigation_bit = 8U;
    } else if (navigation_down) {
        navigation_bit = 16U;
    }

    if (!session_switch_alt_held &&
        event->action == SOLAR_OS_INPUT_KEY_PRESS && event->key == 0U &&
        (event->modifiers & SOLAR_OS_INPUT_MOD_LEFT_ALT) != 0U && !ctrl_active) {
        session_switch_alt_held = true;
        solar_os_sessions_show_input_focus_overlay();
        if (input_focus_accepts_key_events()) {
            dispatch_key_to_input_focus(event);
        }
        return;
    }

    if (session_switch_alt_held && !alt_active) {
        session_switch_alt_held = false;
        close_session_overlay();
    }

    if (navigation_bit != 0U &&
        event->action == SOLAR_OS_INPUT_KEY_RELEASE &&
        (session_switch_nav_held & navigation_bit) != 0U) {
        session_switch_nav_held &= (uint8_t)~navigation_bit;
        return;
    }

    if (ctrl_active && alt_active &&
        (navigation_right || navigation_left ||
         navigation_up || navigation_down)) {
        if ((session_switch_nav_held & navigation_bit) != 0U) {
            return;
        }
        if (event->action == SOLAR_OS_INPUT_KEY_PRESS) {
            bool changed = false;
            if (navigation_right) {
                changed = solar_os_sessions_cycle_display_focus();
            } else if (navigation_left) {
                changed = solar_os_sessions_cycle_display_focus_previous();
            } else if (navigation_down) {
                changed = solar_os_sessions_cycle_display_focus_down();
            } else {
                changed = solar_os_sessions_cycle_display_focus_up();
            }
            if (changed) {
                session_switch_alt_held = true;
                clear_text_compose();
                session_switch_nav_held |= navigation_bit;
                solar_os_sessions_show_input_focus_overlay();
                process_app_requests();
            }
        }
        return;
    }

    if (alt_active && !ctrl_active &&
        (event->key == SOLAR_OS_KEY_RIGHT ||
         event->key == SOLAR_OS_KEY_LEFT)) {
        if (event->action != SOLAR_OS_INPUT_KEY_RELEASE) {
            session_switch_alt_held = true;
            session_switch_nav_held |= navigation_bit;
            if (event->key == SOLAR_OS_KEY_RIGHT) {
                (void)solar_os_sessions_cycle_input_focus();
            } else {
                (void)solar_os_sessions_cycle_input_focus_previous();
            }
            clear_text_compose();
            process_app_requests();
        }
        return;
    }
    if (event->action == SOLAR_OS_INPUT_KEY_RELEASE ||
        (event->key == 0 &&
         !(layout_key && (layout_text.codepoint != 0U || layout_text.dead != 0U)))) {
        if (input_focus_accepts_key_events()) {
            dispatch_key_to_input_focus(event);
        }
        return;
    }
    if (layout_text.dead != 0U && event->action == SOLAR_OS_INPUT_KEY_REPEAT &&
        input_focus_accepts_text_events()) {
        return;
    }
    if (layout_text.codepoint == 0U && layout_text.dead == 0U) {
        /* Enter, Backspace, navigation and other keys end a pending dead key. */
        clear_text_compose();
    }

    const char ch = (char)event->key;
    if ((uint8_t)ch == SOLAR_OS_KEY_AUDIO_MUTE_TOGGLE) {
#if SOLAR_OS_PACKAGE_SERVICE_AUDIO
        uint8_t volume = 0;
        const esp_err_t err = solar_os_audio_toggle_mute(&volume);
        if (err == ESP_OK) {
            SOLAR_OS_LOGI(TAG, "audio mute toggle: volume=%u", (unsigned)volume);
            last_status_update_ms = 0;
            update_status();
            draw_terminal_if_needed();
        } else if (err != ESP_ERR_NOT_SUPPORTED) {
            SOLAR_OS_LOGW(TAG, "audio mute toggle failed: %s", esp_err_to_name(err));
        }
#endif
        return;
    }

    if (alt_active && ch == '\t') {
        session_switch_alt_held = true;
        session_switch_nav_held |= navigation_bit;
        (void)solar_os_sessions_cycle_input_focus();
        clear_text_compose();
        process_app_requests();
        return;
    }

    if (input_focus_accepts_key_events()) {
        const solar_os_app_t *input_app = solar_os_sessions_input_app();
        dispatch_key_to_input_focus(event);
        if ((event->modifiers & SOLAR_OS_INPUT_MOD_LEFT_ALT) == 0 &&
            solar_os_sessions_input_app() == input_app) {
            (void)dispatch_layout_text_to_input_focus(
                layout_key ? layout_text :
                solar_os_input_key_text(
                    solar_os_input_translate_char_key(event->key, event->modifiers)));
        }
        return;
    }

    const bool tui_fullscreen_altgr =
        (event->modifiers & SOLAR_OS_INPUT_MOD_RIGHT_ALT) != 0 &&
        (event->key == SOLAR_OS_KEY_ENTER || event->key == '\r');
    if (((event->modifiers & SOLAR_OS_INPUT_MOD_LEFT_ALT) != 0 ||
         tui_fullscreen_altgr) &&
        event->key != SOLAR_OS_KEY_APP_EXIT) {
        const char prefix = (char)SOLAR_OS_KEY_ALT_PREFIX;
        dispatch_input_chars(&prefix, 1);
    }
    const char text_key = (char)solar_os_input_translate_char_key(event->key, event->modifiers);
    if (layout_key ? dispatch_layout_text_to_input_focus(layout_text) :
        dispatch_text_to_input_focus((uint8_t)text_key)) {
        return;
    }
    /* A layout key whose text no byte carries has nothing to send (Ctrl+@ is a
     * real NUL, so only layout keys are skipped). */
    if (!layout_key || text_key != 0) {
        dispatch_input_chars(&text_key, 1);
    }
}

static uint16_t input_display_orientation(const char *target)
{
    solar_os_terminal_profile_t profile;
    return solar_os_display_get_terminal_profile(target, &profile) == ESP_OK
        ? profile.orientation_degrees : 0;
}

static bool input_display_size(const char *name, uint16_t *width, uint16_t *height)
{
    solar_os_display_target_t target;
    if (!solar_os_display_find_target(name, &target)) return false;
    *width = target.native_width ? target.native_width : target.width;
    *height = target.native_height ? target.native_height : target.height;
    return *width != 0U && *height != 0U;
}

static void dispatch_input_pointer(const solar_os_input_pointer_event_t *pointer)
{
    if (pointer == NULL) {
        return;
    }

    solar_os_input_pointer_event_t oriented_pointer = *pointer;
    if (pointer->mode == SOLAR_OS_INPUT_POINTER_ABSOLUTE &&
        pointer->target[0] != '\0') {
        solar_os_display_target_t target;
        solar_os_terminal_profile_t profile;
        if (solar_os_display_find_target(pointer->target, &target) &&
            solar_os_display_get_terminal_profile(pointer->target, &profile) == ESP_OK) {
            (void)solar_os_input_pointer_apply_display_transform(
                &oriented_pointer,
                target.native_width ? target.native_width : target.width,
                target.native_height ? target.native_height : target.height,
                profile.orientation_degrees, profile.scale ? profile.scale : 1);
        }
    }

    if (solar_os_input_pointer_is_captured(pointer->source) ||
        solar_os_input_pointer_filter_event(&oriented_pointer)) {
        solar_os_power_note_activity(millis_u32());
        return;
    }

    if (oriented_pointer.mode == SOLAR_OS_INPUT_POINTER_ABSOLUTE &&
        oriented_pointer.target[0] != '\0') {
        solar_os_display_target_t target;
        if (solar_os_display_find_target(oriented_pointer.target, &target)) {
            oriented_pointer.x -= target.canvas.x;
            oriented_pointer.y -= target.canvas.y;
        }
    }

    const solar_os_event_t event = {
        .type = SOLAR_OS_EVENT_POINTER,
        .data.pointer = oriented_pointer,
    };
    bool dispatched = false;
    if (pointer->target[0] != '\0') {
        uint8_t session_id = 0;
        if (solar_os_sessions_display_accepts_pointer_events(pointer->target) &&
            solar_os_sessions_active_for_display(pointer->target, &session_id)) {
            dispatched = solar_os_sessions_dispatch_session_event(session_id, &event);
        }
    } else {
        const solar_os_app_t *input_app = solar_os_sessions_input_app();
        if (input_app != NULL &&
            (input_app->flags & SOLAR_OS_APP_FLAG_POINTER_EVENTS) != 0) {
            dispatched = solar_os_sessions_dispatch_input_event(&event);
        }
    }
    if (dispatched) {
        solar_os_power_note_activity(millis_u32());
        process_app_requests();
    }
}

static void dispatch_input_axis(const solar_os_input_axis_event_t *axis)
{
    if (axis == NULL) {
        return;
    }
    const solar_os_app_t *input_app = solar_os_sessions_input_app();
    if (input_app == NULL ||
        (input_app->flags & SOLAR_OS_APP_FLAG_AXIS_EVENTS) == 0) {
        return;
    }
    const solar_os_event_t event = {
        .type = SOLAR_OS_EVENT_AXIS,
        .data.axis = *axis,
    };
    if (solar_os_sessions_dispatch_input_event(&event)) {
        solar_os_power_note_activity(millis_u32());
        process_app_requests();
    }
}

static void dispatch_input_gesture(const solar_os_input_gesture_event_t *gesture)
{
    if (gesture == NULL) {
        return;
    }
    const solar_os_app_t *input_app = solar_os_sessions_input_app();
    if (input_app == NULL ||
        (input_app->flags & SOLAR_OS_APP_FLAG_GESTURE_EVENTS) == 0) {
        return;
    }
    const solar_os_event_t event = {
        .type = SOLAR_OS_EVENT_GESTURE,
        .data.gesture = *gesture,
    };
    if (solar_os_sessions_dispatch_input_event(&event)) {
        solar_os_power_note_activity(millis_u32());
        process_app_requests();
    }
}

static void poll_local_input_sources(void)
{
#if SOLAR_OS_PACKAGE_EXPANSION_TRACKBALL
    solar_os_trackball_poll();
#endif
#if SOLAR_OS_PACKAGE_SERVICE_BUTTONS
    if (board_has(SOLAR_OS_BOARD_CAP_BUTTONS)) {
        solar_os_buttons_poll();
    }
#endif
#if SOLAR_OS_PACKAGE_SERVICE_ADC_DPAD
    if (board_has(SOLAR_OS_BOARD_CAP_ADC_DPAD)) {
        solar_os_adc_dpad_poll();
    }
#endif
}

static void dispatch_input_sources(void)
{
    maybe_exit_suspend_for_input();
    if (solar_os_input_take_captured_activity()) {
        maybe_exit_suspend_for_input();
        solar_os_power_note_activity(millis_u32());
    }
    solar_os_input_key_event_t events[16];
    size_t count;
    while ((count = solar_os_input_read_events(events,
                                               sizeof(events) / sizeof(events[0]))) > 0) {
        for (size_t i = 0; i < count; i++) {
            dispatch_input_key(&events[i]);
        }
    }
    solar_os_input_pointer_event_t pointer_events[8];
    while ((count = solar_os_input_read_pointer_events(
                pointer_events,
                sizeof(pointer_events) / sizeof(pointer_events[0]))) > 0) {
        for (size_t i = 0; i < count; i++) {
            dispatch_input_pointer(&pointer_events[i]);
        }
    }
    solar_os_input_axis_event_t axis_events[8];
    while ((count = solar_os_input_read_axis_events(
                axis_events,
                sizeof(axis_events) / sizeof(axis_events[0]))) > 0) {
        for (size_t i = 0; i < count; i++) {
            dispatch_input_axis(&axis_events[i]);
        }
    }
    solar_os_input_gesture_event_t gesture_events[8];
    while ((count = solar_os_input_read_gesture_events(
                gesture_events,
                sizeof(gesture_events) / sizeof(gesture_events[0]))) > 0) {
        for (size_t i = 0; i < count; i++) {
            dispatch_input_gesture(&gesture_events[i]);
        }
    }
}

static StaticSemaphore_t runtime_wake_storage;
static SemaphoreHandle_t runtime_wake;
static TaskHandle_t runtime_task;

static void runtime_notify_input(void)
{
    /* Hardware polled by this task is drained in the same iteration. */
    if (runtime_wake != NULL && xTaskGetCurrentTaskHandle() != runtime_task)
        xSemaphoreGive(runtime_wake);
}

static uint32_t next_tick_wait_ms(void)
{
    const uint32_t now_ms = millis_u32();
    uint32_t interval_ms = solar_os_sessions_next_tick_wait_ms(now_ms);
    const uint32_t jobs_interval_ms =
        solar_os_jobs_next_tick_wait_ms(now_ms);
    if (jobs_interval_ms < interval_ms) {
        interval_ms = jobs_interval_ms;
    }
#if SOLAR_OS_PACKAGE_EXPANSION_TRACKBALL
    if (solar_os_trackball_active() && interval_ms > 10U) interval_ms = 10U;
#endif
    return interval_ms;
}

static bool runtime_requires_fast_poll(void)
{
#if SOLAR_OS_BOARD_HAS_POINTER
    if (board_has(SOLAR_OS_BOARD_CAP_POINTER)) {
        return true;
    }
#endif
#if SOLAR_OS_PACKAGE_SERVICE_BUTTONS
    if (board_has(SOLAR_OS_BOARD_CAP_BUTTONS)) {
        return true;
    }
#endif
#if SOLAR_OS_PACKAGE_SERVICE_ADC_DPAD
    if (board_has(SOLAR_OS_BOARD_CAP_ADC_DPAD)) {
        return true;
    }
#endif
    return false;
}

static void note_runtime_cadence(uint32_t now_ms, uint32_t planned_wait_ms)
{
    solar_os_runtime_loop_note(&runtime_loop_stats, now_ms, planned_wait_ms);

    solar_os_runtime_loop_report_t report;
    if (!solar_os_runtime_loop_take_report(&runtime_loop_stats,
                                           now_ms,
                                           RUNTIME_CADENCE_LOG_INTERVAL_MS,
                                           &report) ||
        report.loop_count == 0U || report.elapsed_ms == 0U) {
        return;
    }

    const uint32_t rate_tenths = (uint32_t)(
        ((uint64_t)report.loop_count * 10000ULL) / report.elapsed_ms);
    const uint32_t average_wait_ms =
        (uint32_t)(report.planned_wait_total_ms / report.loop_count);
    SOLAR_OS_LOGI(TAG,
                  "runtime cadence: %u.%u loops/s wait=%u/%u/%u ms",
                  (unsigned)(rate_tenths / 10U),
                  (unsigned)(rate_tenths % 10U),
                  (unsigned)report.planned_wait_min_ms,
                  (unsigned)average_wait_ms,
                  (unsigned)report.planned_wait_max_ms);
}

static void dispatch_app_tick(void)
{
    const uint32_t now_ms = millis_u32();
    solar_os_sessions_dispatch_tick(now_ms);

    solar_os_jobs_tick(&os_ctx, millis_u32());
    process_app_requests();
}

static void update_status(void)
{
    if (!solar_os_sessions_has_display_shell()) {
        return;
    }

    const uint32_t now_ms = millis_u32();
    static solar_os_input_keyboard_layout_t last_layout;
    const solar_os_input_keyboard_layout_t layout = solar_os_input_keyboard_layout();
    if (last_status_update_ms != 0 &&
        (now_ms - last_status_update_ms) < STATUS_UPDATE_INTERVAL_MS && layout == last_layout) {
        return;
    }
    last_status_update_ms = now_ms;
    last_layout = layout;

    solar_os_status_bar_t status = {0};
    const char *layout_name = solar_os_input_keyboard_layout_name(layout);
    status.keyboard_layout[0] = (char)(layout_name[0] - 'a' + 'A');
    status.keyboard_layout[1] = (char)(layout_name[1] - 'a' + 'A');

#if SOLAR_OS_PACKAGE_SERVICE_INBOX
    solar_os_inbox_status_t inbox;
    if (solar_os_inbox_get_status(&inbox) == ESP_OK) {
        status.inbox_unread = inbox.unread > UINT16_MAX ? UINT16_MAX : (uint16_t)inbox.unread;
    }
#endif

#if SOLAR_OS_PACKAGE_SERVICE_BATTERY
    solar_os_battery_status_t battery;
    if (board_has(SOLAR_OS_BOARD_CAP_BATTERY) &&
        solar_os_battery_get_status(&battery) == ESP_OK) {
        status.battery_valid = true;
        status.battery_percent = battery.percent;
        status.battery_external_power = battery.external_power;
    }
#endif

#if SOLAR_OS_PACKAGE_SERVICE_BLE
    if (board_has(SOLAR_OS_BOARD_CAP_BLE)) {
        status.bluetooth_supported = true;
        status.bluetooth_enabled = solar_os_ble_keyboard_enabled_for_current_boot();
        status.bluetooth_scanning = solar_os_ble_keyboard_is_scanning() ||
            solar_os_ble_keyboard_is_pairing();
    }
#endif
    const size_t keyboard_count = solar_os_input_keyboard_count();
    status.keyboard_count = keyboard_count > UINT8_MAX ? UINT8_MAX : (uint8_t)keyboard_count;
    status.sd_mounted = solar_os_storage_sd_is_mounted();

#if SOLAR_OS_PACKAGE_SERVICE_RADIO
    status.radio_attached = solar_os_radio_count() > 0U;
#endif
#if SOLAR_OS_PACKAGE_SERVICE_MESHCORE_BLE
    solar_os_messaging_provider_id_t cursor = 0;
    solar_os_messaging_provider_status_t provider;
    while (solar_os_messaging_provider_next(&cursor, &provider))
        if (!strcmp(provider.class_name, "meshcore") && provider.connected) status.radio_attached = true;
#endif

#if SOLAR_OS_PACKAGE_JOB_RADIO_LINK || SOLAR_OS_PACKAGE_JOB_ESPNOW_LINK
    solar_os_job_status_t link_job;
#if SOLAR_OS_PACKAGE_JOB_RADIO_LINK
    status.link_running =
        solar_os_jobs_get_by_name("radio-link", &link_job) &&
        link_job.state == SOLAR_OS_JOB_RUNNING;
#endif
#if SOLAR_OS_PACKAGE_JOB_ESPNOW_LINK
    if (!status.link_running) {
        status.link_running =
            solar_os_jobs_get_by_name("espnow-link", &link_job) &&
            link_job.state == SOLAR_OS_JOB_RUNNING;
    }
#endif
#endif

#if SOLAR_OS_PACKAGE_SERVICE_AUDIO
    solar_os_audio_status_t audio;
    solar_os_audio_get_status(&audio);
    if (solar_os_audio_output_available()) {
        status.audio_enabled = true;
        status.audio_volume = audio.volume;
    }
#endif

#if SOLAR_OS_PACKAGE_SERVICE_WIFI
    solar_os_wifi_status_t wifi;
    if (board_has(SOLAR_OS_BOARD_CAP_WIFI)) {
        solar_os_wifi_get_status(&wifi);
        status.wifi_started = wifi.started;
        status.wifi_connected = wifi.connected;
        status.wifi_has_ip = wifi.has_ip;
        if (wifi.connected && wifi.has_ip) {
            status.wifi_level = wifi_level_from_rssi(wifi.rssi);
        }
    }
#endif

    solar_os_datetime_t datetime;
    if (solar_os_time_get_datetime(&datetime) == ESP_OK &&
        solar_os_time_datetime_is_valid(&datetime) &&
        datetime.clock_integrity) {
        status.time_valid = true;
        status.hour = datetime.hour;
        status.minute = datetime.minute;
    }

    solar_os_sessions_set_status_bar(&status);
}

static void process_app_requests(void)
{
    solar_os_sessions_process_requests();

    if (solar_os_context_take_sleep_request(&os_ctx)) {
        enter_light_sleep("shell sleep");
    }
    if (solar_os_context_take_deep_sleep_request(&os_ctx)) {
        enter_deep_sleep("deepsleep command");
    }
    if (solar_os_context_take_suspend_request(&os_ctx)) {
        enter_suspend("shell suspend");
    }

    solar_os_sessions_process_requests();
}

#define USB_POWER_POLL_INTERVAL_MS 1000U
static bool usb_power_poll_started;
static bool usb_power_poll_evaluated;
static uint32_t usb_power_poll_last_ms;
static bool usb_power_poll_connected;

static void poll_usb_power_profile(void)
{
    const uint32_t now_ms = millis_u32();
    if (!usb_power_poll_started) {
        usb_power_poll_started = true;
        usb_power_poll_last_ms = now_ms;
        return;
    }
    if (now_ms - usb_power_poll_last_ms < USB_POWER_POLL_INTERVAL_MS) {
        return;
    }
    usb_power_poll_last_ms = now_ms;

    const bool connected = usb_host_connected();
    if (usb_power_poll_evaluated && connected == usb_power_poll_connected) {
        return;
    }
    if (connected != usb_power_poll_connected) {
        SOLAR_OS_LOGI(TAG,
                      "USB host %s; re-evaluating power profile",
                      connected ? "connected" : "disconnected");
    }
    usb_power_poll_evaluated = true;
    usb_power_poll_connected = connected;
    const esp_err_t err = solar_os_power_apply_runtime_policy();
    if (err != ESP_OK) {
        SOLAR_OS_LOGW(TAG,
                      "USB power policy apply failed: %s",
                      esp_err_to_name(err));
    }
}

static void maybe_enter_idle_sleep(void)
{
    if (!SLEEP_WAKE_AVAILABLE ||
        deferred_sleep_pending ||
        !solar_os_sessions_foreground_is_shell() ||
        usb_host_connected() ||
        key_pressed ||
        key_ignore_until_released) {
        return;
    }
#if SOLAR_OS_PACKAGE_SERVICE_BLE
    if (solar_os_ble_keyboard_is_pairing()) return;
#endif

    const uint32_t now_ms = millis_u32();
    if (solar_os_power_should_idle_sleep(now_ms)) {
        enter_light_sleep("power idle");
    }
}

static void start_headless_shell_if_needed(void)
{
    if (terminal != NULL || solar_os_port_shell_session_count() != 0U) {
        return;
    }

    static const struct {
        solar_os_board_capability_t capability;
        const char *port_name;
    } fallback_ports[] = {
#if SOLAR_OS_BOARD_HEADLESS_PREFER_CDC
        {SOLAR_OS_BOARD_CAP_CDC, SOLAR_OS_CDC_PORT_NAME},
        {SOLAR_OS_BOARD_CAP_UART, SOLAR_OS_UART_PORT_NAME},
#else
        {SOLAR_OS_BOARD_CAP_UART, SOLAR_OS_UART_PORT_NAME},
        {SOLAR_OS_BOARD_CAP_CDC, SOLAR_OS_CDC_PORT_NAME},
#endif
    };

    bool had_candidate = false;
    for (size_t i = 0; i < sizeof(fallback_ports) / sizeof(fallback_ports[0]); i++) {
        if (!board_has(fallback_ports[i].capability)) {
            continue;
        }
        had_candidate = true;

        uint8_t session_id = 0;
        const esp_err_t err =
            solar_os_port_shell_start(&os_ctx, fallback_ports[i].port_name, true, &session_id);
        if (err == ESP_OK) {
            SOLAR_OS_LOGI(TAG,
                          "Headless shell session %u started on %s",
                          (unsigned)session_id,
                          fallback_ports[i].port_name);
            return;
        }
        SOLAR_OS_LOGW(TAG,
                      "Headless shell on %s failed: %s",
                      fallback_ports[i].port_name,
                      esp_err_to_name(err));
    }

    if (!had_candidate) {
        SOLAR_OS_LOGW(TAG,
                      "No display terminal and no byte-stream capability; no interactive shell started");
    }
}

void app_main(void)
{
    ESP_ERROR_CHECK(solar_os_board_boot_init());
    solar_os_memory_init();
    ESP_ERROR_CHECK(init_nvs());
#if SOLAR_OS_PACKAGE_SERVICE_BLE
    if (board_has(SOLAR_OS_BOARD_CAP_BLE)) {
        const esp_err_t ble_policy_err = solar_os_ble_keyboard_apply_boot_policy();
        if (ble_policy_err != ESP_OK) {
            ESP_LOGW(TAG,
                     "BLE disabled-boot memory release failed: %s",
                     esp_err_to_name(ble_policy_err));
        }
    }
#endif
    const esp_err_t input_err = solar_os_input_init();
    solar_os_input_set_display_orientation_resolver(input_display_orientation);
    solar_os_input_set_display_size_resolver(input_display_size);
    if (input_err != ESP_OK) {
        ESP_LOGW(TAG, "Input preferences unavailable: %s", esp_err_to_name(input_err));
    }
    const esp_err_t log_err = solar_os_log_init();
    if (log_err != ESP_OK) {
        ESP_LOGW(TAG, "Log service unavailable: %s", esp_err_to_name(log_err));
    }
    const esp_err_t input_actions_err = solar_os_input_actions_init();
    if (input_actions_err != ESP_OK) {
        ESP_LOGW(TAG,
                 "Input actions unavailable: %s",
                 esp_err_to_name(input_actions_err));
    }
    solar_os_input_actions_set_runner(solar_os_shell_run_background_command);
    print_boot_summary();
#if SOLAR_OS_PACKAGE_SERVICE_BUTTONS && \
    (defined(SOLAR_OS_BOARD_PIN_BLE_PAIR) || defined(SOLAR_OS_BOARD_PIN_APP_EXIT) || \
     defined(SOLAR_OS_BOARD_PIN_ESCAPE))
    solar_os_buttons_set_long_press_handler(board_button_long_press, NULL);
#endif

    const bool reserve_port_shell =
#ifdef SOLAR_OS_BOARD_DEFAULT_PORT_SHELL
        true;
#else
        !board_has(SOLAR_OS_BOARD_CAP_DISPLAY);
#endif
    const esp_err_t port_shell_err =
        solar_os_port_shell_init(reserve_port_shell);
    if (port_shell_err != ESP_OK) {
        SOLAR_OS_LOGW(TAG,
                      "Port shell reserve unavailable: %s",
                      esp_err_to_name(port_shell_err));
    }

    solar_os_context_init(&os_ctx, NULL, NULL);
    ESP_ERROR_CHECK(solar_os_sessions_init(&os_ctx,
                                           NULL,
                                           NULL,
                                           session_terminal_changed,
                                           session_overlay_requested,
                                           NULL));

#if SOLAR_OS_PACKAGE_SERVICE_EXPANSION
    const esp_err_t expansion_err = solar_os_expansion_init_early();
    if (expansion_err != ESP_OK) {
        SOLAR_OS_LOGW(TAG,
                      "Early expansion initialization incomplete: %s",
                      esp_err_to_name(expansion_err));
    }
#endif

    /* Controller-backed KEY inputs need their early GPIO expander first. */
    key_button_init();

    if (board_has(SOLAR_OS_BOARD_CAP_DISPLAY)) {
#if SOLAR_OS_BOARD_HAS_DISPLAY
        const esp_err_t display_err = solar_os_board_display_init(&board_display);
        if (display_err == ESP_OK) {
            display_u8g2 = solar_os_board_display_u8g2(&board_display);
            const esp_err_t display_service_err = solar_os_display_init(&board_display);
            if (display_service_err != ESP_OK) {
                SOLAR_OS_LOGW(TAG,
                              "Display service unavailable: %s",
                              esp_err_to_name(display_service_err));
            }
            solar_os_gfx_init(&gfx, display_u8g2);
            solar_os_splash_clear(&gfx);

            shell_terminal = solar_os_memory_calloc(1,
                                                    sizeof(*shell_terminal),
                                                    SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
                                                    "main.terminal");
            if (shell_terminal != NULL) {
                solar_os_terminal_init(shell_terminal, display_u8g2);
                terminal = shell_terminal;
                solar_os_context_clear_arguments(&os_ctx);
                solar_os_context_init(&os_ctx, terminal, &gfx);
                ESP_ERROR_CHECK(solar_os_sessions_init(&os_ctx,
                                                       shell_terminal,
                                                       display_u8g2,
                                                       session_terminal_changed,
                                                       session_overlay_requested,
                                                       NULL));
                solar_os_splash_draw(&gfx, "starting services");
            } else {
                ESP_LOGE(TAG, "Terminal allocation failed; continuing without display shell");
                solar_os_board_display_deinit(&board_display);
            }
        } else {
            ESP_LOGE(TAG,
                     "Display init failed: %s; continuing without display shell",
                     esp_err_to_name(display_err));
        }
#else
        ESP_LOGE(TAG, "Display capability set, but no display driver was compiled");
#endif
    } else {
        SOLAR_OS_LOGI(TAG, "No display capability; booting headless");
    }

    ESP_ERROR_CHECK(solar_os_jobs_init());
    ESP_LOGI(TAG, "boot milestone: jobs ready");

    ESP_LOGI(TAG, "boot milestone: starting peripherals");
    solar_os_boot_services_init(millis_u32());
    ESP_ERROR_CHECK(solar_os_schedule_init());
    solar_os_schedule_set_script_runner(solar_os_shell_run_background_script);
#if SOLAR_OS_BOARD_HAS_DISPLAY
    if (display_u8g2 != NULL) {
        const esp_err_t display_runtime_err =
            solar_os_board_display_runtime_ready(&board_display);
        if (display_runtime_err != ESP_OK) {
            SOLAR_OS_LOGW(TAG,
                          "Display runtime worker unavailable: %s",
                          esp_err_to_name(display_runtime_err));
        }
    }
#endif
#if SOLAR_OS_PACKAGE_SERVICE_NATIVE_MODULES
    /* Warm the existing discovery cache before interactive shells or startup
     * jobs can make their first lookup. Reuse the boot task and cache. */
    if (display_u8g2 != NULL) {
        solar_os_splash_draw(&gfx, "discovering apps");
    }
    const uint32_t discovery_started_ms = millis_u32();
    const size_t discovered_apps = solar_os_app_registry_count();
    ESP_LOGI(TAG, "boot milestone: app discovery ready (%u entries, %" PRIu32 " ms)",
             (unsigned)discovered_apps, millis_u32() - discovery_started_ms);
#endif
    /* Storage is mounted by now: bring back the font packs loaded last time. */
    solar_os_font_pack_restore_selection();
    ESP_LOGI(TAG, "boot milestone: peripherals ready");
    const esp_err_t board_jobs_err = solar_os_board_boot_start_jobs(&os_ctx);
    if (board_jobs_err != ESP_OK) {
        ESP_LOGW(TAG,
                 "Board job autostart failed: %s",
                 esp_err_to_name(board_jobs_err));
    }
    update_status();
    ESP_LOGI(TAG, "boot milestone: status ready");

    if (terminal != NULL) {
        const bool shell_started = solar_os_sessions_switch_to_app(solar_os_shell_app());
        ESP_LOGI(TAG, "boot milestone: shell switch=%s", shell_started ? "ok" : "failed");
    } else {
        start_headless_shell_if_needed();
    }

    SOLAR_OS_LOGI(TAG, "SolarOS runtime started");
    log_runtime_memory();
    const bool requires_fast_poll = runtime_requires_fast_poll();
    runtime_task = xTaskGetCurrentTaskHandle();
    runtime_wake = xSemaphoreCreateBinaryStatic(&runtime_wake_storage);
    solar_os_input_set_wake_callback(runtime_notify_input);
    SOLAR_OS_LOGI(TAG,
                  "runtime cadence policy: max wait=%u ms (%s input)",
                  (unsigned)(requires_fast_poll ?
                      SOLAR_OS_RUNTIME_WAIT_POLL_MAX_MS :
                      SOLAR_OS_RUNTIME_WAIT_EVENT_MAX_MS),
                  requires_fast_poll ? "polled" : "event-driven");

    while (true) {
        if (solar_os_shutdown_requested()) {
            /* Drain broker requests while port workers close, without
             * dispatching new input, schedules, or app/job ticks. */
            solar_os_sessions_drain_operations();
            solar_os_sessions_process_requests();
            solar_os_shutdown_poll(shutdown_step, NULL, millis_u32());
            static bool shutdown_error_reported;
            const esp_err_t error = solar_os_shutdown_error();
            if (error != ESP_OK && !shutdown_error_reported) {
                shutdown_error_reported = true;
                SOLAR_OS_LOGE(TAG, "shutdown stopped at %s: %s",
                    solar_os_shutdown_stage_name(solar_os_shutdown_stage()), esp_err_to_name(error));
                (void)solar_os_display_show_power_state("Shutdown failed");
            }
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        solar_os_schedule_poll();
        solar_os_power_poll();
        poll_usb_power_profile();
#if SOLAR_OS_PACKAGE_SERVICE_EXPANSION
        solar_os_expansion_poll(millis_u32());
#endif
#if SOLAR_OS_PACKAGE_SERVICE_BLE
        if (board_has(SOLAR_OS_BOARD_CAP_BLE)) {
            solar_os_ble_keyboard_poll(millis_u32());
            maybe_exit_suspend_for_input();
        }
#endif
        poll_key_button();
        poll_local_input_sources();
        solar_os_input_poll();
        dispatch_input_sources();
        dispatch_app_tick();
        dispatch_input_sources();
        process_app_requests();
        maybe_enter_deferred_sleep();
        update_status();

        draw_terminal_if_needed();
        draw_session_overlay_if_needed();
#if SOLAR_OS_PACKAGE_SERVICE_BLE
        draw_pairing_overlay_if_needed();
#endif
        maybe_enter_idle_sleep();

        const uint32_t loop_interval_ms = solar_os_runtime_wait_ms(
            next_tick_wait_ms(), requires_fast_poll);
        note_runtime_cadence(millis_u32(), loop_interval_ms);
        TickType_t wait_ticks = pdMS_TO_TICKS(loop_interval_ms);
        if (wait_ticks == 0U) wait_ticks = 1U;
        xSemaphoreTake(runtime_wake, wait_ticks);
    }
}
