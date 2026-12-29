/* tile_camera.c - the Camera tiles, see tile_camera.h.
 *
 * One worker thread fetches and scales the pictures of all tiles, one after another. The UI timer tells it which tiles
 * are on show and takes the pictures that are ready. */
#include "tile_camera.h"
#include "cam_pic.h"
#include "camera.h"
#include "homeassistant.h"
#include "home_internal.h"  /* fit_font */
#include "settings.h"
#include "screens.h"        /* ui_is_dimmed */
#include "theme.h"
#include "ui_lazy.h"
#include "ui_style.h"
#include "display.h"
#include "i18n.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define CT_PAD        4            /* px between the picture and the edge of the tile */
#define CT_RADIUS     10
#define CT_START_MS   60000        /* a camera is started for its tile at most this often ... */
#define CT_WAKE_MS    25000        /* ... and gets this long to come up, tried every CT_WAKE_TRY_MS */
#define CT_WAKE_TRY_MS 2000
#define CT_RETRY_MS   4000         /* no picture: the first CT_RETRIES times it is asked for again this soon */
#define CT_RETRIES    3

typedef struct {
    /* UI thread */
    lv_obj_t * tile, * img, * info, * name, * sub, * cap;
    int w, h, full;                /* the room for the picture; the height of the tile */
    int text_w;                    /* the room for the name, beside or under the icon */
    uint32_t top, bottom;          /* the colour of the tile at the top and at the bottom */
    cam_pic_t pic;                 /* on show; kept when the home screen is built again */
    int pic_room_w, pic_room_h;
    uint32_t pic_top;
    time_t at;                     /* when it was taken; stays when the picture goes ("no picture since ...") */
    lv_img_dsc_t dsc;
    /* shared, under g_mtx */
    int want;                      /* the tile is on show and wants pictures */
    unsigned gen;                  /* goes up when what is wanted changes: a picture under way is then dropped */
    cam_pic_t fresh;               /* a new picture for the UI */
    time_t fresh_at;
    int fails;                     /* in a row */
    int starts;                    /* times its stream was started for the tile since the last picture */
    long long next, started;       /* ms: when to fetch again; when its stream was started for the tile */
} view_t;

static view_t g_view[CAM_MAX];
static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;
static lv_timer_t * g_tick;

static long long now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* ---- the worker ---- */

/* A camera that streams on request may be started for its tile, when the user says so. With a URL that gives a frame or
 * nothing, a failed request shows that the stream is off; other addresses always give a picture (Home Assistant: the
 * last one it has), so there it is started every time. */
static int may_start(int k) { return settings.cam_tile_start[k] && cam_start(k)[0]; }

static void fetch(int k, int w, int h, uint32_t top, uint32_t bottom, int full, unsigned gen, long long started, int fails) {
    view_t * v = &g_view[k];
    char path[64], url[400];
#ifdef SIM
    snprintf(path, sizeof path, "/tmp/toonui_cam%d.%d.jpg", k + 1, (int)getpid());
#else
    snprintf(path, sizeof path, "/tmp/toonui_cam%d.jpg", k + 1);
#endif
    long long t0 = now_ms(), was_started = started;
    int frame_url = cam_url_still(cam_url(k), 0, url, sizeof url) == CAM_URL_FRAME;
    if (!frame_url && may_start(k) && (!started || t0 - started >= CT_START_MS)) { camera_start_stream(k); started = t0; }
    /* wide enough to fill the room with a 16:9 picture */
    int ask = h * 16 / 9 > w ? h * 16 / 9 : w;
    cam_pic_t p = { 0 };
    int ok = camera_still(k, (ask + 1) & ~1, h, path) == 0;
    long long t1 = now_ms();
    if (ok) {
        ok = cam_pic_load(path, w, h, &p) == 0;
        if (ok) cam_pic_round(&p, CT_RADIUS, top, bottom, (full - p.h) / 2, full);
        else if (!fails) fprintf(stderr, "[camera] %d: this picture cannot be shown (no baseline JPEG?)\n", k + 1);
        unlink(path);
    }
    long long t2 = now_ms();
    if (!ok && frame_url && may_start(k) && (!started || t2 - started >= CT_START_MS)) { camera_start_stream(k); started = t2; }

    pthread_mutex_lock(&g_mtx);
    long long wait = settings.cam_tile_secs[k] * 1000LL;
    if (!ok && started && t2 - started < CT_WAKE_MS) wait = CT_WAKE_TRY_MS;
    else if (!ok && fails < CT_RETRIES && wait > CT_RETRY_MS) wait = CT_RETRY_MS;     /* a hiccup, or is the feed gone? */
    if (wait < 3 * (t2 - t1)) wait = 3 * (t2 - t1);  /* a slow Toon keeps time for the rest */
    if (gen == v->gen) {
        v->starts += started != was_started;
        v->started = started;
        v->next = t2 + wait;
        if (ok) {
            v->starts = 0;
            if (v->fails || !v->fresh_at)
                fprintf(stderr, "[camera] %d: picture for the tile, %dx%d, fetched in %lld ms, made in %lld ms\n",
                        k + 1, p.w, p.h, t1 - t0, t2 - t1);
            v->fails = 0;
            free(v->fresh.px);
            v->fresh = p;
            v->fresh_at = time(NULL);
            p.px = NULL;
        } else if (v->fails++ == 0) fprintf(stderr, "[camera] %d: no picture for the tile\n", k + 1);
    }
    pthread_mutex_unlock(&g_mtx);
    free(p.px);
}

