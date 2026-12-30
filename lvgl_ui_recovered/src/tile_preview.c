/* tile_preview.c - see tile_preview.h. */
#include "tile_preview.h"
#include "home_internal.h"
#include "layout.h"
#include "display.h"
#include "theme.h"
#include "i18n.h"
#include "tile_waste.h"
#include "tile_sonos.h"
#include "tile_water.h"
#include "tile_energy.h"
#include "tile_smartplug.h"
#include "tile_family.h"
#include "tile_wxnow.h"
#include "tile_wifiqr.h"
#include "tile_vent.h"
#include "tile_pinned.h"
#include "tile_flows.h"
#include "tile_climate.h"
#include "tile_news.h"
#include "tile_eflow.h"
#include "tile_dial.h"
#include "tile_clock.h"
#include "clock_studio.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>

#define TP_JOBS    40      /* thumbnails waiting at the same time */
#define TP_CACHE   80      /* finished pictures kept */
#define TP_ROWS_MS 10      /* the shrinking works for this long per tick */
#define PXB LV_IMG_PX_SIZE_ALPHA_BYTE

typedef struct {
    int type, wc, hc, zoom;
    char title[40];
    lv_img_dsc_t dsc;       /* the finished picture (data: malloc'd) */
    int ref;                /* thumbnails that show it */
    int used;
    int stale;              /* dropped by tile_thumb_cache_clear() while still shown: freed with its last thumbnail */
} tp_pic_t;
static tp_pic_t g_cache[TP_CACHE];

typedef struct {
    lv_obj_t * obj;         /* the thumbnail; NULL = deleted, drop the job */
    int type, wc, hc, zoom;
    char title[40];
    lv_img_dsc_t * big;     /* the photo of the tile, while it is being shrunk */
    uint8_t * out; int sw, sh, row;
    int stage;              /* 0 free, 1 waiting for its photo, 2 being shrunk */
} tp_job_t;
static tp_job_t g_jobs[TP_JOBS];
static lv_timer_t * g_timer;
/* Real time: LVGL's own tick is not the wall clock in the sim, and on the Toon it stands still inside one timer call. */
static uint32_t ms_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint32_t)(t.tv_sec * 1000u + t.tv_nsec / 1000000u); }

/* ---- sizes ---------------------------------------------------------------------------------------------- */
void tile_preview_px(int wc, int hc, int * w, int * h) {
    int x, y, pw, ph;
    layout_cell_px(0, 0, wc, hc, &x, &y, &pw, &ph);
    if (w) *w = pw - 8;
    if (h) *h = ph - 8;
}
int tile_thumb_zoom(int percent) { return 256 * percent / 100 * 800 / DISP_HOR; }
void tile_thumb_px(int wc, int hc, int zoom, int * w, int * h) {
    int pw, ph;
    tile_preview_px(wc, hc, &pw, &ph);
    if (w) *w = pw * zoom / 256 > 0 ? pw * zoom / 256 : 1;
    if (h) *h = ph * zoom / 256 > 0 ? ph * zoom / 256 : 1;
}

int tile_preview_real(int type) {
    switch (type) {
    case LT_WASTE: case LT_SONOS: case LT_WATER: case LT_ENERGY: case LT_SMARTPLUG: case LT_FAMILY: case LT_WEATHER_NOW: case LT_WIFIQR:
    case LT_VENT: case LT_PINNED: case LT_HOMEY_FLOWS: case LT_CLIMATE:
    case LT_NEWS_SUMMARY: case LT_ENERGYFLOW: case LT_THERMO_DIAL: case LT_CAMERA: case LT_CAMERA2: case LT_CAMERA3: case LT_CAMERA4: case LT_CALENDAR:
    case LT_CLOCK: case LT_FORECAST: case LT_RAINFALL: case LT_NEWS_TICKER: case LT_CLOCKSTUDIO:
    case LT_LIGHTS: case LT_RADAR: case LT_THERMOSTAT:
        return 1;
    default:
        return 0;
    }
}

