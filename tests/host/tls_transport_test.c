#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include "solar_os_tls.h"
#include "solar_os_memory.h"
#include "esp_crt_bundle.h"
#include "esp_tls.h"
#include "mbedtls/ssl.h"
#include "mbedtls/net_sockets.h"

struct esp_tls {
    unsigned attempts;
    const void *pending_write;
    size_t pending_size;
    mbedtls_ssl_context mock_ssl;
};
static unsigned tls_instances, allocations;
static unsigned handshake_attempts = 2;
static int64_t now_us, cancel_at_us;
static const char *expected_ca;
static bool reject_peer, wait_reads, wait_writes, eof;
static unsigned closed_socket, bundle_attachments;
static bool cancelled(void *user)
{ assert(user == &cancel_at_us); return cancel_at_us && now_us >= cancel_at_us; }

int64_t esp_timer_get_time(void) { return now_us; }
void vTaskDelay(uint32_t ticks) { now_us += (int64_t)ticks * 1000; }
esp_err_t esp_crt_bundle_attach(void *config) { assert(config); bundle_attachments++; return ESP_OK; }
void esp_fill_random(void *bytes, size_t length) { memset(bytes, 0x3a, length); }

void mbedtls_ssl_init(mbedtls_ssl_context *ssl) { *ssl = (mbedtls_ssl_context){0}; }
void mbedtls_ssl_free(mbedtls_ssl_context *ssl) { (void)ssl; }
void mbedtls_ssl_config_init(mbedtls_ssl_config *config) { *config = (mbedtls_ssl_config){0}; }
void mbedtls_ssl_config_free(mbedtls_ssl_config *config) { (void)config; }

int mbedtls_ssl_config_defaults(mbedtls_ssl_config *config, int client, int transport, int preset)
{
    assert(client == MBEDTLS_SSL_IS_CLIENT && transport == MBEDTLS_SSL_TRANSPORT_STREAM &&
           preset == MBEDTLS_SSL_PRESET_DEFAULT);
    config->defaults++;
    return 0;
}

void mbedtls_ssl_conf_authmode(mbedtls_ssl_config *config, int mode)
{
    assert(config->defaults && mode == MBEDTLS_SSL_VERIFY_REQUIRED);
    config->authmode = (unsigned)mode;
}

void mbedtls_ssl_conf_rng(mbedtls_ssl_config *config,
    int (*rng)(void *, unsigned char *, size_t), void *user)
{
    assert(config->authmode == MBEDTLS_SSL_VERIFY_REQUIRED);
    unsigned char byte;
    assert(!rng(user, &byte, 1U) && byte == 0x3a);
}

int mbedtls_ssl_setup(mbedtls_ssl_context *ssl, const mbedtls_ssl_config *config)
{
    assert(config->defaults && config->authmode == MBEDTLS_SSL_VERIFY_REQUIRED);
    ssl->configured = 1;
    return 0;
}

int mbedtls_ssl_set_hostname(mbedtls_ssl_context *ssl, const char *host)
{ assert(ssl->configured && !strcmp(host, "trusted.test")); return 0; }

void mbedtls_ssl_set_bio(mbedtls_ssl_context *ssl, void *socket,
    int (*send)(void *, const unsigned char *, size_t), int (*recv)(void *, unsigned char *, size_t),
    void *timeout)
{
    assert(ssl->configured && ((mbedtls_net_context *)socket)->fd == 16 &&
           send == mbedtls_net_send && recv == mbedtls_net_recv && !timeout);
}

int mbedtls_ssl_handshake(mbedtls_ssl_context *ssl)
{
    assert(ssl->configured);
    return reject_peer ? -99 : ++ssl->attempts < handshake_attempts ? MBEDTLS_ERR_SSL_WANT_READ : 0;
}

int mbedtls_ssl_read(mbedtls_ssl_context *ssl, unsigned char *data, size_t length)
{
    assert(ssl->configured && length >= 3);
    memcpy(data, "tls", 3);
    return 3;
}

