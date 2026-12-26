#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#define SOLAR_OS_STREAM_MAX 48
#define SOLAR_OS_STREAM_ID_MAX 48
#define SOLAR_OS_STREAM_PROVIDER_MAX 20
#define SOLAR_OS_STREAM_DEVICE_MAX 16
#define SOLAR_OS_STREAM_UNIT_MAX 16
#define SOLAR_OS_STREAM_FORMAT_MAX 24
#define SOLAR_OS_STREAM_SUMMARY_MAX 64
#define SOLAR_OS_STREAM_OWNER_MAX 24
#define SOLAR_OS_STREAM_CSV_HEADER_MAX 96
#define SOLAR_OS_STREAM_CSV_LINE_MAX 256
#define SOLAR_OS_STREAM_CHANGE_KEY_MAX 96
#define SOLAR_OS_STREAM_RECORD_FIELDS_MAX 16
#define SOLAR_OS_STREAM_RECORD_FIELD_NAME_MAX 40

typedef enum {
    SOLAR_OS_STREAM_TYPE_SCALAR,
    SOLAR_OS_STREAM_TYPE_EVENT,
    SOLAR_OS_STREAM_TYPE_BYTES,
    SOLAR_OS_STREAM_TYPE_AUDIO,
    SOLAR_OS_STREAM_TYPE_VIDEO,
    SOLAR_OS_STREAM_TYPE_RECORD,
} solar_os_stream_type_t;

typedef enum {
    SOLAR_OS_STREAM_DIRECTION_SOURCE,
    SOLAR_OS_STREAM_DIRECTION_SINK,
    SOLAR_OS_STREAM_DIRECTION_DUPLEX,
} solar_os_stream_direction_t;

typedef enum {
    SOLAR_OS_STREAM_SHARING_SHARED,
    SOLAR_OS_STREAM_SHARING_EXCLUSIVE,
    SOLAR_OS_STREAM_SHARING_FANOUT,
    SOLAR_OS_STREAM_SHARING_MIXED,
} solar_os_stream_sharing_t;

typedef enum {
    SOLAR_OS_STREAM_AUDIO_S16_LE,
} solar_os_stream_audio_sample_format_t;

typedef struct {
    solar_os_stream_audio_sample_format_t sample_format;
    uint32_t sample_rate;
    uint8_t channels;
    uint8_t bits_per_sample;
    uint16_t frames_per_block;
} solar_os_stream_audio_format_t;

typedef enum {
    SOLAR_OS_STREAM_VIDEO_JPEG,
} solar_os_stream_video_codec_t;

typedef struct {
    solar_os_stream_video_codec_t codec;
    uint16_t width;
    uint16_t height;
    uint8_t jpeg_quality; /* 0 in open options selects the provider default. */
} solar_os_stream_video_format_t;

typedef struct {
    const uint8_t *data;
    size_t length;
    uint16_t width;
    uint16_t height;
    uint64_t timestamp_us;
} solar_os_stream_video_frame_t;

typedef struct {
    char id[SOLAR_OS_STREAM_ID_MAX];
    char provider[SOLAR_OS_STREAM_PROVIDER_MAX];
    char device[SOLAR_OS_STREAM_DEVICE_MAX];
    solar_os_stream_type_t type;
    solar_os_stream_direction_t direction;
    solar_os_stream_sharing_t sharing;
    char unit[SOLAR_OS_STREAM_UNIT_MAX];
    char format[SOLAR_OS_STREAM_FORMAT_MAX];
    char summary[SOLAR_OS_STREAM_SUMMARY_MAX];
    union {
        solar_os_stream_audio_format_t audio;
        solar_os_stream_video_format_t video;
    };
    uint32_t active_handles;
    char owner[SOLAR_OS_STREAM_OWNER_MAX];
    uint64_t read_units;
    uint64_t written_units;
    uint32_t overruns;
    uint32_t underruns;
    /* Optional inclusive bounds for a single native float32 command.
     * The registry rejects non-finite/out-of-range writes before the provider. */
    bool has_scalar_range;
    float scalar_minimum;
    float scalar_maximum;
} solar_os_stream_info_t;

