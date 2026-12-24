/* Registry discovery uses ordinary, bounded OSC messages. Every query has an
 * opaque int32 correlation ID and produces at most one response. */
typedef solar_os_osc_query_arg_t osc_query_arg_t;

static const char *const osc_query_paths[] = {
    OSC_QUERY_NODE, OSC_QUERY_STREAMS, OSC_QUERY_PARAMETERS,
};
static const char *const osc_reply_paths[] = {
    "/solaros/reply/node", "/solaros/reply/streams", "/solaros/reply/parameters",
};

#define OSC_QUERY_INT(value) { .type = 'i', .integer = (int32_t)(value) }
#define OSC_QUERY_STRING(value) { .type = 's', .string = (value) }
#define OSC_QUERY_FLOAT(value) { .type = 'f', .real = (value) }
#define OSC_QUERY_COUNT(args) (sizeof(args) / sizeof((args)[0]))

static bool osc_query_write_string(uint8_t *packet, size_t capacity,
                                  size_t *offset, const char *text)
{
    const size_t padded = (strlen(text) + 4U) & ~(size_t)3U;
    if (padded > capacity - *offset) return false;
    memset(packet + *offset, 0, padded);
    memcpy(packet + *offset, text, strlen(text));
    *offset += padded;
    return true;
}

static esp_err_t osc_query_encode(const char *address,
                                  const osc_query_arg_t *args, size_t count,
                                  uint8_t *packet, size_t capacity, size_t *bytes)
{
    size_t offset = 0;
    if (!osc_query_write_string(packet, capacity, &offset, address)) return ESP_ERR_INVALID_SIZE;
    const size_t type_bytes = (count + 5U) & ~(size_t)3U;
    if (type_bytes > capacity - offset) return ESP_ERR_INVALID_SIZE;

    memset(packet + offset, 0, type_bytes);
    packet[offset] = ',';
    for (size_t i = 0; i < count; ++i) packet[offset + 1U + i] = args[i].type;
    offset += type_bytes;

    for (size_t i = 0; i < count; ++i) {
        if (args[i].type == 's') {
            if (!osc_query_write_string(packet, capacity, &offset, args[i].string))
                return ESP_ERR_INVALID_SIZE;
        } else {
            if (capacity - offset < 4U) return ESP_ERR_INVALID_SIZE;
            uint32_t raw;
            if (args[i].type == 'f') memcpy(&raw, &args[i].real, sizeof(raw));
            else raw = (uint32_t)args[i].integer;
            osc_write_u32(packet + offset, raw);
            offset += 4U;
        }
    }
    *bytes = offset;
    return ESP_OK;
}

static esp_err_t osc_query_node(int32_t request, uint8_t *reply, size_t capacity, size_t *bytes)
{
    char hostname[SOLAR_OS_IDENTITY_HOSTNAME_MAX];
    solar_os_identity_get_hostname(hostname, sizeof(hostname));
    const osc_query_arg_t args[] = {
        OSC_QUERY_INT(request),
        OSC_QUERY_INT(1),             /* Registry query protocol version. */
        OSC_QUERY_STRING(hostname),
        OSC_QUERY_INT(solar_os_stream_count()),
        OSC_QUERY_INT(solar_os_parameter_count()),
    };
    return osc_query_encode("/solaros/reply/node", args, OSC_QUERY_COUNT(args),
                            reply, capacity, bytes);
}

/* A stable response layout for all stream types. Media-specific fields have
 * empty/zero values when they do not apply. This keeps generic clients simple. */
static esp_err_t osc_query_stream(int32_t request, int32_t index, const char *name,
                                  uint8_t *reply, size_t capacity, size_t *bytes)
{
    const size_t total = solar_os_stream_count();
    solar_os_stream_info_t info;
    const bool found = name ? solar_os_stream_get_info(name, &info) == ESP_OK :
        solar_os_stream_get((size_t)index, &info);
    if (!found) {
        const osc_query_arg_t args[] = {
            OSC_QUERY_INT(request), OSC_QUERY_INT(index), OSC_QUERY_INT(total),
        };
        return osc_query_encode("/solaros/reply/streams", args, OSC_QUERY_COUNT(args),
                                reply, capacity, bytes);
    }

    const bool audio = info.type == SOLAR_OS_STREAM_TYPE_AUDIO;
    const bool video = info.type == SOLAR_OS_STREAM_TYPE_VIDEO;
    const osc_query_arg_t args[] = {
        OSC_QUERY_INT(request), OSC_QUERY_INT(index), OSC_QUERY_INT(total),
        OSC_QUERY_STRING(info.id),
        OSC_QUERY_STRING(info.provider),
        OSC_QUERY_STRING(info.device),
        OSC_QUERY_STRING(solar_os_stream_type_name(info.type)),
        OSC_QUERY_STRING(solar_os_stream_direction_name(info.direction)),
        OSC_QUERY_STRING(solar_os_stream_sharing_name(info.sharing)),
        OSC_QUERY_STRING(info.format),
        OSC_QUERY_STRING(info.unit),
        OSC_QUERY_STRING(info.summary),
        OSC_QUERY_STRING(info.owner),
        OSC_QUERY_INT(info.active_handles),
        OSC_QUERY_INT(info.has_scalar_range),
        OSC_QUERY_FLOAT(info.has_scalar_range ? info.scalar_minimum : 0.0f),
        OSC_QUERY_FLOAT(info.has_scalar_range ? info.scalar_maximum : 0.0f),
        OSC_QUERY_STRING(audio ? solar_os_stream_audio_sample_format_name(info.audio.sample_format) : ""),
        OSC_QUERY_INT(audio ? info.audio.sample_rate : 0),
        OSC_QUERY_INT(audio ? info.audio.channels : 0),
        OSC_QUERY_INT(audio ? info.audio.bits_per_sample : 0),
        OSC_QUERY_INT(audio ? info.audio.frames_per_block : 0),
        OSC_QUERY_STRING(video ? (info.video.codec == SOLAR_OS_STREAM_VIDEO_JPEG ? "jpeg" : "unknown") : ""),
        OSC_QUERY_INT(video ? info.video.width : 0),
        OSC_QUERY_INT(video ? info.video.height : 0),
        OSC_QUERY_INT(video ? info.video.jpeg_quality : 0),
    };
    return osc_query_encode("/solaros/reply/streams", args, OSC_QUERY_COUNT(args),
                            reply, capacity, bytes);
}

