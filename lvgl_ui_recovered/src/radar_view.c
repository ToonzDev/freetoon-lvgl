/* Radar map in a home tile or a dim block - see radar_view.h.
 *
 * The conversion of the GIF into w x h frames is radar_player.c (shared with
 * the rain screen). Here everything lives in one struct per view, so a tile
 * and a dim block can each have one: what to build (a still picture or the
 * moving window), what to show, and when to play. */
#include "radar_view.h"
#include "radar_player.h"
#include "radar_math.h"
#include "buienradar_rain.h"
#include "weather.h"   /* WEATHER_RADAR_FILE, weather_radar_want */
#include "settings.h"
#include "screens.h"   /* ui_is_dimmed */
#include "display.h"   /* RADAR_HISTORY, RADAR_STILL_FRAMES */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define RV_MAX_FRAMES  16       /* cap on the frames a view converts and keeps (memory) */
/* The GIF has RADAR_FRAMES (20: 20 min back, the current time, 2 h 50 ahead,
 * display.h). A tile only plays a window of it, round "now": up to RV_BACK
 * frames before, RV_FWD after (2 + 1 + 12 = 15 frames). */
#define RV_BACK        2
#define RV_FWD         12
#define RV_TICK_MS     1000     /* housekeeping: screen on show, new GIF, mode */
#define RV_RAIN_MM     0.05f    /* "rain" in the forecast (mm/h) */
#define RV_RAIN_POINTS 24       /* 5-minute points: the next 2 hours */

typedef struct {
    lv_obj_t *   img;
    int          w, h, radius, dim;
    uint32_t     bg;
    const int *  mode;

    rp_set_t     cur;                   /* the frames on show */
    int          idx;
    int          full;                  /* cur: the moving window (else only "now") */
    int          now_i;                 /* cur: where "now" is in the set */
    rp_file_id_t seen;                  /* the GIF the frames came from */
    int          file_frames;           /* its frames: RADAR_STILL_FRAMES or fewer = a still-only GIF */

    rp_builder_t * build;               /* the conversion of a new GIF, running */
    int          build_full, build_now_i;   /* what it builds: window or still, and where "now" will be */

    lv_timer_t * tick, * anim;
} rv_t;

/* Stop a conversion and drop what it built. */
static void rv_build_abort(rv_t * v) {
    if (!v->build) return;
    if (v->cur.n == 0 && rp_build_frames(v->build)->n > 0)
        lv_obj_add_flag(v->img, LV_OBJ_FLAG_HIDDEN);        /* was showing the set being built */
    rp_build_free(v->build);
    v->build = NULL;
}

static void rv_show(rv_t * v, const lv_img_dsc_t * d) {
    if (lv_img_get_src(v->img) != d) lv_img_set_src(v->img, d);
    if (lv_obj_has_flag(v->img, LV_OBJ_FLAG_HIDDEN)) lv_obj_clear_flag(v->img, LV_OBJ_FLAG_HIDDEN);
}

static int rv_rain_expected(void) {
    static buienradar_rain_snapshot_t s;        /* ~1.5 KB: not on the stack */
    buienradar_rain_get_snapshot(&s);
    if (!s.is_valid) return 0;
    int n = s.count_3h < RV_RAIN_POINTS ? s.count_3h : RV_RAIN_POINTS;
    for (int i = 0; i < n; i++)
        if (s.points_3h[i].mm > RV_RAIN_MM) return 1;
    return 0;
}

/* Really on show: its screen is the one shown, nothing it sits in is hidden
 * (the home tile while another swipe page is up, a tile the layout hides),
 * and the backlight is on (dimmed at brightness 0 = dark; the black screen is
 * a screen of its own). Only then is it converted and animated, and does it
 * ask weather.c for the GIF. The picture itself is hidden until its first
 * frame: the test starts at its parent. */
static int rv_on_show(rv_t * v) {
    if (lv_obj_get_screen(v->img) != lv_scr_act()) return 0;
    for (lv_obj_t * o = lv_obj_get_parent(v->img); o; o = lv_obj_get_parent(o))
        if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return 0;
    if (ui_is_dimmed() && settings.dim_brightness <= 0) return 0;
    return 1;
}

