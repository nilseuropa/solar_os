#include "solar_os_audio.h"

#include <inttypes.h>
#include <errno.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "solar_os_log.h"
#include "solar_os_memory.h"
#include "solar_os_audio_output.h"
#include "solar_os_audio_player.h"
#include "solar_os_audio_pcm.h"
#include "solar_os_parameters.h"
#define SOLAR_OS_AUDIO_BACKEND_PACKAGE ( \
    SOLAR_OS_PACKAGE_DRIVER_AUDIO_ES8311_CODECS || \
    SOLAR_OS_PACKAGE_DRIVER_AUDIO_ESP32_DAC)

#if SOLAR_OS_AUDIO_BACKEND_PACKAGE
#include "solar_os_audio_backend.h"
#endif
#include "solar_os_task.h"
#include "solar_os_work.h"
#include "esp_timer.h"
#include "solar_os_config.h"
#if SOLAR_OS_PACKAGE_SERVICE_AUDIO_CODECS
#include "solar_os_audio_codec.h"
#endif
#include "solar_os_storage.h"

#define AUDIO_FRAME_CHUNK 256U
#define AUDIO_LEVEL_BUFFER_SAMPLES 512U
#define AUDIO_LOOPBACK_BUFFER_BYTES 2048U
#define AUDIO_TONE_AMPLITUDE 12000
#define AUDIO_TONE_MAX_CHANNELS 2U
#define AUDIO_WAV_HEADER_BYTES 44U
#define AUDIO_WAV_BUFFER_BYTES 4096U
#define AUDIO_WAV_PCM_FORMAT 1U
#define AUDIO_TONE_WORKER_STACK 8192U
#define AUDIO_TONE_WORKER_PRIORITY (tskIDLE_PRIORITY + 1U)
#define AUDIO_TONE_CANCEL_POLL_MS 10U
/* Allow amplifier/codec startup before the first audible sample. The tail
 * exceeds the built-in sinks' DMA/producer buffering, so short tones reach
 * the speaker before stream close disables its clocks and amplifier. */
#define AUDIO_TONE_SETTLE_MS 120U
#define AUDIO_TONE_DRAIN_MS 200U
#define AUDIO_GLOBAL_DEFAULT_VOLUME 50U
#if SOLAR_OS_AUDIO_BACKEND_PACKAGE
#define SOLAR_OS_AUDIO_BACKEND_DEFAULT_CHANNELS 2U
typedef solar_os_audio_backend_status_t solar_os_board_audio_status_t;
#define solar_os_board_audio_init solar_os_audio_backend_init
#define solar_os_board_audio_deinit solar_os_audio_backend_deinit
#define solar_os_board_audio_set_volume solar_os_audio_backend_set_volume
#define solar_os_board_audio_set_mic_gain solar_os_audio_backend_set_mic_gain
#define solar_os_board_audio_write solar_os_audio_backend_write
#define solar_os_board_audio_read solar_os_audio_backend_read
#define solar_os_board_audio_get_status solar_os_audio_backend_get_status
#endif
#if SOLAR_OS_PACKAGE_SERVICE_AUDIO_CODECS
#define AUDIO_MP3_INPUT_BUFFER_BYTES 16384U
#define AUDIO_MP3_PROBE_SCAN_BYTES 65536U
#define AUDIO_MP3_OUTPUT_SAMPLES_MAX (AUDIO_WAV_BUFFER_BYTES / sizeof(int16_t))
#endif

static const char *TAG = "solar_os_audio";

typedef struct {
    bool registered;
    bool changing;
    size_t volume_calls;
    solar_os_audio_device_info_t info;
    solar_os_parameter_registration_t controls;
    esp_err_t (*set_volume)(void *user, uint8_t volume);
    void *user;
} audio_device_entry_t;

static audio_device_entry_t audio_devices[SOLAR_OS_AUDIO_DEVICE_MAX];
static portMUX_TYPE audio_devices_lock = portMUX_INITIALIZER_UNLOCKED;
static char audio_default_output[SOLAR_OS_AUDIO_DEVICE_ID_MAX];
static atomic_uchar audio_global_volume = AUDIO_GLOBAL_DEFAULT_VOLUME;
static bool audio_mixer_changing;
static uint8_t audio_mute_restore_volume = AUDIO_GLOBAL_DEFAULT_VOLUME;

static bool audio_volume_arg_valid(uint8_t volume)
{
    return volume <= 100U || volume == SOLAR_OS_AUDIO_VOLUME_GLOBAL;
}

typedef struct {
    uint32_t id;
    size_t step_count;
    uint8_t volume;
    bool drop_if_busy;
    solar_os_audio_tone_step_t steps[SOLAR_OS_AUDIO_TONE_SEQUENCE_MAX_STEPS];
} audio_tone_queue_entry_t;

typedef struct {
    SemaphoreHandle_t mutex;
    TaskHandle_t task;
    audio_tone_queue_entry_t entries[SOLAR_OS_AUDIO_TONE_QUEUE_CAPACITY];
    size_t count;
    uint32_t next_id;
    uint32_t current_id;
    atomic_bool cancel_current;
    bool playing;
    uint32_t completed;
    uint32_t cancelled;
    uint32_t dropped;
    uint32_t failed;
} audio_tone_queue_t;

static audio_tone_queue_t audio_tones;
static SemaphoreHandle_t audio_operation_mutex;
static StaticSemaphore_t audio_operation_mutex_storage;
static StaticSemaphore_t audio_tone_mutex_storage;
static portMUX_TYPE audio_mutex_init_lock = portMUX_INITIALIZER_UNLOCKED;

#if SOLAR_OS_AUDIO_BACKEND_PACKAGE
struct solar_os_audio_stream {
    TaskHandle_t task;
    bool active;
    char owner[SOLAR_OS_AUDIO_STREAM_OWNER_MAX];
};

static struct solar_os_audio_stream audio_output_stream;

struct solar_os_audio_input_stream {
    TaskHandle_t task;
    bool active;
    char owner[SOLAR_OS_AUDIO_STREAM_OWNER_MAX];
};

static struct solar_os_audio_input_stream audio_input_stream;

static void audio_board_deinit_if_unused(void)
{
    if (!audio_output_stream.active && !audio_input_stream.active) {
        solar_os_board_audio_deinit();
    }
}

#endif

static uint8_t audio_resolve_playback_volume(uint8_t volume)
{
    return volume == SOLAR_OS_AUDIO_VOLUME_GLOBAL ? audio_global_volume : volume;
}

static uint8_t clamp_percent_u32(uint32_t value)
{
    return value > 100U ? 100U : (uint8_t)value;
}

static esp_err_t audio_ensure_mutexes(void)
{
    portENTER_CRITICAL(&audio_mutex_init_lock);
    if (audio_operation_mutex == NULL) {
        audio_operation_mutex = xSemaphoreCreateRecursiveMutexStatic(
            &audio_operation_mutex_storage);
    }
    if (audio_tones.mutex == NULL) {
        audio_tones.mutex = xSemaphoreCreateMutexStatic(&audio_tone_mutex_storage);
        audio_tones.next_id = 1U;
    }
    const bool ready = audio_operation_mutex != NULL && audio_tones.mutex != NULL;
    portEXIT_CRITICAL(&audio_mutex_init_lock);
    return ready ? ESP_OK : ESP_ERR_NO_MEM;
}

static esp_err_t audio_operation_take(TickType_t wait)
{
    const esp_err_t err = audio_ensure_mutexes();
    if (err != ESP_OK) {
        return err;
    }
    return xSemaphoreTakeRecursive(audio_operation_mutex, wait) == pdTRUE ?
        ESP_OK : ESP_ERR_INVALID_STATE;
}

static void audio_operation_give(void)
{
    if (audio_operation_mutex != NULL) {
        (void)xSemaphoreGiveRecursive(audio_operation_mutex);
    }
}

#if SOLAR_OS_AUDIO_BACKEND_PACKAGE
static TickType_t audio_timeout_ticks(uint32_t timeout_ms)
{
    if (timeout_ms == UINT32_MAX) {
        return portMAX_DELAY;
    }
    TickType_t ticks = pdMS_TO_TICKS(timeout_ms);
    if (timeout_ms > 0 && ticks == 0) {
        ticks = 1;
    }
    return ticks;
}
#endif

static void audio_tone_lock(void)
{
    (void)xSemaphoreTake(audio_tones.mutex, portMAX_DELAY);
}

static void audio_tone_unlock(void)
{
    (void)xSemaphoreGive(audio_tones.mutex);
}

static void audio_tone_cancel_all(void);

static uint32_t audio_abs_i16(int16_t value)
{
    return value < 0 ? (uint32_t)(-(int32_t)value) : (uint32_t)value;
}

static uint16_t audio_get_u16le(const uint8_t *data)
{
    return (uint16_t)data[0] | ((uint16_t)data[1] << 8);
}

static uint32_t audio_get_u32le(const uint8_t *data)
{
    return (uint32_t)data[0] |
        ((uint32_t)data[1] << 8) |
        ((uint32_t)data[2] << 16) |
        ((uint32_t)data[3] << 24);
}

static void audio_put_u16le(uint8_t *data, uint16_t value)
{
    data[0] = (uint8_t)(value & 0xffU);
    data[1] = (uint8_t)(value >> 8);
}

static void audio_put_u32le(uint8_t *data, uint32_t value)
{
    data[0] = (uint8_t)(value & 0xffU);
    data[1] = (uint8_t)((value >> 8) & 0xffU);
    data[2] = (uint8_t)((value >> 16) & 0xffU);
    data[3] = (uint8_t)((value >> 24) & 0xffU);
}

static void audio_wav_build_header(uint8_t header[AUDIO_WAV_HEADER_BYTES],
                                   const solar_os_audio_wav_info_t *info)
{
    memset(header, 0, AUDIO_WAV_HEADER_BYTES);
    memcpy(&header[0], "RIFF", 4);
    audio_put_u32le(&header[4], info->data_bytes + 36U);
    memcpy(&header[8], "WAVE", 4);
    memcpy(&header[12], "fmt ", 4);
    audio_put_u32le(&header[16], 16U);
    audio_put_u16le(&header[20], AUDIO_WAV_PCM_FORMAT);
    audio_put_u16le(&header[22], info->channels);
    audio_put_u32le(&header[24], info->sample_rate);
    audio_put_u32le(&header[28],
                    info->sample_rate * info->channels * ((uint32_t)info->bits_per_sample / 8U));
    audio_put_u16le(&header[32], info->block_align);
    audio_put_u16le(&header[34], info->bits_per_sample);
    memcpy(&header[36], "data", 4);
    audio_put_u32le(&header[40], info->data_bytes);
}

static bool audio_wav_should_cancel(const solar_os_audio_wav_options_t *options)
{
    return options != NULL &&
        options->should_cancel != NULL &&
        options->should_cancel(options->user);
}

static bool audio_wav_should_pause(const solar_os_audio_wav_options_t *options)
{
    return options != NULL &&
        options->should_pause != NULL &&
        options->should_pause(options->user);
}

static bool audio_wav_should_monitor(
    const solar_os_audio_wav_options_t *options)
{
    if (options == NULL) {
        return false;
    }
    return options->should_monitor != NULL ?
        options->should_monitor(options->user) : options->monitor;
}

static uint32_t audio_wav_progress_interval_ms(const solar_os_audio_wav_options_t *options)
{
    if (options == NULL || options->progress_interval_ms == 0) {
        return SOLAR_OS_AUDIO_WAV_DEFAULT_PROGRESS_MS;
    }
    return options->progress_interval_ms;
}

static void audio_wav_report_progress(const solar_os_audio_wav_options_t *options,
                                      const solar_os_audio_wav_info_t *info,
                                      bool done,
                                      bool cancelled)
{
    if (options == NULL || options->progress == NULL || info == NULL) {
        return;
    }

    solar_os_audio_wav_progress_t progress = {
        .info = *info,
        .done = done,
        .cancelled = cancelled,
    };
    options->progress(&progress, options->user);
}

static esp_err_t audio_wav_write_exact(FILE *file, const void *data, size_t len)
{
    if (file == NULL || data == NULL) {
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }

    return fwrite(data, 1, len, file) == len ? ESP_OK : ESP_FAIL;
}

static esp_err_t audio_wav_read_exact(FILE *file, void *data, size_t len)
{
    if (file == NULL || data == NULL) {
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }

    return fread(data, 1, len, file) == len ? ESP_OK : ESP_FAIL;
}