static esp_err_t osc_query_parameter(int32_t request, int32_t index, const char *name,
                                     uint8_t *reply, size_t capacity, size_t *bytes)
{
    const size_t total = solar_os_parameter_count();
    solar_os_parameter_info_t info;
    const bool found = name ? solar_os_parameter_find(name, &info) == ESP_OK :
        solar_os_parameter_get_info((size_t)index, &info);
    if (!found) {
        const osc_query_arg_t args[] = {
            OSC_QUERY_INT(request), OSC_QUERY_INT(index), OSC_QUERY_INT(total),
        };
        return osc_query_encode("/solaros/reply/parameters", args, OSC_QUERY_COUNT(args),
                                reply, capacity, bytes);
    }

    const osc_query_arg_t args[] = {
        OSC_QUERY_INT(request), OSC_QUERY_INT(index), OSC_QUERY_INT(total),
        OSC_QUERY_STRING(info.path),
        OSC_QUERY_STRING(info.owner),
        OSC_QUERY_STRING(info.name),
        OSC_QUERY_STRING(info.label),
        OSC_QUERY_STRING(info.unit),
        OSC_QUERY_STRING(solar_os_parameter_curve_name(info.curve)),
        OSC_QUERY_FLOAT(info.minimum),
        OSC_QUERY_FLOAT(info.maximum),
        OSC_QUERY_FLOAT(info.step),
    };
    return osc_query_encode("/solaros/reply/parameters", args, OSC_QUERY_COUNT(args),
                            reply, capacity, bytes);
}

esp_err_t solar_os_osc_query_packet(const uint8_t *packet, size_t packet_len,
                                    uint8_t *reply, size_t reply_capacity,
                                    size_t *reply_len)
{
    if (reply_len == NULL) return ESP_ERR_INVALID_ARG;
    *reply_len = 0;
    if (packet == NULL || reply == NULL || packet_len == 0U ||
        packet_len > SOLAR_OS_OSC_PACKET_MAX) return ESP_ERR_INVALID_ARG;
    if (reply_capacity > SOLAR_OS_OSC_PACKET_MAX) reply_capacity = SOLAR_OS_OSC_PACKET_MAX;

    size_t offset = 0, length = 0;
    const char *address;
    if (osc_read_string(packet, packet_len, &offset, &address, &length) != ESP_OK ||
        !osc_query_address(address)) return ESP_ERR_NOT_FOUND;

    const bool node = strcmp(address, OSC_QUERY_NODE) == 0;
    const bool stream = strcmp(address, OSC_QUERY_STREAMS) == 0;
    const char *types;
    if (osc_read_string(packet, packet_len, &offset, &types, &length) != ESP_OK ||
        packet_len - offset < 4U) return ESP_ERR_INVALID_RESPONSE;

    const int32_t request = (int32_t)osc_read_u32(packet + offset);
    offset += 4U;
    if (node) {
        if (strcmp(types, ",i") != 0 || offset != packet_len) return ESP_ERR_INVALID_RESPONSE;
        return osc_query_node(request, reply, reply_capacity, reply_len);
    }

    int32_t index = -1;
    const char *name = NULL;
    if (strcmp(types, ",ii") == 0 && packet_len - offset == 4U) {
        index = (int32_t)osc_read_u32(packet + offset);
        if (index < 0) return ESP_ERR_INVALID_RESPONSE;
    } else if (strcmp(types, ",is") == 0) {
        const size_t max_name = stream ? SOLAR_OS_STREAM_ID_MAX : SOLAR_OS_PARAMETER_PATH_MAX;
        if (osc_read_string(packet, packet_len, &offset, &name, &length) != ESP_OK ||
            length == 0U || length >= max_name || offset != packet_len) return ESP_ERR_INVALID_RESPONSE;
    } else {
        return ESP_ERR_INVALID_RESPONSE;
    }

    return stream ? osc_query_stream(request, index, name, reply, reply_capacity, reply_len) :
        osc_query_parameter(request, index, name, reply, reply_capacity, reply_len);
}

