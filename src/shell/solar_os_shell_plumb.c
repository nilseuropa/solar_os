#include "solar_os_shell_commands.h"

#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "solar_os_plumb.h"
#include "solar_os_plumb_service.h"
#include "solar_os_shell.h"
#include "solar_os_shell_io.h"

static void plumb_command_yield(void *user)
{
    (void)user;
    /* Yield to the scheduler so the consumer tick can run; never busy-wait. */
    vTaskDelay(pdMS_TO_TICKS(20));
}

static void plumb_command_print(void *user, const char *line)
{
    solar_os_shell_io_t *io = user;
    if (io != NULL) {
        solar_os_shell_io_writeln(io, line);
    }
}

void solar_os_shell_cmd_plumb(solar_os_context_t *ctx, int argc, char **argv)
{
    solar_os_shell_io_t *io = solar_os_context_shell_io(ctx);
    if (io == NULL) {
        return;
    }
    solar_os_plumb_t *plumb = solar_os_plumb_service();
    if (plumb == NULL) {
        plumb_command_print(io, "plumb: not available");
        return;
    }
    (void)solar_os_plumb_shell_command(plumb, argc, argv,
        solar_os_shell_get_cwd(ctx), plumb_command_yield, NULL,
        plumb_command_print, io);
}
