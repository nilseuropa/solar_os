#include "solar_os_sshd_job.h"

#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#include "solar_os.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "solar_os_identity.h"
#include "solar_os_jobs.h"
#include "solar_os_log.h"
#include "solar_os_memory.h"
#include "solar_os_port.h"
#include "solar_os_port_shell.h"
#include "solar_os_shell_io.h"
#include "solar_os_shutdown.h"
#include "solar_os_sshd.h"
#include "solar_os_storage.h"
#include "solar_os_task.h"
#include "solar_os_wifi.h"

#define SSHD_DEFAULT_PORT SOLAR_OS_SSHD_DEFAULT_PORT
#define SSHD_PORT_NAME "ssh0"
#define SSHD_LATENCY_OWNER "job:sshd"
#define SSHD_PASSWORD_MAX SOLAR_OS_SSHD_PASSWORD_MAX
#define SSHD_PEER_MAX SOLAR_OS_SSHD_PEER_MAX
#define SSHD_TASK_STACK 14336U
#define SSHD_TASK_PRIORITY (tskIDLE_PRIORITY + 2)
#define SSHD_STOP_WAIT_MS 2000U
#define SSHD_RECV_TIMEOUT_MS 100U
#define SSHD_DEFAULT_COLS 80U
#define SSHD_DEFAULT_ROWS 24U
#define SSHD_HOST_KEY_NAME ".ssh/ssh_host_ecdsa_key"
#define SSHD_AUTHORIZED_KEYS_NAME ".ssh/authorized_keys"

static const char *TAG = "solar_os_sshd";

typedef struct {
    solar_os_context_t shell_context;
    bool identity_auth;
    char password[SSHD_PASSWORD_MAX];
    char peer[SSHD_PEER_MAX];
    solar_os_sshd_session_t *session;
} sshd_payload_t;

typedef struct {
    bool running;
    bool stop_requested;
    bool port_registered;
    bool latency_lease;
    TaskHandle_t task;
    int listen_fd;
    int client_fd;
    uint16_t port;
    uint8_t session_id;
    uint32_t job_generation;
    sshd_payload_t *payload;
    uint16_t cols;
    uint16_t rows;
    uint32_t connection_count;
    esp_err_t last_error;
} sshd_job_state_t;

static sshd_job_state_t sshd_job = {
    .listen_fd = -1,
    .client_fd = -1,
    .last_error = ESP_OK,
};
static portMUX_TYPE sshd_lock = portMUX_INITIALIZER_UNLOCKED;
static StaticSemaphore_t sshd_mutex_storage;
static SemaphoreHandle_t sshd_mutex = NULL;

static bool sshd_should_stop(void)
{
    portENTER_CRITICAL(&sshd_lock);
    const bool stop = sshd_job.stop_requested;
    portEXIT_CRITICAL(&sshd_lock);
    return stop;
}

static void sshd_session_mark_closed(void)
{
    portENTER_CRITICAL(&sshd_lock);
    sshd_job.client_fd = -1;
    portEXIT_CRITICAL(&sshd_lock);
}

static int sshd_client_fd(void)
{
    portENTER_CRITICAL(&sshd_lock);
    const int fd = sshd_job.client_fd;
    portEXIT_CRITICAL(&sshd_lock);
    return fd;
}

/* ---- transport IO over the client socket ---- */

static int sshd_io_recv(void *user, uint8_t *data, size_t len, uint32_t timeout_ms)
{
    sshd_payload_t *payload = (sshd_payload_t *)user;
    (void)payload;
    const int fd = sshd_client_fd();
    if (fd < 0 || sshd_should_stop()) {
        return -2;
    }

    fd_set readfds;
    FD_ZERO(&readfds);
    FD_SET(fd, &readfds);
    struct timeval timeout = {
        .tv_sec = (time_t)(timeout_ms / 1000U),
        .tv_usec = (suseconds_t)((timeout_ms % 1000U) * 1000U),
    };
    const int ready = select(fd + 1, &readfds, NULL, NULL, &timeout);
    if (ready == 0) {
        return sshd_should_stop() ? -2 : -1;
    }
    if (ready < 0) {
        return errno == EINTR ? -1 : -2;
    }
    const ssize_t got = recv(fd, data, len, 0);
    if (got == 0) {
        sshd_session_mark_closed();
        return 0;
    }
    if (got < 0) {
        if (errno == EINTR || errno == EAGAIN) {
            return -1;
        }
        sshd_session_mark_closed();
        return -2;
    }
    return (int)got;
}