/* A GIF too old to pass for "now" (weather.h): not shown at all. */
static int rv_too_old(time_t mtime) {
    return weather_radar_age((long)mtime) > WEATHER_RADAR_SHOW_MAX_S;
}

static void rv_anim_cb(lv_timer_t * t) {
    rv_t * v = t->user_data;
    if (v->cur.n < 2) return;
    v->idx = (v->idx + 1) % v->cur.n;
    rv_show(v, v->cur.f[v->idx].img);
    lv_timer_set_period(t, v->cur.f[v->idx].delay_ms);
}

/* The mode wants the map moving now (whatever frames there are). */
static int rv_want_anim(rv_t * v) {
    int m = v->mode ? *v->mode : 0;
    return m == 1 || (m == 2 && rv_rain_expected());
}

/* Animate, or stand still on the "now" frame, as the mode says. A still
 * picture is built from the "now" frame alone; when the map should move,
 * rv_tick_cb first builds the window. */
static void rv_apply_mode(rv_t * v) {
    if (v->cur.n == 0) return;
    int animate = v->full && v->cur.n > 1 && rv_on_show(v) && rv_want_anim(v);
    if (animate) {
        if (!v->anim) v->anim = lv_timer_create(rv_anim_cb, v->cur.f[v->idx].delay_ms, v);
        else if (v->anim->paused) lv_timer_resume(v->anim);
    } else {
        if (v->anim) lv_timer_pause(v->anim);
        int now = v->full ? v->now_i : v->cur.n - 1;
        if (v->idx != now) { v->idx = now; rv_show(v, v->cur.f[now].img); }
    }
}

/* The conversion is over (all frames, or the GIF ended / failed): put the new
 * set on show. */
static void rv_on_done(void * ctx) {
    rv_t * v = ctx;
    rp_set_t nw;
    rp_build_source(v->build, &v->seen);              /* the GIF these frames really come from */
    rp_build_take(v->build, &nw);
    rp_build_free(v->build);
    v->build = NULL;
    if (nw.n == 0) return;
    rp_set_t old = v->cur;
    v->cur = nw;
    v->full = v->build_full;
    v->now_i = v->build_now_i < v->cur.n ? v->build_now_i : v->cur.n - 1;
    v->idx = v->full ? v->now_i : v->cur.n - 1;       /* a still build has only "now" */
    rv_show(v, v->cur.f[v->idx].img);                 /* the picture leaves the old frames ... */
    rp_set_free(&old);                                /* ... before they are freed */
    if (v->anim) lv_timer_set_period(v->anim, v->cur.f[v->idx].delay_ms);
    rv_apply_mode(v);
}

/* First load: show each frame as it comes. */
static void rv_on_frame(void * ctx, const rp_frame_t * f) {
    rv_t * v = ctx;
    if (v->cur.n == 0) rv_show(v, f->img);
}

static int rv_on_show_cb(void * ctx) { return rv_on_show(ctx); }

/* `full`: the window of frames (to animate); else only the "now" frame, which
 * saves the scaling of the other frames and the decoding of the ones after it. */
static void rv_build_start(rv_t * v, const rp_file_id_t * file, int full) {
    int nf = rp_gif_frames(WEATHER_RADAR_FILE);
    if (nf <= 0) nf = RADAR_FRAMES;               /* not countable: assume the usual */
    if (nf <= RADAR_STILL_FRAMES) full = 0;       /* a still-only GIF (weather.c): no forecast to play */
    int first, last, now_i;
    rp_window(RADAR_HISTORY, nf, full, RV_BACK, RV_FWD, RV_MAX_FRAMES, &first, &last, &now_i);
    rp_cfg_t c = {
        .path = "S:" WEATHER_RADAR_FILE,
        .parent = lv_obj_get_parent(v->img),
        .w = v->w, .h = v->h,
        .first = first, .last = last,
        .bg = v->bg,
        .radius = v->radius,
        .frame_look = 0,
        .anchor = RP_ANCHOR_TOP_LEFT,
        .delay_min_ms = 100, .delay_fallback_ms = 500,
        .one_go = v->cur.n == 0,
        .on_show = rv_on_show_cb, .on_frame = rv_on_frame, .on_done = rv_on_done,
        .ctx = v,
    };
    v->build = rp_build_start(&c);
    if (!v->build) return;                        /* (tried again at the next tick) */
    v->build_full = full;
    v->build_now_i = now_i;
    v->seen = *file;                              /* this GIF is handled, also if it fails */
    v->file_frames = nf;
}