static esp_err_t audio_wav_read_info_from_file(FILE *file,
                                               solar_os_audio_wav_info_t *info,
                                               long *data_offset)
{
    uint8_t header[12];
    bool have_fmt = false;
    bool have_data = false;
    long found_data_offset = 0;
    uint32_t found_data_bytes = 0;

    if (file == NULL || info == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(info, 0, sizeof(*info));
    if (audio_wav_read_exact(file, header, sizeof(header)) != ESP_OK ||
        memcmp(&header[0], "RIFF", 4) != 0 ||
        memcmp(&header[8], "WAVE", 4) != 0) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    while (!feof(file)) {
        uint8_t chunk[8];
        if (fread(chunk, 1, sizeof(chunk), file) != sizeof(chunk)) {
            break;
        }

        const uint32_t chunk_size = audio_get_u32le(&chunk[4]);
        const long chunk_data_offset = ftell(file);
        if (chunk_data_offset < 0) {
            return ESP_FAIL;
        }

        if (memcmp(&chunk[0], "fmt ", 4) == 0) {
            uint8_t fmt[16];
            if (chunk_size < sizeof(fmt) ||
                audio_wav_read_exact(file, fmt, sizeof(fmt)) != ESP_OK) {
                return ESP_ERR_INVALID_RESPONSE;
            }

            const uint16_t format = audio_get_u16le(&fmt[0]);
            info->channels = (uint8_t)audio_get_u16le(&fmt[2]);
            info->sample_rate = audio_get_u32le(&fmt[4]);
            info->block_align = audio_get_u16le(&fmt[12]);
            info->bits_per_sample = (uint8_t)audio_get_u16le(&fmt[14]);
            if (format != AUDIO_WAV_PCM_FORMAT ||
                info->channels == 0 ||
                info->sample_rate == 0 ||
                info->block_align == 0 ||
                info->bits_per_sample == 0) {
                return ESP_ERR_NOT_SUPPORTED;
            }

            const long remaining = (long)chunk_size - (long)sizeof(fmt);
            if (remaining > 0 && fseek(file, remaining, SEEK_CUR) != 0) {
                return ESP_FAIL;
            }
            have_fmt = true;
        } else if (memcmp(&chunk[0], "data", 4) == 0) {
            found_data_offset = chunk_data_offset;
            found_data_bytes = chunk_size;
            have_data = true;
            if (fseek(file, chunk_size + (chunk_size & 1U), SEEK_CUR) != 0) {
                return ESP_FAIL;
            }
        } else if (fseek(file, chunk_size + (chunk_size & 1U), SEEK_CUR) != 0) {
            return ESP_FAIL;
        }

        if (have_fmt && have_data) {
            info->data_bytes = found_data_bytes;
            if (info->block_align != 0 && info->sample_rate != 0) {
                const uint32_t frames = info->data_bytes / info->block_align;
                info->duration_ms = (uint32_t)(((uint64_t)frames * 1000U) / info->sample_rate);
            }
            if (data_offset != NULL) {
                *data_offset = found_data_offset;
            }
            return ESP_OK;
        }
    }

    return ESP_ERR_INVALID_RESPONSE;
}

esp_err_t solar_os_audio_wav_open_read(const char *path, FILE **file,
                                      solar_os_audio_wav_info_t *info)
{
    if (!path || !file || !info) return ESP_ERR_INVALID_ARG;
    *file = NULL;
    FILE *source = fopen(path, "rb");
    if (!source) return ESP_ERR_NOT_FOUND;
    long offset = 0;
    esp_err_t error = audio_wav_read_info_from_file(source, info, &offset);
    if (!error && fseek(source, offset, SEEK_SET) != 0) error = ESP_FAIL;
    if (error) fclose(source);
    else *file = source;
    return error;
}

#if SOLAR_OS_PACKAGE_SERVICE_AUDIO_CODECS
static void *audio_heap_alloc(size_t size)
{
    return solar_os_memory_alloc(size,
                                 SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
                                 "audio.file");
}

static void audio_log_heap_nomem(const char *where, size_t bytes)
{
    SOLAR_OS_LOGW(TAG,
                  "%s alloc %u failed: internal free=%u largest=%u psram free=%u largest=%u",
                  where != NULL ? where : "audio",
                  (unsigned)bytes,
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
}

static uint32_t audio_mp3_synchsafe_u32(const uint8_t data[4])
{
    return ((uint32_t)(data[0] & 0x7fU) << 21) |
        ((uint32_t)(data[1] & 0x7fU) << 14) |
        ((uint32_t)(data[2] & 0x7fU) << 7) |
        (uint32_t)(data[3] & 0x7fU);
}

static esp_err_t audio_mp3_seek_payload(FILE *file)
{
    uint8_t header[10];

    if (file == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (fseek(file, 0, SEEK_SET) != 0) {
        return ESP_FAIL;
    }

    const size_t got = fread(header, 1, sizeof(header), file);
    if (got < sizeof(header)) {
        if (ferror(file)) {
            return ESP_FAIL;
        }
        return fseek(file, 0, SEEK_SET) == 0 ? ESP_OK : ESP_FAIL;
    }

    if (memcmp(header, "ID3", 3) != 0) {
        return fseek(file, 0, SEEK_SET) == 0 ? ESP_OK : ESP_FAIL;
    }

    uint32_t tag_bytes = audio_mp3_synchsafe_u32(&header[6]) + sizeof(header);
    if ((header[5] & 0x10U) != 0) {
        tag_bytes += 10U;
    }
    return fseek(file, (long)tag_bytes, SEEK_SET) == 0 ? ESP_OK : ESP_FAIL;
}

static esp_err_t audio_mp3_fill_input(FILE *file,
                                      uint8_t *input,
                                      size_t *input_len,
                                      bool *eof)
{
    if (file == NULL || input == NULL || input_len == NULL || eof == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (*eof || *input_len >= AUDIO_MP3_INPUT_BUFFER_BYTES) {
        return ESP_OK;
    }

    const size_t wanted = AUDIO_MP3_INPUT_BUFFER_BYTES - *input_len;
    const size_t got = fread(input + *input_len, 1, wanted, file);
    *input_len += got;
    if (got < wanted) {
        if (ferror(file)) {
            return ESP_FAIL;
        }
        *eof = true;
    }
    return ESP_OK;
}

static void audio_mp3_consume_input(uint8_t *input, size_t *input_len, size_t consumed)
{
    if (input == NULL || input_len == NULL || consumed == 0) {
        return;
    }
    if (consumed >= *input_len) {
        *input_len = 0;
        return;
    }
    memmove(input, input + consumed, *input_len - consumed);
    *input_len -= consumed;
}

static void audio_mp3_fill_output_info(
    solar_os_audio_wav_info_t *info,
    const solar_os_stream_audio_format_t *format,
    uint32_t data_bytes)
{
    memset(info, 0, sizeof(*info));
    info->sample_rate = format->sample_rate;
    info->channels = format->channels;
    info->bits_per_sample = format->bits_per_sample;
    info->block_align = (uint16_t)(format->channels * sizeof(int16_t));
    info->data_bytes = data_bytes;
}

static esp_err_t audio_mp3_playback_flush(solar_os_audio_player_t *player,
                                          const solar_os_stream_audio_format_t *format,
                                          int16_t *playback,
                                          size_t *playback_samples,
                                          bool pad_tail)
{
    if (player == NULL || format == NULL || playback == NULL ||
        playback_samples == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (*playback_samples == 0) {
        return ESP_OK;
    }

    if (pad_tail) {
        const size_t frames_per_block = format->frames_per_block != 0U ?
            format->frames_per_block : AUDIO_FRAME_CHUNK;
        const size_t quantum = frames_per_block * format->channels;
        size_t padded = ((*playback_samples + quantum - 1U) / quantum) * quantum;
        if (padded > AUDIO_MP3_OUTPUT_SAMPLES_MAX) {
            padded = AUDIO_MP3_OUTPUT_SAMPLES_MAX;
        }
        while (*playback_samples < padded) {
            playback[(*playback_samples)++] = 0;
        }
    }

    const size_t bytes = *playback_samples * sizeof(playback[0]);
    const esp_err_t ret = solar_os_audio_player_write(
        player, playback, bytes, NULL);
    if (ret == ESP_OK) {
        *playback_samples = 0;
    }
    return ret;
}

static esp_err_t audio_mp3_playback_append(solar_os_audio_player_t *player,
                                           const solar_os_stream_audio_format_t *format,
                                           int16_t *playback,
                                           size_t *playback_samples,
                                           const int16_t *samples,
                                           size_t sample_count)
{
    if (player == NULL || format == NULL || playback == NULL ||
        playback_samples == NULL || samples == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    while (sample_count > 0) {
        if (*playback_samples >= AUDIO_MP3_OUTPUT_SAMPLES_MAX) {
            const esp_err_t ret = audio_mp3_playback_flush(
                player, format, playback, playback_samples, false);
            if (ret != ESP_OK) {
                return ret;
            }
        }

        size_t space = AUDIO_MP3_OUTPUT_SAMPLES_MAX - *playback_samples;
        size_t chunk = sample_count < space ? sample_count : space;
        memcpy(playback + *playback_samples, samples, chunk * sizeof(samples[0]));
        *playback_samples += chunk;
        samples += chunk;
        sample_count -= chunk;

        if (*playback_samples >= AUDIO_MP3_OUTPUT_SAMPLES_MAX) {
            const esp_err_t ret = audio_mp3_playback_flush(
                player, format, playback, playback_samples, false);
            if (ret != ESP_OK) {
                return ret;
            }
        }
    }

    return ESP_OK;
}

static esp_err_t audio_mp3_probe_from_file(FILE *file, solar_os_audio_wav_info_t *info)
{
    esp_err_t ret = audio_mp3_seek_payload(file);
    if (ret != ESP_OK) {
        return ret;
    }

    uint8_t buffer[515];
    size_t scanned = 0;
    size_t carry = 0;

    while (scanned < AUDIO_MP3_PROBE_SCAN_BYTES) {
        const size_t remaining = AUDIO_MP3_PROBE_SCAN_BYTES - scanned;
        const size_t capacity = sizeof(buffer) - carry;
        const size_t wanted = remaining > capacity ? capacity : remaining;
        const size_t got = fread(buffer + carry, 1, wanted, file);
        if (got == 0) {
            if (ferror(file)) {
                return ESP_FAIL;
            }
            break;
        }

        const size_t available = carry + got;
        solar_os_stream_audio_format_t format;
        if (solar_os_audio_mp3_probe(buffer, available, &format) == ESP_OK) {
            memset(info, 0, sizeof(*info));
            info->sample_rate = format.sample_rate;
            info->channels = format.channels;
            info->bits_per_sample = format.bits_per_sample;
            info->block_align = (uint16_t)(format.channels * sizeof(int16_t));
            return ESP_OK;
        }
        scanned += got;
        carry = available < 3U ? available : 3U;
        memmove(buffer, buffer + available - carry, carry);
    }

    return ESP_ERR_INVALID_RESPONSE;
}
#endif

static bool audio_device_id_valid(const char *id)
{
    return id != NULL && id[0] != '\0' &&
        strnlen(id, SOLAR_OS_AUDIO_DEVICE_ID_MAX) < SOLAR_OS_AUDIO_DEVICE_ID_MAX;
}

esp_err_t solar_os_audio_register_device(const solar_os_audio_device_info_t *device)
{
    return solar_os_audio_register_device_ex(device, NULL, NULL);
}

static esp_err_t audio_register_input_controls(audio_device_entry_t *entry,
    const solar_os_audio_device_ops_t *ops)
{
    if (!(entry->info.capabilities & SOLAR_OS_AUDIO_DEVICE_CAP_INPUT_GAIN)) {
        return ESP_OK;
    }
    if (!ops) return ESP_ERR_INVALID_ARG;
    char owner[SOLAR_OS_PARAMETER_OWNER_MAX];
    esp_err_t err = solar_os_parameter_resource_path("audio", entry->info.id, NULL,
                                                     owner, sizeof(owner));
    if (err != ESP_OK) return err;
    const solar_os_parameter_definition_t definition = {
        .name = "input-gain",
        .label = "Input gain",
        .unit = "dB",
        .minimum = entry->info.input_gain_min_db,
        .maximum = entry->info.input_gain_max_db,
        .step = entry->info.input_gain_step_db,
        .curve = SOLAR_OS_PARAMETER_CURVE_LINEAR,
        .get = ops->get_input_gain,
        .set = ops->set_input_gain,
        .user = entry->user,
    };
    return solar_os_parameters_register(owner, &definition, 1, &entry->controls);
}

esp_err_t solar_os_audio_register_device_ex(
    const solar_os_audio_device_info_t *device,
    const solar_os_audio_device_ops_t *ops,
    void *user)
{
    if (device == NULL || !audio_device_id_valid(device->id) ||
        device->name[0] == '\0' || device->provider[0] == '\0' ||
        device->capabilities == 0U || device->native_format.sample_rate == 0U ||
        device->native_format.channels == 0U ||
        device->native_format.bits_per_sample == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    portENTER_CRITICAL(&audio_devices_lock);
    audio_device_entry_t *free_entry = NULL;
    for (size_t i = 0; i < SOLAR_OS_AUDIO_DEVICE_MAX; i++) {
        if ((audio_devices[i].registered || audio_devices[i].changing) &&
            strcmp(audio_devices[i].info.id, device->id) == 0) {
            portEXIT_CRITICAL(&audio_devices_lock);
            return ESP_ERR_INVALID_STATE;
        }
        if (!audio_devices[i].registered && !audio_devices[i].changing && free_entry == NULL) {
            free_entry = &audio_devices[i];
        }
    }
    if (free_entry == NULL) {
        portEXIT_CRITICAL(&audio_devices_lock);
        return ESP_ERR_NO_MEM;
    }
    memset(free_entry, 0, sizeof(*free_entry));
    free_entry->changing = true;
    free_entry->info = *device;
    if (ops != NULL) {
        free_entry->set_volume = ops->set_volume;
    }
    free_entry->user = user;
    free_entry->info.id[sizeof(free_entry->info.id) - 1U] = '\0';
    free_entry->info.name[sizeof(free_entry->info.name) - 1U] = '\0';
    free_entry->info.provider[sizeof(free_entry->info.provider) - 1U] = '\0';
    free_entry->info.capture_stream[sizeof(free_entry->info.capture_stream) - 1U] = '\0';
    free_entry->info.playback_stream[sizeof(free_entry->info.playback_stream) - 1U] = '\0';
    portEXIT_CRITICAL(&audio_devices_lock);
    const esp_err_t err = audio_register_input_controls(free_entry, ops);
    portENTER_CRITICAL(&audio_devices_lock);
    if (err == ESP_OK) {
        free_entry->registered = true;
        free_entry->changing = false;
    } else {
        memset(free_entry, 0, sizeof(*free_entry));
    }
    portEXIT_CRITICAL(&audio_devices_lock);
    return err;
}

static esp_err_t audio_unregister_device(const char *id, const void *owner)
{
    if (!audio_device_id_valid(id)) {
        return ESP_ERR_INVALID_ARG;
    }
    solar_os_stream_info_t stream;
    portENTER_CRITICAL(&audio_devices_lock);
    for (size_t i = 0; i < SOLAR_OS_AUDIO_DEVICE_MAX; i++) {
        if (!audio_devices[i].registered ||
            strcmp(audio_devices[i].info.id, id) != 0 ||
            (owner && audio_devices[i].user != owner)) {
            continue;
        }
        audio_device_entry_t *entry = &audio_devices[i];
        if (entry->changing || entry->volume_calls != 0U) {
            portEXIT_CRITICAL(&audio_devices_lock);
            return ESP_ERR_INVALID_STATE;
        }
        entry->changing = true;
        portEXIT_CRITICAL(&audio_devices_lock);
        esp_err_t err = ESP_OK;
        if ((entry->info.capture_stream[0] != '\0' &&
             solar_os_stream_get_info(entry->info.capture_stream, &stream) == ESP_OK &&
             stream.active_handles != 0U) ||
            (entry->info.playback_stream[0] != '\0' &&
             solar_os_stream_get_info(entry->info.playback_stream, &stream) == ESP_OK &&
             stream.active_handles != 0U)) {
            err = ESP_ERR_INVALID_STATE;
        } else if (entry->controls.token != 0U) {
            err = solar_os_parameters_unregister(&entry->controls);
            /* A missing child token does not retire this device entry. */
            if (err == ESP_ERR_NOT_FOUND) err = ESP_FAIL;
        }
        portENTER_CRITICAL(&audio_devices_lock);
        if (err != ESP_OK) {
            entry->changing = false;
            portEXIT_CRITICAL(&audio_devices_lock);
            return err;
        }
        if (strcmp(audio_default_output, id) == 0) {
            audio_default_output[0] = '\0';
        }
        memset(entry, 0, sizeof(*entry));
        portEXIT_CRITICAL(&audio_devices_lock);
        return ESP_OK;
    }
    portEXIT_CRITICAL(&audio_devices_lock);
    return ESP_ERR_NOT_FOUND;
}

esp_err_t solar_os_audio_unregister_device(const char *id)
{
    return audio_unregister_device(id, NULL);
}

esp_err_t solar_os_audio_unregister_device_owned(const char *id, const void *owner)
{
    return owner ? audio_unregister_device(id, owner) : ESP_ERR_INVALID_ARG;
}

size_t solar_os_audio_device_count(void)
{
    size_t count = 0U;
    portENTER_CRITICAL(&audio_devices_lock);
    for (size_t i = 0; i < SOLAR_OS_AUDIO_DEVICE_MAX; i++) {
        if (audio_devices[i].registered) {
            count++;
        }
    }
    portEXIT_CRITICAL(&audio_devices_lock);
    return count;
}

bool solar_os_audio_device_get(size_t index, solar_os_audio_device_info_t *device)
{
    if (device == NULL) {
        return false;
    }
    size_t current = 0U;
    portENTER_CRITICAL(&audio_devices_lock);
    for (size_t i = 0; i < SOLAR_OS_AUDIO_DEVICE_MAX; i++) {
        if (!audio_devices[i].registered) {
            continue;
        }
        if (current++ == index) {
            *device = audio_devices[i].info;
            portEXIT_CRITICAL(&audio_devices_lock);
            return true;
        }
    }
    portEXIT_CRITICAL(&audio_devices_lock);
    return false;
}

esp_err_t solar_os_audio_device_get_info(const char *id,
                                         solar_os_audio_device_info_t *device)
{
    if (!audio_device_id_valid(id) || device == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    portENTER_CRITICAL(&audio_devices_lock);
    for (size_t i = 0; i < SOLAR_OS_AUDIO_DEVICE_MAX; i++) {
        if (audio_devices[i].registered &&
            strcmp(audio_devices[i].info.id, id) == 0) {
            *device = audio_devices[i].info;
            portEXIT_CRITICAL(&audio_devices_lock);
            return ESP_OK;
        }
    }
    portEXIT_CRITICAL(&audio_devices_lock);
    return ESP_ERR_NOT_FOUND;
}

bool solar_os_audio_output_available(void)
{
    bool available = false;
    portENTER_CRITICAL(&audio_devices_lock);
    for (size_t i = 0; i < SOLAR_OS_AUDIO_DEVICE_MAX; i++) {
        if (audio_devices[i].registered &&
            (audio_devices[i].info.capabilities &
             SOLAR_OS_AUDIO_DEVICE_CAP_OUTPUT) != 0U &&
            audio_devices[i].info.playback_stream[0] != '\0') {
            available = true;
            break;
        }
    }
    portEXIT_CRITICAL(&audio_devices_lock);
    return available;
}

static bool audio_get_available_output(solar_os_audio_device_info_t *device)
{
    if (device == NULL) {
        return false;
    }

    char preferred_id[SOLAR_OS_AUDIO_DEVICE_ID_MAX];
    if (solar_os_audio_get_default_output(preferred_id, sizeof(preferred_id)) &&
        solar_os_audio_device_get_info(preferred_id, device) == ESP_OK &&
        (device->capabilities & SOLAR_OS_AUDIO_DEVICE_CAP_OUTPUT) != 0U &&
        device->playback_stream[0] != '\0') {
        return true;
    }

    for (size_t index = 0; index < solar_os_audio_device_count(); index++) {
        if (solar_os_audio_device_get(index, device) &&
            (device->capabilities & SOLAR_OS_AUDIO_DEVICE_CAP_OUTPUT) != 0U &&
            device->playback_stream[0] != '\0') {
            return true;
        }
    }
    return false;
}

static bool audio_mixer_enter(void)
{
    portENTER_CRITICAL(&audio_devices_lock);
    const bool available = !audio_mixer_changing;
    if (available) audio_mixer_changing = true;
    portEXIT_CRITICAL(&audio_devices_lock);
    return available;
}

static void audio_mixer_leave(void)
{
    portENTER_CRITICAL(&audio_devices_lock);
    audio_mixer_changing = false;
    portEXIT_CRITICAL(&audio_devices_lock);
}

static esp_err_t audio_mixer_select_output(const char *id)
{
    portENTER_CRITICAL(&audio_devices_lock);
    if (!id || !*id) {
        audio_default_output[0] = '\0';
        portEXIT_CRITICAL(&audio_devices_lock);
        return ESP_OK;
    }

    audio_device_entry_t *entry = NULL;
    for (size_t i = 0; i < SOLAR_OS_AUDIO_DEVICE_MAX; i++) {
        if (audio_devices[i].registered && strcmp(audio_devices[i].info.id, id) == 0) {
            entry = &audio_devices[i];
            break;
        }
    }
    if (!entry || entry->changing) {
        const esp_err_t error = entry ? ESP_ERR_INVALID_STATE : ESP_ERR_NOT_FOUND;
        portEXIT_CRITICAL(&audio_devices_lock);
        return error;
    }
    if (!(entry->info.capabilities & SOLAR_OS_AUDIO_DEVICE_CAP_OUTPUT) ||
        !entry->info.playback_stream[0] ||
        ((entry->info.capabilities & SOLAR_OS_AUDIO_DEVICE_CAP_VOLUME) && !entry->set_volume)) {
        portEXIT_CRITICAL(&audio_devices_lock);
        return ESP_ERR_NOT_SUPPORTED;
    }

    /* Keep the selected device alive until the new routing state is visible. */
    entry->volume_calls++;
    const bool adjust_volume = (entry->info.capabilities & SOLAR_OS_AUDIO_DEVICE_CAP_VOLUME) != 0;
    portEXIT_CRITICAL(&audio_devices_lock);
    const esp_err_t error = adjust_volume ? entry->set_volume(entry->user, audio_global_volume) : ESP_OK;
    portENTER_CRITICAL(&audio_devices_lock);
    if (error == ESP_OK) strlcpy(audio_default_output, entry->info.id, sizeof(audio_default_output));
    entry->volume_calls--;
    portEXIT_CRITICAL(&audio_devices_lock);
    return error;
}

esp_err_t solar_os_audio_set_default_output(const char *id)
{
    if (id && *id && !audio_device_id_valid(id)) return ESP_ERR_INVALID_ARG;
    if (!audio_mixer_enter()) return ESP_ERR_INVALID_STATE;
    const esp_err_t error = audio_mixer_select_output(id);
    audio_mixer_leave();
    return error;
}

bool solar_os_audio_get_default_output(char *id, size_t id_len)
{
    if (id == NULL || id_len == 0U) {
        return false;
    }
    portENTER_CRITICAL(&audio_devices_lock);
    strlcpy(id, audio_default_output, id_len);
    const bool selected = audio_default_output[0] != '\0';
    portEXIT_CRITICAL(&audio_devices_lock);
    return selected;
}

static esp_err_t audio_set_selected_output_volume(uint8_t volume)
{
    char preferred_id[SOLAR_OS_AUDIO_DEVICE_ID_MAX];
    if (solar_os_audio_get_default_output(preferred_id, sizeof(preferred_id))) {
        solar_os_audio_device_info_t preferred;
        if (solar_os_audio_device_get_info(preferred_id, &preferred) == ESP_OK &&
            (preferred.capabilities & SOLAR_OS_AUDIO_DEVICE_CAP_OUTPUT) != 0U &&
            preferred.playback_stream[0] != '\0') {
            return (preferred.capabilities & SOLAR_OS_AUDIO_DEVICE_CAP_VOLUME) != 0U ?
                solar_os_audio_set_device_volume(preferred.id, volume) :
                ESP_ERR_NOT_SUPPORTED;
        }
    }

    for (size_t index = 0; index < solar_os_audio_device_count(); index++) {
        solar_os_audio_device_info_t candidate;
        if (!solar_os_audio_device_get(index, &candidate) ||
            (candidate.capabilities & SOLAR_OS_AUDIO_DEVICE_CAP_OUTPUT) == 0U ||
            candidate.playback_stream[0] == '\0') {
            continue;
        }
        return (candidate.capabilities & SOLAR_OS_AUDIO_DEVICE_CAP_VOLUME) != 0U ?
            solar_os_audio_set_device_volume(candidate.id, volume) :
            ESP_ERR_NOT_SUPPORTED;
    }
    return ESP_ERR_NOT_SUPPORTED;
}

uint8_t solar_os_audio_global_volume(void)
{
    return audio_global_volume;
}

static esp_err_t audio_apply_global_volume(uint8_t volume)
{
    const esp_err_t error = audio_set_selected_output_volume(volume);
    if (error == ESP_OK) {
        audio_global_volume = volume;
        if (volume) audio_mute_restore_volume = volume;
    }
    return error;
}

esp_err_t solar_os_audio_set_volume(uint8_t volume)
{
    if (volume > 100U) return ESP_ERR_INVALID_ARG;
    if (!audio_mixer_enter()) return ESP_ERR_INVALID_STATE;
    const esp_err_t error = audio_apply_global_volume(volume);
    audio_mixer_leave();
    return error;
}

esp_err_t solar_os_audio_toggle_mute(uint8_t *volume_after)
{
    if (!audio_mixer_enter()) {
        if (volume_after) *volume_after = audio_global_volume;
        return ESP_ERR_INVALID_STATE;
    }
    const uint8_t target = audio_global_volume ? 0U : audio_mute_restore_volume;
    const esp_err_t error = audio_apply_global_volume(target);
    if (volume_after) *volume_after = audio_global_volume;
    audio_mixer_leave();
    return error;
}

static esp_err_t audio_write_boosted(
    solar_os_stream_write_fn write, void *user, solar_os_stream_handle_t *handle,
    const void *data, size_t len, uint32_t timeout_ms, size_t *written)
{
    void *boosted = solar_os_memory_alloc(len, SOLAR_OS_MEMORY_TRANSIENT, "audio.boost");
    if (boosted == NULL) {
        return ESP_ERR_NO_MEM;
    }
    solar_os_audio_s16_boost(data, boosted, len / sizeof(int16_t));
    const esp_err_t err = write(user, handle, boosted, len, timeout_ms, written);
    solar_os_memory_free(boosted);
    return err;
}

void solar_os_audio_set_boost(bool enabled)
{
    solar_os_stream_set_audio_write_filter(enabled ? audio_write_boosted : NULL);
}

bool solar_os_audio_boost_enabled(void)
{
    return solar_os_stream_get_audio_write_filter() == audio_write_boosted;
}

static esp_err_t audio_open_candidate(
    const solar_os_audio_device_info_t *candidate,
    solar_os_stream_direction_t direction,
    const char *owner,
    const solar_os_stream_open_options_t *requested,
    solar_os_stream_handle_t *stream,
    solar_os_audio_device_info_t *device)
{
    const uint32_t required_capability =
        direction == SOLAR_OS_STREAM_DIRECTION_SOURCE ?
        SOLAR_OS_AUDIO_DEVICE_CAP_INPUT : SOLAR_OS_AUDIO_DEVICE_CAP_OUTPUT;
    if (candidate == NULL ||
        (candidate->capabilities & required_capability) == 0U) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    const char *endpoint = direction == SOLAR_OS_STREAM_DIRECTION_SOURCE ?
        candidate->capture_stream : candidate->playback_stream;
    if (endpoint[0] == '\0') {
        return ESP_ERR_NOT_SUPPORTED;
    }
    esp_err_t err = solar_os_stream_open_typed(
        endpoint, owner, SOLAR_OS_STREAM_TYPE_AUDIO, requested, stream);
    if (err == ESP_OK && direction == SOLAR_OS_STREAM_DIRECTION_SINK &&
        (candidate->capabilities & SOLAR_OS_AUDIO_DEVICE_CAP_VOLUME) != 0U) {
        err = solar_os_audio_set_device_volume(candidate->id,
                                               audio_global_volume);
        if (err != ESP_OK) {
            solar_os_stream_close(stream);
        }
    }
    if (err == ESP_OK && device != NULL) {
        *device = *candidate;
    }
    return err;
}

esp_err_t solar_os_audio_open_default(
    solar_os_stream_direction_t direction,
    const char *owner,
    const solar_os_stream_open_options_t *options,
    solar_os_stream_handle_t *stream,
    solar_os_audio_device_info_t *device)
{
    if ((direction != SOLAR_OS_STREAM_DIRECTION_SOURCE &&
         direction != SOLAR_OS_STREAM_DIRECTION_SINK) ||
        owner == NULL || owner[0] == '\0' || stream == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (solar_os_stream_handle_valid(stream)) return ESP_ERR_INVALID_STATE;
    *stream = (solar_os_stream_handle_t)SOLAR_OS_STREAM_HANDLE_INIT;
    solar_os_stream_open_options_t requested = options != NULL ?
        *options : (solar_os_stream_open_options_t){0};
    requested.direction = direction;

    char preferred_id[SOLAR_OS_AUDIO_DEVICE_ID_MAX];
    if (direction == SOLAR_OS_STREAM_DIRECTION_SINK &&
        solar_os_audio_get_default_output(preferred_id, sizeof(preferred_id))) {
        solar_os_audio_device_info_t preferred;
        if (solar_os_audio_device_get_info(preferred_id, &preferred) == ESP_OK) {
            const esp_err_t err = audio_open_candidate(
                &preferred, direction, owner, &requested, stream, device);
            if (err == ESP_OK || solar_os_stream_handle_valid(stream)) {
                return err;
            }
            if (err != ESP_ERR_NOT_FOUND && err != ESP_ERR_NOT_SUPPORTED &&
                err != ESP_ERR_INVALID_STATE) {
                return err;
            }
        }
    } else {
        preferred_id[0] = '\0';
    }

    for (size_t index = 0; index < solar_os_audio_device_count(); index++) {
        solar_os_audio_device_info_t candidate;
        if (!solar_os_audio_device_get(index, &candidate) ||
            strcmp(candidate.id, preferred_id) == 0) {
            continue;
        }
        const esp_err_t err = audio_open_candidate(
            &candidate, direction, owner, &requested, stream, device);
        if (err == ESP_OK || solar_os_stream_handle_valid(stream)) {
            return err;
        }
        if (err != ESP_ERR_NOT_FOUND && err != ESP_ERR_NOT_SUPPORTED &&
            err != ESP_ERR_INVALID_STATE) {
            return err;
        }
    }
    return ESP_ERR_NOT_FOUND;
}

static bool audio_capture_args_valid(size_t frames, const int16_t *samples)
{
    return frames != 0 && frames <= SOLAR_OS_AUDIO_CAPTURE_MAX_FRAMES && samples != NULL;
}

static bool audio_capture_format_supported(const solar_os_audio_stream_format_t *format)
{
    return format->sample_format == SOLAR_OS_STREAM_AUDIO_S16_LE &&
        format->bits_per_sample == 16 && format->sample_rate != 0 &&
        format->channels != 0 && format->channels <= SOLAR_OS_AUDIO_CAPTURE_MAX_CHANNELS;
}

esp_err_t solar_os_audio_capture_frames(solar_os_stream_handle_t *stream, size_t frames,
    int16_t *samples, size_t sample_capacity)
{
    if (!stream || !audio_capture_args_valid(frames, samples)) return ESP_ERR_INVALID_ARG;
    if (stream->type != SOLAR_OS_STREAM_TYPE_AUDIO || stream->direction == SOLAR_OS_STREAM_DIRECTION_SINK)
        return ESP_ERR_NOT_SUPPORTED;
    const solar_os_audio_stream_format_t captured_format = stream->audio;
    if (!audio_capture_format_supported(&captured_format)) return ESP_ERR_NOT_SUPPORTED;

    const size_t sample_count = frames * captured_format.channels;
    if (sample_capacity < sample_count) {
        return ESP_ERR_INVALID_SIZE;
    }

    const size_t target_bytes = sample_count * sizeof(*samples);
    const size_t frame_bytes =
        captured_format.channels * sizeof(*samples);
    size_t captured_bytes = 0U;
    esp_err_t err = ESP_OK;
    while (captured_bytes < target_bytes) {
        const size_t remaining_frames =
            (target_bytes - captured_bytes) / frame_bytes;
        size_t block_frames = captured_format.frames_per_block;
        if (block_frames == 0U || block_frames > remaining_frames) {
            block_frames = remaining_frames;
        }
        const size_t read_bytes = block_frames * frame_bytes;
        size_t read_len = 0U;
        err = solar_os_stream_read(stream,
                                   (uint8_t *)samples + captured_bytes,
                                   read_bytes,
                                   UINT32_MAX,
                                   &read_len);
        if (err != ESP_OK) {
            break;
        }
        if (read_len == 0U || read_len > read_bytes ||
            (read_len % frame_bytes) != 0U) {
            err = ESP_ERR_INVALID_SIZE;
            break;
        }
        captured_bytes += read_len;
    }

    return err;
}

esp_err_t solar_os_audio_capture(const char *owner,
                                 size_t frames,
                                 int16_t *samples,
                                 size_t sample_capacity,
                                 solar_os_audio_stream_format_t *format)
{
    if (owner == NULL || owner[0] == '\0' || !audio_capture_args_valid(frames, samples) ||
        format == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(format, 0, sizeof(*format));

    const solar_os_stream_open_options_t options = {
        .direction = SOLAR_OS_STREAM_DIRECTION_SOURCE,
        .timeout_ms = 0U,
        .requested_audio = {
            .sample_format = SOLAR_OS_STREAM_AUDIO_S16_LE,
            .bits_per_sample = 16U,
        },
    };
    solar_os_stream_handle_t stream = SOLAR_OS_STREAM_HANDLE_INIT;
    esp_err_t err = solar_os_audio_open_default(
        SOLAR_OS_STREAM_DIRECTION_SOURCE, owner, &options, &stream, NULL);
    if (err != ESP_OK) {
        return err;
    }

    err = solar_os_audio_capture_frames(&stream, frames, samples, sample_capacity);
    if (err == ESP_OK) *format = stream.audio;
    solar_os_stream_close(&stream);
    return err;
}

esp_err_t solar_os_audio_set_device_volume(const char *id, uint8_t volume)
{
    if (!audio_device_id_valid(id) || volume > 100U) {
        return ESP_ERR_INVALID_ARG;
    }

    portENTER_CRITICAL(&audio_devices_lock);
    for (size_t i = 0; i < SOLAR_OS_AUDIO_DEVICE_MAX; i++) {
        if (audio_devices[i].registered &&
            strcmp(audio_devices[i].info.id, id) == 0) {
            audio_device_entry_t *entry = &audio_devices[i];
            if (!entry->set_volume || entry->changing) {
                const esp_err_t err = entry->changing ?
                    ESP_ERR_INVALID_STATE : ESP_ERR_NOT_SUPPORTED;
                portEXIT_CRITICAL(&audio_devices_lock);
                return err;
            }
            entry->volume_calls++;
            portEXIT_CRITICAL(&audio_devices_lock);
            const esp_err_t err = entry->set_volume(entry->user, volume);
            portENTER_CRITICAL(&audio_devices_lock);
            entry->volume_calls--;
            portEXIT_CRITICAL(&audio_devices_lock);
            return err;
        }
    }
    portEXIT_CRITICAL(&audio_devices_lock);
    return ESP_ERR_NOT_FOUND;
}

#if SOLAR_OS_AUDIO_BACKEND_PACKAGE
esp_err_t solar_os_audio_init(void)
{
#if !SOLAR_OS_AUDIO_BACKEND_PACKAGE
    return ESP_ERR_NOT_SUPPORTED;
#else
    esp_err_t ret = audio_operation_take(portMAX_DELAY);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = solar_os_board_audio_init();
    audio_operation_give();
    return ret;
#endif
}

void solar_os_audio_deinit(void)
{
#if SOLAR_OS_AUDIO_BACKEND_PACKAGE
    audio_tone_cancel_all();
    if (audio_operation_take(portMAX_DELAY) == ESP_OK) {
        if (!audio_output_stream.active && !audio_input_stream.active) {
            solar_os_board_audio_deinit();
        }
        audio_operation_give();
    }
#endif
}

static esp_err_t audio_apply_playback_volume(uint8_t volume)
{
#if !SOLAR_OS_AUDIO_BACKEND_PACKAGE
    (void)volume;
    return ESP_ERR_NOT_SUPPORTED;
#else
    return solar_os_board_audio_set_volume(audio_resolve_playback_volume(volume));
#endif
}

esp_err_t solar_os_audio_set_mic_gain(float gain_db)
{
#if !SOLAR_OS_AUDIO_BACKEND_PACKAGE
    (void)gain_db;
    return ESP_ERR_NOT_SUPPORTED;
#else
    solar_os_audio_backend_info_t info;
    solar_os_audio_backend_get_info(&info);
    if (!info.id || !info.has_input) return ESP_ERR_NOT_SUPPORTED;
    char path[SOLAR_OS_PARAMETER_PATH_MAX];
    const esp_err_t err = solar_os_parameter_resource_path("audio", info.id, "input-gain",
                                                           path, sizeof(path));
    return err == ESP_OK ? solar_os_parameter_set(path, gain_db) : err;
#endif
}

esp_err_t solar_os_audio_stream_open(const char *owner,
                                     uint32_t timeout_ms,
                                     solar_os_audio_stream_t **stream,
                                     solar_os_audio_stream_format_t *format)
{
    if (owner == NULL || owner[0] == '\0' || stream == NULL || format == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *stream = NULL;
    memset(format, 0, sizeof(*format));
#if !SOLAR_OS_AUDIO_BACKEND_PACKAGE
    (void)timeout_ms;
    return ESP_ERR_NOT_SUPPORTED;
#else
    esp_err_t ret = audio_operation_take(audio_timeout_ticks(timeout_ms));
    if (ret != ESP_OK) {
        return ret;
    }
    if (audio_output_stream.active) {
        audio_operation_give();
        return ESP_ERR_INVALID_STATE;
    }

    ret = solar_os_board_audio_init();
    if (ret != ESP_OK) {
        audio_operation_give();
        return ret;
    }
    ret = audio_apply_playback_volume(SOLAR_OS_AUDIO_VOLUME_GLOBAL);
    if (ret != ESP_OK) {
        audio_board_deinit_if_unused();
        audio_operation_give();
        return ret;
    }

    solar_os_board_audio_status_t status;
    solar_os_board_audio_get_status(&status);
    if (!status.initialized || status.sample_rate == 0 || status.channels == 0 ||
        status.bits_per_sample == 0) {
        audio_board_deinit_if_unused();
        audio_operation_give();
        return ESP_ERR_INVALID_STATE;
    }

    audio_output_stream.task = xTaskGetCurrentTaskHandle();
    audio_output_stream.active = true;
    strlcpy(audio_output_stream.owner, owner, sizeof(audio_output_stream.owner));
    *format = (solar_os_audio_stream_format_t){
        .sample_format = SOLAR_OS_STREAM_AUDIO_S16_LE,
        .sample_rate = status.sample_rate,
        .channels = status.channels,
        .bits_per_sample = status.bits_per_sample,
        .frames_per_block = AUDIO_FRAME_CHUNK,
    };
    *stream = &audio_output_stream;
    SOLAR_OS_LOGI(TAG, "stream open: owner=%s %" PRIu32 "Hz %uch %ubit",
                  audio_output_stream.owner, format->sample_rate,
                  (unsigned)format->channels,
                  (unsigned)format->bits_per_sample);
    return ESP_OK;
#endif
}

static esp_err_t audio_write_board_pcm(void *user, solar_os_stream_handle_t *handle,
                                       const void *data, size_t len,
                                       uint32_t timeout_ms, size_t *written)
{
    (void)user;
    (void)handle;
    (void)timeout_ms;
    const esp_err_t err = solar_os_board_audio_write(data, len);
    if (err == ESP_OK) {
        *written = len;
    }
    return err;
}

static esp_err_t audio_write_board_with_boost(const void *data, size_t len)
{
    size_t written = 0U;
    return solar_os_stream_write_s16le(audio_write_board_pcm, NULL, NULL, data, len, 0U, &written);
}

static bool audio_board_stream_owned(const solar_os_audio_stream_t *stream)
{
    return stream == &audio_output_stream && stream->active &&
        stream->task == xTaskGetCurrentTaskHandle();
}

esp_err_t solar_os_audio_stream_write(solar_os_audio_stream_t *stream,
                                      const void *data,
                                      size_t len)
{
    if (stream == NULL || data == NULL || len == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!audio_board_stream_owned(stream)) {
        return ESP_ERR_INVALID_STATE;
    }
    return audio_write_board_with_boost(data, len);
}

static esp_err_t audio_close_playback(solar_os_audio_stream_t *stream)
{
    if (stream != &audio_output_stream || !stream->active ||
        stream->task != xTaskGetCurrentTaskHandle()) {
        return ESP_ERR_INVALID_STATE;
    }
    SOLAR_OS_LOGI(TAG, "stream close: owner=%s", stream->owner);
    stream->active = false;
    stream->task = NULL;
    stream->owner[0] = '\0';
    audio_board_deinit_if_unused();
    audio_operation_give();
    return ESP_OK;
}

void solar_os_audio_stream_close(solar_os_audio_stream_t *stream)
{
    (void)audio_close_playback(stream);
}

esp_err_t solar_os_audio_input_stream_open(const char *owner,
                                           uint32_t timeout_ms,
                                           solar_os_audio_input_stream_t **stream,
                                           solar_os_audio_stream_format_t *format)
{
    if (owner == NULL || owner[0] == '\0' || stream == NULL || format == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *stream = NULL;
    memset(format, 0, sizeof(*format));
#if !SOLAR_OS_AUDIO_BACKEND_PACKAGE
    (void)timeout_ms;
    return ESP_ERR_NOT_SUPPORTED;
#else
    if (!solar_os_audio_backend_has_input()) {
        (void)timeout_ms;
        return ESP_ERR_NOT_SUPPORTED;
    }
    esp_err_t ret = audio_operation_take(audio_timeout_ticks(timeout_ms));
    if (ret != ESP_OK) {
        return ret;
    }
    if (audio_input_stream.active) {
        audio_operation_give();
        return ESP_ERR_INVALID_STATE;
    }
    ret = solar_os_board_audio_init();
    if (ret != ESP_OK) {
        audio_operation_give();
        return ret;
    }
    solar_os_board_audio_status_t status;
    solar_os_board_audio_get_status(&status);
    if (!status.initialized || status.sample_rate == 0U || status.channels == 0U ||
        status.bits_per_sample == 0U) {
        audio_board_deinit_if_unused();
        audio_operation_give();
        return ESP_ERR_INVALID_STATE;
    }
    audio_input_stream.task = xTaskGetCurrentTaskHandle();
    audio_input_stream.active = true;
    strlcpy(audio_input_stream.owner, owner, sizeof(audio_input_stream.owner));
    *format = (solar_os_audio_stream_format_t){
        .sample_format = SOLAR_OS_STREAM_AUDIO_S16_LE,
        .sample_rate = status.sample_rate,
        .channels = status.channels,
        .bits_per_sample = status.bits_per_sample,
        .frames_per_block = AUDIO_FRAME_CHUNK,
    };
    *stream = &audio_input_stream;
    SOLAR_OS_LOGI(TAG, "input stream open: owner=%s %" PRIu32 "Hz %uch %ubit",
                  audio_input_stream.owner, format->sample_rate,
                  (unsigned)format->channels,
                  (unsigned)format->bits_per_sample);
    /* Capture and playback have independent I2S channels. Keep capture
     * ownership in audio_input_stream, but release the operation lock after
     * the state transition so an output worker can open the duplex sink. */
    audio_operation_give();
    return ESP_OK;
#endif
}

esp_err_t solar_os_audio_input_stream_read(solar_os_audio_input_stream_t *stream,
                                           void *data,
                                           size_t len)
{
    if (stream == NULL || data == NULL || len == 0U) {
        return ESP_ERR_INVALID_ARG;
    }
#if !SOLAR_OS_AUDIO_BACKEND_PACKAGE
    return ESP_ERR_NOT_SUPPORTED;
#else
    if (stream != &audio_input_stream || !stream->active ||
        stream->task != xTaskGetCurrentTaskHandle()) {
        return ESP_ERR_INVALID_STATE;
    }
    return solar_os_board_audio_read(data, len);
#endif
}

static esp_err_t audio_close_capture(solar_os_audio_input_stream_t *stream)
{
    if (stream != &audio_input_stream || !stream->active ||
        stream->task != xTaskGetCurrentTaskHandle()) {
        return ESP_ERR_INVALID_STATE;
    }
    const esp_err_t result = audio_operation_take(portMAX_DELAY);
    if (result != ESP_OK) return result;
    SOLAR_OS_LOGI(TAG, "input stream close: owner=%s", stream->owner);
    stream->active = false;
    stream->task = NULL;
    stream->owner[0] = '\0';
    audio_board_deinit_if_unused();
    audio_operation_give();
    return ESP_OK;
}

void solar_os_audio_input_stream_close(solar_os_audio_input_stream_t *stream)
{
    (void)audio_close_capture(stream);
}

static bool audio_stream_format_requested(
    const solar_os_stream_audio_format_t *format)
{
    return format != NULL &&
        (format->sample_rate != 0U || format->channels != 0U ||
         format->bits_per_sample != 0U);
}

static bool audio_stream_format_matches(
    const solar_os_stream_audio_format_t *requested,
    const solar_os_stream_audio_format_t *actual)
{
    if (!audio_stream_format_requested(requested)) {
        return true;
    }
    return (requested->sample_rate == 0U ||
            requested->sample_rate == actual->sample_rate) &&
           (requested->channels == 0U || requested->channels == actual->channels) &&
           (requested->bits_per_sample == 0U ||
            requested->bits_per_sample == actual->bits_per_sample) &&
           requested->sample_format == actual->sample_format;
}

static esp_err_t audio_playback_stream_open(
    void *user,
    const char *owner,
    const solar_os_stream_open_options_t *options,
    solar_os_stream_handle_t *handle)
{
    (void)user;
    solar_os_audio_stream_t *stream = NULL;
    solar_os_audio_stream_format_t format;
    esp_err_t err = solar_os_audio_stream_open(
        owner, options != NULL ? options->timeout_ms : 0U, &stream, &format);
    if (err != ESP_OK) {
        return err;
    }
    if (options != NULL &&
        !audio_stream_format_matches(&options->requested_audio, &format)) {
        solar_os_audio_stream_close(stream);
        return ESP_ERR_NOT_SUPPORTED;
    }
    handle->context = stream;
    handle->audio = format;
    return ESP_OK;
}

static esp_err_t audio_playback_stream_close(void *user, solar_os_stream_handle_t *handle)
{
    (void)user;
    const esp_err_t result = audio_close_playback(handle->context);
    if (result == ESP_OK) handle->context = NULL;
    return result;
}

static esp_err_t audio_playback_stream_write(void *user,
                                             solar_os_stream_handle_t *handle,
                                             const void *data,
                                             size_t len,
                                             uint32_t timeout_ms,
                                             size_t *written)
{
    if (!audio_board_stream_owned(handle->context)) {
        return ESP_ERR_INVALID_STATE;
    }
    return audio_write_board_pcm(user, handle, data, len, timeout_ms, written);
}

static esp_err_t audio_capture_stream_open(
    void *user,
    const char *owner,
    const solar_os_stream_open_options_t *options,
    solar_os_stream_handle_t *handle)
{
    (void)user;
    solar_os_audio_input_stream_t *stream = NULL;
    solar_os_audio_stream_format_t format;
    esp_err_t err = solar_os_audio_input_stream_open(
        owner, options != NULL ? options->timeout_ms : 0U, &stream, &format);
    if (err != ESP_OK) {
        return err;
    }
    if (options != NULL &&
        !audio_stream_format_matches(&options->requested_audio, &format)) {
        solar_os_audio_input_stream_close(stream);
        return ESP_ERR_NOT_SUPPORTED;
    }
    handle->context = stream;
    handle->audio = format;
    return ESP_OK;
}

static esp_err_t audio_capture_stream_close(void *user, solar_os_stream_handle_t *handle)
{
    (void)user;
    const esp_err_t result = audio_close_capture(handle->context);
    if (result == ESP_OK) handle->context = NULL;
    return result;
}

static esp_err_t audio_capture_stream_read(void *user,
                                           solar_os_stream_handle_t *handle,
                                           void *data,
                                           size_t len,
                                           uint32_t timeout_ms,
                                           size_t *read_len)
{
    (void)user;
    (void)timeout_ms;
    const esp_err_t err = solar_os_audio_input_stream_read(
        handle->context, data, len);
    if (err == ESP_OK) {
        *read_len = len;
    }
    return err;
}

static esp_err_t audio_level_stream_read_scalar(
    void *user,
    const solar_os_stream_read_options_t *options,
    float *value)
{
    if (value == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    uint32_t window_ms = 100U;
    if (options != NULL && options->window_ms != 0U) {
        window_ms = options->window_ms;
    }
    solar_os_audio_level_t level;
    const esp_err_t err = solar_os_audio_measure_channel_level(
        (uint8_t)(uintptr_t)user, window_ms, &level);
    if (err == ESP_OK) {
        *value = (float)level.average_percent;
    }
    return err;
}

static esp_err_t audio_register_endpoint(
    const char *id,
    const char *device_id,
    solar_os_stream_type_t type,
    solar_os_stream_direction_t direction,
    solar_os_stream_sharing_t sharing,
    const char *unit,
    const char *format,
    const char *summary,
    const solar_os_stream_audio_format_t *audio_format,
    solar_os_stream_open_fn open,
    esp_err_t (*close_checked)(void *user, solar_os_stream_handle_t *handle),
    solar_os_stream_read_fn read,
    solar_os_stream_write_fn write,
    solar_os_stream_read_scalar_fn read_scalar,
    void *user)
{
    solar_os_stream_driver_t driver = {
        .info = {
            .type = type,
            .direction = direction,
            .sharing = sharing,
        },
        .open = open,
        .close_checked = close_checked,
        .read = read,
        .write = write,
        .read_scalar = read_scalar,
        .user = user,
    };
    strlcpy(driver.info.id, id, sizeof(driver.info.id));
    strlcpy(driver.info.provider, "audio", sizeof(driver.info.provider));
    strlcpy(driver.info.device, device_id, sizeof(driver.info.device));
    strlcpy(driver.info.unit, unit != NULL ? unit : "", sizeof(driver.info.unit));
    strlcpy(driver.info.format, format, sizeof(driver.info.format));
    strlcpy(driver.info.summary, summary, sizeof(driver.info.summary));
    if (audio_format != NULL) {
        driver.info.audio = *audio_format;
    }
    return solar_os_stream_register(&driver);
}

static esp_err_t audio_board_device_set_volume(void *user, uint8_t volume)
{
    (void)user;
    return audio_apply_playback_volume(volume);
}

static esp_err_t audio_board_device_set_input_gain(void *user, float gain_db)
{
    (void)user;
    return solar_os_board_audio_set_mic_gain(gain_db);
}

static esp_err_t audio_board_device_get_input_gain(void *user, float *gain_db)
{
    (void)user;
    if (gain_db == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    solar_os_board_audio_status_t status;
    solar_os_board_audio_get_status(&status);
    *gain_db = status.mic_gain_db;
    return ESP_OK;
}

esp_err_t solar_os_audio_register_streams(void)
{
    if (!solar_os_audio_backend_available()) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    solar_os_audio_backend_info_t backend_info;
    solar_os_audio_backend_get_info(&backend_info);
    solar_os_audio_backend_status_t backend_status;
    solar_os_audio_backend_get_status(&backend_status);
    if (backend_info.id == NULL || backend_info.name == NULL ||
        backend_status.sample_rate == 0U || backend_status.channels == 0U ||
        backend_status.bits_per_sample == 0U) {
        return ESP_ERR_INVALID_STATE;
    }
    char playback_id[SOLAR_OS_STREAM_ID_MAX];
    char capture_id[SOLAR_OS_STREAM_ID_MAX];
    const int playback_len = snprintf(playback_id, sizeof(playback_id),
                                      "%s.playback", backend_info.id);
    const int capture_len = snprintf(capture_id, sizeof(capture_id),
                                     "%s.capture", backend_info.id);
    if (playback_len < 0 || (size_t)playback_len >= sizeof(playback_id) ||
        capture_len < 0 || (size_t)capture_len >= sizeof(capture_id)) {
        return ESP_ERR_INVALID_ARG;
    }
    const solar_os_stream_audio_format_t native_format = {
        .sample_format = SOLAR_OS_STREAM_AUDIO_S16_LE,
        .sample_rate = backend_status.sample_rate,
        .channels = backend_status.channels,
        .bits_per_sample = backend_status.bits_per_sample,
        .frames_per_block = AUDIO_FRAME_CHUNK,
    };
    solar_os_audio_device_info_t device = {
        .capabilities = SOLAR_OS_AUDIO_DEVICE_CAP_OUTPUT |
                        SOLAR_OS_AUDIO_DEVICE_CAP_VOLUME,
        .native_format = native_format,
    };
    strlcpy(device.id, backend_info.id, sizeof(device.id));
    strlcpy(device.name, backend_info.name, sizeof(device.name));
    strlcpy(device.provider, "expansion", sizeof(device.provider));
    strlcpy(device.playback_stream, playback_id,
            sizeof(device.playback_stream));
    if (backend_info.has_input) {
        device.capabilities |= SOLAR_OS_AUDIO_DEVICE_CAP_INPUT |
                               SOLAR_OS_AUDIO_DEVICE_CAP_INPUT_GAIN;
        strlcpy(device.capture_stream, capture_id,
                sizeof(device.capture_stream));
        device.input_gain_min_db = backend_info.input_gain_min_db;
        device.input_gain_max_db = backend_info.input_gain_max_db > backend_info.input_gain_min_db ?
            backend_info.input_gain_max_db : 37.5f;
        device.input_gain_step_db = backend_info.input_gain_step_db > 0 ? backend_info.input_gain_step_db : 3.0f;
    }
    const solar_os_audio_device_ops_t device_ops = {
        .set_volume = audio_board_device_set_volume,
        .set_input_gain = audio_board_device_set_input_gain,
        .get_input_gain = audio_board_device_get_input_gain,
    };
    esp_err_t err = audio_register_endpoint(
        playback_id, backend_info.id, SOLAR_OS_STREAM_TYPE_AUDIO,
        SOLAR_OS_STREAM_DIRECTION_SINK, SOLAR_OS_STREAM_SHARING_EXCLUSIVE,
        "frames", "pcm-s16le", "primary audio playback",
        &native_format, audio_playback_stream_open,
        audio_playback_stream_close, NULL, audio_playback_stream_write,
        NULL, NULL);
    if (err != ESP_OK) return err;
    bool capture_registered = false, left_registered = false, right_registered = false;
    if (backend_info.has_input) {
        err = audio_register_endpoint(
            capture_id, backend_info.id, SOLAR_OS_STREAM_TYPE_AUDIO,
            SOLAR_OS_STREAM_DIRECTION_SOURCE,
            SOLAR_OS_STREAM_SHARING_EXCLUSIVE,
            "frames", "pcm-s16le", "primary audio capture",
            &native_format, audio_capture_stream_open,
            audio_capture_stream_close, audio_capture_stream_read, NULL,
            NULL, NULL);
        capture_registered = err == ESP_OK;
        if (capture_registered) {
            err = audio_register_endpoint(
                "mic0", backend_info.id, SOLAR_OS_STREAM_TYPE_SCALAR,
                SOLAR_OS_STREAM_DIRECTION_SOURCE,
                SOLAR_OS_STREAM_SHARING_SHARED,
                "percent", "f32", "left microphone level", NULL,
                NULL, NULL, NULL, NULL, audio_level_stream_read_scalar,
                (void *)(uintptr_t)0U);
        }
        left_registered = err == ESP_OK;
        if (left_registered && backend_status.channels > 1U) {
            err = audio_register_endpoint(
                "mic1", backend_info.id, SOLAR_OS_STREAM_TYPE_SCALAR,
                SOLAR_OS_STREAM_DIRECTION_SOURCE,
                SOLAR_OS_STREAM_SHARING_SHARED,
                "percent", "f32", "right microphone level", NULL,
                NULL, NULL, NULL, NULL, audio_level_stream_read_scalar,
                (void *)(uintptr_t)1U);
            right_registered = err == ESP_OK;
        }
    }
    if (err == ESP_OK) err = solar_os_audio_register_device_ex(&device, &device_ops, NULL);
    if (err != ESP_OK) {
        if (right_registered) (void)solar_os_stream_unregister("mic1");
        if (left_registered) (void)solar_os_stream_unregister("mic0");
        if (capture_registered) (void)solar_os_stream_unregister(capture_id);
        (void)solar_os_stream_unregister(playback_id);
    }
    return err;
}

static esp_err_t audio_stream_require_idle(const char *id)
{
    solar_os_stream_info_t stream;
    const esp_err_t err = solar_os_stream_get_info(id, &stream);
    if (err == ESP_ERR_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }
    return stream.active_handles == 0U ? ESP_OK : ESP_ERR_INVALID_STATE;
}

esp_err_t solar_os_audio_unregister_streams(const char *id)
{
    if (!audio_device_id_valid(id)) {
        return ESP_ERR_INVALID_ARG;
    }
    solar_os_audio_device_info_t device;
    esp_err_t err = solar_os_audio_device_get_info(id, &device);
    if (err != ESP_OK) {
        return err;
    }
    err = audio_stream_require_idle(device.playback_stream);
    if (err != ESP_OK) {
        return err;
    }
    if (device.capture_stream[0] != '\0') {
        err = audio_stream_require_idle(device.capture_stream);
        if (err != ESP_OK) {
            return err;
        }
        err = audio_stream_require_idle("mic0");
        if (err != ESP_OK) {
            return err;
        }
        err = audio_stream_require_idle("mic1");
        if (err != ESP_OK) {
            return err;
        }
        err = solar_os_stream_unregister("mic1");
        if (err != ESP_OK && err != ESP_ERR_NOT_FOUND) {
            return err;
        }
        err = solar_os_stream_unregister("mic0");
        if (err != ESP_OK && err != ESP_ERR_NOT_FOUND) {
            return err;
        }
        err = solar_os_stream_unregister(device.capture_stream);
        if (err != ESP_OK && err != ESP_ERR_NOT_FOUND) {
            return err;
        }
    }
    err = solar_os_stream_unregister(device.playback_stream);
    if (err != ESP_OK && err != ESP_ERR_NOT_FOUND) {
        return err;
    }
    return solar_os_audio_unregister_device(id);
}

#endif

static esp_err_t audio_tone_write_segment(solar_os_stream_handle_t *stream,
                                          uint32_t frequency_hz,
                                          uint32_t duration_ms,
                                          const atomic_bool *cancelled)
{
    const solar_os_stream_audio_format_t format = stream->audio;
    int16_t samples[AUDIO_FRAME_CHUNK * AUDIO_TONE_MAX_CHANNELS];
    uint32_t block_frames = format.frames_per_block;
    if (block_frames == 0U || block_frames > AUDIO_FRAME_CHUNK) {
        block_frames = AUDIO_FRAME_CHUNK;
    }
    uint32_t phase = 0U;
    const uint32_t phase_step =
        (uint32_t)(((uint64_t)frequency_hz << 16) / format.sample_rate);
    uint32_t frames_remaining =
        (uint32_t)(((uint64_t)format.sample_rate * duration_ms) / 1000U);

    while (frames_remaining > 0U) {
        if (cancelled != NULL && atomic_load_explicit(cancelled, memory_order_relaxed)) {
            return ESP_ERR_TIMEOUT;
        }
        const uint32_t frames = frames_remaining > block_frames ?
            block_frames : frames_remaining;
        for (uint32_t frame = 0U; frame < frames; frame++) {
            const int16_t sample = frequency_hz == 0U ? 0 :
                ((phase & 0x8000U) != 0U ?
                    AUDIO_TONE_AMPLITUDE : -AUDIO_TONE_AMPLITUDE);
            phase += phase_step;
            for (uint8_t channel = 0U; channel < format.channels; channel++) {
                samples[(frame * format.channels) + channel] = sample;
            }
        }

        const size_t bytes = frames * format.channels * sizeof(samples[0]);
        size_t written = 0U;
        const esp_err_t ret = solar_os_stream_write(
            stream, samples, bytes, UINT32_MAX, &written);
        if (ret != ESP_OK || written != bytes) {
            return ret != ESP_OK ? ret : ESP_ERR_INVALID_SIZE;
        }
        frames_remaining -= frames;
    }
    return ESP_OK;
}

static esp_err_t audio_play_tone_sequence_locked(
    const solar_os_audio_tone_step_t *steps,
    size_t step_count,
    uint8_t volume,
    const atomic_bool *cancelled)
{
    if (cancelled != NULL && atomic_load_explicit(cancelled, memory_order_relaxed)) {
        return ESP_ERR_TIMEOUT;
    }
    const solar_os_stream_open_options_t options = {
        .direction = SOLAR_OS_STREAM_DIRECTION_SINK,
        .timeout_ms = UINT32_MAX,
        .requested_audio = {
            .sample_format = SOLAR_OS_STREAM_AUDIO_S16_LE,
            .bits_per_sample = 16U,
        },
    };
    solar_os_stream_handle_t stream = SOLAR_OS_STREAM_HANDLE_INIT;
    solar_os_audio_device_info_t device;
    esp_err_t ret = solar_os_audio_open_default(
        SOLAR_OS_STREAM_DIRECTION_SINK, "audio-tone", &options, &stream, &device);
    if (ret == ESP_ERR_NOT_FOUND) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (ret != ESP_OK) {
        return ret;
    }

    const solar_os_stream_audio_format_t format = stream.audio;
    if (format.sample_format != SOLAR_OS_STREAM_AUDIO_S16_LE ||
        format.sample_rate == 0U || format.channels == 0U ||
        format.channels > AUDIO_TONE_MAX_CHANNELS ||
        format.bits_per_sample != 16U) {
        solar_os_stream_close(&stream);
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (volume != SOLAR_OS_AUDIO_VOLUME_GLOBAL) {
        ret = solar_os_audio_set_device_volume(device.id, volume);
        if (ret != ESP_OK) {
            solar_os_stream_close(&stream);
            return ret;
        }
    }

    ret = audio_tone_write_segment(&stream, 0U, AUDIO_TONE_SETTLE_MS, cancelled);
    for (size_t i = 0U; ret == ESP_OK && i < step_count; i++) {
        ret = audio_tone_write_segment(&stream, steps[i].frequency_hz,
                                       steps[i].duration_ms, cancelled);
        if (ret == ESP_OK && i + 1U < step_count) {
            /* Pauses are PCM silence on the same stream, not a teardown or
             * a producer delay that could repeat buffered tone samples. */
            ret = audio_tone_write_segment(&stream, 0U, steps[i].pause_ms,
                                           cancelled);
        }
    }
    if (ret == ESP_OK) {
        ret = audio_tone_write_segment(&stream, 0U, AUDIO_TONE_DRAIN_MS, cancelled);
    }
    if (ret == ESP_OK) {
        /* A successful write means queued, not played. Let the silence tail
         * leave the sink before disabling it, including at coarse tick rates. */
        const int64_t deadline_us = esp_timer_get_time() +
            (int64_t)AUDIO_TONE_DRAIN_MS * 1000LL;
        while (esp_timer_get_time() < deadline_us) {
            if (cancelled != NULL && atomic_load_explicit(cancelled, memory_order_relaxed)) {
                ret = ESP_ERR_TIMEOUT;
                break;
            }
            TickType_t ticks = pdMS_TO_TICKS(AUDIO_TONE_CANCEL_POLL_MS);
            vTaskDelay(ticks > 0U ? ticks : 1U);
        }
    }
    solar_os_stream_close(&stream);
    if (ret == ESP_OK) {
        SOLAR_OS_LOGI(TAG, "tone sequence: %u steps vol=%u output=%s",
                      (unsigned)step_count, volume, device.id);
    }
    return ret;
}

static esp_err_t audio_play_tone_locked(uint32_t frequency_hz,
                                        uint32_t duration_ms,
                                        uint8_t volume,
                                        const atomic_bool *cancelled)
{
    if (frequency_hz < SOLAR_OS_AUDIO_TONE_MIN_HZ ||
        frequency_hz > SOLAR_OS_AUDIO_TONE_MAX_HZ ||
        duration_ms == 0U || duration_ms > SOLAR_OS_AUDIO_TEST_MAX_MS ||
        !audio_volume_arg_valid(volume)) {
        return ESP_ERR_INVALID_ARG;
    }
    const solar_os_audio_tone_step_t step = {
        .frequency_hz = frequency_hz,
        .duration_ms = duration_ms,
    };
    return audio_play_tone_sequence_locked(&step, 1U, volume, cancelled);
}

esp_err_t solar_os_audio_play_tone(uint32_t frequency_hz,
                                   uint32_t duration_ms,
                                   uint8_t volume)
{
    esp_err_t ret = audio_operation_take(portMAX_DELAY);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = audio_play_tone_locked(frequency_hz, duration_ms, volume, NULL);
    audio_operation_give();
    return ret;
}

static bool audio_tone_request_valid(const solar_os_audio_tone_request_t *request)
{
    if (request == NULL || request->steps == NULL || request->step_count == 0 ||
        request->step_count > SOLAR_OS_AUDIO_TONE_SEQUENCE_MAX_STEPS ||
        !audio_volume_arg_valid(request->volume)) {
        return false;
    }

    uint64_t total_ms = 0;
    for (size_t i = 0; i < request->step_count; i++) {
        const solar_os_audio_tone_step_t *step = &request->steps[i];
        if (step->frequency_hz < SOLAR_OS_AUDIO_TONE_MIN_HZ ||
            step->frequency_hz > SOLAR_OS_AUDIO_TONE_MAX_HZ ||
            step->duration_ms == 0 ||
            step->duration_ms > SOLAR_OS_AUDIO_TEST_MAX_MS) {
            return false;
        }
        total_ms += step->duration_ms;
        if (i + 1U < request->step_count) {
            total_ms += step->pause_ms;
        }
    }
    return total_ms <= SOLAR_OS_AUDIO_TONE_SEQUENCE_MAX_MS;
}

static void audio_tone_finish(const audio_tone_queue_entry_t *entry,
                              esp_err_t result,
                              bool dropped)
{
    audio_tone_lock();
    if (audio_tones.cancel_current || result == ESP_ERR_TIMEOUT) {
        audio_tones.cancelled++;
    } else if (dropped) {
        audio_tones.dropped++;
    } else if (result == ESP_OK) {
        audio_tones.completed++;
    } else {
        audio_tones.failed++;
    }
    audio_tones.current_id = 0;
    audio_tones.cancel_current = false;
    audio_tones.playing = false;
    audio_tone_unlock();

    if (result != ESP_OK && result != ESP_ERR_TIMEOUT && !dropped) {
        SOLAR_OS_LOGW(TAG,
                      "async tone %" PRIu32 " failed: %s",
                      entry->id,
                      esp_err_to_name(result));
    }
}

static void audio_tone_worker(void *arg)
{
    (void)arg;

    for (;;) {
        audio_tone_queue_entry_t entry;
        bool have_entry = false;

        audio_tone_lock();
        if (audio_tones.count > 0) {
            entry = audio_tones.entries[0];
            for (size_t i = 1; i < audio_tones.count; i++) {
                audio_tones.entries[i - 1U] = audio_tones.entries[i];
            }
            audio_tones.count--;
            audio_tones.current_id = entry.id;
            audio_tones.cancel_current = false;
            have_entry = true;
        }
        audio_tone_unlock();

        if (!have_entry) {
            (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            continue;
        }

        const TickType_t wait = entry.drop_if_busy ? 0 : portMAX_DELAY;
        esp_err_t result = audio_operation_take(wait);
        const bool dropped = result != ESP_OK && entry.drop_if_busy;
        if (result == ESP_OK) {
            audio_tone_lock();
            audio_tones.playing = true;
            audio_tone_unlock();

            if (audio_resolve_playback_volume(entry.volume) == 0) {
                result = ESP_OK;
            } else {
                result = audio_play_tone_sequence_locked(
                    entry.steps, entry.step_count, entry.volume,
                    &audio_tones.cancel_current);
            }
            audio_operation_give();
        }
        audio_tone_finish(&entry, result, dropped);
    }
}

static esp_err_t audio_tone_start_worker_locked(void)
{
    if (audio_tones.task != NULL) {
        return ESP_OK;
    }
    return solar_os_task_create_pinned_internal(audio_tone_worker,
                                                 "audio_tones",
                                                 AUDIO_TONE_WORKER_STACK,
                                                 NULL,
                                                 AUDIO_TONE_WORKER_PRIORITY,
                                                 &audio_tones.task,
                                                 tskNO_AFFINITY,
                                                 SOLAR_OS_TASK_ROLE_SYSTEM) == pdPASS ?
        ESP_OK : ESP_ERR_NO_MEM;
}

esp_err_t solar_os_audio_tone_enqueue(const solar_os_audio_tone_request_t *request,
                                      uint32_t *request_id)
{
    if (request_id != NULL) {
        *request_id = 0;
    }
    if (!audio_tone_request_valid(request)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!solar_os_audio_output_available()) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    esp_err_t ret = audio_ensure_mutexes();
    if (ret != ESP_OK) {
        return ret;
    }

    audio_tone_lock();
    ret = audio_tone_start_worker_locked();
    if (ret != ESP_OK) {
        audio_tone_unlock();
        return ret;
    }
    if (request->drop_if_busy &&
        (audio_tones.current_id != 0 || audio_tones.count > 0)) {
        audio_tones.dropped++;
        audio_tone_unlock();
        return ESP_ERR_INVALID_STATE;
    }
    if (audio_tones.count >= SOLAR_OS_AUDIO_TONE_QUEUE_CAPACITY) {
        audio_tones.dropped++;
        audio_tone_unlock();
        return ESP_ERR_NO_MEM;
    }

    audio_tone_queue_entry_t *entry = &audio_tones.entries[audio_tones.count++];
    memset(entry, 0, sizeof(*entry));
    entry->id = audio_tones.next_id++;
    if (audio_tones.next_id == 0) {
        audio_tones.next_id = 1U;
    }
    entry->step_count = request->step_count;
    entry->volume = request->volume;
    entry->drop_if_busy = request->drop_if_busy;
    memcpy(entry->steps, request->steps, request->step_count * sizeof(entry->steps[0]));
    if (request_id != NULL) {
        *request_id = entry->id;
    }
    const TaskHandle_t task = audio_tones.task;
    audio_tone_unlock();
    xTaskNotifyGive(task);
    return ESP_OK;
}

esp_err_t solar_os_audio_tone_cancel(uint32_t request_id)
{
    if (request_id == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (audio_ensure_mutexes() != ESP_OK) {
        return ESP_ERR_NO_MEM;
    }

    audio_tone_lock();
    if (audio_tones.current_id == request_id) {
        audio_tones.cancel_current = true;
        const TaskHandle_t task = audio_tones.task;
        audio_tone_unlock();
        if (task != NULL) {
            xTaskNotifyGive(task);
        }
        return ESP_OK;
    }
    for (size_t i = 0; i < audio_tones.count; i++) {
        if (audio_tones.entries[i].id != request_id) {
            continue;
        }
        for (size_t next = i + 1U; next < audio_tones.count; next++) {
            audio_tones.entries[next - 1U] = audio_tones.entries[next];
        }
        audio_tones.count--;
        audio_tones.cancelled++;
        audio_tone_unlock();
        return ESP_OK;
    }
    audio_tone_unlock();
    return ESP_ERR_NOT_FOUND;
}

static void audio_tone_cancel_all(void)
{
    if (audio_ensure_mutexes() != ESP_OK) {
        return;
    }
    audio_tone_lock();
    audio_tones.cancelled += audio_tones.count;
    audio_tones.count = 0;
    audio_tones.cancel_current = audio_tones.current_id != 0;
    const TaskHandle_t task = audio_tones.task;
    audio_tone_unlock();
    if (task != NULL) {
        xTaskNotifyGive(task);
    }
}

void solar_os_audio_tone_queue_get_status(solar_os_audio_tone_queue_status_t *status)
{
    if (status == NULL) {
        return;
    }
    memset(status, 0, sizeof(*status));
    if (audio_ensure_mutexes() != ESP_OK) {
        return;
    }
    audio_tone_lock();
    *status = (solar_os_audio_tone_queue_status_t){
        .worker_running = audio_tones.task != NULL,
        .playing = audio_tones.playing,
        .queued = audio_tones.count,
        .current_id = audio_tones.current_id,
        .completed = audio_tones.completed,
        .cancelled = audio_tones.cancelled,
        .dropped = audio_tones.dropped,
        .failed = audio_tones.failed,
    };
    audio_tone_unlock();
}

esp_err_t solar_os_audio_measure_stream(solar_os_stream_handle_t *stream, uint32_t duration_ms,
    int channel, solar_os_audio_level_t *level)
{
    if (!stream || !level || channel < -1 || duration_ms == 0 || duration_ms > SOLAR_OS_AUDIO_TEST_MAX_MS)
        return ESP_ERR_INVALID_ARG;
    memset(level, 0, sizeof(*level));
    if (stream->type != SOLAR_OS_STREAM_TYPE_AUDIO || stream->direction == SOLAR_OS_STREAM_DIRECTION_SINK ||
        !audio_capture_format_supported(&stream->audio)) return ESP_ERR_NOT_SUPPORTED;
    const unsigned channels = stream->audio.channels;
    if (channel >= (int)channels) return ESP_ERR_INVALID_ARG;
    const uint64_t frames = ((uint64_t)stream->audio.sample_rate * duration_ms + 999U) / 1000U;
    if (frames > UINT32_MAX / channels) return ESP_ERR_INVALID_SIZE;
    size_t frames_left = (size_t)frames;
    esp_err_t ret = ESP_OK;
    int16_t samples[AUDIO_LEVEL_BUFFER_SAMPLES];
    uint64_t sum = 0;
    uint32_t peak = 0;
    while (frames_left) {
        size_t frames = AUDIO_LEVEL_BUFFER_SAMPLES / channels;
        if (frames > frames_left) frames = frames_left;
        const size_t bytes = frames * channels * sizeof(samples[0]);
        size_t received = 0;
        ret = solar_os_stream_read(stream, samples, bytes, 1000, &received);
        if (ret != ESP_OK) break;
        if (!received || received > bytes || received % (channels * sizeof(samples[0]))) {
            ret = ESP_ERR_INVALID_SIZE;
            break;
        }
        for (size_t i = 0; i < received / sizeof(samples[0]); i++) {
            if (channel >= 0 && i % channels != (unsigned)channel) continue;
            const uint32_t value = audio_abs_i16(samples[i]);
            if (value > peak) peak = value;
            sum += value;
            level->samples++;
        }
        frames_left -= received / (channels * sizeof(samples[0]));
    }
    if (ret == ESP_OK && level->samples) {
        level->peak_percent = clamp_percent_u32(peak * 100U / 32767U);
        level->average_percent = clamp_percent_u32((uint32_t)(sum / level->samples) * 100U / 32767U);
    }
    return ret;
}

static esp_err_t audio_measure_capture_stream(uint32_t duration_ms, int channel,
                                              solar_os_audio_level_t *level)
{
    if (!level || duration_ms == 0 || duration_ms > SOLAR_OS_AUDIO_TEST_MAX_MS)
        return ESP_ERR_INVALID_ARG;
    memset(level, 0, sizeof(*level));
    const solar_os_stream_open_options_t options = {
        .direction=SOLAR_OS_STREAM_DIRECTION_SOURCE, .timeout_ms=0,
        .requested_audio={.sample_format=SOLAR_OS_STREAM_AUDIO_S16_LE, .bits_per_sample=16},
    };
    solar_os_stream_handle_t stream = SOLAR_OS_STREAM_HANDLE_INIT;
    esp_err_t ret = solar_os_audio_open_default(SOLAR_OS_STREAM_DIRECTION_SOURCE,
        "audio.mic", &options, &stream, NULL);
    if (ret != ESP_OK) return ret;
    ret = solar_os_audio_measure_stream(&stream, duration_ms, channel, level);
    solar_os_stream_close(&stream);
    return ret;
}

#if SOLAR_OS_AUDIO_BACKEND_PACKAGE
static esp_err_t audio_measure_level_locked(int channel, uint32_t duration_ms, solar_os_audio_level_t *level)
{
    if (!level || duration_ms == 0 || duration_ms > SOLAR_OS_AUDIO_TEST_MAX_MS ||
        channel < -1 || channel >= (int)SOLAR_OS_AUDIO_BACKEND_DEFAULT_CHANNELS) return ESP_ERR_INVALID_ARG;

    memset(level, 0, sizeof(*level));
    int16_t samples[AUDIO_LEVEL_BUFFER_SAMPLES];
    const int64_t deadline_us = esp_timer_get_time() + (int64_t)duration_ms * 1000;
    const size_t first = channel < 0 ? 0 : (size_t)channel;
    const size_t step = channel < 0 ? 1 : SOLAR_OS_AUDIO_BACKEND_DEFAULT_CHANNELS;
    uint64_t sum = 0;
    uint32_t peak = 0;
    while (esp_timer_get_time() < deadline_us) {
        const esp_err_t error = solar_os_board_audio_read(samples, sizeof(samples));
        if (error != ESP_OK) return error;
        for (size_t i = first; i < AUDIO_LEVEL_BUFFER_SAMPLES; i += step) {
            const uint32_t value = audio_abs_i16(samples[i]);
            if (value > peak) peak = value;
            sum += value;
            level->samples++;
        }
    }
    if (!level->samples) return ESP_ERR_INVALID_RESPONSE;
    level->peak_percent = clamp_percent_u32(peak * 100U / 32767U);
    level->average_percent = clamp_percent_u32((uint32_t)(sum / level->samples) * 100U / 32767U);
    if (channel < 0) {
        SOLAR_OS_LOGI(TAG, "level: samples=%" PRIu32 " peak=%u avg=%u",
            level->samples, level->peak_percent, level->average_percent);
    } else {
        SOLAR_OS_LOGD(TAG, "level ch%u: samples=%" PRIu32 " peak=%u avg=%u", (unsigned)channel,
            level->samples, level->peak_percent, level->average_percent);
    }
    return ESP_OK;
}

esp_err_t solar_os_audio_measure_level(uint32_t duration_ms, solar_os_audio_level_t *level)
{
    if (!solar_os_audio_backend_has_input()) {
        return audio_measure_capture_stream(duration_ms, -1, level);
    }
    esp_err_t ret = audio_operation_take(portMAX_DELAY);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = audio_input_stream.active ? ESP_ERR_INVALID_STATE :
        audio_measure_level_locked(-1, duration_ms, level);
    audio_operation_give();
    return ret;
}

esp_err_t solar_os_audio_measure_channel_level(uint8_t channel,
                                               uint32_t duration_ms,
                                               solar_os_audio_level_t *level)
{
    if (!solar_os_audio_backend_has_input()) {
        return audio_measure_capture_stream(duration_ms, channel, level);
    }
    esp_err_t ret = audio_operation_take(portMAX_DELAY);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = audio_input_stream.active ? ESP_ERR_INVALID_STATE :
        audio_measure_level_locked(channel, duration_ms, level);
    audio_operation_give();
    return ret;
}

static esp_err_t audio_loopback_locked(uint32_t duration_ms, uint8_t volume)
{
    if (duration_ms == 0 ||
        duration_ms > SOLAR_OS_AUDIO_TEST_MAX_MS ||
        !audio_volume_arg_valid(volume)) {
        return ESP_ERR_INVALID_ARG;
    }

#if !SOLAR_OS_AUDIO_BACKEND_PACKAGE
    return ESP_ERR_NOT_SUPPORTED;
#else
    esp_err_t ret = audio_apply_playback_volume(volume);
    if (ret != ESP_OK) {
        return ret;
    }

    uint8_t *buffer = solar_os_memory_alloc(AUDIO_LOOPBACK_BUFFER_BYTES,
                                             SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
                                             "audio.loopback");
    if (buffer == NULL) {
        return ESP_ERR_NO_MEM;
    }

    const int64_t deadline_us = esp_timer_get_time() + ((int64_t)duration_ms * 1000);
    while (esp_timer_get_time() < deadline_us) {
        ret = solar_os_board_audio_read(buffer, AUDIO_LOOPBACK_BUFFER_BYTES);
        if (ret != ESP_OK) {
            break;
        }
        ret = audio_write_board_with_boost(buffer, AUDIO_LOOPBACK_BUFFER_BYTES);
        if (ret != ESP_OK) {
            break;
        }
    }

    solar_os_memory_free(buffer);
    SOLAR_OS_LOGI(TAG, "loopback: %" PRIu32 " ms vol=%u ret=%s",
             duration_ms,
             volume,
             esp_err_to_name(ret));
    return ret;
#endif
}

esp_err_t solar_os_audio_loopback(uint32_t duration_ms, uint8_t volume)
{
    if (!solar_os_audio_backend_has_input()) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    esp_err_t ret = audio_operation_take(portMAX_DELAY);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = (audio_output_stream.active || audio_input_stream.active) ?
        ESP_ERR_INVALID_STATE : audio_loopback_locked(duration_ms, volume);
    audio_operation_give();
    return ret;
}
#else
esp_err_t solar_os_audio_init(void)
{
    return ESP_ERR_NOT_SUPPORTED;
}

void solar_os_audio_deinit(void)
{
    audio_tone_cancel_all();
}

esp_err_t solar_os_audio_set_mic_gain(float gain_db)
{
    (void)gain_db;
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t solar_os_audio_stream_open(const char *owner,
                                     uint32_t timeout_ms,
                                     solar_os_audio_stream_t **stream,
                                     solar_os_audio_stream_format_t *format)
{
    (void)owner;
    (void)timeout_ms;
    if (stream != NULL) {
        *stream = NULL;
    }
    if (format != NULL) {
        memset(format, 0, sizeof(*format));
    }
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t solar_os_audio_stream_write(solar_os_audio_stream_t *stream,
                                      const void *data,
                                      size_t len)
{
    (void)stream;
    (void)data;
    (void)len;
    return ESP_ERR_NOT_SUPPORTED;
}

void solar_os_audio_stream_close(solar_os_audio_stream_t *stream)
{
    (void)stream;
}

esp_err_t solar_os_audio_input_stream_open(
    const char *owner,
    uint32_t timeout_ms,
    solar_os_audio_input_stream_t **stream,
    solar_os_audio_stream_format_t *format)
{
    (void)owner;
    (void)timeout_ms;
    if (stream != NULL) {
        *stream = NULL;
    }
    if (format != NULL) {
        memset(format, 0, sizeof(*format));
    }
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t solar_os_audio_input_stream_read(
    solar_os_audio_input_stream_t *stream,
    void *data,
    size_t len)
{
    (void)stream;
    (void)data;
    (void)len;
    return ESP_ERR_NOT_SUPPORTED;
}

void solar_os_audio_input_stream_close(solar_os_audio_input_stream_t *stream)
{
    (void)stream;
}

esp_err_t solar_os_audio_register_streams(void)
{
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t solar_os_audio_unregister_streams(const char *id)
{
    (void)id;
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t solar_os_audio_measure_level(uint32_t duration_ms,
                                       solar_os_audio_level_t *level)
{
    return audio_measure_capture_stream(duration_ms, -1, level);
}

esp_err_t solar_os_audio_measure_channel_level(uint8_t channel,
                                               uint32_t duration_ms,
                                               solar_os_audio_level_t *level)
{
    return audio_measure_capture_stream(duration_ms, channel, level);
}

esp_err_t solar_os_audio_loopback(uint32_t duration_ms, uint8_t volume)
{
    (void)duration_ms;
    (void)volume;
    return ESP_ERR_NOT_SUPPORTED;
}
#endif

esp_err_t solar_os_audio_file_probe(const char *path, uint32_t format, uint32_t *detected,
                                    solar_os_audio_file_info_v1_t *info)
{
    if (detected) *detected = SOLAR_OS_AUDIO_FORMAT_AUTO;
    if (!path || !*path || !detected || !info || format > SOLAR_OS_AUDIO_FORMAT_MP3) {
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }
#if !SOLAR_OS_PACKAGE_SERVICE_AUDIO_CODECS
    if (format == SOLAR_OS_AUDIO_FORMAT_MP3) return ESP_ERR_NOT_SUPPORTED;
#endif
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return ESP_FAIL;
    }
    esp_err_t ret = ESP_ERR_NOT_SUPPORTED;
    if (format != SOLAR_OS_AUDIO_FORMAT_MP3) {
        ret = audio_wav_read_info_from_file(file, info, NULL);
        if (ret == ESP_OK) *detected = SOLAR_OS_AUDIO_FORMAT_WAV;
    }
#if SOLAR_OS_PACKAGE_SERVICE_AUDIO_CODECS
    if (format == SOLAR_OS_AUDIO_FORMAT_MP3 ||
        (format == SOLAR_OS_AUDIO_FORMAT_AUTO && ret != ESP_OK && ret != ESP_FAIL)) {
        ret = audio_mp3_probe_from_file(file, info);
        if (ret == ESP_OK) *detected = SOLAR_OS_AUDIO_FORMAT_MP3;
    }
#endif
    const int close_errno = errno;
    fclose(file);
    errno = close_errno;
    return ret;
}

esp_err_t solar_os_audio_get_wav_info(const char *path, solar_os_audio_wav_info_t *info)
{
    uint32_t detected;
    return solar_os_audio_file_probe(path, SOLAR_OS_AUDIO_FORMAT_WAV, &detected, info);
}

#if SOLAR_OS_PACKAGE_SERVICE_AUDIO_CODECS
esp_err_t solar_os_audio_get_mp3_info(const char *path, solar_os_audio_wav_info_t *info)
{
    uint32_t detected;
    return solar_os_audio_file_probe(path, SOLAR_OS_AUDIO_FORMAT_MP3, &detected, info);
}
#endif

static bool audio_capture_device_for_stream(
    const char *stream_id,
    solar_os_audio_device_info_t *device)
{
    if (stream_id == NULL || device == NULL) {
        return false;
    }
    const size_t count = solar_os_audio_device_count();
    for (size_t i = 0U; i < count; i++) {
        solar_os_audio_device_info_t candidate;
        if (solar_os_audio_device_get(i, &candidate) &&
            strcmp(candidate.capture_stream, stream_id) == 0) {
            *device = candidate;
            return true;
        }
    }
    return false;
}

static esp_err_t audio_player_convert_block(
    solar_os_audio_player_t *player,
    solar_os_audio_s16_converter_t *converter,
    const int16_t *source_samples,
    size_t source_frames,
    const solar_os_stream_audio_format_t *source_format,
    const solar_os_stream_audio_format_t *sink_format,
    int16_t *converted,
    size_t converted_capacity)
{
    bool source_done = false;
    do {
        size_t output_samples = 0U;
        esp_err_t err = solar_os_audio_s16_convert(
            converter, source_samples, source_frames, source_format,
            sink_format, converted, converted_capacity,
            &output_samples, &source_done);
        if (err != ESP_OK) {
            return err;
        }
        if (output_samples == 0U) {
            continue;
        }
        err = solar_os_audio_player_write(
            player, converted, output_samples * sizeof(converted[0]), NULL);
        if (err != ESP_OK) {
            return err;
        }
    } while (!source_done);
    return ESP_OK;
}

esp_err_t solar_os_audio_monitor_stream(
    uint8_t volume,
    const solar_os_audio_wav_options_t *options,
    solar_os_audio_wav_info_t *info)
{
    if (!audio_volume_arg_valid(volume)) {
        return ESP_ERR_INVALID_ARG;
    }
    const char *owner = options != NULL && options->owner != NULL ?
        options->owner : "monitor";
    const solar_os_stream_open_options_t source_options = {
        .direction = SOLAR_OS_STREAM_DIRECTION_SOURCE,
        .timeout_ms = UINT32_MAX,
        .requested_audio = {
            .sample_format = SOLAR_OS_STREAM_AUDIO_S16_LE,
            .bits_per_sample = 16U,
        },
    };
    solar_os_stream_handle_t source = SOLAR_OS_STREAM_HANDLE_INIT;
    solar_os_audio_device_info_t source_device = {0};
    const char *capture_stream = options != NULL ? options->capture_stream : NULL;
    SOLAR_OS_LOGI(TAG, "monitor opening capture=%s owner=%s volume=%u",
                  capture_stream != NULL && capture_stream[0] != '\0' ?
                      capture_stream : "default",
                  owner, (unsigned)volume);
    esp_err_t ret;
    if (capture_stream != NULL && capture_stream[0] != '\0') {
        ret = solar_os_stream_open_ex(capture_stream, owner, &source_options,
                                      &source);
        (void)audio_capture_device_for_stream(capture_stream, &source_device);
    } else {
        ret = solar_os_audio_open_default(
            SOLAR_OS_STREAM_DIRECTION_SOURCE, owner, &source_options,
            &source, &source_device);
    }
    if (ret != ESP_OK) {
        SOLAR_OS_LOGW(TAG, "monitor capture open failed stream=%s ret=%s",
                      capture_stream != NULL && capture_stream[0] != '\0' ?
                          capture_stream : "default",
                      esp_err_to_name(ret));
        return ret;
    }
    SOLAR_OS_LOGI(TAG,
                  "monitor capture opened stream=%s format=%" PRIu32
                  "Hz/%uch/%ubit",
                  source.id, source.audio.sample_rate,
                  (unsigned)source.audio.channels,
                  (unsigned)source.audio.bits_per_sample);
    if (source.audio.sample_format != SOLAR_OS_STREAM_AUDIO_S16_LE ||
        source.audio.bits_per_sample != 16U || source.audio.sample_rate == 0U ||
        source.audio.channels == 0U || source.audio.channels > 2U) {
        solar_os_stream_close(&source);
        return ESP_ERR_NOT_SUPPORTED;
    }

    solar_os_audio_player_t *player = NULL;
    solar_os_stream_audio_format_t sink_format;
    solar_os_audio_device_info_t sink_device;
    const solar_os_audio_player_options_t player_options = {
        .owner = owner,
        .requested_audio = {
            .sample_format = SOLAR_OS_STREAM_AUDIO_S16_LE,
            .bits_per_sample = 16U,
        },
        .volume = volume,
        .buffered = true,
        .external_buffer_bytes = 8U * 1024U,
        .internal_buffer_bytes = 8U * 1024U,
        .target_ms = 40U,
    };
    ret = solar_os_audio_player_create(
        &player_options, &player, &sink_format, &sink_device);
    if (ret != ESP_OK) {
        SOLAR_OS_LOGW(TAG, "monitor playback open failed ret=%s",
                      esp_err_to_name(ret));
        solar_os_stream_close(&source);
        return ret;
    }
    SOLAR_OS_LOGI(TAG,
                  "monitor playback opened device=%s stream=%s format=%" PRIu32
                  "Hz/%uch/%ubit",
                  sink_device.id, sink_device.playback_stream,
                  sink_format.sample_rate, (unsigned)sink_format.channels,
                  (unsigned)sink_format.bits_per_sample);
    if (options != NULL && options->device != NULL) {
        options->device(true, &source_device, options->user);
        options->device(false, &sink_device, options->user);
    }

    uint8_t *source_buffer = solar_os_memory_alloc(
        AUDIO_WAV_BUFFER_BYTES, SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
        "audio.monitor.source");
    int16_t *sink_buffer = solar_os_memory_alloc(
        AUDIO_WAV_BUFFER_BYTES, SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
        "audio.monitor.sink");
    if (source_buffer == NULL || sink_buffer == NULL) {
        ret = ESP_ERR_NO_MEM;
    }

    const size_t source_frame_bytes =
        source.audio.channels * sizeof(int16_t);
    size_t read_bytes = AUDIO_WAV_BUFFER_BYTES -
        (AUDIO_WAV_BUFFER_BYTES % source_frame_bytes);
    const size_t provider_bytes =
        source.audio.frames_per_block * source_frame_bytes;
    if (provider_bytes > 0U && provider_bytes <= read_bytes) {
        read_bytes = provider_bytes;
    }
    solar_os_audio_s16_converter_t converter = {0};
    solar_os_audio_wav_info_t current = {
        .sample_rate = source.audio.sample_rate,
        .channels = source.audio.channels,
        .bits_per_sample = 16U,
        .block_align = (uint16_t)source_frame_bytes,
    };
    uint64_t total_frames = 0U;
    const uint32_t progress_interval_ms =
        audio_wav_progress_interval_ms(options);
    int64_t next_progress_us = esp_timer_get_time() +
        ((int64_t)progress_interval_ms * 1000);
    bool cancelled = false;

    while (ret == ESP_OK) {
        if (audio_wav_should_cancel(options)) {
            cancelled = true;
            ret = ESP_ERR_TIMEOUT;
            break;
        }
        size_t read_len = 0U;
        ret = solar_os_stream_read(&source, source_buffer, read_bytes, 0U,
                                   &read_len);
        if (ret != ESP_OK || read_len == 0U ||
            (read_len % source_frame_bytes) != 0U) {
            ret = ret != ESP_OK ? ret : ESP_ERR_INVALID_SIZE;
            break;
        }
        const size_t source_frames = read_len / source_frame_bytes;
        if (options != NULL && options->samples != NULL) {
            options->samples((const int16_t *)source_buffer,
                             source_frames * source.audio.channels,
                             source.audio.channels, options->user);
        }
        ret = audio_player_convert_block(
            player, &converter, (const int16_t *)source_buffer, source_frames,
            &source.audio, &sink_format, sink_buffer,
            AUDIO_WAV_BUFFER_BYTES / sizeof(sink_buffer[0]));
        if (ret != ESP_OK) {
            break;
        }
        total_frames += source_frames;
        const uint64_t total_bytes = total_frames * source_frame_bytes;
        current.data_bytes = total_bytes > UINT32_MAX ?
            UINT32_MAX : (uint32_t)total_bytes;
        current.duration_ms = (uint32_t)(
            (total_frames * 1000U) / source.audio.sample_rate);
        const int64_t now_us = esp_timer_get_time();
        if (now_us >= next_progress_us) {
            audio_wav_report_progress(options, &current, false, false);
            next_progress_us = now_us +
                ((int64_t)progress_interval_ms * 1000);
        }
    }

    if (ret == ESP_OK) {
        ret = solar_os_audio_player_finish(player, NULL);
    }
    solar_os_audio_player_destroy(player);
    solar_os_stream_close(&source);
    solar_os_memory_free(source_buffer);
    solar_os_memory_free(sink_buffer);
    if (info != NULL) {
        *info = current;
    }
    audio_wav_report_progress(options, &current, true, cancelled);
    SOLAR_OS_LOGI(TAG,
                  "monitor stream: frames=%" PRIu64 " ms=%" PRIu32 " ret=%s",
                  total_frames, current.duration_ms, esp_err_to_name(ret));
    return ret;
}

static esp_err_t audio_record_write_block(
    FILE *file,
    solar_os_audio_wav_info_t *current,
    const solar_os_audio_wav_options_t *options,
    int16_t *samples,
    size_t sample_count)
{
    if (options != NULL && options->samples != NULL) {
        options->samples(samples, sample_count, current->channels,
                         options->user);
    }
    if (audio_wav_should_pause(options)) {
        return ESP_OK;
    }
    const size_t bytes_per_sample = current->bits_per_sample / 8U;
    const size_t remaining_samples =
        (UINT32_MAX - AUDIO_WAV_HEADER_BYTES - current->data_bytes) /
        bytes_per_sample;
    if (sample_count > remaining_samples) {
        sample_count = remaining_samples;
    }
    if (current->bits_per_sample == 8U) {
        uint8_t *encoded = (uint8_t *)samples;
        for (size_t i = 0U; i < sample_count; i++) {
            encoded[i] = (uint8_t)(((int32_t)samples[i] >> 8) + 128);
        }
    }
    const size_t bytes = sample_count * bytes_per_sample;
    const esp_err_t err = audio_wav_write_exact(file, samples, bytes);
    if (err == ESP_OK) {
        current->data_bytes += (uint32_t)bytes;
        current->duration_ms = (uint32_t)(
            (((uint64_t)current->data_bytes / current->block_align) * 1000U) /
            current->sample_rate);
    }
    return err;
}

static esp_err_t audio_record_wav_stream(const char *path,
                                         uint32_t duration_ms,
                                         const solar_os_audio_wav_options_t *options,
                                         solar_os_audio_wav_info_t *info)
{
    if (path == NULL || path[0] == '\0' ||
        duration_ms > SOLAR_OS_AUDIO_WAV_MAX_MS) {
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }
    if (!solar_os_storage_is_mounted()) {
        return ESP_ERR_INVALID_STATE;
    }

    const char *owner = options != NULL && options->owner != NULL ?
        options->owner : "arecord";
    const char *capture_stream = options != NULL ? options->capture_stream : NULL;
    SOLAR_OS_LOGI(TAG,
                  "record opening path=%s capture=%s owner=%s requested=%" PRIu32
                  "Hz/%uch/%ubit",
                  path,
                  capture_stream != NULL && capture_stream[0] != '\0' ?
                      capture_stream : "default",
                  owner,
                  options != NULL ? options->record_format.sample_rate : 0U,
                  (unsigned)(options != NULL ?
                      options->record_format.channels : 0U),
                  (unsigned)(options != NULL ?
                      options->record_format.bits_per_sample : 0U));
    esp_err_t ret = ESP_OK;
    const bool monitor_available = options != NULL &&
        (options->monitor || options->should_monitor != NULL);

    solar_os_stream_handle_t stream = SOLAR_OS_STREAM_HANDLE_INIT;
    const solar_os_stream_open_options_t open_options = {
        .direction = SOLAR_OS_STREAM_DIRECTION_SOURCE,
        .timeout_ms = UINT32_MAX,
        .requested_audio = {
            .sample_format = SOLAR_OS_STREAM_AUDIO_S16_LE,
            .bits_per_sample = 16U,
        },
    };
    solar_os_audio_device_info_t capture_device = {0};
    if (capture_stream != NULL && capture_stream[0] != '\0') {
        ret = solar_os_stream_open_ex(capture_stream, owner, &open_options,
                                      &stream);
        (void)audio_capture_device_for_stream(capture_stream, &capture_device);
    } else {
        ret = solar_os_audio_open_default(
            SOLAR_OS_STREAM_DIRECTION_SOURCE, owner, &open_options,
            &stream, &capture_device);
    }
    if (ret != ESP_OK) {
        SOLAR_OS_LOGW(TAG, "record capture open failed stream=%s ret=%s",
                      capture_stream != NULL && capture_stream[0] != '\0' ?
                          capture_stream : "default",
                      esp_err_to_name(ret));
        return ret;
    }
    SOLAR_OS_LOGI(TAG,
                  "record capture opened stream=%s format=%" PRIu32
                  "Hz/%uch/%ubit",
                  stream.id, stream.audio.sample_rate,
                  (unsigned)stream.audio.channels,
                  (unsigned)stream.audio.bits_per_sample);
    if (stream.audio.sample_format != SOLAR_OS_STREAM_AUDIO_S16_LE ||
        stream.audio.bits_per_sample != 16U || stream.audio.sample_rate == 0U ||
        stream.audio.channels == 0U || stream.audio.channels > 2U) {
        solar_os_stream_close(&stream);
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (options != NULL && options->device != NULL &&
        capture_device.id[0] != '\0') {
        options->device(true, &capture_device, options->user);
    }

    solar_os_audio_wav_info_t current = {
        .sample_rate = options != NULL &&
            options->record_format.sample_rate != 0U ?
            options->record_format.sample_rate : stream.audio.sample_rate,
        .channels = options != NULL && options->record_format.channels != 0U ?
            options->record_format.channels : stream.audio.channels,
        .bits_per_sample = options != NULL &&
            options->record_format.bits_per_sample != 0U ?
            options->record_format.bits_per_sample : 16U,
    };
    if (current.sample_rate < 4000U || current.sample_rate > 192000U ||
        current.channels == 0U || current.channels > 2U ||
        (current.bits_per_sample != 8U && current.bits_per_sample != 16U)) {
        solar_os_stream_close(&stream);
        return ESP_ERR_NOT_SUPPORTED;
    }
    current.block_align = (uint16_t)(
        current.channels * (current.bits_per_sample / 8U));
    const uint32_t frame_bytes = current.block_align;
    uint32_t target_bytes =
        (UINT32_MAX - AUDIO_WAV_HEADER_BYTES) / frame_bytes * frame_bytes;
    if (duration_ms != 0U) {
        const uint64_t target_frames =
            ((uint64_t)current.sample_rate * duration_ms) / 1000U;
        const uint64_t target_bytes64 = target_frames * frame_bytes;
        if (target_bytes64 > UINT32_MAX - AUDIO_WAV_HEADER_BYTES) {
            solar_os_stream_close(&stream);
            return ESP_ERR_INVALID_SIZE;
        }
        target_bytes = (uint32_t)target_bytes64;
    }

    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        SOLAR_OS_LOGW(TAG, "record file open failed path=%s errno=%d",
                      path, errno);
        solar_os_stream_close(&stream);
        return ESP_FAIL;
    }
    uint8_t header[AUDIO_WAV_HEADER_BYTES];
    audio_wav_build_header(header, &current);
    ret = audio_wav_write_exact(file, header, sizeof(header));

    uint8_t *source_buffer = NULL;
    int16_t *record_buffer = NULL;
    int16_t *monitor_buffer = NULL;
    if (ret == ESP_OK) {
        source_buffer = solar_os_memory_alloc(
            AUDIO_WAV_BUFFER_BYTES, SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
            "audio.wav.source");
        record_buffer = solar_os_memory_alloc(
            AUDIO_WAV_BUFFER_BYTES, SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
            "audio.wav.record");
        if (monitor_available) {
            monitor_buffer = solar_os_memory_alloc(
                AUDIO_WAV_BUFFER_BYTES, SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
                "audio.wav.monitor");
        }
        if (source_buffer == NULL || record_buffer == NULL ||
            (monitor_available && monitor_buffer == NULL)) {
            ret = ESP_ERR_NO_MEM;
        }
    }

    const solar_os_stream_audio_format_t record_format = {
        .sample_format = SOLAR_OS_STREAM_AUDIO_S16_LE,
        .sample_rate = current.sample_rate,
        .channels = current.channels,
        .bits_per_sample = 16U,
    };
    solar_os_audio_s16_converter_t record_converter = {0};
    solar_os_audio_s16_converter_t monitor_converter = {0};
    solar_os_audio_player_t *monitor_player = NULL;
    solar_os_stream_audio_format_t monitor_format = {0};
    const size_t source_frame_bytes =
        stream.audio.channels * sizeof(int16_t);
    size_t read_bytes = AUDIO_WAV_BUFFER_BYTES -
        (AUDIO_WAV_BUFFER_BYTES % source_frame_bytes);
    const size_t provider_bytes =
        stream.audio.frames_per_block * source_frame_bytes;
    if (provider_bytes > 0U && provider_bytes <= read_bytes) {
        read_bytes = provider_bytes;
    }
    const size_t converted_capacity =
        AUDIO_WAV_BUFFER_BYTES / sizeof(int16_t);
    const uint32_t progress_interval_ms = audio_wav_progress_interval_ms(options);
    int64_t next_progress_us = esp_timer_get_time() +
        ((int64_t)progress_interval_ms * 1000);
    bool cancelled = false;

    while (ret == ESP_OK && current.data_bytes < target_bytes) {
        if (audio_wav_should_cancel(options)) {
            cancelled = true;
            ret = ESP_ERR_TIMEOUT;
            break;
        }
        const bool monitor_enabled = audio_wav_should_monitor(options);
        if (monitor_enabled && monitor_player == NULL) {
            solar_os_audio_device_info_t monitor_device = {0};
            const solar_os_audio_player_options_t player_options = {
                .owner = owner,
                .requested_audio = {
                    .sample_format = SOLAR_OS_STREAM_AUDIO_S16_LE,
                    .bits_per_sample = 16U,
                },
                .volume = options->monitor_volume,
                .buffered = true,
                .external_buffer_bytes = 8U * 1024U,
                .internal_buffer_bytes = 8U * 1024U,
                .target_ms = 40U,
            };
            ret = solar_os_audio_player_create(
                &player_options, &monitor_player, &monitor_format,
                &monitor_device);
            if (ret != ESP_OK) {
                SOLAR_OS_LOGW(TAG, "record monitor start failed ret=%s",
                              esp_err_to_name(ret));
                break;
            }
            memset(&monitor_converter, 0, sizeof(monitor_converter));
            SOLAR_OS_LOGI(TAG,
                          "record monitor on device=%s stream=%s format=%" PRIu32
                          "Hz/%uch/%ubit volume=%u",
                          monitor_device.id, monitor_device.playback_stream,
                          monitor_format.sample_rate,
                          (unsigned)monitor_format.channels,
                          (unsigned)monitor_format.bits_per_sample,
                          (unsigned)options->monitor_volume);
            if (options->device != NULL) {
                options->device(false, &monitor_device, options->user);
            }
        } else if (!monitor_enabled && monitor_player != NULL) {
            solar_os_audio_player_destroy(monitor_player);
            monitor_player = NULL;
            memset(&monitor_converter, 0, sizeof(monitor_converter));
            SOLAR_OS_LOGI(TAG, "record monitor off");
        }
        size_t read_len = 0U;
        ret = solar_os_stream_read(&stream, source_buffer, read_bytes, 0U,
                                   &read_len);
        if (ret != ESP_OK || read_len == 0U ||
            (read_len % source_frame_bytes) != 0U) {
            ret = ret != ESP_OK ? ret : ESP_ERR_INVALID_SIZE;
            break;
        }
        const size_t source_frames = read_len / source_frame_bytes;
        if (monitor_player != NULL) {
            ret = audio_player_convert_block(
                monitor_player, &monitor_converter,
                (const int16_t *)source_buffer, source_frames,
                &stream.audio, &monitor_format, monitor_buffer,
                converted_capacity);
            if (ret != ESP_OK) {
                break;
            }
        }

        bool source_done = false;
        do {
            size_t output_samples = 0U;
            ret = solar_os_audio_s16_convert(
                &record_converter, (const int16_t *)source_buffer,
                source_frames, &stream.audio, &record_format,
                record_buffer, converted_capacity, &output_samples,
                &source_done);
            if (ret != ESP_OK) {
                break;
            }
            const size_t bytes_per_sample = current.bits_per_sample / 8U;
            size_t wanted_samples =
                (target_bytes - current.data_bytes) / bytes_per_sample;
            if (output_samples > wanted_samples) {
                output_samples = wanted_samples;
            }
            ret = audio_record_write_block(
                file, &current, options, record_buffer, output_samples);
        } while (ret == ESP_OK && !source_done &&
                 current.data_bytes < target_bytes);

        const int64_t now_us = esp_timer_get_time();
        if (ret == ESP_OK && now_us >= next_progress_us) {
            audio_wav_report_progress(options, &current, false, false);
            next_progress_us = now_us +
                ((int64_t)progress_interval_ms * 1000);
        }
    }

    audio_wav_build_header(header, &current);
    if (fseek(file, 0, SEEK_SET) != 0 ||
        audio_wav_write_exact(file, header, sizeof(header)) != ESP_OK ||
        fflush(file) != 0) {
        if (ret == ESP_OK || ret == ESP_ERR_TIMEOUT) {
            ret = ESP_FAIL;
        }
    }
    const int close_errno = errno;
    if (fclose(file) != 0 && (ret == ESP_OK || ret == ESP_ERR_TIMEOUT)) {
        ret = ESP_FAIL;
    }
    errno = close_errno;
    if (monitor_player != NULL) {
        if (ret == ESP_OK) {
            ret = solar_os_audio_player_finish(monitor_player, NULL);
        }
        solar_os_audio_player_destroy(monitor_player);
    }
    solar_os_memory_free(source_buffer);
    solar_os_memory_free(record_buffer);
    solar_os_memory_free(monitor_buffer);
    solar_os_stream_close(&stream);

    if (info != NULL) {
        *info = current;
    }
    audio_wav_report_progress(options, &current, true, cancelled);
    SOLAR_OS_LOGI(TAG,
             "record wav %s: bytes=%" PRIu32 " ms=%" PRIu32 " ret=%s",
             path, current.data_bytes, current.duration_ms,
             esp_err_to_name(ret));
    return ret;
}

esp_err_t solar_os_audio_record_wav(const char *path,
                                    uint32_t duration_ms,
                                    const solar_os_audio_wav_options_t *options,
                                    solar_os_audio_wav_info_t *info)
{
    return audio_record_wav_stream(path, duration_ms, options, info);
}

static bool audio_playback_use_buffered_player(void)
{
    /* Without external stacks, buffering would require two internal workers. */
    solar_os_task_admission_status_t status;
    solar_os_task_get_admission_status(&status);
    return status.external_stacks_supported;
}

static esp_err_t audio_play_wav_stream(const char *path,
                                       uint8_t volume,
                                       const solar_os_audio_wav_options_t *options,
                                       solar_os_audio_wav_info_t *info)
{
    if (path == NULL || path[0] == '\0' || !audio_volume_arg_valid(volume)) {
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }
    if (!solar_os_storage_is_mounted()) {
        return ESP_ERR_INVALID_STATE;
    }

    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return ESP_FAIL;
    }

    solar_os_audio_wav_info_t source;
    long data_offset = 0;
    esp_err_t ret = audio_wav_read_info_from_file(file, &source, &data_offset);
    if (ret != ESP_OK) {
        fclose(file);
        return ret;
    }
    if (source.data_bytes == 0U ||
        (source.bits_per_sample != 8U && source.bits_per_sample != 16U)) {
        fclose(file);
        return ESP_ERR_NOT_SUPPORTED;
    }
    uint64_t start_frames = options != NULL ?
        (uint64_t)options->start_ms * source.sample_rate / 1000U : 0U;
    const uint64_t total_frames = source.data_bytes / source.block_align;
    if (start_frames > total_frames) start_frames = total_frames;
    const uint32_t start_bytes = (uint32_t)(start_frames * source.block_align);
    if (fseek(file, data_offset + start_bytes, SEEK_SET) != 0) {
        fclose(file);
        return ESP_FAIL;
    }

    solar_os_audio_player_t *player = NULL;
    const solar_os_audio_player_options_t player_options = {
        .owner = options != NULL && options->owner != NULL ?
            options->owner : "aplay",
        .requested_audio = {
            .sample_format = SOLAR_OS_STREAM_AUDIO_S16_LE,
            .bits_per_sample = 16U,
        },
        .volume = volume,
        .buffered = audio_playback_use_buffered_player(),
        .external_buffer_bytes = SOLAR_OS_AUDIO_PLAYER_DEFAULT_BUFFER_BYTES,
        .internal_buffer_bytes = SOLAR_OS_AUDIO_PLAYER_DEFAULT_BUFFER_BYTES,
        .target_ms = SOLAR_OS_AUDIO_PLAYER_DEFAULT_TARGET_MS,
        .should_cancel = options != NULL ? options->should_cancel : NULL,
        .cancel_user = options != NULL ? options->user : NULL,
        .should_pause = options != NULL ? options->should_pause : NULL,
        .pause_user = options != NULL ? options->user : NULL,
        .samples = options != NULL ? options->samples : NULL,
        .user = options != NULL ? options->user : NULL,
    };
    solar_os_stream_audio_format_t output_format;
    solar_os_audio_device_info_t device;
    ret = solar_os_audio_player_create(
        &player_options, &player, &output_format, &device);
    if (ret != ESP_OK) {
        fclose(file);
        return ret;
    }
    if (options != NULL && options->device != NULL) {
        options->device(false, &device, options->user);
    }

    uint8_t *buffer = solar_os_memory_alloc(
        AUDIO_WAV_BUFFER_BYTES, SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
        "audio.wav.source");
    int16_t *output = solar_os_memory_alloc(
        AUDIO_WAV_BUFFER_BYTES, SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
        "audio.wav.output");
    if (buffer == NULL || output == NULL) {
        fclose(file);
        solar_os_memory_free(buffer);
        solar_os_memory_free(output);
        solar_os_audio_player_destroy(player);
        return ESP_ERR_NO_MEM;
    }

    const solar_os_stream_audio_format_t source_format = {
        .sample_format = SOLAR_OS_STREAM_AUDIO_S16_LE,
        .sample_rate = source.sample_rate,
        .channels = source.channels,
        .bits_per_sample = 16U,
    };
    solar_os_audio_s16_converter_t converter = {0};
    SOLAR_OS_LOGI(TAG,
                  "play wav opened source=%" PRIu32 "Hz/%uch/%ubit "
                  "output=%" PRIu32 "Hz/%uch/%ubit",
                  source.sample_rate, (unsigned)source.channels,
                  (unsigned)source.bits_per_sample,
                  output_format.sample_rate, (unsigned)output_format.channels,
                  (unsigned)output_format.bits_per_sample);

    solar_os_audio_wav_info_t progress = source;
    progress.data_bytes = start_bytes;
    progress.duration_ms = (uint32_t)(start_frames * 1000U / source.sample_rate);
    const uint32_t progress_interval_ms = audio_wav_progress_interval_ms(options);
    int64_t next_progress_us = esp_timer_get_time() + ((int64_t)progress_interval_ms * 1000);
    bool cancelled = false;

    while (progress.data_bytes < source.data_bytes) {
        if (audio_wav_should_cancel(options)) {
            cancelled = true;
            ret = ESP_ERR_TIMEOUT;
            break;
        }

        uint32_t chunk = source.data_bytes - progress.data_bytes;
        const uint32_t buffer_limit = source.bits_per_sample == 8U ?
            AUDIO_WAV_BUFFER_BYTES / 2U : AUDIO_WAV_BUFFER_BYTES;
        if (chunk > buffer_limit) {
            chunk = buffer_limit;
        }
        chunk -= chunk % source.block_align;
        if (chunk == 0) {
            break;
        }

        ret = audio_wav_read_exact(file, buffer, chunk);
        if (ret != ESP_OK) {
            break;
        }
        size_t playback_bytes = chunk;
        if (source.bits_per_sample == 8U) {
            int16_t *expanded = (int16_t *)buffer;
            for (size_t i = chunk; i > 0U; i--) {
                expanded[i - 1U] =
                    (int16_t)(((int32_t)buffer[i - 1U] - 128) * 256);
            }
            playback_bytes = chunk * sizeof(int16_t);
        }
        const size_t source_frames =
            playback_bytes / (source.channels * sizeof(int16_t));
        ret = audio_player_convert_block(
            player, &converter, (const int16_t *)buffer, source_frames,
            &source_format, &output_format, output,
            AUDIO_WAV_BUFFER_BYTES / sizeof(output[0]));
        if (ret != ESP_OK) {
            break;
        }

        progress.data_bytes += chunk;
        progress.duration_ms =
            (uint32_t)((((uint64_t)progress.data_bytes / progress.block_align) * 1000U) /
                       progress.sample_rate);

        const int64_t now_us = esp_timer_get_time();
        if (now_us >= next_progress_us) {
            audio_wav_report_progress(options, &progress, false, false);
            next_progress_us = now_us + ((int64_t)progress_interval_ms * 1000);
        }
    }

    if (ret == ESP_OK) {
        ret = solar_os_audio_player_finish(player, NULL);
    }
    solar_os_audio_player_destroy(player);

    const int close_errno = errno;
    fclose(file);
    errno = close_errno;
    solar_os_memory_free(buffer);
    solar_os_memory_free(output);

    if (info != NULL) {
        *info = progress;
    }
    audio_wav_report_progress(options, &progress, true, cancelled);
    SOLAR_OS_LOGI(TAG,
             "play wav %s: bytes=%" PRIu32 "/%" PRIu32 " ms=%" PRIu32 " ret=%s",
             path,
             progress.data_bytes,
             source.data_bytes,
             progress.duration_ms,
             esp_err_to_name(ret));
    return ret;
}

esp_err_t solar_os_audio_play_wav(const char *path,
                                  uint8_t volume,
                                  const solar_os_audio_wav_options_t *options,
                                  solar_os_audio_wav_info_t *info)
{
    return audio_play_wav_stream(path, volume, options, info);
}

#if SOLAR_OS_PACKAGE_SERVICE_AUDIO_CODECS
static void audio_mp3_advance_time(size_t frames, uint32_t rate, uint64_t *us,
                                    uint32_t *remainder, uint32_t *previous_rate)
{
    if (*previous_rate != rate) *remainder = 0;
    uint64_t ticks = (uint64_t)frames * 1000000U + *remainder;
    *us += ticks / rate;
    *remainder = ticks % rate;
    *previous_rate = rate;
}

static esp_err_t audio_mp3_seek_frame(FILE *file, solar_os_audio_mp3_decoder_t *decoder,
                                      uint8_t *input, uint64_t target_us,
                                      const solar_os_audio_wav_options_t *options,
                                      uint64_t *source_us, uint32_t *remainder, uint32_t *rate)
{
    /* A bounded sliding frame index. Header scanning avoids synthesis of the
     * whole prefix, including for VBR. Only the reservoir/filter warm-up is
     * decoded. Keep this transient index out of internal SRAM/task stacks. */
    enum { HISTORY = 512, WARMUP_FRAMES = 32 };
    typedef struct { long offset; uint64_t time, data; uint32_t remainder, rate; } point_t;
    if (!target_us) return ESP_OK;
    point_t *points = audio_heap_alloc(HISTORY * sizeof(*points));
    if (!points) {
        SOLAR_OS_LOGW(TAG, "MP3 seek index unavailable; using sequential decode");
        return ESP_OK;
    }
    size_t input_len = 0, count = 0, next = 0;
    bool eof = false;
    uint64_t time = 0;
    uint64_t main_data = 0;
    uint32_t fraction = 0, previous_rate = 0;
    int64_t yielded = esp_timer_get_time();
    esp_err_t err = ESP_OK;
    while (time < target_us) {
        if (audio_wav_should_cancel(options)) { err = ESP_ERR_TIMEOUT; break; }
        err = audio_mp3_fill_input(file, input, &input_len, &eof);
        if (err != ESP_OK || (!input_len && eof)) break;
        long offset = ftell(file);
        if (offset < 0) { err = ESP_FAIL; break; }
        offset -= (long)input_len;
        solar_os_audio_decoded_frame_t frame;
        size_t consumed = 0;
        err = solar_os_audio_mp3_scan(decoder, input, input_len, &consumed, &frame);
        if (err != ESP_OK) break;
        if (frame.frames) {
            points[next] = (point_t){offset, time, main_data, fraction, previous_rate};
            next = (next + 1) % HISTORY;
            if (count < HISTORY) count++;
            audio_mp3_advance_time(frame.frames, frame.format.sample_rate,
                                    &time, &fraction, &previous_rate);
            main_data += frame.main_data_bytes;
        }
        if (!consumed) {
            if (!eof && input_len < AUDIO_MP3_INPUT_BUFFER_BYTES) continue;
            consumed = input_len ? 1U : 0U;
        }
        audio_mp3_consume_input(input, &input_len, consumed);
        if (esp_timer_get_time() - yielded >= 10000) {
            vTaskDelay(1);
            yielded = esp_timer_get_time();
        }
    }
    if (err == ESP_OK && count) {
        /* At least 32 frames and 1 KiB of actual reservoir payload where
         * available, not side-info/padding. Extremely low-bitrate MPEG-2 MP3
         * files may use all 512 entries. */
        size_t back = count < WARMUP_FRAMES ? count : WARMUP_FRAMES;
        const point_t latest = points[(next + HISTORY - 1) % HISTORY];
        while (back < count &&
               latest.data - points[(next + HISTORY - back) % HISTORY].data < 1024)
            back++;
        point_t start = points[(next + HISTORY - back) % HISTORY];
        if (fseek(file, start.offset, SEEK_SET) != 0) err = ESP_FAIL;
        else {
            *source_us = start.time;
            *remainder = start.remainder;
            *rate = start.rate;
        }
    }
    solar_os_audio_mp3_decoder_reset(decoder);
    solar_os_memory_free(points);
    return err;
}

static esp_err_t audio_play_mp3_stream(const char *path,
                                       uint8_t volume,
                                       const solar_os_audio_wav_options_t *options,
                                       solar_os_audio_wav_info_t *info)
{
    if (path == NULL || path[0] == '\0' || !audio_volume_arg_valid(volume)) {
        errno = EINVAL;
        return ESP_ERR_INVALID_ARG;
    }
    if (!solar_os_storage_is_mounted()) {
        return ESP_ERR_INVALID_STATE;
    }

    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return ESP_FAIL;
    }

    esp_err_t ret = audio_mp3_seek_payload(file);
    if (ret != ESP_OK) {
        fclose(file);
        return ret;
    }

    solar_os_audio_player_t *player = NULL;
    solar_os_stream_audio_format_t output_format;
    const solar_os_audio_player_options_t player_options = {
        .owner = options != NULL && options->owner != NULL ?
            options->owner : "aplay",
        .requested_audio = {
            .sample_format = SOLAR_OS_STREAM_AUDIO_S16_LE,
            .bits_per_sample = 16U,
        },
        .volume = volume,
        .buffered = audio_playback_use_buffered_player(),
        .external_buffer_bytes = SOLAR_OS_AUDIO_PLAYER_DEFAULT_BUFFER_BYTES,
        .internal_buffer_bytes = SOLAR_OS_AUDIO_PLAYER_DEFAULT_BUFFER_BYTES,
        .target_ms = SOLAR_OS_AUDIO_PLAYER_DEFAULT_TARGET_MS,
        .should_cancel = options != NULL ? options->should_cancel : NULL,
        .cancel_user = options != NULL ? options->user : NULL,
        .should_pause = options != NULL ? options->should_pause : NULL,
        .pause_user = options != NULL ? options->user : NULL,
        .samples = options != NULL ? options->samples : NULL,
        .user = options != NULL ? options->user : NULL,
    };
    solar_os_audio_device_info_t device;
    ret = solar_os_audio_player_create(
        &player_options, &player, &output_format, &device);
    if (ret != ESP_OK) {
        fclose(file);
        return ret;
    }
    if (options != NULL && options->device != NULL) {
        options->device(false, &device, options->user);
    }

    solar_os_audio_mp3_decoder_t *decoder = NULL;
    ret = solar_os_audio_mp3_decoder_create(&decoder);
    uint8_t *input = audio_heap_alloc(AUDIO_MP3_INPUT_BUFFER_BYTES);
    int16_t *decoded = audio_heap_alloc(
        sizeof(*decoded) * SOLAR_OS_AUDIO_MP3_MAX_PCM_SAMPLES);
    int16_t *output = audio_heap_alloc(AUDIO_WAV_BUFFER_BYTES);
    int16_t *playback = audio_heap_alloc(AUDIO_WAV_BUFFER_BYTES);
    if (ret != ESP_OK || input == NULL || decoded == NULL || output == NULL || playback == NULL) {
        if (input == NULL) {
            audio_log_heap_nomem("mp3 input", AUDIO_MP3_INPUT_BUFFER_BYTES);
        }
        if (decoded == NULL) {
            audio_log_heap_nomem(
                "mp3 decoded",
                sizeof(*decoded) * SOLAR_OS_AUDIO_MP3_MAX_PCM_SAMPLES);
        }
        if (output == NULL) {
            audio_log_heap_nomem("mp3 output", AUDIO_WAV_BUFFER_BYTES);
        }
        if (playback == NULL) {
            audio_log_heap_nomem("mp3 playback", AUDIO_WAV_BUFFER_BYTES);
        }
        fclose(file);
        solar_os_audio_mp3_decoder_destroy(decoder);
        solar_os_memory_free(input);
        solar_os_memory_free(decoded);
        solar_os_memory_free(output);
        solar_os_memory_free(playback);
        solar_os_audio_player_destroy(player);
        return ESP_ERR_NO_MEM;
    }

    bool cancelled = false;
    solar_os_audio_wav_info_t progress;
    audio_mp3_fill_output_info(&progress, &output_format, 0U);
    size_t input_len = 0;
    bool eof = false;
    bool decoded_any = false;
    size_t playback_samples = 0;
    uint64_t source_us = 0;
    uint32_t source_remainder = 0, source_rate = 0;
    const uint64_t start_us = options != NULL ? (uint64_t)options->start_ms * 1000U : 0U;
    ret = audio_mp3_seek_frame(file, decoder, input, start_us, options, &source_us,
                                &source_remainder, &source_rate);
    cancelled = ret == ESP_ERR_TIMEOUT;
    progress.data_bytes = (uint32_t)((start_us * output_format.sample_rate / 1000000U) *
                                     progress.block_align);
    progress.duration_ms = (uint32_t)(start_us / 1000U);
    solar_os_audio_s16_converter_t converter = {0};
    const uint32_t progress_interval_ms = audio_wav_progress_interval_ms(options);
    int64_t next_progress_us = esp_timer_get_time() + ((int64_t)progress_interval_ms * 1000);

    solar_os_work_budget_t work;
    solar_os_work_begin(&work);
    while (ret == ESP_OK) {
        solar_os_work_checkpoint(&work);
        if (audio_wav_should_cancel(options)) {
            cancelled = true;
            ret = ESP_ERR_TIMEOUT;
            break;
        }

        ret = audio_mp3_fill_input(file, input, &input_len, &eof);
        if (ret != ESP_OK) {
            break;
        }
        if (input_len == 0 && eof) {
            ret = decoded_any ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
            break;
        }

        solar_os_audio_decoded_frame_t frame;
        size_t consumed = 0U;
        ret = solar_os_audio_mp3_decode(
            decoder, input, input_len, &consumed, decoded,
            SOLAR_OS_AUDIO_MP3_MAX_PCM_SAMPLES, &frame);
        if (ret != ESP_OK) {
            break;
        }
        if (frame.source_frames > 0U) {
            if (frame.frames > 0U) decoded_any = true;
            size_t skip = source_us < start_us ?
                (size_t)((start_us - source_us) * frame.format.sample_rate / 1000000U) : 0U;
            if (skip > frame.frames) skip = frame.frames;
            audio_mp3_advance_time(frame.source_frames, frame.format.sample_rate,
                                    &source_us, &source_remainder, &source_rate);
            frame.frames -= skip;
            if (frame.frames == 0U) {
                audio_mp3_consume_input(input, &input_len, consumed);
                /* Prefix decoding has no sink backpressure. Let idle/system
                 * tasks run and keep long seeks watchdog-safe. */
                vTaskDelay(1);
                continue;
            }
            const int16_t *frame_samples = decoded + skip * frame.format.channels;
            bool source_done = false;
            do {
                if (audio_wav_should_cancel(options)) {
                    cancelled = true;
                    ret = ESP_ERR_TIMEOUT;
                    break;
                }

                size_t out_samples = 0U;
                ret = solar_os_audio_s16_convert(
                    &converter,
                    frame_samples,
                    frame.frames,
                    &frame.format,
                    &output_format,
                    output,
                    AUDIO_MP3_OUTPUT_SAMPLES_MAX,
                    &out_samples,
                    &source_done);
                if (ret != ESP_OK || out_samples == 0U ||
                    (out_samples % output_format.channels) != 0U) {
                    if (ret == ESP_OK) {
                        ret = ESP_ERR_INVALID_RESPONSE;
                    }
                    break;
                }

                const size_t out_bytes = out_samples * sizeof(output[0]);
                ret = audio_mp3_playback_append(player,
                                                &output_format,
                                                playback,
                                                &playback_samples,
                                                output,
                                                out_samples);
                if (ret != ESP_OK) {
                    break;
                }

                progress.data_bytes += (uint32_t)out_bytes;
                progress.duration_ms =
                    (uint32_t)((((uint64_t)progress.data_bytes / progress.block_align) * 1000U) /
                               progress.sample_rate);
            } while (!source_done);

            if (ret != ESP_OK) {
                break;
            }

            const int64_t now_us = esp_timer_get_time();
            if (now_us >= next_progress_us) {
                audio_wav_report_progress(options, &progress, false, false);
                next_progress_us = now_us + ((int64_t)progress_interval_ms * 1000);
            }
        }

        if (consumed == 0) {
            if (!eof && input_len < AUDIO_MP3_INPUT_BUFFER_BYTES) {
                continue;
            }
            consumed = input_len > 0 ? 1U : 0U;
        }
        audio_mp3_consume_input(input, &input_len, consumed);
    }

    if (ret == ESP_OK && source_us < start_us) {
        /* A request past EOF produces no samples and reports the real end. */
        progress.duration_ms = (uint32_t)(source_us / 1000U);
        progress.data_bytes = (uint32_t)((source_us * output_format.sample_rate / 1000000U) *
                                         progress.block_align);
    }

    if (ret == ESP_OK) {
        ret = audio_mp3_playback_flush(
            player, &output_format, playback, &playback_samples, true);
    }
    if (ret == ESP_OK) {
        ret = solar_os_audio_player_finish(player, NULL);
    }
    solar_os_audio_player_destroy(player);

    {
        const int close_errno = errno;
        fclose(file);
        errno = close_errno;
    }
    solar_os_audio_mp3_decoder_destroy(decoder);
    solar_os_memory_free(input);
    solar_os_memory_free(decoded);
    solar_os_memory_free(output);
    solar_os_memory_free(playback);

    if (info != NULL) {
        *info = progress;
    }
    audio_wav_report_progress(options, &progress, true, cancelled);
    SOLAR_OS_LOGI(TAG,
             "play mp3 %s: bytes=%" PRIu32 " ms=%" PRIu32 " ret=%s",
             path,
             progress.data_bytes,
             progress.duration_ms,
             esp_err_to_name(ret));
    return ret;
}

esp_err_t solar_os_audio_play_mp3(const char *path,
                                  uint8_t volume,
                                  const solar_os_audio_wav_options_t *options,
                                  solar_os_audio_wav_info_t *info)
{
    return audio_play_mp3_stream(path, volume, options, info);
}
#endif

esp_err_t solar_os_audio_file_play(const char *path, uint32_t format, uint8_t volume,
                                   const solar_os_audio_wav_options_t *options,
                                   solar_os_audio_file_info_v1_t *info)
{
    switch (format) {
    case SOLAR_OS_AUDIO_FORMAT_WAV:
        return solar_os_audio_play_wav(path, volume, options, info);
    case SOLAR_OS_AUDIO_FORMAT_MP3:
#if SOLAR_OS_PACKAGE_SERVICE_AUDIO_CODECS
        return solar_os_audio_play_mp3(path, volume, options, info);
#else
        return ESP_ERR_NOT_SUPPORTED;
#endif
    default:
        return ESP_ERR_INVALID_ARG;
    }
}

void solar_os_audio_get_status(solar_os_audio_status_t *status)
{
    if (status == NULL) {
        return;
    }

#if !SOLAR_OS_AUDIO_BACKEND_PACKAGE
    *status = (solar_os_audio_status_t){
        .initialized = solar_os_audio_output_available(),
        .sample_rate = 0U,
        .channels = 0U,
        .bits_per_sample = 0U,
        .volume = audio_global_volume,
        .mic_gain_db = 0.0f,
        .i2s_port = -1,
        .mclk_pin = -1,
        .bclk_pin = -1,
        .ws_pin = -1,
        .din_pin = -1,
        .dout_pin = -1,
        .pa_pin = -1,
        .output_codec = "-",
        .input_codec = "-",
    };
#else
    solar_os_board_audio_status_t board_status;
    solar_os_board_audio_get_status(&board_status);

    status->initialized =
        board_status.initialized || solar_os_audio_output_available();
    status->sample_rate = board_status.sample_rate;
    status->channels = board_status.channels;
    status->bits_per_sample = board_status.bits_per_sample;
    status->volume = audio_global_volume;
    status->mic_gain_db = board_status.mic_gain_db;
    status->i2s_port = board_status.i2s_port;
    status->mclk_pin = board_status.mclk_pin;
    status->bclk_pin = board_status.bclk_pin;
    status->ws_pin = board_status.ws_pin;
    status->din_pin = board_status.din_pin;
    status->dout_pin = board_status.dout_pin;
    status->pa_pin = board_status.pa_pin;
    status->output_codec = board_status.output_codec;
    status->input_codec = board_status.input_codec;
#endif

    if (status->sample_rate == 0U) {
        solar_os_audio_device_info_t output;
        if (audio_get_available_output(&output)) {
            status->sample_rate = output.native_format.sample_rate;
            status->channels = output.native_format.channels;
            status->bits_per_sample = output.native_format.bits_per_sample;
        }
    }
}
