#define main osc_service_test_main
#include "osc_test.c"
#undef main

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/tcp.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "freertos/task.h"
#include "solar_os_memory.h"
#include "solar_os_controls.h"
#include "esp_attr.h"
#include "solar_os_osc_framing.h"
#include "solar_os_osc_client.h"
#include "solar_os_sync.h"

#define OSC_JOB_PACKET_RATE_MAX 100U
#define OSC_JOB_POLL_MS 10U
#define OSC_JOB_TCP_CLIENT_MAX 4U
typedef struct osc_tcp_job osc_tcp_job_t;
static struct {
    int socket_fd;
    char peer[16];
    osc_tcp_job_t *tcp;
    unsigned tcp_clients;
    bool tcp_target_connected;
    uint32_t tcp_rejected;
    char target_host[64], target_ip[16];
    uint16_t target_port;
    uint32_t inbound_packets, inbound_filtered, inbound_rate_limited;
    uint32_t inbound_applied, inbound_unknown, inbound_rejected, inbound_malformed;
    uint32_t queries, query_replies, query_errors;
    uint32_t outbound_messages, outbound_failures, source_failures;
    esp_err_t last_error;
} osc_job;

void *solar_os_memory_calloc(size_t count, size_t size, solar_os_memory_class_t memory_class,
                             const char *tag)
{ (void)memory_class; (void)tag; return calloc(count, size); }
void solar_os_memory_free(void *ptr) { free(ptr); }
void vTaskDelay(TickType_t ticks) { now_ms += ticks; }

esp_err_t solar_os_control_find(const char *name, solar_os_control_info_t *info)
{ (void)name; (void)info; return ESP_ERR_NOT_FOUND; }

/* RECEIVE */

#include "solar_os_osc_tcp_job.inc"
#include "solar_os_osc_client.inc"

