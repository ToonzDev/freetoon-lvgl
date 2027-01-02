/*
 * Screen stack for navigation + idle controller for auto-dim.
 *
 * Screens cache themselves: each screen_*_create returns the same lv_obj
 * on repeat calls, so push/pop is cheap and state survives navigation.
 *
 * Idle behavior: ui_mark_activity() records lv_tick_get(); ui_idle_tick()
 * is polled from the main loop and, after settings.auto_dim_seconds of no
 * activity, pushes the dim screen and lowers the backlight.
 */
#include "notify_ext.h"
#include "screens.h"
#include "settings.h"
#include "backlight.h"
#include "boxtalk.h"
#include "setpoint_hold.h"
#include "calendar.h"
#include "quit_now.h"
#include "hist_shadow.h"       /* hist_shadow_stop before a restart */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "clock_studio.h"     /* cs_close_settings: every build, not only SIM */
#include "energy_prices.h"    /* ep_tick */
#include "thermo_quick.h"     /* thermo_quick_tick */
#include "layout.h"            /* g_dim_blocks: the radar block */
#include "anim_overlay.h"      /* anim_overlay_is_active */

#define STACK_MAX 8
static lv_obj_t * stack[STACK_MAX];
/* owned[i]: stack[i] was pushed with ui_push_owned() — a screen built fresh
 * on every open. The stack deletes it once it leaves the stack (back,
 * auto-home collapse), so its LV_EVENT_DELETE handler can free timers and
 * per-screen data. Singleton screens (home, settings, dim, ...) use plain
 * ui_push() and are never deleted here. */
static unsigned char owned[STACK_MAX];
static int sp = 0;

/* Delete an owned screen that has just left the stack. Async: we may be
 * inside one of its own event callbacks (its back button), and the screen
 * must no longer be the active one — callers load the new screen first. */
static void release_screen(lv_obj_t * scr, int was_owned) {
    if (!scr || !was_owned) return;
    for (int i = 0; i < sp; i++) if (stack[i] == scr) return;   /* still in use */
    if (scr == lv_scr_act()) return;
    lv_obj_del_async(scr);
}

/* Request a clean UI restart. Drops a marker so ui_launcher.sh's crash-loop
 * guard doesn't mistake this intentional _exit(0) for a crash (3 fast exits
 * in 120 s otherwise force the qt-gui fallback — which bit the layout editor's
 * Save/preset/restart round-trips). Then flush + exit; init respawns the
 * launcher, which re-launches toonui with the freshly saved cfg/layout. */
#define UI_RESTART_MARKER "/var/volatile/tmp/toonui_restart"
#ifdef SIM
int sim_no_restart = 0;   /* sim `closetest`: random taps may hit a restart button; count it, keep running */
int sim_restarts = 0;
void ui_request_restart(void) {
    if (sim_no_restart) { sim_restarts++; return; }
    fprintf(stderr, "[sim] UI restart requested — exiting with code 42 to respawn\n");
    fflush(stderr);
    _exit(42);
}
void ui_request_reboot(void) {
    if (sim_no_restart) { sim_restarts++; return; }
    fprintf(stderr, "[sim] device reboot requested — exiting\n");
    fflush(stderr);
    _exit(0);
}
#else
void ui_request_restart(void) {
    hist_shadow_stop();               /* own history store: everything to flash (#121) */
    FILE * f = fopen(UI_RESTART_MARKER, "w");
    if (f) fclose(f);
    quit_now(0);
}
void ui_request_reboot(void) {
    hist_shadow_stop();               /* own history store: everything to flash (#121) */
    fprintf(stderr, "[system] device reboot requested — syncing and rebooting\n");
    flush_log();
    sync();
    system("/sbin/reboot 2>/dev/null || reboot");
    _exit(0);
}
#endif

/* The homes the user can pick (settings.home_theme is the index). Each is a
 * singleton screen with its own create and destroy; ui_stack.c needs nothing
 * else about them, so another home is one more line here. Only the chosen home
 * is kept in memory (see ui_apply_home_theme). */
