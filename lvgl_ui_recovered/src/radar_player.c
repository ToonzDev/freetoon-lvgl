/* The radar's frame builder - see radar_player.h.
 *
 * The conversion follows screen_forecast.c (#26, heinjanleliveld): gifdec
 * decodes in a thread into two hand-over buffers; the UI thread scales each
 * decoded frame in strips through an off-screen box and lv_snapshot, one
 * strip per step. Everything lives in one struct per builder, so the rain
 * screen and any number of tiles can each have one. */
#include "radar_player.h"
#include "theme.h"
#include "radar_math.h"
#include <sys/stat.h>
#include "lvgl/src/extra/libs/gif/gifdec.h"
#include "lvgl/src/extra/others/snapshot/lv_snapshot.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>

#define RP_STRIPS      4
#define RP_STEP_MIN_MS 40       /* between steps: at least this, or twice the step */
#define RP_STEP_WAIT_MS 15      /* nothing decoded yet: look again soon */

/* ---- the decode job ------------------------------------------------------
 * Shared by the UI thread and the decode thread: whichever lets go of it
 * last frees it, so stopping a conversion never has to wait for the thread. */
typedef struct {
    pthread_mutex_t mu;
    char      path[80];
    int       px;               /* bytes per pixel of gifdec's canvas */
    int       w, h;             /* GIF size, set when it is opened */
    uint8_t * buf[2];
    uint32_t  delay[2];         /* frame delay (ms) of what is in buf[k] */
    int       seq[2];           /* frame number of what is in buf[k] */
    int       state[2];         /* 0: free, 1: decoded, 2: being scaled */
    int       done;             /* the thread decodes no more frames */
    int       stop;             /* the UI let go of the job: the thread frees it */
    int       alive;            /* the thread still runs */
    gd_GIF *  g;                /* the decoder (owned by whoever decodes) */
    int       n;                /* frames decoded so far */
    int       first, last;      /* hand over frames first..last */
    int       inline_decode;    /* no thread (the web build): the UI steps decode */
    int       err;              /* 1: the decoder failed on a frame, 2: the GIF did not open */
    uint8_t * data;             /* the whole GIF, read in one go (gifdec decodes from memory) */
    rp_file_id_t src;           /* the file that was read: the one the frames come from */
    int       src_ok;
} rp_job_t;

static void rp_job_free(rp_job_t * j) {
    if (j->g) gd_close_gif(j->g);
    free(j->buf[0]);
    free(j->buf[1]);
    free(j->data);                       /* after gd_close_gif: the decoder reads from it */
    free(j);                             /* (a default mutex needs no destroy) */
}

/* Open the GIF and the two buffers. 0: failed. */
/* The GIF is read whole, from one open file. Two reasons:
 *  - weather.c replaces it with `mv` (the still picture, then the full one a
 *    second later). The owner used to stat the path when the conversion
 *    started, while the thread opened it a moment later: when the full GIF
 *    came in between, the owner took the still one's 3 frames for the full
 *    GIF and never loaded it. Now the id comes from the file read (fstat).
 *  - gifdec on a file reads through lv_fs a few bytes at a time; from memory
 *    the first frame is ready sooner (the GIF is 0.1-0.75 MB). */
