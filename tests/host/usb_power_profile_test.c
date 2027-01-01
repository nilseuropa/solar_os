#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "../../src/services/solar_os_power.c"

static uint8_t saved[3], pending[3];
static bool present[3], pending_present[3];
static uint32_t saved_idle, pending_idle;
static bool idle_present, pending_idle_present;
static bool usb_connected;
static esp_pm_config_t last_pm_config;
static unsigned pm_config_calls;

static size_t key_index(const char *key)
{
    if (strcmp(key, "profile") == 0) return 0U;
    if (strcmp(key, "key") == 0) return 1U;
    assert(strcmp(key, "key_long") == 0);
    return 2U;
}

esp_err_t nvs_open(const char *name, nvs_open_mode_t mode, nvs_handle_t *handle)
{
    assert(strcmp(name, "power") == 0);
    *handle = 1U;
    if (mode == NVS_READWRITE) {
        memcpy(pending, saved, sizeof(saved));
        memcpy(pending_present, present, sizeof(present));
        pending_idle = saved_idle;
        pending_idle_present = idle_present;
    }
    return ESP_OK;
}

void nvs_close(nvs_handle_t handle) { (void)handle; }

esp_err_t nvs_get_u8(nvs_handle_t handle, const char *key, uint8_t *value)
{
    (void)handle;
    const size_t index = key_index(key);
    if (!present[index]) return ESP_ERR_NOT_FOUND;
    *value = saved[index];
    return ESP_OK;
}

esp_err_t nvs_set_u8(nvs_handle_t handle, const char *key, uint8_t value)
{
    (void)handle;
    const size_t index = key_index(key);
    pending[index] = value;
    pending_present[index] = true;
    return ESP_OK;
}

esp_err_t nvs_get_u32(nvs_handle_t handle, const char *key, uint32_t *value)
{
    (void)handle;
    assert(strcmp(key, "idle_ms") == 0);
    if (!idle_present) return ESP_ERR_NOT_FOUND;
    *value = saved_idle;
    return ESP_OK;
}

esp_err_t nvs_set_u32(nvs_handle_t handle, const char *key, uint32_t value)
{
    (void)handle;
    assert(strcmp(key, "idle_ms") == 0);
    pending_idle = value;
    pending_idle_present = true;
    return ESP_OK;
}

esp_err_t nvs_commit(nvs_handle_t handle)
{
    (void)handle;
    memcpy(saved, pending, sizeof(saved));
    memcpy(present, pending_present, sizeof(present));
    saved_idle = pending_idle;
    idle_present = pending_idle_present;
    return ESP_OK;
}

int64_t esp_timer_get_time(void) { return 1000000; }

esp_err_t solar_os_log_write(solar_os_log_level_t level, const char *tag, const char *fmt, ...)
{
    (void)level; (void)tag; (void)fmt;
    return ESP_OK;
}

esp_err_t solar_os_backlight_set_suspended(bool suspended)
{
    (void)suspended;
    return ESP_OK;
}

void solar_os_cdc_get_status(solar_os_cdc_status_t *status)
{
    memset(status, 0, sizeof(*status));
    status->connected = usb_connected;
}

esp_err_t esp_pm_configure(const esp_pm_config_t *config)
{
    last_pm_config = *config;
    pm_config_calls++;
    return ESP_OK;
}

static void set_saved_profile(solar_os_power_profile_t profile)
{
    saved[0] = (uint8_t)profile;
    present[0] = true;
}

static solar_os_power_status_t boot(void)
{
    power_status = (solar_os_power_status_t){0};
    automatic_light_sleep_holdoff_until_ms = 0;
    pm_config_calls = 0;
    assert(solar_os_power_init() == ESP_OK);
    solar_os_power_status_t status;
    solar_os_power_get_status(&status);
    return status;
}

