#include <assert.h>
#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "solar_os_keys.h"
#include "solar_os_net.h"
#include "solar_os_python.h"
#include "solar_os_resource_limits.h"
#include "solar_os_shell.h"
#include "solar_os_shell_io_types_v1.h"
#include "solar_os_shell_parse.h"
#include "solar_os_shell_work.h"

#define pdPASS 1
#define tskIDLE_PRIORITY 0
#define tskNO_AFFINITY 0
#define SOLAR_OS_TASK_ROLE_FOREGROUND 0
#define SHELL_INPUT_MAX SOLAR_OS_SHELL_COMMAND_LINE_MAX
#define SHELL_PATH_MAX 160
#define SHELL_SCRIPT_MAX_DEPTH 3
#define SHELL_NOINLINE

struct solar_os_shell_io {
    solar_os_shell_io_kind_t kind;
    char output[320];
    const char *diagnostic_source;
    size_t diagnostic_line;
};

typedef struct shell_script_frame {
    struct shell_script_frame *parent;
    FILE *file;
    size_t line_number;
    char line[SHELL_INPUT_MAX + 1];
    char display_path[];
} shell_script_frame_t;

struct solar_os_shell_session {
    solar_os_shell_io_t io;
    solar_os_shell_work_t *work;
    bool interactive_command, watch_executing, watch_active, builtin_suppressed_prompt, prompt_on_resume;
    unsigned script_depth;
    int last_exit_code;
    shell_script_frame_t *script;
    const solar_os_app_t *foreground_app;
};

typedef struct {
    size_t capacity, size, count, head;
    unsigned char data[];
} *QueueHandle_t;

static solar_os_shell_session_t shell_display_session;
static solar_os_context_t context;
static void (*pending_task)(void *);
static void *pending_argument;
static unsigned allocations, prompts, pings, commands;
static unsigned python_runs;
static bool in_worker, fail_task;
static uint8_t cancel_key;
static const solar_os_event_t tick = {.type = SOLAR_OS_EVENT_TICK};

void *solar_os_memory_calloc(size_t count, size_t size, solar_os_memory_class_t cls, const char *tag)
{
    (void)cls;
    (void)tag;
    void *memory = calloc(count, size);
    assert(memory);
    allocations++;
    return memory;
}

void *solar_os_memory_alloc(size_t size, solar_os_memory_class_t cls, const char *tag)
{
    return solar_os_memory_calloc(1, size, cls, tag);
}

void solar_os_memory_free(void *memory)
{
    if (memory) allocations--;
    free(memory);
}

void solar_os_arguments_clear(solar_os_arguments_t *arguments) { assert(!arguments->heap); }

static QueueHandle_t solar_os_queue_create(size_t count, size_t size)
{
    QueueHandle_t queue = solar_os_memory_alloc(sizeof(*queue) + count * size, 0, "queue");
    queue->capacity = count;
    queue->size = size;
    return queue;
}

static void solar_os_queue_delete(QueueHandle_t queue) { solar_os_memory_free(queue); }
static size_t uxQueueMessagesWaiting(QueueHandle_t queue) { return queue->count; }

static int xQueueSend(QueueHandle_t queue, const void *data, TickType_t delay)
{
    assert(in_worker && delay && queue->count < queue->capacity);
    size_t tail = (queue->head + queue->count++) % queue->capacity;
    memcpy(queue->data + tail * queue->size, data, queue->size);
    return pdTRUE;
}

static int xQueueReceive(QueueHandle_t queue, void *data, TickType_t delay)
{
    assert(!in_worker && delay == 0);
    if (!queue->count) return pdFALSE;
    memcpy(data, queue->data + queue->head * queue->size, queue->size);
    queue->head = (queue->head + 1) % queue->capacity;
    queue->count--;
    return pdTRUE;
}

static int solar_os_task_create_pinned_internal(void (*fn)(void *), const char *name,
    size_t stack, void *arg, unsigned priority, void *handle, int core, int role)
{
    (void)name; (void)stack; (void)priority; (void)handle; (void)core; (void)role;
    assert(!pending_task && !in_worker);
    if (fail_task) return 0;
    pending_task = fn;
    pending_argument = arg;
    return pdPASS;
}

static void solar_os_task_delete_internal(void *handle) { assert(!handle && in_worker); }
static bool solar_os_shutdown_requested(void) { return false; }

static void run_task(void)
{
    assert(pending_task);
    void (*task)(void *) = pending_task;
    pending_task = NULL;
    in_worker = true;
    task(pending_argument);
    in_worker = false;
}

void vTaskDelay(TickType_t ticks)
{
    assert(ticks != 0 && pending_task);
    run_task();
}