static void * worker(void * arg) {
    (void)arg;
    for (;;) {
        int k = -1, w = 0, h = 0, full = 0, fails = 0;
        unsigned gen = 0;
        uint32_t top = 0, bottom = 0;
        long long now = now_ms(), started = 0;
        pthread_mutex_lock(&g_mtx);
        for (int i = 0; i < CAM_MAX; i++)            /* the one that waits longest */
            if (g_view[i].want && g_view[i].next <= now && (k < 0 || g_view[i].next < g_view[k].next)) k = i;
        if (k >= 0) {
            view_t * v = &g_view[k];
            w = v->w; h = v->h; full = v->full; top = v->top; bottom = v->bottom; gen = v->gen; started = v->started; fails = v->fails;
        }
        pthread_mutex_unlock(&g_mtx);
        if (k >= 0) fetch(k, w, h, top, bottom, full, gen, started, fails);
        else        usleep(250 * 1000);
    }
    return NULL;
}

static void worker_start(void) {
#ifndef WASM_BUILD                     /* the browser shows the icon: the pictures are on the Toon */
    static int started = 0;
    pthread_t t;
    if (!started && pthread_create(&t, NULL, worker, NULL) == 0) { pthread_detach(t); started = 1; }
#endif
}

/* ---- the tile ---- */

/* As radar_view.c: its screen is the one shown and nothing it sits in is hidden. */
static int on_show(lv_obj_t * tile) {
    if (ui_is_dimmed() || ha_state.doorbell_live) return 0;
    if (lv_obj_get_screen(tile) != lv_scr_act()) return 0;
    for (lv_obj_t * o = tile; o; o = lv_obj_get_parent(o))
        if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return 0;
    return 1;
}

/* Older than this many seconds: with its time; not shown at all. With a new picture every minute one of 61 s is not old. */
static int old_after(int k)  { int s = settings.cam_tile_secs[k]; return s < 30 ? 60 : 2 * s + 10; }
static int gone_after(int k) { int s = settings.cam_tile_secs[k]; return s < 1200 ? 3600 : 3 * s; }
/* The feed stopped: this long after the last picture it makes place for "Geen beeld". Not at the first request that
 * fails, and a camera that is being started again gets the time to come up. */
static int lost_after(int k) { return settings.cam_tile_secs[k] + (may_start(k) ? 30 : 10); }

static void show_if(lv_obj_t * o, int on) {
    if (on) ui_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN); else ui_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

static void drop_picture(view_t * v) {
    if (v->img) { lv_img_set_src(v->img, NULL); ui_obj_add_flag(v->img, LV_OBJ_FLAG_HIDDEN); }
    free(v->pic.px);
    memset(&v->pic, 0, sizeof v->pic);
}