int mbedtls_ssl_write(mbedtls_ssl_context *ssl, const unsigned char *data, size_t length)
{
    assert(ssl->configured && data && length && length <= 4);
    return wait_writes ? MBEDTLS_ERR_SSL_WANT_WRITE : (int)length;
}

void mbedtls_net_free(mbedtls_net_context *socket)
{ assert(socket->fd == 16); closed_socket++; }
int mbedtls_net_send(void *socket, const unsigned char *data, size_t size)
{ (void)socket; (void)data; (void)size; assert(0); return -1; }
int mbedtls_net_recv(void *socket, unsigned char *data, size_t size)
{ (void)socket; (void)data; (void)size; assert(0); return -1; }


void *solar_os_memory_alloc(size_t size, solar_os_memory_class_t kind, const char *tag)
{
    assert(kind == SOLAR_OS_MEMORY_EXTERNAL_PREFERRED &&
        (!strcmp(tag, "tls.connection") || !strcmp(tag, "tls.upgraded")));
    void *p = malloc(size);
    if (p) ++allocations;
    return p;
}

void *solar_os_memory_calloc(size_t count, size_t size, solar_os_memory_class_t kind, const char *tag)
{
    void *p = solar_os_memory_alloc(count * size, kind, tag);
    if (p) memset(p, 0, count * size);
    return p;
}

void solar_os_memory_free(void *p)
{ if (p) { --allocations; free(p); } }

esp_tls_t *esp_tls_init(void)
{
    esp_tls_t *state = calloc(1U, sizeof(*state));
    if (state) ++tls_instances;
    return state;
}

int esp_tls_conn_destroy(esp_tls_t *state)
{ assert(state); --tls_instances; free(state); return 0; }

void *esp_tls_get_ssl_context(esp_tls_t *state) { return &state->mock_ssl; }
int mbedtls_ssl_get_max_out_record_payload(const mbedtls_ssl_context *state)
{ assert(state); return 4; }

int esp_tls_conn_new_async(const char *host, int length, int port, const esp_tls_cfg_t *cfg, esp_tls_t *state)
{
    assert(!strcmp(host, "trusted.test") && length == 12 && port == 443);
    assert(cfg->non_block && cfg->timeout_ms > 0);
    if (expected_ca) {
        /* The given CA replaces the bundle, and the size includes the NUL. */
        assert(!cfg->crt_bundle_attach && cfg->cacert_buf == (const unsigned char *)expected_ca);
        assert(cfg->cacert_bytes == strlen(expected_ca) + 1U && !strcmp(cfg->common_name, "service.test"));
    } else {
        assert(cfg->crt_bundle_attach == esp_crt_bundle_attach && !cfg->cacert_buf && !cfg->cacert_bytes &&
               !cfg->common_name);
    }
    if (reject_peer) return -1;
    return ++state->attempts >= handshake_attempts;
}

ssize_t esp_tls_conn_read(esp_tls_t *state, void *data, size_t length)
{
    assert(state && length >= 3);
    if (wait_reads) return ESP_TLS_ERR_SSL_WANT_READ;
    if (eof) return 0;
    memcpy(data, "tls", 3);
    return 3;
}

ssize_t esp_tls_conn_write(esp_tls_t *state, const void *data, size_t length)
{
    assert(state && data && length && length <= 4);
    if (state->pending_write) assert(data == state->pending_write && length == state->pending_size);
    if (wait_writes) {
        state->pending_write = data;
        state->pending_size = length;
        return ESP_TLS_ERR_SSL_WANT_WRITE;
    }
    return length > 2 ? 2 : (ssize_t)length;
}