/* ---- the photo ------------------------------------------------------------------------------------------ */
static uint32_t accent_of(int type) {
    switch (type) {
    case LT_WASTE:  return 0x88dd66;
    case LT_SONOS:  return 0x2077a0;
    case LT_WATER:  return 0x44aaff;
    case LT_ENERGY: return 0xaa77ff;
    case LT_SMARTPLUG:   return 0x3fbf7f;
    case LT_FAMILY:      return 0xff8866;
    case LT_WEATHER_NOW: return 0x4488aa;
    case LT_WIFIQR:      return 0x2f8f6f;
    case LT_VENT:        return 0x66bbdd;
    case LT_PINNED:      return 0x4a6fa5;
    case LT_HOMEY_FLOWS: return 0xc062d8;
    case LT_CLIMATE:     return 0x4fb3a9;
    case LT_NEWS_SUMMARY: return 0x6666aa;
    case LT_ENERGYFLOW:  return 0xc9a227;
    case LT_THERMO_DIAL: return 0x3b6fb0;
    case LT_CAMERA: case LT_CAMERA2: case LT_CAMERA3: case LT_CAMERA4: return 0x7a5c9e;
    case LT_CALENDAR:    return 0x4477cc;
    case LT_LIGHTS:      return 0xddaa44;
    case LT_RADAR:       return 0x3a77aa;
    default:        return 0x778899;
    }
}

/* Build the tile at its size on the top layer, photograph it and delete it again. All in one go (no screen
 * refresh in between, so it is never drawn). NULL when there is no memory. */
static lv_obj_t * build_tile(int type, int wc, int hc, const char * title) {
    int w, h;
    tile_preview_px(wc, hc, &w, &h);
    const char * name = title && title[0] ? title : type == LT_NEWS_SUMMARY ? tr("Nieuws", "News") : (type > 0 ? layout_type_name(type) : "");
    lv_obj_t * tl = NULL, * own = NULL;
    switch (type) {                                   /* tiles with a card of their own: they build all of it */
    case LT_CLOCK:       own = ck_tile_preview(lv_layer_top(), w, h); break;
    case LT_THERMOSTAT:  own = home_thermostat_preview(lv_layer_top(), w, h); break;
    case LT_FORECAST:    own = home_forecast_preview(lv_layer_top(), w, h); break;
    case LT_RAINFALL:    own = home_rain_preview(lv_layer_top(), w, h); break;
    case LT_NEWS_TICKER: own = nw_ticker_preview(lv_layer_top(), w, h); break;
    case LT_CLOCKSTUDIO: own = cs_create(lv_layer_top(), CS_HOME, CS_CTX_TILE, 0, 0, w, h); break;
    default: break;
    }
    lv_obj_t * card = own ? own : home_tile_card(lv_layer_top(), w, h, accent_of(type), name, &tl);
    if (!card) return NULL;
    lv_obj_set_pos(card, 0, 0);
    lv_obj_update_layout(card);                          /* the tile's size is known to the code that fills it */
    if (own) return card;
    switch (type) {
    case LT_WASTE:  wst_tile_preview(card, tl); break;
    case LT_SONOS:  so_tile_preview(card); break;
    case LT_WATER:  wt_tile_preview(card); break;
    case LT_ENERGY: et_tile_preview(card, tl, w, h); break;
    case LT_SMARTPLUG:   sp_tile_preview(card, tl); break;
    case LT_FAMILY:      fam_tile_preview(card); break;
    case LT_WEATHER_NOW: wxn_tile_preview(card, tl); break;
    case LT_WIFIQR:      wq_tile_preview(card, tl); break;
    case LT_VENT:        vt_tile_preview(card, tl); break;
    case LT_PINNED:      pn_tile_preview(card, tl); break;
    case LT_HOMEY_FLOWS: tf_tile_preview(card, tl); break;
    case LT_CLIMATE:     cl_tile_preview(card); break;
    case LT_NEWS_SUMMARY: nw_sum_preview(card); break;
    case LT_ENERGYFLOW:  eflow_tile_preview(card, tl); break;
    case LT_THERMO_DIAL: td_tile_preview(card, tl); break;
    case LT_CAMERA: case LT_CAMERA2: case LT_CAMERA3: case LT_CAMERA4: home_camera_preview(card, tl); break;
    case LT_CALENDAR:    home_agenda_preview(card, tl); break;
    case LT_LIGHTS:      home_lights_preview(card, tl); break;
    case LT_RADAR:       home_radar_preview(card, tl); break;
    default: break;
    }
    return card;
}

static lv_img_dsc_t * snap_tile(int type, int wc, int hc, const char * title) {
    lv_obj_t * card = build_tile(type, wc, hc, title);
    if (!card) return NULL;
    lv_obj_update_layout(card);
    lv_img_dsc_t * s = lv_snapshot_take(card, LV_IMG_CF_TRUE_COLOR_ALPHA);
    lv_obj_del(card);
    return s;
}

