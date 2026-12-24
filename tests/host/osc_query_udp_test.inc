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
#include "solar_os_osc_framing.h"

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
    uint32_t outbound_messages, outbound_failures;
    esp_err_t last_error;
} osc_job;

void *solar_os_memory_calloc(size_t count, size_t size, solar_os_memory_class_t memory_class,
                             const char *tag)
{ (void)memory_class; (void)tag; return calloc(count, size); }
void solar_os_memory_free(void *ptr) { free(ptr); }
void vTaskDelay(TickType_t ticks) { now_ms += ticks; }

/* RECEIVE */

#include "solar_os_osc_tcp_job.inc"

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
    assert(solar_os_parameters_unregister(&registration) == ESP_OK);

    close(second);
    osc_tcp_step(&window_second, &window_packets);
    assert(osc_job.tcp_clients == 0);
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
    test_tcp_queries();
    test_tcp_target();
    return 0;
}
