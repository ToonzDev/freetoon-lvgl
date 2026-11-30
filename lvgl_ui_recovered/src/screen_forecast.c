/*
 * Forecast detail screen.
 *
 * Final layout (Phase 2 adds the radar image on the left):
 *   [ Radar image | weersverwachting title + body text ]
 *   [ 5-day forecast strip across the bottom ]
 *
 * This Phase-1 version uses a placeholder block where the radar image
 * goes, and shows the weatherreport text body on the right.
 */
#include "screens.h"
#include "display.h"
#include "i18n.h"
#include "weather.h"
#include "icons.h"
#include "settings.h"
#include "theme.h"
#include "lvgl/src/extra/libs/gif/gifdec.h"
#include "lvgl/src/extra/others/snapshot/lv_snapshot.h"
#include "buienradar_rain.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static lv_obj_t * scr_root = NULL;
static lv_obj_t * lbl_title;
static lv_obj_t * lbl_body;
static lv_obj_t * fc_day_lbl[WEATHER_FORECAST_DAYS];
static lv_obj_t * fc_temp_lbl[WEATHER_FORECAST_DAYS];
static lv_obj_t * fc_desc_lbl[WEATHER_FORECAST_DAYS];
static lv_obj_t * fc_icon[WEATHER_FORECAST_DAYS];
static lv_obj_t * fc_wind_lbl[WEATHER_FORECAST_DAYS];
static lv_obj_t * fc_wind_arrow[WEATHER_FORECAST_DAYS];
static lv_obj_t * radar_img = NULL;
static int radar_loaded = 0;
/* Identity of the GIF file we loaded. weather.c swaps in each new radar by
 * `mv`, which gives a new inode; an open decoder keeps the old file, so without
 * this check the radar stayed at whatever it was on first view. */
static ino_t  radar_ino = 0;
static time_t radar_mtime = 0;
#define RADAR_FILE "/tmp/toonui_radar.gif"

static void radar_note_loaded(void) {
    struct stat st;
    if (stat(RADAR_FILE, &st) == 0) { radar_ino = st.st_ino; radar_mtime = st.st_mtime; }
    else { radar_ino = 0; radar_mtime = 0; }
}

/* 1 if there is a radar file and it is not the one currently loaded. */
static int radar_file_new(void) {
    struct stat st;
    if (stat(RADAR_FILE, &st) != 0) return 0;
    if (!radar_loaded) return 1;
    return st.st_ino != radar_ino || st.st_mtime != radar_mtime;
}
static lv_timer_t * refresh_timer = NULL;


static int fc_view_mode = 0; /* 0 = Radar, 1 = 3h, 2 = 24h */
static lv_obj_t * btn_view_radar = NULL;
static lv_obj_t * btn_view_3h = NULL;
static lv_obj_t * btn_view_24h = NULL;
static lv_obj_t * fc_rain_cont = NULL;
static lv_obj_t * fc_rain_chart = NULL;
static lv_chart_series_t * fc_rain_ser = NULL;
static lv_obj_t * fc_rain_lbl_status = NULL;
static lv_obj_t * fc_rain_lbl_empty = NULL;
static lv_obj_t * fc_thresh_lbl[3] = {0};
static lv_obj_t * fc_rain_lbl_times[5] = {0};

/* ---- radar: frames scaled once, played from memory ---------------------------
 * Buienradar's radar is a 550x512 GIF of a few frames. Drawing it as an lv_gif
 * with lv_img_set_zoom() scaled every frame, on every redraw, in software, on a
 * CPU without a floating point unit: slow. Now each frame is decoded and scaled
 * once, when a GIF is loaded, and kept as a plain TRUE_COLOR image; playing the
 * animation only swaps the image source, which is just a copy to the screen.
 *
 * The scaling is LVGL's own: the decoded frame is shown in a hidden, off-screen box
 * of the final size with the same zoom as before, and lv_snapshot_take() renders that
 * box into a buffer (LV_USE_SNAPSHOT in lv_conf.h). Decoding is one frame per timer
 * tick, so the screen stays responsive.
 *
 * Memory: the frames only exist while this screen is on show. They are freed
 * when it is left and rebuilt when it is opened again.
 * A frame is dw x dh x sizeof(lv_color_t): on Toon 1 (16 bit) 344x320x2 =
 * 215 KB, on Toon 2 (32 bit) 434x404x4 = 700 KB. While a new GIF is converted
 * the old frames stay on screen, so for a moment two sets are in memory. */
#define RADAR_MAX_FRAMES 16
#define RADAR_FRAME_RADIUS 12      /* corner radius of the frame the radar sits in */

typedef struct {
    lv_img_dsc_t * img;         /* lv_snapshot: LV_IMG_CF_TRUE_COLOR, drawn 1:1 */
    uint32_t delay_ms;          /* how long this frame stays on screen */
} radar_frame_t;

typedef struct {
    radar_frame_t f[RADAR_MAX_FRAMES];
    int n;
} radar_set_t;

static radar_set_t * radar_cur  = NULL;        /* the frames on show */
static radar_set_t * radar_next = NULL;        /* the set being built from a new GIF */
static gd_GIF *      radar_dec  = NULL;        /* decoder of the GIF being converted */
static lv_timer_t *  radar_load_timer = NULL;  /* one frame decoded per tick */
static lv_timer_t *  radar_anim_timer = NULL;
static int           radar_idx = 0;            /* frame on show */

static void radar_set_free(radar_set_t * set) {
    if (!set) return;
    for (int i = 0; i < set->n; i++) {
        lv_img_cache_invalidate_src(set->f[i].img);     /* the cache must not keep our pointer */
        lv_snapshot_free(set->f[i].img);
    }
    free(set);
}

