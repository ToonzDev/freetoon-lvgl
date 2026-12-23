/*
 * Forecast detail screen (opened from the home screen).
 *
 *   [ Radar (played from memory) / 3 uur / 24 uur rain graph | report title + text ]
 *   [ 5-day (or hourly) forecast strip across the bottom ]
 *
 * The left box switches between the Buienradar radar with a play / pause
 * bar and the 3 h / 24 h rain graphs (rain_graph.c); the right column is
 * Buienradar's weather report. "14 dagen" opens screen_weather14.c, a card
 * in the strip the hourly view of that day.
 */
#include "screens.h"
#include "display.h"
#include "i18n.h"
#include "weather.h"
#include "icons.h"
#include "settings.h"
#include "theme.h"
#include "radar_player.h"
#include "radar_math.h"
#include "buienradar_rain.h"
#include "rain_graph.h"
#include "wxblock.h"
#include "ui_page.h"
#include "ui_style.h"   /* UI_OK: the spinner, as on the update screen */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static lv_obj_t * scr_root = NULL;
static lv_obj_t * lbl_title;
static lv_obj_t * lbl_body;
static lv_obj_t * lbl_attr;   /* source line: Buienradar, plus Google when the report is translated */
static lv_obj_t * body_scroll_obj = NULL;   /* the scroll box round lbl_body: placed under the title */
static int body_bottom = 0;                  /* its bottom edge (screen y) */
/* The 5 cards under the radar: one reusable weather block each (wxblock.c). */
static wxb_t * fc_blk[WEATHER_FORECAST_DAYS];
static lv_obj_t * radar_img = NULL;
static int radar_loaded = 0;
/* Identity of the GIF file we loaded. weather.c swaps in each new radar by
 * `mv`, which gives a new inode; an open decoder keeps the old file, so without
 * this check the radar stayed at whatever it was on first view. */
static rp_file_id_t radar_seen;
#define RADAR_FILE WEATHER_RADAR_FILE   /* weather.c fetches it while the radar is on show */

static void radar_note_loaded(void) { rp_file_id_get(RADAR_FILE, &radar_seen); }

/* 1 if there is a radar file and it is not the one currently loaded. A GIF
 * too old to pass for now (weather.h: back after hours) does not count: the
 * radar waits for the fresh one, which showing the radar view asks for. */
static int radar_file_new(void) {
    rp_file_id_t now;
    if (!rp_file_id_get(RADAR_FILE, &now)) return 0;
    if (weather_radar_age((long)now.mtime) > WEATHER_RADAR_SHOW_MAX_S) return 0;
    if (!radar_loaded) return 1;
    return !rp_file_id_same(&now, &radar_seen);
}
static lv_timer_t * refresh_timer = NULL;


static int fc_view_mode = 0; /* 0 = Radar, 1 = 3h, 2 = 24h */
static lv_obj_t * btn_view_radar = NULL;
static lv_obj_t * btn_view_3h = NULL;
static lv_obj_t * btn_view_24h = NULL;
static lv_obj_t * fc_rain_cont = NULL;
static rg_t * fc_rain_rg = NULL;     /* the 3 h / 24 h rain graph (rain_graph.c) */

/* ---- radar player: play/pause + time slider (code below radar_anim_cb).
 * Plays by itself; the slider shows and picks the frame. Runs on the frames
 * scaled once (radar_cur), so a seek is only an image swap. */
static lv_obj_t * radar_bar = NULL, * radar_btn = NULL, * radar_btn_lbl = NULL, * radar_slider = NULL;
static int radar_playing = 1;

/* ---- radar: frames scaled once, played from memory ---------------------------
 * Buienradar's radar is a GIF of up to RADAR_FRAMES (20) frames, fetched at exactly
 * RADAR_W x RADAR_H (weather.c), so the zoom is 1:1 and the conversion only
 * decodes the frame and bakes in the rounded corners. Drawing it as an lv_gif
 * with lv_img_set_zoom() scaled every frame, on every redraw, in software, on a
 * CPU without a floating point unit: slow. Now each frame is decoded and scaled
 * once, when a GIF is loaded, and kept as a plain TRUE_COLOR image; playing the
 * animation only swaps the image source, which is just a copy to the screen.
 *
 * The conversion is radar_player.c (shared with the home tile and the dim
 * block): a decode thread and LVGL's own scaling (lv_snapshot) in small steps,
 * so the screen stays responsive. This file decides what to show and play.
 *
 * Memory: the frames only exist while this screen is on show. They are freed
 * when it is left and rebuilt when it is opened again.
 * A frame is w x h x sizeof(lv_color_t): on Toon 1 (16 bit) 338x362x2 =
 * 245 KB (20 frames 4.9 MB), on Toon 2 (32 bit) 428x444x4 = 760 KB (20 frames
 * 15 MB). While a new GIF is converted the old frames stay on screen, so for
 * a moment two sets are in memory. */
#define RADAR_PLAY_MS    500       /* per place on the slider (Buienradar's own frame delay) */

#define RADAR_FRAME_RADIUS 12      /* corner radius of the frame the radar sits in */

static rp_set_t *      radar_cur   = NULL;     /* the frames on show */
static rp_builder_t *  radar_build = NULL;     /* the conversion of a new GIF, running */
static lv_timer_t *    radar_anim_timer = NULL;
static int             radar_idx = 0;          /* place on the slider, 0..radar_places()-1;
                                                * its frame may not be built yet */
static lv_obj_t *      radar_frame_obj = NULL; /* the bordered box the radar sits in */
static lv_obj_t *      radar_track = NULL;     /* the slider track (our own) ... */
static lv_obj_t *      radar_buffer = NULL;    /* ... and its lighter, built part */
/* A GIF with more frames than the set on show (the still picture the tile
 * left on disk, or a set that stopped early) is built as a first set: the
 * frames on show go as soon as the first new one is ready, and the radar then
 * plays on while the rest is built. Without it the 3 old frames looped until
 * the whole new set was done, with a buffer bar that stood still. */
static int             radar_upgrading = 0;
/* A conversion that ended with fewer frames than the GIF holds is tried again,
 * at most RADAR_RETRY_MAX times for the same file. */
#define RADAR_RETRY_MAX 2
static int             radar_retries = 0;
static rp_file_id_t    radar_retry_file;
/* The first frame while the GIF is still coming in: weather.c's curl writes
 * WEATHER_RADAR_PART, and once its first frame is complete that part (with
 * a GIF end) is copied to RADAR_HEAD_FILE and shown, ~2-4 s before the whole
 * GIF is in on a Toon 1. The full GIF then takes over as an upgrade (above).
 * radar_cur_head: the set on show is that one frame (the slider keeps its
 * full length, the knob waits). */
#define RADAR_HEAD_FILE "/tmp/toonui_radar_head.gif"
static int             radar_cur_head = 0;
static int             radar_head_building = 0;   /* the build running is that first frame */
static lv_obj_t *      radar_spin = NULL;      /* loading spinner while the map is empty */

