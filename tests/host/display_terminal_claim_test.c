#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "esp_err.h"
#include "../../src/services/solar_os_display_surface.h"
#define SOLAR_OS_DISPLAY_TARGET_NAME_MAX 16
#define SOLAR_OS_DISPLAY_TARGET_MAX 2
#define SOLAR_OS_DISPLAY_PRIMARY_TARGET "display0"
#define SOLAR_OS_DISPLAY_PRESENT_TEXT 0
#define TERM_STATUS_BAR_HEIGHT 16
#define portENTER_CRITICAL(lock) assert(pthread_mutex_lock(lock) == 0)
#define portEXIT_CRITICAL(lock) assert(pthread_mutex_unlock(lock) == 0)
#define portMAX_DELAY UINT32_MAX
#define pdTRUE 1
typedef pthread_mutex_t *SemaphoreHandle_t;
static atomic_bool hold_waiting, hold_returned;
static int xSemaphoreTake(SemaphoreHandle_t mutex, uint32_t wait)
{
    assert(wait == portMAX_DELAY);
    int result = pthread_mutex_trylock(mutex);
    if (result == EBUSY) {
        atomic_store(&hold_waiting, true);
        result = pthread_mutex_lock(mutex);
    }
    assert(result == 0);
    return pdTRUE;
}
static void xSemaphoreGive(SemaphoreHandle_t mutex)
{
    assert(pthread_mutex_unlock(mutex) == 0);
}
typedef struct { int id; } u8g2_t;
typedef unsigned u8g2_uint_t;
typedef uint16_t solar_os_terminal_cell_t;
typedef struct { char name[16], owner[32]; u8g2_t *u8g2; bool epaper, ready; } solar_os_display_target_t;
typedef struct {
    bool active,terminal_blocked,orientation_locked;
    struct {unsigned orientation_degrees;} terminal_profile;
    uint32_t terminal_epoch, generation;
    uint8_t terminal_holds;
    unsigned claim_refs, refs;
    SemaphoreHandle_t terminal_render_mutex;
    solar_os_display_target_t target;
    int gfx;
} display_target_slot_t;
typedef struct {unsigned orientation_degrees;} solar_os_terminal_profile_t;
static display_target_slot_t display_targets[2];
static pthread_mutex_t display_targets_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t render_mutexes[2] = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER};
static bool display_target_name_valid(const char *name,size_t max) {return name&&*name&&strlen(name)<max;}
static bool display_owner_valid(const char *owner) {return owner&&*owner&&strlen(owner)<32;}
static void *solar_os_gfx_detach_surface_storage(int *gfx) {(void)gfx;return NULL;}
static void display_init_slot_gfx(display_target_slot_t *slot) {(void)slot;}
static void solar_os_memory_free(void *data) {assert(!data);}
static bool recycle_target;
static bool display_snapshot_slot(size_t index, uint32_t generation, solar_os_display_target_t *out)
{
    assert(index < SOLAR_OS_DISPLAY_TARGET_MAX && display_targets[index].generation == generation);
    *out = display_targets[index].target;
    if (recycle_target) ++display_targets[index].generation;
    return true;
}

#if !defined(__APPLE__)
static size_t strlcpy(char *out, const char *value, size_t capacity)
{
    size_t length = strlen(value);
    if (capacity) {
        size_t copied = length < capacity - 1 ? length : capacity - 1;
        memcpy(out, value, copied);
        out[copied] = 0;
    }
    return length;
}
#endif

#define SOLAR_OS_DISPLAY_CLAIM_BLOCK_TERMINAL (1U << 0)
#define SOLAR_OS_DISPLAY_CLAIM_LOCK_ORIENTATION (1U << 1)
#include "display_terminal_policy.inc"
typedef enum { SOLAR_OS_TERMINAL_CURSOR_BLOCK, SOLAR_OS_TERMINAL_CURSOR_UNDERSCORE }
    solar_os_terminal_cursor_shape_t;