typedef struct {
    lv_obj_t * (*create)(void);
    void       (*destroy)(void);
} home_ops_t;
static const home_ops_t HOMES[] = {
    { screen_home_create,       screen_home_destroy       },   /* 0: freetoon dark tile dashboard */
    { screen_home_stock_create, screen_home_stock_destroy },   /* 1: stock light tile carousel */
};
#define N_HOMES ((int)(sizeof HOMES / sizeof HOMES[0]))

static int home_index(void) {
    return (settings.home_theme >= 0 && settings.home_theme < N_HOMES) ? settings.home_theme : 0;
}

/* Switch the home screen between the homes live, no restart: build the wanted
 * one, swap it in as the stack base and, if home is the visible screen, load it.
 * The other homes are then freed (screen, widgets and refresh timer); the next
 * switch builds them again, which takes a moment. */
void ui_apply_home_theme(void) {
    int want = home_index();
    lv_obj_t * target = HOMES[want].create();
    if (sp > 0 && stack[0] != target) {
        stack[0] = target;
        if (sp == 1) lv_scr_load(target);   /* only swap on-screen if home is showing */
    }
    for (int i = 0; i < N_HOMES; i++)
        if (i != want) HOMES[i].destroy();
}

/* Rebuild the freetoon home screen live when tile light-mode is toggled */
void ui_refresh_home(void) {
    if (home_index() == 0) {
        screen_home_destroy();
        lv_obj_t * target = screen_home_create();
        if (sp > 0) {
            stack[0] = target;
            if (sp == 1) lv_scr_load(target);
        }
    }
}

void ui_refresh_theme(void) {
    ui_refresh_home();
}

static uint32_t last_activity_ms = 0;
static int      is_dimmed = 0;
static void     set_dim_timers(int dimmed);
static int      is_black_screen = 0;

static lv_obj_t * scr_black = NULL;

static void on_black_wake_tap(lv_event_t * e) {
    (void)e;
    ui_wake_now();
}

