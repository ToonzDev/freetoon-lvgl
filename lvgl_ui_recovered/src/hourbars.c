/* hourbars.c — today per hour on the Energy and Water tiles. See hourbars.h. */
#include "hourbars.h"
#include "energy.h"
#include "hist.h"
#include "settings.h"        /* theme.h reads the theme setting */
#include "theme.h"
#include "i18n.h"            /* tr */
#include "display.h"         /* SF() */
#include <stdio.h>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define HB_TICK_MS      15000     /* bookkeeping interval */
#define HB_SEED_RETRY_S 300       /* history not reachable yet (start-up): try again */
#define HB_SEED_TRIES   6

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static float  g_v[HB_V_N][24];     /* this day; NaN = no data */
static int    g_yday = -1;
static double g_last[HB_V_N];      /* last counter value (NaN = none yet) */
static time_t g_last_t;
static int    g_sim;               /* hb_sim_set used: no live values */
static lv_timer_t * g_timer;

/* the one-time fill of today's earlier hours from the history */
static int    g_seed_state;        /* 0 to do, 1 running, 2 done */
static int    g_seed_tries;
static time_t g_seed_next;

static void clear_day(void) {
    for (int k = 0; k < HB_V_N; k++) {
        for (int h = 0; h < 24; h++) g_v[k][h] = NAN;
        g_last[k] = NAN;
    }
}

static void add(int k, int h, double v) {
    if (v < 0 || isnan(v)) return;
    if (isnan(g_v[k][h])) g_v[k][h] = 0;
    g_v[k][h] += (float)v;
}

/* A counter that rises: its rise since the last tick goes into hour h. A drop
 * is the counter starting again (a "today" value at midnight): count from 0.
 * The first value only sets the base (and marks the hour as known). */
static void counter(int k, int h, double now_v, double max_step) {
    if (now_v < 0 || isnan(now_v)) return;
    if (!isnan(g_last[k])) {
        double d = now_v - g_last[k];
        if (d < 0) d = now_v;
        if (d <= max_step) add(k, h, d);
    } else {
        add(k, h, 0);
    }
    g_last[k] = now_v;
}

/* ---- the history fill (worker thread) ---------------------------------------- */

typedef struct { long m0; int hour_now; float v[HB_V_N][24]; int ok; } seed_job_t;

/* Per-hour rises of one hourly cumulative series since m0, added into out[]
 * (hcb_rrd stamps an hour with its end). Returns 1 when the series answered. */
static int seed_series(const char * series, const char * rra, long m0, long now, float * out, double scale) {
    hist_pt_t p[32];
    int n = hist_read(series, rra, m0 - 3600, now + 3600, 32, p, 0);
    if (n < 0) return 0;
    for (int i = 1; i < n; i++) {
        if (isnan(p[i].v) || isnan(p[i - 1].v)) continue;
        long dt = p[i].ts - p[i - 1].ts;
        if (dt < 3000 || dt > 4200) continue;            /* not one hour apart */
        double d = p[i].v - p[i - 1].v;
        if (d < 0) continue;                               /* a replaced meter */
        long start = p[i].ts - 3600;
        if (start < m0) continue;
        int h = (int)((start - m0 + 1800) / 3600);         /* hours since midnight (DST: close enough) */
        if (h < 0 || h > 23) continue;
        if (isnan(out[h])) out[h] = 0;
        out[h] += (float)(d * scale);
    }
    return 1;
}