typedef struct {
    u8g2_t *u8g2;
    bool dirty,render_valid,status_bar_visible,footer_enabled,cursor_visible;
    bool rendered_cursor_on,rendered_cursor_blink;
    solar_os_terminal_cursor_shape_t rendered_cursor_shape;
    uint32_t rendered_display_epoch,rendered_profile_hash,rendered_status_hash,rendered_footer_hash;
    uint32_t rendered_font_pack_generation;
    uint32_t rendered_row_hash[1],inverse[1][1];
    unsigned baseline_offset,line_height,char_width,cursor_row,cursor_col,status_bar_height;
} solar_os_terminal_t;
static unsigned clears,status_paints,presents,fake_status_hash=1;
static bool check_handoff;
static pthread_t hold_thread;

static void *hold_display(void *canvas)
{
    assert(solar_os_display_hold_terminal(canvas, true));
    atomic_store(&hold_returned, true);
    return NULL;
}
static void ignore(const void *first,...) {(void)first;}
#define terminal_apply_settings ignore
#define u8g2_SetFontMode ignore
#define u8g2_SetFontPosBaseline ignore
#define u8g2_SetDrawColor ignore
#define terminal_set_draw_color ignore
#define u8g2_DrawBox ignore
#define u8g2_DrawHLine ignore
#define solar_os_canvas_box ignore
#define solar_os_canvas_hline ignore
#define terminal_clear_text_row ignore
#define terminal_draw_line ignore
#define terminal_draw_vrules ignore
#define terminal_draw_footer ignore
#define terminal_text_scale(t) ((void)(t),1)
#define terminal_render_profile_hash(t,u) ((void)(t),(void)(u),1U)
#define terminal_render_status_hash(t) ((void)(t),fake_status_hash)
#define terminal_render_footer_hash(t) ((void)(t),1U)
#define terminal_render_row_hash(t,r,c,s) ((void)(t),(void)(r),(void)(c),(void)(s),1U)
#define terminal_wake_cursor(t) ((t)->dirty=true)
#define terminal_cursor_is_drawn(t,b) ((void)(t),(void)(b),false)
#define terminal_rows(t) ((void)(t),0U)
#define terminal_cols(t) ((void)(t),0U)
#define terminal_display_line(t,r,b,i,u,v) (ignore(t,r,b,i,u,v),(const uint16_t *)NULL)
#define solar_os_terminal_is_scrolled_back(t) ((void)(t),false)
#define cursor_x_position(t) ((void)(t),0)
#define terminal_cell_top_y(t,r) ((void)(t),(void)(r),0)
#define terminal_inverse_get(t,c) ((void)(t),(void)(c),false)
#define u8g2_GetDisplayWidth(u) ((void)(u),400)
#define u8g2_GetDisplayHeight(u) ((void)(u),300)
static void u8g2_ClearBuffer(u8g2_t *u)
{
    ++clears;
    if (check_handoff) {
        assert(pthread_create(&hold_thread, NULL, hold_display, u) == 0);
        while (!atomic_load(&hold_waiting) && !atomic_load(&hold_returned)) sched_yield();
        assert(atomic_load(&hold_waiting) && !atomic_load(&hold_returned));
        /* A different display can still render while the first is locked. */
        int slot;
        assert(solar_os_display_terminal_begin_draw(display_targets[1].target.u8g2, NULL, &slot));
        solar_os_display_terminal_end_draw(slot);
    }
}
static void terminal_draw_status_bar(solar_os_terminal_t *t,u8g2_t *u) {(void)t;(void)u;++status_paints;}
static void solar_os_display_present(u8g2_t *u,int mode)
{
    (void)u;
    (void)mode;
    if (check_handoff) assert(!atomic_load(&hold_returned));
    ++presents;
}
static solar_os_display_rect_t solar_os_display_canvas_rect(u8g2_t *u)
{ (void)u;return (solar_os_display_rect_t){0,0,400,300}; }
static void solar_os_display_present_regions(u8g2_t *u,int mode,
    const solar_os_display_rect_t *areas,size_t count)
{ assert(areas && count==3);solar_os_display_present(u,mode); }
static void solar_os_terminal_get_cursor_preference_for_display(const u8g2_t *u8g2,
    solar_os_terminal_cursor_shape_t *shape,bool *blink)
{ (void)u8g2; *shape=SOLAR_OS_TERMINAL_CURSOR_BLOCK; *blink=false; }
static uint32_t solar_os_font_pack_generation(void) { return 0; }
#include "terminal_draw_policy.inc"
int main(void) {
    u8g2_t screens[3]={{0},{1},{2}};
    for(unsigned i=0;i<2;++i) {
        display_targets[i].target.u8g2=&screens[i];
        display_targets[i].terminal_render_mutex=&render_mutexes[i];
    }
    strcpy(display_targets[0].target.name,"display0");
    strcpy(display_targets[1].target.name,"display1");
    display_targets[0].target.epaper=true;
    assert(!solar_os_display_is_epaper(NULL));
    assert(!solar_os_display_is_epaper(&screens[0]));
    for(unsigned i=0;i<2;++i)display_targets[i].active=true;
    assert(solar_os_display_is_epaper(NULL));
    assert(solar_os_display_is_epaper(&screens[0]));
    assert(!solar_os_display_is_epaper(&screens[1]));
    assert(!solar_os_display_is_epaper(&screens[2]));
    display_targets[0].active=false;
    assert(!solar_os_display_is_epaper(NULL));
    assert(!solar_os_display_is_epaper(&screens[0]));
    display_targets[0].active=true;
    solar_os_terminal_t terminal={.u8g2=&screens[0],.dirty=true,.status_bar_visible=true};
    assert(solar_os_terminal_needs_draw(&terminal));solar_os_terminal_draw(&terminal);
    assert(clears==1&&status_paints==1&&presents==1&&!solar_os_terminal_needs_draw(&terminal));
    assert(solar_os_display_set_terminal_blocked("display0","jet",true)==ESP_ERR_INVALID_STATE);
    display_targets[0].claim_refs=2;strcpy(display_targets[0].target.owner,"jet");
    assert(solar_os_display_set_terminal_blocked("display0","other",true)==ESP_ERR_INVALID_STATE);
    assert(solar_os_display_set_orientation_locked("display0","other",true)==ESP_ERR_INVALID_STATE);
    const uint32_t mask = SOLAR_OS_DISPLAY_CLAIM_BLOCK_TERMINAL | SOLAR_OS_DISPLAY_CLAIM_LOCK_ORIENTATION;
    assert(solar_os_display_set_claim_policy("display0", "jet", mask, mask)==ESP_OK);
    assert(solar_os_display_set_claim_policy("display0", "jet", mask, 0x80)==ESP_ERR_INVALID_ARG);
    solar_os_terminal_profile_t same={0},rotated={90};
    assert(display_profile_orientation_allowed(&display_targets[0],&same));
    assert(!display_profile_orientation_allowed(&display_targets[0],&rotated));
    assert(solar_os_display_set_orientation_locked("display0","jet",false)==ESP_OK);
    assert(!solar_os_display_terminal_draw_state(&screens[0], NULL));
    assert(display_profile_orientation_allowed(&display_targets[0],&rotated));
    assert(solar_os_display_set_terminal_blocked("display0","jet",true)==ESP_OK);
    assert(solar_os_display_terminal_draw_state(&screens[1],NULL));
    assert(solar_os_display_terminal_draw_state(&screens[2],NULL));
    assert(!solar_os_terminal_needs_draw(&terminal));
    terminal.dirty=true;++fake_status_hash;
    for(unsigned i=0;i<100;++i)solar_os_terminal_draw(&terminal);
    assert(clears==1&&status_paints==1&&presents==1&&terminal.dirty);
    assert(solar_os_display_release("display0","jet")==ESP_OK);
    assert(!solar_os_display_terminal_draw_state(&screens[0],NULL));
    assert(solar_os_display_release("display0","jet")==ESP_OK);
    assert(solar_os_terminal_needs_draw(&terminal));solar_os_terminal_draw(&terminal);
    assert(clears==2&&status_paints==2&&presents==2&&!terminal.dirty);
    display_targets[0].claim_refs=1;strcpy(display_targets[0].target.owner,"jet");
    assert(solar_os_display_set_terminal_blocked("display0","jet",true)==ESP_OK);
    assert(solar_os_display_set_terminal_blocked("display0","jet",false)==ESP_OK);
    /* Even a short stream with no terminal changes needs a complete repaint. */
    assert(!terminal.dirty&&solar_os_terminal_needs_draw(&terminal));
    solar_os_terminal_draw(&terminal);assert(clears==3&&presents==3);
    assert(solar_os_display_release("display0", "jet") == ESP_OK);
    /* Holds pause painting without a claim, and the last release repaints. */
    assert(solar_os_display_hold_terminal(&screens[0], true));
    assert(solar_os_display_hold_terminal(&screens[0], true));
    assert(display_targets[0].refs == 2);
    terminal.dirty = true;
    solar_os_terminal_draw(&terminal);
    assert(!solar_os_terminal_needs_draw(&terminal) && presents == 3);
    assert(solar_os_display_terminal_draw_state(&screens[1], NULL));
    assert(solar_os_display_hold_terminal(&screens[0], false));
    assert(display_targets[0].refs == 1);
    assert(!solar_os_terminal_needs_draw(&terminal));
    terminal.dirty = false;
    assert(solar_os_display_hold_terminal(&screens[0], false));
    assert(display_targets[0].refs == 0);
    assert(solar_os_terminal_needs_draw(&terminal));
    solar_os_terminal_draw(&terminal);
    assert(clears == 4 && presents == 4 && !solar_os_terminal_needs_draw(&terminal));
    assert(!solar_os_display_hold_terminal(&screens[0], false));
    assert(!solar_os_display_hold_terminal(NULL, true));
    int slot;
    uint32_t epoch;
    assert(solar_os_display_terminal_begin_draw(&screens[2], &epoch, &slot) && slot == -1 && epoch == 0);
    solar_os_display_terminal_end_draw(slot);

    /* A remote graphics begin during a terminal render must wait until the
     * framebuffer has been painted and presented before taking the hold. */
    terminal.render_valid = false;
    terminal.dirty = true;
    check_handoff = true;
    solar_os_terminal_draw(&terminal);
    check_handoff = false;
    assert(pthread_join(hold_thread, NULL) == 0);
    assert(atomic_load(&hold_returned) && presents == 5 && display_targets[0].refs == 1);
    assert(!solar_os_terminal_needs_draw(&terminal));
    solar_os_terminal_draw(&terminal);
    assert(presents == 5);
    assert(solar_os_display_hold_terminal(&screens[0], false));
    assert(display_targets[0].refs == 0 && solar_os_terminal_needs_draw(&terminal));
    solar_os_terminal_draw(&terminal);
    assert(presents == 6 && clears == 6 && !solar_os_terminal_needs_draw(&terminal));

    display_targets[0].target.ready = true;
    recycle_target = true;
    assert(solar_os_display_claim("display0", "fresh", NULL, 0) == ESP_ERR_NOT_FOUND);
    assert(!display_targets[0].claim_refs && !display_targets[0].target.owner[0]);
    recycle_target = false;
    assert(solar_os_display_claim("display0", "fresh", NULL, 0) == ESP_OK);
    assert(display_targets[0].claim_refs == 1 && !strcmp(display_targets[0].target.owner, "fresh"));
    assert(solar_os_display_release("display0", "fresh") == ESP_OK);
    puts("Display claims exclude terminal/status paints and restore a full terminal frame");
}
