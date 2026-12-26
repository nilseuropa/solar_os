static const char *query_test_string(const uint8_t *packet, size_t bytes, size_t *offset)
{
    assert(*offset < bytes);
    const char *value = (const char *)packet + *offset;
    const size_t length = strnlen(value, bytes - *offset);
    assert(length < bytes - *offset);
    const size_t padded = (length + 4U) & ~(size_t)3U;
    assert(padded <= bytes - *offset);
    for (size_t i = length; i < padded; ++i) assert(value[i] == 0);
    *offset += padded;
    return value;
}

static uint32_t query_test_integer(const uint8_t *packet, size_t bytes, size_t *offset)
{
    assert(*offset <= bytes && bytes - *offset >= 4U);
    const uint8_t *p = packet + *offset;
    *offset += 4U;
    return ((uint32_t)p[0] << 24U) | ((uint32_t)p[1] << 16U) |
           ((uint32_t)p[2] << 8U) | p[3];
}

static float query_test_float(const uint8_t *packet, size_t bytes, size_t *offset)
{
    uint32_t raw = query_test_integer(packet, bytes, offset);
    float value;
    memcpy(&value, &raw, sizeof(value));
    return value;
}

static size_t query_test_request(uint8_t *packet, const char *address,
                                 const char *name, int32_t index)
{
    size_t bytes = append_string(packet, 0, address);
    bytes = append_string(packet, bytes, name ? ",is" : ",ii");
    write_u32(packet, bytes, 42U);
    bytes += 4U;
    if (name) return append_string(packet, bytes, name);
    write_u32(packet, bytes, (uint32_t)index);
    return bytes + 4U;
}

static size_t query_test_header(const uint8_t *packet, size_t bytes,
                                const char *address, const char *types,
                                int32_t index, size_t count)
{
    size_t offset = 0;
    assert(strcmp(query_test_string(packet, bytes, &offset), address) == 0);
    assert(strcmp(query_test_string(packet, bytes, &offset), types) == 0);
    assert(query_test_integer(packet, bytes, &offset) == 42U);
    assert((int32_t)query_test_integer(packet, bytes, &offset) == index);
    assert(query_test_integer(packet, bytes, &offset) == count);
    return offset;
}

static esp_err_t unexpected_query_value(void *user, float *value)
{
    (void)user;
    (void)value;
    assert(false && "discovery must not call parameter providers");
    return ESP_FAIL;
}

static esp_err_t unexpected_query_set(void *user, float value)
{
    return unexpected_query_value(user, &value);
}

static esp_err_t unexpected_query_read(void *user, solar_os_stream_handle_t *handle,
                                      void *data, size_t len, uint32_t timeout, size_t *read_len)
{
    (void)user; (void)handle; (void)data; (void)len; (void)timeout; (void)read_len;
    assert(false && "discovery must not consume stream data");
    return ESP_FAIL;
}

static esp_err_t unexpected_query_frame(void *user, solar_os_stream_handle_t *handle,
                                       solar_os_stream_video_frame_t *frame)
{
    (void)user; (void)handle; (void)frame;
    assert(false && "discovery must not acquire video frames");
    return ESP_FAIL;
}