static int sshd_io_send(void *user, const uint8_t *data, size_t len)
{
    sshd_payload_t *payload = (sshd_payload_t *)user;
    (void)payload;
    const int fd = sshd_client_fd();
    if (fd < 0) {
        return -1;
    }
    size_t offset = 0;
    while (offset < len) {
        const ssize_t sent = send(fd, data + offset, len - offset, 0);
        if (sent > 0) {
            offset += (size_t)sent;
            continue;
        }
        if (sent < 0 && (errno == EINTR || errno == EAGAIN)) {
            continue;
        }
        sshd_session_mark_closed();
        return -1;
    }
    return 0;
}

/* ---- storage bridge (default storage paths) ---- */

static int sshd_store_path(const char *name, char *path, size_t path_len)
{
    return solar_os_storage_default_path(name, path, path_len) == ESP_OK ? 0 : -1;
}

static int sshd_store_read(void *user, const char *name, uint8_t *data,
                           size_t capacity, size_t *len)
{
    (void)user;
    if (len != NULL) {
        *len = 0;
    }
    char path[160];
    if (sshd_store_path(name, path, sizeof(path)) != 0) {
        return -1;
    }
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return -1;
    }
    const size_t got = fread(data, 1U, capacity, file);
    fclose(file);
    if (len != NULL) {
        *len = got;
    }
    return 0;
}

static int sshd_store_write(void *user, const char *name,
                            const uint8_t *data, size_t len)
{
    (void)user;
    char path[160];
    if (sshd_store_path(name, path, sizeof(path)) != 0) {
        return -1;
    }
    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        return -1;
    }
    const size_t put = fwrite(data, 1U, len, file);
    fclose(file);
    return put == len ? 0 : -1;
}

static int sshd_store_remove(void *user, const char *name)
{
    (void)user;
    char path[160];
    if (sshd_store_path(name, path, sizeof(path)) != 0) {
        return -1;
    }
    (void)unlink(path);
    return 0;
}

/* ---- auth, shell, and timing hooks ---- */

static bool sshd_password_verify(void *user, const char *password)
{
    sshd_payload_t *payload = (sshd_payload_t *)user;
    return payload->identity_auth && solar_os_identity_verify_password(password);
}

static solar_os_shell_terminal_profile_t sshd_terminal_profile(const char *term)
{
    if (strcmp(term, "dumb") == 0) {
        return SOLAR_OS_SHELL_TERMINAL_PROFILE_DUMB;
    }
    if (strcmp(term, "ansi") == 0) {
        return SOLAR_OS_SHELL_TERMINAL_PROFILE_ANSI;
    }
    return SOLAR_OS_SHELL_TERMINAL_PROFILE_VT100;
}

static bool sshd_shell_start(void *user, const char *term, uint16_t cols,
                             uint16_t rows, const char *command)
{
    sshd_payload_t *payload = (sshd_payload_t *)user;
    (void)command; /* The core submits it as shell input. */

    const solar_os_port_shell_options_t options = {
        .terminal_profile = sshd_terminal_profile(term),
        .cols = cols,
        .rows = rows,
    };
    uint8_t session_id = 0;
    const esp_err_t err =
        solar_os_port_shell_start_with_options(&payload->shell_context,
                                               SSHD_PORT_NAME,
                                               &options,
                                               false,
                                               &session_id);
    if (err != ESP_OK) {
        sshd_job.last_error = err;
        SOLAR_OS_LOGW(TAG, "shell start failed: %s", esp_err_to_name(err));
        return false;
    }
    portENTER_CRITICAL(&sshd_lock);
    sshd_job.session_id = session_id;
    sshd_job.cols = cols;
    sshd_job.rows = rows;
    portEXIT_CRITICAL(&sshd_lock);
    SOLAR_OS_LOGI(TAG,
                  "client %s attached as session %u (%s %ux%u)",
                  payload->peer,
                  (unsigned)session_id,
                  term,
                  (unsigned)cols,
                  (unsigned)rows);
    return true;
}

