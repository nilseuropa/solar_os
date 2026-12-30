#include "epd_e0470a10.h"

#include <new>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "e0470a10_af_cf_panel.hpp"
#include "sy7696b.hpp"
extern "C" {
#include "solar_os_memory.h"
}

struct epd_e0470a10 {
    Sy7696b pmic;
    E0470A10AfCfPanel panel;
    E0470A10AfCfPanel::Config config{};
    int vcom_mv;
    bool initialized = false;
    bool known_image = false;
    bool shutdown_pending = false;
};

extern "C" esp_err_t epd_e0470a10_create(const epd_e0470a10_config_t *config, epd_e0470a10_t **out)
{
    if (!config || !out || !config->logic_power || !config->read_register ||
        !config->write_register || config->vcom_mv < -5000 ||
        config->vcom_mv >= 0 || config->vcom_mv % 10 != 0) return ESP_ERR_INVALID_ARG;
    *out = nullptr;
    void *storage = solar_os_memory_alloc(sizeof(epd_e0470a10),
        SOLAR_OS_MEMORY_INTERNAL_CRITICAL, "e0470a10.driver");
    if (!storage) return ESP_ERR_NO_MEM;
    auto *device = new (storage) epd_e0470a10;
    esp_err_t err = device->pmic.attach(config->context, config->read_register, config->write_register);
    if (err != ESP_OK) { device->~epd_e0470a10(); solar_os_memory_free(device); return err; }
    for (size_t i = 0; i < 8; ++i) device->config.data_gpios[i] = static_cast<gpio_num_t>(config->data[i]);
    device->config.xcl_gpio = static_cast<gpio_num_t>(config->xcl);
    device->config.xstl_gpio = static_cast<gpio_num_t>(config->xstl);
    device->config.xle_gpio = static_cast<gpio_num_t>(config->xle);
    device->config.xoe_gpio = static_cast<gpio_num_t>(config->xoe);
    device->config.ckv_gpio = static_cast<gpio_num_t>(config->ckv);
    device->config.spv_gpio = static_cast<gpio_num_t>(config->spv);
    device->config.mode_gpio = static_cast<gpio_num_t>(config->mode);
    device->config.power.set_logic_power = config->logic_power;
    device->config.power.context = config->context;
    device->config.power.pmic = &device->pmic;
    device->config.power.vcom_enable_gpio = static_cast<gpio_num_t>(config->vcom_enable);
    device->config.power.logic_settle_ms = 5;
    device->vcom_mv = config->vcom_mv;
    *out = device;
    return ESP_OK;
}

extern "C" esp_err_t epd_e0470a10_shutdown(epd_e0470a10_t *device)
{
    if (!device) return ESP_OK;
    const esp_err_t err = device->panel.shutdown();
    device->shutdown_pending = err != ESP_OK;
    device->initialized = false;
    device->known_image = false;
    return err;
}

extern "C" esp_err_t epd_e0470a10_probe_input(epd_e0470a10_t *device)
{
    if (!device) return ESP_ERR_INVALID_ARG;
    esp_err_t err = epd_e0470a10_shutdown(device);
    if (err != ESP_OK) return err;

    // init() establishes standby and deasserts XOE, MODE and VCOM_EN.
    // In particular, do not call power_on() during this input-supply probe.
    err = device->panel.init(device->config);
    if (err == ESP_OK) err = device->pmic.log_registers();
    if (err == ESP_OK) {
        ESP_LOGI("e0470a10", "TP27 input supply enabled for 15 seconds; drive rails off");
        vTaskDelay(pdMS_TO_TICKS(15000));
    }
    const auto cleanup = epd_e0470a10_shutdown(device);
    ESP_LOGI("e0470a10", "TP27 input probe shutdown: %s", esp_err_to_name(cleanup));
    return err == ESP_OK ? cleanup : err;
}

static esp_err_t refresh_once(epd_e0470a10_t *device, const uint8_t *frame,
                              epd_e0470a10_mode_t mode, int temperature_c, bool &retry)
{
    retry = false;
    if (device->shutdown_pending) {
        const auto err = epd_e0470a10_shutdown(device);
        if (err != ESP_OK) return err;
    }
    esp_err_t err = ESP_OK;
    if (!device->initialized) {
        err = device->panel.init(device->config);
        device->initialized = err == ESP_OK;
    }
    if (err == ESP_OK) err = device->panel.power_on(device->vcom_mv);
    bool scan_failed = false;
    if (err == ESP_OK && !device->known_image) {
        err = device->panel.clear_to_white();
        scan_failed = err != ESP_OK;
    }
    if (err == ESP_OK) {
        using Mode = E0470A10AfCfPanel::RefreshMode;
        const Mode selected = mode == EPD_E0470A10_GC16 ? Mode::Gc16 :
                              mode == EPD_E0470A10_GL16 ? Mode::Gl16 : Mode::Du;
        err = device->panel.refresh({frame, EPD_E0470A10_FRAME_BYTES, EPD_E0470A10_STRIDE},
                                    selected, temperature_c);
        scan_failed = err != ESP_OK;
    }
    if (err == ESP_OK) err = device->panel.power_off();
    if (err != ESP_OK) {
        const auto shutdown_error = epd_e0470a10_shutdown(device);
        if (shutdown_error != ESP_OK)
            ESP_LOGE("e0470a10", "Panel shutdown pending: %s", esp_err_to_name(shutdown_error));
        // Recover a failed scan only after confirming the rails are off. The
        // previous image is unknown, so the next attempt starts with a clear.
        retry = shutdown_error == ESP_OK && scan_failed &&
                (err == ESP_ERR_NOT_FINISHED || err == ESP_ERR_TIMEOUT);
    } else {
        device->known_image = true;
    }
    return err;
}

extern "C" esp_err_t epd_e0470a10_refresh(epd_e0470a10_t *device, const uint8_t *frame,
                                         epd_e0470a10_mode_t mode, int temperature_c)
{
    if (!device || !frame) return ESP_ERR_INVALID_ARG;
    bool retry;
    auto err = refresh_once(device, frame, mode, temperature_c, retry);
    if (retry) {
        ESP_LOGW("e0470a10", "Retrying failed panel scan: %s", esp_err_to_name(err));
        err = refresh_once(device, frame, mode, temperature_c, retry);
    }
    return err;
}

extern "C" esp_err_t epd_e0470a10_destroy(epd_e0470a10_t *device)
{
    const esp_err_t err = epd_e0470a10_shutdown(device);
    if (err == ESP_OK && device) {
        device->~epd_e0470a10();
        solar_os_memory_free(device);
    }
    return err;
}