#ifdef SIM
/* sim test (`tiletest`): the tile as the add window builds it, left on the top layer for the layout checker. */
lv_obj_t * tile_preview_sim_build(int type, int wc, int hc) {
    lv_obj_t * c = build_tile(type, wc, hc, NULL);
    if (c) lv_obj_update_layout(c);
    return c;
}
#endif

/* ---- shrinking: every output pixel is the average of the source pixels it covers (weighted by alpha) -------- */
static void shrink_rows(const lv_img_dsc_t * src, uint8_t * out, int sw, int sh, int y0, int y1) {
    const int W = (int)src->header.w, H = (int)src->header.h;
    const uint8_t * s = src->data;
    for (int oy = y0; oy < y1; oy++) {
        int ya = oy * H / sh, yb = (oy + 1) * H / sh;
        if (yb <= ya) yb = ya + 1;
        if (yb > H) yb = H;
        for (int ox = 0; ox < sw; ox++) {
            int xa = ox * W / sw, xb = (ox + 1) * W / sw;
            if (xb <= xa) xb = xa + 1;
            if (xb > W) xb = W;
            uint32_t A = 0, R = 0, G = 0, B = 0, n = 0;
            for (int y = ya; y < yb; y++) {
                const uint8_t * p = s + ((size_t)y * W + xa) * PXB;
                for (int x = xa; x < xb; x++, p += PXB) {
                    lv_color_t c;
                    memcpy(&c, p, sizeof c);
                    uint32_t a = p[PXB - 1], c32 = lv_color_to32(c);
                    A += a; n++;
                    R += ((c32 >> 16) & 0xff) * a; G += ((c32 >> 8) & 0xff) * a; B += (c32 & 0xff) * a;
                }
            }
            uint8_t * o = out + ((size_t)oy * sw + ox) * PXB;
            lv_color_t oc = A ? lv_color_make((uint8_t)(R / A), (uint8_t)(G / A), (uint8_t)(B / A)) : lv_color_black();
            memcpy(o, &oc, sizeof oc);
            o[PXB - 1] = n ? (uint8_t)(A / n) : 0;
        }
    }
}

/* ---- cache ---------------------------------------------------------------------------------------------- */
static tp_pic_t * cache_find(int type, int wc, int hc, int zoom, const char * title) {
    for (int i = 0; i < TP_CACHE; i++) {
        tp_pic_t * c = &g_cache[i];
        if (c->used && !c->stale && c->type == type && c->wc == wc && c->hc == hc && c->zoom == zoom && !strcmp(c->title, title ? title : ""))
            return c;
    }
    return NULL;
}
static tp_pic_t * cache_slot(void) {
    for (int i = 0; i < TP_CACHE; i++) if (!g_cache[i].used) return &g_cache[i];
    for (int i = 0; i < TP_CACHE; i++)             /* full: the first picture nobody shows */
        if (g_cache[i].ref == 0) { free((void *)g_cache[i].dsc.data); g_cache[i].used = 0; return &g_cache[i]; }
    return NULL;
}
void tile_thumb_cache_clear(void) {
    for (int i = 0; i < TP_CACHE; i++)
        if (g_cache[i].used) {
            if (g_cache[i].ref == 0) { free((void *)g_cache[i].dsc.data); g_cache[i].used = 0; }
            else g_cache[i].stale = 1;
        }
}
#ifdef SIM
int tile_thumb_cached(void) { int n = 0; for (int i = 0; i < TP_CACHE; i++) n += g_cache[i].used; return n; }
#endif

/* ---- the thumbnail object ------------------------------------------------------------------------------- */
typedef struct { tp_pic_t * pic; } th_t;

static void tp_tick(lv_timer_t * tm);

static void thumb_deleted(lv_event_t * e) {
    lv_obj_t * o = lv_event_get_target(e);
    th_t * t = lv_event_get_user_data(e);
    for (int i = 0; i < TP_JOBS; i++) if (g_jobs[i].obj == o) g_jobs[i].obj = NULL;
    if (!t) return;
    tp_pic_t * p = t->pic;
    if (p && p->ref > 0 && --p->ref == 0 && p->stale) {
        lv_obj_clean(o);                       /* the image object goes before its pixels */
        free((void *)p->dsc.data); p->used = 0;
    }
    free(t);
}

