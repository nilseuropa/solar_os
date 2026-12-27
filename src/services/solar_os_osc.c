#include "solar_os_osc.h"
#include "solar_os_osc_framing.h"
#include "solar_os_sync.h"

#include <math.h>
#include <string.h>

#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "solar_os_identity.h"
#include "solar_os_parameters.h"
#include "solar_os_stream.h"
#include "solar_os_time.h"

#define OSC_PARAMETER_PREFIX "/solaros/parameter/"
#define OSC_PARAMETER_NORMALIZED_SUFFIX "/normalized"
#define OSC_QUERY_NODE "/solaros/query/node"
#define OSC_QUERY_STREAMS "/solaros/query/streams"
#define OSC_QUERY_PARAMETERS "/solaros/query/parameters"
#define OSC_QUERY_BINDINGS "/solaros/query/bindings"
#define OSC_QUERY_RECORDS "/solaros/query/records"

static bool osc_query_address(const char *address)
{
    return strcmp(address, OSC_QUERY_NODE) == 0 ||
           strcmp(address, OSC_QUERY_STREAMS) == 0 ||
           strcmp(address, OSC_QUERY_PARAMETERS) == 0 ||
           strcmp(address, OSC_QUERY_BINDINGS) == 0 || strcmp(address, OSC_QUERY_RECORDS) == 0;
}

typedef struct {
    bool active;
    solar_os_osc_binding_info_t info;
    float pending_value;
    bool busy;
    solar_os_stream_handle_t sink;
} osc_binding_slot_t;

static EXT_RAM_BSS_ATTR osc_binding_slot_t osc_bindings[SOLAR_OS_OSC_BINDING_MAX];
static SemaphoreHandle_t osc_mutex;
static StaticSemaphore_t osc_mutex_storage;
static uint32_t osc_next_id;
static esp_err_t osc_receive_close_slot(size_t index, uint32_t id, bool remove);

static esp_err_t osc_ensure_mutex(void)
{
    (void)solar_os_mutex_get(&osc_mutex, &osc_mutex_storage);
    return osc_mutex != NULL ? ESP_OK : ESP_ERR_NO_MEM;
}

static bool osc_name_valid(const char *name, size_t capacity)
{
    if (name == NULL || name[0] == '\0' || strnlen(name, capacity) >= capacity) {
        return false;
    }
    for (const unsigned char *p = (const unsigned char *)name; *p != '\0'; p++) {
        if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') ||
              *p == '-' || *p == '_')) {
            return false;
        }
    }
    return true;
}

static bool osc_source_valid(const char *source, size_t capacity)
{
    return source != NULL && source[0] != '\0' &&
           strnlen(source, capacity) < capacity;
}

bool solar_os_osc_address_valid(const char *address)
{
    if (address == NULL || address[0] != '/' || address[1] == '\0' ||
        strnlen(address, SOLAR_OS_OSC_ADDRESS_MAX) >= SOLAR_OS_OSC_ADDRESS_MAX) {
        return false;
    }
    bool component = false;
    for (const unsigned char *p = (const unsigned char *)address + 1U;
         *p != '\0'; p++) {
        if (*p == '/') {
            if (!component) {
                return false;
            }
            component = false;
        } else if (*p <= 0x20U || *p >= 0x7fU || strchr("#*,?[]{}", *p) != NULL) {
            return false;
        } else {
            component = true;
        }
    }
    return component;
}

static int osc_binding_find_id_locked(uint32_t id)
{
    for (size_t i = 0; i < SOLAR_OS_OSC_BINDING_MAX; i++) {
        if (osc_bindings[i].active && osc_bindings[i].info.id == id) {
            return (int)i;
        }
    }
    return -1;
}

