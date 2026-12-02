#include <assert.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nvs.h"
#include "solar_os_email.h"
#include "solar_os_email_mime.h"
#include "solar_os_inbox.h"
#include "solar_os_memory.h"
#include "solar_os_native_client.h"
#include "solar_os_native_inbox.h"
#include "solar_os_tls.h"
#include "solar_os_wifi.h"

#if SOLAR_OS_PACKAGE_SERVICE_MAIL
static const solar_os_native_email_api_v1_t *email;
static bool fail_allocation = true, fail_save;
static unsigned allocations, notifications, read_changes;
static bool inbox_read;
static bool wifi_connected;
static unsigned tls_connections;
static unsigned uid_validity = 42;
static const char *expected_search;
static unsigned smtp_connections, smtp_failure, smtp_upgrades;
static char sent[8192];
static size_t sent_len;


struct solar_os_tls_connection {
    char response[8192];
    size_t offset;
    bool smtp;
    bool data;
};

void solar_os_wifi_get_status(solar_os_wifi_status_t *status)
{
    *status = (solar_os_wifi_status_t){.has_ip = wifi_connected};
}

esp_err_t solar_os_tls_connect(const char *host, uint16_t port, uint32_t timeout_ms,
    solar_os_tls_cancel_fn cancel, void *user, solar_os_tls_connection_t **connection)
{
    assert(timeout_ms == 15000 && (!cancel || !cancel(user)) && !tls_connections);
    *connection = calloc(1, sizeof(**connection));
    assert(*connection);
    ++tls_connections;
    if (!strcmp(host, "smtp.example.test")) {
        assert(port == 465);
        (*connection)->smtp = true;
        ++smtp_connections;
        sent_len = 0;
        strcpy((*connection)->response, "220 test ready\r\n");
    } else {
        assert(!strcmp(host, "example.test") && port == 993);
        strcpy((*connection)->response, "* OK ready\r\n");
    }
    return ESP_OK;
}

esp_err_t solar_os_tls_upgrade_socket(int fd, const char *host, uint32_t timeout_ms,
    solar_os_tls_cancel_fn cancel, void *user, solar_os_tls_connection_t **connection)
{
    assert(fd >= 0 && !strcmp(host, "127.0.0.1") && timeout_ms == 15000);
    assert(!cancel || !cancel(user));
    close(fd);
    *connection = calloc(1, sizeof(**connection));
    assert(*connection);
    (*connection)->smtp = true;
    smtp_upgrades++;
    tls_connections++;
    sent_len = 0;
    return ESP_OK;
}

static void fixture_smtp_write(solar_os_tls_connection_t *connection, const char *data, size_t size)
{
    assert(size < 1024);
    char request[1024];
    memcpy(request, data, size);
    request[size] = '\0';
    const char *reply = "";
    if (!strcmp(request, ".\r\n")) {
        connection->data = false;
        reply = smtp_failure == 2U ? "" : smtp_failure == 3U ? "554 rejected\r\n" : "250 queued\r\n";
    } else if (connection->data) {
        assert(sent_len + size < sizeof(sent));
        memcpy(sent + sent_len, data, size);
        sent_len += size;
        sent[sent_len] = '\0';
    } else if (!strcmp(request, "EHLO solaros.local\r\n")) {
        reply = "250-example.test\r\n250-AUTH PLAIN LOGIN\r\n250 SIZE 8192\r\n";
    } else if (!strcmp(request, "AUTH PLAIN AHNtdHAtdXNlcgBhcHAtcGFzcw==\r\n")) {
        reply = "235 authenticated\r\n";
    } else if (!strcmp(request, "MAIL FROM:<from@example.test>\r\n")) {
        reply = "250 sender accepted\r\n";
    } else if (!strcmp(request, "RCPT TO:<first@example.test>\r\n")) {
        reply = smtp_failure == 1U ? "550 no such user\r\n" : "250 recipient accepted\r\n";
    } else if (!strcmp(request, "RCPT TO:<second@example.test>\r\n")) {
        reply = "251 will forward\r\n";
    } else if (!strcmp(request, "DATA\r\n")) {
        connection->data = true;
        reply = "354 go ahead\r\n";
    } else {
        assert(!strcmp(request, "QUIT\r\n"));
    }
    strcpy(connection->response, reply);
    connection->offset = 0;
}

