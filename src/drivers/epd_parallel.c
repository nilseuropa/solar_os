#include "epd_parallel.h"

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/task.h"

static const char *TAG = "epd-parallel";

static void delay_ms(unsigned ms)
{
    if (ms) vTaskDelay(pdMS_TO_TICKS(ms) + 1U);
}

static esp_err_t wait_power_good(const epd_parallel_t *d, bool active)
{
    const int64_t deadline = esp_timer_get_time() + d->profile.power_timeout_ms * 1000;
    do {
        if (gpio_get_level(d->io.power_good) == active) return ESP_OK;
        vTaskDelay(1);
    } while (esp_timer_get_time() < deadline);
    return ESP_ERR_TIMEOUT;
}

static esp_err_t stop_tx(epd_parallel_t *d)
{
    if (!d->tx) return ESP_OK;
    if (d->enabled) {
        esp_err_t err = parlio_tx_unit_disable(d->tx);
        if (err == ESP_ERR_INVALID_STATE) {
            /* The EOF ISR can be transitioning the unit to idle on the other core. */
            vTaskDelay(1);
            err = parlio_tx_unit_disable(d->tx);
        }
        if (err != ESP_OK) return err;
        d->enabled = false;
    }
    const esp_err_t err = parlio_del_tx_unit(d->tx);
    if (err == ESP_OK) d->tx = NULL;
    return err;
}

static esp_err_t power_off(epd_parallel_t *d)
{
    const esp_err_t tx_error = stop_tx(d);
    if (tx_error != ESP_OK) {
        /* Isolate the glass even if the peripheral couldn't be released. */
        for (size_t i = 0; i < EPD_PARALLEL_SIGNAL_COUNT; i++)
            gpio_set_direction(d->io.signals[i], GPIO_MODE_DISABLE);
    }
    if (!d->power_pending) return tx_error;

    const esp_err_t vcom_error = d->io.set_vcom ? d->io.set_vcom(d->io.context, false) : ESP_OK;
    delay_ms(d->profile.power_off_ms);
    esp_err_t power_error = d->io.set_power(d->io.context, false);
    if (power_error == ESP_OK) power_error = wait_power_good(d, false);
    d->power_pending = power_error != ESP_OK || vcom_error != ESP_OK;
    if (power_error != ESP_OK) return power_error;
    return vcom_error != ESP_OK ? vcom_error : tx_error;
}

static bool IRAM_ATTR tx_done(parlio_tx_unit_handle_t tx, const parlio_tx_done_event_data_t *event,
                              void *context)
{
    (void)tx;
    (void)event;
    BaseType_t wake = pdFALSE;
    xSemaphoreGiveFromISR((SemaphoreHandle_t)context, &wake);
    return wake == pdTRUE;
}

static esp_err_t start_tx(epd_parallel_t *d)
{
    const size_t width = 16;
    parlio_tx_unit_config_t config = {
        .clk_src = PARLIO_CLK_SRC_DEFAULT,
        .clk_in_gpio_num = -1,
        .clk_out_gpio_num = -1,
        .valid_gpio_num = -1,
        .output_clk_freq_hz = d->profile.sample_hz,
        .data_width = width,
        .trans_queue_depth = 1,
        .max_transfer_size = d->profile.max_transfer_bytes,
        /* 32-byte bursts can starve the S31 TX FIFO at higher sample rates. */
        .dma_burst_size = EPD_PARALLEL_DMA_ALIGNMENT,
        .shift_edge = PARLIO_SHIFT_EDGE_POS,
    };
    for (size_t i = 0; i < width; i++)
        config.data_gpio_nums[i] = i < EPD_PARALLEL_SIGNAL_COUNT ? d->io.signals[i] : -1;
    esp_err_t err = parlio_new_tx_unit(&config, &d->tx);
    if (err != ESP_OK) return err;
    const parlio_tx_event_callbacks_t callbacks = {.on_trans_done = tx_done};
    err = parlio_tx_unit_register_event_callbacks(d->tx, &callbacks, d->done);
    if (err == ESP_OK) err = parlio_tx_unit_enable(d->tx);
    d->enabled = err == ESP_OK;
    return err;
}

