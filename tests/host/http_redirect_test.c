#include <assert.h>
#include <limits.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "solar_os_http_client.h"
#include "solar_os_http_policy.h"
#define HTTP_METHOD_GET 100
#define HTTP_AUTH_TYPE_NONE 0
#define SOLAR_OS_MEMORY_EXTERNAL_PREFERRED 0
#define SOLAR_OS_HTTP_DEFAULT_TIMEOUT_MS 10000U
#define SOLAR_OS_HTTP_DEFAULT_TX_BUFFER 512U
#define SOLAR_OS_HTTP_DEFAULT_MAX_REDIRECTS 10U
#define SOLAR_OS_HTTP_STREAM_CHUNK 1024U
#define SOLAR_OS_HTTP_REQUEST_LINE_RESERVE 32U
#define SOLAR_OS_HTTP_HEADER_LINE_RESERVE 7U
#define ESP_ERR_HTTP_MAX_REDIRECT 0x7001
#define ESP_ERR_HTTP_EAGAIN 0x7007
#define portMAX_DELAY 0
#define xSemaphoreTake(lock, wait) ((void)(lock))
#define xSemaphoreGive(lock) ((void)(lock))
typedef struct {
    bool authorization, cookie, proxy, username, password;
    int method;
    char url[SOLAR_OS_HTTP_URL_MAX], host[280];
    /* Like esp_http_client, keeps the kind of its first connection. */
    enum { TRANSPORT_NONE, TRANSPORT_TCP, TRANSPORT_TLS } transport;
    char trace[32];
} client_t;
typedef client_t *esp_http_client_handle_t;
struct solar_os_http_request {
    solar_os_http_request_options_t options;
    char *redirect_location, *effective_url;
    esp_http_client_handle_t client;
    int lock;
};
static void *solar_os_memory_alloc(size_t size, int cls, const char *tag)
{ (void)cls; (void)tag; return malloc(size); }
static void solar_os_memory_free(void *ptr) { free(ptr); }
static esp_err_t esp_http_client_delete_header(client_t *c, const char *name)
{
    if (!strcasecmp(name, "Authorization")) c->authorization = false;
    else if (!strcasecmp(name, "Cookie")) c->cookie = false;
    else if (!strcasecmp(name, "Proxy-Authorization")) c->proxy = false;
    else return ESP_ERR_NOT_FOUND;
    return ESP_OK;
}
static esp_err_t esp_http_client_set_username(client_t *c, const char *name)
{ assert(!name); c->username = false; return ESP_OK; }
static esp_err_t esp_http_client_set_password(client_t *c, const char *name)
{ assert(!name); c->password = false; return ESP_OK; }
static esp_err_t esp_http_client_set_authtype(client_t *c, int type)
{ (void)c; assert(type == HTTP_AUTH_TYPE_NONE); return ESP_OK; }
static esp_err_t esp_http_client_set_url(client_t *c, const char *url)
{ assert(strlen(url) < sizeof(c->url)); strcpy(c->url, url); return ESP_OK; }
static esp_err_t esp_http_client_set_header(client_t *c, const char *name, const char *value)
{
    if (!strcmp(name, "X-Trace")) { snprintf(c->trace, sizeof(c->trace), "%s", value); return ESP_OK; }
    assert(!strcmp(name, "Host")); assert(strlen(value) < sizeof(c->host)); strcpy(c->host, value); return ESP_OK;
}
static esp_err_t esp_http_client_get_header(client_t *c, const char *name, char **value)
{
    static char secret[] = "secret";
    *value = NULL;
    if (!strcasecmp(name, "Authorization") && c->authorization) *value = secret;
    else if (!strcasecmp(name, "X-Trace") && c->trace[0]) *value = c->trace;
    else if (!strcasecmp(name, "Host") && c->host[0]) *value = c->host;
    return *value ? ESP_OK : ESP_ERR_NOT_FOUND;
}
static esp_err_t esp_http_client_set_method(client_t *c, int method)
{ c->method = method; return ESP_OK; }

/* A server that redirects through the listed addresses, then answers. */
static const char *const *hops;
static unsigned hop, live_clients, created_clients;
static struct solar_os_http_request *current;