void solar_os_context_init(solar_os_context_t *ctx, solar_os_terminal_t *term, solar_os_gfx_t *gfx)
{
    assert(term == NULL && gfx == NULL);
    *ctx = (solar_os_context_t){0};
}

const solar_os_app_t *solar_os_shell_app(void)
{
    static const solar_os_app_t shell = {.name = "shell"};
    return &shell;
}

void solar_os_context_set_shell_session(solar_os_context_t *ctx, solar_os_shell_session_t *session)
{ ctx->shell_session = session; }
void solar_os_context_set_shell_io(solar_os_context_t *ctx, solar_os_shell_io_t *io)
{ ctx->shell_io = io; }

static solar_os_shell_session_t *shell_session(solar_os_context_t *ctx) { return ctx->shell_session; }
static solar_os_shell_io_t *shell_io(solar_os_context_t *ctx) { return ctx->shell_io; }
static solar_os_shell_io_t *terminal(solar_os_context_t *ctx) { return shell_io(ctx); }
static solar_os_shell_io_kind_t solar_os_shell_io_kind(solar_os_shell_io_t *io) { return io->kind; }
static void shell_prompt(solar_os_context_t *ctx) { assert(!in_worker && !ctx->shell_session->work); prompts++; }
static void shell_handle_char(solar_os_context_t *ctx, char key) { (void)ctx; (void)key; commands++; }
static bool shell_handle_text(solar_os_context_t *ctx, const char *text)
{ (void)ctx; (void)text; return false; }
static bool shell_handle_log_follow_event(solar_os_context_t *ctx, const solar_os_event_t *event)
{ (void)ctx; (void)event; return false; }
static bool shell_handle_watch_event(solar_os_context_t *ctx, const solar_os_event_t *event)
{ (void)ctx; (void)event; return false; }
static char *shell_trim_line(char *line) { return line; }
static bool shell_dispatch_line(solar_os_context_t *ctx, const char *line, bool add_history,
                                const char *source, size_t line_number);

static void solar_os_shell_io_printf(solar_os_shell_io_t *io, const char *format, ...)
{
    assert(!in_worker && io == &context.shell_session->io);
    const size_t length = strlen(io->output);
    va_list args;
    va_start(args, format);
    vsnprintf(io->output + length, sizeof(io->output) - length, format, args);
    va_end(args);
}

static void solar_os_shell_io_writeln(solar_os_shell_io_t *io, const char *text)
{ solar_os_shell_io_printf(io, "%s\n", text); }

static void solar_os_shell_io_write_len(solar_os_shell_io_t *io, const char *data, size_t length)
{ solar_os_shell_io_printf(io, "%.*s", (int)length, data); }

size_t strlcpy(char *dest, const char *source, size_t size)
{
    const size_t length = strlen(source);
    if (size != 0) {
        const size_t copied = length < size - 1 ? length : size - 1;
        memcpy(dest, source, copied);
        dest[copied] = '\0';
    }
    return length;
}

bool solar_os_shell_resolve_path_for_command(solar_os_context_t *ctx, solar_os_shell_io_t *io,
    const char *command, const char *arg, char *path, size_t capacity)
{
    (void)ctx; (void)io;
    if (strcmp(command, "sh") == 0) {
        return strlcpy(path, arg, capacity) < capacity;
    }
    assert(strcmp(arg, "setup.py") == 0);
    return strlcpy(path, "/flash/setup.py", capacity) < capacity;
}

static void solar_os_shell_diag_set_source(solar_os_shell_io_t *io, const char *source, size_t line)
{ io->diagnostic_source = source; io->diagnostic_line = line; }

static void solar_os_shell_diag_esp(solar_os_shell_io_t *io, const char *command,
    esp_err_t err, const char *detail, const char *usage)
{
    (void)usage;
    solar_os_shell_io_printf(io, "%s %d %s\n", command, err, detail);
}

static void solar_os_shell_diag_problem(solar_os_shell_io_t *io, const char *command,
    const char *problem, const char *usage, const char *detail)
{
    (void)usage; (void)detail;
    solar_os_shell_io_printf(io, "%s %s\n", command, problem);
}

static void solar_os_shell_diag_unexpected(solar_os_shell_io_t *io, const char *command,
    const char *argument, const char *usage)
{ solar_os_shell_diag_problem(io, command, argument, usage, NULL); }

static void solar_os_shell_diag_missing(solar_os_shell_io_t *io, const char *command,
    const char *argument, const char *usage)
{ solar_os_shell_diag_problem(io, command, argument, usage, NULL); }