/* The frame the image shows is about to go away: hide the image, or point it at `to`. */
static void radar_show(const radar_frame_t * f) {
    if (!radar_img) return;
    if (!f) {
        lv_obj_add_flag(radar_img, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    int resized = lv_obj_get_width(radar_img) != f->img->header.w || lv_obj_get_height(radar_img) != f->img->header.h;
    lv_img_set_src(radar_img, f->img);
    if (resized) lv_obj_center(radar_img);
    if (fc_view_mode == 0) lv_obj_clear_flag(radar_img, LV_OBJ_FLAG_HIDDEN);
}

static void radar_anim_run(int run) {
    if (!radar_anim_timer) return;
    if (run && radar_cur && radar_cur->n > 1) lv_timer_resume(radar_anim_timer);
    else lv_timer_pause(radar_anim_timer);
}

static void radar_anim_cb(lv_timer_t * t) {
    if (!radar_cur || radar_cur->n < 2) return;
    radar_idx = (radar_idx + 1) % radar_cur->n;
    radar_show(&radar_cur->f[radar_idx]);
    lv_timer_set_period(t, radar_cur->f[radar_idx].delay_ms);
}

/* The hidden box the frames are scaled in: the decoded GIF canvas as an image with the
 * radar zoom, in a box of the size it is shown at. Off screen (nothing of it is ever
 * drawn to the display) and only there while a GIF is being converted. */
static lv_obj_t *  radar_snap_box = NULL;         /* what is snapshotted: a square in the card colour ... */
static lv_obj_t *  radar_snap_img = NULL;         /* ... with a rounded, clipping box holding the picture */
static int          radar_snap_shift = 0;         /* picture moved right by this, so the timestamp keeps its margin */
static lv_img_dsc_t radar_snap_src;               /* gifdec's canvas, as an image */

static void radar_snap_free(void) {
    if (radar_snap_box) lv_obj_del(radar_snap_box);
    radar_snap_box = NULL;
    radar_snap_img = NULL;
}

/* The picture fills the radar frame edge to edge, with the frame's rounded corners:
 * zoomed so the GIF covers the whole inside of the frame (the long side of the GIF is
 * cropped a little), the four corners cut off in the card colour. Rendered once here,
 * so the frames are plain opaque rectangles that are copied to the screen. */
static int radar_snap_make(int sw, int sh, int side) {
    lv_obj_t * parent = radar_img ? lv_obj_get_parent(radar_img) : NULL;
    if (!parent) return 0;
    int zoom = (side * 256 + sh - 1) / sh;            /* cover: the larger of the two */
    int zoom_w = (side * 256 + sw - 1) / sw;
    if (zoom_w > zoom) zoom = zoom_w;
    /* Crop only on the right (the view buttons cover it): the left edge keeps the timestamp
     * ("ma 01:20") away from the border. */
    radar_snap_shift = (sw * zoom / 256 - side) / 2;
    if (radar_snap_shift < 0) radar_snap_shift = 0;

    lv_obj_t * box = lv_obj_create(parent);           /* the square that is snapshotted */
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, side, side);
    lv_obj_set_pos(box, -3000, 0);                    /* off screen: only the snapshot ever draws it */
    lv_obj_set_style_bg_color(box, lv_color_hex(THEME_CARD_BG), 0);   /* shows in the corners */
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t * round = lv_obj_create(box);            /* the rounded window onto the picture */
    lv_obj_remove_style_all(round);
    lv_obj_set_size(round, side, side);
    lv_obj_set_pos(round, 0, 0);
    lv_obj_set_style_radius(round, RADAR_FRAME_RADIUS - 1, 0);        /* inside the 1 px border */
    lv_obj_set_style_clip_corner(round, true, 0);
    lv_obj_clear_flag(round, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t * im = lv_img_create(round);
    lv_obj_clear_flag(im, LV_OBJ_FLAG_CLICKABLE);
    lv_img_set_zoom(im, zoom);
    radar_snap_box = box;
    radar_snap_img = im;
    return 1;
}

/* Stop converting a GIF and drop what was built so far. */
static void radar_load_abort(void) {
    if (radar_load_timer) { lv_timer_del(radar_load_timer); radar_load_timer = NULL; }
    if (radar_dec) { gd_close_gif(radar_dec); radar_dec = NULL; }
    radar_snap_free();
    if (radar_next) {
        /* the image may be showing frame 0 of the set being built (first load) */
        if (!radar_cur) radar_show(NULL);
        radar_set_free(radar_next);
        radar_next = NULL;
    }
}

/* Everything radar goes: conversion, frames, animation. */
static void radar_free_all(void) {
    radar_load_abort();
    if (radar_anim_timer) { lv_timer_del(radar_anim_timer); radar_anim_timer = NULL; }
    radar_show(NULL);
    radar_set_free(radar_cur);
    radar_cur = NULL;
    radar_idx = 0;
    radar_loaded = 0;
}

/* All frames are converted (or the GIF ended / went wrong): put the new set on show. */
static void radar_load_finish(void) {
    if (radar_load_timer) { lv_timer_del(radar_load_timer); radar_load_timer = NULL; }
    if (radar_dec) { gd_close_gif(radar_dec); radar_dec = NULL; }
    radar_snap_free();
    radar_set_t * set = radar_next;
    radar_next = NULL;
    if (!set || set->n == 0) { radar_set_free(set); return; }

    radar_set_t * old = radar_cur;
    radar_cur = set;
    radar_idx = 0;
    radar_show(&radar_cur->f[0]);            /* the image leaves the old frames ... */
    radar_set_free(old);                      /* ... before they are freed */
    if (!radar_anim_timer) {
        radar_anim_timer = lv_timer_create(radar_anim_cb, radar_cur->f[0].delay_ms, NULL);
    } else {
        lv_timer_set_period(radar_anim_timer, radar_cur->f[0].delay_ms);
        lv_timer_reset(radar_anim_timer);
    }
    radar_anim_run(scr_root && lv_scr_act() == scr_root && fc_view_mode == 0);
}

static void radar_load_step(lv_timer_t * t) {
    (void)t;
    if (!radar_dec || !radar_next) { radar_load_abort(); return; }
    if (radar_next->n >= RADAR_MAX_FRAMES || gd_get_frame(radar_dec) != 1) { radar_load_finish(); return; }

    radar_dec->loop_count = -1;      /* the GIF's own "loop forever" would never end the conversion */
    int sw = radar_dec->width, sh = radar_dec->height;
    int side = radar_img ? lv_obj_get_content_width(lv_obj_get_parent(radar_img)) : 0;
    if (side < 16) { radar_load_finish(); return; }
    gd_render_frame(radar_dec, radar_dec->canvas);

    if (!radar_snap_box && !radar_snap_make(sw, sh, side)) { radar_load_finish(); return; }
    radar_snap_src.header.always_zero = 0;
    radar_snap_src.header.cf = LV_IMG_CF_TRUE_COLOR_ALPHA;       /* what gifdec's canvas is, as in lv_gif */
    radar_snap_src.header.w = sw;
    radar_snap_src.header.h = sh;
    radar_snap_src.data = radar_dec->canvas;
    lv_img_cache_invalidate_src(&radar_snap_src);                /* same pointer, new pixels */
    lv_img_set_src(radar_snap_img, &radar_snap_src);
    lv_obj_align(radar_snap_img, LV_ALIGN_CENTER, radar_snap_shift, 0);
    lv_obj_update_layout(radar_snap_box);

    radar_frame_t * f = &radar_next->f[radar_next->n];
    f->img = lv_snapshot_take(radar_snap_box, LV_IMG_CF_TRUE_COLOR);
    if (!f->img) { radar_load_finish(); return; }                /* out of memory: play what there is */
    f->delay_ms = radar_dec->gce.delay * 10u;
    if (f->delay_ms < 20) f->delay_ms = 20;
    radar_next->n++;
    if (radar_next->n == 1 && !radar_cur) radar_show(f);   /* first look while the rest follows */
}

/* Start converting RADAR_FILE (a first set, or a replacement for the one on show). */
static void radar_load_start(void) {
    radar_load_abort();
    radar_dec = gd_open_gif_file("S:" RADAR_FILE);
    if (!radar_dec) { radar_loaded = 0; return; }
    radar_dec->loop_count = -1;               /* a looping GIF must end once: we want each frame once */
    radar_next = calloc(1, sizeof *radar_next);
    if (!radar_next) { gd_close_gif(radar_dec); radar_dec = NULL; radar_loaded = 0; return; }
    radar_loaded = 1;
    radar_note_loaded();
    radar_load_timer = lv_timer_create(radar_load_step, 5, NULL);
}

/* The radar is wanted (radar view): load it when there is no frame set yet, or the GIF on
 * disk is a newer one than the frames on show. `loading_screen`: called while this screen
 * is being loaded, when lv_scr_act() is still the previous one. */
static void radar_ensure_for(int loading_screen) {
    if (!scr_root || fc_view_mode != 0) return;
    if (!loading_screen && lv_scr_act() != scr_root) return;
    if (radar_load_timer) return;                         /* already converting */
    if (access(RADAR_FILE, R_OK) != 0) return;
    if (!radar_cur || radar_file_new()) radar_load_start();
}
static void radar_ensure(void) { radar_ensure_for(0); }
static void radar_ensure_after_load(void) { radar_ensure_for(1); }

static void update_forecast_view_mode(void) {
    if (!scr_root) return;
    int light = settings.home_light_mode;

    /* Update button styles */
    lv_obj_t * btns[3] = { btn_view_radar, btn_view_3h, btn_view_24h };
    for (int i = 0; i < 3; i++) {
        if (!btns[i]) continue;
        int active = (fc_view_mode == i);
        lv_obj_set_style_border_width(btns[i], active ? 2 : 0, 0);
        lv_obj_set_style_border_color(btns[i], lv_color_hex(light ? 0x224488 : 0xffffff), 0);
        lv_obj_set_style_bg_color(btns[i], lv_color_hex(active ? (light ? 0x90c0f0 : 0x3a6090) : (light ? 0xccddee : 0x243242)), 0);
        lv_obj_t * l = lv_obj_get_child(btns[i], 0);
        if (l) lv_obj_set_style_text_color(l, lv_color_hex(active ? (light ? 0x112233 : 0xffffff) : (light ? 0x445566 : 0x88aabb)), 0);
    }

    if (fc_view_mode == 0) {
        if (radar_img && radar_cur) lv_obj_clear_flag(radar_img, LV_OBJ_FLAG_HIDDEN);
        radar_anim_run(1);
        radar_ensure();
        if (fc_rain_cont) lv_obj_add_flag(fc_rain_cont, LV_OBJ_FLAG_HIDDEN);
    } else {
        if (radar_img) lv_obj_add_flag(radar_img, LV_OBJ_FLAG_HIDDEN);
        radar_anim_run(0);
        if (fc_rain_cont) lv_obj_clear_flag(fc_rain_cont, LV_OBJ_FLAG_HIDDEN);

        buienradar_rain_snapshot_t snap;
        buienradar_rain_get_snapshot(&snap);
        if (!snap.is_valid) {
            buienradar_rain_refresh_async();
        }

        int has_rain = (fc_view_mode == 1) ? snap.has_rain_3h : snap.has_rain_24h;

        if (fc_rain_lbl_empty) {
            if (snap.is_valid && !has_rain) {
                lv_label_set_text(fc_rain_lbl_empty, (fc_view_mode == 2) ?
                                  tr("Geen neerslag verwacht (24u)", "No rain expected (24h)") :
                                  tr("Geen neerslag verwacht", "No rain expected"));
                lv_obj_clear_flag(fc_rain_lbl_empty, LV_OBJ_FLAG_HIDDEN);
                if (fc_rain_lbl_status) lv_obj_add_flag(fc_rain_lbl_status, LV_OBJ_FLAG_HIDDEN);
                if (fc_rain_chart) lv_obj_add_flag(fc_rain_chart, LV_OBJ_FLAG_HIDDEN);
                for (int i = 0; i < 3; i++) {
                    if (fc_thresh_lbl[i]) lv_obj_add_flag(fc_thresh_lbl[i], LV_OBJ_FLAG_HIDDEN);
                }
                for (int i = 0; i < 5; i++) {
                    if (fc_rain_lbl_times[i]) lv_obj_add_flag(fc_rain_lbl_times[i], LV_OBJ_FLAG_HIDDEN);
                }
            } else {
                lv_obj_add_flag(fc_rain_lbl_empty, LV_OBJ_FLAG_HIDDEN);
                if (fc_rain_lbl_status) lv_obj_clear_flag(fc_rain_lbl_status, LV_OBJ_FLAG_HIDDEN);
                if (fc_rain_chart) lv_obj_clear_flag(fc_rain_chart, LV_OBJ_FLAG_HIDDEN);
                for (int i = 0; i < 3; i++) {
                    if (fc_thresh_lbl[i]) lv_obj_clear_flag(fc_thresh_lbl[i], LV_OBJ_FLAG_HIDDEN);
                }
                for (int i = 0; i < 5; i++) {
                    if (fc_rain_lbl_times[i]) lv_obj_clear_flag(fc_rain_lbl_times[i], LV_OBJ_FLAG_HIDDEN);
                }
            }
        }

        if (fc_view_mode == 1) {
            /* 3h view */
            if (fc_rain_lbl_status) {
                lv_label_set_text(fc_rain_lbl_status, snap.summary_3h[0] ? snap.summary_3h : tr("Laden...", "Loading..."));
            }
            if (fc_rain_chart && fc_rain_ser) {
                int n = snap.count_3h;
                if (n <= 0) n = 38;
                lv_chart_set_point_count(fc_rain_chart, n);
                for (int i = 0; i < n; i++) {
                    fc_rain_ser->y_points[i] = (i < snap.count_3h) ? snap.points_3h[i].value : 0;
                }
                lv_chart_refresh(fc_rain_chart);
            }
            if (snap.count_3h > 0) {
                int n = snap.count_3h;
                int chart_w = fc_rain_chart ? lv_obj_get_width(fc_rain_chart) : 0;
                if (fc_rain_lbl_times[0]) lv_label_set_text(fc_rain_lbl_times[0], tr("Nu", "Now"));
                if (fc_rain_lbl_times[1]) lv_label_set_text(fc_rain_lbl_times[1], snap.points_3h[n / 4].time_str);
                if (fc_rain_lbl_times[2]) lv_label_set_text(fc_rain_lbl_times[2], snap.points_3h[n / 2].time_str);
                if (fc_rain_lbl_times[3]) lv_label_set_text(fc_rain_lbl_times[3], snap.points_3h[3 * n / 4].time_str);
                if (fc_rain_lbl_times[4]) lv_label_set_text(fc_rain_lbl_times[4], snap.points_3h[n - 1].time_str);

                if (fc_rain_chart) {
                    for (int i = 0; i < 5; i++) {
                        if (!fc_rain_lbl_times[i]) continue;
                        lv_obj_update_layout(fc_rain_lbl_times[i]);
                        if (i == 0) {
                            lv_obj_align_to(fc_rain_lbl_times[i], fc_rain_chart, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 4);
                        } else if (i == 4) {
                            lv_obj_align_to(fc_rain_lbl_times[i], fc_rain_chart, LV_ALIGN_OUT_BOTTOM_RIGHT, 0, 4);
                        } else {
                            lv_coord_t w = lv_obj_get_width(fc_rain_lbl_times[i]);
                            lv_obj_align_to(fc_rain_lbl_times[i], fc_rain_chart, LV_ALIGN_OUT_BOTTOM_LEFT, (chart_w * i) / 4 - w / 2, 4);
                        }
                    }
                }
            }
        } else {
            /* 24h view */
            if (fc_rain_lbl_status) {
                lv_label_set_text(fc_rain_lbl_status, snap.summary_24h[0] ? snap.summary_24h : tr("Laden...", "Loading..."));
            }
            if (fc_rain_chart && fc_rain_ser) {
                int n = snap.count_24h;
                if (n <= 0) n = 24;
                lv_chart_set_point_count(fc_rain_chart, n);
                for (int i = 0; i < n; i++) {
                    fc_rain_ser->y_points[i] = (i < snap.count_24h) ? snap.points_24h[i].value : 0;
                }
                lv_chart_refresh(fc_rain_chart);
            }
            if (snap.count_24h > 0) {
                int n = snap.count_24h;
                int idxs[5] = { 0, 6, 12, 18, 24 };
                int chart_w = fc_rain_chart ? lv_obj_get_width(fc_rain_chart) : 0;
                for (int i = 0; i < 5; i++) {
                    if (!fc_rain_lbl_times[i]) continue;
                    int idx = idxs[i];
                    char hbuf[8] = "";
                    const char * ts = "";
                    if (idx < n) {
                        ts = snap.points_24h[idx].time_str;
                    } else if (idx == 24 && snap.points_24h[24].time_str[0]) {
                        ts = snap.points_24h[24].time_str;
                    } else if (snap.points_24h[0].time_str[0]) {
                        ts = snap.points_24h[0].time_str;
                    }
                    if (ts[0]) {
                        snprintf(hbuf, sizeof(hbuf), "%.2s", ts);
                    } else {
                        snprintf(hbuf, sizeof(hbuf), "%02d", (i * 6) % 24);
                    }
                    lv_label_set_text(fc_rain_lbl_times[i], hbuf);
                    lv_obj_update_layout(fc_rain_lbl_times[i]);
                    if (fc_rain_chart) {
                        if (i == 0) {
                            lv_obj_align_to(fc_rain_lbl_times[i], fc_rain_chart, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 4);
                        } else if (i == 4) {
                            lv_obj_align_to(fc_rain_lbl_times[i], fc_rain_chart, LV_ALIGN_OUT_BOTTOM_RIGHT, 0, 4);
                        } else {
                            lv_coord_t w = lv_obj_get_width(fc_rain_lbl_times[i]);
                            lv_obj_align_to(fc_rain_lbl_times[i], fc_rain_chart, LV_ALIGN_OUT_BOTTOM_LEFT, (chart_w * i) / 4 - w / 2, 4);
                        }
                    }
                }
            }
        }
    }
}

static void on_view_btn_click(lv_event_t * e) {
    int mode = (int)(intptr_t)lv_event_get_user_data(e);
    fc_view_mode = mode;
    update_forecast_view_mode();
}

static void on_14days(lv_event_t * e) { (void)e; screen_weather14_show(); }

static void on_day_card_clicked(lv_event_t * e) {
    int day_idx = (int)(intptr_t)lv_event_get_user_data(e);
    screen_weather_hourly_show(day_idx);
}

static void on_back(lv_event_t * e) {
    (void)e;
    radar_anim_run(0);
    ui_pop();
}

static void refresh_cb(lv_timer_t * t) {
    (void)t;
    if (!scr_root) return;
    if (lv_scr_act() != scr_root) {
        radar_anim_run(0);
        return;
    }
    if (fc_view_mode == 0) radar_anim_run(1);
    if (fc_view_mode != 0) {
        update_forecast_view_mode();
    }
    weather_state_t wx;
    weather_get_snapshot(&wx);
    lv_label_set_text(lbl_title, wx.weatherreport_title);
    lv_label_set_text(lbl_body,  wx.weatherreport_text);

    /* (Re)load when a new radar GIF has arrived — only while the radar view is showing. */
    if (radar_img && fc_view_mode == 0 && radar_file_new()) radar_ensure();

    int show_hourly = settings.forecast_mode != FORECAST_DAILY
                      && wx.hour_count > 0;
    if (show_hourly) {
        for (int i = 0; i < wx.hour_count
                     && i < WEATHER_FORECAST_DAYS; i++) {
            const weather_hour_t * h = &wx.hours[i];
            lv_label_set_text(fc_day_lbl[i], h->label);
            lv_label_set_text_fmt(fc_temp_lbl[i], "%.0f\xc2\xb0",
                                  weather_hour_display_temp(h));
            if (fc_icon[i]) {
                lv_img_set_src(fc_icon[i], weather_icon_for_lg(h->icon));
                lv_obj_set_style_img_recolor(fc_icon[i],
                    lv_color_hex(weather_icon_color_for(h->icon)), 0);
            }
            if (fc_wind_lbl[i]) {
                if (h->wind_dir[0])
                    lv_label_set_text_fmt(fc_wind_lbl[i], "%s %d Bft",
                                          h->wind_dir, h->wind_bft);
                else
                    lv_label_set_text(fc_wind_lbl[i], "");
            }
            if (fc_wind_arrow[i]) {
                int ang = wind_dir_angle(h->wind_dir);
                if (ang >= 0) {
                    lv_img_set_angle(fc_wind_arrow[i], ang);
                    lv_obj_clear_flag(fc_wind_arrow[i], LV_OBJ_FLAG_HIDDEN);
                } else {
                    lv_obj_add_flag(fc_wind_arrow[i], LV_OBJ_FLAG_HIDDEN);
                }
            }
        }
    } else {
        for (int i = 0; i < wx.day_count
                     && i < WEATHER_FORECAST_DAYS; i++) {
            const weather_day_t * d = &wx.days[i];
            lv_label_set_text(fc_day_lbl[i], d->day);
            lv_label_set_text_fmt(fc_temp_lbl[i],
                                  "%.0f\xc2\xb0 (%.0f\xc2\xb0)",
                                  d->max_temp, d->min_temp);
            if (fc_icon[i]) {
                lv_img_set_src(fc_icon[i], weather_icon_for_lg(d->icon));
                lv_obj_set_style_img_recolor(fc_icon[i],
                    lv_color_hex(weather_icon_color_for(d->icon)), 0);
            }
            if (fc_wind_lbl[i]) {
                if (d->wind_dir[0])
                    lv_label_set_text_fmt(fc_wind_lbl[i], "%s %d Bft",
                                          d->wind_dir, d->wind_bft);
                else
                    lv_label_set_text(fc_wind_lbl[i], "");
            }
            if (fc_wind_arrow[i]) {
                int ang = wind_dir_angle(d->wind_dir);
                if (ang >= 0) {
                    lv_img_set_angle(fc_wind_arrow[i], ang);
                    lv_obj_clear_flag(fc_wind_arrow[i], LV_OBJ_FLAG_HIDDEN);
                } else {
                    lv_obj_add_flag(fc_wind_arrow[i], LV_OBJ_FLAG_HIDDEN);
                }
            }
        }
    }
}

/* The frames live as long as the screen is on show: built when it is loaded, freed
 * when another screen takes over (back, the dim screen, a detail screen). */
static void on_screen_event(lv_event_t * e) {
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_SCREEN_LOAD_START) radar_ensure_after_load();
    else if (code == LV_EVENT_SCREEN_UNLOADED || code == LV_EVENT_DELETE) radar_free_all();
}

static int scr_light_mode = -1;

lv_obj_t * screen_forecast_create(void) {
    if (scr_root && scr_light_mode == settings.home_light_mode) return scr_root;
    if (scr_root) {
        radar_free_all();
        lv_obj_del(scr_root);
        scr_root = NULL;
        radar_img = NULL;
        radar_loaded = 0;
        btn_view_radar = NULL;
        btn_view_3h = NULL;
        btn_view_24h = NULL;
        fc_rain_cont = NULL;
        fc_rain_chart = NULL;
        fc_rain_ser = NULL;
        fc_rain_lbl_status = NULL;
        fc_rain_lbl_empty = NULL;
        for (int i = 0; i < 3; i++) fc_thresh_lbl[i] = NULL;
        for (int i = 0; i < 5; i++) fc_rain_lbl_times[i] = NULL;
    }
    scr_light_mode = settings.home_light_mode;

    scr_root = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_root, lv_color_hex(THEME_BG), 0);
    lv_obj_clear_flag(scr_root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(scr_root, on_screen_event, LV_EVENT_ALL, NULL);

    /* Close button top-right */
    lv_obj_t * close_btn = lv_btn_create(scr_root);
    int cb_w = (DISP_HOR < 1000) ? 68 : 74;
    int cb_h = (DISP_VER < 600) ? 46 : 50;
    lv_obj_set_size(close_btn, cb_w, cb_h);
    lv_obj_align(close_btn, LV_ALIGN_TOP_RIGHT, SX(-12), SY(8));
    lv_obj_set_style_bg_color(close_btn, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_style_radius(close_btn, 10, 0);
    lv_obj_set_style_border_width(close_btn, 0, 0);
    lv_obj_set_ext_click_area(close_btn, 30);
    lv_obj_add_event_cb(close_btn, on_back, LV_EVENT_CLICKED, NULL);
    lv_obj_t * close_lbl = lv_label_create(close_btn);
    lv_obj_set_style_text_color(close_lbl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(close_lbl, SF(22), 0);
    lv_label_set_text(close_lbl, LV_SYMBOL_CLOSE);
    lv_obj_center(close_lbl);

    /* Radar image — buienradar serves a 500x512 PNG of the Netherlands
       precipitation map. Our weather thread saves it to disk every 5 min;
       we render via LVGL's stdio FS driver + PNG decoder. */
    int rf_sz = (DISP_VER < 600) ? 340 : 430;
    int rf_x = (DISP_VER < 600) ? 12 : 18;
    int rf_y = (DISP_VER < 600) ? 12 : 16;
    lv_obj_t * radar_frame = lv_obj_create(scr_root);
    lv_obj_set_size(radar_frame, rf_sz, rf_sz);
    lv_obj_set_pos(radar_frame, rf_x, rf_y);
    lv_obj_set_style_bg_color(radar_frame, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_radius(radar_frame, RADAR_FRAME_RADIUS, 0);
    lv_obj_set_style_border_color(radar_frame, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(radar_frame, 1, 0);
    lv_obj_set_style_pad_all(radar_frame, 0, 0);
    /* No clip_corner here: with it every redraw of the radar went through a corner mask
     * (and no plain copy to the screen). The rounded corners are in the pictures instead
     * (radar_snap_make), and the border is drawn over them. */
    lv_obj_set_style_border_post(radar_frame, true, 0);
    lv_obj_clear_flag(radar_frame, LV_OBJ_FLAG_SCROLLABLE);

    /* Buienradar radar GIF. With our local gifdec patch the no-GCT
       case is now accepted; the per-frame LCT populates the palette. */
    radar_img = lv_img_create(radar_frame);
    lv_obj_add_flag(radar_img, LV_OBJ_FLAG_HIDDEN);      /* until the first frame is converted */
    lv_obj_clear_flag(radar_img, LV_OBJ_FLAG_CLICKABLE);
    radar_loaded = 0;

    /* Expanded Rain Forecast container (3h / 24h charts) inside radar_frame */
    fc_rain_cont = lv_obj_create(radar_frame);
    lv_obj_set_size(fc_rain_cont, rf_sz, rf_sz);
    lv_obj_set_pos(fc_rain_cont, 0, 0);
    lv_obj_set_style_bg_color(fc_rain_cont, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_width(fc_rain_cont, 0, 0);
    lv_obj_set_style_pad_all(fc_rain_cont, 8, 0);
    lv_obj_clear_flag(fc_rain_cont, LV_OBJ_FLAG_SCROLLABLE);
    if (fc_view_mode == 0) lv_obj_add_flag(fc_rain_cont, LV_OBJ_FLAG_HIDDEN);

    fc_rain_lbl_status = lv_label_create(fc_rain_cont);
    lv_obj_set_style_text_color(fc_rain_lbl_status, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(fc_rain_lbl_status, SF(15), 0);
    lv_label_set_text(fc_rain_lbl_status, tr("Laden...", "Loading..."));
    lv_obj_align(fc_rain_lbl_status, LV_ALIGN_TOP_LEFT, 6, 4);
    /* Up to the view-button stack (top-right); long summaries wrap to a
       second line, which still clears the chart. */
    lv_obj_set_width(fc_rain_lbl_status, rf_sz - 16 - 6 - ((DISP_VER < 600) ? 70 : 80) - 6 - 18);
    lv_label_set_long_mode(fc_rain_lbl_status, LV_LABEL_LONG_WRAP);

    fc_rain_chart = lv_chart_create(fc_rain_cont);
    int label_w = 42;
    int chart_w = rf_sz - 16 - label_w;
    int chart_h = rf_sz - 132;          /* top edge just below the view-button stack */
    lv_obj_set_size(fc_rain_chart, chart_w, chart_h);
    lv_obj_align(fc_rain_chart, LV_ALIGN_BOTTOM_RIGHT, -4, -26);
    lv_obj_set_style_bg_color(fc_rain_chart, lv_color_hex(settings.home_light_mode ? 0xeef4fa : 0x141e2a), 0);
    lv_obj_set_style_border_color(fc_rain_chart, lv_color_hex(settings.home_light_mode ? 0xccdae8 : 0x1e2c3e), 0);
    lv_obj_set_style_border_width(fc_rain_chart, 1, 0);
    lv_obj_set_style_radius(fc_rain_chart, 8, 0);
    lv_obj_set_style_pad_ver(fc_rain_chart, 2, 0);
    lv_obj_set_style_pad_hor(fc_rain_chart, 0, 0);
    lv_obj_clear_flag(fc_rain_chart, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    lv_chart_set_type(fc_rain_chart, LV_CHART_TYPE_BAR);
    lv_chart_set_range(fc_rain_chart, LV_CHART_AXIS_PRIMARY_Y, 0, 100);
    lv_chart_set_div_line_count(fc_rain_chart, 4, 5);
    lv_obj_set_style_line_color(fc_rain_chart, lv_color_hex(settings.home_light_mode ? 0xccddee : 0x223344), LV_PART_MAIN);
    lv_obj_set_style_line_opa(fc_rain_chart, LV_OPA_50, LV_PART_MAIN);
    lv_obj_set_style_pad_column(fc_rain_chart, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(fc_rain_chart, 2, LV_PART_ITEMS);

    fc_rain_ser = lv_chart_add_series(fc_rain_chart, lv_color_hex(0x5a9bd3), LV_CHART_AXIS_PRIMARY_Y);

    static const char * thresh_names[] = {"Zwaar", "Matig", "Licht"};
    for (int i = 0; i < 3; i++) {
        fc_thresh_lbl[i] = lv_label_create(fc_rain_cont);
        lv_obj_set_style_text_color(fc_thresh_lbl[i], lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(fc_thresh_lbl[i], SF(11), 0);
        lv_label_set_text(fc_thresh_lbl[i], thresh_names[i]);
        int y_off = (chart_h * i) / 3 - 6;
        lv_obj_align_to(fc_thresh_lbl[i], fc_rain_chart, LV_ALIGN_OUT_LEFT_TOP, -4, y_off);
    }

    for (int i = 0; i < 5; i++) {
        fc_rain_lbl_times[i] = lv_label_create(fc_rain_cont);
        lv_obj_set_style_text_color(fc_rain_lbl_times[i], lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(fc_rain_lbl_times[i], SF(12), 0);
        lv_label_set_text(fc_rain_lbl_times[i], (i == 4) ? "24" : (i == 0) ? "00" : "");
        if (i == 0) {
            lv_obj_align_to(fc_rain_lbl_times[i], fc_rain_chart, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 4);
        } else if (i == 4) {
            lv_obj_align_to(fc_rain_lbl_times[i], fc_rain_chart, LV_ALIGN_OUT_BOTTOM_RIGHT, 0, 4);
        } else {
            lv_obj_align_to(fc_rain_lbl_times[i], fc_rain_chart, LV_ALIGN_OUT_BOTTOM_LEFT, (chart_w * i) / 4 - 8, 4);
        }
    }

    fc_rain_lbl_empty = lv_label_create(fc_rain_cont);
    lv_obj_set_style_text_color(fc_rain_lbl_empty, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(fc_rain_lbl_empty, SF(18), 0);
    lv_label_set_text(fc_rain_lbl_empty, tr("Geen neerslag verwacht", "No rain expected"));
    lv_obj_align(fc_rain_lbl_empty, LV_ALIGN_CENTER, 0, 15);
    lv_obj_add_flag(fc_rain_lbl_empty, LV_OBJ_FLAG_HIDDEN);

    /* Floating view selector: the three buttons stacked in the top-right
       corner, clear of the radar image's timestamp (top-left). */
    int btn_w = (DISP_VER < 600) ? 70 : 80;
    lv_obj_t * pill_bar = lv_obj_create(radar_frame);
    lv_obj_set_size(pill_bar, btn_w + 6, 3 * 26 + 2 * 4 + 6);
    lv_obj_align(pill_bar, LV_ALIGN_TOP_RIGHT, -6, 6);
    lv_obj_set_style_bg_color(pill_bar, lv_color_hex(0x101722), 0);
    lv_obj_set_style_bg_opa(pill_bar, LV_OPA_80, 0);
    lv_obj_set_style_border_color(pill_bar, lv_color_hex(0x223344), 0);
    lv_obj_set_style_border_width(pill_bar, 1, 0);
    lv_obj_set_style_radius(pill_bar, 10, 0);
    lv_obj_set_style_pad_all(pill_bar, 3, 0);
    lv_obj_clear_flag(pill_bar, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    btn_view_radar = lv_btn_create(pill_bar);
    lv_obj_set_size(btn_view_radar, btn_w, 26);
    lv_obj_align(btn_view_radar, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_radius(btn_view_radar, 6, 0);
    lv_obj_set_ext_click_area(btn_view_radar, 2);
    lv_obj_add_event_cb(btn_view_radar, on_view_btn_click, LV_EVENT_CLICKED, (void *)(intptr_t)0);
    lv_obj_t * lr = lv_label_create(btn_view_radar);
    lv_label_set_text(lr, tr("Radar", "Radar"));
    lv_obj_set_style_text_font(lr, SF(13), 0);
    lv_obj_center(lr);

    btn_view_3h = lv_btn_create(pill_bar);
    lv_obj_set_size(btn_view_3h, btn_w, 26);
    lv_obj_align(btn_view_3h, LV_ALIGN_TOP_MID, 0, 30);
    lv_obj_set_style_radius(btn_view_3h, 6, 0);
    lv_obj_set_ext_click_area(btn_view_3h, 2);
    lv_obj_add_event_cb(btn_view_3h, on_view_btn_click, LV_EVENT_CLICKED, (void *)(intptr_t)1);
    lv_obj_t * l3 = lv_label_create(btn_view_3h);
    lv_label_set_text(l3, tr("3 uur", "3 hours"));
    lv_obj_set_style_text_font(l3, SF(13), 0);
    lv_obj_center(l3);

    btn_view_24h = lv_btn_create(pill_bar);
    lv_obj_set_size(btn_view_24h, btn_w, 26);
    lv_obj_align(btn_view_24h, LV_ALIGN_TOP_MID, 0, 60);
    lv_obj_set_style_radius(btn_view_24h, 6, 0);
    lv_obj_set_ext_click_area(btn_view_24h, 2);
    lv_obj_add_event_cb(btn_view_24h, on_view_btn_click, LV_EVENT_CLICKED, (void *)(intptr_t)2);
    lv_obj_t * l24 = lv_label_create(btn_view_24h);
    lv_label_set_text(l24, tr("24 uur", "24 hours"));
    lv_obj_set_style_text_font(l24, SF(13), 0);
    lv_obj_center(l24);

    update_forecast_view_mode();

    /* Right side: title + body text */
    int right_x = rf_x + rf_sz + (DISP_VER < 600 ? 12 : 20);
    int right_w = DISP_HOR - right_x - (DISP_VER < 600 ? 12 : 18);
    lbl_title = lv_label_create(scr_root);
    lv_obj_set_style_text_color(lbl_title, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl_title, (DISP_VER < 600 ? SF(22) : SF(28)), 0);
    lv_obj_set_width(lbl_title, right_w - 76);
    lv_label_set_long_mode(lbl_title, LV_LABEL_LONG_DOT);
    lv_obj_align(lbl_title, LV_ALIGN_TOP_LEFT, right_x, rf_y);
    lv_label_set_text(lbl_title, tr("Weersverwachting", "Weather forecast"));

    /* Body text — vertically-scrollable container cleanly below header (title + close button) */
    int body_y = (DISP_VER < 600) ? 58 : 68;
    int body_h = (rf_y + rf_sz) - body_y;
    lv_obj_t * body_scroll = lv_obj_create(scr_root);
    lv_obj_set_size(body_scroll, right_w, body_h);
    lv_obj_align(body_scroll, LV_ALIGN_TOP_LEFT, right_x, body_y);
    lv_obj_set_style_bg_opa(body_scroll, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(body_scroll, 0, 0);
    lv_obj_set_style_pad_all(body_scroll, 0, 0);
    lv_obj_set_scroll_dir(body_scroll, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(body_scroll, LV_SCROLLBAR_MODE_AUTO);
    lbl_body = lv_label_create(body_scroll);
    lv_obj_set_style_text_color(lbl_body, lv_color_hex(settings.home_light_mode ? 0x334455 : 0xbbbbbb), 0);
    lv_obj_set_style_text_font(lbl_body, SF(18), 0);
    lv_obj_set_width(lbl_body, right_w - 12);
    lv_label_set_long_mode(lbl_body, LV_LABEL_LONG_WRAP);
    lv_label_set_text(lbl_body, tr("(laden...)", "(loading...)"));

    /* 5-day forecast strip — compact height to avoid whitespace, cleanly below radar & text */
    int col_w = (DISP_HOR - 20) / WEATHER_FORECAST_DAYS;
    int strip_y = (DISP_VER < 600) ? 384 : 476;
    int strip_h = (DISP_VER < 600) ? 86  : 112;
    for (int i = 0; i < WEATHER_FORECAST_DAYS; i++) {
        lv_obj_t * col = lv_obj_create(scr_root);
        lv_obj_set_size(col, col_w - 8, strip_h);
        lv_obj_set_pos(col, 10 + i * col_w, strip_y);
        lv_obj_set_style_bg_color(col, lv_color_hex(THEME_CARD_BG), 0);
        lv_obj_set_style_radius(col, 10, 0);
        lv_obj_set_style_border_width(col, 0, 0);
        lv_obj_set_style_pad_all(col, 6, 0);
        lv_obj_clear_flag(col, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(col, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(col, 4);
        lv_obj_set_style_bg_color(col, lv_color_hex(settings.home_light_mode ? 0xccdae8 : 0x223348), LV_STATE_PRESSED);
        lv_obj_add_event_cb(col, on_day_card_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        /* Centred big icon */
        fc_icon[i] = lv_img_create(col);
        lv_img_set_src(fc_icon[i], &icon_wx_cloud_lg);
        lv_obj_set_style_img_recolor(fc_icon[i], lv_color_hex(settings.home_light_mode ? 0x64748b : 0xddeeff), 0);
        lv_obj_set_style_img_recolor_opa(fc_icon[i], 255, 0);
        if (DISP_VER < 600) {
            lv_img_set_zoom(fc_icon[i], 120);
            lv_obj_align(fc_icon[i], LV_ALIGN_CENTER, 0, 5);
        } else {
            lv_img_set_zoom(fc_icon[i], 160);
            lv_obj_align(fc_icon[i], LV_ALIGN_CENTER, 0, 7);
        }

        /* Wind-direction arrow + Bft at the bottom of each column. */
        fc_wind_arrow[i] = lv_img_create(col);
        lv_img_set_src(fc_wind_arrow[i], &icon_wind_arrow);
        lv_img_set_pivot(fc_wind_arrow[i], 16, 16);
        lv_obj_align(fc_wind_arrow[i], LV_ALIGN_BOTTOM_LEFT, 0, 0);
        lv_obj_add_flag(fc_wind_arrow[i], LV_OBJ_FLAG_HIDDEN);

        fc_wind_lbl[i] = lv_label_create(col);
        lv_obj_set_style_text_color(fc_wind_lbl[i], lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(fc_wind_lbl[i], (DISP_VER < 600) ? SF(14) : SF(16), 0);
        lv_label_set_text(fc_wind_lbl[i], "");
        /* right of the 32 px arrow, centred on it (was 20 / 26 px from the
         * left edge: inside the arrow) */
        {
            int aw = (int)icon_wind_arrow.header.w, ah = (int)icon_wind_arrow.header.h;
            int lh = lv_font_get_line_height(lv_obj_get_style_text_font(fc_wind_lbl[i], LV_PART_MAIN));
            lv_obj_align(fc_wind_lbl[i], LV_ALIGN_BOTTOM_LEFT, aw + ((DISP_VER < 600) ? 4 : 8), -(ah - lh) / 2);
        }

        /* Day and temperature stacked vertically to avoid horizontal overlap */
        fc_day_lbl[i] = lv_label_create(col);
        lv_obj_set_style_text_color(fc_day_lbl[i], lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_style_text_font(fc_day_lbl[i], (DISP_VER < 600) ? SF(14) : SF(18), 0);
        lv_label_set_text(fc_day_lbl[i], "--");
        lv_obj_align(fc_day_lbl[i], LV_ALIGN_TOP_MID, 0, (DISP_VER < 600 ? 1 : 2));

        fc_temp_lbl[i] = lv_label_create(col);
        lv_obj_set_style_text_color(fc_temp_lbl[i], lv_color_hex(THEME_WARN_ORANGE), 0);
        lv_obj_set_style_text_font(fc_temp_lbl[i], (DISP_VER < 600) ? SF(14) : SF(18), 0);
        lv_label_set_text(fc_temp_lbl[i], "");
        lv_obj_align(fc_temp_lbl[i], LV_ALIGN_TOP_MID, 0, (DISP_VER < 600 ? 17 : 22));

        /* Verbose desc moved to the title body — match the home band. */
        fc_desc_lbl[i] = NULL;
    }

    /* "14 dagen": the 14-day chart (screen_weather14.c), left of the close button */
    {
        lv_obj_t * b14 = lv_btn_create(scr_root);
        lv_obj_set_size(b14, (DISP_HOR < 1000) ? 120 : 150, lv_obj_get_height(close_btn));
        lv_obj_align_to(b14, close_btn, LV_ALIGN_OUT_LEFT_MID, -10, 0);
        lv_obj_set_style_bg_color(b14, lv_color_hex(THEME_BTN_BG), 0);
        lv_obj_set_style_radius(b14, 10, 0);
        lv_obj_set_ext_click_area(b14, 10);
        lv_obj_add_event_cb(b14, on_14days, LV_EVENT_CLICKED, NULL);
        lv_obj_t * l = lv_label_create(b14);
        lv_label_set_text(l, tr("14 dagen", "14 days"));
        lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_style_text_font(l, (DISP_VER < 600) ? SF(16) : SF(18), 0);
        lv_obj_center(l);
        /* the title shares the row: keep it clear of the button */
        if (lbl_title) lv_obj_set_width(lbl_title, right_w - 76 - ((DISP_HOR < 1000) ? 130 : 160));
    }

    lv_obj_move_foreground(close_btn);
    refresh_cb(NULL);
    if (!refresh_timer) refresh_timer = lv_timer_create(refresh_cb, 5000, NULL);
    return scr_root;
}
