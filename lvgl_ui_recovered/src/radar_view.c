/* Radar map in a home tile or a dim block - see radar_view.h.
 *
 * The conversion follows screen_forecast.c (#26, heinjanleliveld): gifdec
 * decodes in a thread into two hand-over buffers; the UI thread scales each
 * decoded frame in strips through an off-screen box and lv_snapshot, one
 * strip per step, never while a finger is on the screen. Here everything
 * lives in one struct per view, so a tile and a dim block can each have one. */
#include "radar_view.h"
#include "buienradar_rain.h"
#include "weather.h"   /* WEATHER_RADAR_FILE, weather_radar_want */
#include "settings.h"
#include "screens.h"   /* ui_is_dimmed */
#include "display.h"   /* RADAR_HISTORY */
#include "lvgl/src/extra/libs/gif/gifdec.h"
#include "lvgl/src/extra/others/snapshot/lv_snapshot.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <pthread.h>

#define RV_FILE        WEATHER_RADAR_FILE   /* weather.c fetches it while a view is on show */
#define RV_MAX_FRAMES  16
/* The GIF has RADAR_FRAMES (20: 20 min back, 2 h 50 ahead, display.h). A tile
 * only plays a window of it, round "now": up to RV_BACK frames before, RV_FWD
 * after (there is 1 frame before "now": 14 frames, one more than before). */
#define RV_BACK        2
#define RV_FWD         12
#define RV_STRIPS      4
#define RV_STEP_MIN_MS 40       /* between steps: at least this, or twice the step */
#define RV_STEP_WAIT_MS 15      /* nothing decoded yet: look again soon */
#define RV_TICK_MS     1000     /* housekeeping: screen on show, new GIF, mode */
#define RV_RAIN_MM     0.05f    /* "rain" in the forecast (mm/h) */
#define RV_RAIN_POINTS 24       /* 5-minute points: the next 2 hours */

typedef struct { lv_img_dsc_t * img; uint32_t delay_ms; } rv_frame_t;

/* ---- the decode job (as in screen_forecast.c) ---------------------------- */
typedef struct {
    pthread_mutex_t mu;
    char      path[80];
    int       px;               /* bytes per pixel of gifdec's canvas */
    int       w, h;             /* GIF size, set by the thread */
    uint8_t * buf[2];
    uint32_t  delay[2];
    int       seq[2];
    int       state[2];         /* 0: free, 1: decoded, 2: being scaled */
    int       done, stop, alive;
    gd_GIF *  g;
    int       n;
    int       first, last;      /* hand over frames first..last (the rest is only decoded:
                                 * the canvas of a later frame is drawn on them) */
    int       inline_decode;    /* no thread (the web build): the UI steps decode */
} rv_job_t;

static void rv_job_free(rv_job_t * j) {
    if (j->g) gd_close_gif(j->g);
    free(j->buf[0]);
    free(j->buf[1]);
    free(j);
}

static int rv_job_open(rv_job_t * j) {
    gd_GIF * g = gd_open_gif_file(j->path);
    if (!g) return 0;
    g->loop_count = -1;
    size_t sz = (size_t)g->width * g->height * j->px;
    uint8_t * b0 = malloc(sz), * b1 = malloc(sz);
    pthread_mutex_lock(&j->mu);
    j->g = g; j->w = g->width; j->h = g->height;
    j->buf[0] = b0; j->buf[1] = b1;
    pthread_mutex_unlock(&j->mu);
    return b0 && b1;
}

/* 1: decoded, 2: decoded but not wanted (before j->first), 0: no free buffer (or
 * stopped), -1: no more frames */
static int rv_job_decode_next(rv_job_t * j) {
    int slot = -1;
    pthread_mutex_lock(&j->mu);
    int stop = j->stop;
    for (int k = 0; k < 2 && slot < 0; k++) if (j->state[k] == 0) slot = k;
    pthread_mutex_unlock(&j->mu);
    if (stop || slot < 0) return 0;
    if (j->n > j->last || gd_get_frame(j->g) != 1) return -1;
    j->g->loop_count = -1;
    /* also for a frame that is not handed over: this composes the canvas
     * the next frames are drawn on */
    gd_render_frame(j->g, j->g->canvas);
    if (j->n < j->first) { j->n++; return 2; }
    memcpy(j->buf[slot], j->g->canvas, (size_t)j->w * j->h * j->px);
    pthread_mutex_lock(&j->mu);
    j->delay[slot] = j->g->gce.delay * 10u;
    j->seq[slot] = j->n++;
    j->state[slot] = 1;
    pthread_mutex_unlock(&j->mu);
    return 1;
}