static void put_picture(view_t * v) {                /* v->pic is new, or the tile is */
    memset(&v->dsc, 0, sizeof v->dsc);
    v->dsc.header.cf = LV_IMG_CF_TRUE_COLOR;
    v->dsc.header.w = (uint32_t)v->pic.w;
    v->dsc.header.h = (uint32_t)v->pic.h;
    v->dsc.data_size = (uint32_t)(v->pic.w * v->pic.h) * sizeof(lv_color_t);
    v->dsc.data = (const uint8_t *)v->pic.px;
    lv_img_set_src(v->img, &v->dsc);
    lv_obj_center(v->img);
    lv_obj_invalidate(v->img);
}

/* A text of one line, no wider than max: cut off with "..." */
static void put_line(lv_obj_t * l, const char * text, int max) {
    lv_point_t sz;
    lv_txt_get_size(&sz, text, lv_obj_get_style_text_font(l, 0), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    int w = sz.x + 1 + lv_obj_get_style_pad_left(l, 0) + lv_obj_get_style_pad_right(l, 0);
    if (w > max) w = max;
    if (lv_obj_get_style_width(l, 0) != w) lv_obj_set_width(l, w);
    ui_label_set_text(l, text);
}

/* What the tile says when a configured camera gives no picture; "" = nothing yet. */
static const char * no_picture(int k, char * out, size_t n) {
    view_t * v = &g_view[k];
    pthread_mutex_lock(&g_mtx);
    int fails = v->fails, starting = fails && v->starts == 1 && now_ms() - v->started < CT_WAKE_MS;
    pthread_mutex_unlock(&g_mtx);
    out[0] = 0;
    if (starting) snprintf(out, n, "%s", tr("Camera wordt gestart", "Starting the camera"));
    else if (fails >= CT_RETRIES || (fails && v->at)) {
        time_t now = time(NULL);
        struct tm at, today;
        localtime_r(&v->at, &at); localtime_r(&now, &today);
        if (v->at && at.tm_yday == today.tm_yday && at.tm_year == today.tm_year)
            snprintf(out, n, tr("Geen beeld sinds %02d:%02d", "No picture since %02d:%02d"), at.tm_hour, at.tm_min);
        else snprintf(out, n, "%s", tr("Geen beeld", "No picture"));
    }
    return out;
}

static void texts(int k) {
    view_t * v = &g_view[k];
    char title[32], line[48], none[48];
    int have = v->pic.px != NULL;
    int room = v->h >= SY(80), small = 0;            /* room for a line under the name */
    cam_title(k, title, sizeof title);
    const char * sub = "";
#ifndef WASM_BUILD                     /* the browser does not know the Toon's camera settings */
    if (!cam_configured(k)) sub = tr("Tik om in te stellen", "Tap to set up");
    else if (settings.cam_tile_secs[k] > 0) {
        sub = no_picture(k, none, sizeof none);
        if (sub[0] && !room) {                       /* in the place of the name, which then stands on its picture */
            snprintf(title, sizeof title, "%s", tr("Geen beeld", "No picture"));
            small = 1;
        }
    }
#endif
    if (small) fit_font(v->name, title, v->text_w - 1, 16);
    else       ui_obj_set_style_text_font(v->name, SF(20), 0);
    put_line(v->name, title, v->text_w);
    ui_label_set_text(v->sub, sub);
    show_if(v->sub, sub[0] && room);
    /* on the picture: the name when the user gave one, and the time of an old picture */
    int old = have && time(NULL) - v->at > old_after(k);
    line[0] = 0;
    if (cam_name(k)[0] && (v->h >= SY(100) || !old)) snprintf(line, sizeof line, "%s", cam_name(k));
    if (old) {
        struct tm tm;
        localtime_r(&v->at, &tm);
        size_t l = strlen(line);
        snprintf(line + l, sizeof line - l, "%s%02d:%02d", l ? "  " : "", tm.tm_hour, tm.tm_min);
    }
    put_line(v->cap, line, v->w - 12);
    ui_obj_set_style_text_color(v->cap, lv_color_hex(old ? 0xffcc44 : 0xffffff), 0);
    show_if(v->cap, have && line[0]);
    show_if(v->img, have);
    show_if(v->info, !have);
}

static void tick(lv_timer_t * t) {
    (void)t;
    for (int k = 0; k < CAM_MAX; k++) {
        view_t * v = &g_view[k];
        if (!v->tile) continue;
        int show = on_show(v->tile), want = show && settings.cam_tile_secs[k] > 0 && cam_configured(k);
        cam_pic_t p = { 0 };
        pthread_mutex_lock(&g_mtx);
        v->want = want;
        int fails = v->fails;
        if (show && v->fresh.px) {
            p = v->fresh;
            v->at = v->fresh_at;
            memset(&v->fresh, 0, sizeof v->fresh);
        }
        pthread_mutex_unlock(&g_mtx);
        if (want) worker_start();
        if (!show) continue;
        if (p.px) {
            lv_color_t * was = v->pic.px;
            v->pic = p;
            v->pic_room_w = v->w; v->pic_room_h = v->h; v->pic_top = v->top;
            put_picture(v);
            free(was);
        }
        long age = (long)(time(NULL) - v->at);
        if (v->pic.px && (age > gone_after(k) || settings.cam_tile_secs[k] <= 0 || (fails && age >= lost_after(k)))) drop_picture(v);
        texts(k);
    }
}

void camtile_build(int k, lv_obj_t * tile, uint32_t accent) {
    if (k < 0 || k >= CAM_MAX || !tile) return;
    view_t * v = &g_view[k];
    lv_obj_set_style_pad_all(tile, CT_PAD, 0);
    lv_obj_update_layout(tile);
    int w = lv_obj_get_content_width(tile), h = lv_obj_get_content_height(tile), tall = h >= SY(150);
    pthread_mutex_lock(&g_mtx);
    v->w = w; v->h = h; v->full = h;
    v->text_w = tall ? w - SX(8) : w - 28 - SX(10) - 4;       /* 28: the icon */
    v->top = theme_tile_bg(accent); v->bottom = theme_tile_bg_bottom(accent);
    v->gen++;
    free(v->fresh.px);                               /* made for the old tile */
    memset(&v->fresh, 0, sizeof v->fresh);
    if (v->pic.px && v->pic_room_w == w && v->pic_room_h == h && v->pic_top == v->top) ;     /* the last picture still fits */
    else v->next = 0;
    pthread_mutex_unlock(&g_mtx);

    /* the icon, the name and a line under it: as long as there is no picture */
    v->info = lv_obj_create(tile);
    lv_obj_remove_style_all(v->info);
    lv_obj_set_size(v->info, w, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(v->info, tall ? LV_FLEX_FLOW_COLUMN : LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(v->info, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(v->info, SX(10), 0);
    lv_obj_clear_flag(v->info, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_center(v->info);
    lv_obj_t * ic = lv_label_create(v->info);
    ui_obj_set_style_text_font(ic, tall ? &lv_font_montserrat_48 : &lv_font_montserrat_28, 0);
    ui_obj_set_style_text_color(ic, lv_color_hex(0xb39ddb), 0);
    ui_label_set_text(ic, LV_SYMBOL_VIDEO);
    lv_obj_t * col = lv_obj_create(v->info);
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    if (tall) lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(col, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    v->name = lv_label_create(col);
    ui_obj_set_style_text_font(v->name, SF(20), 0);
    ui_obj_set_style_text_color(v->name, lv_color_hex(THEME_TEXT_HI), 0);
    v->sub = lv_label_create(col);
    ui_obj_set_style_text_font(v->sub, SF(16), 0);
    ui_obj_set_style_text_color(v->sub, lv_color_hex(theme_tile_title(accent)), 0);
    lv_obj_set_style_text_align(v->sub, tall ? LV_TEXT_ALIGN_CENTER : LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_t * two[2] = { v->name, v->sub };
    for (int i = 0; i < 2; i++) {
        lv_label_set_long_mode(two[i], i ? LV_LABEL_LONG_WRAP : LV_LABEL_LONG_DOT);
        if (i) lv_obj_set_style_max_width(two[i], v->text_w, 0);
        else   lv_obj_set_height(two[i], lv_font_get_line_height(SF(20)));
    }

    v->img = lv_img_create(tile);
    lv_obj_clear_flag(v->img, LV_OBJ_FLAG_CLICKABLE);    /* a tap goes to the tile */
    lv_obj_add_flag(v->img, LV_OBJ_FLAG_HIDDEN);
    v->cap = lv_label_create(tile);
    ui_obj_set_style_text_font(v->cap, SF(16), 0);
    lv_obj_set_style_bg_color(v->cap, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(v->cap, LV_OPA_60, 0);
    lv_obj_set_style_pad_hor(v->cap, 6, 0);
    lv_obj_set_style_pad_ver(v->cap, 2, 0);
    lv_obj_set_style_radius(v->cap, 6, 0);
    lv_label_set_long_mode(v->cap, LV_LABEL_LONG_DOT);
    lv_obj_set_height(v->cap, lv_font_get_line_height(SF(16)) + 4);
    lv_obj_align(v->cap, LV_ALIGN_BOTTOM_LEFT, 6, -6);

    v->tile = tile;
    if (v->pic.px) {
        if (v->pic_room_w == w && v->pic_room_h == h && v->pic_top == v->top) put_picture(v);
        else drop_picture(v);
    }
    texts(k);
    if (!g_tick) g_tick = lv_timer_create(tick, 500, NULL);
}

void camtile_forget(void) {
    pthread_mutex_lock(&g_mtx);
    for (int k = 0; k < CAM_MAX; k++) {
        view_t * v = &g_view[k];
        v->tile = v->img = v->info = v->name = v->sub = v->cap = NULL;
        v->want = 0;
    }
    pthread_mutex_unlock(&g_mtx);
    if (g_tick) { lv_timer_del(g_tick); g_tick = NULL; }
}

void camtile_reset(int k) {
    if (k < 0 || k >= CAM_MAX) return;
    view_t * v = &g_view[k];
    pthread_mutex_lock(&g_mtx);
    v->gen++;
    v->fails = v->starts = 0;
    v->next = v->started = 0;
    free(v->fresh.px);
    memset(&v->fresh, 0, sizeof v->fresh);
    pthread_mutex_unlock(&g_mtx);
    drop_picture(v);
    v->at = 0;
    if (v->tile) texts(k);
}

#ifdef SIM
void camtile_sim_put(int k, const char * jpg, int age_s) {
    view_t * v = &g_view[k];
    if (!v->tile) return;
    drop_picture(v);
    if (cam_pic_load(jpg, v->w, v->h, &v->pic) == 0) {
        cam_pic_round(&v->pic, CT_RADIUS, v->top, v->bottom, (v->full - v->pic.h) / 2, v->full);
        v->pic_room_w = v->w; v->pic_room_h = v->h; v->pic_top = v->top;
        v->at = time(NULL) - age_s;
        pthread_mutex_lock(&g_mtx);
        v->gen++; v->fails = 0; v->next = now_ms() + 3600000;      /* the test says what happens now, not the worker */
        pthread_mutex_unlock(&g_mtx);
        put_picture(v);
    } else fprintf(stderr, "[camera] sim: cannot show %s\n", jpg);
    texts(k);
}
void camtile_sim_fails(int k, int n) { pthread_mutex_lock(&g_mtx); g_view[k].fails = n; pthread_mutex_unlock(&g_mtx); if (g_view[k].tile) texts(k); }
int camtile_sim_state(int k) { return !g_view[k].tile ? -1 : g_view[k].pic.px && !lv_obj_has_flag(g_view[k].img, LV_OBJ_FLAG_HIDDEN); }
const char * camtile_sim_text(int k, int which) {
    view_t * v = &g_view[k];
    lv_obj_t * o = !v->tile ? NULL : which == 0 ? v->cap : which == 1 ? v->name : v->sub;
    return o && lv_obj_is_visible(o) ? lv_label_get_text(o) : "";
}
int camtile_sim_wants(int k) { pthread_mutex_lock(&g_mtx); int w = g_view[k].want; pthread_mutex_unlock(&g_mtx); return w; }
#endif
