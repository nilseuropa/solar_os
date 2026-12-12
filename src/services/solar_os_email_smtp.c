#include "solar_os_email_sync_internal.h"
#include "solar_os_email_mime.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include "esp_timer.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "solar_os_tls.h"
#include "solar_os_network.h"

#define SMTP_TIMEOUT_MS 15000U
#define SMTP_RECIPIENTS_MAX 8U
#define SMTP_RECIPIENT_LIST_MAX 512U
#define SMTP_LINE_MAX 512U
#define SMTP_AUTH_PLAIN 1U
#define SMTP_AUTH_LOGIN 2U

typedef struct {
    solar_os_tls_connection_t *tls;
    int fd;
    bool (*cancel)(void *);
    void *user;
    char input[SMTP_LINE_MAX];
    size_t pos;
    size_t length;
    unsigned reply;
    unsigned auth;
    bool starttls;
} smtp_connection_t;

static uint32_t smtp_remaining(int64_t deadline)
{
    const int64_t remaining = deadline - esp_timer_get_time();
    return remaining > 0 ? (uint32_t)((remaining + 999) / 1000) : 0;
}

static bool smtp_cancelled(smtp_connection_t *smtp)
{
    return smtp->cancel && smtp->cancel(smtp->user);
}

static esp_err_t smtp_poll(smtp_connection_t *smtp, int fd, bool write, int64_t deadline)
{
    while (!smtp_cancelled(smtp)) {
        uint32_t remaining = smtp_remaining(deadline);
        if (!remaining) return ESP_ERR_TIMEOUT;
        if (remaining > 50U) remaining = 50U;
        struct timeval wait = {.tv_usec = (long)remaining * 1000L};
        fd_set ready;
        FD_ZERO(&ready);
        FD_SET(fd, &ready);
        const int result = select(fd + 1, write ? NULL : &ready, write ? &ready : NULL, NULL, &wait);
        if (result > 0) return ESP_OK;
        if (result < 0 && errno != EINTR) return ESP_FAIL;
    }
    return ESP_ERR_INVALID_STATE;
}

static esp_err_t smtp_open_tcp(smtp_connection_t *smtp, const solar_os_email_endpoint_t *endpoint)
{
    struct addrinfo hints = {.ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM};
    struct addrinfo *addresses = NULL;
    char port[6];
    snprintf(port, sizeof(port), "%u", (unsigned)endpoint->port);
    if (smtp_cancelled(smtp)) return ESP_ERR_INVALID_STATE;
    if (getaddrinfo(endpoint->host, port, &hints, &addresses)) return ESP_ERR_NOT_FOUND;
    const int64_t deadline = esp_timer_get_time() + SMTP_TIMEOUT_MS * 1000LL;
    esp_err_t error = ESP_FAIL;
    for (struct addrinfo *addr = addresses; addr && !smtp_cancelled(smtp); addr = addr->ai_next) {
        const int fd = socket(addr->ai_family, addr->ai_socktype, addr->ai_protocol);
        if (fd < 0) continue;
        if (fcntl(fd, F_SETFL, O_NONBLOCK) < 0) {
            close(fd);
            continue;
        }
        if (connect(fd, addr->ai_addr, addr->ai_addrlen) == 0) {
            error = ESP_OK;
        } else if (errno == EINPROGRESS || errno == EWOULDBLOCK) {
            error = smtp_poll(smtp, fd, true, deadline);
            if (error == ESP_OK) {
                int socket_error;
                socklen_t length = sizeof(socket_error);
                if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &socket_error, &length) || socket_error) error = ESP_FAIL;
            }
        }
        if (error == ESP_OK) {
            smtp->fd = fd;
            break;
        }
        close(fd);
        if (!smtp_remaining(deadline)) break;
    }
    freeaddrinfo(addresses);
    return smtp_cancelled(smtp) ? ESP_ERR_INVALID_STATE : error;
}

