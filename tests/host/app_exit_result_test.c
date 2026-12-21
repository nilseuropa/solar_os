#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "solar_os.h"
#include "solar_os_shell_io.h"
#include "solar_os_memory.h"

void *solar_os_memory_alloc(size_t bytes, solar_os_memory_class_t kind, const char *tag)
{ (void)kind; (void)tag; return malloc(bytes); }
void solar_os_memory_free(void *ptr) { free(ptr); }

esp_err_t solar_os_shell_resolve_path(solar_os_context_t *ctx,
    const char *arg, char *out, size_t size)
{
    assert(ctx->shell_session != NULL && arg == NULL);
    assert(size > strlen("/sdcard/amiga"));
    strcpy(out, "/sdcard/amiga");
    return ESP_OK;
}

typedef struct {
    char text[32];
    size_t len;
} output_capture_t;

static esp_err_t capture_output(const char *text, size_t len, void *user)
{
    output_capture_t *capture = user;
    if (capture == NULL || text == NULL || capture->len + len >= sizeof(capture->text)) {
        return ESP_ERR_INVALID_ARG;
    }
    memcpy(&capture->text[capture->len], text, len);
    capture->len += len;
    capture->text[capture->len] = '\0';
    return ESP_OK;
}

void solar_os_terminal_put_char(solar_os_terminal_t *terminal, char ch)
{
    (void)terminal;
    (void)ch;
}

void solar_os_terminal_put_utf8_byte(solar_os_terminal_t *terminal, uint8_t byte)
{
    (void)terminal;
    (void)byte;
}

void solar_os_terminal_clear(solar_os_terminal_t *terminal)
{
    (void)terminal;
}

size_t solar_os_terminal_cursor_row(const solar_os_terminal_t *terminal)
{
    (void)terminal;
    return 0U;
}

size_t solar_os_terminal_cursor_col(const solar_os_terminal_t *terminal)
{
    (void)terminal;
    return 0U;
}

bool solar_os_port_handle_valid(const solar_os_port_handle_t *handle)
{
    (void)handle;
    return false;
}

esp_err_t solar_os_port_write(const solar_os_port_handle_t *handle,
                              const uint8_t *data,
                              size_t len,
                              size_t *written)
{
    (void)handle;
    (void)data;
    if (written != NULL) {
        *written = len;
    }
    return ESP_OK;
}
esp_err_t solar_os_port_flush(const solar_os_port_handle_t *port,
                              uint32_t timeout_ms)
{
    (void)port;
    (void)timeout_ms;
    return ESP_OK;
}