lv_obj_t * screen_black_create(void) {
    if (scr_black) return scr_black;
    scr_black = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_black, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(scr_black, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr_black, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(scr_black, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(scr_black, on_black_wake_tap, LV_EVENT_CLICKED, NULL);
    return scr_black;
}

static inline int is_sleep_or_away(void) {
    return (toon_state.active_state == 2 || toon_state.active_state == 3);
}
/* Dimmed = screen off (black, backlight 0)? Always with dim_home_black
 * ("Dim scherm altijd uit": never the dim screen, whatever the program),
 * else in Slapen / Weg with dim_sleep_away_black. */
static int want_black(void) {
    if (settings.dim_home_black) return 1;
    if (settings.dim_sleep_away_black && is_sleep_or_away()) return 1;
    return 0;
}

static void push_impl(lv_obj_t * scr, int own) {
    if (!scr) return;
    if (sp >= STACK_MAX) {
        /* Full stack: an owned screen nobody will ever pop would leak. */
        if (own) lv_obj_del_async(scr);
        return;
    }
    owned[sp] = (unsigned char)own;
    stack[sp++] = scr;
    lv_scr_load(scr);
}

void ui_push(lv_obj_t * scr)       { push_impl(scr, 0); }

/* 1 while `scr` is on the navigation stack: on show, or covered by a screen
 * pushed on top of it (a detail screen, the dim screen). */
int ui_stack_has(lv_obj_t * scr) {
    for (int i = 0; scr && i < sp; i++) if (stack[i] == scr) return 1;
    return 0;
}
void ui_push_owned(lv_obj_t * scr) { push_impl(scr, 1); }

void ui_pop(void) {
    if (sp <= 1) return;
    sp--;
    lv_obj_t * gone = stack[sp];
    int gone_owned = owned[sp];
    owned[sp] = 0;
    lv_scr_load(stack[sp - 1]);
    release_screen(gone, gone_owned);
}

/* Back to the home screen: pop everything above it. */
void ui_go_home(void) {
    while (sp > 1) ui_pop();
}

static volatile int wake_pending = 0;
static uint32_t     dim_suppress_wake_until = 0;

void ui_mark_activity(void) {
    last_activity_ms = lv_tick_get();
    /* Any touch while dimmed queues a wake. The actual pop+lv_scr_load
       runs from ui_idle_tick (main-loop context) so we never mutate the
       screen stack from inside an LVGL event dispatch. */
    if (is_dimmed) {
        if (lv_tick_get() < dim_suppress_wake_until) return;
        wake_pending = 1;
    }
}

/* What to do once a wake is done (ui_wake_then), on the UI thread; NULL = nothing. */
static void (*wake_then_fn)(void) = NULL;
void ui_wake_then(void (*fn)(void)) {
    wake_then_fn = fn;
    wake_pending = 1;
}

void ui_wake_now(void) {
    wake_pending = 1;
}

void ui_dim_now(void) {
    if (is_dimmed) return;
    fprintf(stderr, "[ui] manual dim request (gear long-press)\n");
    screen_calendar_close();
    screen_waste_close();
    screen_home_dismiss_modals();
    screen_settings_close_modals();
    screen_layout_editor_close_unchanged();
    cs_close_settings();
    if (want_black()) {
        backlight_set(0);
        ui_push(screen_black_create());
        is_black_screen = 1;
    } else {
        backlight_set(settings.dim_brightness);
        ui_push(screen_dim_create());
        is_black_screen = 0;
    }
    is_dimmed = 1;
    set_dim_timers(1);
    wake_pending = 0;
    wake_then_fn = NULL;               /* a leftover never fires on a later, ordinary wake */
    dim_suppress_wake_until = lv_tick_get() + 600; /* ignore lingering touch while releasing */
    lv_indev_t * id = lv_indev_get_next(NULL);
    while (id) {
        lv_indev_wait_release(id);
        id = lv_indev_get_next(id);
    }
    lv_obj_add_flag(lv_layer_top(), LV_OBJ_FLAG_HIDDEN);
}

int ui_is_dimmed(void) {
    return is_dimmed;
}

/* While the dim (or black) screen is up nothing moves faster than the 1 s
   clock, yet LVGL still runs the display refresh timer every 20 ms and polls
   the touchscreen every 30 ms. Each of those wakes the CPU, which keeps the
   Toon 1's i.MX27 out of its idle state and warms the case right next to the
   room-temperature sensor (the reading drifts ~0.5 C up after a restart).
   Slow both timers to 1 s while dimmed (the dim screen changes at most once
   a second) and restore the defaults on wake. A touch is not delayed: the
   main loop waits on the touchscreen itself while dimmed and runs the read
   timer as soon as it fires (see main.c). An animation that plays on the
   dim screen (anim_overlay with "also when dimmed", an animated radar block)
   needs the normal frame rate: only then are the timers left alone. That
   follows the animation itself, not its setting: with "animations also when
   dimmed" on, the dim screen used to keep every timer at full rate all the
   time (~115 wake-ups/s; a Toon 2 on ReToon, 2026-12-10) for an animation
   that plays a few times a year. */
#define DIM_REFR_PERIOD_MS  1000
#define DIM_INDEV_PERIOD_MS 1000
/* FreeToon's own timers (home-screen refresh, animation queue 50 ms, HA
   command queue 100 ms, doorbell watch 200 ms, ...) keep running under the
   dim screen too, each at its own phase, and still woke the Toon 1 ~90x/s.
   While dimmed, stretch every timer shorter than DIM_APP_MIN_PERIOD_MS to
   that period and put the original back on wake. A timer created while
   dimmed keeps its own period; one deleted while dimmed is simply not found
   on restore. */
#define DIM_APP_MIN_PERIOD_MS 1000
#define DIM_MAX_STRETCHED      64
static struct { lv_timer_t * t; uint32_t period; } stretched[DIM_MAX_STRETCHED];
static int n_stretched = 0;

static void stretch_app_timers(lv_timer_t * skip_a, lv_timer_t * skip_b) {
    n_stretched = 0;
    for (lv_timer_t * t = lv_timer_get_next(NULL); t; t = lv_timer_get_next(t)) {
        if (t == skip_a || t == skip_b) continue;
        if (t->period >= DIM_APP_MIN_PERIOD_MS) continue;
        if (n_stretched >= DIM_MAX_STRETCHED) break;
        stretched[n_stretched].t = t;
        stretched[n_stretched].period = t->period;
        n_stretched++;
        lv_timer_set_period(t, DIM_APP_MIN_PERIOD_MS);
    }
}

static void restore_app_timers(void) {
    for (int i = 0; i < n_stretched; i++) {
        for (lv_timer_t * t = lv_timer_get_next(NULL); t; t = lv_timer_get_next(t)) {
            if (t == stretched[i].t) {
                if (t->period == DIM_APP_MIN_PERIOD_MS)   /* not changed meanwhile */
                    lv_timer_set_period(t, stretched[i].period);
                break;
            }
        }
    }
    n_stretched = 0;
}

/* 1 while something on the dim screen animates (see above). */
static int dim_animating(void) {
    if (is_black_screen) return 0;             /* backlight off: nothing to see */
    if (settings.anim_dim_enabled && anim_overlay_is_active()) return 1;
    if (settings.radar_dim_mode && g_dim_blocks[DB_RADAR].visible) return 1;
    return 0;
}

static void set_dim_timers(int dimmed) {
    int slow = dimmed && !dim_animating();
    if (slow && n_stretched == 0) {
        lv_disp_t * dd = lv_disp_get_default();
        lv_indev_t * id0 = lv_indev_get_next(NULL);
        stretch_app_timers(dd ? dd->refr_timer : NULL,
                           (id0 && id0->driver) ? id0->driver->read_timer : NULL);
    } else if (!slow) {
        restore_app_timers();
    }
    lv_disp_t * d = lv_disp_get_default();
    if (d && d->refr_timer)
        lv_timer_set_period(d->refr_timer, slow ? DIM_REFR_PERIOD_MS : LV_DISP_DEF_REFR_PERIOD);
    for (lv_indev_t * id = lv_indev_get_next(NULL); id; id = lv_indev_get_next(id)) {
        if (id->driver && id->driver->read_timer)
            lv_timer_set_period(id->driver->read_timer, slow ? DIM_INDEV_PERIOD_MS : LV_INDEV_DEF_READ_PERIOD);
    }
}

/* An animation started or ended (anim_overlay): while dimmed, switch between
   the slow and the normal timer rates (see dim_animating). */
void ui_dim_timers_update(void) {
    if (is_dimmed) set_dim_timers(1);
}

/* Set the active backlight — either the fixed value, or following the ambient
   light sensor (auto-brightness, Toon 2). Falls back to fixed if no sensor. */
static void apply_active_brightness(void) {
    if (settings.auto_brightness) {
        int lvl = backlight_auto_level(settings.dim_brightness, settings.active_brightness);
        if (lvl >= 0) { backlight_set(lvl); return; }
    }
    backlight_set(settings.active_brightness);
}

void ui_idle_tick(void) {
    /* Bring in calendar data published by worker threads; calendar_state is
     * only written here, on the UI thread (see calendar.c). */
    calendar_apply_pending();
    ep_tick();
    thermo_quick_tick();               /* end Boost / Holiday on time */
    setpoint_tick();                   /* our own setpoint change: the thermostat follows by now */

    /* Process any queued wake first so a touch immediately undims, even
       if the on-screen click handler couldn't run for some reason. */
    if (wake_pending && is_dimmed) {
        fprintf(stderr, "[ui] waking from dim\n");
        /* Wake event — single-shot BoxTalk query so the home screen shows
         * the latest indoor temperature instead of whatever the periodic
         * 15s background query last cached. Not polling — this is one
         * query per wake. */
        boxtalk_request_indoor_refresh();
        ui_pop();
        is_dimmed = 0;
        set_dim_timers(0);
        is_black_screen = 0;
        lv_obj_clear_flag(lv_layer_top(), LV_OBJ_FLAG_HIDDEN);
        apply_active_brightness();
        last_activity_ms = lv_tick_get();
        wake_pending = 0;
        /* Tell the indev to ignore any lingering touch state so the wake
           tap does not bleed through onto a tile that's now visible. */
        lv_indev_t * id = lv_indev_get_next(NULL);
        while (id) {
            lv_indev_wait_release(id);
            id = lv_indev_get_next(id);
        }
        /* ui_wake_then: the home screen is the active one again; now e.g. the inbox on it */
        if (wake_then_fn) { void (*fn)(void) = wake_then_fn; wake_then_fn = NULL; fn(); }
        return;
    }
    wake_pending = 0;
    wake_then_fn = NULL;               /* a leftover never fires on a later, ordinary wake */

    /* Auto-brightness: while active, retrack the ambient sensor every ~3 s. */
    if (!is_dimmed && settings.auto_brightness) {
        static uint32_t last_als_ms = 0;
        uint32_t nt = lv_tick_get();
        if (nt - last_als_ms > 3000) { apply_active_brightness(); last_als_ms = nt; }
    }

    /* Track thermostat comfort preset changes (active_state) for auto-black / auto-wake */
    static int last_active_state = -999;
    if (last_active_state == -999) {
        last_active_state = toon_state.active_state;
    }
    if (toon_state.active_state != last_active_state) {
        int prev_as = last_active_state;
        last_active_state = toon_state.active_state;

        if (is_dimmed) {
            if (is_black_screen) {
                /* Screen is black (want_black: "Dim scherm altijd uit", or Slapen (2) /
                 * Weg (3) with dim_sleep_away_black). If the new preset no longer
                 * wants that (e.g. Thuis (1), Comfort (0), Manual (-1)), wake up. */
                if (!want_black()) {   /* the new preset does not want it black */
                    fprintf(stderr, "[ui] active_state changed from %d to %d -> waking from black screen\n",
                            prev_as, toon_state.active_state);
                    ui_wake_now();
                    return;
                }
            } else {
                /* Normal dim screen up. If the new preset wants black (Slapen (2) or
                 * Weg (3) with dim_sleep_away_black), switch to the black screen. */
                if (want_black()) {
                    fprintf(stderr, "[ui] active_state changed from %d to %d while dimmed -> switching to black screen\n",
                            prev_as, toon_state.active_state);
                    backlight_set(0);
                    if (sp > 1) {
                        stack[sp - 1] = screen_black_create();
                        lv_scr_load(stack[sp - 1]);
                    } else {
                        ui_push(screen_black_create());
                    }
                    is_black_screen = 1;
                    set_dim_timers(1);   /* black: nothing animates, back to the slow rates */
                }
            }
        }
    }

    /* Live settings change: dim_home_black / dim_sleep_away_black switched off while
     * the black screen is up: back to the normal dim screen */
    if (is_dimmed && is_black_screen && !want_black()) {   /* option for this preset switched off */
        backlight_set(settings.dim_brightness);
        if (sp > 1) {
            stack[sp - 1] = screen_dim_create();
            lv_scr_load(stack[sp - 1]);
        }
        is_black_screen = 0;
        set_dim_timers(1);   /* the dim screen may animate (radar): pick the rates again */
    }

    uint32_t now = lv_tick_get();
    uint32_t elapsed_ms = now - last_activity_ms;

    /* Auto-return-to-home: after settings.auto_home_seconds of no touch, drop
     * any sub-screen the user navigated into so they come back to the home
     * screen. Runs independently of auto-dim and works whether or not we're
     * dimmed: when dimmed, the dim screen sits on top, so we collapse the
     * stack underneath it to just home (waking then lands on home rather than
     * the abandoned sub-screen). Doesn't reset last_activity, so auto-dim keeps
     * counting from the original idle moment. */
    if (settings.auto_home_enabled) {
        uint32_t home_threshold = (uint32_t)settings.auto_home_seconds * 1000u;
        if (elapsed_ms >= home_threshold) {
            int on_subscreen = is_dimmed ? (sp > 2) : (sp > 1);
            if (on_subscreen) {
                fprintf(stderr, "[ui] auto-home after %u ms idle\n", elapsed_ms);
                /* Sub-screens dropped here never get their back button, so
                 * owned ones must be released by the stack itself. */
                lv_obj_t * dropped[STACK_MAX];
                unsigned char dropped_own[STACK_MAX];
                int nd = 0;
                int last = is_dimmed ? sp - 1 : sp;      /* dim screen stays on top */
                for (int i = 1; i < last; i++) {
                    dropped[nd] = stack[i];
                    dropped_own[nd++] = owned[i];
                }
                if (is_dimmed) {
                    /* Keep the dim screen on top; make home the only thing under it. */
                    stack[1] = stack[sp - 1];
                    owned[1] = owned[sp - 1];
                    sp = 2;
                } else {
                    sp = 1;
                    lv_scr_load(stack[0]);
                }
                for (int i = sp; i < STACK_MAX; i++) owned[i] = 0;
                for (int i = 0; i < nd; i++) release_screen(dropped[i], dropped_own[i]);
            }
            /* Also dismiss any top-layer modals (calendar, waste, news) and
             * return home's swipe page to main page (CR2). */
            screen_calendar_close();
            screen_waste_close();
            screen_home_dismiss_modals();
            screen_settings_close_modals();
            screen_layout_editor_close_unchanged();
            cs_close_settings();
            screen_home_reset_to_main();
            /* A sub-screen that hid the top layer (HA entity picker, HA
             * device manager) never got to restore it — do it here, or later
             * modals stay invisible. While dimmed the layer must stay hidden;
             * waking un-hides it. */
            if (!is_dimmed) lv_obj_clear_flag(lv_layer_top(), LV_OBJ_FLAG_HIDDEN);
        }
    }

    if (!settings.auto_dim_enabled) return;
    uint32_t threshold = (uint32_t)settings.auto_dim_seconds * 1000u;
    if (!is_dimmed && elapsed_ms >= threshold) {
        fprintf(stderr, "[ui] dimming after %u ms idle\n", elapsed_ms);
        screen_calendar_close();
        screen_waste_close();
        screen_home_dismiss_modals();
        if (want_black()) {
            backlight_set(0);
            ui_push(screen_black_create());
            is_black_screen = 1;
        } else {
            backlight_set(settings.dim_brightness);
            ui_push(screen_dim_create());
            is_black_screen = 0;
        }
        is_dimmed = 1;
        set_dim_timers(1);
        lv_obj_add_flag(lv_layer_top(), LV_OBJ_FLAG_HIDDEN);
    }
}

/* Theme extension on top of LVGL's default theme that drops the button shadow.
 * The default theme gives every lv_btn a grey 50% shadow (the light bottom edge
 * on tiles), redrawn (blurred, LV_SHADOW_CACHE_SIZE 0) on every frame: ~45% of a
 * Settings scroll frame (sim scrollbench). First Toon 1 only; now on every Toon,
 * so scrolling and page changes on a Toon 2 are lighter too and buttons look flat
 * like the tiles. Buttons that set their own shadow keep it (local styles win
 * over theme styles). */
static void theme_noshadow_apply(lv_theme_t * th, lv_obj_t * obj) {
    (void)th;
    static lv_style_t st;
    static int inited;
    if (!inited) {
        lv_style_init(&st);
        lv_style_set_shadow_width(&st, 0);
        lv_style_set_shadow_ofs_y(&st, 0);
        inited = 1;
    }
    if (lv_obj_check_type(obj, &lv_btn_class)) lv_obj_add_style(obj, &st, 0);
}

void ui_theme_install(void) {
    static lv_theme_t th;
    lv_theme_t * base = lv_disp_get_theme(NULL);
    if (!base || base == &th) return;
    th = *base;
    lv_theme_set_parent(&th, base);
    lv_theme_set_apply_cb(&th, theme_noshadow_apply);
    lv_disp_set_theme(NULL, &th);
}

void ui_init(void) {
    ui_theme_install();
    lv_obj_clear_flag(lv_layer_top(), LV_OBJ_FLAG_HIDDEN);
    lv_obj_t * home = HOMES[home_index()].create();
    ui_push(home);
    ui_mark_activity();
    apply_active_brightness();
    notify_ext_init();          /* notifications from outside (#102) */
}