static esp_err_t smtp_io(smtp_connection_t *smtp, void *buffer, size_t length, bool write,
                          int64_t deadline, size_t *transferred)
{
    const uint32_t remaining = smtp_remaining(deadline);
    if (!remaining) return ESP_ERR_TIMEOUT;
    if (smtp->tls) {
        return write ?
            solar_os_tls_write(smtp->tls, buffer, length, remaining, smtp->cancel, smtp->user, transferred) :
            solar_os_tls_read(smtp->tls, buffer, length, remaining, smtp->cancel, smtp->user, transferred);
    }
    for (;;) {
        const esp_err_t error = smtp_poll(smtp, smtp->fd, write, deadline);
        if (error != ESP_OK) return error;
        const ssize_t count = write ? send(smtp->fd, buffer, length, 0) : recv(smtp->fd, buffer, length, 0);
        if (count >= 0) {
            *transferred = (size_t)count;
            return ESP_OK;
        }
        if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) return ESP_FAIL;
    }
}

static esp_err_t smtp_write(smtp_connection_t *smtp, const char *text, size_t length)
{
    const int64_t deadline = esp_timer_get_time() + SMTP_TIMEOUT_MS * 1000LL;
    while (length) {
        size_t count;
        const esp_err_t error = smtp_io(smtp, (void *)text, length, true, deadline, &count);
        if (error != ESP_OK) return error;
        if (!count) return ESP_ERR_INVALID_RESPONSE;
        text += count;
        length -= count;
    }
    return ESP_OK;
}

static esp_err_t smtp_line(smtp_connection_t *smtp, char line[SMTP_LINE_MAX + 1U], int64_t deadline)
{
    size_t used = 0;
    while (used < SMTP_LINE_MAX) {
        if (smtp->pos == smtp->length) {
            const esp_err_t error = smtp_io(smtp, smtp->input, sizeof(smtp->input), false,
                                            deadline, &smtp->length);
            if (error != ESP_OK) return error;
            if (!smtp->length) return ESP_ERR_INVALID_RESPONSE;
            smtp->pos = 0;
        }
        const char ch = smtp->input[smtp->pos++];
        line[used++] = ch;
        if (ch == '\n') {
            if (used < 2U || line[used - 2U] != '\r') return ESP_ERR_INVALID_RESPONSE;
            line[used - 2U] = '\0';
            return ESP_OK;
        }
    }
    return ESP_ERR_INVALID_SIZE;
}

static void smtp_capability(smtp_connection_t *smtp, const char *line)
{
    if (!strcasecmp(line, "STARTTLS")) smtp->starttls = true;
    if (strncasecmp(line, "AUTH ", 5U) && strncasecmp(line, "AUTH=", 5U)) return;
    for (const char *p = line + 5U; *p;) {
        while (*p == ' ') p++;
        const size_t length = strcspn(p, " ");
        if (length == 5U && !strncasecmp(p, "PLAIN", length)) smtp->auth |= SMTP_AUTH_PLAIN;
        if (length == 5U && !strncasecmp(p, "LOGIN", length)) smtp->auth |= SMTP_AUTH_LOGIN;
        p += length;
    }
}

static esp_err_t smtp_reply(smtp_connection_t *smtp, unsigned expected, bool capabilities)
{
    const int64_t deadline = esp_timer_get_time() + SMTP_TIMEOUT_MS * 1000LL;
    smtp->reply = 0;
    for (size_t i = 0; i < 64U; i++) {
        char line[SMTP_LINE_MAX + 1U];
        const esp_err_t error = smtp_line(smtp, line, deadline);
        if (error != ESP_OK) return error;
        if (strlen(line) < 3U || line[0] < '2' || line[0] > '5' ||
            line[1] < '0' || line[1] > '9' || line[2] < '0' || line[2] > '9' ||
            (line[3] && line[3] != '-' && line[3] != ' ')) return ESP_ERR_INVALID_RESPONSE;
        const unsigned code = (unsigned)(line[0] - '0') * 100U +
                              (unsigned)(line[1] - '0') * 10U + (unsigned)(line[2] - '0');
        if (smtp->reply && smtp->reply != code) return ESP_ERR_INVALID_RESPONSE;
        smtp->reply = code;
        if (capabilities && code == 250U && line[3]) smtp_capability(smtp, line + 4U);
        if (line[3] != '-') {
            return code == expected || (expected == 251U && (code == 250U || code == 252U)) ?
                   ESP_OK : ESP_FAIL;
        }
    }
    return ESP_ERR_INVALID_RESPONSE;
}