static void rv_tick_cb(lv_timer_t * t) {
    rv_t * v = t->user_data;
    if (!rv_on_show(v)) {                         /* nothing runs off screen */
        if (v->anim) lv_timer_pause(v->anim);
        return;
    }
    int want = rv_want_anim(v);
    /* on show: weather.c fetches the GIF now if it is old, and every 5
     * minutes while this lasts (only a still one when no view wants it moving) */
    weather_radar_want(want, WEATHER_RADAR_WANT_UI_S);
    /* frames from a GIF that is too old by now (back on show after a night):
     * not as "now" - blank until the fresh GIF, as on a first start */
    if (v->cur.n > 0 && !v->build && rv_too_old(v->seen.mtime)) {
        if (v->anim) lv_timer_pause(v->anim);
        lv_obj_add_flag(v->img, LV_OBJ_FLAG_HIDDEN);
        lv_img_set_src(v->img, NULL);             /* the picture leaves the frames before they go */
        rp_set_free(&v->cur);
        v->idx = 0; v->full = 0;
    }
    rp_file_id_t file;
    if (!v->build && rp_file_id_get(WEATHER_RADAR_FILE, &file) && !rv_too_old(file.mtime)) {
        if (v->cur.n == 0 || !rp_file_id_same(&file, &v->seen))
            rv_build_start(v, &file, want);       /* a new GIF: what the mode needs */
        else if (want && !v->full && v->file_frames > RADAR_STILL_FRAMES)
            rv_build_start(v, &file, 1);          /* still -> moving: now the window (a
                                                   * still-only GIF: wait for the full one) */
    }
    rv_apply_mode(v);
}

static void rv_delete_cb(lv_event_t * e) {
    rv_t * v = lv_event_get_user_data(e);
    rv_build_abort(v);
    if (v->tick) lv_timer_del(v->tick);
    if (v->anim) lv_timer_del(v->anim);
    lv_img_set_src(v->img, NULL);
    rp_set_free(&v->cur);
    free(v);
}

lv_obj_t * radar_view_create(lv_obj_t * parent, int w, int h, int radius,
                             uint32_t bg, const int * mode, int dim) {
    if (!parent || w < 16 || h < 16) return NULL;
    rv_t * v = calloc(1, sizeof *v);
    if (!v) return NULL;
    v->w = w; v->h = h; v->radius = radius; v->bg = bg; v->mode = mode; v->dim = dim;
    v->img = lv_img_create(parent);
    lv_obj_set_size(v->img, w, h);
    lv_obj_clear_flag(v->img, LV_OBJ_FLAG_CLICKABLE);    /* a tap goes to the tile */
    lv_obj_add_flag(v->img, LV_OBJ_FLAG_HIDDEN);          /* until the first frame */
    if (dim) lv_obj_set_style_img_opa(v->img, 170, 0);    /* dim screen: nothing bright */
    lv_obj_add_event_cb(v->img, rv_delete_cb, LV_EVENT_DELETE, v);
    v->tick = lv_timer_create(rv_tick_cb, RV_TICK_MS, v);
    return v->img;
}

#ifdef SIM
/* the frames of one view, for the CRC dump (sim.c "radar-crc") */
int radar_view_test_frames(lv_obj_t * img, const lv_img_dsc_t ** out, uint32_t * delay, int max,
                           int * now_i, int * building) {
    rv_t * v = lv_obj_get_event_user_data(img, rv_delete_cb);
    if (!v) return -1;
    int n = v->cur.n < max ? v->cur.n : max;
    for (int i = 0; i < n; i++) { out[i] = v->cur.f[i].img; delay[i] = v->cur.f[i].delay_ms; }
    if (now_i) *now_i = v->full ? v->now_i : v->cur.n - 1;
    if (building) *building = v->build != NULL;
    return n;
}
#endif
