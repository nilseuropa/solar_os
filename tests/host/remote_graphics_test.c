#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct { int id; } u8g2_t;
typedef struct { u8g2_t *u8g2; } solar_os_gfx_t;
typedef struct { solar_os_gfx_t *gfx; bool graphics_active; } solar_os_context_t;
typedef struct { solar_os_context_t ctx; const u8g2_t *held_display; } port_shell_state_t;
typedef struct { void (*stop)(solar_os_context_t *ctx); } solar_os_app_t;

static u8g2_t panel, external_panel = {.id = 1};
static unsigned holds[2], releases[2];
static bool display_known = true;

static bool solar_os_context_graphics_active(const solar_os_context_t *ctx) { return ctx->graphics_active; }
static void solar_os_context_set_graphics_active(solar_os_context_t *ctx, bool active) { ctx->graphics_active = active; }
static bool solar_os_display_hold_terminal(const u8g2_t *u8g2, bool hold)
{
    assert(u8g2 == &panel || u8g2 == &external_panel);
    if (!display_known) return false;
    ++*(hold ? &holds[u8g2->id] : &releases[u8g2->id]);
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
    solar_os_gfx_t named_gfx = {.u8g2 = &panel};
    solar_os_gfx_t external_gfx = {.u8g2 = &external_panel};
    port_shell_state_t state = {.ctx = {.gfx = &gfx}};

    /* A script that never drew does not touch the display. */
    close_app(&state, &script, true);
    assert(holds[0] == 0 && releases[0] == 0);

    /* A named display may use a different gfx wrapper for the same canvas. */
    port_shell_hold_display(&state, &named_gfx);
    port_shell_hold_display(&state, &gfx);
    assert(holds[0] == 1 && state.held_display == &panel);
    port_shell_hold_display(&state, NULL);
    port_shell_hold_display(&state, NULL);
    assert(releases[0] == 1 && !state.held_display);

    /* Changing targets releases the old canvas and holds the actual new one. */
    port_shell_hold_display(&state, &gfx);
    port_shell_hold_display(&state, &external_gfx);
    assert(holds[0] == 2 && releases[0] == 2);
    assert(holds[1] == 1 && state.held_display == &external_panel);
    port_shell_hold_display(&state, NULL);
    assert(releases[1] == 1 && !state.held_display);

    /* A script closed while drawing never ended its graphics. */
    port_shell_hold_display(&state, &named_gfx);
    solar_os_context_set_graphics_active(&state.ctx, true);
    close_app(&state, &script, false);
    assert(state.held_display == &panel && state.ctx.graphics_active);
    state.ctx.gfx = NULL;
    close_app(&state, &script, true);
    assert(holds[0] == 3 && releases[0] == 3 && !state.held_display && !state.ctx.graphics_active);

    /* A named target is usable even if the context has no borrowed display. */
    port_shell_hold_display(&state, &named_gfx);
    assert(holds[0] == 4 && state.held_display == &panel);
    port_shell_hold_display(&state, NULL);
    assert(releases[0] == 4 && !state.held_display);

    /* Without a registered display, or any display, there is nothing to undo. */
    display_known = false;
    port_shell_hold_display(&state, &named_gfx);
    assert(!state.held_display);
    port_shell_hold_display(&state, NULL);
    assert(!state.held_display && holds[0] == 4 && releases[0] == 4);
    return 0;
}
