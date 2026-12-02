#pragma once

#include "solar_os_email.h"

typedef struct {
    char url[SOLAR_OS_EMAIL_URL_MAX];
    char user[SOLAR_OS_EMAIL_USER_MAX];
    char password[SOLAR_OS_EMAIL_PASSWORD_MAX];
    char mailbox[SOLAR_OS_EMAIL_MAILBOX_MAX];
} solar_os_email_account_t;

/* Reserve the configured account for a single fetch. The paired finish
 * releases the reservation and publishes its final status. */
esp_err_t solar_os_email_sync_begin(solar_os_email_account_t *account, uint32_t *revision);
void solar_os_email_sync_finished(esp_err_t error, const char *error_text);

typedef struct {
    char url[SOLAR_OS_EMAIL_URL_MAX];
    char user[SOLAR_OS_EMAIL_USER_MAX];
    char password[SOLAR_OS_EMAIL_PASSWORD_MAX];
    char from[SOLAR_OS_EMAIL_ADDRESS_MAX + 1U];
} solar_os_email_smtp_account_t;

typedef struct {
    char host[SOLAR_OS_EMAIL_URL_MAX];
    uint16_t port;
} solar_os_email_endpoint_t;

esp_err_t solar_os_email_parse_endpoint(const char *url, const char *scheme,
    uint16_t default_port, solar_os_email_endpoint_t *endpoint);
bool solar_os_email_address_valid(const char *address);
esp_err_t solar_os_email_smtp_account(solar_os_email_smtp_account_t *account);
esp_err_t solar_os_email_message_account(uint32_t id, solar_os_email_account_t *account,
    uint32_t *uid, uint32_t *validity);
void solar_os_email_mailbox_validity(uint32_t validity);