esp_err_t solar_os_tls_write(solar_os_tls_connection_t *connection, const void *buffer,
    size_t size, uint32_t timeout_ms, solar_os_tls_cancel_fn cancel, void *user, size_t *transferred)
{
    assert(connection && timeout_ms == 15000);
    if (cancel && cancel(user)) return ESP_ERR_INVALID_STATE;
    *transferred = size;
    if (connection->smtp) {
        fixture_smtp_write(connection, buffer, size);
        return ESP_OK;
    }
    const char *command = buffer;
    char payload[8192 - 24U] = {0};
    if (!strncmp(command + 5, "LOGIN ", 6)) {
        assert(!strcmp(command + 5, "LOGIN \"user\" \"example-password\"\r\n"));
    } else if (!strncmp(command + 5, "SELECT ", 7) || !strncmp(command + 5, "EXAMINE ", 8)) {
        snprintf(payload, sizeof(payload), "* OK [UIDVALIDITY %u]\r\n", uid_validity);
    } else if (!strcmp(command + 5, "UID SEARCH UID *\r\n")) {
        assert(!strcmp(expected_search, "initial"));
        strcpy(payload, "* SEARCH 3\r\n");
    } else if (!strcmp(command + 5, "UID SEARCH UID 1:3\r\n")) {
        assert(!strcmp(expected_search, "initial"));
        strcpy(payload, "* SEARCH 3\r\n");
    } else if (!strcmp(command + 5, "UID SEARCH UID 4:*\r\n")) {
        assert(!strcmp(expected_search, "incremental"));
        strcpy(payload, "* SEARCH\r\n");
    } else if (!strncmp(command + 5, "UID FETCH 3 (UID BODY.PEEK[]", 28U)) {
        static const char header[] = "Content-Type: text/plain; charset=UTF-8\r\n\r\n";
        char body[4600];
        memset(body, 'x', sizeof(body));
        memcpy(body, header, sizeof(header) - 1U);
        memcpy(body + 2000U, "\r\nA003 OK message text\r\n", 23U);
        memcpy(body + sizeof(body) - 4U, "tail", 4U);
        snprintf(payload, sizeof(payload), "* 1 FETCH (BODY[]<0> {%zu}\r\n%.*s UID 3)\r\n",
                 sizeof(body), (int)sizeof(body), body);
    } else if (!strncmp(command + 5, "UID FETCH 3 ", 12)) {
        static const char header[] = "From: sender\r\nSubject: fetched\r\n\r\n";
        static const char body[] = "Hello <b>there</b>";
        snprintf(payload, sizeof(payload), "* 1 FETCH ({%zu}\r\n%s {%zu}\r\n%s)\r\n",
            sizeof(header) - 1, header, sizeof(body) - 1, body);
    } else {
        assert(!strcmp(command + 5, "LOGOUT\r\n"));
    }
    snprintf(connection->response, sizeof(connection->response), "%s%.4s OK done\r\n", payload, command);
    connection->offset = 0;
    *transferred = size;
    return ESP_OK;
}

esp_err_t solar_os_tls_read(solar_os_tls_connection_t *connection, void *buffer,
    size_t size, uint32_t timeout_ms, solar_os_tls_cancel_fn cancel, void *user, size_t *transferred)
{
    assert(connection && timeout_ms == 15000);
    if (cancel && cancel(user)) return ESP_ERR_INVALID_STATE;
    const size_t available = strlen(connection->response + connection->offset);
    const size_t chunk = size < 3 ? size : 3;
    *transferred = available < chunk ? available : chunk;
    memcpy(buffer, connection->response + connection->offset, *transferred);
    connection->offset += *transferred;
    return ESP_OK;
}

void solar_os_tls_close(solar_os_tls_connection_t *connection)
{
    assert(tls_connections == 1 && connection);
    --tls_connections;
    free(connection);
}

void *solar_os_memory_alloc(size_t size, solar_os_memory_class_t cls, const char *tag)
{
    assert(cls == SOLAR_OS_MEMORY_EXTERNAL_PREFERRED || cls == SOLAR_OS_MEMORY_EXTERNAL_REQUIRED);
    assert(tag != NULL);
    return malloc(size);
}

void solar_os_memory_free(void *pointer) { free(pointer); }

static bool cancel_fetch(void *user)
{
    unsigned *checks = user;
    solar_os_email_status_t status;
    assert(!email->status(&status) && status.syncing);
    assert(email->fetch(false, NULL, NULL) == SOLAR_OS_NATIVE_ERROR_BUSY);
    assert(email->forget() == SOLAR_OS_NATIVE_ERROR_INVALID_STATE);
    assert(email->configure("imaps://replacement.test", "other", "other-pass", NULL) ==
        SOLAR_OS_NATIVE_ERROR_INVALID_STATE);
    return ++*checks == 3;
}

