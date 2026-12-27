#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"
#include "solar_os_identity_types_v1.h"

#define SOLAR_OS_IDENTITY_DEFAULT_USER "user"
#define SOLAR_OS_IDENTITY_DEFAULT_HOSTNAME "sol"
#define SOLAR_OS_IDENTITY_PASSWORD_MAX 64U

esp_err_t solar_os_identity_init(void);
void solar_os_identity_get(solar_os_identity_v1_t *identity);
esp_err_t solar_os_identity_set(solar_os_identity_field_t field, const char *value);
void solar_os_identity_get_user(char *buffer, size_t len);
void solar_os_identity_get_hostname(char *buffer, size_t len);
esp_err_t solar_os_identity_set_user(const char *user);
esp_err_t solar_os_identity_set_hostname(const char *hostname);
void solar_os_identity_format(char *buffer, size_t len);
esp_err_t solar_os_identity_password_status(bool *configured);
esp_err_t solar_os_identity_set_password(const char *password);
esp_err_t solar_os_identity_clear_password(void);
/* Before accepting logins, load the verifier with password_status().
 * Verification uses the live cached record and never reads NVS. */
bool solar_os_identity_verify_password(const char *password);