static int query_test_socket(struct sockaddr_in *address)
{
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    assert(fd >= 0);
    const struct timeval timeout = {.tv_sec = 1};
    assert(setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0);
    *address = (struct sockaddr_in){.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    assert(bind(fd, (const struct sockaddr *)address, sizeof(*address)) == 0);
    socklen_t len = sizeof(*address);
    assert(getsockname(fd, (struct sockaddr *)address, &len) == 0);
    return fd;
}

static int tcp_test_listener(struct sockaddr_in *address)
{
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    assert(fd >= 0);
    *address = (struct sockaddr_in){.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    assert(bind(fd, (const struct sockaddr *)address, sizeof(*address)) == 0);
    socklen_t len = sizeof(*address);
    assert(getsockname(fd, (struct sockaddr *)address, &len) == 0);
    assert(listen(fd, OSC_JOB_TCP_CLIENT_MAX) == 0);
    assert(fcntl(fd, F_SETFL, O_NONBLOCK) == 0);
    return fd;
}

static int tcp_test_connect(const struct sockaddr_in *address)
{
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    assert(fd >= 0);
    const struct timeval timeout = {.tv_sec = 1};
    assert(setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0);
    assert(connect(fd, (const struct sockaddr *)address, sizeof(*address)) == 0);
    const int enabled = 1;
    assert(setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &enabled, sizeof(enabled)) == 0);
    return fd;
}

static size_t tcp_test_frame(uint8_t *frame, const char *address, uint32_t id)
{
    const size_t bytes = make_message(frame + 4, address, 'i', id);
    osc_write_u32(frame, (uint32_t)bytes);
    return bytes + 4;
}

static size_t tcp_test_receive(int fd, uint8_t *payload)
{
    uint8_t header[4];
    assert(recv(fd, header, sizeof(header), MSG_WAITALL) == sizeof(header));
    const size_t size = osc_read_u32(header);
    assert(osc_tcp_size_valid((uint32_t)size));
    assert(recv(fd, payload, size, MSG_WAITALL) == (ssize_t)size);
    return size;
}

static void tcp_test_reply(int fd, int32_t id)
{
    uint8_t packet[SOLAR_OS_OSC_PACKET_MAX];
    solar_os_osc_query_reply_t reply;
    const size_t size = tcp_test_receive(fd, packet);
    assert(solar_os_osc_query_reply(SOLAR_OS_OSC_QUERY_NODE, id, packet, size, &reply) == ESP_OK);
    assert(!strcmp(reply.args[2].string, "test-node"));
}

static size_t subscribe_packet(uint8_t *packet, int32_t req, const char *kind,
                               const char *source, const char *address, int32_t lease)
{
    const solar_os_osc_query_arg_t args[] = {
        {.type='i',.integer=req}, {.type='s',.string=kind}, {.type='s',.string=source},
        {.type='s',.string=address}, {.type='i',.integer=100}, {.type='f',.real=.01f},
        {.type='i',.integer=0}, {.type='i',.integer=-1}, {.type='i',.integer=lease},
    };
    size_t bytes;
    assert(solar_os_osc_message_encode(SOLAR_OS_OSC_SUBSCRIBE, args, 9,
        packet, SOLAR_OS_OSC_PACKET_MAX, &bytes) == ESP_OK);
    return bytes;
}

static uint32_t subscription_reply(const uint8_t *packet, size_t bytes, int32_t request, esp_err_t expected)
{
    const char *address, *types;
    solar_os_osc_query_reply_t reply;
    assert(solar_os_osc_message_decode(packet, bytes, &address, &types, &reply) == ESP_OK);
    assert(!strcmp(address, SOLAR_OS_OSC_SUBSCRIPTION_REPLY) && !strcmp(types, ",iii"));
    assert(reply.args[0].integer == request && reply.args[1].integer == expected);
    return (uint32_t)reply.args[2].integer;
}

static void check_sample(const uint8_t *packet, size_t bytes, const char *expected, float value)
{
    const char *address, *types;
    solar_os_osc_query_reply_t reply;
    assert(solar_os_osc_message_decode(packet, bytes, &address, &types, &reply) == ESP_OK);
    assert(!strcmp(address, expected) && !strcmp(types, ",f"));
    assert(fabsf(reply.args[0].real - value) < .001f);
}

static uint32_t udp_subscription_request(int fd, const struct sockaddr_in *peer,
    uint8_t *packet, size_t bytes, int32_t req, esp_err_t expected)
{
    uint64_t window_second = UINT64_MAX;
    uint32_t window_packets = 0;
    osc_udp_receive(packet, bytes, false, peer, "127.0.0.1", now_ms, &window_second, &window_packets);
    const ssize_t received = recv(fd, packet, SOLAR_OS_OSC_PACKET_MAX, 0);
    assert(received > 0);
    return subscription_reply(packet, received, req, expected);
}

static esp_err_t subscription_scalar(void *user, const solar_os_stream_read_options_t *options, float *value)
{
    (void)options;
    *value = *(float *)user;
    return ESP_OK;
}

static esp_err_t subscription_event(void *user, solar_os_stream_handle_t *handle,
    void *data, size_t len, uint32_t timeout, size_t *read_len)
{
    (void)handle; (void)timeout;
    if (len < 1) return ESP_ERR_INVALID_SIZE;
    *(uint8_t *)data = *(uint8_t *)user;
    *read_len = 1;
    return ESP_OK;
}

static esp_err_t subscription_record(void *user,const solar_os_stream_read_options_t *options,solar_os_stream_record_t *record)
{
    (void)options;record->timestamp_us=UINT64_C(12345678901);record->valid=3;
    record->values[0].real=*(float *)user;record->values[1].integer=7;return ESP_OK;
}

static void test_record_subscription(void)
{
    memset(&osc_job,0,sizeof(osc_job));
    struct sockaddr_in listener,client;osc_job.socket_fd=query_test_socket(&listener);
    int fd=query_test_socket(&client);float value=2.5f;
    static const solar_os_stream_record_schema_t schema={.count=2,.fields={{"x","m",'f'},{"state","",'i'}}};
    const solar_os_stream_driver_t driver={.info={.id="pose",.provider="test",.format="record-v1",.type=SOLAR_OS_STREAM_TYPE_RECORD,
        .direction=SOLAR_OS_STREAM_DIRECTION_SOURCE,.sharing=SOLAR_OS_STREAM_SHARING_SHARED},
        .record_schema=&schema,.read_record=subscription_record,.user=&value};
    assert(solar_os_stream_register(&driver)==ESP_OK);
    uint8_t packet[SOLAR_OS_OSC_PACKET_MAX];size_t bytes;
    assert(solar_os_osc_query_request(SOLAR_OS_OSC_QUERY_RECORDS,20,1,"pose",packet,sizeof(packet),&bytes)==ESP_OK);
    assert(solar_os_osc_query_packet(packet,bytes,packet,sizeof(packet),&bytes)==ESP_OK);
    solar_os_osc_query_reply_t reply;
    assert(solar_os_osc_query_reply(SOLAR_OS_OSC_QUERY_RECORDS,20,packet,bytes,&reply)==ESP_OK);
    assert(reply.count==7 && !strcmp(reply.args[4].string,"state") && !strcmp(reply.args[5].string,"i"));
    now_ms=100;bytes=subscribe_packet(packet,21,"record","pose","/pose",1000);
    uint32_t id=udp_subscription_request(fd,&client,packet,bytes,21,ESP_OK);assert(id);
    osc_sample_subscriptions(now_ms);ssize_t received=recv(fd,packet,sizeof(packet),0);assert(received>20);
    assert(!memcmp(packet,"#bundle\0",8) && osc_read_u32(packet+8)==0 && osc_read_u32(packet+12)==1);
    const char *address,*types;
    assert(solar_os_osc_message_decode(packet+20,(size_t)received-20,&address,&types,&reply)==ESP_OK);
    assert(!strcmp(types,",hifi") && reply.args[0].integer64==INT64_C(12345678901) && reply.args[1].integer==3);
    assert(reply.args[2].real==2.5f && reply.args[3].integer==7);
    const solar_os_osc_query_arg_t remove[]={{.type='i',.integer=22},{.type='i',.integer=(int32_t)id}};
    assert(solar_os_osc_message_encode(SOLAR_OS_OSC_UNSUBSCRIBE,remove,2,packet,sizeof(packet),&bytes)==ESP_OK);
    assert(udp_subscription_request(fd,&client,packet,bytes,22,ESP_OK)==id);
    const solar_os_osc_query_arg_t projected[]={
        {.type='i',.integer=23},{.type='s',.string="record"},{.type='s',.string="pose"},{.type='s',.string="/x"},
        {.type='i',.integer=100},{.type='f',.real=.01f},{.type='i',.integer=1},{.type='i',.integer=-1},
        {.type='i',.integer=1000},{.type='i',.integer=SOLAR_OS_OSC_RECORD_EXPLICIT|1},
    };
    assert(solar_os_osc_message_encode(SOLAR_OS_OSC_SUBSCRIBE,projected,10,packet,sizeof(packet),&bytes)==ESP_OK);
    assert(udp_subscription_request(fd,&client,packet,bytes,23,ESP_OK));
    osc_sample_subscriptions(now_ms);received=recv(fd,packet,sizeof(packet),0);assert(received>0);
    check_sample(packet,received,"/x",2.5f);
    now_ms+=1001;osc_subscription_expire(now_ms);
    assert(osc_subscription_count()==0 && solar_os_stream_unregister("pose")==ESP_OK);
    close(fd);close(osc_job.socket_fd);
    puts("OSC record subscription: one snapshot, int64 timestamp, validity and optional layout passed");
}

static void test_stream_subscription(void)
{
    memset(&osc_job, 0, sizeof(osc_job));
    struct sockaddr_in listener, client;
    osc_job.socket_fd = query_test_socket(&listener);
    const int fd = query_test_socket(&client);
    float value = 2.5;
    const solar_os_stream_driver_t driver = {
        .info = {.id="sensor", .provider="test", .format="f32",
            .type=SOLAR_OS_STREAM_TYPE_SCALAR, .direction=SOLAR_OS_STREAM_DIRECTION_SOURCE,
            .sharing=SOLAR_OS_STREAM_SHARING_SHARED},
        .read_scalar=subscription_scalar, .user=&value,
    };
    assert(solar_os_stream_register(&driver) == ESP_OK);
    uint8_t packet[SOLAR_OS_OSC_PACKET_MAX];
    now_ms = 100;
    size_t bytes = subscribe_packet(packet, 1, "stream", "sensor", "/sensor", 1000);
    uint32_t id = udp_subscription_request(fd, &client, packet, bytes, 1, ESP_OK);
    assert(id);
    osc_sample_subscriptions(now_ms);
    ssize_t received = recv(fd, packet, sizeof(packet), 0);
    assert(received > 0); check_sample(packet, received, "/sensor", 2.5f);
    now_ms += 50;
    value = 3.5;
    osc_sample_subscriptions(now_ms);
    assert(recv(fd, packet, sizeof(packet), MSG_DONTWAIT) < 0 && errno == EAGAIN);
    now_ms += 50;
    osc_sample_subscriptions(now_ms);
    received = recv(fd, packet, sizeof(packet), 0);
    assert(received > 0); check_sample(packet, received, "/sensor", 3.5f);
    const solar_os_osc_query_arg_t remove[] = {
        {.type='i',.integer=2}, {.type='i',.integer=(int32_t)id},
    };
    assert(solar_os_osc_message_encode(SOLAR_OS_OSC_UNSUBSCRIBE, remove, 2,
        packet, sizeof(packet), &bytes) == ESP_OK);
    assert(udp_subscription_request(fd, &client, packet, bytes, 2, ESP_OK) == id);
    assert(osc_subscription_count() == 0 && solar_os_stream_unregister("sensor") == ESP_OK);
    uint8_t level = 0;
    const solar_os_stream_driver_t event = {
        .info = {.id="button", .provider="test", .format="u8",
            .type=SOLAR_OS_STREAM_TYPE_EVENT, .direction=SOLAR_OS_STREAM_DIRECTION_SOURCE,
            .sharing=SOLAR_OS_STREAM_SHARING_SHARED},
        .read=subscription_event, .user=&level,
    };
    assert(solar_os_stream_register(&event) == ESP_OK);
    const solar_os_osc_query_arg_t event_args[] = {
        {.type='i',.integer=3}, {.type='s',.string="stream"}, {.type='s',.string="button"},
        {.type='s',.string="/button"}, {.type='i',.integer=100}, {.type='f',.real=0},
        {.type='i',.integer=0}, {.type='i',.integer=SOLAR_OS_OSC_EDGE_RISING}, {.type='i',.integer=1000},
    };
    assert(solar_os_osc_message_encode(SOLAR_OS_OSC_SUBSCRIBE, event_args, 9,
        packet, sizeof(packet), &bytes) == ESP_OK);
    assert(udp_subscription_request(fd, &client, packet, bytes, 3, ESP_OK));
    osc_sample_subscriptions(now_ms);
    assert(recv(fd, packet, sizeof(packet), MSG_DONTWAIT) < 0 && errno == EAGAIN);
    level = 1; now_ms += 100;
    osc_sample_subscriptions(now_ms);
    received = recv(fd, packet, sizeof(packet), 0);
    const char *address, *types;
    solar_os_osc_query_reply_t reply;
    assert(received > 0 && solar_os_osc_message_decode(packet, received, &address, &types, &reply) == ESP_OK);
    assert(!strcmp(address, "/button") && !strcmp(types, ",i") && reply.args[0].integer == 1);
    level = 0; now_ms += 100;
    osc_sample_subscriptions(now_ms);
    assert(recv(fd, packet, sizeof(packet), MSG_DONTWAIT) < 0 && errno == EAGAIN);
    now_ms += 1000;
    osc_sample_subscriptions(now_ms);
    assert(osc_subscription_count() == 0 && solar_os_stream_unregister("button") == ESP_OK);
    close(fd); close(osc_job.socket_fd);
    puts("OSC stream subscriptions: scalar rate, unsubscribe and sampled event edge passed");
}

static void test_udp_subscriptions(void)
{
    memset(&osc_job, 0, sizeof(osc_job));
    struct sockaddr_in listener, a, b;
    osc_job.socket_fd = query_test_socket(&listener);
    const int first = query_test_socket(&a), second = query_test_socket(&b);
    const solar_os_parameter_definition_t definition = {
        .name = "gain", .label = "Gain", .unit = "dB", .minimum = 0, .maximum = 10,
        .step = .5f, .get = test_get, .set = test_set,
    };
    solar_os_parameter_registration_t registration = SOLAR_OS_PARAMETER_REGISTRATION_INIT;
    assert(solar_os_parameters_register("test", &definition, 1, &registration) == ESP_OK);
    const solar_os_osc_binding_config_t config = {
        .name="gain", .source="test.gain", .address="/native",
        .source_type=SOLAR_OS_OSC_SOURCE_PARAMETER, .interval_ms=100,
    };
    assert(solar_os_osc_bind(&config, NULL) == ESP_OK);
    uint8_t packet[SOLAR_OS_OSC_PACKET_MAX];
    now_ms = 100;
    test_value = 5;
    assert(solar_os_osc_monitor_start() == ESP_OK);
    size_t bytes = subscribe_packet(packet, 1, "binding", "gain", "", 1000);
    const uint32_t first_id = udp_subscription_request(first, &a, packet, bytes, 1, ESP_OK);
    assert(first_id && osc_subscription_count() == 1);
    solar_os_osc_observation_t observation;
    uint32_t dropped;
    assert(solar_os_osc_monitor_read(&observation, &dropped) && !dropped);
    assert(!strcmp((char *)observation.packet, SOLAR_OS_OSC_SUBSCRIBE) &&
           observation.port == ntohs(a.sin_port) && observation.time_ms == now_ms);
    solar_os_osc_monitor_stop();
    bytes = subscribe_packet(packet, 1, "binding", "gain", "", 1000);
    assert(udp_subscription_request(first, &a, packet, bytes, 1, ESP_OK) == first_id);
    bytes = subscribe_packet(packet, 1, "parameter-normalized", "test.gain", "/normalized", 1000);
    assert(udp_subscription_request(first, &a, packet, bytes, 1, ESP_ERR_INVALID_STATE) == 0);
    bytes = subscribe_packet(packet, 1, "parameter-normalized", "test.gain", "/normalized", 1000);
    const uint32_t second_id = udp_subscription_request(second, &b, packet, bytes, 1, ESP_OK);
    assert(second_id && second_id != first_id);
    osc_sample_subscriptions(now_ms);
    ssize_t received = recv(first, packet, sizeof(packet), 0);
    assert(received > 0); check_sample(packet, received, "/native", 5);
    received = recv(second, packet, sizeof(packet), 0);
    assert(received > 0); check_sample(packet, received, "/normalized", .5f);
    now_ms += 100;
    osc_sample_subscriptions(now_ms);
    assert(recv(first, packet, sizeof(packet), MSG_DONTWAIT) < 0 && errno == EAGAIN);
    assert(recv(second, packet, sizeof(packet), MSG_DONTWAIT) < 0 && errno == EAGAIN);
    test_value = 9;
    now_ms += 100;
    osc_sample_subscriptions(now_ms);
    received = recv(first, packet, sizeof(packet), 0);
    assert(received > 0); check_sample(packet, received, "/native", 9);
    received = recv(second, packet, sizeof(packet), 0);
    assert(received > 0); check_sample(packet, received, "/normalized", .9f);
    const solar_os_osc_query_arg_t renew[] = {
        {.type='i',.integer=2}, {.type='i',.integer=(int32_t)first_id}, {.type='i',.integer=2000},
    };
    assert(solar_os_osc_message_encode(SOLAR_OS_OSC_RENEW, renew, 3, packet, sizeof(packet), &bytes) == ESP_OK);
    assert(udp_subscription_request(second, &b, packet, bytes, 2, ESP_ERR_NOT_FOUND) == 0);
    assert(solar_os_osc_message_encode(SOLAR_OS_OSC_RENEW, renew, 3, packet, sizeof(packet), &bytes) == ESP_OK);
    assert(udp_subscription_request(first, &a, packet, bytes, 2, ESP_OK) == first_id);

    assert(solar_os_osc_query_request(SOLAR_OS_OSC_QUERY_SUBSCRIPTIONS, 3, 0, NULL,
        packet, sizeof(packet), &bytes) == ESP_OK);
    uint64_t window_second = UINT64_MAX; uint32_t window_packets = 0;
    osc_udp_receive(packet, bytes, false, &a, "127.0.0.1", now_ms, &window_second, &window_packets);
    received = recv(first, packet, sizeof(packet), 0);
    solar_os_osc_query_reply_t reply;
    assert(received > 0 && solar_os_osc_query_reply(SOLAR_OS_OSC_QUERY_SUBSCRIPTIONS,
        3, packet, received, &reply) == ESP_OK);
    assert(reply.args[2].integer == 2 && !strcmp(reply.args[5].string, "test.gain") &&
        reply.args[13].integer == 2000);
    now_ms = 1100;
    osc_sample_subscriptions(now_ms);
    assert(osc_subscriptions[0].id == first_id && osc_subscriptions[1].id == 0);
    assert(solar_os_osc_unbind("gain") == ESP_OK);
    now_ms += 100;
    osc_sample_subscriptions(now_ms);
    assert(!osc_subscriptions[0].id);
    assert(solar_os_parameters_unregister(&registration) == ESP_OK);
    close(first); close(second); close(osc_job.socket_fd);
    puts("OSC UDP subscriptions: requester ownership, retry, renewal, expiry, state and diagnostics passed");
}

static void test_tcp_queries(void)
{
    memset(&osc_job, 0, sizeof(osc_job));
    struct sockaddr_in listener;
    osc_job.socket_fd = tcp_test_listener(&listener);
    assert(osc_tcp_create() == ESP_OK);
    uint64_t window_second = UINT64_MAX;
    uint32_t window_packets = 0;
    int first = tcp_test_connect(&listener);
    osc_tcp_step(&window_second, &window_packets);
    assert(osc_job.tcp_clients == 1);
    uint8_t frames[2 * (SOLAR_OS_OSC_PACKET_MAX + 4)];
    size_t size = tcp_test_frame(frames, "/solaros/query/node", 1);
    assert(send(first, frames, 2, 0) == 2);
    osc_tcp_step(&window_second, &window_packets);
    assert(osc_job.queries == 0);

    /* A second peer can query while the first has an incomplete header. */
    int second = tcp_test_connect(&listener);
    osc_tcp_step(&window_second, &window_packets);
    assert(osc_job.tcp_clients == 2);
    size_t second_size = tcp_test_frame(frames + size, "/solaros/query/node", 2);
    assert(send(second, frames + size, second_size, 0) == (ssize_t)second_size);
    osc_tcp_step(&window_second, &window_packets);
    tcp_test_reply(second, 2);

    /* Complete the split header and payload, followed by a coalesced frame. */
    assert(send(first, frames + 2, size + second_size - 2, 0) == (ssize_t)(size + second_size - 2));
    osc_tcp_step(&window_second, &window_packets);
    osc_tcp_step(&window_second, &window_packets);
    tcp_test_reply(first, 1);
    tcp_test_reply(first, 2);
    assert(osc_job.query_replies == 3 && osc_job.query_errors == 0);

    osc_write_u32(frames, SOLAR_OS_OSC_PACKET_MAX + 4);
    assert(send(first, frames, 4, 0) == 4);
    osc_tcp_step(&window_second, &window_packets);
    assert(recv(first, frames, 1, 0) == 0 && osc_job.inbound_malformed == 1);
    close(first);
    assert(osc_job.tcp_clients == 1);

    int stalled = tcp_test_connect(&listener);
    osc_tcp_step(&window_second, &window_packets);
    assert(send(stalled, frames, 1, 0) == 1);
    osc_tcp_step(&window_second, &window_packets);
    now_ms += OSC_TCP_FRAME_TIMEOUT_MS;
    osc_tcp_step(&window_second, &window_packets);
    assert(recv(stalled, frames, 1, 0) == 0 && osc_job.tcp_clients == 1);
    close(stalled);

    /* Existing parameter commands still use the same validated dispatcher. */
    const solar_os_parameter_definition_t parameter = {
        .name = "gain", .label = "Gain", .unit = "dB", .minimum = 0, .maximum = 10,
        .get = test_get, .set = test_set,
    };
    solar_os_parameter_registration_t registration = SOLAR_OS_PARAMETER_REGISTRATION_INIT;
    assert(solar_os_parameters_register("test", &parameter, 1, &registration) == ESP_OK);
    size = tcp_test_frame(frames, "/solaros/parameter/test/gain", 7);
    assert(send(second, frames, size, 0) == (ssize_t)size);
    osc_tcp_step(&window_second, &window_packets);
    assert(test_value == 7.0f && osc_job.inbound_applied == 1);
    size = subscribe_packet(frames + 4, 3, "parameter", "test.gain", "/gain", 15000);
    osc_write_u32(frames, (uint32_t)size);
    assert(send(second, frames, size + 4, 0) == (ssize_t)(size + 4));
    osc_tcp_step(&window_second, &window_packets);
    size = tcp_test_receive(second, frames);
    assert(subscription_reply(frames, size, 3, ESP_OK));
    osc_sample_subscriptions(now_ms);
    size = tcp_test_receive(second, frames);
    check_sample(frames, size, "/gain", 7);
    assert(solar_os_parameters_unregister(&registration) == ESP_OK);

    close(second);
    osc_tcp_step(&window_second, &window_packets);
    assert(osc_job.tcp_clients == 0);
    for (size_t i = 0; i < SOLAR_OS_OSC_SUBSCRIPTION_MAX; ++i) assert(!osc_subscriptions[i].id);
    strcpy(osc_job.peer, "192.0.2.1");
    int denied = tcp_test_connect(&listener);
    osc_tcp_step(&window_second, &window_packets);
    assert(osc_job.tcp_rejected == 1 && recv(denied, frames, 1, 0) == 0);
    close(denied);
    osc_tcp_destroy();
    close(osc_job.socket_fd);
    puts("OSC TCP server: fragmented/coalesced frames, separate clients, control, filter and invalid length passed");
}

static void test_tcp_target(void)
{
    memset(&osc_job, 0, sizeof(osc_job));
    struct sockaddr_in listener, remote;
    osc_job.socket_fd = tcp_test_listener(&listener);
    const int server = tcp_test_listener(&remote);
    assert(osc_tcp_create() == ESP_OK);
    strcpy(osc_job.target_host, "remote");
    strcpy(osc_job.target_ip, "127.0.0.1");
    osc_job.target_port = ntohs(remote.sin_port);
    solar_os_osc_binding_config_t binding = {
        .source_type = SOLAR_OS_OSC_SOURCE_STREAM, .value_type = SOLAR_OS_OSC_VALUE_SCALAR,
        .name = "telemetry", .source = "test", .address = "/telemetry", .interval_ms = 10,
    };
    uint32_t id;
    assert(solar_os_osc_bind(&binding, &id) == ESP_OK);
    uint64_t window_second = UINT64_MAX;
    uint32_t window_packets = 0;
    osc_tcp_step(&window_second, &window_packets);
    osc_tcp_step(&window_second, &window_packets);
    int peer = accept(server, NULL, NULL);
    assert(peer >= 0 && osc_job.tcp_target_connected);
    const struct timeval deadline = {.tv_sec = 1};
    assert(setsockopt(peer, SOL_SOCKET, SO_RCVTIMEO, &deadline, sizeof(deadline)) == 0);
    bool send_sample, integer;
    assert(solar_os_osc_binding_prepare(id, now_ms, 0.5f, &send_sample, &integer) == ESP_OK);
    assert(send_sample && !integer);
    uint8_t packet[SOLAR_OS_OSC_PACKET_MAX], received[SOLAR_OS_OSC_PACKET_MAX];
    size_t size;
    assert(solar_os_osc_encode_float("/telemetry", 0.5f, packet, sizeof(packet), &size) == ESP_OK);
    assert(osc_tcp_send_binding(id, now_ms, packet, size) == ESP_OK);
    assert(tcp_test_receive(peer, received) == size && memcmp(packet, received, size) == 0);
    assert(osc_job.outbound_messages == 1 && !osc_tcp_target_pending());
    assert(solar_os_osc_binding_prepare(id, now_ms, 0.5f, &send_sample, &integer) == ESP_OK && !send_sample);

    close(peer);
    osc_tcp_step(&window_second, &window_packets);
    assert(!osc_job.tcp_target_connected);
    now_ms += OSC_TCP_RECONNECT_MS;
    osc_tcp_step(&window_second, &window_packets);
    osc_tcp_step(&window_second, &window_packets);
    peer = accept(server, NULL, NULL);
    assert(peer >= 0 && osc_job.tcp_target_connected);
    assert(setsockopt(peer, SOL_SOCKET, SO_RCVTIMEO, &deadline, sizeof(deadline)) == 0);
    assert(solar_os_osc_binding_prepare(id, now_ms, 0.5f, &send_sample, &integer) == ESP_OK && send_sample);
    assert(osc_tcp_send_binding(id, now_ms, packet, size) == ESP_OK);
    assert(tcp_test_receive(peer, received) == size && osc_job.outbound_messages == 2);
    close(peer);
    osc_tcp_destroy();
    close(server);
    close(osc_job.socket_fd);
    assert(solar_os_osc_clear() == ESP_OK);
    puts("OSC TCP target: reconnect and republish scalar state passed");
}

static void managed_udp_source_step(uint64_t *second, uint32_t *packets)
{
    uint8_t packet[SOLAR_OS_OSC_PACKET_MAX];
    struct sockaddr_in source;
    socklen_t address_len = sizeof(source);
    const ssize_t len = recvfrom(osc_job.socket_fd, packet, sizeof(packet), MSG_DONTWAIT,
        (struct sockaddr *)&source, &address_len);
    if (len > 0) osc_udp_receive(packet, (size_t)len, false, &source, "127.0.0.1",
                               now_ms, second, packets);
    else assert(len < 0 && errno == EAGAIN);
}

static void managed_step(bool tcp, uint64_t *second, uint32_t *packets)
{
    osc_remote_step(now_ms, second, packets);
    if (tcp) osc_tcp_step(second, packets);
    else managed_udp_source_step(second, packets);
    osc_sample_subscriptions(now_ms);
    osc_remote_step(now_ms, second, packets);
    now_ms += 10;
}

static void test_managed_subscriptions(bool tcp)
{
    memset(&osc_job, 0, sizeof(osc_job));
    memset(sinks, 0, sizeof(sinks));
    struct sockaddr_in listener;
    osc_job.socket_fd = tcp ? tcp_test_listener(&listener) : query_test_socket(&listener);
    if (tcp) assert(osc_tcp_create() == ESP_OK);
    const solar_os_parameter_definition_t definition = {
        .name="gain", .label="Gain", .unit="", .minimum=0, .maximum=1, .get=test_get, .set=test_set,
    };
    solar_os_parameter_registration_t registration = SOLAR_OS_PARAMETER_REGISTRATION_INIT;
    assert(solar_os_parameters_register("test", &definition, 1, &registration) == ESP_OK);
    const solar_os_stream_driver_t driver = sink_driver(0);
    assert(solar_os_stream_register(&driver) == ESP_OK);
    solar_os_osc_binding_config_t binding = receiver("gain", "linear", 0);
    strcpy(binding.address, "/gain");
    assert(solar_os_osc_bind(&binding, NULL) == ESP_OK);
    solar_os_osc_remote_config_t config = {
        .ip="127.0.0.1", .port=ntohs(listener.sin_port), .tcp=tcp,
        .kind=SOLAR_OS_OSC_REMOTE_PARAMETER, .source="test.gain",
        .address="/gain", .interval_ms=100, .edge=-1, .send_always=true,
    };
    now_ms=100; test_value=.25f;
    uint32_t id, duplicate, other;
    assert(solar_os_osc_job_subscribe(&config, &id)==ESP_ERR_INVALID_STATE);
    osc_remote_start("192.0.2.1");
    assert(solar_os_osc_job_subscribe(&config, &id)==ESP_ERR_INVALID_STATE);
    osc_remote_start("");
    assert(solar_os_osc_job_subscribe(&config, &id)==ESP_OK);
    assert(solar_os_osc_job_subscribe(&config, &duplicate)==ESP_OK && duplicate==id);
    strcpy(config.address, "/other");
    assert(solar_os_osc_job_subscribe(&config, &other)==ESP_OK && other!=id);
    assert(osc_remote_count()==2);
    uint64_t second=UINT64_MAX; uint32_t packets=0;
    for (unsigned i=0;i<20;++i) managed_step(tcp, &second, &packets);
    solar_os_osc_remote_info_t info;
    assert(solar_os_osc_job_subscription_get(id,&info) && info.active && info.remote_id);
    const uint32_t original_remote_id=info.remote_id;
    assert(solar_os_osc_job_subscription_get(other,&info) && info.active && info.remote_id!=original_remote_id);
    assert(osc_subscription_count()==2 && osc_remote_peers[0].used && !osc_remote_peers[1].used);
    osc_subscription_publish();
    solar_os_osc_served_info_t served;
    assert(solar_os_osc_job_served_subscription_at(0,&served) && served.id &&
        served.tcp==tcp && !strcmp(served.source,"test.gain") && served.interval_ms==100 &&
        served.source_available && served.sent>0);
    assert(solar_os_osc_job_served_subscription_at(1,&served) &&
        !solar_os_osc_job_served_subscription_at(2,&served));
    if (tcp) assert(osc_job.tcp_clients==1);
    assert(sinks[0].writes && sinks[0].value==.25f);
    /* The diagnostic can attach after the subscribe command has completed.
     * Periodic data continues arriving on the job-owned socket. */
    assert(solar_os_osc_monitor_start()==ESP_OK);
    now_ms+=100;
    for (unsigned i=0;i<10;++i) managed_step(tcp,&second,&packets);
    solar_os_osc_observation_t observation;
    uint32_t dropped;
    bool saw_gain=false;
    while (solar_os_osc_monitor_read(&observation, &dropped)) {
        if (!strcmp((char *)observation.packet, "/gain")) saw_gain=true;
    }
    assert(saw_gain);
    solar_os_osc_monitor_stop();

    /* Advance across several leases after the shell command has returned. */
    for (unsigned i=0;i<3;++i) {
        now_ms+=5000;
        test_value+=.1f;
        for (unsigned j=0;j<10;++j) managed_step(tcp,&second,&packets);
        assert(solar_os_osc_job_subscription_get(id,&info) && info.active &&
               info.remote_id==original_remote_id && fabsf(sinks[0].value-test_value)<.001f);
        assert(osc_subscription_count()==2);
    }
    if (tcp) {
        osc_tcp_close(&osc_job.tcp->clients[0],now_ms,ESP_OK);
        for (unsigned i=0;i<150;++i) managed_step(tcp,&second,&packets);
        assert(solar_os_osc_job_subscription_get(id,&info) && info.active &&
               info.remote_id!=original_remote_id && osc_subscription_count()==2);
    } else {
        /* Source-side job restart removes the previous lease table. The
         * receiver keeps its binding and recreates it after renewal fails. */
        memset(osc_subscriptions,0,sizeof(osc_subscriptions));
        now_ms+=5000;
        for (unsigned i=0;i<150;++i) managed_step(tcp,&second,&packets);
        assert(solar_os_osc_job_subscription_get(id,&info) && info.active &&
               info.remote_id!=original_remote_id && osc_subscription_count()==2);
    }
    assert(solar_os_osc_job_unsubscribe(id)==ESP_OK);
    for (unsigned i=0;i<20;++i) managed_step(tcp,&second,&packets);
    assert(!solar_os_osc_job_subscription_get(id,&info) && osc_subscription_count()==1);
    assert(solar_os_osc_job_subscription_get(other,&info) && info.active);
    osc_remote_stop_accepting();
    osc_remote_shutdown();
    assert(osc_remote_count()==0);
    if (tcp) osc_tcp_step(&second,&packets);
    else managed_udp_source_step(&second,&packets);
    assert(osc_subscription_count()==0);
    osc_subscription_publish();
    assert(!solar_os_osc_job_served_subscription_at(0,&served));
    osc_tcp_destroy();
    close(osc_job.socket_fd);
    assert(solar_os_osc_clear()==ESP_OK);
    assert(solar_os_stream_unregister("linear")==ESP_OK);
    assert(solar_os_parameters_unregister(&registration)==ESP_OK);
    printf("OSC managed %s: shared peer, dispatch, monitor, renew, removal and shutdown passed\n", tcp?"TCP":"UDP");
}

int main(void)
{
    struct sockaddr_in listener, client;
    osc_job.socket_fd = query_test_socket(&listener);
    int requester = query_test_socket(&client);
    uint8_t packet[SOLAR_OS_OSC_PACKET_MAX];
    const size_t query_len = make_message(packet, "/solaros/query/node", 'i', 42);
    assert(sendto(requester, packet, query_len, 0,
                  (const struct sockaddr *)&listener, sizeof(listener)) == (ssize_t)query_len);

    struct sockaddr_in source;
    socklen_t source_len = sizeof(source);
    assert(recvfrom(osc_job.socket_fd, packet, sizeof(packet), 0,
                    (struct sockaddr *)&source, &source_len) == (ssize_t)query_len);
    assert(source.sin_port == client.sin_port);
    uint64_t window_second = UINT64_MAX;
    uint32_t window_packets = 0;
    osc_udp_receive(packet, query_len, false, &source, "127.0.0.1",
                       100, &window_second, &window_packets);
    source_len = sizeof(source);
    ssize_t received = recvfrom(requester, packet, sizeof(packet), 0,
                                 (struct sockaddr *)&source, &source_len);
    assert(received > 0 && source.sin_port == listener.sin_port);
    size_t offset = 0;
    assert(strcmp(query_test_string(packet, received, &offset), "/solaros/reply/node") == 0);
    assert(strcmp(query_test_string(packet, received, &offset), ",iisii") == 0);
    assert(query_test_integer(packet, received, &offset) == 42);
    assert(osc_job.queries == 1 && osc_job.query_replies == 1 && osc_job.query_errors == 0);
    assert(osc_job.inbound_applied == 0 && osc_job.inbound_unknown == 0);

    make_message(packet, "/solaros/query/node", 'i', 42);
    strcpy(osc_job.peer, "192.0.2.1");
    osc_udp_receive(packet, query_len, false, &client, "127.0.0.1",
                       100, &window_second, &window_packets);
    assert(osc_job.inbound_filtered == 1 && osc_job.queries == 1);
    osc_job.peer[0] = 0;
    window_packets = OSC_JOB_PACKET_RATE_MAX;
    osc_udp_receive(packet, query_len, false, &client, "127.0.0.1",
                       100, &window_second, &window_packets);
    assert(osc_job.inbound_rate_limited == 1 && osc_job.queries == 1);
    assert(recv(requester, packet, sizeof(packet), MSG_DONTWAIT) == -1 && errno == EAGAIN);

    make_message(packet, "/solaros/query/node", 'i', 42);
    osc_udp_receive(packet, query_len - 1, false, &client, "127.0.0.1",
                       1100, &window_second, &window_packets);
    assert(osc_job.inbound_malformed == 1 && osc_job.queries == 2 && osc_job.query_errors == 1);
    assert(recv(requester, packet, sizeof(packet), MSG_DONTWAIT) == -1 && errno == EAGAIN);
    close(requester);
    close(osc_job.socket_fd);
    puts("OSC registry replies: actual UDP requester, peer filter, rate limit and malformed query passed");
    test_udp_subscriptions();
    test_stream_subscription();
    test_record_subscription();
    test_tcp_queries();
    test_tcp_target();
    test_managed_subscriptions(false);
    test_managed_subscriptions(true);
    return 0;
}
