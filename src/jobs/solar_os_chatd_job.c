#include "solar_os_chatd_job.h"

#include <ctype.h>
#include <errno.h>
#include <time.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "solar_os_chat_protocol.h"
#include "solar_os_config.h"
#include "solar_os_jobs.h"
#include "solar_os_json_scan.h"
#include "solar_os_log.h"
#include "solar_os_memory.h"
#include "solar_os_storage.h"
#include "solar_os_task.h"
#if SOLAR_OS_PACKAGE_SERVICE_SC2
#include "esp_random.h"
#include "sc2.h"
#include "sc2_minirelay.h"
#include "solar_os_sc2.h"
#include "solar_os_sc2_engine.h"
#define CHATD_SC2 1
#else
#define CHATD_SC2 0
#endif

#define CHATD_DEFAULT_PORT 7777U
#define CHATD_MAX_CLIENTS 6U
#define CHATD_MAX_CHANNELS 32U
#define CHATD_LINE_MAX (SOLAR_OS_CHAT_TEXT_MAX * 6U + 768U)
#define CHATD_RX_CHUNK_SIZE 384U
/* 10 KiB with the SC2 mini-relay (Ed25519 verify on the worker stack). */
#define CHATD_TASK_STACK (CHATD_SC2 ? 10240U : 8192U)
#define CHATD_TASK_PRIORITY (tskIDLE_PRIORITY + 2)
#define CHATD_SELECT_TIMEOUT_MS 250U
#define CHATD_STOP_WAIT_MS 2000U
#define CHATD_DEFAULT_CHANNEL "general"
#define CHATD_HISTORY_COUNT 64U
#define CHATD_HISTORY_TYPE_MAX 16U

static const char *TAG = "solar_os_chatd";

enum { CHATD_PROTO_UNKNOWN = 0, CHATD_PROTO_V1, CHATD_PROTO_SC2 };

typedef struct {
    bool active;
    bool authed;
    uint8_t proto; /* CHATD_PROTO_*: decided by the first line */
    int fd;
    uint32_t joined_mask;
    char user[SOLAR_OS_CHAT_USER_MAX];
    char device[SOLAR_OS_CHAT_DEVICE_MAX];
    char from[SOLAR_OS_CHAT_USER_MAX];
    char peer[40];
    char *line;
    size_t line_len;
    uint32_t rx_count;
    uint32_t tx_count;
} chatd_client_t;

typedef struct {
    bool valid;
    uint64_t message_id;
    char type[CHATD_HISTORY_TYPE_MAX];
    char channel[SOLAR_OS_CHAT_CHANNEL_MAX];
    char from[SOLAR_OS_CHAT_USER_MAX];
    char text[SOLAR_OS_CHAT_TEXT_MAX];
    uint64_t timestamp;
} chatd_history_entry_t;

typedef struct {
    bool running;
    volatile bool stop_requested;
    TaskHandle_t task;
    int listen_fd;
    uint16_t port;
    bool token_set;
    char token[SOLAR_OS_CHAT_TOKEN_MAX];
    char channels[CHATD_MAX_CHANNELS][SOLAR_OS_CHAT_CHANNEL_MAX];
    size_t channel_count;
    chatd_client_t clients[CHATD_MAX_CLIENTS];
    char *tx_line;
    char *text_arg;
    chatd_history_entry_t *history;
    size_t history_head;
    size_t history_count;
    uint64_t next_message_id;
    FILE *history_file;
    char history_path[SOLAR_OS_STORAGE_PATH_MAX];
    uint32_t connection_count;
    uint32_t message_count;
    uint32_t dropped_count;
    esp_err_t last_error;
    bool legacy_v1; /* v1 clients accepted (default) */
#if CHATD_SC2
    bool sc2;       /* SC2 mini-relay (default when there is PSRAM for it) */
    sc2_mr_t *mr;
    char sc2_id[48];
#endif
} chatd_job_state_t;

typedef struct {
    char *data;
    size_t len;
    size_t cap;
    bool ok;
} chatd_json_builder_t;

static chatd_job_state_t *chatd_state;
#define chatd_job (*chatd_state)

static uint64_t chatd_now_ms(void)
{
    return (uint64_t)(esp_timer_get_time() / 1000LL);
}

static uint64_t chatd_next_message_id(chatd_job_state_t *state)
{
    struct timeval now;
    uint64_t candidate = 0;
    if (gettimeofday(&now, NULL) == 0 && now.tv_sec >= 1577836800LL) {
        candidate = (uint64_t)now.tv_sec * 1000000ULL +
            (uint64_t)now.tv_usec;
    } else {
        candidate = (uint64_t)esp_timer_get_time();
    }
    if (candidate <= state->next_message_id) {
        candidate = state->next_message_id + 1U;
    }
    state->next_message_id = candidate;
    return candidate;
}

static void chatd_builder_init(chatd_json_builder_t *builder, char *data, size_t cap)
{
    builder->data = data;
    builder->len = 0;
    builder->cap = cap;
    builder->ok = data != NULL && cap > 0;
    if (builder->ok) {
        builder->data[0] = '\0';
    }
}

static void chatd_builder_putn(chatd_json_builder_t *builder, const char *text, size_t len)
{
    if (builder == NULL || !builder->ok || text == NULL) {
        return;
    }
    if (len >= builder->cap || builder->len >= builder->cap - len) {
        builder->ok = false;
        return;
    }
    memcpy(builder->data + builder->len, text, len);
    builder->len += len;
    builder->data[builder->len] = '\0';
}

static void chatd_builder_put(chatd_json_builder_t *builder, const char *text)
{
    chatd_builder_putn(builder, text, text != NULL ? strlen(text) : 0);
}

static void chatd_builder_putc(chatd_json_builder_t *builder, char ch)
{
    chatd_builder_putn(builder, &ch, 1);
}

static void chatd_builder_put_u64(chatd_json_builder_t *builder, uint64_t value)
{
    char tmp[24];
    const int written = snprintf(tmp, sizeof(tmp), "%" PRIu64, value);
    if (written < 0 || (size_t)written >= sizeof(tmp)) {
        builder->ok = false;
        return;
    }
    chatd_builder_putn(builder, tmp, (size_t)written);
}

static void chatd_builder_put_json_string(chatd_json_builder_t *builder, const char *text)
{
    static const char hex[] = "0123456789abcdef";

    chatd_builder_putc(builder, '"');
    if (text != NULL) {
        for (const unsigned char *p = (const unsigned char *)text; *p != '\0'; p++) {
            switch (*p) {
            case '"':
                chatd_builder_put(builder, "\\\"");
                break;
            case '\\':
                chatd_builder_put(builder, "\\\\");
                break;
            case '\b':
                chatd_builder_put(builder, "\\b");
                break;
            case '\f':
                chatd_builder_put(builder, "\\f");
                break;
            case '\n':
                chatd_builder_put(builder, "\\n");
                break;
            case '\r':
                chatd_builder_put(builder, "\\r");
                break;
            case '\t':
                chatd_builder_put(builder, "\\t");
                break;
            default:
                if (*p < 0x20) {
                    char escaped[7] = {
                        '\\',
                        'u',
                        '0',
                        '0',
                        hex[*p >> 4],
                        hex[*p & 0x0f],
                        '\0',
                    };
                    chatd_builder_putn(builder, escaped, 6);
                } else {
                    chatd_builder_putc(builder, (char)*p);
                }
                break;
            }
        }
    }
    chatd_builder_putc(builder, '"');
}

