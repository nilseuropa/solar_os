#pragma once
#include "solar_os_shell_io.h"
#include "solar_os_shell.h"

typedef struct {
    solar_os_context_t *ctx;
    solar_os_shell_io_t *io;
    bool cancelled;
} solar_os_shell_model_client_t;

bool solar_os_shell_model_cancelled(void *user);