void *solar_os_memory_calloc(size_t count, size_t size, solar_os_memory_class_t cls, const char *tag)
{
    assert(cls == SOLAR_OS_MEMORY_EXTERNAL_PREFERRED && !strcmp(tag, "email.ring"));
    ++allocations;
    if (fail_allocation) return NULL;
    return calloc(count, size);
}

bool solar_os_memory_is_external(const void *pointer) { return pointer != NULL; }
int64_t esp_timer_get_time(void) { return 42000; }
const char *esp_err_to_name(esp_err_t error)
{
    assert(error == ESP_ERR_TIMEOUT);
    return "ESP_ERR_TIMEOUT";
}

size_t strlcpy(char *out, const char *in, size_t size)
{
    const size_t length = strlen(in);
    if (size) {
        const size_t copied = length < size - 1 ? length : size - 1;
        memcpy(out, in, copied);
        out[copied] = 0;
    }
    return length;
}

esp_err_t nvs_open(const char *name, nvs_open_mode_t mode, nvs_handle_t *handle)
{
    assert(!strcmp(name, "email"));
    if (mode == NVS_READONLY) return ESP_ERR_NVS_NOT_FOUND;
    *handle = 1;
    return ESP_OK;
}

esp_err_t nvs_get_str(nvs_handle_t handle, const char *key, char *value, size_t *length)
{
    (void)handle;
    (void)key;
    (void)value;
    (void)length;
    return ESP_ERR_NVS_NOT_FOUND;
}

esp_err_t nvs_set_str(nvs_handle_t handle, const char *key, const char *value)
{
    assert(handle == 1 && key && value && value[0]);
    return ESP_OK;
}

esp_err_t nvs_erase_all(nvs_handle_t handle) { assert(handle == 1); return ESP_OK; }
esp_err_t nvs_commit(nvs_handle_t handle) { assert(handle == 1); return fail_save ? ESP_FAIL : ESP_OK; }
void nvs_close(nvs_handle_t handle) { assert(handle == 1); }

esp_err_t solar_os_inbox_publish(const solar_os_inbox_publish_t *notification, uint32_t *id)
{
    assert(!strcmp(notification->source, "email") && notification->dedupe_key);
    *id = ++notifications;
    return ESP_OK;
}

esp_err_t solar_os_inbox_mark_read(uint32_t id, bool read)
{
    assert(id && id <= notifications);
    ++read_changes;
    inbox_read = read;
    return ESP_OK;
}

static void check_mime(void)
{
    static const char headers[] =
        "Subject: =?UTF-8?B?4oKs?=\r\n =?ISO-8859-1?Q?_caf=E9?=\r\n";
    char subject[32];
    solar_os_email_header(headers, sizeof(headers) - 1, "Subject", subject, sizeof(subject));
    assert(!strcmp(subject, "€ café"));
    char raw[] =
        "Content-Type: multipart/mixed; boundary=outer\r\n\r\n"
        "--outer\r\nContent-Type: multipart/alternative;\r\n boundary=\"inner\"\r\n\r\n"
        "--inner\r\nContent-Type: text/plain\r\n\r\nPlain\r\n"
        "--inner\r\nContent-Type: text/html; charset=windows-1252\r\n"
        "Content-Transfer-Encoding: quoted-printable\r\n\r\n"
        "<!doctype html><head><style>hidden</style></head><H1>Caf=E9 &amp; tea</H1>"
        "<p>First<br>line</p><ul><li>One<li>Two</ul>"
        "<img src=3Dhttps://tracker.invalid/a><a href=3D'https://example.test/?q=3D1&amp;x=3D2'>Link</a>"
        "<script>invisible</script>\r\n--inner--\r\n"
        "--outer\r\nContent-Type: text/plain; name=attachment.txt\r\n\r\nattachment";
    solar_os_email_body_t body;
    assert(solar_os_email_mime_render(raw, sizeof(raw) - 1U, true, &body) == ESP_OK);
    assert(body.html && !body.partial && body.length == strlen(body.text));
    assert(strstr(body.text, "Café & tea\n\nFirst\nline") && strstr(body.text, "- One\n- Two"));
    assert(strstr(body.text, "Link <https://example.test/?q=1&x=2>"));
    assert(!strstr(body.text, "tracker") && !strstr(body.text, "invisible"));
    free(body.text);
    char base64[] = "Content-Transfer-Encoding: base64\r\n\r\nSGVsbG8NClRoZXJl";
    assert(solar_os_email_mime_render(base64, sizeof(base64) - 1U, false, &body) == ESP_OK);
    assert(!strcmp(body.text, "Hello\nThere"));
    free(body.text);
}