/* The set that plays: the one on show, else the first one while it is built. */
static const rp_set_t * radar_play_set(void) {
    if (radar_cur) return radar_cur;
    return radar_build ? rp_build_frames(radar_build) : NULL;
}

/* How many places are built (playable / scrubbable). */
static int radar_built(void) {
    const rp_set_t * s = radar_play_set();
    return s ? s->n : 0;
}

static void radar_set_free(rp_set_t * set) {
    if (!set) return;
    rp_set_free(set);
    free(set);
}

/* The spinner in the middle of the map while there is no picture to show
 * (radar view only), the same as the one at the top of the update screen. */
static void radar_spin_sync(int empty) {
    int want = empty && radar_frame_obj && fc_view_mode == 0;
    if (want && !radar_spin) {
        radar_spin = lv_spinner_create(radar_frame_obj, 1000, 60);
        lv_obj_set_size(radar_spin, SX(36), SX(36));
        lv_obj_set_style_arc_width(radar_spin, 3, LV_PART_MAIN);
        lv_obj_set_style_arc_width(radar_spin, 3, LV_PART_INDICATOR);
        lv_obj_set_style_arc_color(radar_spin, lv_color_hex(0x000000), LV_PART_MAIN);
        lv_obj_set_style_arc_opa(radar_spin, LV_OPA_20, LV_PART_MAIN);
        lv_obj_set_style_arc_color(radar_spin, lv_color_hex(UI_OK), LV_PART_INDICATOR);
        lv_obj_clear_flag(radar_spin, LV_OBJ_FLAG_CLICKABLE);   /* a tap goes to the map (play/pause) */
        lv_obj_add_flag(radar_spin, LV_OBJ_FLAG_IGNORE_LAYOUT);
        lv_obj_center(radar_spin);
    } else if (!want && radar_spin) {
        lv_obj_del(radar_spin);
        radar_spin = NULL;
    }
}

/* Point the image at frame f, or hide it (f NULL: the frame it shows is about to go away). */
static void radar_show(const rp_frame_t * f) {
    if (!radar_img) return;
    if (!f) {
        lv_obj_add_flag(radar_img, LV_OBJ_FLAG_HIDDEN);
        radar_spin_sync(1);
        return;
    }
    radar_spin_sync(0);
    int resized = lv_obj_get_width(radar_img) != f->img->header.w || lv_obj_get_height(radar_img) != f->img->header.h;
    lv_img_set_src(radar_img, f->img);
    if (resized) lv_obj_center(radar_img);
    if (fc_view_mode == 0) lv_obj_clear_flag(radar_img, LV_OBJ_FLAG_HIDDEN);
}

/* The frame for place k on the slider. The slider has radar_places()
 * places, as if every frame were there: a place whose frame is not built yet
 * shows the newest frame that is (NULL: none at all). While a first set is
 * still being built (no set on show yet) its finished frames are used. */
static const rp_frame_t * radar_frame_at(int k) {
    const rp_set_t * s = radar_play_set();
    int i = rp_frame_at(k, s ? s->n : 0);
    return i < 0 ? NULL : &s->f[i];
}

static void radar_anim_cb(lv_timer_t * t);

/* The player runs whenever the radar view is on show, with or without frames. */
static void radar_anim_run(int run) {
    if (!radar_anim_timer) {
        if (!run) return;
        radar_anim_timer = lv_timer_create(radar_anim_cb, RADAR_PLAY_MS, NULL);
    }
    if (run) lv_timer_resume(radar_anim_timer);
    else lv_timer_pause(radar_anim_timer);
}

/* Places on the slider: the frames of the set on show once one is complete
 * (Buienradar does not always send RADAR_FRAMES: 19 on 9 Dec, 20 on 7 Dec),
 * else RADAR_FRAMES while the first set is still being built and its length
 * is not known yet. With a fixed RADAR_FRAMES the knob could never reach the
 * end of a shorter GIF. */
static int radar_places(void) {
    return rp_places(radar_cur && !radar_cur_head ? radar_cur->n : 0, RADAR_FRAMES);
}

/* The slider is always there: a new frame never moves the knob; playing only
 * moves it to a built frame. Its length follows the set on show. */
static void radar_slider_sync(void) {
    if (!radar_slider) return;
    if (radar_idx > radar_places() - 1) radar_idx = radar_places() - 1;
    lv_slider_set_range(radar_slider, 0, radar_places() - 1);
    lv_slider_set_value(radar_slider, radar_idx, LV_ANIM_OFF);
    lv_obj_clear_flag(radar_bar, LV_OBJ_FLAG_HIDDEN);
}

static void radar_show_place(void) {
    const rp_frame_t * f = radar_frame_at(radar_idx);
    if (f) radar_show(f);
}

/* Buffer bar: the slider track is dark; the part whose frames are built is
 * filled lighter (like a video player's buffer). It grows frame by frame to
 * the whole track, and stays full when the radar is ready, so finishing never
 * changes the colour. A new GIF replacing a full set: the full set plays on,
 * so the track stays full. */
static void radar_build_hint(void) {
    if (!radar_track || !radar_buffer) return;
    lv_coord_t w = lv_obj_get_width(radar_track);
    /* the frames that can be played: a whole set, or a first set growing.
     * The fill reaches one step past the newest built frame (the one being
     * built now), so it shows ahead of the knob even when that caught up. */
    lv_obj_set_width(radar_buffer, rp_buffer_width(w, radar_built(), radar_places()));
}

/* Play: move on only when the next frame is built. While a first set is
 * still being built the knob waits for each frame, so it moves slower. */
static void radar_anim_cb(lv_timer_t * t) {
    (void)t;
    if (!radar_playing) return;
    int nx = rp_next_place(radar_idx, radar_built(), radar_places());   /* wraps at the end */
    if (nx < 0) return;                                                  /* not built yet: wait */
    radar_idx = nx;
    if (radar_slider) lv_slider_set_value(radar_slider, radar_idx, LV_ANIM_OFF);
    radar_show_place();
}