static void sshd_shell_dimensions(void *user, uint16_t cols, uint16_t rows)
{
    (void)user;
    portENTER_CRITICAL(&sshd_lock);
    sshd_job.cols = cols;
    sshd_job.rows = rows;
    const uint8_t session_id = sshd_job.session_id;
    portEXIT_CRITICAL(&sshd_lock);
    if (session_id != 0) {
        (void)solar_os_port_shell_set_dimensions(session_id, cols, rows);
    }
}

static void sshd_shell_stop(void *user)
{
    (void)user;
    uint8_t session_id = 0;
    portENTER_CRITICAL(&sshd_lock);
    session_id = sshd_job.session_id;
    portEXIT_CRITICAL(&sshd_lock);
    if (session_id != 0 && solar_os_port_shell_is_session_id(session_id)) {
        (void)solar_os_port_shell_stop(session_id, true);
        for (uint32_t i = 0;
             i < SSHD_STOP_WAIT_MS / 25U &&
             solar_os_port_shell_is_session_id(session_id);
             i++) {
            vTaskDelay(pdMS_TO_TICKS(25));
        }
    }
    portENTER_CRITICAL(&sshd_lock);
    sshd_job.session_id = 0;
    portEXIT_CRITICAL(&sshd_lock);
}

static void sshd_wait_ms(uint32_t ms)
{
    vTaskDelay(pdMS_TO_TICKS(ms));
}

static void *sshd_alloc(size_t size)
{
    return solar_os_memory_calloc(1U, size,
                                  SOLAR_OS_MEMORY_EXTERNAL_PREFERRED,
                                  "sshd.session");
}

static void sshd_free(void *ptr)
{
    solar_os_memory_free(ptr);
}

static void sshd_mutex_lock(void *user)
{
    (void)user;
    if (sshd_mutex != NULL) {
        xSemaphoreTake(sshd_mutex, portMAX_DELAY);
    }
}

static void sshd_mutex_unlock(void *user)
{
    (void)user;
    if (sshd_mutex != NULL) {
        xSemaphoreGive(sshd_mutex);
    }
}

/* ---- port driver for the attached shell ---- */

static esp_err_t sshd_port_read(void *user, uint8_t *data, size_t len,
                                uint32_t timeout_ms, size_t *read_len)
{
    solar_os_sshd_session_t *session = (solar_os_sshd_session_t *)user;
    return solar_os_sshd_port_read(session, data, len, timeout_ms, read_len);
}

static esp_err_t sshd_port_write(void *user, const uint8_t *data, size_t len,
                                 size_t *written)
{
    solar_os_sshd_session_t *session = (solar_os_sshd_session_t *)user;
    return solar_os_sshd_port_write(session, data, len, written);
}

static esp_err_t sshd_port_open(void *user)
{
    (void)user;
    return sshd_client_fd() >= 0 ? ESP_OK : ESP_ERR_INVALID_STATE;
}

static esp_err_t sshd_port_close(void *user)
{
    (void)user;
    const int fd = sshd_client_fd();
    if (fd >= 0) {
        (void)shutdown(fd, SHUT_RDWR);
    }
    return ESP_OK;
}

static bool sshd_register_port(solar_os_sshd_session_t *session)
{
    const solar_os_port_driver_t driver = {
        .name = SSHD_PORT_NAME,
        .label = "SSH client connection",
        .capabilities = SOLAR_OS_PORT_CAP_READ | SOLAR_OS_PORT_CAP_WRITE,
        .read = sshd_port_read,
        .write = sshd_port_write,
        .open = sshd_port_open,
        .close = sshd_port_close,
        .user = session,
    };
    const esp_err_t err = solar_os_port_register(&driver);
    if (err != ESP_OK) {
        sshd_job.last_error = err;
        SOLAR_OS_LOGW(TAG, "register %s failed: %s", SSHD_PORT_NAME,
                      esp_err_to_name(err));
        return false;
    }
    portENTER_CRITICAL(&sshd_lock);
    sshd_job.port_registered = true;
    portEXIT_CRITICAL(&sshd_lock);
    return true;
}

/* ---- per-connection lifecycle ---- */