static esp_err_t smtp_command(smtp_connection_t *smtp, const char *command, unsigned expected)
{
    smtp->reply = 0;
    const esp_err_t error = smtp_write(smtp, command, strlen(command));
    return error == ESP_OK ? smtp_reply(smtp, expected, false) : error;
}

static esp_err_t smtp_ehlo(smtp_connection_t *smtp)
{
    smtp->auth = 0;
    smtp->starttls = false;
    smtp->reply = 0;
    static const char ehlo[] = "EHLO solaros.local\r\n";
    const esp_err_t error = smtp_write(smtp, ehlo, sizeof(ehlo) - 1U);
    return error == ESP_OK ? smtp_reply(smtp, 250U, true) : error;
}

static esp_err_t smtp_auth(smtp_connection_t *smtp, const solar_os_email_smtp_account_t *account)
{
    smtp->reply = 0;
    char credentials[SOLAR_OS_EMAIL_USER_MAX + SOLAR_OS_EMAIL_PASSWORD_MAX + 1U] = {0};
    char line[4U * ((sizeof(credentials) + 2U) / 3U) + 16U] = {0};
    const size_t user_len = strlen(account->user);
    const size_t password_len = strlen(account->password);
    esp_err_t error = ESP_ERR_NOT_SUPPORTED;
    if (smtp->auth & SMTP_AUTH_PLAIN) {
        memcpy(credentials + 1U, account->user, user_len);
        memcpy(credentials + user_len + 2U, account->password, password_len);
        memcpy(line, "AUTH PLAIN ", 11U);
        const size_t length = solar_os_email_base64(credentials, user_len + password_len + 2U, line + 11U);
        memcpy(line + 11U + length, "\r\n", 3U);
        error = smtp_command(smtp, line, 235U);
    } else if (smtp->auth & SMTP_AUTH_LOGIN) {
        error = smtp_command(smtp, "AUTH LOGIN\r\n", 334U);
        if (error == ESP_OK) {
            const size_t length = solar_os_email_base64(account->user, user_len, line);
            memcpy(line + length, "\r\n", 3U);
            error = smtp_command(smtp, line, 334U);
        }
        if (error == ESP_OK) {
            const size_t length = solar_os_email_base64(account->password, password_len, line);
            memcpy(line + length, "\r\n", 3U);
            error = smtp_command(smtp, line, 235U);
        }
    }
    explicit_bzero(credentials, sizeof(credentials));
    explicit_bzero(line, sizeof(line));
    return error;
}

static size_t smtp_recipients(char *list, char *out[SMTP_RECIPIENTS_MAX])
{
    size_t count = 0;
    char *next = list;
    while (next) {
        char *address = strsep(&next, ",");
        while (*address == ' ') address++;
        size_t length = strlen(address);
        while (length && address[length - 1U] == ' ') address[--length] = '\0';
        if (count == SMTP_RECIPIENTS_MAX || !solar_os_email_address_valid(address)) return 0;
        out[count++] = address;
    }
    return count;
}