static void check_smtp(void)
{
    char status[96];
    assert(solar_os_email_configure_smtp("smtps://smtp.example.test", "smtp-user", "app-pass",
        "from@example.test") == ESP_OK);
    char from[48];
    assert(solar_os_email_smtp_status(NULL, 0, from, sizeof(from)) && !strcmp(from, "from@example.test"));
    assert(solar_os_email_send("foo@example.test\r\nX: y", "Subject", "text", status,
        sizeof(status), NULL, NULL) == ESP_ERR_INVALID_ARG && !smtp_connections);
    const char *recipients = "first@example.test, second@example.test";
    for (smtp_failure = 0U; smtp_failure < 4U; smtp_failure++) {
        const esp_err_t error = solar_os_email_send(recipients, "Café", ".hello\nworld", status,
            sizeof(status), NULL, NULL);
        switch (smtp_failure) {
        case 0:
            assert(error == ESP_OK && !strcmp(status, "Message submitted"));
            assert(strstr(sent, "To: <first@example.test>,\r\n <second@example.test>"));
            assert(strstr(sent, "Subject: =?UTF-8?B?Q2Fmw6k=?="));
            assert(strstr(sent, "\r\n\r\nLmhlbGxvDQp3b3JsZA==\r\n"));
            break;
        case 1: assert(error != ESP_OK && strstr(status, "(550)") && !sent_len); break;
        case 2: assert(error != ESP_OK && strstr(status, "Delivery unknown")); break;
        case 3: assert(error != ESP_OK && strstr(status, "(554)")); break;
        }
    }
    assert(smtp_connections == 4 && !tls_connections);
}

typedef struct {
    int listener;
    bool starttls;
} smtp_tcp_fixture_t;

static void *smtp_tcp_peer(void *user)
{
    smtp_tcp_fixture_t *fixture = user;
    int socket = accept(fixture->listener, NULL, NULL);
    assert(socket >= 0);
    static const char greeting[] = "220 test ready\r\n";
    assert(write(socket, greeting, sizeof(greeting) - 1U) == sizeof(greeting) - 1U);
    char line[64];
    size_t used = 0;
    while (used < sizeof(line)) {
        assert(read(socket, line + used, 1U) == 1);
        if (line[used++] == '\n') break;
    }
    assert(used == 20U && !memcmp(line, "EHLO solaros.local\r\n", used));
    const char *capabilities = fixture->starttls ? "250-test\r\n250 STARTTLS\r\n" :
                                                "250-test\r\n250 AUTH PLAIN\r\n";
    assert(write(socket, capabilities, strlen(capabilities)) == (ssize_t)strlen(capabilities));
    if (fixture->starttls) {
        used = 0;
        while (used < sizeof(line)) {
            assert(read(socket, line + used, 1U) == 1);
            if (line[used++] == '\n') break;
        }
        assert(used == 10U && !memcmp(line, "STARTTLS\r\n", used));
        static const char ready[] = "220 Start TLS\r\n";
        assert(write(socket, ready, sizeof(ready) - 1U) == sizeof(ready) - 1U);
    }
    assert(read(socket, line, sizeof(line)) == 0);
    close(socket);
    return NULL;
}

static void check_smtp_starttls(void)
{
    const int listener = socket(AF_INET, SOCK_STREAM, 0);
    assert(listener >= 0);
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    assert(bind(listener, (struct sockaddr *)&address, sizeof(address)) == 0);
    assert(listen(listener, 1) == 0);
    socklen_t size = sizeof(address);
    assert(getsockname(listener, (struct sockaddr *)&address, &size) == 0);
    char url[40];
    snprintf(url, sizeof(url), "smtp://127.0.0.1:%u", ntohs(address.sin_port));
    assert(solar_os_email_configure_smtp(url, "smtp-user", "app-pass", "from@example.test") == ESP_OK);
    smtp_failure = 0;
    for (unsigned pass = 0; pass < 2; pass++) {
        smtp_tcp_fixture_t fixture = {.listener = listener, .starttls = pass != 0};
        pthread_t peer;
        assert(!pthread_create(&peer, NULL, smtp_tcp_peer, &fixture));
        char status[96];
        const esp_err_t error = solar_os_email_send("first@example.test", "Subject", "Text",
            status, sizeof(status), NULL, NULL);
        assert((pass > 0 ? error == ESP_OK : error == ESP_ERR_NOT_SUPPORTED) && smtp_upgrades == pass);
        assert(!pthread_join(peer, NULL) && !tls_connections);
        assert(strstr(status, pass > 0 ? "Message submitted" : "STARTTLS failed"));
    }
    close(listener);
}