static int rp_job_open(rp_job_t * j) {
    const char * p = j->path;
    if (p[0] && p[1] == ':') p += 2;     /* "S:/tmp/..." -> "/tmp/..." (LV_FS_STDIO) */
    FILE * f = fopen(p, "rb");
    struct stat st;
    if (!f || fstat(fileno(f), &st) != 0 || st.st_size <= 0) { if (f) fclose(f); j->err = 2; return 0; }
    /* zeros after the end: a cut-off GIF reads as an end, not as memory beyond the buffer */
    uint8_t * data = calloc(1, (size_t)st.st_size + 4096);
    size_t got = data ? fread(data, 1, (size_t)st.st_size, f) : 0;
    fclose(f);
    if (!data || got != (size_t)st.st_size) { free(data); j->err = 2; return 0; }
    pthread_mutex_lock(&j->mu);
    j->data = data;
    j->src.ino = st.st_ino; j->src.mtime = st.st_mtime; j->src.size = st.st_size;
    j->src_ok = 1;
    pthread_mutex_unlock(&j->mu);
    gd_GIF * g = gd_open_gif_data(data);
    if (!g) { j->err = 2; return 0; }
    g->loop_count = -1;                  /* a looping GIF must end once: each frame once */
    size_t sz = (size_t)g->width * g->height * j->px;
    uint8_t * b0 = malloc(sz), * b1 = malloc(sz);
    pthread_mutex_lock(&j->mu);
    j->g = g; j->w = g->width; j->h = g->height;
    j->buf[0] = b0; j->buf[1] = b1;
    pthread_mutex_unlock(&j->mu);
    return b0 && b1;
}

/* Decode the next GIF frame into a free buffer.
 * 1: decoded, 2: decoded but not wanted (before j->first), 0: no free buffer
 * (or stopped), -1: no more frames */
static int rp_job_decode_next(rp_job_t * j) {
    int slot = -1;
    pthread_mutex_lock(&j->mu);
    int stop = j->stop;
    for (int k = 0; k < 2 && slot < 0; k++) if (j->state[k] == 0) slot = k;
    pthread_mutex_unlock(&j->mu);
    if (stop || slot < 0) return 0;
    if (j->n > j->last) return -1;
    int rc = gd_get_frame(j->g);                        /* 1: a frame, 0: the end, -1: an error */
    if (rc != 1) {
        if (rc < 0) { pthread_mutex_lock(&j->mu); j->err = 1; pthread_mutex_unlock(&j->mu); }
        return -1;
    }
    j->g->loop_count = -1;
    /* also for a frame that is not handed over: this composes the canvas
     * the next frames are drawn on */
    gd_render_frame(j->g, j->g->canvas);
    if (j->n < j->first) { j->n++; return 2; }
    memcpy(j->buf[slot], j->g->canvas, (size_t)j->w * j->h * j->px);   /* a free buffer is only ours */
    pthread_mutex_lock(&j->mu);
    j->delay[slot] = j->g->gce.delay * 10u;
    j->seq[slot] = j->n++;
    j->state[slot] = 1;
    pthread_mutex_unlock(&j->mu);
    return 1;
}

static void * rp_job_thread(void * arg) {
    rp_job_t * j = arg;
    /* (no nice(): not in the Toon 1 firmware's symbol baseline. The thread
     * shares the CPU with the UI; it pauses between frames below.) */
    if (rp_job_open(j)) {
        for (;;) {
            int r = rp_job_decode_next(j);
            if (r < 0) break;
            if (r > 0) { usleep(20000); continue; }     /* a breather for the UI (also after a skipped frame) */
            pthread_mutex_lock(&j->mu);                 /* wait for a free buffer, or stop */
            int stop = j->stop;
            pthread_mutex_unlock(&j->mu);
            if (stop) break;
            usleep(10000);
        }
    }
    pthread_mutex_lock(&j->mu);
    j->done = 1;
    j->alive = 0;
    int stop = j->stop;
    pthread_mutex_unlock(&j->mu);
    if (stop) rp_job_free(j);
    return NULL;
}

/* ---- the builder -------------------------------------------------------- */
struct rp_builder {
    rp_cfg_t       cfg;
    rp_set_t       set;                 /* the frames finished so far */
    lv_timer_t *   step;
    rp_job_t *     job;
    const char *   why;                 /* set when the conversion ends for a reason other than "done" */
    rp_file_id_t   src;                 /* the file the frames come from (src_ok: known) */
    int            src_ok;
    int            slot, strip;         /* the job buffer being scaled (-1: none), its next strip */
    lv_img_dsc_t * wip;                 /* the frame being scaled, strip by strip */
    /* the hidden box the frames are scaled in: the decoded GIF canvas as an
     * image with the cover zoom, in a box of the frame's size. Off screen
     * (only the snapshot draws it) and only there while converting. */
    lv_obj_t *     snap_box, * snap_round, * snap_ring, * snap_img;
    int            snap_shift;          /* picture moved right by this (RP_ANCHOR_LEFT_VCENTER) */
    lv_img_dsc_t   snap_src;            /* gifdec's canvas, as an image */
};