typedef struct {
    uint32_t window_ms;
    uint32_t timeout_ms;
} solar_os_stream_read_options_t;

typedef struct {
    bool has_data;
    bool time_valid;
    uint64_t time_ms;
    uint64_t uptime_ms;
    char line[SOLAR_OS_STREAM_CSV_LINE_MAX];
    char change_key[SOLAR_OS_STREAM_CHANGE_KEY_MAX];
} solar_os_stream_csv_record_t;

typedef struct solar_os_stream_handle {
    char id[SOLAR_OS_STREAM_ID_MAX];
    solar_os_stream_type_t type;
    solar_os_stream_direction_t direction;
    int slot;
    uint32_t generation;
    void *context;
    uintptr_t private_data[2];
    union {
        solar_os_stream_audio_format_t audio;
        solar_os_stream_video_format_t video;
    };
    solar_os_stream_video_frame_t *leased_frame;
} solar_os_stream_handle_t;

#define SOLAR_OS_STREAM_HANDLE_INIT { \
    .id = "", \
    .type = SOLAR_OS_STREAM_TYPE_SCALAR, \
    .direction = SOLAR_OS_STREAM_DIRECTION_SOURCE, \
    .slot = -1, \
    .generation = 0, \
    .context = NULL, \
    .private_data = {0}, \
    .audio = {0}, \
}

typedef struct {
    solar_os_stream_direction_t direction;
    uint32_t timeout_ms;
    union {
        solar_os_stream_audio_format_t requested_audio;
        solar_os_stream_video_format_t requested_video;
    };
} solar_os_stream_open_options_t;

typedef esp_err_t (*solar_os_stream_open_fn)(
    void *user,
    const char *owner,
    const solar_os_stream_open_options_t *options,
    solar_os_stream_handle_t *handle);
typedef void (*solar_os_stream_close_fn)(void *user,
                                         solar_os_stream_handle_t *handle);
typedef esp_err_t (*solar_os_stream_read_fn)(void *user,
                                             solar_os_stream_handle_t *handle,
                                             void *data,
                                             size_t len,
                                             uint32_t timeout_ms,
                                             size_t *read_len);
typedef esp_err_t (*solar_os_stream_write_fn)(void *user,
                                              solar_os_stream_handle_t *handle,
                                              const void *data,
                                              size_t len,
                                              uint32_t timeout_ms,
                                              size_t *written);
typedef esp_err_t (*solar_os_stream_read_scalar_fn)(
    void *user,
    const solar_os_stream_read_options_t *options,
    float *value);
typedef struct {
    float value;
    uint64_t uptime_ms; /* Acquisition time, not time of reading a cached value. */
} solar_os_stream_scalar_sample_t;

/* A record has a stable schema and one timestamp for the provider snapshot.
 * Optional fields are indicated by a validity bit per schema index. */
typedef struct {
    char name[SOLAR_OS_STREAM_RECORD_FIELD_NAME_MAX];
    char unit[SOLAR_OS_STREAM_UNIT_MAX];
    char type; /* f32 ('f') or i32 ('i') */
} solar_os_stream_record_field_t;
typedef struct {
    uint32_t count;
    solar_os_stream_record_field_t fields[SOLAR_OS_STREAM_RECORD_FIELDS_MAX];
} solar_os_stream_record_schema_t;
typedef union { float real; int32_t integer; } solar_os_stream_record_value_t;
typedef struct {
    uint64_t timestamp_us;
    uint32_t valid;
    solar_os_stream_record_value_t values[SOLAR_OS_STREAM_RECORD_FIELDS_MAX];
} solar_os_stream_record_t;
typedef esp_err_t (*solar_os_stream_read_record_fn)(void *user,
    const solar_os_stream_read_options_t *options, solar_os_stream_record_t *record);