static void * seed_worker(void * arg) {
    seed_job_t * j = arg;
    long now = (long)time(NULL);
    for (int k = 0; k < HB_V_N; k++) for (int h = 0; h < 24; h++) j->v[k][h] = NAN;
    int a = seed_series("elec_quantity_nt", "5yrhours", j->m0, now, j->v[HB_V_USE], 0.001);
    int b = seed_series("elec_quantity_lt", "5yrhours", j->m0, now, j->v[HB_V_USE], 0.001);
    if (energy_solar_set()) {
        seed_series("elec_solar_quantity", "5yrhours", j->m0, now, j->v[HB_V_PROD], 0.001);
    } else {
        seed_series("elec_quantity_nt_produ", "5yrhours", j->m0, now, j->v[HB_V_PROD], 0.001);
        seed_series("elec_quantity_lt_produ", "5yrhours", j->m0, now, j->v[HB_V_PROD], 0.001);
    }
    int c = seed_series("water_quantity", "10yrhours", j->m0, now, j->v[HB_V_WATER], 1.0);
    j->ok = a || b || c;
    /* only the hours this Toon did not see itself (earlier hours, before the start) */
    pthread_mutex_lock(&g_mu);
    if (j->ok) {
        struct tm tm; time_t t = (time_t)now; localtime_r(&t, &tm);
        if (tm.tm_yday == g_yday && !g_sim) {
            for (int k = 0; k < HB_V_N; k++)
                for (int h = 0; h < j->hour_now && h < 24; h++)
                    if (isnan(g_v[k][h]) && !isnan(j->v[k][h])) g_v[k][h] = j->v[k][h];
        }
        g_seed_state = 2;
    } else {
        g_seed_state = (++g_seed_tries < HB_SEED_TRIES) ? 0 : 2;
        g_seed_next = (time_t)now + HB_SEED_RETRY_S;
    }
    pthread_mutex_unlock(&g_mu);
    free(j);
    return NULL;
}

static void seed_start(const struct tm * tm, time_t now) {
    seed_job_t * j = calloc(1, sizeof *j);
    if (!j) return;
    j->m0 = (long)now - (tm->tm_hour * 3600L + tm->tm_min * 60L + tm->tm_sec);
    j->hour_now = tm->tm_hour;
    g_seed_state = 1;
    pthread_t th;
    if (pthread_create(&th, NULL, seed_worker, j) == 0) pthread_detach(th);
    else { g_seed_state = 2; free(j); }
}

/* ---- bookkeeping (UI thread) ---------------------------------------------------- */

static void tick(lv_timer_t * t) {
    (void)t;
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    pthread_mutex_lock(&g_mu);
    if (g_sim) { pthread_mutex_unlock(&g_mu); return; }
    if (tm.tm_yday != g_yday) {                       /* a new day (or the start) */
        int first = g_yday < 0;
        double keep[HB_V_N];
        memcpy(keep, g_last, sizeof keep);
        clear_day();
        if (!first) memcpy(g_last, keep, sizeof keep);  /* the counters run on */
        g_yday = tm.tm_yday;
        g_seed_state = first && tm.tm_hour > 0 ? 0 : 2;   /* after midnight: nothing to fill */
        g_seed_tries = 0;
        g_seed_next = 0;
    }
    int h = tm.tm_hour;
    double dt = g_last_t ? (double)(now - g_last_t) : 0;
    if (dt < 0 || dt > 300) dt = 0;                   /* clock jump, or a long stall */
    g_last_t = now;

    /* electricity from the grid */
    float e = energy_elec_today_kwh();
    if (e >= 0) counter(HB_V_USE, h, e, 50.0);
    else if (energy_connected()) { float w = energy_power_w(); add(HB_V_USE, h, w > 0 ? w * dt / 3.6e6 : 0); }

    /* production: the solar source, else the meter's export */
    if (energy_have_solar()) {
        float s = energy_solar_w();
        add(HB_V_PROD, h, s > 0 ? s * dt / 3.6e6 : 0);
    } else if (!energy_solar_set()) {                 /* not while the panels' own source is away: the export is another figure */
        energy_readings_t r;
        if (energy_readings(&r) && !isnan(r.prod_normal_wh) && !isnan(r.prod_low_wh))
            counter(HB_V_PROD, h, (r.prod_normal_wh + r.prod_low_wh) / 1000.0, 50.0);
    }

    /* water, litres */
    float wt = energy_water_today_m3();
    if (wt >= 0) counter(HB_V_WATER, h, wt * 1000.0, 5000.0);
    else if (water_raw_m3() >= 0) counter(HB_V_WATER, h, water_raw_m3() * 1000.0, 5000.0);

    int seed = g_seed_state == 0 && now >= g_seed_next;
    pthread_mutex_unlock(&g_mu);
    if (seed) seed_start(&tm, now);
}

