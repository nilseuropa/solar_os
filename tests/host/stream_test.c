#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "solar_os_audio_output.h"
#include "solar_os_stream.h"

size_t strlcpy(char *dst, const char *src, size_t size)
{
    const size_t len = strlen(src);
    if (size > 0U) {
        const size_t copy = len < size - 1U ? len : size - 1U;
        memcpy(dst, src, copy);
        dst[copy] = '\0';
    }
    return len;
}

uint64_t solar_os_time_uptime_ms(void)
{
    return 1234U;
}

esp_err_t solar_os_time_get_utc_epoch_ms(uint64_t *epoch_ms)
{
    *epoch_ms = 5678U;
    return ESP_OK;
}

static esp_err_t read_scalar(void *user,
                             const solar_os_stream_read_options_t *options,
                             float *value)
{
    (void)options;
    *value = *(const float *)user;
    return ESP_OK;
}

static esp_err_t read_sample(void *user,
    const solar_os_stream_read_options_t *options, solar_os_stream_scalar_sample_t *sample)
{
    esp_err_t err = read_scalar(user, options, &sample->value);
    sample->uptime_ms = 1000; /* Cached acquisition time must survive the read. */
    return err;
}
static esp_err_t observe_sample(void *user,const solar_os_stream_read_options_t *options,
    solar_os_stream_scalar_sample_t *sample)
{
    /* Both single and grouped removal must pin provider lifetime. */
    const char *ids[]={"sensor0"};
    assert(solar_os_stream_unregister("sensor0")==ESP_ERR_INVALID_STATE);
    assert(solar_os_stream_unregister_many(ids,1)==ESP_ERR_INVALID_STATE);
    return read_sample(user,options,sample);
}

static esp_err_t write_audio(void *user,
                             solar_os_stream_handle_t *handle,
                             const void *data,
                             size_t len,
                             uint32_t timeout_ms,
                             size_t *written)
{
    (void)handle;
    (void)data;
    (void)timeout_ms;
    *(size_t *)user += len;
    *written = len;
    return ESP_OK;
}

static esp_err_t open_audio(void *user,
                            const char *owner,
                            const solar_os_stream_open_options_t *options,
                            solar_os_stream_handle_t *handle)
{
    (void)user;
    (void)owner;
    if (options->requested_audio.channels != 0U) {
        handle->audio.channels = options->requested_audio.channels;
    }
    return ESP_OK;
}

static solar_os_stream_driver_t scalar_driver(float *value)
{
    solar_os_stream_driver_t driver = {
        .info = {
            .type = SOLAR_OS_STREAM_TYPE_SCALAR,
            .direction = SOLAR_OS_STREAM_DIRECTION_SOURCE,
            .sharing = SOLAR_OS_STREAM_SHARING_SHARED,
        },
        .read_scalar = read_scalar,
        .user = value,
    };
    strcpy(driver.info.id, "sensor0");
    strcpy(driver.info.provider, "test");
    strcpy(driver.info.device, "device0");
    strcpy(driver.info.unit, "C");
    strcpy(driver.info.format, "f32");
    strcpy(driver.info.summary, "test sensor");
    return driver;
}

static solar_os_stream_driver_t audio_driver(size_t *bytes)
{
    solar_os_stream_driver_t driver = {
        .info = {
            .type = SOLAR_OS_STREAM_TYPE_AUDIO,
            .direction = SOLAR_OS_STREAM_DIRECTION_SINK,
            .sharing = SOLAR_OS_STREAM_SHARING_EXCLUSIVE,
            .audio = {
                .sample_format = SOLAR_OS_STREAM_AUDIO_S16_LE,
                .sample_rate = 16000U,
                .channels = 2U,
                .bits_per_sample = 16U,
                .frames_per_block = 4U,
            },
        },
        .open = open_audio,
        .write = write_audio,
        .user = bytes,
    };
    strcpy(driver.info.id, "audio0.playback");
    strcpy(driver.info.provider, "test");
    strcpy(driver.info.device, "audio0");
    strcpy(driver.info.unit, "frames");
    strcpy(driver.info.format, "pcm-s16le");
    return driver;
}

static esp_err_t capture_playback(void *user,
                                  solar_os_stream_handle_t *handle,
                                  const void *data,
                                  size_t len,
                                  uint32_t timeout_ms,
                                  size_t *written)
{
    (void)handle;
    assert(timeout_ms == 25U);
    memcpy(user, data, len);
    *written = len;
    return ESP_OK;
}