typedef esp_err_t (*solar_os_stream_write_record_fn)(void *user,
    solar_os_stream_handle_t *handle, const solar_os_stream_record_t *record);
/* Optional local scalar-command envelope. A sink checks this monotonic
 * deadline after any blocking status acquisition and before actuation. */
typedef struct {
    float value;
    uint64_t valid_until_us;
} solar_os_stream_scalar_command_t;
typedef esp_err_t (*solar_os_stream_read_scalar_sample_fn)(void *user,
    const solar_os_stream_read_options_t *options, solar_os_stream_scalar_sample_t *sample);
typedef esp_err_t (*solar_os_stream_csv_header_fn)(void *user,
                                                   char *header,
                                                   size_t header_len);
typedef esp_err_t (*solar_os_stream_read_csv_fn)(
    void *user,
    solar_os_stream_handle_t *handle,
    const solar_os_stream_read_options_t *options,
    solar_os_stream_csv_record_t *record);

typedef struct {
    solar_os_stream_info_t info;
    solar_os_stream_open_fn open;
    solar_os_stream_close_fn close;
    solar_os_stream_read_fn read;
    solar_os_stream_write_fn write;
    solar_os_stream_read_scalar_fn read_scalar;
    /* Optional acquisition timestamp for feedback consumers. */
    solar_os_stream_read_scalar_sample_fn read_scalar_sample;
    /* Optional compatibility adapters. New consumers use typed reads. */
    solar_os_stream_csv_header_fn csv_header;
    solar_os_stream_read_csv_fn read_csv;
    esp_err_t (*acquire_frame)(void *user, solar_os_stream_handle_t *handle,
                               solar_os_stream_video_frame_t *frame);
    esp_err_t (*release_frame)(void *user, solar_os_stream_handle_t *handle,
                               solar_os_stream_video_frame_t *frame);
    /* Optional error-reporting close. Failure keeps the handle open. */
    esp_err_t (*close_checked)(void *user, solar_os_stream_handle_t *handle);
    /* Optional non-consuming observation alongside an exclusive owner.
     * Preserve the producer's acquisition time and estimator state. */
    solar_os_stream_read_scalar_sample_fn observe_scalar_sample;
    /* Schema storage remains valid and immutable while registered. A record
     * view may also supplement an existing typed byte stream. */
    const solar_os_stream_record_schema_t *record_schema;
    solar_os_stream_read_record_fn read_record;
    solar_os_stream_write_record_fn write_record;
    void *user;
} solar_os_stream_driver_t;

esp_err_t solar_os_stream_init(void);
/* No fallback: an untimestamped provider returns ESP_ERR_NOT_SUPPORTED. */
esp_err_t solar_os_stream_read_scalar_sample(solar_os_stream_handle_t *handle,
    const solar_os_stream_read_options_t *options, solar_os_stream_scalar_sample_t *sample);
/* Pins the provider for this call without opening/claiming the endpoint.
 * NOT_SUPPORTED means a normal source handle is required instead. */
esp_err_t solar_os_stream_observe_scalar_sample(const char *id,
    const solar_os_stream_read_options_t *options, solar_os_stream_scalar_sample_t *sample);
esp_err_t solar_os_stream_record_schema(const char *id, solar_os_stream_record_schema_t *schema);
esp_err_t solar_os_stream_read_record(const char *id, const solar_os_stream_read_options_t *options,
    solar_os_stream_record_t *record);