int main(void)
{
    solar_os_context_t ctx;
    solar_os_context_init(&ctx, NULL, NULL);
    assert(!solar_os_context_launch_cwd(&ctx)[0]);
    assert(solar_os_context_app_class(&ctx) ==
           SOLAR_OS_APP_CLASS_UNSPECIFIED);

    output_capture_t capture = {0};
    solar_os_context_set_output_handler(&ctx, capture_output, &capture);
    solar_os_shell_io_t io = {
        .kind = SOLAR_OS_SHELL_IO_KIND_TERMINAL,
        .terminal = (solar_os_terminal_t *)(uintptr_t)1U,
    };
    solar_os_context_set_shell_io(&ctx, &io);
    solar_os_context_set_app_class(&ctx, SOLAR_OS_APP_CLASS_COMMAND);
    assert(solar_os_shell_io_write(&io, "hello") == ESP_OK);
    assert(solar_os_shell_io_clear(&io) == ESP_OK);
    assert(solar_os_shell_io_write(&io, " world") == ESP_OK);
    assert(strcmp(capture.text, "hello world") == 0);

    solar_os_context_set_app_class(&ctx, SOLAR_OS_APP_CLASS_TUI);
    assert(solar_os_shell_io_write(&io, " hidden screen") == ESP_OK);
    assert(strcmp(capture.text, "hello world") == 0);

    solar_os_context_finish(&ctx, 7, "could not load");
    solar_os_context_finish(&ctx, 0, "overwritten");
    assert(solar_os_context_take_exit_request(&ctx));
    assert(!solar_os_context_take_terminal_preserve(&ctx));
    int exit_code = 0;
    assert(solar_os_context_take_exit_result(&ctx, &exit_code));
    assert(exit_code == 7);
    char message[SOLAR_OS_CONTEXT_STATUS_MESSAGE_MAX];
    assert(solar_os_context_take_status_message(&ctx, message, sizeof(message)));
    assert(strcmp(message, "could not load") == 0);

    solar_os_context_set_app_class(&ctx, SOLAR_OS_APP_CLASS_COMMAND);
    solar_os_context_request_deep_sleep(&ctx);
    assert(solar_os_context_take_deep_sleep_request(&ctx));
    assert(!solar_os_context_take_deep_sleep_request(&ctx));
    solar_os_context_finish(&ctx, 0, NULL);
    assert(solar_os_context_take_exit_request(&ctx));
    assert(solar_os_context_take_terminal_preserve(&ctx));
    assert(solar_os_context_take_exit_result(&ctx, &exit_code));
    assert(exit_code == 0);

    static const solar_os_app_t app = {.name = "test", .app_class = SOLAR_OS_APP_CLASS_COMMAND};
    char *args[] = {"test"};
    assert(solar_os_context_set_arguments(&ctx, 1, args, "/flash") == ESP_OK);
    assert(solar_os_context_request_launch(&ctx, &app, 1, args) == ESP_OK);
    assert(!solar_os_context_launch_cwd(&ctx)[0]);
    ctx.shell_session = (solar_os_shell_session_t *)(uintptr_t)1;
    char *relative_args[] = {"amiga", "kick13.rom", "workbench.adf"};
    assert(solar_os_context_request_launch(&ctx, &app, 3, relative_args) == ESP_OK);
    assert(strcmp(solar_os_context_launch_cwd(&ctx), "/sdcard/amiga") == 0);
    assert(strcmp(solar_os_context_argv(&ctx, 1), "kick13.rom") == 0 && strcmp(solar_os_context_argv(&ctx, 2), "workbench.adf") == 0);
    char long_arg[900];
    memset(long_arg, 'x', sizeof(long_arg) - 1U);
    long_arg[sizeof(long_arg) - 1U] = '\0';
    char *long_args[] = {"writer", long_arg};
    assert(solar_os_context_request_launch(&ctx, &app, 2, long_args) == ESP_OK);
    assert(strcmp(solar_os_context_argv(&ctx, 1), long_arg) == 0);
    char *excess[] = {"writer", long_arg, long_arg, long_arg};
    assert(solar_os_context_request_launch(&ctx, &app, 4, excess) == ESP_ERR_INVALID_SIZE);
    assert(strcmp(solar_os_context_argv(&ctx, 1), long_arg) == 0);
    char *borrowed[] = {(char *)solar_os_context_argv(&ctx, 1)};
    assert(solar_os_context_set_arguments(&ctx, 1, borrowed, solar_os_context_launch_cwd(&ctx)) == ESP_OK);
    assert(ctx.launch_arguments.heap && !strcmp(solar_os_context_argv(&ctx, 0), long_arg));
    solar_os_arguments_t worker = {0};
    const char *worker_args[] = {long_arg};
    assert(solar_os_arguments_set(&worker, 1, worker_args, "/worker", SOLAR_OS_MEMORY_EXTERNAL_PREFERRED) == ESP_OK);
    solar_os_application_scope_t scope;
    solar_os_application_scope_enter_with_arguments(&scope, &app, &ctx, &worker);
    assert(solar_os_context_set_arguments(&ctx, 1, args, "/shell") == ESP_OK);
    assert(!ctx.launch_arguments.heap);
    assert(!strcmp(solar_os_context_argv(&ctx, 0), long_arg));
    assert(!strcmp(solar_os_context_launch_cwd(&ctx), "/worker"));
    solar_os_application_scope_leave(&scope);
    assert(!strcmp(solar_os_context_argv(&ctx, 0), "test"));
    solar_os_arguments_clear(&worker);
    solar_os_context_clear_arguments(&ctx);
    puts("app exit result tests passed");
    return 0;
}
