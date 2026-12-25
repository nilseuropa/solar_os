#include "solar_os_shell_commands.h"

#include "solar_os_memory.h"
#include "solar_os_plumb_service.h"
#include "solar_os_shell.h"
#include "solar_os_shell_io.h"

void solar_os_shell_cmd_plumb(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *io = solar_os_context_shell_io(ctx);
    if (!io) return;
    if (!solar_os_plumb_service_active()) {
        solar_os_shell_io_writeln(io, "plumb: start the job first (job start plumb)");
        return;
    }
    char *body = solar_os_memory_alloc(SOLAR_OS_PLUMB_MESSAGE_MAX + 1, SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "plumb.body");
    if (!body) {
        solar_os_shell_io_writeln(io, "plumb: out of memory");
        return;
    }
    solar_os_plumb_request_v1_t request;
    char position[32];
    char cwd[SOLAR_OS_PLUMB_PATH_VALUE_MAX + 1];
    const char *directory = solar_os_shell_resolve_path(ctx, NULL, cwd, sizeof(cwd)) == ESP_OK ? cwd : NULL;
    if (!solar_os_plumb_parse_command(argc, argv, directory, body, SOLAR_OS_PLUMB_MESSAGE_MAX + 1, position, &request)) {
        solar_os_shell_io_writeln(io, "usage: plumb <path|url> | to:APP path:FILE [position:+LINE:COL] [-- body]");
        solar_os_memory_free(body);
        return;
    }
    solar_os_plumb_result_v1_t result;
    const int status = solar_os_plumb_service_dispatch(&request, &result);
    solar_os_memory_free(body);
    solar_os_shell_io_printf(io, "plumb: %s (%s)\n", solar_os_plumb_service_message(status, &result), result.target);
}