static esp_err_t scan(epd_parallel_t *d, size_t bytes)
{
    xSemaphoreTake(d->done, 0);
    if (!gpio_get_level(d->io.power_good)) return ESP_ERR_INVALID_RESPONSE;
    const parlio_transmit_config_t config = {.idle_value = 0, .flags.queue_nonblocking = true};
    esp_err_t err = parlio_tx_unit_transmit(d->tx, d->samples, bytes * 8U, &config);
    if (err != ESP_OK) return err;
    const int64_t duration = (uint64_t)(bytes / sizeof(*d->samples)) * 1000000U / d->profile.sample_hz;
    const int64_t deadline = esp_timer_get_time() + duration + 100000;
    do {
        const bool done = xSemaphoreTake(d->done, 1) == pdTRUE;
        if (!gpio_get_level(d->io.power_good)) return ESP_ERR_INVALID_RESPONSE;
        if (done) return parlio_tx_unit_wait_all_done(d->tx, 100);
    } while (esp_timer_get_time() < deadline);
    return ESP_ERR_TIMEOUT;
}

esp_err_t epd_parallel_init(epd_parallel_t *d)
{
    if (!d->io.set_power || !GPIO_IS_VALID_GPIO(d->io.power_good) || !d->profile.max_transfer_bytes)
        return ESP_ERR_INVALID_ARG;
    for (size_t i = 0; i < EPD_PARALLEL_SIGNAL_COUNT; i++)
        if (!GPIO_IS_VALID_OUTPUT_GPIO(d->io.signals[i])) return ESP_ERR_INVALID_ARG;

    esp_err_t err = gpio_set_pull_mode(d->io.power_good, GPIO_FLOATING);
    if (err == ESP_OK) err = gpio_set_direction(d->io.power_good, GPIO_MODE_INPUT);
    if (err != ESP_OK) return err;
    d->power_pending = true;
    err = power_off(d);
    if (err != ESP_OK) return err;
    for (size_t i = 0; i < EPD_PARALLEL_SIGNAL_COUNT; i++) {
        gpio_set_pull_mode(d->io.signals[i], GPIO_FLOATING);
        gpio_set_direction(d->io.signals[i], GPIO_MODE_DISABLE);
    }
    d->done = xSemaphoreCreateBinary();
    /* S31 PARLIO configures GDMA for aligned external memory. The S31 PSRAM
     * heap advertises SPIRAM, while MALLOC_CAP_DMA selects internal SRAM. */
    d->samples = heap_caps_aligned_alloc(EPD_PARALLEL_DMA_ALIGNMENT, d->profile.max_transfer_bytes,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (d->done && d->samples) return ESP_OK;
    epd_parallel_deinit(d);
    return ESP_ERR_NO_MEM;
}

esp_err_t epd_parallel_refresh(epd_parallel_t *d, const uint8_t *previous, const uint8_t *image)
{
    esp_err_t err = power_off(d);
    if (err != ESP_OK) return err;
    const size_t bytes = epd_parallel_encode(&d->profile, previous, image, d->samples);
    err = wait_power_good(d, false);
    if (err != ESP_OK) return err;
    d->power_pending = true;
    err = d->io.set_power(d->io.context, true);
    if (err == ESP_OK) err = wait_power_good(d, true);
    if (err == ESP_OK) err = start_tx(d);
    if (err == ESP_OK && d->io.set_vcom) err = d->io.set_vcom(d->io.context, true);
    if (err == ESP_OK) {
        delay_ms(d->profile.vcom_settle_ms);
        err = scan(d, bytes);
    }
    const esp_err_t cleanup = power_off(d);
    if (cleanup != ESP_OK) ESP_LOGE(TAG, "display shutdown failed: %s", esp_err_to_name(cleanup));
    return err != ESP_OK ? err : cleanup;
}

esp_err_t epd_parallel_deinit(epd_parallel_t *d)
{
    const esp_err_t err = power_off(d);
    if (err != ESP_OK) return err;
    if (d->done) vSemaphoreDelete(d->done);
    d->done = NULL;
    heap_caps_free(d->samples);
    d->samples = NULL;
    return ESP_OK;
}