static void *check_status(void *arg)
{
    assert(arg == NULL);
    solar_os_email_status_t status;
    assert(!email->status(&status) && status.initialized && status.ring_in_psram);
    return NULL;
}
#endif

int main(void)
{
#if SOLAR_OS_PACKAGE_SERVICE_MAIL
    email = solar_os_native_email_get(solar_os_native_inbox_get_service, sizeof(*email));
    assert(email && !solar_os_native_inbox_get_service("email", 2, sizeof(*email)));
    solar_os_email_status_t status;
    assert(email->status(&status) == SOLAR_OS_NATIVE_ERROR_NO_MEMORY);
    fail_allocation = false;
    pthread_t readers[4];
    for (size_t i = 0; i < 4; ++i) assert(!pthread_create(&readers[i], NULL, check_status, NULL));
    for (size_t i = 0; i < 4; ++i) assert(!pthread_join(readers[i], NULL));
    assert(allocations == 2);

    assert(!email->configure("imaps://example.test", "user", "example-password", NULL));
    assert(!email->status(&status) && status.configured && !strcmp(status.mailbox, "INBOX"));
    assert(email->fetch(false, NULL, NULL) == SOLAR_OS_NATIVE_ERROR_INVALID_STATE);
    assert(!email->status(&status) && status.last_error == SOLAR_OS_NATIVE_ERROR_INVALID_STATE && !status.syncing);
    uint32_t first, second;
    assert(!email->store(1, "from", "first", "date", "preview", false, &first) && first);
    assert(!email->store(2, NULL, "second", NULL, NULL, true, &second) && second != first);
    assert(email->store(1, "from", "first", "date", "preview", false, NULL) == SOLAR_OS_NATIVE_ERROR_INVALID_STATE);
    assert(notifications == 2);
    size_t total;
    solar_os_email_message_t message;
    assert(email->snapshot(&message, 1, true, &total) == 1 && total == 2 && message.id == second && message.truncated);
    assert(!email->get(first, &message, true) && !message.unread && inbox_read && read_changes == 1);
    assert(!email->mark_read(first, false) && !inbox_read && read_changes == 2);

    fail_save = true;
    assert(email->configure("imaps://replacement.test", "changed", "changed", "Archive") == SOLAR_OS_NATIVE_ERROR_FAILED);
    assert(!email->status(&status) && !strcmp(status.url, "imaps://example.test") && status.count == 2);
    assert(email->forget() == SOLAR_OS_NATIVE_ERROR_FAILED);
    assert(!email->status(&status) && status.configured);
    fail_save = false;
    assert(!email->clear());
    assert(email->get(first, &message, false) == SOLAR_OS_NATIVE_ERROR_NOT_FOUND);
    wifi_connected = true;
    unsigned checks = 0;
    assert(email->fetch(false, cancel_fetch, &checks) == SOLAR_OS_NATIVE_ERROR_CANCELLED);
    assert(!email->status(&status) && status.last_error == SOLAR_OS_NATIVE_ERROR_CANCELLED &&
        !status.syncing && checks == 3 && !tls_connections);
    expected_search = "initial";
    assert(!email->fetch(false, NULL, NULL));
    assert(email->snapshot(&message, 1, false, &total) == 1 && total == 1);
    assert(message.uid == 3 && !strcmp(message.subject, "fetched") && !strcmp(message.preview, "Hello there"));
    check_mime();
    solar_os_email_body_t body;
    assert(solar_os_email_get_body(message.id, &body, NULL, NULL) == ESP_OK);
    assert(body.length > 4000 && !body.partial && strstr(body.text, "A003 OK message text"));
    assert(!strcmp(body.text + body.length - 4U, "tail"));
    free(body.text);
    check_smtp();
    check_smtp_starttls();
    uid_validity++;
    assert(solar_os_email_get_body(message.id, &body, NULL, NULL) == ESP_ERR_NOT_FOUND);
    uid_validity--;
    expected_search = "incremental";
    assert(!email->fetch(false, NULL, NULL) && !tls_connections && notifications == 3);
    uid_validity++;
    expected_search = "initial";
    assert(!email->fetch(true, NULL, NULL) && !tls_connections && notifications == 4);
    assert(!email->forget() && !email->status(&status) && !status.configured);
#else
    assert(!solar_os_native_email_get(solar_os_native_inbox_get_service, sizeof(solar_os_native_email_api_v1_t)));
#endif
    return 0;
}