static esp_err_t boost_playback(solar_os_stream_write_fn write, void *user,
                                solar_os_stream_handle_t *handle, const void *data,
                                size_t len, uint32_t timeout_ms, size_t *written)
{
    int16_t output[6];
    assert(len == sizeof(output));
    solar_os_audio_s16_boost(data, output, len / sizeof(output[0]));
    return write(user, handle, output, len, timeout_ms, written);
}

static void test_audio_boost(void)
{
    const int16_t samples[] = {0, 1000, -1000, 20000, -20000, INT16_MIN};
    const int16_t boosted[] = {0, 2000, -2000, INT16_MAX, INT16_MIN, INT16_MIN};
    int16_t playback[sizeof(samples) / sizeof(samples[0])];
    uint8_t input[sizeof(samples) + 1U];
    memcpy(input + 1U, samples, sizeof(samples));

    solar_os_stream_driver_t audio = audio_driver(NULL);
    audio.write = capture_playback;
    audio.user = playback;
    assert(solar_os_stream_register(&audio) == ESP_OK);
    solar_os_stream_handle_t stream = SOLAR_OS_STREAM_HANDLE_INIT;
    assert(solar_os_stream_open("audio0.playback", "boost-test", &stream) == ESP_OK);

    size_t written = 0U;
    assert(solar_os_stream_get_audio_write_filter() == NULL);
    assert(solar_os_stream_write(&stream, input + 1U, sizeof(samples), 25U, &written) == ESP_OK);
    assert(written == sizeof(samples) && memcmp(playback, samples, sizeof(samples)) == 0);

    solar_os_stream_set_audio_write_filter(boost_playback);
    assert(solar_os_stream_get_audio_write_filter() == boost_playback);
    assert(solar_os_stream_write(&stream, input + 1U, sizeof(samples), 25U, &written) == ESP_OK);
    assert(written == sizeof(samples) && memcmp(playback, boosted, sizeof(boosted)) == 0);
    assert(memcmp(input + 1U, samples, sizeof(samples)) == 0);

    solar_os_stream_set_audio_write_filter(NULL);
    assert(solar_os_stream_write(&stream, input + 1U, sizeof(samples), 25U, &written) == ESP_OK);
    assert(written == sizeof(samples) && memcmp(playback, samples, sizeof(samples)) == 0);
    solar_os_stream_close(&stream);
    assert(solar_os_stream_unregister("audio0.playback") == ESP_OK);
}

