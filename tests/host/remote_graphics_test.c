#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct { int id; } u8g2_t;
typedef struct { u8g2_t *u8g2; } solar_os_gfx_t;
typedef struct { solar_os_gfx_t *gfx; bool graphics_active; } solar_os_context_t;
typedef struct { solar_os_context_t ctx; bool display_held; } port_shell_state_t;
typedef struct { void (*stop)(solar_os_context_t *ctx); } solar_os_app_t;

static u8g2_t panel;
static unsigned holds, releases;
static bool display_known = true;

static solar_os_gfx_t *solar_os_context_gfx(const solar_os_context_t *ctx) { return ctx->gfx; }
static bool solar_os_context_graphics_active(const solar_os_context_t *ctx) { return ctx->graphics_active; }
static void solar_os_context_set_graphics_active(solar_os_context_t *ctx, bool active) { ctx->graphics_active = active; }
static bool solar_os_display_hold_terminal(const u8g2_t *u8g2, bool hold)
{
    assert(u8g2 == &panel);
    if (!display_known) return false;
    ++*(hold ? &holds : &releases);
    return true;
}
static void solar_os_app_stop(const solar_os_app_t *app, solar_os_context_t *ctx) { app->stop(ctx); }
static void stop_without_cleanup(solar_os_context_t *ctx) { (void)ctx; }

#include "hold.inc"

static void close_app(port_shell_state_t *state, const solar_os_app_t *app, bool was_active)
{
#include "close.inc"
}

int main(void)
{
    static const solar_os_app_t script = {.stop = stop_without_cleanup};
    solar_os_gfx_t gfx = {.u8g2 = &panel};
    port_shell_state_t state = {.ctx = {.gfx = &gfx}};

    /* A script that never drew does not touch the display. */
    close_app(&state, &script, true);
    assert(holds == 0 && releases == 0);

    /* Repeated begin and end calls hold and release the display once. */
    port_shell_hold_display(&state, true);
    port_shell_hold_display(&state, true);
    assert(holds == 1 && state.display_held);
    port_shell_hold_display(&state, false);
    port_shell_hold_display(&state, false);
    assert(releases == 1 && !state.display_held);

    /* A script closed while drawing never ended its graphics. */
    port_shell_hold_display(&state, true);
    solar_os_context_set_graphics_active(&state.ctx, true);
    close_app(&state, &script, false);
    assert(state.display_held && state.ctx.graphics_active);
    close_app(&state, &script, true);
    assert(holds == 2 && releases == 2 && !state.display_held && !state.ctx.graphics_active);

    /* Without a registered display, or any display, there is nothing to undo. */
    display_known = false;
    port_shell_hold_display(&state, true);
    assert(!state.display_held);
    state.ctx.gfx = NULL;
    port_shell_hold_display(&state, true);
    assert(!state.display_held && holds == 2 && releases == 2);
    return 0;
}
