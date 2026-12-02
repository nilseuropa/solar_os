#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "solar_os_native_email_abi.h"

esp_err_t solar_os_email_init(void);
esp_err_t solar_os_email_configure(const char *url,
                                   const char *user,
                                   const char *password,
                                   const char *mailbox);
esp_err_t solar_os_email_forget(void);
esp_err_t solar_os_email_get_status(solar_os_email_status_t *status);
esp_err_t solar_os_email_store(uint32_t uid,
                               const char *from,
                               const char *subject,
                               const char *date,
                               const char *preview,
                               bool truncated,
                               uint32_t *id);
size_t solar_os_email_snapshot(solar_os_email_message_t *messages,
                               size_t max_messages,
                               bool unread_only,
                               size_t *total_messages);
esp_err_t solar_os_email_get(uint32_t id, solar_os_email_message_t *message, bool mark_read);
esp_err_t solar_os_email_mark_read(uint32_t id, bool read);
esp_err_t solar_os_email_clear(void);
esp_err_t solar_os_email_sync_fetch(bool rescan, bool (*cancel)(void *), void *user);

#define SOLAR_OS_EMAIL_ADDRESS_MAX 254U
#define SOLAR_OS_EMAIL_DRAFT_MAX 8192U

typedef struct {
    char *text;
    size_t length;
    bool html;
    bool partial;
} solar_os_email_body_t;

/* Fetch by local message ID. Free the result with solar_os_memory_free(). */
esp_err_t solar_os_email_get_body(uint32_t id, solar_os_email_body_t *body,
    bool (*cancel)(void *), void *user);
esp_err_t solar_os_email_configure_smtp(const char *url, const char *user,
    const char *password, const char *from);
bool solar_os_email_smtp_status(char *url, size_t url_len, char *from, size_t from_len);
esp_err_t solar_os_email_send(const char *to, const char *subject, const char *body,
    char *status, size_t status_len, bool (*cancel)(void *), void *user);