/* The first tick clears the day (g_yday is -1 until then); with hb_sim_set
 * used first, the made-up values stay. */
static void hb_init(void) {
    if (g_timer) return;
    g_timer = lv_timer_create(tick, HB_TICK_MS, NULL);
    tick(NULL);
}

int hb_values(int which, float out[24]) {
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    pthread_mutex_lock(&g_mu);
    for (int h = 0; h < 24; h++) out[h] = (which >= 0 && which < HB_V_N) ? g_v[which][h] : NAN;
    pthread_mutex_unlock(&g_mu);
    return tm.tm_hour;
}

void hb_sim_set(int which, const float v[24]) {
    if (which < 0 || which >= HB_V_N) return;
    pthread_mutex_lock(&g_mu);
    g_sim = 1;
    for (int h = 0; h < 24; h++) g_v[which][h] = v[h];
    pthread_mutex_unlock(&g_mu);
}

/* ---- the widget ------------------------------------------------------------------- */

typedef struct {
    int kind;                      /* HB_ELEC / HB_WATER */
    int now_h;                     /* the current hour (drawn stronger), -1 = none */
    int zero;                      /* y of the zero line from the top, px */
    short up[24], down[24];        /* bar heights in px; -1 = no data */
    int  theme;                    /* theme_index() when computed (colours) */
} hb_t;

static void hb_draw_cb(lv_event_t * e) {
    hb_t * b = lv_event_get_user_data(e);
    lv_obj_t * obj = lv_event_get_target(e);
    lv_draw_ctx_t * dc = lv_event_get_draw_ctx(e);
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    int w = lv_area_get_width(&a);
    if (b->now_h < 0 || w < 24) return;
    uint32_t up_col = b->kind == HB_WATER ? 0x44aaff : 0xaa77ff;
    if (b->theme == UI_THEME_COLORFUL) up_col = theme_mix(up_col, 0xffffff, 150);   /* on a tile in its own (blue / purple) colour */
    uint32_t dn_col = 0xeeaa22;
    int gap = w >= 240 ? 2 : 1;
    lv_draw_rect_dsc_t rd;
    lv_draw_rect_dsc_init(&rd);
    rd.radius = 1;
    for (int h = 0; h < 24; h++) {
        int x1 = a.x1 + h * w / 24, x2 = a.x1 + (h + 1) * w / 24 - 1 - gap;
        if (x2 < x1) x2 = x1;
        int strong = h == b->now_h;
        for (int dir = 0; dir < 2; dir++) {
            int px = dir ? b->down[h] : b->up[h];
            if (px <= 0) continue;
            lv_area_t r;
            r.x1 = x1; r.x2 = x2;
            if (!dir) { r.y2 = a.y1 + b->zero - 1; r.y1 = r.y2 - px + 1; }
            else      { r.y1 = a.y1 + b->zero + 1; r.y2 = r.y1 + px - 1; }
            rd.bg_color = lv_color_hex(dir ? dn_col : up_col);
            rd.bg_opa = strong ? LV_OPA_90 : (b->theme == UI_THEME_LIGHT ? LV_OPA_50 : LV_OPA_60);
            lv_draw_rect(dc, &rd, &r);
        }
    }
    /* the zero line over the whole day: the hours still to come are visible */
    lv_area_t z = { a.x1, a.y1 + b->zero, a.x2, a.y1 + b->zero };
    rd.radius = 0;
    rd.bg_color = lv_color_hex(THEME_BORDER);
    rd.bg_opa = LV_OPA_COVER;
    lv_draw_rect(dc, &rd, &z);
}

static void hb_delete_cb(lv_event_t * e) {
    free(lv_event_get_user_data(e));
}

