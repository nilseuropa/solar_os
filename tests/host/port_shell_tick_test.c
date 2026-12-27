#include <assert.h>
#include <stdbool.h>
#include <inttypes.h>
#include <stdint.h>
#include <string.h>

typedef struct { int unused; } solar_os_tick_stats_t;


#define PORT_SHELL_TICK_MS 100U
#define SOLAR_OS_TICK_DEADLINE_DEFAULT_MS 25U
#define SOLAR_OS_LOGI(...) ((void)0)
#define SOLAR_OS_LOGW(...) ((void)0)
static int port_shells_lock;

typedef enum { SOLAR_OS_EVENT_TICK = 1, SOLAR_OS_EVENT_CHAR = 2 } solar_os_event_type_t;
typedef struct { solar_os_event_type_t type; union { uint32_t tick_ms; } data; } solar_os_event_t;

typedef struct solar_os_app {
    const char *name;
    uint32_t tick_interval_ms;
    uint32_t tick_deadline_ms;
    bool (*event)(void *ctx, const solar_os_event_t *event);
} solar_os_app_t;

typedef struct { int unused; } solar_os_context_t;
typedef struct { int unused; } solar_os_shell_session_t;
typedef struct { const solar_os_app_t *app; solar_os_tick_stats_t tick_stats; } port_app_session_t;

typedef struct {
    solar_os_context_t ctx;
    solar_os_shell_session_t *session;
    port_app_session_t *active_app_session;
    const solar_os_app_t *tick_app;
    solar_os_tick_stats_t tick_stats;
} port_shell_state_t;

static bool tick_due;
static bool shell_event_result;
static bool app_event_result;
static unsigned app_events;
static bool app_event(void *ctx, const solar_os_event_t *event);
static solar_os_shell_session_t shell_session;
static const solar_os_app_t shell_app = {.name = "shell"};
static const solar_os_app_t foreground_app = {.name = "tui", .event = app_event};

#define portENTER_CRITICAL(lock) do { (void)(lock); } while (0)
#define portEXIT_CRITICAL(lock) do { (void)(lock); } while (0)
#define TAG "tick-test"

static const solar_os_app_t *solar_os_shell_app(void) { return &shell_app; }
static uint32_t solar_os_app_tick_interval_ms(const solar_os_app_t *app,
                                               uint32_t fallback)
{ return app->tick_interval_ms != 0 ? app->tick_interval_ms : fallback; }
static void solar_os_tick_stats_reset(solar_os_tick_stats_t *stats) { memset(stats, 0, sizeof(*stats)); }
static bool solar_os_tick_due(solar_os_tick_stats_t *stats,
                              uint32_t interval, uint32_t deadline,
                              uint32_t def_interval, uint32_t def_deadline,
                              uint32_t now)
{
    (void)stats; (void)interval; (void)deadline; (void)def_interval;
    (void)def_deadline; (void)now;
    return tick_due;
}
static int64_t solar_os_tick_begin(void) { return 1; }
static bool solar_os_tick_end(solar_os_tick_stats_t *stats, int64_t started)
{ (void)stats; (void)started; return false; }
static bool solar_os_tick_should_log_miss(const solar_os_tick_stats_t *stats)
{ (void)stats; return false; }
static bool solar_os_shell_session_event(solar_os_context_t *ctx,
                                          solar_os_shell_session_t *session,
                                          const solar_os_event_t *event)
{ (void)ctx; (void)session; (void)event; return shell_event_result; }
static bool app_event(void *ctx, const solar_os_event_t *event)
{ (void)ctx; (void)event; ++app_events; return app_event_result; }

static bool solar_os_app_event(const solar_os_app_t *app,
                               solar_os_context_t *ctx,
                               const solar_os_event_t *event)
{ (void)app; return app->event(ctx, event); }

#include "tick.inc"

int main(void)
{
    port_shell_state_t state = {.session = &shell_session};
    const solar_os_app_t *saved_tick_app = state.tick_app;

    tick_due = false;
    assert(!port_shell_send_tick(&state, 0));

    tick_due = true;
    shell_event_result = false;  /* idle shell tick: handled == false */
    assert(!port_shell_send_tick(&state, 100));

    shell_event_result = true;   /* async work/watch/log tick */
    assert(port_shell_send_tick(&state, 200));

    port_app_session_t active = {.app = &foreground_app};
    state.active_app_session = &active;
    app_event_result = true;
    assert(!port_shell_send_tick(&state, 300));
    assert(app_events == 1);

    (void)saved_tick_app;
    return 0;
}