static void test_media_queries(void)
{
    const solar_os_stream_driver_t microphone = {
        .info = {.id = "microphone", .provider = "test", .format = "s16le",
                 .type = SOLAR_OS_STREAM_TYPE_AUDIO, .direction = SOLAR_OS_STREAM_DIRECTION_SOURCE,
                 .audio = {.sample_format = SOLAR_OS_STREAM_AUDIO_S16_LE,
                           .sample_rate = 16000, .channels = 1, .bits_per_sample = 16,
                           .frames_per_block = 320}},
        .read = unexpected_query_read,
    };
    const solar_os_stream_driver_t camera = {
        .info = {.id = "camera", .provider = "test", .format = "jpeg",
                 .type = SOLAR_OS_STREAM_TYPE_VIDEO, .direction = SOLAR_OS_STREAM_DIRECTION_SOURCE,
                 .video = {.codec = SOLAR_OS_STREAM_VIDEO_JPEG,
                           .width = 320, .height = 240, .jpeg_quality = 12}},
        .acquire_frame = unexpected_query_frame, .release_frame = unexpected_query_frame,
    };
    assert(solar_os_stream_register(&microphone) == ESP_OK);
    assert(solar_os_stream_register(&camera) == ESP_OK);

    uint8_t packet[SOLAR_OS_OSC_PACKET_MAX];
    for (unsigned index = 0; index < 2; ++index) {
        const char *name = index == 0 ? "microphone" : "camera";
        const size_t bytes = query_test_request(packet, "/solaros/query/streams", name, 0);
        size_t reply_len;
        assert(solar_os_osc_query_packet(packet, bytes, packet, sizeof(packet), &reply_len) == ESP_OK);
        size_t offset = query_test_header(packet, reply_len, "/solaros/reply/streams",
            ",iii" "ssssssssss" "iiff" "siiii" "siii", -1, 2);
        assert(strcmp(query_test_string(packet, reply_len, &offset), name) == 0);
        for (unsigned i = 0; i < 9; ++i) (void)query_test_string(packet, reply_len, &offset);
        for (unsigned i = 0; i < 4; ++i) (void)query_test_integer(packet, reply_len, &offset);
        const bool audio = index == 0;
        assert(strcmp(query_test_string(packet, reply_len, &offset), audio ? "s16le" : "") == 0);
        assert(query_test_integer(packet, reply_len, &offset) == (audio ? 16000U : 0U));
        assert(query_test_integer(packet, reply_len, &offset) == (audio ? 1U : 0U));
        assert(query_test_integer(packet, reply_len, &offset) == (audio ? 16U : 0U));
        assert(query_test_integer(packet, reply_len, &offset) == (audio ? 320U : 0U));
        assert(strcmp(query_test_string(packet, reply_len, &offset), audio ? "" : "jpeg") == 0);
        assert(query_test_integer(packet, reply_len, &offset) == (audio ? 0U : 320U));
        assert(query_test_integer(packet, reply_len, &offset) == (audio ? 0U : 240U));
        assert(query_test_integer(packet, reply_len, &offset) == (audio ? 0U : 12U));
        assert(offset == reply_len);
    }
    assert(solar_os_stream_unregister("camera") == ESP_OK);
    assert(solar_os_stream_unregister("microphone") == ESP_OK);
}