static void chatd_builder_put_field(chatd_json_builder_t *builder,
                                    const char *name,
                                    const char *value)
{
    if (value == NULL || value[0] == '\0') {
        return;
    }
    chatd_builder_put(builder, ",\"");
    chatd_builder_put(builder, name);
    chatd_builder_put(builder, "\":");
    chatd_builder_put_json_string(builder, value);
}

static bool chatd_build_event_at(chatd_job_state_t *state,
                                 const char *type,
                                 const char *channel,
                                 const char *from,
                                 const char *text,
                                 bool include_ts,
                                 uint64_t timestamp,
                                 uint64_t message_id,
                                 int code,
                                 bool include_code)
{
    chatd_json_builder_t builder;
    chatd_builder_init(&builder, state->tx_line, CHATD_LINE_MAX);
    chatd_builder_put(&builder, "{\"type\":");
    chatd_builder_put_json_string(&builder, type);
    chatd_builder_put_field(&builder, "channel", channel);
    chatd_builder_put_field(&builder, "from", from);
    chatd_builder_put_field(&builder, "text", text);
    if (include_ts) {
        chatd_builder_put(&builder, ",\"ts\":");
        chatd_builder_put_u64(&builder, timestamp);
    }
    if (message_id != 0) {
        chatd_builder_put(&builder, ",\"id\":");
        chatd_builder_put_u64(&builder, message_id);
    }
    if (include_code) {
        chatd_builder_put(&builder, ",\"code\":");
        chatd_builder_put_u64(&builder, (uint64_t)code);
    }
    chatd_builder_put(&builder, "}\n");
    return builder.ok;
}

static bool chatd_build_event(chatd_job_state_t *state,
                              const char *type,
                              const char *channel,
                              const char *from,
                              const char *text,
                              bool include_ts,
                              int code,
                              bool include_code)
{
    return chatd_build_event_at(state,
                                type,
                                channel,
                                from,
                                text,
                                include_ts,
                                chatd_now_ms(),
                                0,
                                code,
                                include_code);
}

static bool chatd_build_channel_event(chatd_job_state_t *state, const char *channel)
{
    chatd_json_builder_t builder;
    chatd_builder_init(&builder, state->tx_line, CHATD_LINE_MAX);
    chatd_builder_put(&builder, "{\"type\":\"channel\",\"name\":");
    chatd_builder_put_json_string(&builder, channel);
    chatd_builder_put(&builder, "}\n");
    return builder.ok;
}