static void * rv_job_thread(void * arg) {
    rv_job_t * j = arg;
    if (rv_job_open(j)) {
        for (;;) {
            int r = rv_job_decode_next(j);
            if (r < 0) break;
            if (r > 0) { usleep(20000); continue; }     /* a breather for the UI (also after a skipped frame) */
            pthread_mutex_lock(&j->mu);
            int stop = j->stop;
            pthread_mutex_unlock(&j->mu);
            if (stop) break;
            usleep(20000);                              /* wait for a free buffer */
        }
    }
    pthread_mutex_lock(&j->mu);
    j->done = 1;
    j->alive = 0;
    int stop = j->stop;
    pthread_mutex_unlock(&j->mu);
    if (stop) rv_job_free(j);
    return NULL;
}

/* ---- one view ----------------------------------------------------------- */
typedef struct {
    lv_obj_t *   img;
    int          w, h, radius, dim;
    uint32_t     bg;
    const int *  mode;

    rv_frame_t   f[RV_MAX_FRAMES];      /* the frames on show */
    int          n, idx;
    rv_frame_t   nf[RV_MAX_FRAMES];     /* the set being built */
    int          nn, building;
    int          full, build_full;      /* f[] / the build: the window (else only "now") */
    int          now_i, build_now_i;    /* f[] / the build: where "now" is in the set */
    ino_t        ino;                   /* the GIF the frames came from */
    time_t       mtime;
    int          file_frames;           /* its frames: RADAR_HISTORY = a still-only GIF */

    lv_timer_t * tick, * step, * anim;

    rv_job_t *   job;
    int          slot, strip;
    lv_img_dsc_t * wip;
    lv_obj_t *   snap_box, * snap_round, * snap_img;
    lv_img_dsc_t snap_src;
} rv_t;

static void rv_frames_free(rv_frame_t * f, int n) {
    for (int i = 0; i < n; i++) {
        lv_img_cache_invalidate_src(f[i].img);
        lv_snapshot_free(f[i].img);
        f[i].img = NULL;
    }
}

static void rv_job_release(rv_t * v) {
    if (v->job) {
        pthread_mutex_lock(&v->job->mu);
        v->job->stop = 1;
        int alive = v->job->alive;
        pthread_mutex_unlock(&v->job->mu);
        if (!alive) rv_job_free(v->job);
        v->job = NULL;
    }
    v->slot = -1;
    if (v->wip) { lv_snapshot_free(v->wip); v->wip = NULL; }
}

static void rv_snap_free(rv_t * v) {
    if (v->snap_box) lv_obj_del(v->snap_box);     /* its delete event clears the pointers */
    v->snap_box = v->snap_round = v->snap_img = NULL;
}

/* Stop a conversion and drop what it built. */
static void rv_build_abort(rv_t * v) {
    if (v->step) { lv_timer_del(v->step); v->step = NULL; }
    rv_snap_free(v);                     /* its image shows a job buffer: before the job goes */
    rv_job_release(v);
    if (v->n == 0 && v->nn > 0) lv_obj_add_flag(v->img, LV_OBJ_FLAG_HIDDEN);   /* was showing nf[] */
    rv_frames_free(v->nf, v->nn);
    v->nn = 0;
    v->building = 0;
}

static void rv_show(rv_t * v, const lv_img_dsc_t * d) {
    if (lv_img_get_src(v->img) != d) lv_img_set_src(v->img, d);
    if (lv_obj_has_flag(v->img, LV_OBJ_FLAG_HIDDEN)) lv_obj_clear_flag(v->img, LV_OBJ_FLAG_HIDDEN);
}

/* The frame for "now": weather.c asks Buienradar's animation for
 * RADAR_HISTORY frames up to the latest radar picture, then the forecast
 * (display.h), so "now" is the last history frame: frame 0 with history=1. */
static int rv_now_index(int n) {
    int k = RADAR_HISTORY - 1;
    return k < n ? k : n - 1;
}

