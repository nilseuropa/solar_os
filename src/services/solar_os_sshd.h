#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#define SOLAR_OS_SSHD_DEFAULT_PORT 22
#define SOLAR_OS_SSHD_BANNER "SSH-2.0-SolarOS_1.0"
#define SOLAR_OS_SSHD_TERM_MAX 32
#define SOLAR_OS_SSHD_PEER_MAX 40
#define SOLAR_OS_SSHD_PASSWORD_MAX 96

typedef struct solar_os_sshd_session solar_os_sshd_session_t;

typedef enum {
    SOLAR_OS_SSHD_AUTH_PASSWORD = 1,
    SOLAR_OS_SSHD_AUTH_IDENTITY = 2,
} solar_os_sshd_auth_mode_t;

/* Wire transport. recv returns bytes read (>=1), 0 on peer close, -1 on
 * timeout with no data, and -2 on transport failure. send must deliver the
 * whole buffer or return -1. Both may be called from two threads; the
 * implementation serializes them. */
typedef struct {
    int (*recv)(void *user, uint8_t *data, size_t len, uint32_t timeout_ms);
    int (*send)(void *user, const uint8_t *data, size_t len);
    void *user;
} solar_os_sshd_io_t;

/* Storage transport for the host key pair and the authorized-keys list.
 * read returns bytes read (0 on absence), write 0 on success, and remove 0
 * on success or absence. */
typedef struct {
    int (*read)(void *user, const char *name, uint8_t *data, size_t capacity,
                size_t *len);
    int (*write)(void *user, const char *name, const uint8_t *data, size_t len);
    int (*remove)(void *user, const char *name);
    void *user;
} solar_os_sshd_store_t;

/* Behavior hooks. password_verify must compare in constant time.
 * Public-key authentication is handled by the core against the
 * authorized-keys list provided through the store. shell_start accepts one
 * port-shell session; command is NULL for a shell channel and the requested
 * command for exec. shell_dimensions mirrors a window-change request;
 * shell_stop closes the session owned by the daemon. */
typedef struct {
    bool (*password_verify)(void *user, const char *password);
    bool (*shell_start)(void *user,
                        const char *term,
                        uint16_t cols,
                        uint16_t rows,
                        const char *command);
    void (*shell_dimensions)(void *user, uint16_t cols, uint16_t rows);
    void (*shell_stop)(void *user);
} solar_os_sshd_hooks_t;

typedef struct {
    uint16_t cols;
    uint16_t rows;
} solar_os_sshd_geometry_t;

typedef struct {
    solar_os_sshd_io_t io;
    solar_os_sshd_store_t store;
    solar_os_sshd_hooks_t hooks;
    void *hooks_user;
    /* Auth policy: PASSWORD uses password, IDENTITY defers to the hook. */
    solar_os_sshd_auth_mode_t auth_mode;
    const char *password;
    char peer[SOLAR_OS_SSHD_PEER_MAX];
    solar_os_sshd_geometry_t geometry;
    /* Storage names are owned by the caller and borrowed for the session. */
    const char *host_key_name;
    const char *authorized_keys_name;
    /* Allocator for the session and its buffers (PSRAM-backed on device). */
    void *(*alloc)(size_t size);
    void (*free_fn)(void *ptr);
    /* Session lock guarding packet sends and the shell bridge rings. Both
     * may be NULL for a single-threaded owner. */
    void (*lock)(void *user);
    void (*unlock)(void *user);
    void *lock_user;
    /* Blocking wait used by the port callbacks (vTaskDelay on device). */
    void (*wait_ms)(uint32_t ms);
} solar_os_sshd_config_t;

/* create owns config by copy; alloc must outlive the session. */
esp_err_t solar_os_sshd_session_create(const solar_os_sshd_config_t *config,
                                       solar_os_sshd_session_t **session);
/* Runs the protocol loop until disconnect, stop, or transport failure. */
esp_err_t solar_os_sshd_session_run(solar_os_sshd_session_t *session);
/* Thread-safe stop request; run returns soon after. */
void solar_os_sshd_session_stop(solar_os_sshd_session_t *session);
/* Shell worker side: the port-shell session ended (exec or shell). */
void solar_os_sshd_notify_shell_exit(solar_os_sshd_session_t *session);
void solar_os_sshd_session_destroy(solar_os_sshd_session_t *session);

/* Port-shell callbacks (shell worker thread). read mirrors telnetd:
 * ESP_ERR_TIMEOUT when no data is pending, ESP_FAIL when the transport is
 * gone. write blocks while the client window is exhausted. */
esp_err_t solar_os_sshd_port_read(solar_os_sshd_session_t *session,
                                  uint8_t *data,
                                  size_t len,
                                  uint32_t timeout_ms,
                                  size_t *read_len);
esp_err_t solar_os_sshd_port_write(solar_os_sshd_session_t *session,
                                   const uint8_t *data,
                                   size_t len,
                                   size_t *written);

/* Generates and persists an ECDSA P-256 host key pair when absent; returns
 * the SSH wire public-key blob for banners and tests. */
esp_err_t solar_os_sshd_host_key_ensure(solar_os_sshd_session_t *session);