esp_err_t solar_os_osc_query_request(solar_os_osc_query_kind_t kind, int32_t request_id,
                                    int32_t index, const char *name, uint8_t *packet,
                                    size_t capacity, size_t *bytes)
{
    if (bytes == NULL) return ESP_ERR_INVALID_ARG;
    *bytes = 0;
    if (packet == NULL || (unsigned)kind >= OSC_QUERY_COUNT(osc_query_paths) ||
        (kind == SOLAR_OS_OSC_QUERY_NODE && name != NULL) ||
        (kind != SOLAR_OS_OSC_QUERY_NODE && name == NULL && index < 0))
        return ESP_ERR_INVALID_ARG;
    if (capacity > SOLAR_OS_OSC_PACKET_MAX) capacity = SOLAR_OS_OSC_PACKET_MAX;
    if (name != NULL) {
        const size_t max = kind == SOLAR_OS_OSC_QUERY_STREAMS ?
            SOLAR_OS_STREAM_ID_MAX : SOLAR_OS_PARAMETER_PATH_MAX;
        if (name[0] == '\0' || strnlen(name, max) == max) return ESP_ERR_INVALID_ARG;
        const osc_query_arg_t args[] = { OSC_QUERY_INT(request_id), OSC_QUERY_STRING(name) };
        return osc_query_encode(osc_query_paths[kind], args, OSC_QUERY_COUNT(args),
                                packet, capacity, bytes);
    }
    const osc_query_arg_t args[] = { OSC_QUERY_INT(request_id), OSC_QUERY_INT(index) };
    const size_t count = kind == SOLAR_OS_OSC_QUERY_NODE ? 1U : OSC_QUERY_COUNT(args);
    return osc_query_encode(osc_query_paths[kind], args, count, packet, capacity, bytes);
}

esp_err_t solar_os_osc_query_reply(solar_os_osc_query_kind_t kind, int32_t request_id,
                                  const uint8_t *packet, size_t bytes,
                                  solar_os_osc_query_reply_t *reply)
{
    if (reply == NULL) return ESP_ERR_INVALID_ARG;
    reply->count = 0;
    if ((unsigned)kind >= OSC_QUERY_COUNT(osc_reply_paths) || packet == NULL ||
        bytes == 0U || bytes > SOLAR_OS_OSC_PACKET_MAX) return ESP_ERR_INVALID_ARG;

    size_t offset = 0, length = 0;
    const char *address, *types;
    if (osc_read_string(packet, bytes, &offset, &address, &length) != ESP_OK)
        return ESP_ERR_INVALID_RESPONSE;
    if (strcmp(address, osc_reply_paths[kind]) != 0) return ESP_ERR_NOT_FOUND;
    if (osc_read_string(packet, bytes, &offset, &types, &length) != ESP_OK ||
        length < 2U || types[0] != ',' || types[1] != 'i' || bytes - offset < 4U)
        return ESP_ERR_INVALID_RESPONSE;
    if ((int32_t)osc_read_u32(packet + offset) != request_id) return ESP_ERR_NOT_FOUND;

    const char *full = kind == SOLAR_OS_OSC_QUERY_NODE ? ",iisii" :
        kind == SOLAR_OS_OSC_QUERY_STREAMS ? ",iii" "ssssssssss" "iiff" "siiii" "siii" :
        ",iiissssssfff";
    if (strcmp(types, full) != 0 &&
        (kind == SOLAR_OS_OSC_QUERY_NODE || strcmp(types, ",iii") != 0))
        return ESP_ERR_INVALID_RESPONSE;
    const size_t count = length - 1U;
    if (count > SOLAR_OS_OSC_QUERY_REPLY_ARGS) return ESP_ERR_INVALID_SIZE;
    for (size_t i = 0; i < count; ++i) {
        osc_query_arg_t *arg = &reply->args[i];
        arg->type = types[i + 1U];
        if (arg->type == 's') {
            if (osc_read_string(packet, bytes, &offset, &arg->string, &length) != ESP_OK)
                return ESP_ERR_INVALID_RESPONSE;
        } else {
            if (bytes - offset < 4U) return ESP_ERR_INVALID_RESPONSE;
            const uint32_t raw = osc_read_u32(packet + offset);
            offset += 4U;
            if (arg->type == 'f') {
                memcpy(&arg->real, &raw, sizeof(raw));
                if (!isfinite(arg->real)) return ESP_ERR_INVALID_RESPONSE;
            } else {
                arg->integer = (int32_t)raw;
            }
        }
    }
    if (offset != bytes) return ESP_ERR_INVALID_RESPONSE;
    reply->count = count;
    return ESP_OK;
}

#undef OSC_QUERY_INT
#undef OSC_QUERY_STRING
#undef OSC_QUERY_FLOAT
#undef OSC_QUERY_COUNT