static client_t *solar_os_http_client_new(struct solar_os_http_request *request,
                                          const char *url, uint32_t timeout_ms, int tx_size)
{
    (void)request;
    assert(timeout_ms == 10000U && tx_size >= (int)strlen(url) + 32);
    client_t *c = calloc(1, sizeof(*c));
    strcpy(c->url, url);
    solar_os_http_origin_t origin;
    assert(solar_os_http_origin_parse(url, &origin));
    /* ESP-IDF omits ports 80 and 443 from its default Host header. */
    if (origin.port == 80 || origin.port == 443) {
        snprintf(c->host, sizeof(c->host), "%s", origin.host);
    } else {
        snprintf(c->host, sizeof(c->host), "%s:%u", origin.host, (unsigned)origin.port);
    }
    ++live_clients;
    ++created_clients;
    return c;
}
static esp_err_t esp_http_client_cleanup(client_t *c)
{ assert(current->client != c); --live_clients; free(c); return ESP_OK; }
static esp_err_t esp_http_client_open(client_t *c, int length)
{
    (void)length;
    const bool tls = !strncmp(c->url, "https://", 8);
    if (c->transport == TRANSPORT_NONE) c->transport = tls ? TRANSPORT_TLS : TRANSPORT_TCP;
    assert(c->transport == (tls ? TRANSPORT_TLS : TRANSPORT_TCP));
    assert(!strcmp(c->trace, "on"));
    if (!strcmp(c->url, "https://www.a.example:80/")) {
        assert(!strcmp(c->host, "www.a.example:80"));
    }
    return ESP_OK;
}
static int64_t esp_http_client_fetch_headers(client_t *c)
{
    (void)c;
    if (hops[hop]) {
        current->redirect_location = strdup(hops[hop]);
    }
    return 0;
}
static int esp_http_client_get_status_code(client_t *c) { (void)c; return hops[hop] ? (++hop, 301) : 200; }
static int64_t esp_http_client_get_content_length(client_t *c) { (void)c; return 0; }
static esp_err_t esp_http_client_clear_response_buffer(client_t *c) { (void)c; return ESP_OK; }
static esp_err_t esp_http_client_close(client_t *c) { (void)c; return ESP_OK; }
static int esp_http_client_read(client_t *c, char *out, int length) { (void)c; (void)out; (void)length; return 0; }
static esp_err_t solar_os_http_abort_error(struct solar_os_http_request *r) { (void)r; return ESP_OK; }
static esp_err_t solar_os_http_apply_timeout_value(struct solar_os_http_request *r, client_t *c, uint32_t ms)
{ (void)r; (void)c; (void)ms; return ESP_OK; }
static esp_err_t solar_os_http_apply_timeout(struct solar_os_http_request *r, client_t *c)
{ return solar_os_http_apply_timeout_value(r, c, 0); }
static esp_err_t solar_os_http_send_body(struct solar_os_http_request *r, client_t *c)
{ (void)r; (void)c; return ESP_OK; }
static esp_err_t solar_os_http_read_error(int result) { (void)result; return ESP_FAIL; }
static esp_err_t solar_os_http_deliver_response(struct solar_os_http_request *r, int status, int64_t length)
{ (void)r; (void)length; assert(status == 200); return ESP_OK; }
static esp_err_t solar_os_http_deliver_data(struct solar_os_http_request *r, int status,
                                            const uint8_t *data, size_t length)
{ (void)r; (void)status; (void)data; (void)length; return ESP_OK; }

#include "http_follow_redirect.inc"

static void test_redirect_uses_the_right_transport(void)
{
    static const char *const path[] = {
        "http://www.a.example/", "https://www.a.example:80/", "https://b.example/page", NULL};
    static const solar_os_http_header_t headers[] = {{"Authorization", "secret"}, {"X-Trace", "on"}};
    hops = path;
    solar_os_http_request_t request = {
        .options = {.url = "http://a.example", .follow_redirects = true,
                    .headers = headers, .header_count = 2},
    };
    current = &request;
    client_t *client = solar_os_http_client_new(&request, request.options.url, 10000U, 512);
    client->authorization = true;
    strcpy(client->trace, "on");
    request.client = client;
    int status = 0;
    int64_t length = 0;
    assert(!strcmp(solar_os_http_request_effective_url(&request), "http://a.example"));
    assert(solar_os_http_perform_stream(&request, &client, &status, &length) == ESP_OK);
    assert(status == 200 && client == request.client && live_clients == 1 && created_clients == 2);
    assert(client->transport == TRANSPORT_TLS && !client->authorization);
    assert(!strcmp(solar_os_http_request_effective_url(&request), "https://b.example/page"));
    request.client = NULL;
    esp_http_client_cleanup(client);
    free(request.redirect_location);
    free(request.effective_url);
}

int main(void)
{
    test_redirect_uses_the_right_transport();
    static const int statuses[] = {301, 302, 303, 307, 308};
    for (size_t i = 0; i < sizeof(statuses) / sizeof(statuses[0]); ++i) {
        client_t client = {.authorization = true, .cookie = true, .proxy = true, .username = true, .password = true};
        solar_os_http_request_t request = {
            .options = {.url = "https://a.example/start", .method = SOLAR_OS_HTTP_METHOD_POST, .body = "secret", .body_len = 6},
            .redirect_location = "/same",
        };
        assert(solar_os_http_follow_redirect(&request, &client, 307) == ESP_OK);
        assert(client.authorization && client.cookie && client.username);
        request.redirect_location = "https://b.example:443/next";
        assert(solar_os_http_follow_redirect(&request, &client, statuses[i]) == ESP_OK);
        assert(!client.authorization && !client.cookie && !client.proxy && !client.username && !client.password);
        assert(!strcmp(client.host, "b.example:443"));
        const bool rewrite = statuses[i] == 301 || statuses[i] == 302 || statuses[i] == 303;
        assert(request.options.method == (rewrite ? SOLAR_OS_HTTP_METHOD_GET : SOLAR_OS_HTTP_METHOD_POST));
        assert(request.options.body_len == (rewrite ? 0U : 6U));
        /* A return hop never restores credentials discarded earlier. */
        request.redirect_location = "https://a.example/back";
        assert(solar_os_http_follow_redirect(&request, &client, 307) == ESP_OK);
        assert(!client.authorization && !client.cookie);
        request.redirect_location = "http://a.example/insecure";
        assert(solar_os_http_follow_redirect(&request, &client, 307) != ESP_OK);
        assert(!strcmp(client.url, "https://a.example/back"));
        free(request.effective_url);
    }
}