static const char *solar_os_shell_error_text(esp_err_t err) { (void)err; return "error"; }
static void solar_os_shell_diag_invalid(solar_os_shell_io_t *io, const char *command,
    const char *argument, const char *value, const char *expected, const char *usage, bool quoted)
{
    (void)io; (void)command; (void)argument; (void)value; (void)expected;
    (void)usage; (void)quoted;
    assert(false);
}

esp_err_t solar_os_net_ping(const char *host, const solar_os_net_ping_options_t *options,
    solar_os_net_ping_event_fn_t on_event, void *event_arg,
    solar_os_net_ping_stop_fn_t stop, void *stop_arg, solar_os_net_ping_result_t *result)
{
    assert(in_worker && strcmp(host, "wintermute") == 0 && options->count == 30);
    assert(!stop(stop_arg));
    pings++;
    solar_os_net_ping_event_t reply = {.type = SOLAR_OS_NET_PING_REPLY, .seqno = 1,
        .bytes = 64, .ttl = 64, .elapsed_ms = 10, .from = "192.0.2.1"};
    on_event(&reply, event_arg);

    /* Interleave owner events while the command is still inside the network
     * call. The runtime can render progress and route the local APP_EXIT. */
    in_worker = false;
    solar_os_shell_session_t *session = context.shell_session;
    assert(solar_os_shell_session_event(&context, session, &tick));
    assert(strstr(session->io.output, "seq=1") && !strstr(session->io.output, "tx,"));
    solar_os_event_t key = {.type = SOLAR_OS_EVENT_CHAR, .data.ch = (char)cancel_key};
    assert(solar_os_shell_session_event(&context, session, &key));
    in_worker = true;

    assert(stop(stop_arg) == (cancel_key != 'x'));
    result->interrupted = stop(stop_arg);
    result->transmitted = result->received = 1;
    return ESP_OK;
}

#include "shell_work.inc"

esp_err_t solar_os_python_run(const solar_os_script_run_request_t *request,
    solar_os_script_run_result_t *result)
{
    assert(in_worker && request->context != &context && request->context->terminal == NULL
        && request->context->gfx == NULL && request->context->shell_session == NULL);
    assert(request->input_type == SOLAR_OS_SCRIPT_INPUT_FILE &&
           strcmp(request->input, "/flash/setup.py") == 0);
    assert(request->argc == 2 && strcmp(request->argv[0], request->input) == 0 &&
           strcmp(request->argv[1], "argument") == 0);
    python_runs++;
    const char output[] = "python output\n";
    assert(request->output_fn(output, strlen(output), request->output_user) == ESP_OK);
    *result = (solar_os_script_run_result_t){.success = true, .exit_code = 7};
    return ESP_OK;
}

static bool shell_dispatch_line(solar_os_context_t *ctx, const char *line, bool add_history,
                                const char *source, size_t line_number)
{
    assert(!add_history);
    ctx->shell_session->builtin_suppressed_prompt = false;
    if (strncmp(line, "sh ", 3) == 0) {
        const uint8_t depth = ctx->shell_session->script_depth;
        char *argv[] = {"sh", (char *)line + 3};
        cmd_sh(ctx, 2, argv);
        assert(ctx->shell_session->script_depth == depth + 1U);
        assert(!ctx->shell_session->work);
        return true;
    }
    if (strcmp(line, "python --headless setup.py argument") == 0) {
        char *argv[] = {"python", "--headless", "setup.py", "argument"};
        return shell_python_headless(ctx, 4, argv, source, line_number);
    }
    if (strcmp(line, "python setup.py") == 0) return false;
    assert(strncmp(line, "echo ", 5) == 0);
    if (strcmp(line + 5, "before")) {
        assert(ctx->shell_session->last_exit_code == 7);
    }
    solar_os_shell_io_writeln(ctx->shell_io, line + 5);
    return true;
}