static void sshd_cleanup_client(solar_os_sshd_session_t *session)
{
    uint8_t session_id = 0;
    bool port_registered = false;
    bool latency_lease = false;
    int fd = -1;

    portENTER_CRITICAL(&sshd_lock);
    session_id = sshd_job.session_id;
    fd = sshd_job.client_fd;
    port_registered = sshd_job.port_registered;
    latency_lease = sshd_job.latency_lease;
    portEXIT_CRITICAL(&sshd_lock);

    if (session_id != 0 && solar_os_port_shell_is_session_id(session_id)) {
        (void)solar_os_port_shell_stop(session_id, true);
        for (uint32_t i = 0;
             i < SSHD_STOP_WAIT_MS / 25U &&
             solar_os_port_shell_is_session_id(session_id);
             i++) {
            vTaskDelay(pdMS_TO_TICKS(25));
        }
    }
    if (port_registered) {
        const esp_err_t err = solar_os_port_unregister(SSHD_PORT_NAME);
        if (err != ESP_OK && err != ESP_ERR_NOT_FOUND) {
            sshd_job.last_error = err;
            SOLAR_OS_LOGW(TAG, "unregister %s failed: %s", SSHD_PORT_NAME,
                          esp_err_to_name(err));
        }
    }
    if (fd >= 0) {
        (void)shutdown(fd, SHUT_RDWR);
        close(fd);
    }

    portENTER_CRITICAL(&sshd_lock);
    sshd_job.client_fd = -1;
    sshd_job.port_registered = false;
    sshd_job.latency_lease = false;
    sshd_job.session_id = 0;
    sshd_job.payload->peer[0] = '\0';
    portEXIT_CRITICAL(&sshd_lock);
    if (latency_lease) {
        const esp_err_t err = solar_os_wifi_latency_release(SSHD_LATENCY_OWNER);
        if (err != ESP_OK) {
            sshd_job.last_error = err;
            SOLAR_OS_LOGW(TAG, "Wi-Fi latency release failed: %s",
                          esp_err_to_name(err));
        }
    }
    if (session != NULL) {
        solar_os_sshd_session_destroy(session);
    }
}

static void sshd_serve_client(int fd, const char *peer)
{
    sshd_payload_t *payload = sshd_job.payload;

    portENTER_CRITICAL(&sshd_lock);
    sshd_job.client_fd = fd;
    sshd_job.session_id = 0;
    sshd_job.cols = SSHD_DEFAULT_COLS;
    sshd_job.rows = SSHD_DEFAULT_ROWS;
    portEXIT_CRITICAL(&sshd_lock);
    strlcpy(payload->peer, peer, sizeof(payload->peer));

    const esp_err_t latency_err =
        solar_os_wifi_latency_acquire(SSHD_LATENCY_OWNER);
    if (latency_err == ESP_OK) {
        portENTER_CRITICAL(&sshd_lock);
        sshd_job.latency_lease = true;
        portEXIT_CRITICAL(&sshd_lock);
    } else {
        SOLAR_OS_LOGW(TAG, "Wi-Fi latency acquire failed: %s",
                      esp_err_to_name(latency_err));
    }
    sshd_job.connection_count++;

    solar_os_sshd_config_t config = {
        .io = {.recv = sshd_io_recv, .send = sshd_io_send, .user = payload},
        .store = {.read = sshd_store_read,
                  .write = sshd_store_write,
                  .remove = sshd_store_remove,
                  .user = NULL},
        .hooks = {.password_verify = sshd_password_verify,
                  .shell_start = sshd_shell_start,
                  .shell_dimensions = sshd_shell_dimensions,
                  .shell_stop = sshd_shell_stop},
        .hooks_user = payload,
        .auth_mode = payload->identity_auth ? SOLAR_OS_SSHD_AUTH_IDENTITY :
                                              SOLAR_OS_SSHD_AUTH_PASSWORD,
        .password = payload->password,
        .peer = "",
        .geometry = {.cols = SSHD_DEFAULT_COLS, .rows = SSHD_DEFAULT_ROWS},
        .host_key_name = SSHD_HOST_KEY_NAME,
        .authorized_keys_name = SSHD_AUTHORIZED_KEYS_NAME,
        .alloc = sshd_alloc,
        .free_fn = sshd_free,
        .lock = sshd_mutex_lock,
        .unlock = sshd_mutex_unlock,
        .lock_user = NULL,
        .wait_ms = sshd_wait_ms,
    };
    strlcpy(config.peer, peer, sizeof(config.peer));

    solar_os_sshd_session_t *session = NULL;
    if (solar_os_sshd_session_create(&config, &session) != ESP_OK) {
        SOLAR_OS_LOGW(TAG, "session allocation failed");
        sshd_cleanup_client(NULL);
        return;
    }
    if (solar_os_sshd_host_key_ensure(session) != ESP_OK) {
        SOLAR_OS_LOGW(TAG, "host key load failed");
        sshd_cleanup_client(session);
        return;
    }
    if (!sshd_register_port(session)) {
        sshd_cleanup_client(session);
        return;
    }

    const esp_err_t run_err = solar_os_sshd_session_run(session);
    if (run_err == ESP_OK) {
        SOLAR_OS_LOGI(TAG, "client %s disconnected", peer);
    } else {
        SOLAR_OS_LOGW(TAG, "client %s ended: %s", peer,
                      esp_err_to_name(run_err));
    }
    sshd_cleanup_client(session);
}

