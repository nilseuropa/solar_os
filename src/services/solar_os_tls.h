#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct solar_os_tls_connection solar_os_tls_connection_t;
typedef bool (*solar_os_tls_cancel_fn)(void *user);

/* The hostname is sent for SNI and verified against the firmware trust
 * bundle. Callbacks and buffers are borrowed for the duration of the call.
 * Serialize operations on each connection. */
esp_err_t solar_os_tls_connect(const char *host, uint16_t port, uint32_t timeout_ms,
    solar_os_tls_cancel_fn cancel, void *user, solar_os_tls_connection_t **connection);
/* One transfer may report partial progress. A read of zero bytes is EOF.
 * A failed write while TLS is waiting for the same record retires the
 * transport. Close the connection before starting a new one. */
esp_err_t solar_os_tls_read(solar_os_tls_connection_t *connection, void *buffer,
    size_t size, uint32_t timeout_ms, solar_os_tls_cancel_fn cancel, void *user, size_t *transferred);
esp_err_t solar_os_tls_write(solar_os_tls_connection_t *connection, const void *buffer,
    size_t size, uint32_t timeout_ms, solar_os_tls_cancel_fn cancel, void *user, size_t *transferred);
void solar_os_tls_close(solar_os_tls_connection_t *connection);

/* Connect to address, send server_name as SNI and require a certificate for it
 * that chains to ca_pem. The firmware bundle is not used. */
esp_err_t solar_os_tls_connect_ca(const char *address, uint16_t port, const char *server_name,
    const char *ca_pem, uint32_t timeout_ms, solar_os_tls_cancel_fn cancel, void *user,
    solar_os_tls_connection_t **connection);

/* Upgrade an already connected nonblocking TCP socket. Takes ownership of fd,
 * including on failure. The hostname is verified using the firmware bundle. */
esp_err_t solar_os_tls_upgrade_socket(int fd, const char *host, uint32_t timeout_ms,
    solar_os_tls_cancel_fn cancel, void *user, solar_os_tls_connection_t **connection);
