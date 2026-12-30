/* End-to-end interop test: run the SolarOS sshd transport core in a thread
 * on a loopback port and drive it with the real OpenSSH client. Covers the
 * version exchange, curve25519-sha256 KEX, ecdsa-sha2-nistp256 host key,
 * aes128-gcm@openssh.com, publickey authentication, exec with pty-req, exit
 * status, client-initiated rekeying, and an unauthorized-key rejection. */

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include "compat.h"
#include "esp_err.h"
#include "solar_os_sshd.h"

#if !defined(__APPLE__)
size_t strlcpy(char *dst, const char *src, size_t size)
{
    const size_t len = strlen(src);
    if (len < size) {
        memcpy(dst, src, len + 1U);
    } else if (size > 0) {
        memcpy(dst, src, size - 1U);
        dst[size - 1U] = '\0';
    }
    return len;
}
#endif

static int failures = 0;

#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
            fflush(stdout);                                               \
            failures++;                                                   \
        }                                                                 \
    } while (0)

const char *esp_err_to_name(esp_err_t err)
{
    (void)err;
    return "error";
}

#define TEST_USER "solaros"
#define EXEC_EXPECTED "solaros-ssh-exec-ok\n"
#define EXEC_COMMAND "echo solaros-ssh-exec-ok"
#define REKEY_COMMAND "cat > /dev/null"
#define REKEY_PAYLOAD_BLOCKS 8U

/* ---- storage double backed by a temp dir ---- */

static char store_dir[256];

static int store_path(const char *name, char *path, size_t cap)
{
    return snprintf(path, cap, "%s/%s", store_dir, name) > 0 ? 0 : -1;
}

