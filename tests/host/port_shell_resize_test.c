#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

static int port_shells_lock;
#define portENTER_CRITICAL(lock) do { (void)(lock); } while (0)
#define portEXIT_CRITICAL(lock) do { (void)(lock); } while (0)
#define ESP_OK 0

typedef struct { int unused; } solar_os_context_t;
typedef struct { uint16_t cols, rows; } solar_os_shell_io_t;
typedef struct { solar_os_shell_io_t io; } solar_os_shell_session_t;
typedef struct solar_os_app { void (*resume)(solar_os_context_t *ctx); } solar_os_app_t;
typedef struct { const solar_os_app_t *app; bool started; } port_app_session_t;

typedef struct {
    solar_os_context_t ctx;
    solar_os_shell_session_t *session;
    port_app_session_t *active_app_session;
    bool used;
    bool dimensions_pending;
    uint16_t pending_cols;
    uint16_t pending_rows;
} port_shell_state_t;

static unsigned resumes, resets, clears;
static uint16_t cols_at_resume;
static solar_os_shell_session_t shell = {.io = {80, 24}};

static solar_os_shell_io_t *solar_os_shell_session_io(solar_os_shell_session_t *session) { return &session->io; }
static uint16_t solar_os_shell_io_cols(const solar_os_shell_io_t *io) { return io->cols; }
static uint16_t solar_os_shell_io_rows(const solar_os_shell_io_t *io) { return io->rows; }
static void solar_os_shell_io_set_dimensions(solar_os_shell_io_t *io, uint16_t cols, uint16_t rows)
{ io->cols = cols; io->rows = rows; }
static int solar_os_shell_io_clear(solar_os_shell_io_t *io) { (void)io; ++clears; return ESP_OK; }
static void port_shell_reset_terminal_state(port_shell_state_t *state) { (void)state; ++resets; }
static void solar_os_app_resume(const solar_os_app_t *app, solar_os_context_t *ctx) { app->resume(ctx); }
static void app_resume(solar_os_context_t *ctx) { (void)ctx; ++resumes; cols_at_resume = shell.io.cols; }

#include "resize.inc"

static void resize(port_shell_state_t *state, uint16_t cols, uint16_t rows)
{
    state->pending_cols = cols;
    state->pending_rows = rows;
    state->dimensions_pending = true;
    port_shell_apply_dimensions(state);
}

int main(void)
{
    static const solar_os_app_t drawing = {.resume = app_resume};
    static const solar_os_app_t plain = {0};
    port_shell_state_t state = {.session = &shell, .used = true};

    /* At the prompt the size is taken and nothing is drawn. */
    resize(&state, 100, 30);
    assert(shell.io.cols == 100 && shell.io.rows == 30 && resumes == 0 && clears == 0);

    /* A running app draws itself again, and already sees the new size. */
    port_app_session_t active = {.app = &drawing, .started = true};
    state.active_app_session = &active;
    resize(&state, 66, 24);
    assert(resumes == 1 && clears == 1 && resets == 1 && cols_at_resume == 66);

    /* The same size again, or no pending size, draws nothing. */
    resize(&state, 66, 24);
    port_shell_apply_dimensions(&state);
    assert(resumes == 1 && clears == 1);

    /* An app that is still starting, or cannot resume, is left alone. */
    active.started = false;
    resize(&state, 70, 24);
    active.started = true;
    active.app = &plain;
    resize(&state, 72, 24);
    assert(resumes == 1 && clears == 1 && shell.io.cols == 72);
    return 0;
}