esp_err_t solar_os_stream_write_record(solar_os_stream_handle_t *handle, const solar_os_stream_record_t *record);
esp_err_t solar_os_stream_compose(const char *id, size_t count, const char *const *fields, const char *const *sources);
esp_err_t solar_os_stream_uncompose(const char *id);
esp_err_t solar_os_stream_register(const solar_os_stream_driver_t *driver);
/* Publish the related endpoints together when every ID and slot is available. */
esp_err_t solar_os_stream_register_many(const solar_os_stream_driver_t *drivers, size_t count);
esp_err_t solar_os_stream_unregister(const char *id);
/* Remove related endpoints atomically; a busy or missing endpoint removes none. */
esp_err_t solar_os_stream_unregister_many(const char *const *ids, size_t count);
/* Remove matching registrations together. Endpoints that already disappeared
 * or were replaced by another provider are ignored. */
esp_err_t solar_os_stream_unregister_many_owned(const char *const *ids, const void *const *users, size_t count);
size_t solar_os_stream_count(void);
bool solar_os_stream_get(size_t index, solar_os_stream_info_t *info);
esp_err_t solar_os_stream_get_info(const char *id, solar_os_stream_info_t *info);
esp_err_t solar_os_stream_set_unit(const char *id, const char *unit);
const char *solar_os_stream_type_name(solar_os_stream_type_t type);
const char *solar_os_stream_direction_name(solar_os_stream_direction_t direction);
const char *solar_os_stream_sharing_name(solar_os_stream_sharing_t sharing);
const char *solar_os_stream_audio_sample_format_name(
    solar_os_stream_audio_sample_format_t format);

/* Initialize handles with SOLAR_OS_STREAM_HANDLE_INIT. An open handle must
 * not be copied or reopened; release its frame and close it first. */
esp_err_t solar_os_stream_open_ex(const char *id,
                                  const char *owner,
                                  const solar_os_stream_open_options_t *options,
                                  solar_os_stream_handle_t *handle);
/* Checks the endpoint type under the registry lock before selecting an option
 * union or pinning a provider. A concurrent replacement cannot reinterpret it. */
esp_err_t solar_os_stream_open_typed(const char *id, const char *owner,
    solar_os_stream_type_t expected_type, const solar_os_stream_open_options_t *options,
    solar_os_stream_handle_t *handle);
esp_err_t solar_os_stream_open(const char *id,
                               const char *owner,
                               solar_os_stream_handle_t *handle);
void solar_os_stream_close(solar_os_stream_handle_t *handle);
esp_err_t solar_os_stream_close_ex(solar_os_stream_handle_t *handle);
/* One frame per handle; release the same frame object before closing or
 * acquiring again. Frame bytes stay provider-owned and must not be copied
 * into an unbounded queue. A handle is used by one reader task. */
esp_err_t solar_os_stream_acquire_frame(solar_os_stream_handle_t *handle,
                                       solar_os_stream_video_frame_t *frame);
esp_err_t solar_os_stream_release_frame(solar_os_stream_handle_t *handle,
                                       solar_os_stream_video_frame_t *frame);
bool solar_os_stream_handle_valid(const solar_os_stream_handle_t *handle);
/* Copy registry information and the media format of an open handle. */
esp_err_t solar_os_stream_handle_info(const solar_os_stream_handle_t *handle, solar_os_stream_info_t *info);
esp_err_t solar_os_stream_read(solar_os_stream_handle_t *handle,
                               void *data,
                               size_t len,
                               uint32_t timeout_ms,
                               size_t *read_len);
esp_err_t solar_os_stream_write(solar_os_stream_handle_t *handle,
                                const void *data,
                                size_t len,
                                uint32_t timeout_ms,
                                size_t *written);

esp_err_t solar_os_stream_csv_header(const solar_os_stream_info_t *info,
                                     char *header,
                                     size_t header_len);
esp_err_t solar_os_stream_read_csv(solar_os_stream_handle_t *handle,
                                   const solar_os_stream_read_options_t *options,
                                   solar_os_stream_csv_record_t *record);
esp_err_t solar_os_stream_read_scalar(
    solar_os_stream_handle_t *handle,
    const solar_os_stream_read_options_t *options,
    float *value);