static void test_registry_queries(void)
{
    solar_os_stream_driver_t driver = sink_driver(0);
    strcpy(driver.info.device, "drive");
    strcpy(driver.info.summary, "Body velocity command");
    assert(solar_os_stream_register(&driver) == ESP_OK);
    const unsigned opens = sinks[0].opens, writes = sinks[0].writes;

    const solar_os_parameter_definition_t definition = {
        .name = "cutoff", .label = "Filter cutoff", .unit = "Hz",
        .minimum = 20, .maximum = 20000, .step = 1,
        .curve = SOLAR_OS_PARAMETER_CURVE_LOGARITHMIC,
        .get = unexpected_query_value, .set = unexpected_query_set,
    };
    solar_os_parameter_registration_t registration = SOLAR_OS_PARAMETER_REGISTRATION_INIT;
    assert(solar_os_parameters_register("synth", &definition, 1, &registration) == ESP_OK);

    uint8_t packet[SOLAR_OS_OSC_PACKET_MAX], reply[SOLAR_OS_OSC_PACKET_MAX];
    size_t bytes = make_message(packet, "/solaros/query/node", 'i', 42);
    size_t reply_len;
    assert(solar_os_osc_query_packet(packet, bytes, reply, sizeof(reply), &reply_len) == ESP_OK);
    size_t offset = 0;
    assert(strcmp(query_test_string(reply, reply_len, &offset), "/solaros/reply/node") == 0);
    assert(strcmp(query_test_string(reply, reply_len, &offset), ",iisii") == 0);
    assert(query_test_integer(reply, reply_len, &offset) == 42);
    assert(query_test_integer(reply, reply_len, &offset) == 2);
    assert(strcmp(query_test_string(reply, reply_len, &offset), "test-node") == 0);
    assert(query_test_integer(reply, reply_len, &offset) == 1);
    assert(query_test_integer(reply, reply_len, &offset) == 1);
    assert(offset == reply_len);

    bytes = query_test_request(packet, "/solaros/query/streams", NULL, 0);
    assert(solar_os_osc_query_packet(packet, bytes, packet, sizeof(packet), &reply_len) == ESP_OK);
    offset = query_test_header(packet, reply_len, "/solaros/reply/streams",
        ",iii" "ssssssssss" "iiff" "siiii" "siii", 0, 1);
    const char *fields[] = {"linear", "test", "drive", "scalar", "sink",
                            "exclusive", "f32", "m/s", "Body velocity command", ""};
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i)
        assert(strcmp(query_test_string(packet, reply_len, &offset), fields[i]) == 0);
    assert(query_test_integer(packet, reply_len, &offset) == 0);
    assert(query_test_integer(packet, reply_len, &offset) == 1);
    assert(query_test_float(packet, reply_len, &offset) == -1.0f);
    assert(query_test_float(packet, reply_len, &offset) == 1.0f);
    assert(strcmp(query_test_string(packet, reply_len, &offset), "") == 0);
    for (unsigned i = 0; i < 4; ++i) assert(query_test_integer(packet, reply_len, &offset) == 0);
    assert(strcmp(query_test_string(packet, reply_len, &offset), "") == 0);
    for (unsigned i = 0; i < 3; ++i) assert(query_test_integer(packet, reply_len, &offset) == 0);
    assert(offset == reply_len);
    assert(sinks[0].opens == opens && sinks[0].writes == writes);

    bytes = query_test_request(packet, "/solaros/query/parameters", "synth.cutoff", 0);
    assert(solar_os_osc_query_packet(packet, bytes, packet, sizeof(packet), &reply_len) == ESP_OK);
    offset = query_test_header(packet, reply_len, "/solaros/reply/parameters",
                                ",iiissssssfff", -1, 1);
    const char *parameter_fields[] = {"synth.cutoff", "synth", "cutoff", "Filter cutoff", "Hz", "log"};
    for (size_t i = 0; i < sizeof(parameter_fields) / sizeof(parameter_fields[0]); ++i)
        assert(strcmp(query_test_string(packet, reply_len, &offset), parameter_fields[i]) == 0);
    assert(query_test_float(packet, reply_len, &offset) == 20.0f);
    assert(query_test_float(packet, reply_len, &offset) == 20000.0f);
    assert(query_test_float(packet, reply_len, &offset) == 1.0f);
    assert(offset == reply_len);

    bytes = query_test_request(packet, "/solaros/query/streams", "missing", 0);
    assert(solar_os_osc_query_packet(packet, bytes, reply, sizeof(reply), &reply_len) == ESP_OK);
    assert(query_test_header(reply, reply_len, "/solaros/reply/streams", ",iii", -1, 1) == reply_len);
    bytes = query_test_request(packet, "/solaros/query/parameters", NULL, 1);
    assert(solar_os_osc_query_packet(packet, bytes, reply, sizeof(reply), &reply_len) == ESP_OK);
    assert(query_test_header(reply, reply_len, "/solaros/reply/parameters", ",iii", 1, 1) == reply_len);

    bytes = query_test_request(packet, "/solaros/query/streams", NULL, -1);
    assert(solar_os_osc_query_packet(packet, bytes, reply, sizeof(reply), &reply_len) ==
           ESP_ERR_INVALID_RESPONSE && reply_len == 0);
    bytes = query_test_request(packet, "/solaros/query/streams", "linear", 0);
    assert(solar_os_osc_query_packet(packet, bytes - 1, reply, sizeof(reply), &reply_len) ==
           ESP_ERR_INVALID_RESPONSE && reply_len == 0);
    assert(solar_os_osc_query_packet(packet, bytes, reply, 16, &reply_len) ==
           ESP_ERR_INVALID_SIZE && reply_len == 0);

    bytes = make_message(packet, "/base/cmd_vel", 'i', 17U);
    uint8_t original[SOLAR_OS_OSC_PACKET_MAX];
    memcpy(original, packet, bytes);
    assert(solar_os_osc_query_packet(packet, bytes, packet, sizeof(packet), &reply_len) ==
           ESP_ERR_NOT_FOUND && reply_len == 0);
    assert(memcmp(original, packet, bytes) == 0);

    solar_os_osc_binding_config_t reserved = receiver("reserved", "linear", 0);
    strcpy(reserved.address, "/solaros/query/streams");
    assert(solar_os_osc_bind(&reserved, NULL) == ESP_ERR_INVALID_ARG);

    assert(solar_os_stream_unregister("linear") == ESP_OK);
    assert(solar_os_parameters_unregister(&registration) == ESP_OK);
    bytes = query_test_request(packet, "/solaros/query/streams", NULL, 0);
    assert(solar_os_osc_query_packet(packet, bytes, reply, sizeof(reply), &reply_len) == ESP_OK);
    assert(query_test_header(reply, reply_len, "/solaros/reply/streams", ",iii", 0, 0) == reply_len);
    test_media_queries();
    puts("OSC registry queries: live enumeration, lookup, metadata, bounds and read-only behavior passed");
}