/* Accept one connection; returns false on listener failure. */
static bool sshd_accept_one(void)
{
    struct sockaddr_in addr;
    socklen_t addr_len = sizeof(addr);
    const int listen_fd = sshd_job.listen_fd;
    const int fd = accept(listen_fd, (struct sockaddr *)&addr, &addr_len);
    if (fd < 0) {
        return false;
    }
    if (sshd_client_fd() >= 0) {
        /* One client at a time; drop extras immediately. */
        close(fd);
        return true;
    }
    char peer[SSHD_PEER_MAX];
    snprintf(peer, sizeof(peer), "%s:%u",
             inet_ntoa(addr.sin_addr),
             (unsigned)ntohs(addr.sin_port));
    sshd_serve_client(fd, peer);
    return true;
}

static void sshd_job_task(void *arg)
{
    sshd_job_state_t *state = (sshd_job_state_t *)arg;

    SOLAR_OS_LOGI(TAG,
                  "started on port %u authentication=%s",
                  (unsigned)state->port,
                  state->payload->identity_auth ? "identity" : "password");

    while (!sshd_should_stop()) {
        if (!sshd_accept_one()) {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }

    int client_fd = -1;
    portENTER_CRITICAL(&sshd_lock);
    client_fd = state->client_fd;
    portEXIT_CRITICAL(&sshd_lock);
    if (client_fd >= 0) {
        (void)shutdown(client_fd, SHUT_RDWR);
    }
    /* Give the running session a moment to unwind. */
    for (uint32_t i = 0; i < SSHD_STOP_WAIT_MS / 25U; i++) {
        portENTER_CRITICAL(&sshd_lock);
        const bool busy = state->client_fd >= 0;
        portEXIT_CRITICAL(&sshd_lock);
        if (!busy) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(25));
    }

    int listen_fd = -1;
    portENTER_CRITICAL(&sshd_lock);
    listen_fd = state->listen_fd;
    state->listen_fd = -1;
    portEXIT_CRITICAL(&sshd_lock);
    if (listen_fd >= 0) {
        (void)shutdown(listen_fd, SHUT_RDWR);
        close(listen_fd);
    }

    SOLAR_OS_LOGI(TAG, "stopped: connections=%" PRIu32,
                  state->connection_count);

    const uint32_t generation = state->job_generation;
    const esp_err_t last_error = state->last_error;
    memset(state->payload->password, 0, sizeof(state->payload->password));
    solar_os_memory_free(state->payload);
    state->payload = NULL;
    portENTER_CRITICAL(&sshd_lock);
    state->running = false;
    state->stop_requested = false;
    state->task = NULL;
    portEXIT_CRITICAL(&sshd_lock);
    (void)solar_os_jobs_mark_stopped(solar_os_sshd_job.name,
                                     generation,
                                     last_error);
    solar_os_task_delete_external(NULL);
}

/* ---- argument parsing and job plumbing ---- */