static esp_err_t smtp_headers(smtp_connection_t *smtp, const solar_os_email_smtp_account_t *account,
    char *const *to, size_t count, const char *subject)
{
    char line[SMTP_LINE_MAX];
    char date[64];
    time_t now = time(NULL);
    struct tm utc;
    if (!gmtime_r(&now, &utc) || !strftime(date, sizeof(date), "%a, %d %b %Y %H:%M:%S +0000", &utc))
        return ESP_ERR_INVALID_STATE;
    snprintf(line, sizeof(line), "Date: %s\r\nFrom: <%s>\r\n", date, account->from);
    esp_err_t error = smtp_write(smtp, line, strlen(line));
    for (size_t i = 0; i < count && error == ESP_OK; i++) {
        snprintf(line, sizeof(line), "%s<%s>%s\r\n", i ? " " : "To: ", to[i], i + 1U < count ? "," : "");
        error = smtp_write(smtp, line, strlen(line));
    }
    if (error == ESP_OK) error = smtp_write(smtp, "Subject:", 8U);
    const size_t subject_len = strlen(subject);
    for (size_t offset = 0; offset < subject_len && error == ESP_OK;) {
        size_t length = subject_len - offset;
        if (length > 42U) {
            length = 42U;
            while (((unsigned char)subject[offset + length] & 0xc0U) == 0x80U && length) length--;
            if (!length) return ESP_ERR_INVALID_ARG;
        }
        const char *prefix = " =?UTF-8?B?";
        const size_t prefix_len = strlen(prefix);
        memcpy(line, prefix, prefix_len);
        const size_t encoded = solar_os_email_base64(subject + offset, length, line + prefix_len);
        memcpy(line + prefix_len + encoded, "?=\r\n", 4U);
        error = smtp_write(smtp, line, prefix_len + encoded + 4U);
        offset += length;
    }
    if (error == ESP_OK && !subject_len) error = smtp_write(smtp, "\r\n", 2U);
    static const char mime[] = "MIME-Version: 1.0\r\nContent-Type: text/plain; charset=UTF-8\r\n"
                               "Content-Transfer-Encoding: base64\r\n\r\n";
    return error == ESP_OK ? smtp_write(smtp, mime, sizeof(mime) - 1U) : error;
}

static esp_err_t smtp_body(smtp_connection_t *smtp, const char *body)
{
    char plain[57];
    char output[78U * 12U + 1U];
    size_t used = 0;
    bool lf_pending = false;
    for (const char *p = body; *p || lf_pending;) {
        size_t length = 0;
        while (length < sizeof(plain) && (*p || lf_pending)) {
            if (lf_pending) {
                plain[length++] = '\n';
                lf_pending = false;
            } else if (*p == '\r' || *p == '\n') {
                if (*p++ == '\r' && *p == '\n') p++;
                plain[length++] = '\r';
                lf_pending = true;
            } else {
                plain[length++] = *p++;
            }
        }
        used += solar_os_email_base64(plain, length, output + used);
        memcpy(output + used, "\r\n", 2U);
        used += 2U;
        if (used + 78U >= sizeof(output) || (!*p && !lf_pending)) {
            const esp_err_t error = smtp_write(smtp, output, used);
            if (error != ESP_OK) return error;
            used = 0;
        }
    }
    return ESP_OK;
}

