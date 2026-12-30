/* Registry discovery uses ordinary, bounded OSC messages. Every query has an
 * opaque int32 correlation ID and produces at most one response. */
typedef solar_os_osc_query_arg_t osc_query_arg_t;

static const char *const osc_query_paths[] = {
    OSC_QUERY_NODE, OSC_QUERY_STREAMS, OSC_QUERY_PARAMETERS, OSC_QUERY_BINDINGS,
    SOLAR_OS_OSC_QUERY_SUBSCRIPTION_PATH, OSC_QUERY_RECORDS,
};
static const char *const osc_reply_paths[] = {
    "/solaros/reply/node", "/solaros/reply/streams", "/solaros/reply/parameters",
    "/solaros/reply/bindings", SOLAR_OS_OSC_REPLY_SUBSCRIPTION_PATH, "/solaros/reply/records",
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

esp_err_t solar_os_osc_message_encode(const char *address,
                                  const osc_query_arg_t *args, size_t count,
                                  uint8_t *packet, size_t capacity, size_t *bytes)
{
    if (!bytes || !packet || !solar_os_osc_address_valid(address) ||
        count > SOLAR_OS_OSC_QUERY_REPLY_ARGS || (count && !args)) return ESP_ERR_INVALID_ARG;
    *bytes = 0;
    if (capacity > SOLAR_OS_OSC_PACKET_MAX) capacity = SOLAR_OS_OSC_PACKET_MAX;
    for (size_t i = 0; i < count; ++i) {
        if (!strchr("sifhTF", args[i].type) || !args[i].type ||
            (args[i].type == 's' && !args[i].string) ||
            (args[i].type == 'f' && !isfinite(args[i].real))) return ESP_ERR_INVALID_ARG;
    }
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
        } else if (args[i].type == 'h') {
            if (capacity - offset < 8U) return ESP_ERR_INVALID_SIZE;
            uint64_t raw = (uint64_t)args[i].integer64;
            osc_write_u32(packet + offset, (uint32_t)(raw >> 32));
            osc_write_u32(packet + offset + 4, (uint32_t)raw);
            offset += 8U;
        } else if (args[i].type != 'T' && args[i].type != 'F') {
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
        OSC_QUERY_INT(3),             /* Registry query protocol version. */
        OSC_QUERY_STRING(hostname),
        OSC_QUERY_INT(solar_os_stream_count()),
        OSC_QUERY_INT(solar_os_parameter_count()),
    };
    return solar_os_osc_message_encode("/solaros/reply/node", args, OSC_QUERY_COUNT(args),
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
        return solar_os_osc_message_encode("/solaros/reply/streams", args, OSC_QUERY_COUNT(args),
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
    return solar_os_osc_message_encode("/solaros/reply/streams", args, OSC_QUERY_COUNT(args),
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
        return solar_os_osc_message_encode("/solaros/reply/parameters", args, OSC_QUERY_COUNT(args),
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
    return solar_os_osc_message_encode("/solaros/reply/parameters", args, OSC_QUERY_COUNT(args),
                            reply, capacity, bytes);
}

esp_err_t solar_os_osc_message_decode(const uint8_t *packet, size_t bytes,
    const char **address, const char **types, solar_os_osc_query_reply_t *message)
{
    if (!packet || !address || !types || !message || bytes > SOLAR_OS_OSC_PACKET_MAX)
        return ESP_ERR_INVALID_ARG;
    message->count = 0;
    size_t offset = 0, length = 0;
    if (osc_read_string(packet, bytes, &offset, address, &length) != ESP_OK ||
        !solar_os_osc_address_valid(*address) ||
        osc_read_string(packet, bytes, &offset, types, &length) != ESP_OK ||
        length == 0 || (*types)[0] != ',' || length - 1U > SOLAR_OS_OSC_QUERY_REPLY_ARGS)
        return ESP_ERR_INVALID_RESPONSE;
    const size_t count = length - 1U;
    for (size_t i = 1; i < length; ++i) {
        const unsigned char tag = (unsigned char)(*types)[i];
        if (tag < 0x21U || tag >= 0x7fU) return ESP_ERR_INVALID_RESPONSE;
    }
    for (size_t i = 0; i < count; ++i) {
        osc_query_arg_t *arg = &message->args[i];
        arg->type = (*types)[i + 1U];
        switch (arg->type) {
        case 's':
            if (osc_read_string(packet, bytes, &offset, &arg->string, &length) != ESP_OK)
                return ESP_ERR_INVALID_RESPONSE;
            break;
        case 'i':
        case 'f': {
            if (bytes - offset < 4U) return ESP_ERR_INVALID_RESPONSE;
            const uint32_t raw = osc_read_u32(packet + offset);
            offset += 4U;
            if (arg->type == 'i') arg->integer = (int32_t)raw;
            else {
                memcpy(&arg->real, &raw, sizeof(raw));
                if (!isfinite(arg->real)) return ESP_ERR_INVALID_RESPONSE;
            }
            break;
        }
        case 'T': case 'F': arg->integer = arg->type == 'T'; break;
        case 'h':
            if (bytes - offset < 8U) return ESP_ERR_INVALID_RESPONSE;
            arg->integer64 = (int64_t)(((uint64_t)osc_read_u32(packet + offset) << 32) |
                                      osc_read_u32(packet + offset + 4));
            offset += 8U;
            break;
        default: return ESP_ERR_NOT_SUPPORTED;
        }
    }
    if (offset != bytes) return ESP_ERR_INVALID_RESPONSE;
    message->count = count;
    return ESP_OK;
}

static esp_err_t osc_query_binding(int32_t request, int32_t index, const char *name,
                                  uint8_t *reply, size_t capacity, size_t *bytes)
{
    solar_os_osc_binding_info_t info = {0};
    const size_t total = solar_os_osc_binding_count();
    const bool found = name ? solar_os_osc_binding_find(name, &info) :
        solar_os_osc_binding_get((size_t)index, &info);
    const solar_os_osc_binding_config_t *c = &info.config;
    const osc_query_arg_t args[] = {
        OSC_QUERY_INT(request), OSC_QUERY_INT(index), OSC_QUERY_INT(total),
        OSC_QUERY_STRING(c->name), OSC_QUERY_STRING(solar_os_osc_source_name(c->source_type)),
        OSC_QUERY_STRING(c->source), OSC_QUERY_STRING(c->address),
        OSC_QUERY_STRING(c->direction == SOLAR_OS_OSC_RECEIVE ? "receive" : "send"),
        OSC_QUERY_STRING(solar_os_osc_value_name(c->value_type)),
        OSC_QUERY_STRING(solar_os_osc_edge_name(c->edge)),
        OSC_QUERY_INT(c->interval_ms), OSC_QUERY_FLOAT(c->delta),
        OSC_QUERY_INT(c->send_always), OSC_QUERY_INT(c->argument), OSC_QUERY_INT(info.id),
    };
    return solar_os_osc_message_encode("/solaros/reply/bindings", args,
        found ? OSC_QUERY_COUNT(args) : 3U, reply, capacity, bytes);
}

static esp_err_t osc_parameter_request(const uint8_t *packet, size_t bytes, bool write,
                                      uint8_t *reply, size_t capacity, size_t *reply_len)
{
    solar_os_osc_query_reply_t message;
    const char *address, *types;
    esp_err_t err = solar_os_osc_message_decode(packet, bytes, &address, &types, &message);
    if (err != ESP_OK || strcmp(types, write ? ",isif" : ",isi") != 0)
        return ESP_ERR_INVALID_RESPONSE;
    const osc_query_arg_t *a = message.args;
    const int32_t request = a[0].integer;
    char path[SOLAR_OS_PARAMETER_PATH_MAX];
    if (strlen(a[1].string) >= sizeof(path) || !a[1].string[0] ||
        (a[2].integer != 0 && a[2].integer != 1)) return ESP_ERR_INVALID_RESPONSE;
    strcpy(path, a[1].string);
    const bool normalized = a[2].integer != 0;
    float value = 0;
    if (write) {
        value = a[3].real;
        if (!normalized) err = solar_os_parameter_set(path, value);
        else if (value < 0 || value > 1) err = ESP_ERR_INVALID_ARG;
        else err = solar_os_parameter_set_normalized(path,
            (uint16_t)lroundf(value * SOLAR_OS_PARAMETER_NORMALIZED_MAX));
    }
    if (err == ESP_OK) err = solar_os_osc_parameter_read(path, normalized, &value);
    if (err == ESP_OK && !isfinite(value)) err = ESP_ERR_INVALID_RESPONSE;
    const osc_query_arg_t result[] = { OSC_QUERY_INT(request), OSC_QUERY_INT(err),
        OSC_QUERY_STRING(path), OSC_QUERY_FLOAT(value) };
    return solar_os_osc_message_encode(SOLAR_OS_OSC_PARAMETER_REPLY, result,
        err == ESP_OK ? OSC_QUERY_COUNT(result) : 3U, reply, capacity, reply_len);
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
    if (osc_read_string(packet, packet_len, &offset, &address, &length) != ESP_OK)
        return ESP_ERR_NOT_FOUND;
    if (!strcmp(address, SOLAR_OS_OSC_PARAMETER_GET) || !strcmp(address, SOLAR_OS_OSC_PARAMETER_SET))
        return osc_parameter_request(packet, packet_len, !strcmp(address, SOLAR_OS_OSC_PARAMETER_SET),
                                     reply, reply_capacity, reply_len);
    if (!osc_query_address(address)) return ESP_ERR_NOT_FOUND;

    const bool node = strcmp(address, OSC_QUERY_NODE) == 0;
    const bool stream = strcmp(address, OSC_QUERY_STREAMS) == 0;
    const bool binding = strcmp(address, OSC_QUERY_BINDINGS) == 0;
    const char *types;
    if (osc_read_string(packet, packet_len, &offset, &types, &length) != ESP_OK ||
        packet_len - offset < 4U) return ESP_ERR_INVALID_RESPONSE;

    const int32_t request = (int32_t)osc_read_u32(packet + offset);
    offset += 4U;
    if (node) {
        if (strcmp(types, ",i") != 0 || offset != packet_len) return ESP_ERR_INVALID_RESPONSE;
        return osc_query_node(request, reply, reply_capacity, reply_len);
    }

    if(!strcmp(address,OSC_QUERY_RECORDS)) {
        const char *name=NULL;
        if(strcmp(types,",isi") || osc_read_string(packet,packet_len,&offset,&name,&length)!=ESP_OK ||
            !length || length>=SOLAR_OS_STREAM_ID_MAX || packet_len-offset!=4)return ESP_ERR_INVALID_RESPONSE;
        int32_t index=(int32_t)osc_read_u32(packet+offset);
        if(index<0)return ESP_ERR_INVALID_ARG;
        char id[SOLAR_OS_STREAM_ID_MAX];strlcpy(id,name,sizeof(id));
        solar_os_stream_record_schema_t schema;
        esp_err_t err=solar_os_stream_record_schema(id,&schema);
        if(err!=ESP_OK || (unsigned)index>=schema.count) {
            const osc_query_arg_t args[]={OSC_QUERY_INT(request),OSC_QUERY_INT(index),OSC_QUERY_INT(err==ESP_OK?schema.count:0)};
            return solar_os_osc_message_encode("/solaros/reply/records",args,3,reply,reply_capacity,reply_len);
        }
        const solar_os_stream_record_field_t *field=&schema.fields[index];
        char type[]={field->type,0};
        const osc_query_arg_t args[]={OSC_QUERY_INT(request),OSC_QUERY_INT(index),OSC_QUERY_INT(schema.count),
            OSC_QUERY_STRING(id),OSC_QUERY_STRING(field->name),OSC_QUERY_STRING(type),OSC_QUERY_STRING(field->unit)};
        return solar_os_osc_message_encode("/solaros/reply/records",args,7,reply,reply_capacity,reply_len);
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

    if (binding) return osc_query_binding(request, index, name, reply, reply_capacity, reply_len);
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
    if(kind==SOLAR_OS_OSC_QUERY_RECORDS) {
        if(!name || !*name || strlen(name)>=SOLAR_OS_STREAM_ID_MAX || index<0)return ESP_ERR_INVALID_ARG;
        const osc_query_arg_t args[]={OSC_QUERY_INT(request_id),OSC_QUERY_STRING(name),OSC_QUERY_INT(index)};
        return solar_os_osc_message_encode(osc_query_paths[kind],args,3,packet,capacity,bytes);
    }
    if (name != NULL) {
        const size_t max = kind == SOLAR_OS_OSC_QUERY_STREAMS ?
            SOLAR_OS_STREAM_ID_MAX : SOLAR_OS_PARAMETER_PATH_MAX;
        if (name[0] == '\0' || strnlen(name, max) == max) return ESP_ERR_INVALID_ARG;
        const osc_query_arg_t args[] = { OSC_QUERY_INT(request_id), OSC_QUERY_STRING(name) };
        return solar_os_osc_message_encode(osc_query_paths[kind], args, OSC_QUERY_COUNT(args),
                                packet, capacity, bytes);
    }
    const osc_query_arg_t args[] = { OSC_QUERY_INT(request_id), OSC_QUERY_INT(index) };
    const size_t count = kind == SOLAR_OS_OSC_QUERY_NODE ? 1U : OSC_QUERY_COUNT(args);
    return solar_os_osc_message_encode(osc_query_paths[kind], args, count, packet, capacity, bytes);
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
        kind == SOLAR_OS_OSC_QUERY_PARAMETERS ? ",iiissssssfff" :
        kind == SOLAR_OS_OSC_QUERY_BINDINGS ? ",iiisssssssifiii" :
        kind == SOLAR_OS_OSC_QUERY_RECORDS ? ",iiissss" :
        ",iiisssssssifiiii";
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