int main(void)
{
    assert(solar_os_stream_init() == ESP_OK);
    test_audio_boost();
    float scalar_value = 21.5f;
    solar_os_stream_driver_t scalar = scalar_driver(&scalar_value);
    assert(solar_os_stream_register(&scalar) == ESP_OK);
    assert(solar_os_stream_register(&scalar) == ESP_ERR_INVALID_STATE);

    solar_os_stream_handle_t first = SOLAR_OS_STREAM_HANDLE_INIT;
    solar_os_stream_handle_t second = SOLAR_OS_STREAM_HANDLE_INIT;
    assert(solar_os_stream_open("sensor0", "first", &first) == ESP_OK);
    assert(solar_os_stream_open("sensor0", "second", &second) == ESP_OK);
    float value = 0.0f;
    assert(solar_os_stream_read_scalar(&first, NULL, &value) == ESP_OK);
    assert(value == scalar_value);
    solar_os_stream_scalar_sample_t sample;
    assert(solar_os_stream_read_scalar_sample(&first, NULL, &sample) == ESP_ERR_NOT_SUPPORTED);
    assert(solar_os_stream_unregister("sensor0") == ESP_ERR_INVALID_STATE);

    solar_os_stream_info_t info;
    assert(solar_os_stream_get_info("sensor0", &info) == ESP_OK);
    assert(info.active_handles == 2U);
    assert(strcmp(info.owner, "shared") == 0);
    assert(info.read_units == 1U);
    solar_os_stream_close(&first);
    solar_os_stream_close(&second);
    assert(solar_os_stream_unregister("sensor0") == ESP_OK);
    assert(!solar_os_stream_handle_valid(&first));
    scalar.read_scalar_sample = read_sample;
    assert(solar_os_stream_register(&scalar) == ESP_OK);
    assert(solar_os_stream_open("sensor0", "feedback", &first) == ESP_OK);
    assert(solar_os_stream_read_scalar_sample(&first, NULL, &sample) == ESP_OK);
    assert(sample.value == scalar_value && sample.uptime_ms == 1000);
    solar_os_stream_close(&first);
    assert(solar_os_stream_read_scalar_sample(&first, NULL, &sample) != ESP_OK);
    assert(solar_os_stream_unregister("sensor0") == ESP_OK);

    size_t bytes = 0U;
    solar_os_stream_driver_t audio = audio_driver(&bytes);
    assert(solar_os_stream_register(&audio) == ESP_OK);
    solar_os_stream_open_options_t source_options = {
        .direction = SOLAR_OS_STREAM_DIRECTION_SOURCE,
    };
    assert(solar_os_stream_open_ex("audio0.playback", "reader",
                                   &source_options, &first) ==
           ESP_ERR_NOT_SUPPORTED);

    solar_os_stream_open_options_t sink_options = {
        .direction = SOLAR_OS_STREAM_DIRECTION_SINK,
        .requested_audio.channels = 1U,
    };
    assert(solar_os_stream_open_ex("audio0.playback", "synth",
                                   &sink_options, &first) == ESP_OK);
    assert(solar_os_stream_open("audio0.playback", "aplay", &second) ==
           ESP_ERR_INVALID_STATE);
    int16_t samples[8] = {0};
    size_t written = 0U;
    assert(solar_os_stream_write(&first, samples, sizeof(samples), 0U,
                                 &written) == ESP_OK);
    assert(written == sizeof(samples));
    assert(bytes == sizeof(samples));
    assert(solar_os_stream_get_info("audio0.playback", &info) == ESP_OK);
    assert(info.written_units == 8U);
    assert(strcmp(info.owner, "synth") == 0);
    assert(solar_os_stream_register(&scalar) == ESP_OK);
    const char *related[] = {"sensor0", "audio0.playback"};
    assert(solar_os_stream_unregister_many(related, 2U) == ESP_ERR_INVALID_STATE);
    assert(solar_os_stream_get_info("sensor0", &info) == ESP_OK);
    const char *missing[] = {"sensor0", "missing"};
    assert(solar_os_stream_unregister_many(missing, 2U) == ESP_ERR_NOT_FOUND);
    assert(solar_os_stream_get_info("sensor0", &info) == ESP_OK);
    solar_os_stream_close(&first);
    assert(solar_os_stream_unregister_many(related, 2U) == ESP_OK);
    assert(solar_os_stream_get_info("sensor0", &info) == ESP_ERR_NOT_FOUND);
    assert(solar_os_stream_get_info("audio0.playback", &info) == ESP_ERR_NOT_FOUND);

    const solar_os_stream_driver_t group[] = {scalar, audio};
    const solar_os_stream_driver_t duplicates[] = {scalar, scalar};
    assert(solar_os_stream_register_many(duplicates, 2U) == ESP_ERR_INVALID_ARG);
    assert(solar_os_stream_count() == 0U);
    assert(solar_os_stream_register(&scalar) == ESP_OK);
    assert(solar_os_stream_register_many(group, 2U) == ESP_ERR_INVALID_STATE);
    assert(solar_os_stream_get_info("audio0.playback", &info) == ESP_ERR_NOT_FOUND);
    assert(solar_os_stream_unregister("sensor0") == ESP_OK);
    assert(solar_os_stream_register_many(group, 2U) == ESP_OK);
    assert(solar_os_stream_open("audio0.playback", "group", &first) == ESP_OK);
    const void *owners[] = {&group, audio.user};
    assert(solar_os_stream_unregister_many_owned(related, owners, 2U) == ESP_ERR_INVALID_STATE);
    assert(solar_os_stream_count() == 2U);
    solar_os_stream_close(&first);
    assert(solar_os_stream_unregister_many_owned(related, owners, 2U) == ESP_OK);
    assert(solar_os_stream_get_info("audio0.playback", &info) == ESP_ERR_NOT_FOUND);
    assert(solar_os_stream_unregister_many_owned(related, owners, 2U) == ESP_OK);
    assert(solar_os_stream_unregister("sensor0") == ESP_OK);

    /* Timestamp-only scalar sources also support ordinary scalar readers. */
    scalar.read_scalar=NULL;
    scalar.observe_scalar_sample=observe_sample;
    scalar.info.sharing=SOLAR_OS_STREAM_SHARING_EXCLUSIVE;
    assert(solar_os_stream_register(&scalar)==ESP_OK);
    assert(solar_os_stream_open("sensor0","plain-reader",&first)==ESP_OK);
    solar_os_stream_scalar_sample_t snapshot;
    assert(solar_os_stream_open("sensor0","competitor",&second)==ESP_ERR_INVALID_STATE);
    assert(solar_os_stream_observe_scalar_sample("sensor0",NULL,&snapshot)==ESP_OK);
    assert(snapshot.value==scalar_value && snapshot.uptime_ms==1000);
    const char *names[]={"value","copy"},*sources[]={"sensor0","sensor0"};
    assert(solar_os_stream_compose("test.record",2,names,sources)==ESP_OK);
    solar_os_stream_record_schema_t schema;solar_os_stream_record_t record;
    assert(solar_os_stream_record_schema("test.record",&schema)==ESP_OK && schema.count==2);
    assert(!strcmp(schema.fields[0].name,"value") && schema.fields[0].type=='f');
    assert(solar_os_stream_read_record("test.record",NULL,&record)==ESP_OK && record.valid==3);
    assert(record.values[0].real==scalar_value && record.values[1].real==scalar_value);
    assert(solar_os_stream_uncompose("test.record")==ESP_OK);
    assert(solar_os_stream_get_info("sensor0",&info)==ESP_OK && info.active_handles==1 && !strcmp(info.owner,"plain-reader"));
    assert(solar_os_stream_read_scalar(&first,NULL,&value)==ESP_OK && value==scalar_value);
    assert(solar_os_stream_close_ex(&first)==ESP_OK);
    assert(solar_os_stream_unregister("sensor0")==ESP_OK);
    solar_os_stream_driver_t sink={.info={.id="actuator0",.provider="test",.format="f32",
        .type=SOLAR_OS_STREAM_TYPE_SCALAR,.direction=SOLAR_OS_STREAM_DIRECTION_SINK,
        .sharing=SOLAR_OS_STREAM_SHARING_EXCLUSIVE},.write=write_audio,.user=&bytes};
    assert(solar_os_stream_register(&sink)==ESP_OK);
    assert(solar_os_stream_open("actuator0","controller",&first)==ESP_OK);
    assert(solar_os_stream_read_scalar(&first,NULL,&value)==ESP_ERR_NOT_SUPPORTED);
    assert(solar_os_stream_write(&first,&scalar_value,sizeof(scalar_value),0,&written)==ESP_OK && written==sizeof(scalar_value));
    assert(solar_os_stream_open("actuator0","competitor",&second)==ESP_ERR_INVALID_STATE);
    assert(solar_os_stream_close_ex(&first)==ESP_OK);
    assert(solar_os_stream_unregister("actuator0")==ESP_OK);
    sink.info.has_scalar_range=true;sink.info.scalar_minimum=-.058f;sink.info.scalar_maximum=.058f;
    sink.info.scalar_maximum=NAN;
    assert(solar_os_stream_register(&sink)==ESP_ERR_INVALID_ARG);
    sink.info.scalar_maximum=-1;
    assert(solar_os_stream_register(&sink)==ESP_ERR_INVALID_ARG);
    sink.info.scalar_maximum=.058f;
    assert(solar_os_stream_register(&sink)==ESP_OK);
    assert(solar_os_stream_get_info("actuator0",&info)==ESP_OK && info.has_scalar_range && info.scalar_maximum==.058f);
    assert(solar_os_stream_open("actuator0","controller",&first)==ESP_OK);
    const float rejected[]={.5f,-.5f,NAN,INFINITY,-INFINITY};
    size_t bytes_before=bytes;
    for(size_t i=0;i<sizeof(rejected)/sizeof(rejected[0]);++i) {
        written=99;
        assert(solar_os_stream_write(&first,&rejected[i],sizeof(float),0,&written)==ESP_ERR_INVALID_ARG && !written);
        assert(bytes==bytes_before); /* The provider never receives an invalid command. */
    }
    assert(solar_os_stream_write(&first,&scalar_value,1,0,&written)==ESP_ERR_INVALID_ARG && !written);
    const float accepted[]={-.058f,0,.058f};
    for(size_t i=0;i<sizeof(accepted)/sizeof(accepted[0]);++i)
        assert(solar_os_stream_write(&first,&accepted[i],sizeof(float),0,&written)==ESP_OK && written==sizeof(float));
    assert(solar_os_stream_close_ex(&first)==ESP_OK);
    assert(solar_os_stream_unregister("actuator0")==ESP_OK);
    puts("stream registry tests: ok");
    return 0;
}