void rp_set_free(rp_set_t * set) {
    for (int i = 0; i < set->n; i++) {
        lv_img_cache_invalidate_src(set->f[i].img);     /* the cache must not keep our pointer */
        lv_snapshot_free(set->f[i].img);
        set->f[i].img = NULL;
    }
    set->n = 0;
}

int rp_touch_down(void) {
    for (lv_indev_t * i = lv_indev_get_next(NULL); i; i = lv_indev_get_next(i))
        if (i->driver->type == LV_INDEV_TYPE_POINTER && i->proc.state == LV_INDEV_STATE_PRESSED) return 1;
    return 0;
}

/* Let go of the decode job (the thread frees it if it still runs). */
static void rp_job_release(rp_builder_t * b) {
    if (b->job) {
        pthread_mutex_lock(&b->job->mu);
        b->job->stop = 1;
        int alive = b->job->alive;
        pthread_mutex_unlock(&b->job->mu);
        if (!alive) rp_job_free(b->job);
        b->job = NULL;
    }
    b->slot = -1;
    if (b->wip) { lv_snapshot_free(b->wip); b->wip = NULL; }
}

/* The box goes with its parent too: then our pointers must not outlive it,
 * whichever of the box and the picture LVGL deletes first. */
static void rp_snap_deleted_cb(lv_event_t * e) {
    rp_builder_t * b = lv_event_get_user_data(e);
    b->snap_box = b->snap_round = b->snap_ring = b->snap_img = NULL;
}

static void rp_snap_free(rp_builder_t * b) {
    if (b->snap_box) lv_obj_del(b->snap_box);     /* its delete event clears the pointers */
    b->snap_box = b->snap_round = b->snap_ring = b->snap_img = NULL;
}

/* The picture fills the frame edge to edge, with its rounded corners: zoomed so
 * the GIF covers the whole frame (the long side is cropped a little), the corners
 * cut off in the background colour. Rendered once here, so the frames are plain
 * opaque rectangles that are copied to the screen.
 *
 * The corners of the frames must look exactly like what is under them on
 * screen, or they show as faint pixels round the rounded border. With
 * `frame_look` the box also draws the frame itself (card colour, 1 px border) as
 * the rain screen has it, its outer edge 1 px outside the box. */