lv_obj_t * hb_create(lv_obj_t * parent, int kind, lv_coord_t h) {
    hb_init();
    hb_t * b = calloc(1, sizeof *b);
    if (!b) return NULL;
    b->kind = kind;
    b->now_h = -1;
    lv_obj_t * o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, LV_PCT(100), h);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(o, hb_draw_cb, LV_EVENT_DRAW_MAIN, b);
    lv_obj_add_event_cb(o, hb_delete_cb, LV_EVENT_DELETE, b);
    lv_obj_set_user_data(o, b);
    lv_obj_t * cap = lv_label_create(o);                     /* child 0: the caption (hb_caption) */
    lv_obj_set_style_text_font(cap, SF(12), 0);
    lv_obj_set_style_text_color(cap, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_label_set_text(cap, "");
    lv_obj_align(cap, LV_ALIGN_TOP_LEFT, 2, 0);
    hb_refresh(o);
    return o;
}

/* The caption at the top left of the band (child 0, a label): what the bars are and the
 * highest hour, "stroom per uur, piek 1,2 kWh" / "water per uur, piek 65 L"; on a narrow band
 * only the unit ("kWh per uur"), and nothing on a band too low for a line of text and bars.
 * Returns the height it takes (0 = none), which the bars leave free. */
static int hb_caption(lv_obj_t * obj, int kind, float peak, int any) {
    lv_obj_t * cap = lv_obj_get_child(obj, 0);
    if (!cap) return 0;
    const lv_font_t * f = lv_obj_get_style_text_font(cap, LV_PART_MAIN);
    int lh = lv_font_get_line_height(f);
    int W = lv_obj_get_width(obj) - 4;
    char t[64] = "";
    if (any && lv_obj_get_height(obj) >= lh * 2) {          /* room for the line and bars under it */
        char pk[24];
        if (kind == HB_WATER) snprintf(pk, sizeof pk, "%.0f L", (double)peak);
        else snprintf(pk, sizeof pk, peak < 1.0f ? "%.2f kWh" : "%.1f kWh", (double)peak);
        if (settings.language != LANG_EN) { char * d = strchr(pk, '.'); if (d) *d = ','; }
        snprintf(t, sizeof t, kind == HB_WATER ? tr("water per uur, piek %s", "water per hour, peak %s")
                                               : tr("stroom per uur, piek %s", "power per hour, peak %s"), pk);
        lv_point_t sz;
        lv_txt_get_size(&sz, t, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        if (sz.x > W) {
            snprintf(t, sizeof t, "%s", kind == HB_WATER ? tr("L per uur", "L per hour") : tr("kWh per uur", "kWh per hour"));
            lv_txt_get_size(&sz, t, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            if (sz.x > W) t[0] = 0;
        }
    }
    if (strcmp(lv_label_get_text(cap), t)) lv_label_set_text(cap, t);   /* only a real change redraws */
    return t[0] ? lh + 1 : 0;
}

void hb_refresh(lv_obj_t * obj) {
    if (!obj) return;
    hb_t * b = lv_obj_get_user_data(obj);
    if (!b) return;
    float up[24], dn[24];
    int now_h = hb_values(b->kind == HB_WATER ? HB_V_WATER : HB_V_USE, up);
    if (b->kind == HB_WATER) for (int h = 0; h < 24; h++) dn[h] = NAN;
    else hb_values(HB_V_PROD, dn);

    float mu = 0, md = 0;
    int any = 0;
    for (int h = 0; h < 24; h++) {
        if (!isnan(up[h])) { any = 1; if (up[h] > mu) mu = up[h]; }
        if (!isnan(dn[h])) { any = 1; if (dn[h] > md) md = dn[h]; }
    }
    hb_t n;
    memset(&n, 0, sizeof n);
    n.kind = b->kind;
    n.theme = theme_index();
    n.now_h = any ? now_h : -1;
    lv_obj_update_layout(obj);
    int H = lv_obj_get_height(obj);
    /* the caption at the top ("stroom per uur, piek 1,2 kWh"): the bars get the room under it */
    int top = hb_caption(obj, b->kind, mu, any);
    int Hb = H - top;
    /* a floor so a quiet day does not fill the band: 0.5 kWh / 20 L an hour */
    float floor_v = b->kind == HB_WATER ? 20.0f : 0.5f;
    float scale = mu + (md > 0.01f ? md : 0);
    if (scale < floor_v) scale = floor_v;
    /* the band split between use (up) and production (down), each at least a third */
    int zero = top + Hb - 1;
    if (md > 0.01f) {
        float f = mu / (mu + md);
        if (f < 0.34f) f = 0.34f;
        if (f > 0.66f) f = 0.66f;
        zero = top + (int)(Hb * f);
        scale = (mu / f > md / (1 - f)) ? mu / f : md / (1 - f);
        if (scale < floor_v) scale = floor_v;
    }
    n.zero = zero;
    for (int h = 0; h < 24; h++) {
        n.up[h]   = isnan(up[h]) ? -1 : (short)(up[h] / scale * Hb + 0.5f);
        n.down[h] = isnan(dn[h]) ? -1 : (short)(dn[h] / scale * Hb + 0.5f);
        if (n.up[h] == 0 && up[h] > 0) n.up[h] = 1;       /* a little use: still a line */
        if (n.down[h] == 0 && dn[h] > 0) n.down[h] = 1;
        if (n.up[h] > zero - top) n.up[h] = (short)(zero - top);   /* never into the caption */
        if (n.down[h] > H - zero - 2) n.down[h] = (short)(H - zero - 2);
    }
    if (memcmp(&n, b, sizeof n) == 0) return;          /* nothing moved: no redraw */
    *b = n;
    lv_obj_invalidate(obj);
}

/* Where the band goes: from just above `under` (a line along the bottom of the
 * tile, shown and not empty; NULL = none) up, at most max_pct of the parent's
 * content high and no higher than the room under the lowest of the labels a / b
 * (shown and not empty; NULL = none), so the bars do not run behind the tile's
 * main number or its bottom line. */
static int shown(lv_obj_t * l) {
    if (!l || lv_obj_has_flag(l, LV_OBJ_FLAG_HIDDEN)) return 0;
    const char * t = lv_label_get_text(l);
    return t && t[0];
}
int hb_fit_below(lv_obj_t * obj, lv_obj_t * a, lv_obj_t * b, lv_obj_t * under, int max_pct) {
    if (!obj) return 0;
    lv_obj_t * p = lv_obj_get_parent(obj);
    lv_obj_update_layout(p);
    lv_area_t pc;
    lv_obj_get_content_coords(p, &pc);
    int bottom = pc.y2;                                /* the band's lowest row */
    if (shown(under)) {
        lv_area_t ua;
        lv_obj_get_coords(under, &ua);
        if (ua.y1 - 3 < bottom) bottom = ua.y1 - 3;
    }
    int h = lv_area_get_height(&pc) * max_pct / 100;
    lv_obj_t * above[2] = { a, b };
    for (int i = 0; i < 2; i++) {
        if (!shown(above[i])) continue;
        lv_area_t la;
        lv_obj_get_coords(above[i], &la);
        int room = bottom - la.y2 - 3;
        if (room < h) h = room;
    }
    int free_h = h;
    if (h < 12) h = 12;                                /* still a band, a little behind the text */
    int off = bottom - pc.y2;                          /* <= 0: up from the content's bottom */
    if (lv_obj_get_height(obj) != h || lv_obj_get_style_align(obj, 0) != LV_ALIGN_BOTTOM_MID ||
        lv_obj_get_style_y(obj, 0) != off) {
        lv_obj_set_height(obj, h);
        lv_obj_align(obj, LV_ALIGN_BOTTOM_MID, 0, off);
        hb_refresh(obj);                               /* the bars' pixel heights follow */
    }
    return free_h;
}