static void radar_seek(int k) {
    /* not past what is cached: the knob sticks to the newest built frame
     * (none built yet: the first place) */
    k = rp_clamp_place(k, radar_built(), radar_places());
    radar_idx = k;
    if (radar_slider) lv_slider_set_value(radar_slider, k, LV_ANIM_OFF);
    radar_show_place();
}
static void radar_btn_paint(void) {
    if (radar_btn_lbl) lv_label_set_text(radar_btn_lbl, radar_playing ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
}
/* Pause / play flash over the map, like a video player: a round dark badge
 * with the new state's symbol fades in and out (RADAR_FLASH_MS). Only an
 * opacity change of one small object: cheap on a Toon 1. */
#define RADAR_FLASH_MS 700
static lv_obj_t * radar_flash_obj = NULL, * radar_flash_lbl = NULL;

static void radar_flash_anim_cb(void * var, int32_t v) {
    /* v 0..1000: fast in (first 25%), slow out */
    int opa = v < 250 ? v * 255 / 250 : (1000 - v) * 255 / 750;
    /* bg and text opacity (not the object's own opa: that needs a layer buffer) */
    lv_obj_set_style_bg_opa((lv_obj_t *)var, (lv_opa_t)(opa * 153 / 255), 0);   /* badge: 60% at most */
    lv_obj_set_style_text_opa(radar_flash_lbl, (lv_opa_t)opa, 0);
}
static void radar_flash(void) {
    if (!radar_flash_obj) return;
    lv_label_set_text(radar_flash_lbl, radar_playing ? LV_SYMBOL_PLAY : LV_SYMBOL_PAUSE);
    lv_obj_center(radar_flash_lbl);
    lv_anim_del(radar_flash_obj, radar_flash_anim_cb);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, radar_flash_obj);
    lv_anim_set_exec_cb(&a, radar_flash_anim_cb);
    lv_anim_set_values(&a, 0, 1000);
    lv_anim_set_time(&a, RADAR_FLASH_MS);
    lv_anim_set_path_cb(&a, lv_anim_path_linear);
    lv_anim_start(&a);
}
static void on_radar_btn(lv_event_t * e) {
    (void)e;
    radar_playing = !radar_playing;
    radar_btn_paint();
    radar_flash();
}
/* Dragging the slider pauses and shows that frame. */
static void on_radar_slider(lv_event_t * e) {
    radar_playing = 0;
    radar_btn_paint();
    radar_seek(lv_slider_get_value(lv_event_get_target(e)));
}

/* Stop converting a GIF and drop what was built so far. */
static void radar_load_abort(void) {
    radar_upgrading = 0;
    radar_head_building = 0;
    if (radar_build) {
        /* the image may be showing frame 0 of the set being built (first load) */
        if (!radar_cur) radar_show(NULL);
        rp_build_free(radar_build);
        radar_build = NULL;
        if (!radar_cur) radar_show_place();     /* (nothing left to show) */
    }
    radar_build_hint();
}

/* Everything radar goes: conversion, frames, animation. */
static void radar_free_all(void) {
    radar_load_abort();
    if (radar_anim_timer) { lv_timer_del(radar_anim_timer); radar_anim_timer = NULL; }
    radar_show(NULL);
    radar_set_free(radar_cur);
    radar_cur = NULL;
    radar_cur_head = 0;
    radar_idx = 0;
    radar_loaded = 0;
    radar_retries = 0;
    memset(&radar_retry_file, 0, sizeof radar_retry_file);
    radar_slider_sync();
    radar_build_hint();
}

static void radar_wait_start(void);

/* The conversion is over (all frames, or the GIF ended / went wrong): put the
 * new set on show. */
static void radar_on_done(void * ctx) {
    (void)ctx;
    rp_builder_t * b = radar_build;
    radar_build = NULL;
    int head = radar_head_building;
    radar_head_building = 0;
    /* the GIF these frames really come from (not for the first-frame file: that is not the GIF) */
    if (!head) rp_build_source(b, &radar_seen);
    rp_set_t * set = calloc(1, sizeof *set);
    if (set) rp_build_take(b, set);
    rp_build_free(b);
    if (!set || set->n == 0) { radar_set_free(set); radar_wait_start(); return; }

    rp_set_t * old = radar_cur;
    radar_cur = set;
    radar_cur_head = head;
    radar_upgrading = 0;
    if (radar_cur_head) {                     /* the first frame only: the whole GIF follows */
        fprintf(stderr, "[radar] rain screen: first frame on show while the GIF comes in\n");
        radar_slider_sync();
        radar_show_place();
        radar_set_free(old);
        radar_build_hint();
        radar_wait_start();
        return;
    }
    radar_slider_sync();                      /* its length: this set's frame count */
    radar_show_place();                       /* same place: the image leaves the old frames ... */
    radar_set_free(old);                      /* ... before they are freed */
    radar_build_hint();

    /* Fewer frames than the GIF on disk holds (an out-of-memory or decoder
     * stop, see the "[radar] conversion ended" log): build it again, from the
     * start, as an upgrade. Only for the file this set was made from: a newer
     * one is picked up by radar_file_new() anyway. */
    rp_file_id_t now;
    int want = rp_gif_frames(RADAR_FILE);
    if (want > RADAR_FRAMES) want = RADAR_FRAMES;
    int same = rp_file_id_get(RADAR_FILE, &now) && rp_file_id_same(&now, &radar_seen);
    fprintf(stderr, "[radar] rain screen: %d frames on show (GIF on disk: %d frames, %s)\n",
            set->n, rp_gif_frames(RADAR_FILE), same ? "the same file" : "a newer file");
    if (!same) {
        /* the GIF was replaced while these frames were built (the full one
         * after the still picture): load it now, not at the next 5 s refresh */
        radar_wait_start();
    } else if (set->n < want) {
        if (!rp_file_id_same(&now, &radar_retry_file)) { radar_retry_file = now; radar_retries = 0; }
        if (radar_retries < RADAR_RETRY_MAX) {
            radar_retries++;
            fprintf(stderr, "[radar] %d of %d frames built: building again (%d of %d)\n",
                    set->n, want, radar_retries, RADAR_RETRY_MAX);
            radar_loaded = 0;                 /* radar_file_new(): the next look starts it */
            radar_wait_start();
        }
    } else if (set->n <= RADAR_STILL_FRAMES) {
        radar_wait_start();                   /* the still picture: the moving map follows within seconds */
    }
}

/* A frame is finished. No frames on show yet: show each new frame as soon as
 * it is ready, so the radar starts moving while the rest is still converted. */
static void radar_on_frame(void * ctx, const rp_frame_t * f) {
    (void)ctx; (void)f;
    if (radar_upgrading && radar_cur && radar_build && rp_build_frames(radar_build)->n >= 1) {
        /* the first new frame is on screen: the old set goes, the new one plays on */
        rp_set_t * old = radar_cur;
        radar_cur = NULL;
        radar_cur_head = 0;
        radar_upgrading = 0;
        radar_idx = 0;
        radar_slider_sync();                  /* places: RADAR_FRAMES until the set is complete */
        radar_show_place();
        radar_set_free(old);
    }
    if (!radar_cur) radar_show_place();
    radar_build_hint();
}

/* The conversion only runs while this screen is on show. */
static int radar_on_show(void * ctx) {
    (void)ctx;
    return scr_root && lv_scr_act() == scr_root;
}