static int rp_snap_make(rp_builder_t * b, int sw, int sh) {
    const rp_cfg_t * c = &b->cfg;
    int zoom = (c->h * 256 + sh - 1) / sh;             /* cover: the larger of the two */
    int zoom_w = (c->w * 256 + sw - 1) / sw;
    if (zoom_w > zoom) zoom = zoom_w;
    /* RP_ANCHOR_LEFT_VCENTER: crop only on the right (the view buttons cover
     * it): the left edge keeps the time stamp ("ma 01:20") away from the border. */
    b->snap_shift = (sw * zoom / 256 - c->w) / 2;
    if (b->snap_shift < 0) b->snap_shift = 0;

    lv_obj_t * box = lv_obj_create(c->parent);          /* what is snapshotted */
    lv_obj_remove_style_all(box);
    lv_obj_add_flag(box, LV_OBJ_FLAG_IGNORE_LAYOUT | LV_OBJ_FLAG_FLOATING);
    lv_obj_set_size(box, c->w, c->h);
    lv_obj_set_pos(box, -3000, 0);                      /* off screen: only the snapshot draws it */
    lv_obj_set_style_bg_color(box, lv_color_hex(c->bg), 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t * ring = NULL;
    if (c->frame_look) {                                /* the frame, as on screen */
        ring = lv_obj_create(box);
        lv_obj_remove_style_all(ring);
        lv_obj_set_size(ring, c->w + 2, c->h + 2);
        lv_obj_set_pos(ring, -1, -1);
        lv_obj_set_style_radius(ring, c->radius + 1, 0);
        lv_obj_set_style_bg_color(ring, lv_color_hex(THEME_CARD_BG), 0);
        lv_obj_set_style_bg_opa(ring, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(ring, lv_color_hex(THEME_BORDER), 0);
        lv_obj_set_style_border_width(ring, 1, 0);
        lv_obj_clear_flag(ring, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    }

    lv_obj_t * round = lv_obj_create(box);              /* the rounded window onto the picture */
    lv_obj_remove_style_all(round);
    lv_obj_set_size(round, c->w, c->h);
    lv_obj_set_pos(round, 0, 0);
    lv_obj_set_style_radius(round, c->radius, 0);
    lv_obj_set_style_clip_corner(round, c->radius > 0, 0);
    lv_obj_clear_flag(round, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t * im = lv_img_create(round);
    lv_obj_clear_flag(im, LV_OBJ_FLAG_CLICKABLE);
    lv_img_set_zoom(im, zoom);
    if (c->anchor == RP_ANCHOR_TOP_LEFT) lv_img_set_pivot(im, 0, 0);   /* zoom from the top-left: see above */
    b->snap_box = box; b->snap_round = round; b->snap_ring = ring; b->snap_img = im;
    lv_obj_add_event_cb(box, rp_snap_deleted_cb, LV_EVENT_DELETE, b);
    return 1;
}

/* Take the next decoded frame (lowest frame number) and get its scaling ready.
 * 1: ready, 0: nothing decoded yet, -1: the conversion is over. */
static int rp_take_frame(rp_builder_t * b) {
    rp_job_t * j = b->job;
    int slot = -1, done;
    pthread_mutex_lock(&j->mu);
    for (int k = 0; k < 2; k++)
        if (j->state[k] == 1 && (slot < 0 || j->seq[k] < j->seq[slot])) slot = k;
    if (slot >= 0) j->state[slot] = 2;
    done = j->done;
    pthread_mutex_unlock(&j->mu);
    if (slot < 0) return done ? -1 : 0;
    if (b->set.n >= RP_MAX_FRAMES) return -1;
#ifdef SIM
    /* radar-test: fail as an out-of-memory would, after this many frames */
    { const char * e = getenv("TOONUI_RADAR_FAIL_AFTER"); if (e && b->set.n == atoi(e)) { b->why = "test: out of memory"; return -1; } }
#endif
    if (!b->snap_box && !rp_snap_make(b, j->w, j->h)) { b->why = "no scaling box"; return -1; }

    b->snap_src.header.always_zero = 0;
    b->snap_src.header.cf = LV_IMG_CF_TRUE_COLOR_ALPHA;     /* what gifdec's canvas is, as in lv_gif */
    b->snap_src.header.w = j->w;
    b->snap_src.header.h = j->h;
    b->snap_src.data = j->buf[slot];
    lv_img_cache_invalidate_src(&b->snap_src);              /* same pointer, new pixels */
    lv_img_set_src(b->snap_img, &b->snap_src);
    if (b->cfg.anchor == RP_ANCHOR_TOP_LEFT) {
        /* anchored top-left (and zoomed from there): the crop takes the bottom /
         * right edge, so the frame's time ("wo 11:50", top-left in the GIF)
         * stays in view */
        lv_img_set_pivot(b->snap_img, 0, 0);                /* set_src resets the pivot */
        lv_obj_align(b->snap_img, LV_ALIGN_TOP_LEFT, 0, 0);
    } else {
        lv_obj_align(b->snap_img, LV_ALIGN_CENTER, b->snap_shift, 0);
    }

    /* the frame, filled strip by strip; freed with lv_snapshot_free like the others */
    size_t sz = (size_t)b->cfg.w * b->cfg.h * (LV_COLOR_SIZE / 8);
    lv_img_dsc_t * d = lv_mem_alloc(sizeof *d);
    void * px = lv_mem_alloc(sz);
    if (!d || !px) { lv_mem_free(d); lv_mem_free(px); b->why = "out of memory"; return -1; }
    lv_memset_00(d, sizeof *d);
    d->header.cf = LV_IMG_CF_TRUE_COLOR;
    d->header.w = b->cfg.w;
    d->header.h = b->cfg.h;
    d->data_size = (uint32_t)sz;
    d->data = px;
    b->wip = d;
    b->slot = slot;
    b->strip = 0;
    return 1;
}

/* Scale the next strip of the frame in progress.
 * 1: the frame is complete, 0: more strips, -1: failed. */
static int rp_scale_strip(rp_builder_t * b) {
    int fw = b->cfg.w, fh = b->cfg.h;
    int sh = (fh + RP_STRIPS - 1) / RP_STRIPS;
    int y0 = b->strip * sh;
    int hh = fh - y0 < sh ? fh - y0 : sh;
    uint32_t bpp = LV_COLOR_SIZE / 8;
    lv_obj_set_height(b->snap_box, hh);                 /* the box is the strip ... */
    lv_obj_set_y(b->snap_round, -y0);                   /* ... the picture slides up behind it */
    if (b->snap_ring) lv_obj_set_y(b->snap_ring, -1 - y0);   /* ... and the frame look with it */
    lv_obj_update_layout(b->snap_box);
    lv_img_dsc_t part;
    if (lv_snapshot_take_to_buf(b->snap_box, LV_IMG_CF_TRUE_COLOR, &part,
                                (uint8_t *)b->wip->data + (size_t)y0 * fw * bpp,
                                (uint32_t)hh * fw * bpp) != LV_RES_OK) { b->why = "snapshot failed"; return -1; }
    b->strip++;
    return y0 + hh >= fh;
}

/* Stop the timer, the scaling box and the decode job. */
static void rp_stop(rp_builder_t * b) {
    if (b->step) { lv_timer_del(b->step); b->step = NULL; }
    rp_snap_free(b);                     /* its image shows a job buffer: before the job goes */
    rp_job_release(b);
}

/* The end: all frames converted (or the GIF ended / went wrong). */
static void rp_finish(rp_builder_t * b) {
    /* a conversion that stops early is logged with its reason: a set shorter
     * than the GIF used to pass for a finished one without a trace */
    const char * why = b->why;
    if (!why && b->job) {
        pthread_mutex_lock(&b->job->mu);
        int err = b->job->err;
        pthread_mutex_unlock(&b->job->mu);
        if (err) why = err == 2 ? "the GIF does not open" : "decode error";
    }
    if (why) fprintf(stderr, "[radar] conversion ended after %d frames: %s\n", b->set.n, why);
    rp_file_id_t keep;
    rp_build_source(b, &keep);           /* remember it: the job goes in rp_stop */
    rp_stop(b);
    if (b->cfg.on_done) b->cfg.on_done(b->cfg.ctx);   /* the owner frees us: touch nothing after this */
}

/* One step of the conversion. It runs in small steps so the screen stays
 * usable while it is going on (on a Toon 1 a whole frame took long enough
 * that a tap on a button was missed). Between steps the UI gets at least twice
 * the time the step took (RP_STEP_MIN_MS or more), and no step runs while a
 * finger is on the screen or while the owner's screen is covered. */
static void rp_step_cb(lv_timer_t * t) {
    rp_builder_t * b = t->user_data;
    if (!b->job) { rp_finish(b); return; }
    if (rp_touch_down() || (b->cfg.on_show && !b->cfg.on_show(b->cfg.ctx))) {   /* the user first */
        lv_timer_set_period(t, RP_STEP_MIN_MS);
        return;
    }
    uint32_t t0 = lv_tick_get();
    int first = b->cfg.one_go && b->set.n == 0;

    if (b->slot < 0) {
        int r = rp_take_frame(b);
        if (r == 0 && b->job->inline_decode) {          /* no thread: decode here, as a step of its own */
            if (rp_job_decode_next(b->job) < 0) b->job->done = 1;
            uint32_t took = lv_tick_elaps(t0);
            lv_timer_set_period(t, first ? 1 : (took * 2 > RP_STEP_MIN_MS ? took * 2 : RP_STEP_MIN_MS));
            return;
        }
        if (r < 0) { rp_finish(b); return; }
        if (r == 0) { lv_timer_set_period(t, RP_STEP_WAIT_MS); return; }
    }
    int done;
    do {
        done = rp_scale_strip(b);
    } while (first && done == 0);                       /* the first frame in one go */
    if (done < 0) { rp_finish(b); return; }             /* out of memory: use what there is */
    if (done) {
        rp_frame_t * f = &b->set.f[b->set.n];
        f->img = b->wip;
        b->wip = NULL;
        pthread_mutex_lock(&b->job->mu);
        f->delay_ms = b->job->delay[b->slot];
        b->job->state[b->slot] = 0;                     /* the thread may decode into it again */
        pthread_mutex_unlock(&b->job->mu);
        b->slot = -1;
        if (f->delay_ms < (uint32_t)b->cfg.delay_min_ms) f->delay_ms = (uint32_t)b->cfg.delay_fallback_ms;
        b->set.n++;
        if (b->cfg.on_frame) b->cfg.on_frame(b->cfg.ctx, f);
    }
    uint32_t took = lv_tick_elaps(t0);
    lv_timer_set_period(t, took * 2 > RP_STEP_MIN_MS ? took * 2 : RP_STEP_MIN_MS);
}

rp_builder_t * rp_build_start(const rp_cfg_t * cfg) {
    rp_builder_t * b = calloc(1, sizeof *b);
    rp_job_t * j = calloc(1, sizeof *j);
    if (!b || !j) { free(b); free(j); return NULL; }
    b->cfg = *cfg;
    b->slot = -1;
    /* a static initializer, not pthread_mutex_init(): that one is not in the
     * Toon 1 firmware's symbol baseline (abi-check) */
    pthread_mutex_t mu0 = PTHREAD_MUTEX_INITIALIZER;
    j->mu = mu0;
    snprintf(j->path, sizeof j->path, "%s", cfg->path);
    j->px = (LV_COLOR_DEPTH == 32) ? 4 : (LV_COLOR_DEPTH == 16) ? 3 : 2;   /* gifdec's canvas */
    j->alive = 1;
    j->first = cfg->first;
    j->last = cfg->last;
    int threaded = 0;
#ifndef __EMSCRIPTEN__
    pthread_t th;
    threaded = pthread_create(&th, NULL, rp_job_thread, j) == 0;   /* the web build has no threads */
    if (threaded) pthread_detach(th);
#endif
    if (!threaded) {
        j->alive = 0;
        j->inline_decode = 1;
        if (!rp_job_open(j)) { rp_job_free(j); free(b); return NULL; }
    }
    b->job = j;
    b->step = lv_timer_create(rp_step_cb, RP_STEP_MIN_MS, b);
    return b;
}

int rp_build_source(rp_builder_t * b, rp_file_id_t * id) {
    if (b->job && !b->src_ok) {
        pthread_mutex_lock(&b->job->mu);
        if (b->job->src_ok) { b->src = b->job->src; b->src_ok = 1; }
        pthread_mutex_unlock(&b->job->mu);
    }
    if (b->src_ok && id) *id = b->src;
    return b->src_ok;
}

const rp_set_t * rp_build_frames(const rp_builder_t * b) {
    return &b->set;
}

void rp_build_take(rp_builder_t * b, rp_set_t * out) {
    *out = b->set;
    b->set.n = 0;
}

void rp_build_free(rp_builder_t * b) {
    if (!b) return;
    rp_stop(b);
    rp_set_free(&b->set);
    free(b);
}