static void thumb_show(lv_obj_t * o, tp_pic_t * pic) {
    th_t * t = lv_obj_get_user_data(o);
    if (!t) return;
    t->pic = pic; pic->ref++;
    lv_obj_t * im = lv_img_create(o);
    lv_img_set_src(im, &pic->dsc);
    lv_obj_set_pos(im, 0, 0);
    lv_obj_clear_flag(im, LV_OBJ_FLAG_CLICKABLE);
}

lv_obj_t * tile_thumb_create(lv_obj_t * parent, int type, int wc, int hc, int zoom, const char * title) {
    int w, h;
    tile_thumb_px(wc, hc, zoom, &w, &h);
    lv_obj_t * o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, w, h);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(o, LV_OBJ_FLAG_EVENT_BUBBLE);
    /* until the picture is there: the card's colour and edge, so the layout does not move */
    lv_obj_set_style_bg_color(o, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(o, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(o, 1, 0);
    lv_obj_set_style_radius(o, 8, 0);
    th_t * t = calloc(1, sizeof *t);
    lv_obj_set_user_data(o, t);
    lv_obj_add_event_cb(o, thumb_deleted, LV_EVENT_DELETE, t);

    tp_pic_t * hit = cache_find(type, wc, hc, zoom, title);
    if (hit) { thumb_show(o, hit); return o; }
    for (int i = 0; i < TP_JOBS; i++) {
        if (g_jobs[i].stage) continue;
        g_jobs[i] = (tp_job_t){ .obj = o, .type = type, .wc = wc, .hc = hc, .zoom = zoom, .stage = 1 };
        snprintf(g_jobs[i].title, sizeof g_jobs[i].title, "%s", title ? title : "");
        if (!g_timer) g_timer = lv_timer_create(tp_tick, 15, NULL);
        break;
    }
    return o;
}

int tile_thumb_pending(void) {
    int n = 0;
    for (int i = 0; i < TP_JOBS; i++) if (g_jobs[i].stage && g_jobs[i].obj) n++;
    return n;
}

static void job_done(tp_job_t * j) {
    if (j->big) lv_snapshot_free(j->big);
    free(j->out);
    memset(j, 0, sizeof *j);
}
void tile_thumb_cancel_all(void) {
    for (int i = 0; i < TP_JOBS; i++) if (g_jobs[i].stage) job_done(&g_jobs[i]);
}

/* One step of the first waiting job per tick: stage 1 builds and photographs the tile, stage 2 shrinks it a few
 * rows at a time until the whole picture is done. */
static void tp_tick(lv_timer_t * tm) {
    tp_job_t * j = NULL;
    for (int i = 0; i < TP_JOBS; i++) {
        if (g_jobs[i].stage && !g_jobs[i].obj) job_done(&g_jobs[i]);       /* its thumbnail is gone */
        else if (g_jobs[i].stage && !j) j = &g_jobs[i];
    }
    if (!j) { lv_timer_del(tm); g_timer = NULL; return; }
    if (j->stage == 1) {
        j->big = snap_tile(j->type, j->wc, j->hc, j->title);
        if (!j->big) { job_done(j); return; }
        tile_thumb_px(j->wc, j->hc, j->zoom, &j->sw, &j->sh);
        j->out = calloc((size_t)j->sw * j->sh, PXB);
        if (!j->out) { job_done(j); return; }
        j->row = 0; j->stage = 2;
        return;
    }
    uint32_t t0 = ms_now();
    while (j->row < j->sh && ms_now() - t0 < TP_ROWS_MS) {
        shrink_rows(j->big, j->out, j->sw, j->sh, j->row, j->row + 1);
        j->row++;
    }
    if (j->row < j->sh) return;
    tp_pic_t * pic = cache_slot();
    if (pic) {
        memset(pic, 0, sizeof *pic);
        pic->used = 1; pic->type = j->type; pic->wc = j->wc; pic->hc = j->hc; pic->zoom = j->zoom;
        snprintf(pic->title, sizeof pic->title, "%s", j->title);
        pic->dsc.header.cf = LV_IMG_CF_TRUE_COLOR_ALPHA;
        pic->dsc.header.w = (uint32_t)j->sw; pic->dsc.header.h = (uint32_t)j->sh;
        pic->dsc.data_size = (uint32_t)j->sw * (uint32_t)j->sh * PXB;
        pic->dsc.data = j->out;
        j->out = NULL;
        if (j->obj) thumb_show(j->obj, pic);
    }
    job_done(j);
}