static int store_read(void *user, const char *name, uint8_t *data,
                      size_t capacity, size_t *len)
{
    (void)user;
    char path[512];
    if (store_path(name, path, sizeof(path)) != 0) {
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

static int store_write(void *user, const char *name, const uint8_t *data,
                       size_t len)
{
    (void)user;
    char path[512];
    if (store_path(name, path, sizeof(path)) != 0) {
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

static int store_remove(void *user, const char *name)
{
    (void)user;
    char path[512];
    if (store_path(name, path, sizeof(path)) != 0) {
        return -1;
    }
    (void)unlink(path);
    return 0;
}

/* ---- IO double over a TCP socket ---- */

static int io_recv(void *user, uint8_t *data, size_t len, uint32_t timeout_ms)
{
    const int fd = (int)(intptr_t)user;
    struct timeval tv = {.tv_sec = timeout_ms / 1000U,
                         .tv_usec = (suseconds_t)((timeout_ms % 1000U) * 1000U)};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    const ssize_t got = recv(fd, data, len, 0);
    if (got == 0) {
        return 0;
    }
    if (got < 0) {
        return (errno == EAGAIN || errno == EWOULDBLOCK) ? -1 : -2;
    }
    return (int)got;
}

static int io_send(void *user, const uint8_t *data, size_t len)
{
    const int fd = (int)(intptr_t)user;
    size_t offset = 0;
    while (offset < len) {
        const ssize_t sent = send(fd, data + offset, len - offset, 0);
        if (sent < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        offset += (size_t)sent;
    }
    return 0;
}

/* ---- shell double ---- */

typedef struct {
    pthread_mutex_t mutex;
    char exec_command[256];
    bool shell_started;
    bool shell_stopped;
    uint16_t cols;
    uint16_t rows;
} shell_double_t;

static shell_double_t shell_double = {
    .mutex = PTHREAD_MUTEX_INITIALIZER,
};

static bool double_shell_start(void *user, const char *term, uint16_t cols,
                               uint16_t rows, const char *command)
{
    (void)user;
    (void)term;
    pthread_mutex_lock(&shell_double.mutex);
    shell_double.cols = cols;
    shell_double.rows = rows;
    if (command != NULL) {
        strlcpy(shell_double.exec_command, command,
                sizeof(shell_double.exec_command));
        shell_double.shell_started = true;
    }
    pthread_mutex_unlock(&shell_double.mutex);
    return command != NULL;
}

static void double_shell_dimensions(void *user, uint16_t cols, uint16_t rows)
{
    (void)user;
    pthread_mutex_lock(&shell_double.mutex);
    shell_double.cols = cols;
    shell_double.rows = rows;
    pthread_mutex_unlock(&shell_double.mutex);
}

static void double_shell_stop(void *user)
{
    (void)user;
    pthread_mutex_lock(&shell_double.mutex);
    shell_double.shell_stopped = true;
    pthread_mutex_unlock(&shell_double.mutex);
}

/* Shell worker double: consumes the injected command, answers with the
 * marker, drains input until the client goes quiet or the channel closes,
 * then exits the session so the server sends exit-status and close. */
static void *shell_double_thread(void *arg)
{
    solar_os_sshd_session_t *session = (solar_os_sshd_session_t *)arg;
    uint8_t chunk[256];
    bool command_seen = false;

    while (!command_seen) {
        size_t got = 0;
        const esp_err_t err = solar_os_sshd_port_read(session, chunk,
                                                      sizeof(chunk),
                                                      200U, &got);
        if (err == ESP_FAIL) {
            return NULL;
        }
        pthread_mutex_lock(&shell_double.mutex);
        const bool running = shell_double.shell_started;
        pthread_mutex_unlock(&shell_double.mutex);
        if (running && got > 0) {
            for (size_t i = 0; i < got; i++) {
                if (chunk[i] == '\r' || chunk[i] == '\n') {
                    command_seen = true;
                    break;
                }
            }
        }
    }

    const char *marker = EXEC_EXPECTED;
    size_t written = 0;
    (void)solar_os_sshd_port_write(session, (const uint8_t *)marker,
                                   strlen(marker), &written);

    for (;;) {
        size_t got = 0;
        const esp_err_t err = solar_os_sshd_port_read(session, chunk,
                                                      sizeof(chunk),
                                                      1500U, &got);
        if (err == ESP_FAIL) {
            break;
        }
        if (err == ESP_ERR_TIMEOUT && got == 0) {
            break;
        }
    }

    pthread_mutex_lock(&shell_double.mutex);
    shell_double.shell_stopped = true;
    pthread_mutex_unlock(&shell_double.mutex);
    solar_os_sshd_notify_shell_exit(session);
    return NULL;
}

static pthread_mutex_t session_mutex = PTHREAD_MUTEX_INITIALIZER;

static void session_mutex_lock(void *user)
{
    (void)user;
    pthread_mutex_lock(&session_mutex);
}

static void session_mutex_unlock(void *user)
{
    (void)user;
    pthread_mutex_unlock(&session_mutex);
}

/* ---- session driver thread ---- */

typedef struct {
    int port;
    bool started;
    bool run_result_ok;
    bool done;
    pthread_mutex_t mutex;
} session_thread_t;

static void *session_run_thread(void *arg)
{
    session_thread_t *run = (session_thread_t *)arg;

    int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((uint16_t)run->port);
    int reuse = 1;
    setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    const int bind_rc = bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr));
    const int listen_rc = bind_rc == 0 ? listen(listen_fd, 8) : -1;
    if (bind_rc != 0 || listen_rc != 0) {
        close(listen_fd);
        pthread_mutex_lock(&run->mutex);
        run->done = true;
        pthread_mutex_unlock(&run->mutex);
        return NULL;
    }
    pthread_mutex_lock(&run->mutex);
    run->started = true;
    pthread_mutex_unlock(&run->mutex);

    struct sockaddr_in peer;
    socklen_t peer_len = sizeof(peer);
    const int fd = accept(listen_fd, (struct sockaddr *)&peer, &peer_len);
    close(listen_fd);
    if (fd < 0) {
        pthread_mutex_lock(&run->mutex);
        run->done = true;
        pthread_mutex_unlock(&run->mutex);
        return NULL;
    }

    solar_os_sshd_config_t config = {
        .io = {.recv = io_recv, .send = io_send, .user = (void *)(intptr_t)fd},
        .store = {.read = store_read,
                  .write = store_write,
                  .remove = store_remove,
                  .user = NULL},
        .hooks = {.password_verify = NULL,
                  .shell_start = double_shell_start,
                  .shell_dimensions = double_shell_dimensions,
                  .shell_stop = double_shell_stop},
        .hooks_user = NULL,
        .auth_mode = SOLAR_OS_SSHD_AUTH_IDENTITY,
        .password = NULL,
        .peer = "",
        .geometry = {.cols = 80, .rows = 24},
        .host_key_name = "ssh_host_ecdsa_key",
        .authorized_keys_name = "authorized_keys",
        .alloc = malloc,
        .free_fn = free,
        .lock = session_mutex_lock,
        .unlock = session_mutex_unlock,
        .lock_user = NULL,
        .wait_ms = NULL,
    };

    solar_os_sshd_session_t *session = NULL;
    const esp_err_t create_err = solar_os_sshd_session_create(&config, &session);
    const esp_err_t key_err = create_err == ESP_OK ?
                                  solar_os_sshd_host_key_ensure(session) :
                                  ESP_FAIL;
    if (create_err != ESP_OK || key_err != ESP_OK) {
        close(fd);
        pthread_mutex_lock(&run->mutex);
        run->done = true;
        pthread_mutex_unlock(&run->mutex);
        return NULL;
    }

    pthread_t shell_thread;
    pthread_create(&shell_thread, NULL, shell_double_thread, session);

    const esp_err_t err = solar_os_sshd_session_run(session);
    pthread_join(shell_thread, NULL);
    pthread_mutex_lock(&run->mutex);
    run->run_result_ok = err == ESP_OK;
    run->done = true;
    pthread_mutex_unlock(&run->mutex);
    solar_os_sshd_session_destroy(session);
    close(fd);
    return NULL;
}

/* ---- client helpers ---- */

static char client_key_path[256];
static char client_pub_path[256];

static bool write_text(const char *path, const char *text)
{
    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        return false;
    }
    fputs(text, file);
    fclose(file);
    return true;
}

static bool run_command(const char *command)
{
    const int status = system(command);
    return status == 0;
}

static bool make_client_key(void)
{
    snprintf(client_key_path, sizeof(client_key_path),
             "%s/client_key", store_dir);
    snprintf(client_pub_path, sizeof(client_pub_path),
             "%s/client_key.pub", store_dir);
    char command[512];
    snprintf(command, sizeof(command),
             "ssh-keygen -q -t ecdsa -b 256 -N '' -f %s 2>/dev/null",
             client_key_path);
    return run_command(command);
}

static bool wait_started(session_thread_t *run)
{
    for (int i = 0; i < 100; i++) {
        pthread_mutex_lock(&run->mutex);
        const bool started = run->started;
        const bool done = run->done;
        pthread_mutex_unlock(&run->mutex);
        if (done) {
            return false;
        }
        if (started) {
            return true;
        }
        usleep(20000);
    }
    return false;
}

static bool wait_session(session_thread_t *run, uint32_t seconds)
{
    for (uint32_t i = 0; i < seconds * 4U; i++) {
        pthread_mutex_lock(&run->mutex);
        const bool done = run->done;
        pthread_mutex_unlock(&run->mutex);
        if (done) {
            return true;
        }
        usleep(250000);
    }
    return false;
}

static bool ssh_exec(int port, const char *extra, char *output, size_t cap)
{
    char command[1024];
    snprintf(command, sizeof(command),
             "ssh -p %d -i %s -o BatchMode=yes -o StrictHostKeyChecking=no "
             "-o UserKnownHostsFile=/dev/null -o LogLevel=ERROR %s "
             "%s@127.0.0.1 '%s' 2>&1",
             port, client_key_path, extra != NULL ? extra : "",
             TEST_USER, EXEC_COMMAND);
    FILE *pipe = popen(command, "r");
    if (pipe == NULL) {
        return false;
    }
    const size_t got = fread(output, 1U, cap - 1U, pipe);
    output[got] = '\0';
    const int status = pclose(pipe);
    return status == 0;
}

int main(void)
{
    signal(SIGPIPE, SIG_IGN);
    setvbuf(stdout, NULL, _IONBF, 0);

    snprintf(store_dir, sizeof(store_dir), "/tmp/sshd_XXXXXX");
    if (mkdtemp(store_dir) == NULL) {
        printf("FAIL: mkdtemp\n");
        return 1;
    }

    if (!run_command("which ssh > /dev/null") ||
        !run_command("which ssh-keygen > /dev/null")) {
        printf("sshd_interop_test: SKIPPED (OpenSSH not available)\n");
        return 0;
    }
    CHECK(make_client_key());
    {
        FILE *pub = fopen(client_pub_path, "rb");
        CHECK(pub != NULL);
        char pub_line[1024];
        const size_t got = fread(pub_line, 1U, sizeof(pub_line) - 1U, pub);
        fclose(pub);
        pub_line[got] = '\0';
        char path[512];
        CHECK(store_path("authorized_keys", path, sizeof(path)) == 0);
        CHECK(write_text(path, pub_line));
    }

    /* ---- exec with publickey authentication and pty ---- */
    {
        session_thread_t run = {.port = 23221,
                                .started = false,
                                .run_result_ok = false,
                                .done = false,
                                .mutex = PTHREAD_MUTEX_INITIALIZER};
        pthread_t thread;
        pthread_create(&thread, NULL, session_run_thread, &run);
        CHECK(wait_started(&run));

        char output[1024];
        CHECK(ssh_exec(run.port, "-tt", output, sizeof(output)));
        CHECK(strstr(output, EXEC_EXPECTED) != NULL);
        CHECK(wait_session(&run, 30));
        pthread_join(thread, NULL);
        CHECK(run.run_result_ok);

        pthread_mutex_lock(&shell_double.mutex);
        CHECK(shell_double.shell_started);
        CHECK(strstr(shell_double.exec_command, EXEC_COMMAND) != NULL);
        CHECK(shell_double.cols > 0);
        shell_double.shell_started = false;
        shell_double.shell_stopped = false;
        shell_double.exec_command[0] = '\0';
        pthread_mutex_unlock(&shell_double.mutex);
    }

    /* ---- client-initiated rekey during a bulk transfer ---- */
    {
        session_thread_t run = {.port = 23222,
                                .started = false,
                                .run_result_ok = false,
                                .done = false,
                                .mutex = PTHREAD_MUTEX_INITIALIZER};
        pthread_t thread;
        pthread_create(&thread, NULL, session_run_thread, &run);
        CHECK(wait_started(&run));

        char command[512];
        snprintf(command, sizeof(command),
                 "dd if=/dev/zero bs=1024 count=%u 2>/dev/null | "
                 "ssh -p %d -i %s -o BatchMode=yes "
                 "-o StrictHostKeyChecking=no "
                 "-o UserKnownHostsFile=/dev/null -o LogLevel=ERROR "
                 "-o RekeyLimit=4K %s@127.0.0.1 '%s' >/dev/null 2>&1",
                 REKEY_PAYLOAD_BLOCKS, run.port, client_key_path,
                 TEST_USER, REKEY_COMMAND);
        CHECK(run_command(command));
        CHECK(wait_session(&run, 30));
        pthread_join(thread, NULL);
        CHECK(run.run_result_ok);
    }

    /* ---- a key that is not authorized must fail authentication ---- */
    {
        char reject_path[512];
        snprintf(reject_path, sizeof(reject_path), "%s/reject_key", store_dir);
        char command[512];
        snprintf(command, sizeof(command),
                 "ssh-keygen -q -t ecdsa -b 256 -N '' -f %s 2>/dev/null",
                 reject_path);
        CHECK(run_command(command));

        session_thread_t run = {.port = 23223,
                                .started = false,
                                .run_result_ok = false,
                                .done = false,
                                .mutex = PTHREAD_MUTEX_INITIALIZER};
        pthread_t thread;
        pthread_create(&thread, NULL, session_run_thread, &run);
        CHECK(wait_started(&run));

        snprintf(command, sizeof(command),
                 "ssh -p %d -i %s -o BatchMode=yes "
                 "-o StrictHostKeyChecking=no "
                 "-o UserKnownHostsFile=/dev/null -o LogLevel=ERROR "
                 "-o ConnectTimeout=10 %s@127.0.0.1 '%s' >/dev/null 2>&1",
                 run.port, reject_path, TEST_USER, EXEC_COMMAND);
        CHECK(system(command) != 0);
        CHECK(wait_session(&run, 30));
        pthread_join(thread, NULL);
        CHECK(!run.run_result_ok);
    }

    printf("sshd_interop_test: %s\n", failures > 0 ? "FAILURES" : "ok");
    return failures > 0 ? 1 : 0;
}