/* Start converting RADAR_FILE (a first set, or a replacement for the one on show). */
/* Start a conversion of `path` (GIF frames 0..last). 0: there is no map to fill. */
static int radar_build_from(const char * path, int last, int one_go) {
    lv_obj_t * frame = radar_img ? lv_obj_get_parent(radar_img) : NULL;
    int fw = frame ? lv_obj_get_content_width(frame) : 0;
    int fh = frame ? lv_obj_get_content_height(frame) : 0;
    if (fw < 16 || fh < 16) return 0;
    rp_cfg_t c = {
        .path = path,
        .parent = frame,
        .w = fw, .h = fh,
        .first = 0, .last = last,
        .bg = THEME_BG,
        .radius = RADAR_FRAME_RADIUS - 1,      /* inside the 1 px border */
        .frame_look = 1,
        .anchor = RP_ANCHOR_LEFT_VCENTER,
        .delay_min_ms = 20, .delay_fallback_ms = 20,
        .one_go = one_go,
        .on_show = radar_on_show, .on_frame = radar_on_frame, .on_done = radar_on_done,
    };
    radar_build = rp_build_start(&c);
    return 1;
}

/* Nothing on show and the GIF still coming in: once its first frame is
 * complete in WEATHER_RADAR_PART, show that frame (RADAR_HEAD_FILE). Read
 * from the start each look (0.25 s); a frame is ~30-60 KB, so only the first
 * RADAR_HEAD_MAX bytes are read. */
#define RADAR_HEAD_MAX (256 * 1024)
static void radar_head_try(void) {
    if (radar_cur || radar_build || !weather_radar_fetching()) return;
    FILE * f = fopen(WEATHER_RADAR_PART, "rb");
    if (!f) return;
    unsigned char * d = malloc(RADAR_HEAD_MAX + 1);
    long n = d ? (long)fread(d, 1, RADAR_HEAD_MAX, f) : 0;
    fclose(f);
    long len = d ? rp_gif_head_len(d, n, 1) : 0;
    int ok = 0;
    if (len > 0 && weather_radar_fetching()) {  /* (still this fetch's part) */
        d[len] = 0x3B;                           /* the GIF end */
        FILE * o = fopen(RADAR_HEAD_FILE ".tmp", "wb");
        ok = o && fwrite(d, 1, (size_t)len + 1, o) == (size_t)len + 1;
        if (o && fclose(o) != 0) ok = 0;
        ok = ok && rename(RADAR_HEAD_FILE ".tmp", RADAR_HEAD_FILE) == 0;
    }
    free(d);
    if (!ok) return;
    if (!radar_build_from("S:" RADAR_HEAD_FILE, 0, 1) || !radar_build) return;
    radar_head_building = 1;
    radar_build_hint();
}

static void radar_load_start(void) {
    radar_load_abort();
    lv_obj_t * frame = radar_img ? lv_obj_get_parent(radar_img) : NULL;
    int fw = frame ? lv_obj_get_content_width(frame) : 0;
    int fh = frame ? lv_obj_get_content_height(frame) : 0;
    if (fw < 16 || fh < 16) {                  /* no radar picture to fill: nothing to convert */
        radar_loaded = 1;
        radar_note_loaded();
        return;
    }
    int upgrade = radar_cur && rp_gif_frames(RADAR_FILE) > radar_cur->n;
    rp_cfg_t c = {
        .path = "S:" RADAR_FILE,
        .parent = frame,
        .w = fw, .h = fh,
        .first = 0, .last = RADAR_FRAMES - 1,
        .bg = THEME_BG,
        .radius = RADAR_FRAME_RADIUS - 1,      /* inside the 1 px border */
        .frame_look = 1,
        .anchor = RP_ANCHOR_LEFT_VCENTER,
        .delay_min_ms = 20, .delay_fallback_ms = 20,
        .one_go = radar_cur == NULL || upgrade,
        .on_show = radar_on_show, .on_frame = radar_on_frame, .on_done = radar_on_done,
    };
    radar_build = rp_build_start(&c);
    if (!radar_build) { radar_loaded = 0; return; }
    radar_upgrading = upgrade;
    radar_loaded = 1;
    radar_note_loaded();
    radar_build_hint();
}

/* Waiting for a fresh GIF (none on disk, or too old to show): look every
 * half second instead of at the next 5 s refresh. weather.c fetches it within
 * about a second, so the empty radar lasted up to 5 s for nothing. */
#define RADAR_WAIT_MS   250                 /* (also how soon the first frame of a GIF coming in shows) */
#define RADAR_WAIT_MAX  240                 /* 60 s, then the 5 s refresh carries on */
static lv_timer_t * radar_wait_timer = NULL;
static int radar_wait_n = 0;
static void radar_ensure(void);
static void radar_wait_cb(lv_timer_t * t) {
    (void)t;
    if (!scr_root || fc_view_mode != 0 || lv_scr_act() != scr_root || radar_build
        || ++radar_wait_n > RADAR_WAIT_MAX) {
        lv_timer_del(radar_wait_timer);
        radar_wait_timer = NULL;
        return;
    }
    radar_ensure();
}
static void radar_wait_start(void) {
    radar_wait_n = 0;
    if (!radar_wait_timer) radar_wait_timer = lv_timer_create(radar_wait_cb, RADAR_WAIT_MS, NULL);
}

/* The radar is wanted (radar view): load it when there is no frame set yet, or the GIF on
 * disk is a newer one than the frames on show. `loading_screen`: called while this screen
 * is being loaded, when lv_scr_act() is still the previous one. */