static int osc_binding_find_name_locked(const char *name)
{
    for (size_t i = 0; i < SOLAR_OS_OSC_BINDING_MAX; i++) {
        if (osc_bindings[i].active &&
            strcmp(osc_bindings[i].info.config.name, name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

esp_err_t solar_os_osc_bind(const solar_os_osc_binding_config_t *config,
                            uint32_t *binding_id)
{
    if (config == NULL ||
        !osc_name_valid(config->name, sizeof(config->name)) ||
        !osc_source_valid(config->source, sizeof(config->source)) ||
        !solar_os_osc_address_valid(config->address) ||
        config->source_type > SOLAR_OS_OSC_SOURCE_PARAMETER_NORMALIZED ||
        config->value_type > SOLAR_OS_OSC_VALUE_RECORD ||
        config->edge > SOLAR_OS_OSC_EDGE_BOTH ||
        config->direction > SOLAR_OS_OSC_RECEIVE ||
        (config->direction == SOLAR_OS_OSC_SEND && config->interval_ms == 0U) ||
        (config->direction == SOLAR_OS_OSC_RECEIVE &&
         (config->source_type != SOLAR_OS_OSC_SOURCE_STREAM ||
          config->value_type == SOLAR_OS_OSC_VALUE_EVENT ||
          (config->value_type == SOLAR_OS_OSC_VALUE_SCALAR && config->argument >= SOLAR_OS_OSC_ARGUMENT_MAX) || config->delta != 0 ||
          config->send_always ||
          !strncmp(config->address, OSC_PARAMETER_PREFIX, sizeof(OSC_PARAMETER_PREFIX)-1) ||
          solar_os_osc_management_address(config->address))) ||
        !isfinite(config->delta) || config->delta < 0.0f ||
        (config->source_type != SOLAR_OS_OSC_SOURCE_STREAM &&
         config->value_type != SOLAR_OS_OSC_VALUE_SCALAR) ||
        (config->value_type == SOLAR_OS_OSC_VALUE_RECORD &&
         (config->argument & ~SOLAR_OS_OSC_RECORD_OPTIONS)) ||
        osc_ensure_mutex() != ESP_OK) {
        return ESP_ERR_INVALID_ARG;
    }
    if(config->direction==SOLAR_OS_OSC_RECEIVE) {
        solar_os_stream_info_t info;
        esp_err_t err=solar_os_stream_get_info(config->source,&info);
        if(err==ESP_OK && (info.direction==SOLAR_OS_STREAM_DIRECTION_SOURCE ||
            (config->value_type==SOLAR_OS_OSC_VALUE_RECORD ? info.type!=SOLAR_OS_STREAM_TYPE_RECORD :
             info.type!=SOLAR_OS_STREAM_TYPE_SCALAR || strcmp(info.format,"f32"))))return ESP_ERR_NOT_SUPPORTED;
        if(err!=ESP_OK && err!=ESP_ERR_NOT_FOUND)return err;
    }
    xSemaphoreTake(osc_mutex, portMAX_DELAY);
    if (osc_binding_find_name_locked(config->name) >= 0) {
        xSemaphoreGive(osc_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    if (config->direction == SOLAR_OS_OSC_RECEIVE) {
        for(size_t i=0;i<SOLAR_OS_OSC_BINDING_MAX;++i)
            if(osc_bindings[i].active && osc_bindings[i].info.config.direction==SOLAR_OS_OSC_RECEIVE &&
               !strcmp(osc_bindings[i].info.config.source,config->source)) {
                xSemaphoreGive(osc_mutex);return ESP_ERR_INVALID_STATE;
            }
    }
    for (size_t i = 0; i < SOLAR_OS_OSC_BINDING_MAX; i++) {
        if (osc_bindings[i].active) {
            continue;
        }
        memset(&osc_bindings[i], 0, sizeof(osc_bindings[i]));
        osc_next_id++;
        if (osc_next_id == 0U) {
            osc_next_id++;
        }
        osc_bindings[i].active = true;
        osc_bindings[i].info.id = osc_next_id;
        osc_bindings[i].info.config = *config;
        osc_bindings[i].info.last_error = ESP_OK;
        osc_bindings[i].sink = (solar_os_stream_handle_t)SOLAR_OS_STREAM_HANDLE_INIT;
        if (binding_id != NULL) {
            *binding_id = osc_next_id;
        }
        xSemaphoreGive(osc_mutex);
        return ESP_OK;
    }
    xSemaphoreGive(osc_mutex);
    return ESP_ERR_NO_MEM;
}

esp_err_t solar_os_osc_unbind(const char *name)
{
    if (!osc_name_valid(name, SOLAR_OS_OSC_BINDING_NAME_MAX) ||
        osc_ensure_mutex() != ESP_OK) {
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(osc_mutex, portMAX_DELAY);
    const int index = osc_binding_find_name_locked(name);
    uint32_t id=index>=0?osc_bindings[index].info.id:0;
    xSemaphoreGive(osc_mutex);
    return index >= 0 ? osc_receive_close_slot((size_t)index, id, true) : ESP_ERR_NOT_FOUND;
}

esp_err_t solar_os_osc_clear(void)
{
    if (osc_ensure_mutex() != ESP_OK) {
        return ESP_ERR_NO_MEM;
    }
    esp_err_t result=ESP_OK;
    for(size_t i=0;i<SOLAR_OS_OSC_BINDING_MAX;++i) {
        xSemaphoreTake(osc_mutex,portMAX_DELAY);
        uint32_t id=osc_bindings[i].active?osc_bindings[i].info.id:0;
        xSemaphoreGive(osc_mutex);
        esp_err_t one=id?osc_receive_close_slot(i,id,true):ESP_OK;
        if(one!=ESP_OK && result==ESP_OK)result=one;
    }
    return result;
}

size_t solar_os_osc_binding_count(void)
{
    if (osc_ensure_mutex() != ESP_OK) {
        return 0U;
    }
    xSemaphoreTake(osc_mutex, portMAX_DELAY);
    size_t count = 0U;
    for (size_t i = 0; i < SOLAR_OS_OSC_BINDING_MAX; i++) {
        count += osc_bindings[i].active ? 1U : 0U;
    }
    xSemaphoreGive(osc_mutex);
    return count;
}

bool solar_os_osc_binding_get(size_t index, solar_os_osc_binding_info_t *info)
{
    if (info == NULL || osc_ensure_mutex() != ESP_OK) {
        return false;
    }
    xSemaphoreTake(osc_mutex, portMAX_DELAY);
    size_t seen = 0U;
    for (size_t i = 0; i < SOLAR_OS_OSC_BINDING_MAX; i++) {
        if (!osc_bindings[i].active) {
            continue;
        }
        if (seen++ == index) {
            *info = osc_bindings[i].info;
            xSemaphoreGive(osc_mutex);
            return true;
        }
    }
    xSemaphoreGive(osc_mutex);
    return false;
}

bool solar_os_osc_binding_find(const char *name, solar_os_osc_binding_info_t *info)
{
    if (name == NULL || info == NULL || osc_ensure_mutex() != ESP_OK) return false;
    xSemaphoreTake(osc_mutex, portMAX_DELAY);
    const int index = osc_binding_find_name_locked(name);
    if (index >= 0) *info = osc_bindings[index].info;
    xSemaphoreGive(osc_mutex);
    return index >= 0;
}

bool solar_os_osc_management_address(const char *address)
{
    return address && (!strncmp(address, "/solaros/request/", sizeof("/solaros/request/") - 1U) ||
           !strncmp(address, "/solaros/query/", sizeof("/solaros/query/") - 1U) ||
           !strncmp(address, "/solaros/reply/", sizeof("/solaros/reply/") - 1U));
}

esp_err_t solar_os_osc_parameter_read(const char *path, bool normalized, float *value)
{
    if (!value) return ESP_ERR_INVALID_ARG;
    if (!normalized) return solar_os_parameter_get(path, value);
    uint16_t position;
    const esp_err_t err = solar_os_parameter_get_normalized(path, &position);
    if (err == ESP_OK) *value = (float)position / SOLAR_OS_PARAMETER_NORMALIZED_MAX;
    return err;
}

bool solar_os_osc_binding_due(const solar_os_osc_binding_info_t *info,
                              uint64_t now_ms)
{
    return info != NULL && info->config.direction == SOLAR_OS_OSC_SEND &&
        (info->last_sample_ms == 0U ||
         now_ms - info->last_sample_ms >= info->config.interval_ms);
}

void solar_os_osc_sample_prepare(solar_os_osc_binding_info_t *info,
    uint64_t now_ms, float value, bool *send, bool *send_integer)
{
    *send = false;
    *send_integer = false;
    const bool had_value = info->has_value;
    const float previous = info->last_value;
    info->source_available = true;
    info->has_value = true;
    info->last_value = value;
    info->last_sample_ms = now_ms;
    info->last_error = ESP_OK;

    if (info->config.value_type == SOLAR_OS_OSC_VALUE_EVENT) {
        const bool old_level = previous != 0.0f;
        const bool new_level = value != 0.0f;
        const bool rising = had_value && !old_level && new_level;
        const bool falling = had_value && old_level && !new_level;
        *send = (rising && info->config.edge != SOLAR_OS_OSC_EDGE_FALLING) ||
                (falling && info->config.edge != SOLAR_OS_OSC_EDGE_RISING);
        *send_integer = true;
    } else {
        const bool changed = !info->has_sent_value ||
            (info->config.delta > 0.0f ?
                 fabsf(value - info->last_sent_value) >= info->config.delta :
                 value != info->last_sent_value);
        *send = info->config.send_always || changed;
    }
}

esp_err_t solar_os_osc_binding_prepare(uint32_t id,
                                       uint64_t now_ms,
                                       float value,
                                       bool *send,
                                       bool *send_integer)
{
    if (id == 0U || !isfinite(value) || send == NULL || send_integer == NULL ||
        osc_ensure_mutex() != ESP_OK) {
        return ESP_ERR_INVALID_ARG;
    }
    *send = false;
    *send_integer = false;
    xSemaphoreTake(osc_mutex, portMAX_DELAY);
    const int index = osc_binding_find_id_locked(id);
    if (index < 0) {
        xSemaphoreGive(osc_mutex);
        return ESP_ERR_NOT_FOUND;
    }
    osc_binding_slot_t *slot = &osc_bindings[index];
    solar_os_osc_binding_info_t *info = &slot->info;
    solar_os_osc_sample_prepare(info, now_ms, value, send, send_integer);
    if (*send) {
        slot->pending_value = value;
    }
    xSemaphoreGive(osc_mutex);
    return ESP_OK;
}

void solar_os_osc_binding_note_error(uint32_t id,
                                     uint64_t now_ms,
                                     esp_err_t error,
                                     bool send_error)
{
    if (id == 0U || osc_ensure_mutex() != ESP_OK) {
        return;
    }
    xSemaphoreTake(osc_mutex, portMAX_DELAY);
    const int index = osc_binding_find_id_locked(id);
    if (index >= 0) {
        solar_os_osc_binding_info_t *info = &osc_bindings[index].info;
        info->last_sample_ms = now_ms;
        info->last_error = error;
        if (send_error) {
            info->send_errors++;
        } else {
            info->source_available = false;
            info->source_errors++;
        }
    }
    xSemaphoreGive(osc_mutex);
}

void solar_os_osc_binding_note_sent(uint32_t id, uint64_t now_ms)
{
    if (id == 0U || osc_ensure_mutex() != ESP_OK) {
        return;
    }
    xSemaphoreTake(osc_mutex, portMAX_DELAY);
    const int index = osc_binding_find_id_locked(id);
    if (index >= 0) {
        osc_binding_slot_t *slot = &osc_bindings[index];
        slot->info.has_sent_value = true;
        slot->info.last_sent_value = slot->pending_value;
        slot->info.last_send_ms = now_ms;
        slot->info.sent++;
        slot->info.last_error = ESP_OK;
    }
    xSemaphoreGive(osc_mutex);
}

void solar_os_osc_bindings_resend_scalars(void)
{
    if (osc_ensure_mutex() != ESP_OK) return;
    xSemaphoreTake(osc_mutex, portMAX_DELAY);
    for (size_t i = 0; i < SOLAR_OS_OSC_BINDING_MAX; ++i) {
        osc_binding_slot_t *slot = &osc_bindings[i];
        if (slot->active && slot->info.config.direction == SOLAR_OS_OSC_SEND &&
            slot->info.config.value_type == SOLAR_OS_OSC_VALUE_SCALAR) {
            slot->info.has_sent_value = false;
        }
    }
    xSemaphoreGive(osc_mutex);
}

static esp_err_t osc_read_string(const uint8_t *packet,
                                 size_t packet_len,
                                 size_t *offset,
                                 const char **text,
                                 size_t *text_len)
{
    if (packet == NULL || offset == NULL || text == NULL || text_len == NULL ||
        *offset >= packet_len) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    const size_t start = *offset;
    size_t end = start;
    while (end < packet_len && packet[end] != 0U) {
        end++;
    }
    if (end == packet_len) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    const size_t padded = (end + 4U) & ~(size_t)3U;
    if (padded > packet_len) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    for (size_t i = end; i < padded; i++) {
        if (packet[i] != 0U) {
            return ESP_ERR_INVALID_RESPONSE;
        }
    }
    *text = (const char *)&packet[start];
    *text_len = end - start;
    *offset = padded;
    return ESP_OK;
}

static esp_err_t osc_parameter_path(const char *address,
                                    size_t address_len,
                                    char *path,
                                    size_t path_len,
                                    bool *normalized)
{
    const size_t prefix_len = sizeof(OSC_PARAMETER_PREFIX) - 1U;
    const size_t suffix_len = sizeof(OSC_PARAMETER_NORMALIZED_SUFFIX) - 1U;
    if (normalized == NULL || address_len <= prefix_len ||
        memcmp(address, OSC_PARAMETER_PREFIX, prefix_len) != 0) {
        return ESP_ERR_NOT_FOUND;
    }
    size_t effective_len = address_len;
    *normalized = false;
    if (address_len > prefix_len + suffix_len &&
        memcmp(address + address_len - suffix_len,
               OSC_PARAMETER_NORMALIZED_SUFFIX, suffix_len) == 0) {
        effective_len -= suffix_len;
        *normalized = true;
    }
    if (effective_len - prefix_len >= path_len) {
        return ESP_ERR_NOT_FOUND;
    }
    size_t out = 0U;
    bool component = false;
    for (size_t i = prefix_len; i < effective_len; i++) {
        const unsigned char ch = (unsigned char)address[i];
        if (ch == '/') {
            if (!component) {
                return ESP_ERR_INVALID_RESPONSE;
            }
            path[out++] = '.';
            component = false;
        } else if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
                     ch == '-' || ch == '_' || ch == '.')) {
            return ESP_ERR_INVALID_RESPONSE;
        } else {
            path[out++] = (char)ch;
            component = true;
        }
    }
    if (!component) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    path[out] = '\0';
    return ESP_OK;
}

#include "solar_os_osc_query.inc"
#include "solar_os_osc_monitor.inc"
#include "solar_os_osc_receive.inc"

static esp_err_t osc_dispatch_message(const osc_message_t *message,
                                      solar_os_osc_dispatch_result_t *result)
{
    const char *address=message->address,*types=message->types;
    size_t address_len=message->address_len;
    float value=message->values[0];

    char path[SOLAR_OS_PARAMETER_PATH_MAX];
    bool normalized = false;
    esp_err_t err = osc_parameter_path(address, address_len, path, sizeof(path),
                             &normalized);
    if (err == ESP_ERR_NOT_FOUND) {
        result->unknown_paths++;
        result->messages++;
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }
    if (normalized) {
        solar_os_parameter_info_t info;
        err = solar_os_parameter_find(path, &info);
        if (err == ESP_OK &&
            (types[1] == 'i' || value < 0.0f || value > 1.0f)) {
            err = ESP_ERR_INVALID_ARG;
        }
        if (err == ESP_OK) {
            const uint16_t normalized_value = (uint16_t)lroundf(
                value * (float)SOLAR_OS_PARAMETER_NORMALIZED_MAX);
            err = solar_os_parameter_set_normalized(path, normalized_value);
        }
    } else {
        err = solar_os_parameter_set(path, value);
    }
    result->messages++;
    if (err == ESP_OK) {
        result->applied++;
        return ESP_OK;
    }
    if (err == ESP_ERR_NOT_FOUND) {
        result->unknown_paths++;
        return ESP_OK;
    }
    if (err == ESP_ERR_INVALID_ARG) {
        result->rejected_values++;
        return ESP_OK;
    }
    return err;
}

esp_err_t solar_os_osc_dispatch_packet(
    const uint8_t *packet,
    size_t packet_len,
    solar_os_osc_dispatch_result_t *result)
{
    if (packet == NULL || result == NULL || packet_len == 0U ||
        packet_len > SOLAR_OS_OSC_PACKET_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(result, 0, sizeof(*result));
    osc_packet_t decoded={0};
    esp_err_t err=osc_parse_packet(packet,packet_len,0,&decoded);
    if(err!=ESP_OK)return err;
    if(osc_ensure_mutex()!=ESP_OK)return ESP_ERR_NO_MEM;
    bool pinned[SOLAR_OS_OSC_BINDING_MAX]={0};
    err=osc_receive_pin(&decoded,pinned);
    if(err!=ESP_OK)return err;
    for(size_t i=0;i<decoded.count;++i) {
        err=osc_receive_message(&decoded.messages[i],pinned,result);
        if(err==ESP_ERR_NOT_FOUND)err=osc_dispatch_message(&decoded.messages[i],result);
        else ++result->messages;
        if(err!=ESP_OK)break;
    }
    xSemaphoreTake(osc_mutex,portMAX_DELAY);
    for(size_t i=0;i<SOLAR_OS_OSC_BINDING_MAX;++i)if(pinned[i])osc_bindings[i].busy=false;
    xSemaphoreGive(osc_mutex);
    return err;
}

static esp_err_t osc_encode(const char *address,
                            char type,
                            uint32_t raw,
                            uint8_t *packet,
                            size_t packet_capacity,
                            size_t *packet_len)
{
    if (!solar_os_osc_address_valid(address) || packet == NULL || packet_len == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    const size_t address_len = strlen(address) + 1U;
    const size_t address_padded = (address_len + 3U) & ~(size_t)3U;
    const size_t total = address_padded + 4U + 4U;
    if (total > packet_capacity || total > SOLAR_OS_OSC_PACKET_MAX) {
        return ESP_ERR_INVALID_SIZE;
    }
    memset(packet, 0, total);
    memcpy(packet, address, address_len);
    packet[address_padded] = ',';
    packet[address_padded + 1U] = (uint8_t)type;
    osc_write_u32(&packet[address_padded + 4U], raw);
    *packet_len = total;
    return ESP_OK;
}

esp_err_t solar_os_osc_encode_float(const char *address,
                                    float value,
                                    uint8_t *packet,
                                    size_t packet_capacity,
                                    size_t *packet_len)
{
    return solar_os_osc_encode_floats(address, &value, 1, packet, packet_capacity, packet_len);
}

esp_err_t solar_os_osc_encode_floats(const char *address,
    const float *values, size_t count, uint8_t *packet, size_t capacity, size_t *packet_len)
{
    if (!solar_os_osc_address_valid(address) || !values || !count || count > SOLAR_OS_OSC_ARGUMENT_MAX ||
        !packet || !packet_len) return ESP_ERR_INVALID_ARG;
    for (size_t i = 0; i < count; ++i)
        if (!isfinite(values[i])) return ESP_ERR_INVALID_ARG;
    size_t address_bytes = (strlen(address) + 4U) & ~(size_t)3U;
    size_t type_bytes = (count + 5U) & ~(size_t)3U;
    size_t total = address_bytes + type_bytes + count * 4U;
    if (total > capacity || total > SOLAR_OS_OSC_PACKET_MAX) return ESP_ERR_INVALID_SIZE;
    memset(packet, 0, total);
    memcpy(packet, address, strlen(address));
    packet[address_bytes] = ',';
    for (size_t i = 0; i < count; ++i) {
        packet[address_bytes + 1U + i] = 'f';
        uint32_t raw;
        memcpy(&raw, &values[i], sizeof(raw));
        osc_write_u32(packet + address_bytes + type_bytes + i * 4U, raw);
    }
    *packet_len = total;
    return ESP_OK;
}

esp_err_t solar_os_osc_encode_int(const char *address,
                                  int32_t value,
                                  uint8_t *packet,
                                  size_t packet_capacity,
                                  size_t *packet_len)
{
    return osc_encode(address, 'i', (uint32_t)value,
                      packet, packet_capacity, packet_len);
}

const char *solar_os_osc_source_name(solar_os_osc_source_t source)
{
    switch (source) {
    case SOLAR_OS_OSC_SOURCE_CONTROL: return "control";
    case SOLAR_OS_OSC_SOURCE_PARAMETER: return "parameter";
    case SOLAR_OS_OSC_SOURCE_PARAMETER_NORMALIZED: return "parameter-normalized";
    default: return "stream";
    }
}

const char *solar_os_osc_value_name(solar_os_osc_value_t value)
{
    return value == SOLAR_OS_OSC_VALUE_RECORD ? "record" : value == SOLAR_OS_OSC_VALUE_EVENT ? "event" : "scalar";
}

const char *solar_os_osc_edge_name(solar_os_osc_edge_t edge)
{
    if (edge == SOLAR_OS_OSC_EDGE_RISING) {
        return "rising";
    }
    if (edge == SOLAR_OS_OSC_EDGE_FALLING) {
        return "falling";
    }
    return "both";
}