static bool chatd_send_raw(chatd_client_t *client, const char *line)
{
    if (client == NULL || !client->active || line == NULL) {
        return false;
    }

    const char *p = line;
    size_t remaining = strlen(line);
    while (remaining > 0) {
        const ssize_t sent = send(client->fd, p, remaining, 0);
        if (sent < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        if (sent == 0) {
            return false;
        }
        p += sent;
        remaining -= (size_t)sent;
    }
    client->tx_count++;
    return true;
}

static bool chatd_send_event(chatd_job_state_t *state,
                             chatd_client_t *client,
                             const char *type,
                             const char *channel,
                             const char *from,
                             const char *text,
                             bool include_ts,
                             int code,
                             bool include_code)
{
    return chatd_build_event(state, type, channel, from, text, include_ts, code, include_code) &&
        chatd_send_raw(client, state->tx_line);
}

static bool chatd_send_channel_event(chatd_job_state_t *state,
                                     chatd_client_t *client,
                                     const char *channel)
{
    return chatd_build_channel_event(state, channel) && chatd_send_raw(client, state->tx_line);
}

static void chatd_close_client(chatd_job_state_t *state, size_t index, bool notify);

static void chatd_store_history(chatd_job_state_t *state,
                                const char *type,
                                const char *channel,
                                const char *from,
                                const char *text,
                                uint64_t timestamp,
                                uint64_t message_id)
{
    if (state == NULL || state->history == NULL || type == NULL || channel == NULL ||
        channel[0] == '\0' || strcmp(type, "msg") != 0 || message_id == 0) {
        return;
    }

    const size_t index = state->history_head;
    chatd_history_entry_t *entry = &state->history[index];
    memset(entry, 0, sizeof(*entry));
    entry->valid = true;
    entry->message_id = message_id;
    strlcpy(entry->type, type, sizeof(entry->type));
    strlcpy(entry->channel, channel, sizeof(entry->channel));
    if (from != NULL) {
        strlcpy(entry->from, from, sizeof(entry->from));
    }
    if (text != NULL) {
        strlcpy(entry->text, text, sizeof(entry->text));
    }
    entry->timestamp = timestamp;

    state->history_head = (state->history_head + 1U) % CHATD_HISTORY_COUNT;
    if (state->history_count < CHATD_HISTORY_COUNT) {
        state->history_count++;
    }
}

static void chatd_drop_channel_history(chatd_job_state_t *state, const char *channel)
{
    if (state == NULL || state->history == NULL || channel == NULL || channel[0] == '\0') {
        return;
    }

    for (size_t i = 0; i < CHATD_HISTORY_COUNT; i++) {
        chatd_history_entry_t *entry = &state->history[i];
        if (entry->valid && strcmp(entry->channel, channel) == 0) {
            entry->valid = false;
        }
    }
}

static void chatd_append_history_dump(chatd_job_state_t *state, const char *line)
{
    if (state == NULL || state->history_file == NULL || line == NULL) {
        return;
    }

    fputs(line, state->history_file);
    fflush(state->history_file);
}

static void chatd_send_history(chatd_job_state_t *state,
                               chatd_client_t *client,
                               size_t channel_index,
                               uint64_t cursor)
{
    if (state == NULL || client == NULL || state->history == NULL ||
        channel_index >= state->channel_count || state->history_count == 0) {
        return;
    }

    const char *channel = state->channels[channel_index];
    const size_t oldest =
        state->history_count == CHATD_HISTORY_COUNT ? state->history_head : 0U;
    for (size_t logical = 0; logical < state->history_count; logical++) {
        const size_t index = (oldest + logical) % CHATD_HISTORY_COUNT;
        const chatd_history_entry_t *entry = &state->history[index];
        if (!entry->valid || strcmp(entry->channel, channel) != 0 ||
            entry->message_id <= cursor) {
            continue;
        }
        if (!chatd_build_event_at(state,
                                  entry->type,
                                  entry->channel,
                                  entry->from,
                                  entry->text,
                                  true,
                                  entry->timestamp,
                                  entry->message_id,
                                  0,
                                  false) ||
            !chatd_send_raw(client, state->tx_line)) {
            state->dropped_count++;
            break;
        }
    }
}

static void chatd_broadcast_event(chatd_job_state_t *state,
                                  size_t channel_index,
                                  const char *type,
                                  const char *from,
                                  const char *text,
                                  bool include_ts,
                                  int exclude_index)
{
    if (state == NULL || channel_index >= state->channel_count) {
        return;
    }
    const uint64_t timestamp = include_ts ? chatd_now_ms() : 0;
    const uint64_t message_id = strcmp(type, "msg") == 0 ?
        chatd_next_message_id(state) : 0;
    const char *channel = state->channels[channel_index];
    if (!chatd_build_event_at(state,
                              type,
                              channel,
                              from,
                              text,
                              include_ts,
                              timestamp,
                              message_id,
                              0,
                              false)) {
        state->dropped_count++;
        return;
    }
    if (message_id != 0) {
        chatd_store_history(state,
                            type,
                            channel,
                            from,
                            text,
                            timestamp,
                            message_id);
    }
    chatd_append_history_dump(state, state->tx_line);

    const uint32_t mask = 1UL << channel_index;
    for (size_t i = 0; i < CHATD_MAX_CLIENTS; i++) {
        chatd_client_t *client = &state->clients[i];
        if (!client->active || !client->authed || (client->joined_mask & mask) == 0 ||
            (exclude_index >= 0 && (size_t)exclude_index == i)) {
            continue;
        }
        if (!chatd_send_raw(client, state->tx_line)) {
            state->dropped_count++;
            chatd_close_client(state, i, false);
        }
    }
}

static void chatd_broadcast_global_event(chatd_job_state_t *state,
                                         const char *type,
                                         const char *channel,
                                         const char *from,
                                         const char *text,
                                         bool include_ts,
                                         int exclude_index)
{
    if (state == NULL) {
        return;
    }

    const uint64_t timestamp = include_ts ? chatd_now_ms() : 0;
    if (!chatd_build_event_at(state,
                              type,
                              channel,
                              from,
                              text,
                              include_ts,
                              timestamp,
                              0,
                              0,
                              false)) {
        state->dropped_count++;
        return;
    }
    chatd_append_history_dump(state, state->tx_line);

    for (size_t i = 0; i < CHATD_MAX_CLIENTS; i++) {
        chatd_client_t *client = &state->clients[i];
        if (!client->active || !client->authed ||
            (exclude_index >= 0 && (size_t)exclude_index == i)) {
            continue;
        }
        if (!chatd_send_raw(client, state->tx_line)) {
            state->dropped_count++;
            chatd_close_client(state, i, false);
        }
    }
}

static void chatd_broadcast_channel(chatd_job_state_t *state, size_t channel_index)
{
    if (state == NULL || channel_index >= state->channel_count) {
        return;
    }
    if (!chatd_build_channel_event(state, state->channels[channel_index])) {
        state->dropped_count++;
        return;
    }

    for (size_t i = 0; i < CHATD_MAX_CLIENTS; i++) {
        chatd_client_t *client = &state->clients[i];
        if (!client->active || !client->authed) {
            continue;
        }
        if (!chatd_send_raw(client, state->tx_line)) {
            state->dropped_count++;
            chatd_close_client(state, i, false);
        }
    }
}

static bool chatd_text_arg_valid(const char *text, size_t max_len, bool allow_empty)
{
    if (text == NULL) {
        return allow_empty;
    }
    const size_t len = strlen(text);
    if (len >= max_len || (!allow_empty && len == 0)) {
        return false;
    }
    for (const unsigned char *p = (const unsigned char *)text; *p != '\0'; p++) {
        if (*p < 0x20 || *p == 0x7f) {
            return false;
        }
    }
    return true;
}

static bool chatd_channel_valid(const char *channel)
{
    if (!chatd_text_arg_valid(channel, SOLAR_OS_CHAT_CHANNEL_MAX, false)) {
        return false;
    }
    for (const unsigned char *p = (const unsigned char *)channel; *p != '\0'; p++) {
        if (isspace(*p) || *p == '/' || *p == '\\') {
            return false;
        }
    }
    return true;
}

static int chatd_find_channel(chatd_job_state_t *state, const char *channel)
{
    if (state == NULL || channel == NULL) {
        return -1;
    }
    for (size_t i = 0; i < state->channel_count; i++) {
        if (strcmp(state->channels[i], channel) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static int chatd_add_channel(chatd_job_state_t *state, const char *channel, bool *created)
{
    if (created != NULL) {
        *created = false;
    }
    if (!chatd_channel_valid(channel)) {
        return -1;
    }

    const int existing = chatd_find_channel(state, channel);
    if (existing >= 0) {
        return existing;
    }
    if (state->channel_count >= CHATD_MAX_CHANNELS) {
        return -1;
    }

    const size_t index = state->channel_count++;
    strlcpy(state->channels[index], channel, sizeof(state->channels[index]));
    if (created != NULL) {
        *created = true;
    }
    return (int)index;
}

static void chatd_make_from(chatd_client_t *client)
{
    if (client == NULL) {
        return;
    }
    if (client->device[0] != '\0') {
        snprintf(client->from, sizeof(client->from), "%s@%s", client->user, client->device);
    } else {
        strlcpy(client->from, client->user, sizeof(client->from));
    }
}

static void chatd_client_join(chatd_job_state_t *state,
                              size_t client_index,
                              const char *channel,
                              uint64_t cursor)
{
    chatd_client_t *client = &state->clients[client_index];
    bool created = false;
    const int channel_index = chatd_add_channel(state, channel, &created);
    if (channel_index < 0) {
        (void)chatd_send_event(state,
                               client,
                               "error",
                               NULL,
                               NULL,
                               "invalid or full channel",
                               false,
                               400,
                               true);
        return;
    }

    if (created) {
        chatd_broadcast_channel(state, (size_t)channel_index);
    } else {
        (void)chatd_send_channel_event(state, client, state->channels[channel_index]);
    }

    const uint32_t mask = 1UL << (uint32_t)channel_index;
    const bool first_join = (client->joined_mask & mask) == 0;
    client->joined_mask |= mask;
    (void)chatd_send_event(state,
                           client,
                           "joined",
                           state->channels[channel_index],
                           client->from,
                           "joined",
                           true,
                           0,
                           false);
    chatd_send_history(state, client, (size_t)channel_index, cursor);
    if (first_join) {
        chatd_broadcast_event(state,
                              (size_t)channel_index,
                              "presence",
                              client->from,
                              "joined",
                              true,
                              (int)client_index);
    }
}

static uint32_t chatd_mask_without_channel(uint32_t mask, size_t channel_index)
{
    const uint32_t lower_mask = channel_index == 0 ? 0U : ((1UL << channel_index) - 1U);
    const uint32_t lower = mask & lower_mask;
    const uint32_t upper = channel_index + 1U >= 32U ? 0U : mask >> (channel_index + 1U);
    return lower | (upper << channel_index);
}

static void chatd_client_leave(chatd_job_state_t *state, size_t client_index, const char *channel)
{
    chatd_client_t *client = &state->clients[client_index];
    const int channel_index = chatd_find_channel(state, channel);
    if (channel_index < 0) {
        (void)chatd_send_event(state,
                               client,
                               "error",
                               NULL,
                               NULL,
                               "unknown channel",
                               false,
                               404,
                               true);
        return;
    }

    const uint32_t mask = 1UL << (uint32_t)channel_index;
    if ((client->joined_mask & mask) == 0) {
        (void)chatd_send_event(state,
                               client,
                               "left",
                               state->channels[channel_index],
                               client->from,
                               "left",
                               true,
                               0,
                               false);
        return;
    }

    client->joined_mask &= ~mask;
    (void)chatd_send_event(state,
                           client,
                           "left",
                           state->channels[channel_index],
                           client->from,
                           "left",
                           true,
                           0,
                           false);
    chatd_broadcast_event(state,
                          (size_t)channel_index,
                          "presence",
                          client->from,
                          "left",
                          true,
                          (int)client_index);
}

static void chatd_client_delete_channel(chatd_job_state_t *state,
                                        size_t client_index,
                                        const char *channel)
{
    chatd_client_t *client = &state->clients[client_index];
    const int channel_index = chatd_find_channel(state, channel);
    if (channel_index < 0) {
        (void)chatd_send_event(state,
                               client,
                               "error",
                               NULL,
                               NULL,
                               "unknown channel",
                               false,
                               404,
                               true);
        return;
    }
    if (strcmp(state->channels[channel_index], CHATD_DEFAULT_CHANNEL) == 0) {
        (void)chatd_send_event(state,
                               client,
                               "error",
                               state->channels[channel_index],
                               NULL,
                               "default channel cannot be deleted",
                               false,
                               403,
                               true);
        return;
    }

    char removed[SOLAR_OS_CHAT_CHANNEL_MAX];
    strlcpy(removed, state->channels[channel_index], sizeof(removed));

    chatd_broadcast_global_event(state,
                                 "deleted",
                                 removed,
                                 client->from,
                                 "deleted",
                                 true,
                                 -1);

    const size_t remove_index = (size_t)channel_index;
    for (size_t i = remove_index; i + 1U < state->channel_count; i++) {
        strlcpy(state->channels[i], state->channels[i + 1U], sizeof(state->channels[i]));
    }
    if (state->channel_count > 0) {
        state->channel_count--;
    }

    for (size_t i = 0; i < CHATD_MAX_CLIENTS; i++) {
        state->clients[i].joined_mask =
            chatd_mask_without_channel(state->clients[i].joined_mask, remove_index);
    }
    chatd_drop_channel_history(state, removed);
}

static void chatd_client_message(chatd_job_state_t *state,
                                 size_t client_index,
                                 const char *channel,
                                 const char *text)
{
    chatd_client_t *client = &state->clients[client_index];
    const int channel_index = chatd_find_channel(state, channel);
    if (channel_index < 0) {
        (void)chatd_send_event(state,
                               client,
                               "error",
                               NULL,
                               NULL,
                               "unknown channel",
                               false,
                               404,
                               true);
        return;
    }

    const uint32_t mask = 1UL << (uint32_t)channel_index;
    if ((client->joined_mask & mask) == 0) {
        (void)chatd_send_event(state,
                               client,
                               "error",
                               state->channels[channel_index],
                               NULL,
                               "not joined",
                               false,
                               403,
                               true);
        return;
    }

    chatd_broadcast_event(state,
                          (size_t)channel_index,
                          "msg",
                          client->from,
                          text,
                          true,
                          -1);
    state->message_count++;
}

static void chatd_close_client(chatd_job_state_t *state, size_t index, bool notify)
{
    if (state == NULL || index >= CHATD_MAX_CLIENTS) {
        return;
    }
    chatd_client_t *client = &state->clients[index];
    if (!client->active) {
        return;
    }

    const uint32_t joined = client->joined_mask;
    if (notify && client->authed) {
        for (size_t ch = 0; ch < state->channel_count; ch++) {
            if ((joined & (1UL << ch)) != 0) {
                chatd_broadcast_event(state,
                                      ch,
                                      "presence",
                                      client->from,
                                      "left",
                                      true,
                                      (int)index);
            }
        }
    }

    if (client->fd >= 0) {
        shutdown(client->fd, SHUT_RDWR);
        close(client->fd);
    }
#if CHATD_SC2
    if (state->mr != NULL) {
        sc2_mr_close(state->mr, (unsigned)index);
    }
#endif
    client->proto = CHATD_PROTO_UNKNOWN;
    client->active = false;
    client->authed = false;
    client->fd = -1;
    client->joined_mask = 0;
    client->line_len = 0;
    client->user[0] = '\0';
    client->device[0] = '\0';
    client->from[0] = '\0';
    client->peer[0] = '\0';
}

static void chatd_handle_hello(chatd_job_state_t *state, size_t client_index, const char *line)
{
    chatd_client_t *client = &state->clients[client_index];
    char token[SOLAR_OS_CHAT_TOKEN_MAX] = {0};
    char user[SOLAR_OS_CHAT_USER_MAX] = {0};
    char device[SOLAR_OS_CHAT_DEVICE_MAX] = {0};

    (void)solar_os_json_scan_object_string(line, "token", token, sizeof(token), NULL);
    (void)solar_os_json_scan_object_string(line, "user", user, sizeof(user), NULL);
    (void)solar_os_json_scan_object_string(line, "device", device, sizeof(device), NULL);

    if (state->token_set && strcmp(token, state->token) != 0) {
        (void)chatd_send_event(state,
                               client,
                               "error",
                               NULL,
                               NULL,
                               "auth failed",
                               false,
                               401,
                               true);
        chatd_close_client(state, client_index, false);
        return;
    }

    if (!chatd_text_arg_valid(user, sizeof(user), true)) {
        strlcpy(user, "user", sizeof(user));
    }
    if (!chatd_text_arg_valid(device, sizeof(device), true)) {
        strlcpy(device, "sol", sizeof(device));
    }
    if (user[0] == '\0') {
        strlcpy(user, "user", sizeof(user));
    }

    strlcpy(client->user, user, sizeof(client->user));
    strlcpy(client->device, device, sizeof(client->device));
    chatd_make_from(client);
    client->authed = true;

    (void)chatd_send_event(state,
                           client,
                           "connected",
                           NULL,
                           "chatd",
                           "connected",
                           true,
                           0,
                           false);
    for (size_t i = 0; i < state->channel_count; i++) {
        (void)chatd_send_channel_event(state, client, state->channels[i]);
    }
    SOLAR_OS_LOGI(TAG, "client connected: %s %s", client->peer, client->from);
}

/* SC2 mini-relay or v1: the first line decides. Returns true when the
 * line was handled here. */
static bool chatd_sc2_line(chatd_job_state_t *state, size_t client_index, const char *line)
{
    chatd_client_t *client = &state->clients[client_index];
#if CHATD_SC2
    if (state->mr != NULL && client->proto != CHATD_PROTO_V1) {
        const int rc = sc2_mr_line(state->mr, (unsigned)client_index, line, strlen(line));
        if (rc == SC2_MR_LEGACY) {
            client->proto = CHATD_PROTO_V1; /* a v1 hello: the v1 server takes it */
            return false;
        }
        client->proto = CHATD_PROTO_SC2;
        if (rc == SC2_MR_CLOSE) {
            chatd_close_client(state, client_index, false);
        }
        return true;
    }
#endif
    if (client->proto == CHATD_PROTO_UNKNOWN) {
        client->proto = CHATD_PROTO_V1;
    }
    return false;
}

static void chatd_process_line(chatd_job_state_t *state, size_t client_index, const char *line)
{
    chatd_client_t *client = &state->clients[client_index];
    char type[24] = {0};
    char channel[SOLAR_OS_CHAT_CHANNEL_MAX] = {0};

    if (chatd_sc2_line(state, client_index, line) || !client->active) {
        return;
    }

    if (!solar_os_json_scan_object_string(line, "type", type, sizeof(type), NULL)) {
        (void)chatd_send_event(state,
                               client,
                               "error",
                               NULL,
                               NULL,
                               "missing type",
                               false,
                               400,
                               true);
        return;
    }

    if (strcmp(type, "hello") == 0) {
        chatd_handle_hello(state, client_index, line);
        return;
    }

    if (!client->authed) {
        (void)chatd_send_event(state,
                               client,
                               "error",
                               NULL,
                               NULL,
                               "hello required",
                               false,
                               401,
                               true);
        chatd_close_client(state, client_index, false);
        return;
    }

    if (strcmp(type, "join") == 0) {
        uint64_t cursor = 0;
        if (!solar_os_json_scan_object_string(
                line, "channel", channel, sizeof(channel), NULL)) {
            strlcpy(channel, CHATD_DEFAULT_CHANNEL, sizeof(channel));
        }
        (void)solar_os_json_scan_object_uint64(line, "cursor", &cursor);
        chatd_client_join(state, client_index, channel, cursor);
    } else if (strcmp(type, "leave") == 0) {
        if (!solar_os_json_scan_object_string(
                line, "channel", channel, sizeof(channel), NULL)) {
            strlcpy(channel, CHATD_DEFAULT_CHANNEL, sizeof(channel));
        }
        chatd_client_leave(state, client_index, channel);
    } else if (strcmp(type, "delete") == 0) {
        if (!solar_os_json_scan_object_string(
                line, "channel", channel, sizeof(channel), NULL)) {
            (void)chatd_send_event(state,
                                   client,
                                   "error",
                                   NULL,
                                   NULL,
                                   "missing channel",
                                   false,
                                   400,
                                   true);
            return;
        }
        chatd_client_delete_channel(state, client_index, channel);
    } else if (strcmp(type, "msg") == 0) {
        if (!solar_os_json_scan_object_string(
                line, "channel", channel, sizeof(channel), NULL)) {
            strlcpy(channel, CHATD_DEFAULT_CHANNEL, sizeof(channel));
        }
        if (!solar_os_json_scan_object_string(
                line, "text", state->text_arg, SOLAR_OS_CHAT_TEXT_MAX, NULL)) {
            (void)chatd_send_event(state,
                                   client,
                                   "error",
                                   NULL,
                                   NULL,
                                   "missing text",
                                   false,
                                   400,
                                   true);
            return;
        }
        chatd_client_message(state, client_index, channel, state->text_arg);
    } else {
        (void)chatd_send_event(state,
                               client,
                               "error",
                               NULL,
                               NULL,
                               "unknown type",
                               false,
                               400,
                               true);
    }
}

static void chatd_client_rx(chatd_job_state_t *state, size_t client_index)
{
    chatd_client_t *client = &state->clients[client_index];
    char chunk[CHATD_RX_CHUNK_SIZE];
    const ssize_t got = recv(client->fd, chunk, sizeof(chunk), 0);
    if (got <= 0) {
        chatd_close_client(state, client_index, true);
        return;
    }

    client->rx_count++;
    for (ssize_t i = 0; i < got; i++) {
        const char ch = chunk[i];
        if (ch == '\n') {
            if (client->line_len > 0 && client->line[client->line_len - 1U] == '\r') {
                client->line_len--;
            }
            client->line[client->line_len] = '\0';
            if (client->line_len > 0) {
                chatd_process_line(state, client_index, client->line);
            }
            client->line_len = 0;
            continue;
        }

        if (client->line_len + 1U >= CHATD_LINE_MAX) {
            (void)chatd_send_event(state,
                                   client,
                                   "error",
                                   NULL,
                                   NULL,
                                   "line too long",
                                   false,
                                   413,
                                   true);
            chatd_close_client(state, client_index, false);
            return;
        }
        client->line[client->line_len++] = ch;
    }
}

static int chatd_find_free_client(chatd_job_state_t *state)
{
    for (size_t i = 0; i < CHATD_MAX_CLIENTS; i++) {
        if (!state->clients[i].active) {
            return (int)i;
        }
    }
    return -1;
}

static void chatd_accept_client(chatd_job_state_t *state)
{
    struct sockaddr_in addr;
    socklen_t addr_len = sizeof(addr);
    const int fd = accept(state->listen_fd, (struct sockaddr *)&addr, &addr_len);
    if (fd < 0) {
        return;
    }

    int slot = chatd_find_free_client(state);
#if CHATD_SC2
    if (slot < 0 && state->mr != NULL && sc2_mr_evict(state->mr) >= 0) {
        /* an SC2 session idle for a while was closed (503 evicted) to make room */
        slot = chatd_find_free_client(state);
    }
#endif
    if (slot < 0) {
        static const char busy[] =
            "{\"type\":\"error\",\"text\":\"server full\",\"code\":503}\n";
        (void)send(fd, busy, sizeof(busy) - 1U, 0);
        shutdown(fd, SHUT_RDWR);
        close(fd);
        state->dropped_count++;
        return;
    }

    chatd_client_t *client = &state->clients[slot];
    client->active = true;
    client->authed = false;
    client->proto = CHATD_PROTO_UNKNOWN;
    client->fd = fd;
#if CHATD_SC2
    if (state->mr != NULL) {
        sc2_mr_open(state->mr, (unsigned)slot);
    }
#endif
    client->joined_mask = 0;
    client->line_len = 0;
    client->rx_count = 0;
    client->tx_count = 0;
    client->user[0] = '\0';
    client->device[0] = '\0';
    client->from[0] = '\0';
    snprintf(client->peer,
             sizeof(client->peer),
             "%s:%u",
             inet_ntoa(addr.sin_addr),
             (unsigned)ntohs(addr.sin_port));

    state->connection_count++;
}

static void chatd_close_all_sockets(chatd_job_state_t *state)
{
    if (state->listen_fd >= 0) {
        shutdown(state->listen_fd, SHUT_RDWR);
        close(state->listen_fd);
        state->listen_fd = -1;
    }
    for (size_t i = 0; i < CHATD_MAX_CLIENTS; i++) {
        chatd_close_client(state, i, false);
    }
}

static void chatd_sc2_stop(chatd_job_state_t *state);
static void chatd_sc2_tick(chatd_job_state_t *state);

static void chatd_free_buffers(chatd_job_state_t *state)
{
    chatd_sc2_stop(state);
    if (state->history_file != NULL) {
        fclose(state->history_file);
        state->history_file = NULL;
    }
    for (size_t i = 0; i < CHATD_MAX_CLIENTS; i++) {
        if (state->clients[i].line != NULL) {
            solar_os_memory_free(state->clients[i].line);
            state->clients[i].line = NULL;
        }
    }
    if (state->tx_line != NULL) {
        solar_os_memory_free(state->tx_line);
        state->tx_line = NULL;
    }
    if (state->text_arg != NULL) {
        solar_os_memory_free(state->text_arg);
        state->text_arg = NULL;
    }
    if (state->history != NULL) {
        solar_os_memory_free(state->history);
        state->history = NULL;
    }
}

static void chatd_job_task(void *arg)
{
    chatd_job_state_t *state = (chatd_job_state_t *)arg;

    SOLAR_OS_LOGI(TAG,
                  "started on port %u%s",
                  (unsigned)state->port,
                  state->token_set ? " token=yes" : "");

    while (!state->stop_requested) {
        fd_set readfds;
        FD_ZERO(&readfds);
        int max_fd = -1;

        if (state->listen_fd >= 0) {
            FD_SET(state->listen_fd, &readfds);
            max_fd = state->listen_fd;
        }
        for (size_t i = 0; i < CHATD_MAX_CLIENTS; i++) {
            const int fd = state->clients[i].fd;
            if (state->clients[i].active && fd >= 0) {
                FD_SET(fd, &readfds);
                if (fd > max_fd) {
                    max_fd = fd;
                }
            }
        }

        if (max_fd < 0) {
            vTaskDelay(pdMS_TO_TICKS(CHATD_SELECT_TIMEOUT_MS));
            continue;
        }

        struct timeval timeout = {
            .tv_sec = 0,
            .tv_usec = CHATD_SELECT_TIMEOUT_MS * 1000,
        };
        const int ready = select(max_fd + 1, &readfds, NULL, NULL, &timeout);
        chatd_sc2_tick(state);
        if (ready < 0) {
            if (errno != EINTR && !state->stop_requested) {
                state->last_error = ESP_FAIL;
                SOLAR_OS_LOGW(TAG, "select failed errno=%d", errno);
                vTaskDelay(pdMS_TO_TICKS(100));
            }
            continue;
        }
        if (ready == 0) {
            continue;
        }

        if (state->listen_fd >= 0 && FD_ISSET(state->listen_fd, &readfds)) {
            chatd_accept_client(state);
        }
        for (size_t i = 0; i < CHATD_MAX_CLIENTS; i++) {
            if (state->clients[i].active &&
                state->clients[i].fd >= 0 &&
                FD_ISSET(state->clients[i].fd, &readfds)) {
                chatd_client_rx(state, i);
            }
        }
    }

    SOLAR_OS_LOGI(TAG,
                  "stopped: connections=%" PRIu32 " messages=%" PRIu32 " dropped=%" PRIu32
                  " stack_free=%u",
                  state->connection_count,
                  state->message_count,
                  state->dropped_count,
                  (unsigned)uxTaskGetStackHighWaterMark(NULL));

    chatd_close_all_sockets(state);
    chatd_free_buffers(state);
    state->running = false;
    state->stop_requested = false;
    state->task = NULL;
    solar_os_task_delete_internal(NULL);
}

static bool chatd_parse_port(const char *text, uint16_t *port)
{
    if (text == NULL || text[0] == '\0' || port == NULL) {
        return false;
    }
    uint32_t value = 0;
    for (const unsigned char *p = (const unsigned char *)text; *p != '\0'; p++) {
        if (!isdigit(*p)) {
            return false;
        }
        value = value * 10U + (uint32_t)(*p - '0');
        if (value > UINT16_MAX) {
            return false;
        }
    }
    if (value == 0) {
        return false;
    }
    *port = (uint16_t)value;
    return true;
}

typedef struct {
    bool v1;
    bool sc2;
    const char *sc2_id;
} chatd_opts_t;

static bool chatd_on_off(const char *text, bool *out)
{
    if (strcmp(text, "on") == 0) {
        *out = true;
        return true;
    }
    if (strcmp(text, "off") == 0) {
        *out = false;
        return true;
    }
    return false;
}

static esp_err_t chatd_parse_args(int argc,
                                  char **argv,
                                  uint16_t *port,
                                  const char **token,
                                  const char **history_path,
                                  chatd_opts_t *opts)
{
    if (argc < 1 || argc > 12 || argv == NULL || port == NULL || token == NULL ||
        history_path == NULL || opts == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    *port = CHATD_DEFAULT_PORT;
    *token = NULL;
    *history_path = NULL;
    opts->v1 = true; /* legacy v1 on by default, as in the self-hosted relay */
    opts->sc2 = CHATD_SC2 != 0;
    opts->sc2_id = NULL;
    bool port_set = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--v1") == 0 || strcmp(argv[i], "--sc2") == 0) {
            if (i + 1 >= argc || !chatd_on_off(argv[i + 1], argv[i][2] == 'v' ? &opts->v1 : &opts->sc2)) {
                return ESP_ERR_INVALID_ARG;
            }
            i++;
            continue;
        }
        if (strcmp(argv[i], "--sc2-id") == 0) {
            if (i + 1 >= argc || opts->sc2_id != NULL) {
                return ESP_ERR_INVALID_ARG;
            }
            opts->sc2_id = argv[++i];
            continue;
        }
        if (strcmp(argv[i], "--history") == 0 || strcmp(argv[i], "--log") == 0) {
            if (i + 1 >= argc || *history_path != NULL) {
                return ESP_ERR_INVALID_ARG;
            }
            *history_path = argv[++i];
            continue;
        }

        uint16_t parsed_port = 0;
        if (!port_set && chatd_parse_port(argv[i], &parsed_port)) {
            *port = parsed_port;
            port_set = true;
            continue;
        }
        if (*token == NULL) {
            *token = argv[i];
            continue;
        }
        if (*history_path == NULL) {
            *history_path = argv[i];
            continue;
        }
        return ESP_ERR_INVALID_ARG;
    }

    if (*token != NULL &&
        !chatd_text_arg_valid(*token, SOLAR_OS_CHAT_TOKEN_MAX, false)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (*history_path != NULL && (*history_path)[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    if (!CHATD_SC2 && opts->sc2) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (!opts->v1 && !opts->sc2) {
        return ESP_ERR_INVALID_ARG; /* nothing left to serve */
    }
    return ESP_OK;
}

/* ---------------- SC2 mini-relay ---------------- */

#if CHATD_SC2
#define CHATD_SC2_KEY_NAME "mr/relay"
#define CHATD_SC2_KEY_TYPE 0x32u
#define CHATD_SC2_KEY_VERSION 1u

static int chatd_sc2_send(void *ctx, unsigned session, const char *line, size_t len)
{
    chatd_job_state_t *state = ctx;
    if (session >= CHATD_MAX_CLIENTS || !state->clients[session].active) {
        return -1;
    }
    const int fd = state->clients[session].fd;
    for (int part = 0; part < 2; part++) {
        const char *p = part == 0 ? line : "\n";
        size_t left = part == 0 ? len : 1U;
        while (left > 0) {
            const ssize_t sent = send(fd, p, left, 0);
            if (sent < 0 && errno == EINTR) {
                continue;
            }
            if (sent <= 0) {
                return -1; /* the next recv sees the closed peer */
            }
            p += sent;
            left -= (size_t)sent;
        }
    }
    state->clients[session].tx_count++;
    return 0;
}

static int chatd_sc2_rng(void *ctx, uint8_t *out, size_t len)
{
    (void)ctx;
    esp_fill_random(out, len);
    return SC2_OK;
}

static uint64_t chatd_sc2_mono(void *ctx)
{
    (void)ctx;
    return chatd_now_ms() / 1000U;
}

/* The mini-relay closed a session itself (replaced, idle, evicted); its
 * final error frame is already sent. */
static void chatd_sc2_kick(void *ctx, unsigned session)
{
    chatd_job_state_t *state = ctx;
    if (session < CHATD_MAX_CLIENTS && state->clients[session].active) {
        SOLAR_OS_LOGI(TAG, "SC2 session closed by the relay: %s", state->clients[session].peer);
        chatd_close_client(state, session, false);
    }
}

/* Idle and login timeouts of the mini-relay's sessions, once a second. */
static void chatd_sc2_tick(chatd_job_state_t *state)
{
    static uint64_t last_s;
    if (state->mr == NULL) {
        return;
    }
    const uint64_t now = chatd_now_ms() / 1000U;
    if (now != last_s) {
        last_s = now;
        (void)sc2_mr_tick(state->mr);
    }
}

static uint64_t chatd_sc2_now(void *ctx)
{
    (void)ctx;
    const time_t t = time(NULL);
    return t > 0 ? (uint64_t)t : 0U;
}

static void *chatd_sc2_alloc(void *ctx, size_t len)
{
    (void)ctx;
    /* PSRAM only: the stores are too big for internal RAM */
    return solar_os_memory_calloc(1U, len, SOLAR_OS_MEMORY_EXTERNAL_REQUIRED, "chatd.sc2");
}

static void chatd_sc2_release(void *ctx, void *ptr, size_t len)
{
    (void)ctx;
    (void)len;
    solar_os_memory_free(ptr);
}

/* The relay's long-term key lives in the SC2 store (stored like the device
 * identity); clients pin it, so it survives restarts. Created on first use. */
static esp_err_t chatd_sc2_seed(uint8_t seed[SC2_KEY_LEN])
{
    sc2e_t *e = solar_os_sc2_engine_lock();
    if (e == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t rec[SC2_KEY_LEN + 64U];
    size_t len = 0;
    const uint8_t *payload = NULL;
    size_t payload_len = 0;
    int rc = e->pf.load(e->pf.ctx, CHATD_SC2_KEY_NAME, rec, sizeof(rec), &len);
    if (rc == SC2_OK && sc2e_record_unwrap(rec, len, CHATD_SC2_KEY_TYPE, CHATD_SC2_KEY_VERSION, &payload,
                                           &payload_len) == SC2_OK && payload_len == SC2_KEY_LEN) {
        memcpy(seed, payload, SC2_KEY_LEN);
    } else if (rc == SC2_ERR_NOT_FOUND) {
        rc = sc2_random(&e->pf.rng, seed, SC2_KEY_LEN);
        if (rc == SC2_OK) {
            rc = sc2e_record_wrap(rec, sizeof(rec), &len, CHATD_SC2_KEY_TYPE, CHATD_SC2_KEY_VERSION, seed,
                                  SC2_KEY_LEN);
        }
        if (rc == SC2_OK) {
            rc = e->pf.save(e->pf.ctx, CHATD_SC2_KEY_NAME, rec, len);
        }
        if (rc == SC2_OK) {
            SOLAR_OS_LOGI(TAG, "SC2 relay key created");
        }
    } else {
        rc = SC2_ERR_FORMAT; /* damaged: never replace a key clients may have pinned */
    }
    sc2_memzero(rec, sizeof(rec));
    solar_os_sc2_engine_unlock();
    if (rc != SC2_OK) {
        sc2_memzero(seed, SC2_KEY_LEN);
        return ESP_FAIL;
    }
    return ESP_OK;
}

static esp_err_t chatd_sc2_start(chatd_job_state_t *state, const chatd_opts_t *opts)
{
    if (!opts->sc2) {
        return ESP_OK;
    }
    uint8_t seed[SC2_KEY_LEN];
    esp_err_t err = chatd_sc2_seed(seed);
    if (err != ESP_OK) {
        SOLAR_OS_LOGW(TAG, "SC2 relay off: no relay key (%s)", esp_err_to_name(err));
        return err;
    }
    if (opts->sc2_id != NULL) {
        strlcpy(state->sc2_id, opts->sc2_id, sizeof(state->sc2_id));
    } else {
        uint8_t pub[SC2_KEY_LEN];
        char hex[SC2_DEVICE_ID_HEX_LEN + 1];
        int rc = sc2_ed25519_public(pub, seed);
        if (rc == SC2_OK) {
            rc = sc2_device_id_hex(hex, pub);
        }
        if (rc != SC2_OK) {
            sc2_memzero(seed, sizeof(seed));
            SOLAR_OS_LOGW(TAG, "SC2 relay off: cannot derive relay ID (%s)", sc2_strerror(rc));
            return ESP_FAIL;
        }
        snprintf(state->sc2_id, sizeof(state->sc2_id), "chatd-%.8s", hex);
    }
    const sc2_mr_config_t cfg = {
        .relay_id = state->sc2_id,
        .seed = seed,
        .rng = {chatd_sc2_rng, NULL},
        .now_s = chatd_sc2_now,
        .send = chatd_sc2_send,
        .alloc = chatd_sc2_alloc,
        .release = chatd_sc2_release,
        .ctx = state,
        .admit = state->token_set ? state->token : NULL, /* the chatd token admits new SC2 devices */
        .legacy_v1 = state->legacy_v1,
        .sessions = CHATD_MAX_CLIENTS,
        .mono_s = chatd_sc2_mono, /* slot timers survive wall-clock steps (SNTP) */
        .kick = chatd_sc2_kick,
    };
    const int rc = sc2_mr_init(&state->mr, &cfg);
    sc2_memzero(seed, sizeof(seed));
    if (rc != SC2_OK) {
        state->mr = NULL;
        SOLAR_OS_LOGW(TAG, "SC2 relay off: %s (%u bytes of PSRAM needed)", sc2_strerror(rc),
                      (unsigned)sc2_mr_size());
        return rc == SC2_ERR_BOUNDS ? ESP_ERR_NO_MEM : ESP_ERR_INVALID_ARG;
    }
    uint8_t key[SC2_KEY_LEN];
    char b64[48];
    size_t n = 0;
    sc2_mr_relay_key(state->mr, key);
    (void)sc2_b64_encode(b64, sizeof(b64), &n, key, sizeof(key));
    SOLAR_OS_LOGI(TAG, "SC2 relay %s key=%s (%u KiB PSRAM)%s", state->sc2_id, b64,
                  (unsigned)(sc2_mr_size() / 1024U), state->legacy_v1 ? ", v1 too" : ", v1 off");
    return ESP_OK;
}

static void chatd_sc2_stop(chatd_job_state_t *state)
{
    if (state->mr != NULL) {
        sc2_mr_stats_t st;
        sc2_mr_stats(state->mr, &st);
        SOLAR_OS_LOGI(TAG,
                      "SC2 relay: devices=%u mailbox=%u dms=%llu posts=%llu refused=%llu replaced=%llu idle=%llu "
                      "evicted=%llu",
                      st.devices, st.inbox, (unsigned long long)st.dm_total, (unsigned long long)st.posts_total,
                      (unsigned long long)st.refused_total, (unsigned long long)st.replaced_total,
                      (unsigned long long)st.idle_total, (unsigned long long)st.evicted_total);
        sc2_mr_free(state->mr);
        state->mr = NULL;
    }
}
#else
static void chatd_sc2_stop(chatd_job_state_t *state)
{
    (void)state;
}

static void chatd_sc2_tick(chatd_job_state_t *state)
{
    (void)state;
}
#endif

static void chatd_mkdir_parent(const char *path)
{
    if (path == NULL || path[0] == '\0') {
        return;
    }

    char work[SOLAR_OS_STORAGE_PATH_MAX];
    if (strlcpy(work, path, sizeof(work)) >= sizeof(work)) {
        return;
    }

    char *slash = strrchr(work, '/');
    if (slash == NULL || slash == work) {
        return;
    }
    *slash = '\0';

    for (char *p = work + 1; *p != '\0'; p++) {
        if (*p != '/') {
            continue;
        }
        *p = '\0';
        if (work[0] != '\0') {
            (void)mkdir(work, 0777);
        }
        *p = '/';
    }
    (void)mkdir(work, 0777);
}

static void chatd_open_history_dump(chatd_job_state_t *state, const char *path)
{
    if (state == NULL || path == NULL || path[0] == '\0') {
        return;
    }

    char resolved[SOLAR_OS_STORAGE_PATH_MAX];
    const char *open_path = path;
    if (solar_os_storage_resolve_path(path, resolved, sizeof(resolved)) == ESP_OK) {
        open_path = resolved;
    }

    chatd_mkdir_parent(open_path);
    state->history_file = fopen(open_path, "a");
    if (state->history_file == NULL) {
        SOLAR_OS_LOGW(TAG, "history dump unavailable: %s errno=%d", open_path, errno);
        state->history_path[0] = '\0';
        return;
    }

    strlcpy(state->history_path, open_path, sizeof(state->history_path));
    SOLAR_OS_LOGI(TAG, "history dump: %s", state->history_path);
}

static esp_err_t chatd_alloc_buffers(chatd_job_state_t *state)
{
    state->tx_line = solar_os_memory_alloc(CHATD_LINE_MAX,
                                           SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
                                           "chatd.tx");
    state->text_arg = solar_os_memory_alloc(SOLAR_OS_CHAT_TEXT_MAX,
                                            SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
                                            "chatd.text");
    state->history = solar_os_memory_calloc(CHATD_HISTORY_COUNT,
                                            sizeof(chatd_history_entry_t),
                                            SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
                                            "chatd.history");
    if (state->tx_line == NULL || state->text_arg == NULL || state->history == NULL) {
        chatd_free_buffers(state);
        return ESP_ERR_NO_MEM;
    }
    for (size_t i = 0; i < CHATD_MAX_CLIENTS; i++) {
        state->clients[i].line = solar_os_memory_alloc(CHATD_LINE_MAX,
                                                       SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
                                                       "chatd.client");
        if (state->clients[i].line == NULL) {
            chatd_free_buffers(state);
            return ESP_ERR_NO_MEM;
        }
        state->clients[i].fd = -1;
    }
    return ESP_OK;
}

static esp_err_t chatd_open_listener(chatd_job_state_t *state)
{
    const int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
    if (fd < 0) {
        return ESP_FAIL;
    }

    const int reuse = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(state->port);

    if (bind(fd, (const struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return ESP_FAIL;
    }
    if (listen(fd, CHATD_MAX_CLIENTS) != 0) {
        close(fd);
        return ESP_FAIL;
    }

    state->listen_fd = fd;
    return ESP_OK;
}

static esp_err_t chatd_job_start(solar_os_context_t *ctx, int argc, char **argv)
{
    (void)ctx;

    if (chatd_state != NULL && (chatd_job.running || chatd_job.task != NULL)) {
        return ESP_ERR_INVALID_STATE;
    }

    uint16_t port = CHATD_DEFAULT_PORT;
    const char *token = NULL;
    const char *history_path = NULL;
    chatd_opts_t opts;
    esp_err_t err = chatd_parse_args(argc, argv, &port, &token, &history_path, &opts);
    if (err != ESP_OK) {
        return err;
    }

    /* A timed-out stop retains state until the worker has finished. */
    solar_os_memory_free(chatd_state);
    chatd_state = solar_os_memory_calloc(
        1U, sizeof(*chatd_state), SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
        "chatd.state");
    if (chatd_state == NULL) {
        return ESP_ERR_NO_MEM;
    }
    chatd_job.running = false;
    chatd_job.stop_requested = false;
    chatd_job.listen_fd = -1;
    chatd_job.port = port;
    chatd_job.token_set = token != NULL;
    chatd_job.token[0] = '\0';
    chatd_job.history_path[0] = '\0';
    chatd_job.history_head = 0;
    chatd_job.history_count = 0;
    chatd_job.next_message_id = 0;
    if (token != NULL) {
        strlcpy(chatd_job.token, token, sizeof(chatd_job.token));
    }
    chatd_job.channel_count = 1;
    strlcpy(chatd_job.channels[0], CHATD_DEFAULT_CHANNEL, sizeof(chatd_job.channels[0]));
    chatd_job.connection_count = 0;
    chatd_job.message_count = 0;
    chatd_job.dropped_count = 0;
    chatd_job.last_error = ESP_OK;
    chatd_job.legacy_v1 = opts.v1;
    for (size_t i = 0; i < CHATD_MAX_CLIENTS; i++) {
        chatd_job.clients[i].active = false;
        chatd_job.clients[i].authed = false;
        chatd_job.clients[i].fd = -1;
        chatd_job.clients[i].joined_mask = 0;
        chatd_job.clients[i].line_len = 0;
    }

    err = chatd_alloc_buffers(&chatd_job);
    if (err != ESP_OK) {
        chatd_job.last_error = err;
        solar_os_memory_free(chatd_state);
        chatd_state = NULL;
        return err;
    }
    chatd_open_history_dump(&chatd_job, history_path);
#if CHATD_SC2
    if (chatd_sc2_start(&chatd_job, &opts) != ESP_OK && !opts.v1) {
        chatd_free_buffers(&chatd_job);
        chatd_job.last_error = ESP_ERR_NO_MEM;
        solar_os_memory_free(chatd_state);
        chatd_state = NULL;
        return ESP_ERR_NO_MEM; /* SC2 only, and SC2 could not start */
    }
#endif

    err = chatd_open_listener(&chatd_job);
    if (err != ESP_OK) {
        chatd_free_buffers(&chatd_job);
        chatd_job.last_error = err;
        solar_os_memory_free(chatd_state);
        chatd_state = NULL;
        return err;
    }

    chatd_job.running = true;
    if (solar_os_task_create_pinned_internal(chatd_job_task,
                                             "chatd_job",
                                             CHATD_TASK_STACK,
                                             &chatd_job,
                                             CHATD_TASK_PRIORITY,
                                             &chatd_job.task,
                                             tskNO_AFFINITY,
                                             SOLAR_OS_TASK_ROLE_BACKGROUND) != pdPASS) {
        chatd_close_all_sockets(&chatd_job);
        chatd_free_buffers(&chatd_job);
        chatd_job.running = false;
        chatd_job.last_error = ESP_ERR_NO_MEM;
        solar_os_memory_free(chatd_state);
        chatd_state = NULL;
        return ESP_ERR_NO_MEM;
    }

    char port_name[16];
    snprintf(port_name, sizeof(port_name), "tcp:%u", (unsigned)chatd_job.port);
    (void)solar_os_jobs_note_resource(solar_os_chatd_job.name,
                                      SOLAR_OS_JOB_RESOURCE_NET,
                                      port_name,
                                      "listen");
    if (chatd_job.history_path[0] != '\0') {
        (void)solar_os_jobs_note_resource(solar_os_chatd_job.name,
                                          SOLAR_OS_JOB_RESOURCE_FILE,
                                          chatd_job.history_path,
                                          "append");
    }

    return ESP_OK;
}

static void chatd_job_stop(solar_os_context_t *ctx)
{
    (void)ctx;

    if (chatd_state == NULL) {
        return;
    }

    if (!chatd_job.running && chatd_job.task == NULL) {
        solar_os_memory_free(chatd_state);
        chatd_state = NULL;
        return;
    }

    chatd_job.stop_requested = true;
    if (chatd_job.listen_fd >= 0) {
        shutdown(chatd_job.listen_fd, SHUT_RDWR);
    }
    for (size_t i = 0; i < CHATD_MAX_CLIENTS; i++) {
        if (chatd_job.clients[i].active && chatd_job.clients[i].fd >= 0) {
            shutdown(chatd_job.clients[i].fd, SHUT_RDWR);
        }
    }

    const uint32_t waits = CHATD_STOP_WAIT_MS / 25U;
    for (uint32_t i = 0; i < waits && chatd_job.task != NULL; i++) {
        vTaskDelay(pdMS_TO_TICKS(25));
    }
    /* The worker never accesses state after clearing task. */
    if (chatd_job.task == NULL) {
        solar_os_memory_free(chatd_state);
        chatd_state = NULL;
    }
}

const solar_os_job_t solar_os_chatd_job = {
    .name = "chatd",
    .summary = "local chat gateway server",
    .start = chatd_job_start,
    .stop = chatd_job_stop,
    .event = NULL,
    .worker_stack_bytes = CHATD_TASK_STACK,
};