static void radar_ensure_for(int loading_screen) {
    if (!scr_root || fc_view_mode != 0) return;
    if (!loading_screen && lv_scr_act() != scr_root) return;
    weather_radar_want(2, WEATHER_RADAR_WANT_UI_S);       /* on show: fetch it now if it is old */
    if (radar_build) return;                              /* already converting */
    rp_file_id_t file;
    if (!rp_file_id_get(RADAR_FILE, &file) || access(RADAR_FILE, R_OK) != 0) {
        radar_head_try();
        radar_wait_start();
        return;
    }
    /* too old to pass for now: the empty radar until the fresh one comes */
    if (weather_radar_age((long)file.mtime) > WEATHER_RADAR_SHOW_MAX_S) {
        radar_head_try();
        radar_wait_start();
        return;
    }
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
        if (radar_img && radar_frame_at(radar_idx)) lv_obj_clear_flag(radar_img, LV_OBJ_FLAG_HIDDEN);
        radar_spin_sync(radar_frame_at(radar_idx) == NULL);
        radar_anim_run(1);
        radar_ensure();
        if (fc_rain_cont) lv_obj_add_flag(fc_rain_cont, LV_OBJ_FLAG_HIDDEN);
    } else {
        if (radar_img) lv_obj_add_flag(radar_img, LV_OBJ_FLAG_HIDDEN);
        radar_spin_sync(0);
        radar_anim_run(0);
        if (fc_rain_cont) lv_obj_clear_flag(fc_rain_cont, LV_OBJ_FLAG_HIDDEN);

        buienradar_rain_snapshot_t snap;
        buienradar_rain_get_snapshot(&snap);
        if (!snap.is_valid) {
            buienradar_rain_refresh_async();
        }
        if (fc_rain_rg) rg_set_snapshot(fc_rain_rg, &snap, fc_view_mode == 2 ? RG_SPAN_24H : RG_SPAN_3H);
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

/* The X: stop the radar timer first; 0 = ui_page then pops as usual. */
static int on_close_hook(void * u) {
    (void)u;
    radar_anim_run(0);
    return 0;
}

static void fc_fill(void);

static void refresh_cb(lv_timer_t * t) {
    (void)t;
    if (!scr_root) return;
    if (lv_scr_act() != scr_root) {
        radar_anim_run(0);
        /* covered, then the stack under it collapsed (auto-home) or the Toon
         * dimmed: nothing brings this screen back soon, let the frames go */
        if ((radar_cur || radar_build) && (!ui_stack_has(scr_root) || ui_is_dimmed()))
            radar_free_all();
        return;
    }
    if (fc_view_mode == 0) {
        radar_anim_run(1);
        /* the radar is on show: weather.c keeps it fresh (every 5 minutes) */
        weather_radar_want(2, WEATHER_RADAR_WANT_UI_S);
    }
    if (fc_view_mode != 0) {
        update_forecast_view_mode();
    }
    /* (Re)load when a new radar GIF has arrived — only while the radar view is showing. */
    if (radar_img && fc_view_mode == 0 && radar_file_new()) radar_ensure();
    fc_fill();
}

/* The report text and the forecast strip from the weather snapshot. Also
 * called while the screen is being built (it is not the active screen yet,
 * so refresh_cb does nothing then): the screen opens with what the home
 * screen just showed instead of "--" until the first refresh, 5 s later. */
static void fc_fill(void) {
    weather_state_t wx;
    weather_get_snapshot(&wx);
    /* only when the text changed: re-setting the long report re-wraps it
     * every refresh, which the Toon 1 notices */
    if (strcmp(lv_label_get_text(lbl_title), wx.weatherreport_title)) lv_label_set_text(lbl_title, wx.weatherreport_title);
    if (strcmp(lv_label_get_text(lbl_body),  wx.weatherreport_text))  lv_label_set_text(lbl_body,  wx.weatherreport_text);
    if (lbl_attr) {                               /* the translation can come in after the screen was built */
        const char * attr = weather_report_translated()
            ? "Source: www.buienradar.nl - Translated by Google"
            : tr("Bron: www.buienradar.nl", "Source: www.buienradar.nl");
        if (strcmp(lv_label_get_text(lbl_attr), attr)) lv_label_set_text(lbl_attr, attr);
    }
    if (body_scroll_obj) {                        /* the body starts under the title, 1 or 2 lines */
        lv_obj_update_layout(lbl_title);
        int y = lv_obj_get_y(lbl_title) + lv_obj_get_height(lbl_title) + 4;
        if (lv_obj_get_y(body_scroll_obj) != y || lv_obj_get_height(body_scroll_obj) != body_bottom - y) {
            lv_obj_set_y(body_scroll_obj, y);
            lv_obj_set_height(body_scroll_obj, body_bottom - y);
        }
    }

    int show_hourly = settings.forecast_mode != FORECAST_DAILY
                      && wx.hour_count > 0;
    for (int i = 0; i < WEATHER_FORECAST_DAYS; i++) {
        if (!fc_blk[i]) continue;
        wxb_data_t d;
        memset(&d, 0, sizeof d);
        d.temp = d.temp2 = WXB_NO_TEMP;
        d.wind_bft = -1;
        if (show_hourly && i < wx.hour_count) {
            const weather_hour_t * h = &wx.hours[i];
            snprintf(d.label, sizeof d.label, "%s", h->label);
            d.temp = weather_hour_display_temp(h);
            snprintf(d.icon, sizeof d.icon, "%s", h->icon);
            snprintf(d.wind_dir, sizeof d.wind_dir, "%s", h->wind_dir);
            d.wind_bft = h->wind_bft;
        } else if (!show_hourly && i < wx.day_count) {
            const weather_day_t * dd = &wx.days[i];
            snprintf(d.label, sizeof d.label, "%s", dd->day);
            d.temp = dd->max_temp;
            d.temp2 = dd->min_temp;
            snprintf(d.icon, sizeof d.icon, "%s", dd->icon);
            snprintf(d.wind_dir, sizeof d.wind_dir, "%s", dd->wind_dir);
            d.wind_bft = dd->wind_bft;
        } else continue;
        wxb_set(fc_blk[i], &d);
    }
}

/* The frames live as long as the forecast screen is in use: built when it is
 * loaded, KEPT while a screen of its own is on top of it (14 dagen, an hourly
 * day view: back shows the radar at once, no new conversion), freed when the
 * forecast screen itself is left (back to home, auto-home) or the Toon dims.
 * Switching to 3 uur / 24 uur keeps them too. */
static void on_screen_event(lv_event_t * e) {
    lv_event_code_t code = lv_event_get_code(e);
    /* Opened (again): always playing, whatever it was when left. */
    if (code == LV_EVENT_SCREEN_LOAD_START) {
        radar_playing = 1;
        radar_btn_paint();
        radar_ensure_after_load();
    }
    else if (code == LV_EVENT_SCREEN_LOADED) { if (fc_view_mode == 0) radar_anim_run(1); }
    else if (code == LV_EVENT_SCREEN_UNLOADED) {
        if (!ui_stack_has(scr_root) || ui_is_dimmed()) radar_free_all();
        else radar_anim_run(0);                         /* covered: keep the frames, stop the timer */
    }
    else if (code == LV_EVENT_DELETE) {
        radar_free_all();
        radar_bar = radar_btn = radar_btn_lbl = radar_slider = NULL;
        radar_flash_obj = radar_flash_lbl = NULL;   /* go with the screen */
        radar_frame_obj = NULL;
        radar_spin = NULL;                  /* (went with the frame) */
        radar_track = radar_buffer = NULL;
        lbl_attr = NULL;
    }
}

static int scr_light_mode = -1;

lv_obj_t * screen_forecast_create(void) {
#ifdef SIM
    if (getenv("SIM_FC_VIEW")) fc_view_mode = atoi(getenv("SIM_FC_VIEW"));   /* 0 radar, 1 = 3 h, 2 = 24 h */
#endif
    if (scr_root && scr_light_mode == THEME_KEY) return scr_root;
    if (scr_root) {
        radar_free_all();
        lv_obj_del(scr_root);
        scr_root = NULL;
        memset(fc_blk, 0, sizeof fc_blk);   /* freed with their parent */
        radar_img = NULL;
        radar_loaded = 0;
        btn_view_radar = NULL;
        btn_view_3h = NULL;
        btn_view_24h = NULL;
        fc_rain_cont = NULL;
        fc_rain_rg = NULL;
        radar_bar = radar_btn = radar_btn_lbl = radar_slider = NULL;
        radar_flash_obj = radar_flash_lbl = NULL;
        radar_frame_obj = NULL;
        radar_spin = NULL;                  /* (went with the frame) */
        radar_track = radar_buffer = NULL;
    }
    scr_light_mode = THEME_KEY;

    /* The page has no title text of its own: the left column is the radar (a fixed-size picture, it
     * cannot move under a 70 px header) and the report title sits in the right column (lbl_title).
     * So ui_page gives the root, the X and the "14 dagen" button; its header strip overlaps the radar
     * and must not catch taps meant for the map. */
    ui_page_t pg = ui_page_create("", 0);
    scr_root = pg.root;
    lv_obj_set_style_bg_color(scr_root, lv_color_hex(THEME_BG), 0);   /* this screen follows home_light_mode */
    lv_obj_clear_flag(pg.header, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(scr_root, on_screen_event, LV_EVENT_ALL, NULL);
    ui_page_set_on_close(&pg, on_close_hook, NULL);
    /* "14 dagen": the 14-day chart (screen_weather14.c), left of the X */
    ui_page_add_button_ex(&pg, tr("14 dagen", "14 days"), on_14days, NULL, UI_PAGE_BTN_NEUTRAL,
                          (DISP_HOR < 1000) ? 120 : 150);

    /* Radar box — Buienradar's precipitation map as a GIF of RADAR_FRAMES
       frames, fetched by weather.c (every 5 min while a radar is on show)
       and converted to plain images by radar_player.c (see above). */
    int rf_w = RADAR_BOX_W, rf_h = RADAR_BOX_H;
    int rf_x = (DISP_VER < 600) ? 12 : 18;
    int rf_y = (DISP_VER < 600) ? 12 : 16;
    lv_obj_t * radar_frame = lv_obj_create(scr_root);
    lv_obj_set_size(radar_frame, rf_w, rf_h);
    lv_obj_set_pos(radar_frame, rf_x, rf_y);
    lv_obj_set_style_bg_color(radar_frame, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_radius(radar_frame, RADAR_FRAME_RADIUS, 0);
    lv_obj_set_style_border_color(radar_frame, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(radar_frame, 1, 0);
    lv_obj_set_style_pad_all(radar_frame, 0, 0);
    /* No clip_corner here: with it every redraw of the radar went through a corner mask
     * (and no plain copy to the screen). The rounded corners are in the pictures instead
     * (radar_player.c), and the border is drawn over them. */
    lv_obj_set_style_border_post(radar_frame, true, 0);
    lv_obj_clear_flag(radar_frame, LV_OBJ_FLAG_SCROLLABLE);
    radar_frame_obj = radar_frame;

    /* Buienradar radar GIF. With our local gifdec patch the no-GCT
       case is now accepted; the per-frame LCT populates the palette. */
    radar_img = lv_img_create(radar_frame);
    lv_obj_add_flag(radar_img, LV_OBJ_FLAG_HIDDEN);      /* until the first frame is converted */
    lv_obj_clear_flag(radar_img, LV_OBJ_FLAG_CLICKABLE);
    radar_loaded = 0;

    /* Hidden play/pause: a tap in the centre of the map only. An invisible
     * box of half the map's size around its centre, cut back so it keeps
     * `gap` away from the view buttons (top right) and the play bar (bottom):
     * a missed tap on those never pauses the radar. Under them in the
     * stacking order, and under the 3 h / 24 h charts. */
    {
        const int gap = SX(28);
        int side = rf_w - 2, side_h = rf_h - 2;              /* inside the 1 px border */
        int stack_bottom = 6 + 3 * 26 + 2 * 4 + 6;          /* the view-button stack (pill_bar) */
        int stack_left = side - 6 - (((DISP_VER < 600) ? 70 : 80) + 6);
        int bar_top = side_h - SY(52);                        /* the play bar */
        int x0 = side / 4, x1 = side - side / 4;
        int y0 = side_h / 4, y1 = side_h - side_h / 4;
        if (y0 < stack_bottom + gap && x1 > stack_left - gap) y0 = stack_bottom + gap;
        if (y1 > bar_top - gap) y1 = bar_top - gap;
        lv_obj_t * tap = lv_obj_create(radar_frame);
        lv_obj_remove_style_all(tap);
        lv_obj_set_pos(tap, x0, y0);
        lv_obj_set_size(tap, x1 - x0, y1 > y0 ? y1 - y0 : 1);
        lv_obj_clear_flag(tap, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(tap, on_radar_btn, LV_EVENT_CLICKED, NULL);

        /* the pause / play flash: centred on the map, transparent until used */
        int fd = (DISP_VER < 600) ? 76 : 96;
        radar_flash_obj = lv_obj_create(radar_frame);
        lv_obj_remove_style_all(radar_flash_obj);
        lv_obj_set_size(radar_flash_obj, fd, fd);
        lv_obj_align(radar_flash_obj, LV_ALIGN_CENTER, 0, -SY(20));   /* above the play bar's middle */
        lv_obj_set_style_radius(radar_flash_obj, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(radar_flash_obj, lv_color_hex(0x000000), 0);
        lv_obj_set_style_bg_opa(radar_flash_obj, LV_OPA_TRANSP, 0);      /* the animation fades it in */
        lv_obj_clear_flag(radar_flash_obj, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        radar_flash_lbl = lv_label_create(radar_flash_obj);
        lv_obj_set_style_text_color(radar_flash_lbl, lv_color_hex(0xffffff), 0);
        lv_obj_set_style_text_opa(radar_flash_lbl, LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_font(radar_flash_lbl, &lv_font_montserrat_36, 0);
        lv_label_set_text(radar_flash_lbl, LV_SYMBOL_PAUSE);
        lv_obj_center(radar_flash_lbl);
    }
    /* Transport bar over the bottom of the map: play/pause + time slider.
     * Its bottom corners follow the frame's rounded ones (a clipping box a
     * little taller than the bar, so only its bottom corners cut anything),
     * or the bar's square corners show as faint pixels outside the border. */
    lv_obj_t * bar_clip = lv_obj_create(radar_frame);
    lv_obj_remove_style_all(bar_clip);
    lv_obj_set_size(bar_clip, rf_w - 2, SY(52) + RADAR_FRAME_RADIUS);
    lv_obj_align(bar_clip, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_radius(bar_clip, RADAR_FRAME_RADIUS - 1, 0);   /* inside the 1 px border */
    lv_obj_set_style_clip_corner(bar_clip, true, 0);
    lv_obj_clear_flag(bar_clip, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    radar_bar = lv_obj_create(bar_clip);
    lv_obj_remove_style_all(radar_bar);
    lv_obj_set_size(radar_bar, rf_w - 2, SY(52));
    lv_obj_align(radar_bar, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(radar_bar, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_bg_opa(radar_bar, LV_OPA_80, 0);
    lv_obj_clear_flag(radar_bar, LV_OBJ_FLAG_SCROLLABLE);
    radar_btn = lv_btn_create(radar_bar);
    lv_obj_set_size(radar_btn, SX(48), SY(38));
    lv_obj_align(radar_btn, LV_ALIGN_LEFT_MID, SX(8), 0);
    lv_obj_set_style_radius(radar_btn, 10, 0);
    lv_obj_set_style_shadow_width(radar_btn, 0, 0);
    lv_obj_set_style_bg_color(radar_btn, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_ext_click_area(radar_btn, 8);
    lv_obj_add_event_cb(radar_btn, on_radar_btn, LV_EVENT_CLICKED, NULL);
    radar_btn_lbl = lv_label_create(radar_btn);
    lv_obj_set_style_text_color(radar_btn_lbl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_center(radar_btn_lbl);
    lv_coord_t sl_w = rf_w - SX(48) - SX(8) * 2 - SX(28), sl_h = SY(8);
    lv_coord_t sl_x = SX(8) + SX(48) + SX(18);
    /* our own track under the slider: dark, the built part a bit lighter */
    radar_track = lv_obj_create(radar_bar);
    lv_obj_remove_style_all(radar_track);
    lv_obj_set_size(radar_track, sl_w, sl_h);
    lv_obj_align(radar_track, LV_ALIGN_LEFT_MID, sl_x, 0);
    lv_obj_set_style_radius(radar_track, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(radar_track, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_style_bg_opa(radar_track, LV_OPA_COVER, 0);
    lv_obj_set_style_clip_corner(radar_track, true, 0);
    lv_obj_clear_flag(radar_track, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    radar_buffer = lv_obj_create(radar_track);
    lv_obj_remove_style_all(radar_buffer);
    lv_obj_set_size(radar_buffer, 0, sl_h);
    lv_obj_set_style_bg_color(radar_buffer, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_bg_opa(radar_buffer, LV_OPA_40, 0);
    lv_obj_clear_flag(radar_buffer, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    radar_slider = lv_slider_create(radar_bar);
    lv_obj_set_size(radar_slider, sl_w, sl_h);
    lv_obj_align(radar_slider, LV_ALIGN_LEFT_MID, sl_x, 0);
    lv_obj_set_style_bg_opa(radar_slider, LV_OPA_TRANSP, LV_PART_MAIN);   /* our track shows */
    lv_obj_set_ext_click_area(radar_slider, 16);
    lv_obj_add_event_cb(radar_slider, on_radar_slider, LV_EVENT_VALUE_CHANGED, NULL);
    radar_playing = 1;
    radar_btn_paint();
    radar_slider_sync();             /* always there, also before the first frame */
    radar_build_hint();
    radar_spin_sync(radar_frame_at(radar_idx) == NULL);   /* empty map: the loading spinner */

    /* Expanded Rain Forecast container (3h / 24h charts) inside radar_frame */
    fc_rain_cont = lv_obj_create(radar_frame);
    lv_obj_set_size(fc_rain_cont, rf_w - 2, rf_h - 2);   /* inside the 1 px border */
    lv_obj_set_pos(fc_rain_cont, 0, 0);
    lv_obj_set_style_bg_color(fc_rain_cont, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_width(fc_rain_cont, 0, 0);
    lv_obj_set_style_radius(fc_rain_cont, RADAR_FRAME_RADIUS - 1, 0);   /* the frame's curve */
    lv_obj_set_style_pad_all(fc_rain_cont, 8, 0);
    lv_obj_clear_flag(fc_rain_cont, LV_OBJ_FLAG_SCROLLABLE);
    if (fc_view_mode == 0) lv_obj_add_flag(fc_rain_cont, LV_OBJ_FLAG_HIDDEN);

    /* The graph fills the container; the view buttons float over its top right corner. */
    int btn_w0 = (DISP_VER < 600) ? 70 : 80;
    /* The view buttons: big enough to hit (they were 26 px, 4 px apart); a touch margin of half the gap
     * around each, so a near miss still counts and never lands on the neighbour. */
    const int vb_h = (DISP_VER < 600) ? 34 : 40, vb_gap = 6;
    fc_rain_rg = rg_create(fc_rain_cont, rf_w - 2 - 16, rf_h - 2 - 16, RG_HEADER | RG_SPAN_ONLY);
    lv_obj_set_pos(rg_obj(fc_rain_rg), 0, 0);
    rg_set_bg(fc_rain_rg, THEME_CARD_BG);
    rg_reserve_corner(fc_rain_rg, btn_w0 + 6 + 6, 3 * vb_h + 2 * vb_gap + 6 + 6);

    /* Floating view selector: the three buttons stacked in the top-right
       corner, clear of the radar image's timestamp (top-left). */
    int btn_w = (DISP_VER < 600) ? 70 : 80;
    lv_obj_t * pill_bar = lv_obj_create(radar_frame);
    lv_obj_set_size(pill_bar, btn_w + 6, 3 * vb_h + 2 * vb_gap + 6);
    lv_obj_align(pill_bar, LV_ALIGN_TOP_RIGHT, -6, 6);
    lv_obj_set_style_bg_color(pill_bar, lv_color_hex(0x101722), 0);
    lv_obj_set_style_bg_opa(pill_bar, LV_OPA_80, 0);
    lv_obj_set_style_border_color(pill_bar, lv_color_hex(0x223344), 0);
    lv_obj_set_style_border_width(pill_bar, 1, 0);
    lv_obj_set_style_radius(pill_bar, 10, 0);
    lv_obj_set_style_pad_all(pill_bar, 3, 0);
    lv_obj_clear_flag(pill_bar, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    btn_view_radar = lv_btn_create(pill_bar);
    lv_obj_set_size(btn_view_radar, btn_w, vb_h);
    lv_obj_align(btn_view_radar, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_radius(btn_view_radar, 6, 0);
    lv_obj_set_ext_click_area(btn_view_radar, 2);
    lv_obj_add_event_cb(btn_view_radar, on_view_btn_click, LV_EVENT_CLICKED, (void *)(intptr_t)0);
    lv_obj_t * lr = lv_label_create(btn_view_radar);
    lv_label_set_text(lr, tr("Radar", "Radar"));
    lv_obj_set_style_text_font(lr, (DISP_HOR < DESIGN_HOR) ? SF(12) : SF(13), 0);   /* Toon 1: caption size, "24 hours" must fit */
    lv_obj_center(lr);

    btn_view_3h = lv_btn_create(pill_bar);
    lv_obj_set_size(btn_view_3h, btn_w, vb_h);
    lv_obj_align(btn_view_3h, LV_ALIGN_TOP_MID, 0, vb_h + vb_gap);
    lv_obj_set_style_radius(btn_view_3h, 6, 0);
    lv_obj_set_ext_click_area(btn_view_3h, 2);
    lv_obj_add_event_cb(btn_view_3h, on_view_btn_click, LV_EVENT_CLICKED, (void *)(intptr_t)1);
    lv_obj_t * l3 = lv_label_create(btn_view_3h);
    lv_label_set_text(l3, tr("3 uur", "3 hours"));
    lv_obj_set_style_text_font(l3, (DISP_HOR < DESIGN_HOR) ? SF(12) : SF(13), 0);   /* Toon 1: caption size, "24 hours" must fit */
    lv_obj_center(l3);

    btn_view_24h = lv_btn_create(pill_bar);
    lv_obj_set_size(btn_view_24h, btn_w, vb_h);
    lv_obj_align(btn_view_24h, LV_ALIGN_TOP_MID, 0, 2 * (vb_h + vb_gap));
    lv_obj_set_style_radius(btn_view_24h, 6, 0);
    lv_obj_set_ext_click_area(btn_view_24h, 2);
    lv_obj_add_event_cb(btn_view_24h, on_view_btn_click, LV_EVENT_CLICKED, (void *)(intptr_t)2);
    lv_obj_t * l24 = lv_label_create(btn_view_24h);
    lv_label_set_text(l24, tr("24 uur", "24 hours"));
    lv_obj_set_style_text_font(l24, (DISP_HOR < DESIGN_HOR) ? SF(12) : SF(13), 0);   /* Toon 1: caption size, "24 hours" must fit */
    lv_obj_center(l24);

    update_forecast_view_mode();

    /* Right side: title + body text */
    int right_x = rf_x + rf_w + (DISP_VER < 600 ? 12 : 20);
    int right_w = DISP_HOR - right_x - (DISP_VER < 600 ? 12 : 18);
    lbl_title = lv_label_create(scr_root);
    lv_obj_set_style_text_color(lbl_title, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl_title, (DISP_VER < 600 ? SF(22) : SF(28)), 0);
    /* Under the "14 dagen" / close row, the full column wide, wrapping to a
     * second line: Buienradar's titles ("Zonnig en warm, later wat wolken")
     * did not fit beside the buttons and were cut off. fc_fill puts the body
     * text under however many lines it took. */
    lv_obj_set_width(lbl_title, right_w);
    lv_label_set_long_mode(lbl_title, LV_LABEL_LONG_WRAP);
    lv_obj_align(lbl_title, LV_ALIGN_TOP_LEFT, right_x, (DISP_VER < 600) ? 58 : 68);
    lv_label_set_text(lbl_title, tr("Weersverwachting", "Weather forecast"));

    /* Body text — vertically-scrollable container cleanly below header (title + close button) */
    int body_y = (DISP_VER < 600) ? 90 : 106;      /* under one title line; fc_fill moves it */
    /* the last line of the column is the attribution (Buienradar's terms ask
     * for the name of the source next to its data): the text stops above it */
    int attr_h = (DISP_VER < 600) ? 18 : 22;
    int body_h = (rf_y + rf_h) - body_y - attr_h - 4;
    lv_obj_t * body_scroll = lv_obj_create(scr_root);
    body_scroll_obj = body_scroll;
    body_bottom = body_y + body_h;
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

    lbl_attr = lv_label_create(scr_root);
    lv_obj_set_style_text_color(lbl_attr, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(lbl_attr, SF(12), 0);
    lv_label_set_text(lbl_attr, tr("Bron: www.buienradar.nl", "Source: www.buienradar.nl"));   /* fc_fill: + Google */
    lv_obj_align(lbl_attr, LV_ALIGN_TOP_LEFT, right_x, rf_y + rf_h - attr_h);

    /* 5-day forecast strip — compact height to avoid whitespace, cleanly below radar & text */
    int col_w = (DISP_HOR - 20) / WEATHER_FORECAST_DAYS;
    int strip_y = (DISP_VER < 600) ? 386 : 476;   /* 10 px (Toon 1) / 14 px (Toon 2) under the map */
    int strip_h = (DISP_VER < 600) ? 86  : 112;
    for (int i = 0; i < WEATHER_FORECAST_DAYS; i++) {
        fc_blk[i] = wxb_create(scr_root, 10 + i * col_w, strip_y, col_w - 8, strip_h,
                               WXB_AUTO, WXB_CARD | WXB_TWOTONE | WXB_LIGHT);
        lv_obj_t * col = fc_blk[i]->root;
        lv_obj_add_flag(col, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(col, 4);
        lv_obj_add_event_cb(col, on_day_card_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }

    lv_obj_move_foreground(pg.header);    /* the X and "14 dagen" above the radar frame */
    fc_fill();                  /* at once, with the data the home screen has */
    if (!refresh_timer) refresh_timer = lv_timer_create(refresh_cb, 5000, NULL);
    return scr_root;
}

#ifdef SIM
/* For the simulator's "radar-test" mode (sim.c): the radar player's state and
 * where to tap. Not built into the Toon binaries. */
void screen_forecast_test_info(int * idx, int * built, int * playing, int * flash_opa,
                               int * slider_x, int * slider_y, int * map_x, int * map_y) {
    lv_area_t a;
    if (idx) *idx = radar_idx;
    if (built) *built = radar_built();
    if (playing) *playing = radar_playing;
    if (flash_opa) *flash_opa = radar_flash_lbl ? lv_obj_get_style_text_opa(radar_flash_lbl, 0) : -1;
    if (radar_slider) {
        lv_obj_get_coords(radar_slider, &a);
        if (slider_x) *slider_x = a.x2 - 1;                 /* the far end of the track */
        if (slider_y) *slider_y = (a.y1 + a.y2) / 2;
    }
    if (radar_frame_obj) {
        lv_obj_get_coords(radar_frame_obj, &a);
        if (map_x) *map_x = (a.x1 + a.x2) / 2;
        if (map_y) *map_y = (a.y1 + a.y2) / 2;
    }
}

/* Also for "radar-test": the slider's places and its maximum, and whether a
 * set is still being built (1) or the set on show is complete (0). */
int screen_forecast_test_retries(void) { return radar_retries; }
int screen_forecast_test_spinner(void) { return radar_spin != NULL; }
int screen_forecast_test_head(void) { return radar_cur_head; }
void screen_forecast_test_places(int * places, int * slider_max, int * loading) {
    if (places) *places = radar_places();
    if (slider_max) *slider_max = radar_slider ? (int)lv_slider_get_max_value(radar_slider) : -1;
    if (loading) *loading = (radar_build || !radar_cur) ? 1 : 0;
}

/* the frames of the set on show (or the first set while it grows), for the CRC dump */
int screen_forecast_test_frames(const lv_img_dsc_t ** img, uint32_t * delay, int max) {
    const rp_set_t * s = radar_play_set();
    int n = s ? s->n : 0;
    if (n > max) n = max;
    for (int i = 0; i < n; i++) { img[i] = s->f[i].img; delay[i] = s->f[i].delay_ms; }
    return n;
}
#endif
