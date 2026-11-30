#pragma once

#include "solar_os.h"

typedef struct solar_os_shell_work solar_os_shell_work_t;

/* Command state is copied at launch. The worker owns it until completion.
 * Present and finish run on the shell owner and are the only callbacks that
 * receive the shell I/O. Progress messages are copied into a bounded queue. */
typedef struct {
    size_t state_size;
    size_t message_size;
    uint32_t stack_bytes;
    void (*run)(solar_os_shell_work_t *work, void *state);
    void (*present)(solar_os_shell_io_t *io, const void *message);
    void (*finish)(solar_os_shell_io_t *io, const void *state, int *exit_code);
    bool cancel_escape;
} solar_os_shell_work_ops_t;

/* ESP_ERR_NOT_SUPPORTED selects the command's synchronous path for callers
 * that require it, such as shell scripts and port shells. */
esp_err_t solar_os_shell_start_work(solar_os_context_t *ctx,
                                    const solar_os_shell_work_ops_t *ops,
                                    const void *state);
/* A suspended shell collects output and defers its prompt until resume. */
void solar_os_shell_session_poll_work(solar_os_context_t *ctx,
                                      solar_os_shell_session_t *session);
esp_err_t solar_os_shell_work_create(const solar_os_shell_work_ops_t *ops,
                                     const void *state, solar_os_shell_work_t **out);
bool solar_os_shell_work_cancelled(const solar_os_shell_work_t *work);
bool solar_os_shell_work_send(solar_os_shell_work_t *work, const void *message);
bool solar_os_shell_work_poll(solar_os_shell_work_t *work, solar_os_shell_io_t *io,
                              int *exit_code);
void solar_os_shell_work_handle_key(solar_os_shell_work_t *work, uint8_t key);
void solar_os_shell_work_release(solar_os_shell_work_t *work);