int main(void)
{
    solar_os_tls_connection_t *connection;
    assert(solar_os_tls_connect("trusted.test", 443, 20, NULL, NULL, &connection) == ESP_ERR_TIMEOUT);
    assert(!connection && !tls_instances && !allocations);
    reject_peer = true;
    assert(solar_os_tls_connect("trusted.test", 443, 60, NULL, NULL, &connection) == ESP_FAIL);
    assert(!connection && !tls_instances && !allocations);
    reject_peer = false;
    handshake_attempts = 10;
    cancel_at_us = now_us + 20000;
    assert(solar_os_tls_connect("trusted.test", 443, 60, cancelled, &cancel_at_us, &connection) == ESP_ERR_INVALID_STATE);
    assert(!connection && !tls_instances && !allocations);
    handshake_attempts = 2;
    cancel_at_us = 0;
    assert(!solar_os_tls_connect("trusted.test", 443, 60, cancelled, &cancel_at_us, &connection));

    solar_os_tls_connection_t *own_ca;
    assert(solar_os_tls_connect_ca("trusted.test", 443, NULL, "pem", 60, NULL, NULL, &own_ca) == ESP_ERR_INVALID_ARG);
    assert(solar_os_tls_connect_ca("trusted.test", 443, "", "pem", 60, NULL, NULL, &own_ca) == ESP_ERR_INVALID_ARG);
    assert(solar_os_tls_connect_ca("trusted.test", 443, "service.test", NULL, 60, NULL, NULL, &own_ca) ==
        ESP_ERR_INVALID_ARG);
    assert(solar_os_tls_connect_ca("trusted.test", 443, "service.test", "", 60, NULL, NULL, &own_ca) ==
        ESP_ERR_INVALID_ARG);
    assert(!own_ca && tls_instances == 1);
    expected_ca = "pem";
    assert(!solar_os_tls_connect_ca("trusted.test", 443, "service.test", expected_ca, 60, NULL, NULL, &own_ca));
    assert(own_ca && tls_instances == 2);
    solar_os_tls_close(own_ca);
    expected_ca = NULL;

    size_t transferred;
    char data[8];
    wait_reads = true;
    assert(solar_os_tls_read(connection, data, sizeof(data), 0, NULL, NULL, &transferred) == ESP_ERR_TIMEOUT);
    assert(!transferred && tls_instances == 1);
    wait_reads = false;
    assert(!solar_os_tls_read(connection, data, sizeof(data), 60, NULL, NULL, &transferred));
    assert(transferred == 3 && !memcmp(data, "tls", 3));
    assert(!solar_os_tls_write(connection, "hello", 5, 60, NULL, NULL, &transferred) && transferred == 2);
    eof = true;
    assert(!solar_os_tls_read(connection, data, sizeof(data), 60, NULL, NULL, &transferred) && !transferred);
    wait_writes = true;
    cancel_at_us = now_us + 40000;
    assert(solar_os_tls_write(connection, "must stay alive", 15, 60, cancelled, &cancel_at_us, &transferred) ==
        ESP_ERR_INVALID_STATE);
    assert(!transferred && !tls_instances);
    assert(solar_os_tls_write(connection, "different bytes", 15, 60, NULL, NULL, &transferred) == ESP_ERR_INVALID_STATE);
    solar_os_tls_close(connection);
    assert(!tls_instances && !allocations);
    reject_peer = true;
    assert(solar_os_tls_upgrade_socket(16, "trusted.test", 60, NULL, NULL, &connection) == ESP_FAIL);
    assert(!connection && closed_socket == 1 && !allocations);
    reject_peer = false;
    assert(solar_os_tls_upgrade_socket(16, "trusted.test", 60, NULL, NULL, &connection) == ESP_OK);
    assert(bundle_attachments == 2 && allocations == 2);
    assert(solar_os_tls_read(connection, data, sizeof(data), 60, NULL, NULL, &transferred) == ESP_OK);
    assert(transferred == 3 && !memcmp(data, "tls", 3));
    assert(solar_os_tls_write(connection, "timeout", 7, 40, NULL, NULL, &transferred) == ESP_ERR_TIMEOUT);
    assert(!transferred && closed_socket == 2);
    solar_os_tls_close(connection);
    assert(!tls_instances && !allocations);
    return 0;
}