int main(void)
{
    solar_os_power_profile_t profile = SOLAR_OS_POWER_PROFILE_PERFORMANCE;
    assert(SOLAR_OS_POWER_PROFILE_PERFORMANCE == 0);
    assert(SOLAR_OS_POWER_PROFILE_BALANCED == 1);
    assert(SOLAR_OS_POWER_PROFILE_BATTERY == 2);
    assert(SOLAR_OS_POWER_PROFILE_LOWPOWER == 3);
    assert(SOLAR_OS_POWER_PROFILE_AUTO == 4);

    assert(solar_os_power_parse_profile("auto", &profile));
    assert(profile == SOLAR_OS_POWER_PROFILE_AUTO);
    assert(strcmp(solar_os_power_profile_name(SOLAR_OS_POWER_PROFILE_AUTO), "auto") == 0);
    assert(solar_os_power_parse_profile("lowerpower", &profile) == false);

    /* auto persisted in NVS is accepted and survives a fresh boot. */
    set_saved_profile(SOLAR_OS_POWER_PROFILE_AUTO);
    usb_connected = true;
    solar_os_power_status_t status = boot();
    assert(status.profile == SOLAR_OS_POWER_PROFILE_AUTO);
    assert(status.effective_profile == SOLAR_OS_POWER_PROFILE_PERFORMANCE);
    assert(status.cpu_min_mhz == 240U && status.cpu_max_mhz == 240U);
    assert(status.automatic_light_sleep == false);
    assert(status.pm_configured == true);
    assert(last_pm_config.min_freq_mhz == 240 && last_pm_config.max_freq_mhz == 240);
    assert(last_pm_config.light_sleep_enable == false);

    /* auto + no USB host resolves to battery with automatic light sleep. */
    usb_connected = false;
    status = boot();
    assert(status.profile == SOLAR_OS_POWER_PROFILE_AUTO);
    assert(status.effective_profile == SOLAR_OS_POWER_PROFILE_BATTERY);
    assert(status.cpu_min_mhz == 160U && status.cpu_max_mhz == 160U);
    assert(status.automatic_light_sleep == true);
    assert(last_pm_config.min_freq_mhz == 160 && last_pm_config.max_freq_mhz == 160);
    assert(last_pm_config.light_sleep_enable == true);

    /* auto + suspend resolves to lowpower, but USB still suppresses sleep. */
    usb_connected = true;
    status = boot();
    assert(solar_os_power_begin_suspend() == ESP_OK);
    solar_os_power_get_status(&status);
    assert(status.effective_profile == SOLAR_OS_POWER_PROFILE_LOWPOWER);
    assert(status.cpu_min_mhz == 80U && status.cpu_max_mhz == 80U);
    assert(status.automatic_light_sleep == false);
    assert(last_pm_config.light_sleep_enable == false);

    /* Saving auto round-trips through the existing NVS u8 profile key. */
    usb_connected = true;
    status = boot();
    assert(solar_os_power_set_profile(SOLAR_OS_POWER_PROFILE_AUTO) == ESP_OK);
    assert(saved[0] == SOLAR_OS_POWER_PROFILE_AUTO);
    status = boot();
    assert(status.profile == SOLAR_OS_POWER_PROFILE_AUTO);

    /* Explicit battery keeps its literal profile on USB, without sleeping. */
    set_saved_profile(SOLAR_OS_POWER_PROFILE_BATTERY);
    usb_connected = true;
    status = boot();
    assert(status.profile == SOLAR_OS_POWER_PROFILE_BATTERY);
    assert(status.effective_profile == SOLAR_OS_POWER_PROFILE_BATTERY);
    assert(status.cpu_min_mhz == 160U && status.cpu_max_mhz == 160U);
    assert(status.automatic_light_sleep == false);
    assert(last_pm_config.light_sleep_enable == false);

    /* Explicit battery on battery power still uses automatic light sleep. */
    usb_connected = false;
    status = boot();
    assert(status.effective_profile == SOLAR_OS_POWER_PROFILE_BATTERY);
    assert(status.automatic_light_sleep == true);

    puts("usb_power_profile_test: OK");
    return 0;
}