static bool sshd_parse_port(const char *text, uint16_t *port)
{
    if (text == NULL || text[0] == '\0' || port == NULL) {
        return false;
    }
    uint32_t value = 0;
    for (const unsigned char *p = (const unsigned char *)text; *p != '\0'; p++) {
        if (!isdigit(*p)) {
            return false;
        }
        value = (value * 10U) + (uint32_t)(*p - '0');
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

static bool sshd_password_valid(const char *password)
{
    if (password == NULL ||
        password[0] == '\0' ||
        strlen(password) >= SSHD_PASSWORD_MAX) {
        return false;
    }
    for (const unsigned char *p = (const unsigned char *)password;
         *p != '\0';
         p++) {
        if (!isprint(*p)) {
            return false;
        }
    }
    return true;
}

static esp_err_t sshd_parse_args(int argc, char **argv, uint16_t *port,
                                 const char **password, bool *identity_auth)
{
    if (argc < 0 || argc > 4 || port == NULL || password == NULL ||
        identity_auth == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *password = NULL;
    *identity_auth = false;
    *port = SSHD_DEFAULT_PORT;
    bool port_seen = false;

    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--identity") == 0) {
            if (*identity_auth || *password != NULL) {
                return ESP_ERR_INVALID_ARG;
            }
            *identity_auth = true;
            continue;
        }
        if (strcmp(argv[i], "--password") == 0) {
            if (++i >= argc || *password != NULL || *identity_auth) {
                return ESP_ERR_INVALID_ARG;
            }
            *password = argv[i];
            continue;
        }
        if (port_seen || !sshd_parse_port(argv[i], port)) {
            return ESP_ERR_INVALID_ARG;
        }
        port_seen = true;
    }
    if (!*identity_auth && *password == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    return ESP_OK;
}

static esp_err_t sshd_open_listener(uint16_t port, int *listen_fd)
{
    if (listen_fd == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *listen_fd = -1;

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
    addr.sin_port = htons(port);
    if (bind(fd, (const struct sockaddr *)&addr, sizeof(addr)) != 0 ||
        listen(fd, 1) != 0) {
        close(fd);
        return ESP_FAIL;
    }
    *listen_fd = fd;
    return ESP_OK;
}

static esp_err_t sshd_job_start(solar_os_context_t *ctx, int argc, char **argv)
{
    uint16_t port = SSHD_DEFAULT_PORT;
    const char *password = NULL;
    bool identity_auth = false;
    esp_err_t err = sshd_parse_args(argc, argv, &port, &password,
                                    &identity_auth);
    if (err != ESP_OK || ctx == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    portENTER_CRITICAL(&sshd_lock);
    const bool busy = sshd_job.running || sshd_job.task != NULL;
    portEXIT_CRITICAL(&sshd_lock);
    if (busy) {
        return ESP_ERR_INVALID_STATE;
    }

    if (identity_auth) {
        bool configured;
        err = solar_os_identity_password_status(&configured);
        if (err != ESP_OK) {
            return err;
        }
        if (!configured) {
            SOLAR_OS_LOGW(TAG, "set identity password before using --identity");
            return ESP_ERR_INVALID_STATE;
        }
    }
    if (!solar_os_storage_is_mounted()) {
        SOLAR_OS_LOGW(TAG, "default storage is not mounted");
        return ESP_ERR_INVALID_STATE;
    }

    int listen_fd = -1;
    err = sshd_open_listener(port, &listen_fd);
    if (err != ESP_OK) {
        return err;
    }

    uint32_t generation = 0;
    err = solar_os_jobs_get_generation(solar_os_sshd_job.name, &generation);
    if (err != ESP_OK) {
        close(listen_fd);
        return err;
    }

    sshd_payload_t *payload = solar_os_memory_calloc(
        1U, sizeof(*payload), SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "sshd.payload");
    if (payload == NULL) {
        close(listen_fd);
        return ESP_ERR_NO_MEM;
    }
    solar_os_context_init(&payload->shell_context,
                          solar_os_context_terminal(ctx),
                          solar_os_context_gfx(ctx));
    solar_os_context_copy_session_handlers(&payload->shell_context, ctx);
    payload->identity_auth = identity_auth;
    payload->password[0] = '\0';
    if (password != NULL) {
        strlcpy(payload->password, password, sizeof(payload->password));
    }

    if (sshd_mutex == NULL) {
        sshd_mutex = xSemaphoreCreateMutexStatic(&sshd_mutex_storage);
    }

    portENTER_CRITICAL(&sshd_lock);
    sshd_job.running = true;
    sshd_job.stop_requested = false;
    sshd_job.port_registered = false;
    sshd_job.latency_lease = false;
    sshd_job.listen_fd = listen_fd;
    sshd_job.client_fd = -1;
    sshd_job.port = port;
    sshd_job.session_id = 0;
    sshd_job.job_generation = generation;
    sshd_job.cols = SSHD_DEFAULT_COLS;
    sshd_job.rows = SSHD_DEFAULT_ROWS;
    sshd_job.connection_count = 0;
    sshd_job.last_error = ESP_OK;
    portEXIT_CRITICAL(&sshd_lock);

    TaskHandle_t task = NULL;
    /* The daemon worker performs PSA crypto and socket IO only; its stack is
     * PSRAM-safe (no flash, NVS, filesystem, DMA, or cache-disabled work). */
    if (solar_os_task_create_pinned_external(sshd_job_task,
                                             "sshd_job",
                                             SSHD_TASK_STACK,
                                             &sshd_job,
                                             SSHD_TASK_PRIORITY,
                                             &task,
                                             tskNO_AFFINITY,
                                             SOLAR_OS_TASK_ROLE_BACKGROUND) != pdPASS) {
        close(listen_fd);
        portENTER_CRITICAL(&sshd_lock);
        sshd_job.running = false;
        sshd_job.listen_fd = -1;
        memset(payload->password, 0, sizeof(payload->password));
        portEXIT_CRITICAL(&sshd_lock);
        solar_os_memory_free(payload);
        return ESP_ERR_NO_MEM;
    }
    portENTER_CRITICAL(&sshd_lock);
    sshd_job.task = task;
    portEXIT_CRITICAL(&sshd_lock);

    char resource[16];
    snprintf(resource, sizeof(resource), "tcp:%u", (unsigned)port);
    (void)solar_os_jobs_note_resource(solar_os_sshd_job.name,
                                      SOLAR_OS_JOB_RESOURCE_NET,
                                      resource,
                                      "listen");
    return ESP_OK;
}

static void sshd_job_stop(solar_os_context_t *ctx)
{
    (void)ctx;

    int listen_fd = -1;
    int client_fd = -1;
    portENTER_CRITICAL(&sshd_lock);
    if (!sshd_job.running && sshd_job.task == NULL) {
        portEXIT_CRITICAL(&sshd_lock);
        return;
    }
    sshd_job.stop_requested = true;
    listen_fd = sshd_job.listen_fd;
    client_fd = sshd_job.client_fd;
    portEXIT_CRITICAL(&sshd_lock);

    if (listen_fd >= 0) {
        (void)shutdown(listen_fd, SHUT_RDWR);
    }
    if (client_fd >= 0) {
        (void)shutdown(client_fd, SHUT_RDWR);
    }

    for (uint32_t i = 0; i < SSHD_STOP_WAIT_MS / 25U; i++) {
        TaskHandle_t task = NULL;
        portENTER_CRITICAL(&sshd_lock);
        task = sshd_job.task;
        portEXIT_CRITICAL(&sshd_lock);
        if (task == NULL) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(25));
    }
    TaskHandle_t task = NULL;
    portENTER_CRITICAL(&sshd_lock);
    task = sshd_job.task;
    portEXIT_CRITICAL(&sshd_lock);
    if (task != NULL) {
        solar_os_shutdown_note_failure(ESP_ERR_TIMEOUT);
    }
}

static void sshd_job_detail(solar_os_context_t *ctx)
{
    solar_os_shell_io_t *io = ctx != NULL ? solar_os_context_shell_io(ctx) : NULL;
    if (io == NULL) {
        return;
    }
    portENTER_CRITICAL(&sshd_lock);
    const uint16_t port = sshd_job.port;
    const uint32_t connections = sshd_job.connection_count;
    const bool connected = sshd_job.client_fd >= 0;
    portEXIT_CRITICAL(&sshd_lock);
    solar_os_shell_io_printf(io,
                             "  port: %u\n",
                             (unsigned)port);
    solar_os_shell_io_printf(io,
                             "  connections: %" PRIu32 "\n",
                             connections);
    solar_os_shell_io_printf(io,
                             "  client: %s\n",
                             connected ? "attached" : "none");
}

const solar_os_job_t solar_os_sshd_job = {
    .name = "sshd",
    .summary = "remote SSH shell server",
    .start = sshd_job_start,
    .stop = sshd_job_stop,
    .event = NULL,
    .detail = sshd_job_detail,
    .worker_stack_bytes = SSHD_TASK_STACK,
    .worker_stack_external = true,
    .secret_options = "--password",
};
