#define main osc_service_test_main
#include "osc_test.c"
#undef main

#include <arpa/inet.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define OSC_JOB_PACKET_RATE_MAX 100U
static struct {
    int socket_fd;
    char peer[16];
    uint32_t inbound_packets, inbound_filtered, inbound_rate_limited;
    uint32_t inbound_applied, inbound_unknown, inbound_rejected, inbound_malformed;
    uint32_t queries, query_replies, query_errors;
    esp_err_t last_error;
} osc_job;

/* RECEIVE */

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
    osc_receive_packet(packet, query_len, false, &source, "127.0.0.1",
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
    osc_receive_packet(packet, query_len, false, &client, "127.0.0.1",
                       100, &window_second, &window_packets);
    assert(osc_job.inbound_filtered == 1 && osc_job.queries == 1);
    osc_job.peer[0] = 0;
    window_packets = OSC_JOB_PACKET_RATE_MAX;
    osc_receive_packet(packet, query_len, false, &client, "127.0.0.1",
                       100, &window_second, &window_packets);
    assert(osc_job.inbound_rate_limited == 1 && osc_job.queries == 1);
    assert(recv(requester, packet, sizeof(packet), MSG_DONTWAIT) == -1 && errno == EAGAIN);

    make_message(packet, "/solaros/query/node", 'i', 42);
    osc_receive_packet(packet, query_len - 1, false, &client, "127.0.0.1",
                       1100, &window_second, &window_packets);
    assert(osc_job.inbound_malformed == 1 && osc_job.queries == 2 && osc_job.query_errors == 1);
    assert(recv(requester, packet, sizeof(packet), MSG_DONTWAIT) == -1 && errno == EAGAIN);
    close(requester);
    close(osc_job.socket_fd);
    puts("OSC registry replies: actual UDP requester, peer filter, rate limit and malformed query passed");
    return 0;
}