int main(int argc, char **argv)
{
    assert(argc == 3);
    static const solar_os_shell_work_ops_t ops = {
        .state_size = sizeof(ping_work_t),
        .message_size = sizeof(solar_os_net_ping_event_t),
        .run = ping_run, .present = ping_present, .finish = ping_finish,
        .cancel_escape = true,
    };
    solar_os_shell_session_t session = {.io.kind = SOLAR_OS_SHELL_IO_KIND_TERMINAL};
    context.shell_session = &session;
    context.shell_io = &session.io;

    ping_work_t args = {.host = "wintermute", .options.count = 30};
    assert(solar_os_shell_start_work(&context, &ops, &args) == ESP_ERR_NOT_SUPPORTED);
    session.interactive_command = true;
    session.script_depth = 1;
    assert(solar_os_shell_start_work(&context, &ops, &args) == ESP_ERR_NOT_SUPPORTED);
    session.script_depth = 0;
    session.io.kind = SOLAR_OS_SHELL_IO_KIND_PORT;
    assert(solar_os_shell_start_work(&context, &ops, &args) == ESP_ERR_NOT_SUPPORTED);
    session.io.kind = SOLAR_OS_SHELL_IO_KIND_TERMINAL;

    const uint8_t keys[] = {SOLAR_OS_KEY_APP_EXIT, SOLAR_OS_KEY_ESCAPE, 0x03, 'x'};
    for (size_t i = 0; i < sizeof(keys); i++) {
        cancel_key = keys[i];
        session.io.output[0] = '\0';
        assert(solar_os_shell_start_work(&context, &ops, &args) == ESP_OK);
        assert(session.work && session.builtin_suppressed_prompt && pings == i);
        assert(solar_os_shell_session_event(&context, &session, &tick));
        assert(prompts == i && !*session.io.output);
        args.host[0] = 'X';
        run_task();
        args.host[0] = 'w';
        assert(solar_os_shell_session_event(&context, &session, &tick));
        assert(prompts == i + 1 && !session.work && allocations == 0 && commands == 0);
        assert((strstr(session.io.output, "ping: stopped") != NULL) == (cancel_key != 'x'));
        assert(strstr(session.io.output, "1 tx, 1 rx"));
    }

    fail_task = true;
    assert(solar_os_shell_start_work(&context, &ops, &args) == ESP_ERR_NO_MEM);
    assert(!session.work && !allocations);
    fail_task = false;

    cancel_key = 'x';
    session.io.output[0] = '\0';
    assert(solar_os_shell_start_work(&context, &ops, &args) == ESP_OK);
    run_task();
    solar_os_shell_session_poll_work(NULL, &session);
    assert(!session.work && session.prompt_on_resume && prompts == sizeof(keys));
    assert(strstr(session.io.output, "1 tx, 1 rx"));

    assert(solar_os_shell_start_work(&context, &ops, &args) == ESP_OK);
    solar_os_shell_work_release(session.work);
    session.work = NULL;
    run_task();
    assert(!allocations && prompts == sizeof(keys) && pings == sizeof(keys) + 1U);

    context.app = solar_os_shell_app();
    session.io.output[0] = '\0';
    session.interactive_command = false;
    char command[SHELL_INPUT_MAX];
    assert(snprintf(command, sizeof(command), "sh %s", argv[1]) < (int)sizeof(command));
    assert(!shell_execute_line(&context, command, false));
    assert(session.work && session.script_depth == 2 && python_runs == 0);
    assert(strcmp(session.io.output, "before\n") == 0);
    assert(solar_os_shell_session_event(&context, &session, &tick));
    assert(prompts == sizeof(keys) && session.script_depth == 2);
    run_task();
    assert(solar_os_shell_session_event(&context, &session, &tick));
    assert(strcmp(session.io.output, "before\npython output\nnested-after\nafter\n") == 0);
    assert(!session.work && !session.script && session.script_depth == 0 && !allocations);
    assert(prompts == sizeof(keys) + 1U && python_runs == 1);

    static const solar_os_app_t closed_app = {.name = "closed"};
    context.app = &closed_app;
    session.io.kind = SOLAR_OS_SHELL_IO_KIND_PORT;
    session.io.output[0] = '\0';
    assert(!solar_os_shell_run_script(&context, argv[1], "port startup", true));
    assert(session.work && session.script_depth == 2 && python_runs == 1);
    run_task();
    assert(solar_os_shell_session_event(&context, &session, &tick));
    assert(strcmp(session.io.output, "before\npython output\nnested-after\nafter\n") == 0);
    assert(!session.work && !session.script && session.script_depth == 0 && !allocations);

    /* A shell script without an interactive owner uses the worker synchronously. */
    context.app = NULL;
    session.io.kind = SOLAR_OS_SHELL_IO_KIND_NONE;
    session.io.output[0] = '\0';
    assert(solar_os_shell_run_script(&context, argv[1], "scheduled", true));
    assert(strcmp(session.io.output, "before\nnested-after\nafter\n") == 0);
    assert(!session.work && !session.script && session.script_depth == 0 && !allocations);
    assert(python_runs == 3);

    context.app = solar_os_shell_app();
    session.io.kind = SOLAR_OS_SHELL_IO_KIND_TERMINAL;
    session.io.output[0] = '\0';
    assert(!solar_os_shell_run_script(&context, argv[2], "foreground", true));
    assert(strcmp(session.io.output, "before\n") == 0);
    assert(!session.work && !session.script && session.script_depth == 0 && !allocations);
}