/* The window of GIF frames a build hands over: `nf` frames in the GIF. */
static void rv_window(int nf, int full, int * first, int * last, int * now_i) {
    int now = rv_now_index(nf);
    *first = full ? (now - RV_BACK > 0 ? now - RV_BACK : 0) : now;
    *last  = full ? (now + RV_FWD < nf - 1 ? now + RV_FWD : nf - 1) : now;
    if (*last - *first + 1 > RV_MAX_FRAMES) *last = *first + RV_MAX_FRAMES - 1;
    *now_i = now - *first;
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

static int rv_touch_down(void) {
    for (lv_indev_t * i = lv_indev_get_next(NULL); i; i = lv_indev_get_next(i))
        if (i->driver->type == LV_INDEV_TYPE_POINTER && i->proc.state == LV_INDEV_STATE_PRESSED) return 1;
    return 0;
}

static void rv_anim_cb(lv_timer_t * t) {
    rv_t * v = t->user_data;
    if (v->n < 2) return;
    v->idx = (v->idx + 1) % v->n;
    rv_show(v, v->f[v->idx].img);
    lv_timer_set_period(t, v->f[v->idx].delay_ms);
}

/* The mode wants the map moving now (whatever frames there are). */
static int rv_want_anim(rv_t * v) {
    int m = v->mode ? *v->mode : 0;
    return m == 1 || (m == 2 && rv_rain_expected());
}

/* Animate, or stand still on the "now" frame, as the mode says. A still
 * picture is built from the "now" frame alone; when the map should move,
 * rv_tick_cb first builds the full set. */
static void rv_apply_mode(rv_t * v) {
    if (v->n == 0) return;
    int animate = v->full && v->n > 1 && rv_on_show(v) && rv_want_anim(v);
    if (animate) {
        if (!v->anim) v->anim = lv_timer_create(rv_anim_cb, v->f[v->idx].delay_ms, v);
        else if (v->anim->paused) lv_timer_resume(v->anim);
    } else {
        if (v->anim) lv_timer_pause(v->anim);
        int now = v->full ? v->now_i : v->n - 1;
        if (v->idx != now) { v->idx = now; rv_show(v, v->f[now].img); }
    }
}

/* The box goes with the tile too: then our pointers must not outlive it,
 * whichever of the box and the picture LVGL deletes first. */
static void rv_snap_deleted_cb(lv_event_t * e) {
    rv_t * v = lv_event_get_user_data(e);
    v->snap_box = v->snap_round = v->snap_img = NULL;
}

/* The off-screen box a frame is scaled in: the GIF canvas zoomed to cover
 * w x h, inside rounded corners in the background colour. */
static int rv_snap_make(rv_t * v, int sw, int sh) {
    lv_obj_t * parent = lv_obj_get_parent(v->img);
    int zoom = (v->h * 256 + sh - 1) / sh;
    int zoom_w = (v->w * 256 + sw - 1) / sw;
    if (zoom_w > zoom) zoom = zoom_w;
    lv_obj_t * box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_add_flag(box, LV_OBJ_FLAG_IGNORE_LAYOUT | LV_OBJ_FLAG_FLOATING);
    lv_obj_set_size(box, v->w, v->h);
    lv_obj_set_pos(box, -3000, 0);                  /* off screen: only the snapshot draws it */
    lv_obj_set_style_bg_color(box, lv_color_hex(v->bg), 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t * round = lv_obj_create(box);
    lv_obj_remove_style_all(round);
    lv_obj_set_size(round, v->w, v->h);
    lv_obj_set_style_radius(round, v->radius, 0);
    lv_obj_set_style_clip_corner(round, v->radius > 0, 0);
    lv_obj_clear_flag(round, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t * im = lv_img_create(round);
    lv_obj_clear_flag(im, LV_OBJ_FLAG_CLICKABLE);
    lv_img_set_zoom(im, zoom);
    lv_img_set_pivot(im, 0, 0);                     /* zoom from the top-left: see below */
    v->snap_box = box; v->snap_round = round; v->snap_img = im;
    lv_obj_add_event_cb(box, rv_snap_deleted_cb, LV_EVENT_DELETE, v);
    return 1;
}

/* Take the next decoded frame and get its scaling ready.
 * 1: ready, 0: nothing decoded yet, -1: the conversion is over. */
static int rv_take_frame(rv_t * v) {
    rv_job_t * j = v->job;
    int slot = -1, done;
    pthread_mutex_lock(&j->mu);
    for (int k = 0; k < 2; k++)
        if (j->state[k] == 1 && (slot < 0 || j->seq[k] < j->seq[slot])) slot = k;
    if (slot >= 0) j->state[slot] = 2;
    done = j->done;
    pthread_mutex_unlock(&j->mu);
    if (slot < 0) return done ? -1 : 0;
    if (v->nn >= RV_MAX_FRAMES) return -1;
    if (!v->snap_box && !rv_snap_make(v, j->w, j->h)) return -1;
    v->snap_src.header.always_zero = 0;
    v->snap_src.header.cf = LV_IMG_CF_TRUE_COLOR_ALPHA;     /* gifdec's canvas, as in lv_gif */
    v->snap_src.header.w = j->w;
    v->snap_src.header.h = j->h;
    v->snap_src.data = j->buf[slot];
    lv_img_cache_invalidate_src(&v->snap_src);              /* same pointer, new pixels */
    lv_img_set_src(v->snap_img, &v->snap_src);
    /* anchored top-left (and zoomed from there, pivot 0,0): the crop takes
     * the bottom / right edge, so the frame's time ("wo 11:50", top-left in
     * the GIF) stays in view */
    lv_img_set_pivot(v->snap_img, 0, 0);            /* set_src resets the pivot */
    lv_obj_align(v->snap_img, LV_ALIGN_TOP_LEFT, 0, 0);

    size_t sz = (size_t)v->w * v->h * (LV_COLOR_SIZE / 8);
    lv_img_dsc_t * d = lv_mem_alloc(sizeof *d);
    void * px = lv_mem_alloc(sz);
    if (!d || !px) { lv_mem_free(d); lv_mem_free(px); return -1; }
    lv_memset_00(d, sizeof *d);
    d->header.cf = LV_IMG_CF_TRUE_COLOR;
    d->header.w = v->w;
    d->header.h = v->h;
    d->data_size = (uint32_t)sz;
    d->data = px;
    v->wip = d;
    v->slot = slot;
    v->strip = 0;
    return 1;
}

/* Scale the next strip. 1: the frame is complete, -1: failed. */
static int rv_scale_strip(rv_t * v) {
    int sh = (v->h + RV_STRIPS - 1) / RV_STRIPS;
    int y0 = v->strip * sh;
    int hh = v->h - y0 < sh ? v->h - y0 : sh;
    uint32_t bpp = LV_COLOR_SIZE / 8;
    lv_obj_set_height(v->snap_box, hh);
    lv_obj_set_y(v->snap_round, -y0);
    lv_obj_update_layout(v->snap_box);
    lv_img_dsc_t part;
    if (lv_snapshot_take_to_buf(v->snap_box, LV_IMG_CF_TRUE_COLOR, &part,
                                (uint8_t *)v->wip->data + (size_t)y0 * v->w * bpp,
                                (uint32_t)hh * v->w * bpp) != LV_RES_OK) return -1;
    v->strip++;
    return y0 + hh >= v->h;
}

/* All frames converted (or the GIF ended / failed): put the new set on show. */
static void rv_build_finish(rv_t * v) {
    if (v->step) { lv_timer_del(v->step); v->step = NULL; }
    rv_snap_free(v);
    rv_job_release(v);
    v->building = 0;
    if (v->nn == 0) return;
    rv_frame_t old[RV_MAX_FRAMES];
    int on = v->n;
    memcpy(old, v->f, sizeof old);
    memcpy(v->f, v->nf, sizeof v->f);
    v->n = v->nn;
    v->nn = 0;
    v->full = v->build_full;
    v->now_i = v->build_now_i < v->n ? v->build_now_i : v->n - 1;
    v->idx = v->full ? v->now_i : v->n - 1;       /* a still build has only "now" */
    rv_show(v, v->f[v->idx].img);                 /* the picture leaves the old frames ... */
    rv_frames_free(old, on);                      /* ... before they are freed */
    if (v->anim) lv_timer_set_period(v->anim, v->f[v->idx].delay_ms);
    rv_apply_mode(v);
}

static void rv_step_cb(lv_timer_t * t) {
    rv_t * v = t->user_data;
    if (!v->job) { rv_build_abort(v); return; }
    if (rv_touch_down() || !rv_on_show(v)) {      /* the user first; and only on show */
        lv_timer_set_period(t, RV_STEP_MIN_MS);
        return;
    }
    uint32_t t0 = lv_tick_get();
    int first = v->n == 0 && v->nn == 0;
    if (v->slot < 0) {
        int r = rv_take_frame(v);
        if (r == 0 && v->job->inline_decode) {
            if (rv_job_decode_next(v->job) < 0) v->job->done = 1;
            uint32_t took = lv_tick_elaps(t0);
            lv_timer_set_period(t, took * 2 > RV_STEP_MIN_MS ? took * 2 : RV_STEP_MIN_MS);
            return;
        }
        if (r < 0) { rv_build_finish(v); return; }
        if (r == 0) { lv_timer_set_period(t, RV_STEP_WAIT_MS); return; }
    }
    int done;
    do {
        done = rv_scale_strip(v);
    } while (first && done == 0);                 /* the first frame in one go */
    if (done < 0) { rv_build_finish(v); return; }
    if (done) {
        rv_frame_t * f = &v->nf[v->nn];
        f->img = v->wip;
        v->wip = NULL;
        pthread_mutex_lock(&v->job->mu);
        f->delay_ms = v->job->delay[v->slot];
        v->job->state[v->slot] = 0;
        pthread_mutex_unlock(&v->job->mu);
        v->slot = -1;
        if (f->delay_ms < 100) f->delay_ms = 500;
        v->nn++;
        if (v->n == 0) rv_show(v, f->img);        /* first load: show as it comes */
    }
    uint32_t took = lv_tick_elaps(t0);
    lv_timer_set_period(t, took * 2 > RV_STEP_MIN_MS ? took * 2 : RV_STEP_MIN_MS);
}

/* `full`: every frame (to animate); else only the "now" frame, which saves
 * the scaling of the other frames and the decoding of the ones after it. */
static void rv_build_start(rv_t * v, const struct stat * st, int full) {
    rv_job_t * j = calloc(1, sizeof *j);
    if (!j) return;
    pthread_mutex_t mu0 = PTHREAD_MUTEX_INITIALIZER;   /* no pthread_mutex_init: Toon 1 ABI */
    j->mu = mu0;
    snprintf(j->path, sizeof j->path, "S:%s", RV_FILE);
    j->px = (LV_COLOR_DEPTH == 32) ? 4 : (LV_COLOR_DEPTH == 16) ? 3 : 2;
    j->alive = 1;
    int nf = weather_gif_frames(RV_FILE);
    if (nf <= 0) nf = RADAR_FRAMES;               /* not countable: assume the usual */
    if (nf <= RADAR_HISTORY) full = 0;            /* a still-only GIF (weather.c): no forecast to play */
    rv_window(nf, full, &j->first, &j->last, &v->build_now_i);
    v->build_full = full;                         /* (set before the thread starts) */
    int threaded = 0;
#ifndef __EMSCRIPTEN__
    pthread_t th;
    threaded = pthread_create(&th, NULL, rv_job_thread, j) == 0;
    if (threaded) pthread_detach(th);
#endif
    if (!threaded) {
        j->alive = 0;
        j->inline_decode = 1;
        if (!rv_job_open(j)) { rv_job_free(j); return; }
    }
    v->job = j;
    v->slot = -1;
    v->nn = 0;
    v->building = 1;
    v->ino = st->st_ino;                          /* this GIF is handled, also if it fails */
    v->mtime = st->st_mtime;
    v->file_frames = nf;
    v->step = lv_timer_create(rv_step_cb, RV_STEP_MIN_MS, v);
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
     * not as "now" — blank until the fresh GIF, as on a first start */
    if (v->n > 0 && !v->building && rv_too_old(v->mtime)) {
        if (v->anim) lv_timer_pause(v->anim);
        lv_obj_add_flag(v->img, LV_OBJ_FLAG_HIDDEN);
        lv_img_set_src(v->img, NULL);             /* the picture leaves the frames before they go */
        rv_frames_free(v->f, v->n);
        v->n = 0; v->idx = 0; v->full = 0;
    }
    struct stat st;
    if (!v->building && stat(RV_FILE, &st) == 0 && !rv_too_old(st.st_mtime)) {
        if (v->n == 0 || st.st_ino != v->ino || st.st_mtime != v->mtime)
            rv_build_start(v, &st, want);         /* a new GIF: what the mode needs */
        else if (want && !v->full && v->file_frames > RADAR_HISTORY)
            rv_build_start(v, &st, 1);            /* still -> moving: now every frame (a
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
    rv_frames_free(v->f, v->n);
    free(v);
}

lv_obj_t * radar_view_create(lv_obj_t * parent, int w, int h, int radius,
                             uint32_t bg, const int * mode, int dim) {
    if (!parent || w < 16 || h < 16) return NULL;
    rv_t * v = calloc(1, sizeof *v);
    if (!v) return NULL;
    v->w = w; v->h = h; v->radius = radius; v->bg = bg; v->mode = mode; v->dim = dim;
    v->slot = -1;
    v->img = lv_img_create(parent);
    lv_obj_set_size(v->img, w, h);
    lv_obj_clear_flag(v->img, LV_OBJ_FLAG_CLICKABLE);    /* a tap goes to the tile */
    lv_obj_add_flag(v->img, LV_OBJ_FLAG_HIDDEN);          /* until the first frame */
    if (dim) lv_obj_set_style_img_opa(v->img, 170, 0);    /* dim screen: nothing bright */
    lv_obj_add_event_cb(v->img, rv_delete_cb, LV_EVENT_DELETE, v);
    v->tick = lv_timer_create(rv_tick_cb, RV_TICK_MS, v);
    return v->img;
}