esp_err_t solar_os_email_send(const char *to, const char *subject, const char *body,
    char *status, size_t status_len, bool (*cancel)(void *), void *user)
{
    char list[SMTP_RECIPIENT_LIST_MAX];
    char *recipients[SMTP_RECIPIENTS_MAX];
    if (!to || !subject || !body || strlcpy(list, to, sizeof(list)) >= sizeof(list) ||
        strnlen(subject, SOLAR_OS_EMAIL_SUBJECT_MAX) >= SOLAR_OS_EMAIL_SUBJECT_MAX ||
        strnlen(body, SOLAR_OS_EMAIL_DRAFT_MAX) >= SOLAR_OS_EMAIL_DRAFT_MAX ||
        strchr(subject, '\r') || strchr(subject, '\n')) return ESP_ERR_INVALID_ARG;
    const size_t count = smtp_recipients(list, recipients);
    if (!count) {
        strlcpy(status, "Enter valid email addresses", status_len);
        return ESP_ERR_INVALID_ARG;
    }

    solar_os_email_smtp_account_t account = {0};
    esp_err_t error = solar_os_email_smtp_account(&account);
    if (error != ESP_OK) {
        strlcpy(status, "Use email configure smtp", status_len);
        return error;
    }
    smtp_connection_t smtp = {.fd = -1, .cancel = cancel, .user = user};
    const bool upgrade = !strncmp(account.url, "smtp://", 7U);
    solar_os_email_endpoint_t endpoint;
    const bool network_ready = solar_os_network_path_get_preferred(NULL);
    const char *stage = network_ready ? "SMTP connection failed" : "Network is not connected";
    bool awaiting_delivery = false;
    error = !network_ready ? ESP_ERR_INVALID_STATE :
        solar_os_email_parse_endpoint(account.url, upgrade ? "smtp://" : "smtps://",
                                      upgrade ? 587U : 465U, &endpoint);
    if (error == ESP_OK) {
        error = upgrade ? smtp_open_tcp(&smtp, &endpoint) :
            solar_os_tls_connect(endpoint.host, endpoint.port, SMTP_TIMEOUT_MS, cancel, user, &smtp.tls);
    }
    if (error == ESP_OK) error = smtp_reply(&smtp, 220U, false);
    if (error == ESP_OK) error = smtp_ehlo(&smtp);
    if (error == ESP_OK && upgrade) {
        stage = "STARTTLS failed";
        if (!smtp.starttls) error = ESP_ERR_NOT_SUPPORTED;
        if (error == ESP_OK) error = smtp_command(&smtp, "STARTTLS\r\n", 220U);
        if (error == ESP_OK && smtp.pos != smtp.length) error = ESP_ERR_INVALID_RESPONSE;
        if (error == ESP_OK) {
            const int fd = smtp.fd;
            smtp.fd = -1;
            smtp.reply = 0;
            error = solar_os_tls_upgrade_socket(fd, endpoint.host, SMTP_TIMEOUT_MS, cancel, user, &smtp.tls);
        }
        if (error == ESP_OK) error = smtp_ehlo(&smtp);
    }
    if (error == ESP_OK) {
        stage = "SMTP authentication failed";
        error = smtp_auth(&smtp, &account);
    }
    char line[SMTP_LINE_MAX];
    if (error == ESP_OK) {
        stage = "SMTP sender rejected";
        snprintf(line, sizeof(line), "MAIL FROM:<%s>\r\n", account.from);
        error = smtp_command(&smtp, line, 250U);
    }
    for (size_t i = 0; i < count && error == ESP_OK; i++) {
        stage = "SMTP recipient rejected";
        snprintf(line, sizeof(line), "RCPT TO:<%s>\r\n", recipients[i]);
        error = smtp_command(&smtp, line, 251U);
    }
    if (error == ESP_OK) {
        stage = "SMTP message rejected";
        error = smtp_command(&smtp, "DATA\r\n", 354U);
    }
    if (error == ESP_OK) {
        stage = "SMTP message transfer failed";
        smtp.reply = 0;
        error = smtp_headers(&smtp, &account, recipients, count, subject);
    }
    if (error == ESP_OK) error = smtp_body(&smtp, body);
    if (error == ESP_OK) {
        stage = "SMTP message rejected";
        awaiting_delivery = true;
        error = smtp_command(&smtp, ".\r\n", 250U);
    }
    if (error == ESP_OK) {
        strlcpy(status, "Message submitted", status_len);
        (void)smtp_write(&smtp, "QUIT\r\n", 6U);
    } else if (awaiting_delivery && !(error == ESP_FAIL && smtp.reply >= 400U)) {
        strlcpy(status, "Delivery unknown. Check before retrying", status_len);
    } else if (smtp.reply >= 400U) {
        snprintf(status, status_len, "%s (%u)", stage, smtp.reply);
    } else {
        strlcpy(status, stage, status_len);
    }
    if (smtp.tls) solar_os_tls_close(smtp.tls);
    if (smtp.fd >= 0) close(smtp.fd);
    explicit_bzero(&account, sizeof(account));
    return error;
}
