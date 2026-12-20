#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "solar_os_storage.h"
#include "solar_os_remote_files.h"

#define SOLAR_OS_SFTP_DEFAULT_PORT 22U
#define SOLAR_OS_SFTP_NAME_MAX SOLAR_OS_REMOTE_FILE_NAME_MAX
#define SOLAR_OS_SFTP_ERROR_MAX SOLAR_OS_REMOTE_FILE_ERROR_MAX
#define SOLAR_OS_SFTP_DEFAULT_TIMEOUT_MS SOLAR_OS_REMOTE_FILE_TIMEOUT_MS

typedef struct solar_os_sftp_session solar_os_sftp_session_t;

typedef struct {
    const char *host;
    uint16_t port;
    const char *username;
    const char *password;
    uint32_t timeout_ms;
} solar_os_sftp_options_t;

typedef solar_os_remote_file_entry_t solar_os_sftp_entry_t;
typedef solar_os_remote_file_entry_fn solar_os_sftp_entry_fn_t;
typedef solar_os_remote_file_cancel_fn solar_os_sftp_cancel_fn_t;
typedef solar_os_remote_file_progress_fn solar_os_sftp_progress_fn_t;

esp_err_t solar_os_sftp_connect(const solar_os_sftp_options_t *options,
                                solar_os_sftp_cancel_fn_t should_cancel,
                                void *cancel_user,
                                solar_os_sftp_session_t **session_out);
void solar_os_sftp_disconnect(solar_os_sftp_session_t *session);
const char *solar_os_sftp_last_error(const solar_os_sftp_session_t *session);

esp_err_t solar_os_sftp_list(solar_os_sftp_session_t *session,
                             const char *path,
                             solar_os_sftp_entry_fn_t on_entry,
                             void *entry_user,
                             size_t *omitted);
esp_err_t solar_os_sftp_download(solar_os_sftp_session_t *session,
                                 const char *remote_path,
                                 const char *local_path,
                                 solar_os_sftp_progress_fn_t progress,
                                 void *progress_user);
esp_err_t solar_os_sftp_upload(solar_os_sftp_session_t *session,
                               const char *local_path,
                               const char *remote_path,
                               solar_os_sftp_progress_fn_t progress,
                               void *progress_user);
esp_err_t solar_os_sftp_mkdir(solar_os_sftp_session_t *session,
                              const char *path);
esp_err_t solar_os_sftp_rmdir(solar_os_sftp_session_t *session,
                              const char *path);
esp_err_t solar_os_sftp_remove(solar_os_sftp_session_t *session,
                               const char *path);
esp_err_t solar_os_sftp_rename(solar_os_sftp_session_t *session,
                               const char *old_path,
                               const char *new_path);
