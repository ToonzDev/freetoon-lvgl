/* tile_eflow.c - "Energiestroom" (LT_ENERGYFLOW), see tile_eflow.h. */
#include "tile_eflow.h"
#include "screens.h"
#include "ui_page.h"
#include "ui_lazy.h"
#include "display.h"
#include "theme.h"
#include "i18n.h"
#include "settings.h"
#include "energy.h"
#include "boxtalk.h"
#include "tile_ext.h"
#include "day_totals.h"
#include "icons.h"
#include "layout_edit_ui.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- the data ------------------------------------------------------------ */
enum { N_SUN = 0, N_GRID, N_GAS, N_EV, N_BAT, N_NODES };

typedef struct {
    int   have[N_NODES];
    float sun_w, grid_w, ev_w;       /* grid: + import, - export */
    float bat_w;                     /* home battery: + discharging (to the house), - charging */
    float bat_soc;                   /* charge level in %, < 0 = not known */
    float gas_today_m3;
    int   gas_burning;               /* the boiler fires now: gas flows */
    float sun_today_kwh, house_today_kwh, in_today_kwh, out_today_kwh;   /* day_totals.h, < 0 = not known */
    float home_w;                    /* what the rest of the house uses */
    float share_sun, share_bat;      /* 0..1 of the house's power from the sun / the battery */
    char  ev_name[64];
} ef_data_t;

/* "1,2 kW" / "850 W" -> watts; NAN when it is not a power. */
static float parse_power(const char * s) {
    char b[64];
    snprintf(b, sizeof b, "%s", s ? s : "");
    for (char * p = b; *p; p++) if (*p == ',') *p = '.';
    char * end;
    float v = strtof(b, &end);
    if (end == b) return NAN;
    while (*end == ' ') end++;
    if (!strncmp(end, "kW", 2)) return v * 1000.0f;
    if (*end == 'W' || *end == 0) return v;           /* "W", or a bare number: watts */
    return NAN;
}

/* "64 %" / "64" -> 64; -1 when it is no number */
static float parse_pct(const char * s) {
    char b[64];
    snprintf(b, sizeof b, "%s", s ? s : "");
    for (char * p = b; *p; p++) if (*p == ',') *p = '.';
    char * end;
    float v = strtof(b, &end);
    if (end == b || v < 0 || v > 100) return -1;
    return v;
}

static void ef_read(ef_data_t * d) {
    memset(d, 0, sizeof *d);
#ifdef SIM
    /* SIM_EFLOW="sun,grid,ev,gas_m3,burning[,battery,soc]": made-up values for screenshots
     * (battery + = discharging; leave it out for no battery) */
    const char * sim = getenv("SIM_EFLOW");
    if (sim) {
        float s = 0, g = 0, e = -1, m = -1, bw = NAN, bs = -1; int b = 0;
        sscanf(sim, "%f,%f,%f,%f,%d,%f,%f", &s, &g, &e, &m, &b, &bw, &bs);
        d->have[N_BAT] = !isnan(bw); d->bat_w = isnan(bw) ? 0 : bw; d->bat_soc = bs;
        d->have[N_SUN] = s >= 0; d->sun_w = s;
        d->have[N_GRID] = 1;     d->grid_w = g;
        d->have[N_EV] = e >= 0;  d->ev_w = e;
        d->have[N_GAS] = m >= 0; d->gas_today_m3 = m;
        d->gas_burning = b;
        d->sun_today_kwh = s > 0 ? 2.6f : -1;
        d->house_today_kwh = s > 0 && isnan(bw) ? 8.4f : -1;
        d->in_today_kwh = s > 0 ? 7.1f : 4.5f;
        d->out_today_kwh = s > 0 ? 1.3f : -1;
        snprintf(d->ev_name, sizeof d->ev_name, "%s", tr("EV laden", "EV charging"));
        goto derive;
    }
#endif
    d->have[N_GRID] = energy_connected();
    d->grid_w = d->have[N_GRID] ? energy_power_w() : 0;
    d->have[N_SUN] = energy_have_solar();
    d->sun_w = d->have[N_SUN] ? energy_solar_w() : 0;
    float gm = energy_gas_today_m3();
    d->have[N_GAS] = gm >= 0;
    d->gas_today_m3 = gm;
    d->gas_burning = toon_state.burner_on || toon_state.dhw_on;
    day_totals_t t;
    day_totals_get(&t);
    d->sun_today_kwh = t.sun_kwh;
    d->house_today_kwh = t.house_kwh;
    d->in_today_kwh = t.in_kwh >= 0 ? t.in_kwh : energy_elec_today_kwh();   /* without panels: what the tiles show */
    d->out_today_kwh = t.out_kwh;
    tile_ext_t x;
    if (tile_ext_get(TILE_EXT_EFLOW, &x)) {
        d->have[N_EV] = 1;
        float w = x.have ? parse_power(x.value) : NAN;
        d->ev_w = isnan(w) ? 0 : w;
        snprintf(d->ev_name, sizeof d->ev_name, "%s", x.name[0] ? x.name : tr("EV laden", "EV charging"));
    }
    d->bat_soc = -1;
    if (tile_ext_get(TILE_EXT_EBAT, &x)) {
        d->have[N_BAT] = 1;
        float w = x.have ? parse_power(x.value) : NAN;
        d->bat_w = isnan(w) ? 0 : (settings.eflow_bat_inv ? -w : w);
    }
    if (d->have[N_BAT] && tile_ext_get(TILE_EXT_ESOC, &x) && x.have) d->bat_soc = parse_pct(x.value);
#ifdef SIM
derive:
#endif
    if (d->sun_w < 0) d->sun_w = 0;
    if (d->ev_w < 0) d->ev_w = 0;
    /* the house: everything that comes in (sun, grid, battery discharging), minus what goes
     * out (export, the car, the battery charging) */
    d->home_w = d->sun_w + d->grid_w - d->ev_w + d->bat_w;
    if (d->home_w < 0) d->home_w = 0;
    /* the sun's share is what is left of it after export and charging the battery */
    float from_sun = d->sun_w - (d->grid_w < 0 ? -d->grid_w : 0) - (d->bat_w < 0 ? -d->bat_w : 0);
    if (from_sun < 0) from_sun = 0;
    float from_grid = d->grid_w > 0 ? d->grid_w : 0;
    float from_bat = d->bat_w > 0 ? d->bat_w : 0;
    float all = from_sun + from_grid + from_bat;
    d->share_sun = all > 1 ? from_sun / all : 0;
    d->share_bat = all > 1 ? from_bat / all : 0;
}

/* "613 W", "1,2 kW" */
static void fmt_w(char * out, size_t n, float w) {
    if (w < 0) w = -w;
    if (w < 999.5f) { snprintf(out, n, "%d W", (int)(w + 0.5f)); return; }   /* never "-0 W" */
    snprintf(out, n, "%.1f kW", (double)(w / 1000.0f));
    if (settings.language != LANG_EN) for (char * p = out; *p; p++) if (*p == '.') *p = ',';
}
static void fmt_num1(char * out, size_t n, float v, const char * unit) {
    snprintf(out, n, "%.1f %s", (double)v, unit);
    if (settings.language != LANG_EN) for (char * p = out; *p; p++) if (*p == '.') *p = ',';
}

/* ---- the picture ----------------------------------------------------------- */
static const uint32_t NODE_COL[N_NODES] = { 0xffb300, 0x4da3ff, 0xff6b3d, 0x6cd36c, 0xb48cff };
#define DOTS_PER_LINE 8

typedef struct {
    int big;                         /* the full page: names and today's figures too */
    ef_data_t d;
    lv_obj_t * dot[N_NODES][DOTS_PER_LINE];
    float phase[N_NODES];            /* 0..1 along the line, the first dot */
    lv_timer_t * tmr;
} ef_t;

/* Integer square root: sqrtf would be a new libm import for the ABI check. */
static int isqrt(long v) {
    if (v <= 0) return 0;
    long r = 0, b = 1L << 30;
    while (b > v) b >>= 2;
    while (b) { if (v >= r + b) { v -= r + b; r = (r >> 1) + b; } else r >>= 1; b >>= 2; }
    return (int)r;
}

typedef struct { int cx, cy, rn, rh, hx, hy; int nx[N_NODES], ny[N_NODES]; } geo_t;
static void geo(lv_obj_t * o, int big, int bat, geo_t * g) {
    int w = lv_obj_get_width(o), h = lv_obj_get_height(o);
    int m = w < h ? w : h;
    g->rh = m * 17 / 100;                         /* the house */
    g->rn = m * (big ? 11 : 18) / 100;           /* a node: room for "1,8 kW" on a tile */
    if (bat && !big && h < w * 3 / 2) {          /* a battery under the house: a smaller house */
        g->rh = m * 15 / 100; g->rn = m * 17 / 100;
    }
    if (bat && !big && g->rn > (w / 2 - 6) / 3) g->rn = (w / 2 - 6) / 3;   /* three circles side by side at the bottom */
    g->hx = w / 2; g->hy = bat ? h * 40 / 100 : h / 2;   /* the battery below: the house moves up */
    g->nx[N_BAT] = g->hx; g->ny[N_BAT] = h - g->rn - (big ? SY(8) : 2);
    int xl = big ? w * 17 / 100 : g->rn + 2, xr = w - xl;
    int yt = big ? h * 22 / 100 : g->rn + 2, yb = h - yt;
    g->nx[N_SUN] = xl;  g->ny[N_SUN] = yt;
    g->nx[N_GRID] = xl; g->ny[N_GRID] = yb;
    g->nx[N_GAS] = xr;  g->ny[N_GAS] = yt;
    g->nx[N_EV] = xr;   g->ny[N_EV] = yb;
}

/* the part of the line from node i to the house that is outside both circles */
static void seg(const geo_t * g, int i, int * x1, int * y1, int * x2, int * y2, int * len) {
    int dx = g->hx - g->nx[i], dy = g->hy - g->ny[i];
    int L = isqrt((long)dx * dx + (long)dy * dy);
    if (L < 1) L = 1;
    *x1 = g->nx[i] + dx * g->rn / L;  *y1 = g->ny[i] + dy * g->rn / L;
    *x2 = g->hx - dx * g->rh / L;     *y2 = g->hy - dy * g->rh / L;
    *len = L - g->rn - g->rh;
}

/* how strongly a node's line flows in watts, the sign is the direction
 * (+ towards the house) */
static float flow_w(const ef_data_t * d, int i) {
    switch (i) {
    case N_SUN:  return d->sun_w;
    case N_GRID: return d->grid_w;
    case N_GAS:  return 0;            /* gas is no electricity: no line, no dots */
    case N_EV:   return -d->ev_w;
    case N_BAT:  return d->bat_w;
    }
    return 0;
}

/* the largest font from px down that fits s in maxw (small tiles, Toon 1) */
static const lv_font_t * fit_font(const char * s, int maxw, int px) {
    const lv_font_t * f = SF(px);
    for (; px > 10; px -= 2) {
        f = SF(px);
        if (lv_txt_get_width(s, (uint32_t)strlen(s), f, 0, LV_TEXT_FLAG_NONE) <= maxw) break;
    }
    return f;
}

static void text_at(lv_draw_ctx_t * dc, const lv_font_t * f, uint32_t col, int cx, int y, int w, const char * s) {
    lv_draw_label_dsc_t ld;
    lv_draw_label_dsc_init(&ld);
    ld.font = f; ld.color = lv_color_hex(col); ld.align = LV_TEXT_ALIGN_CENTER;
    lv_area_t a = { (lv_coord_t)(cx - w / 2), (lv_coord_t)y, (lv_coord_t)(cx + w / 2), (lv_coord_t)(y + lv_font_get_line_height(f)) };
    lv_draw_label(dc, &ld, &a, s, NULL);
}

/* small pictures drawn with lines: a sun and a power pylon */
static void draw_sun(lv_draw_ctx_t * dc, int cx, int cy, int r, uint32_t col) {
    lv_draw_rect_dsc_t rd; lv_draw_rect_dsc_init(&rd);
    rd.bg_color = lv_color_hex(col); rd.radius = LV_RADIUS_CIRCLE; rd.border_width = 0;
    lv_area_t a = { (lv_coord_t)(cx - r / 2), (lv_coord_t)(cy - r / 2), (lv_coord_t)(cx + r / 2), (lv_coord_t)(cy + r / 2) };
    lv_draw_rect(dc, &rd, &a);
    lv_draw_line_dsc_t ld; lv_draw_line_dsc_init(&ld);
    ld.color = lv_color_hex(col); ld.width = r / 6 > 1 ? r / 6 : 2; ld.round_start = ld.round_end = 1;
    static const signed char DX[8] = { 10, 7, 0, -7, -10, -7, 0, 7 }, DY[8] = { 0, 7, 10, 7, 0, -7, -10, -7 };
    for (int k = 0; k < 8; k++) {
        lv_point_t p1 = { (lv_coord_t)(cx + DX[k] * r * 7 / 100), (lv_coord_t)(cy + DY[k] * r * 7 / 100) };
        lv_point_t p2 = { (lv_coord_t)(cx + DX[k] * r / 10), (lv_coord_t)(cy + DY[k] * r / 10) };
        lv_draw_line(dc, &ld, &p1, &p2);
    }
}
static void draw_pylon(lv_draw_ctx_t * dc, int cx, int cy, int r, uint32_t col) {
    lv_draw_line_dsc_t ld; lv_draw_line_dsc_init(&ld);
    ld.color = lv_color_hex(col); ld.width = r / 8 > 1 ? r / 8 : 2; ld.round_start = ld.round_end = 1;
    int t = cy - r, b = cy + r, w = r * 6 / 10;
    lv_point_t L[][2] = {
        { { (lv_coord_t)cx, (lv_coord_t)t }, { (lv_coord_t)(cx - w), (lv_coord_t)b } },
        { { (lv_coord_t)cx, (lv_coord_t)t }, { (lv_coord_t)(cx + w), (lv_coord_t)b } },
        { { (lv_coord_t)(cx - r), (lv_coord_t)(t + r / 3) }, { (lv_coord_t)(cx + r), (lv_coord_t)(t + r / 3) } },
        { { (lv_coord_t)(cx - r * 7 / 10), (lv_coord_t)(cy) }, { (lv_coord_t)(cx + r * 7 / 10), (lv_coord_t)(cy) } },
        { { (lv_coord_t)(cx - w / 2), (lv_coord_t)(cy + r / 2) }, { (lv_coord_t)(cx + w / 2), (lv_coord_t)(cy + r / 2) } },
    };
    for (unsigned k = 0; k < sizeof L / sizeof L[0]; k++) lv_draw_line(dc, &ld, &L[k][0], &L[k][1]);
}

static void ef_draw(lv_event_t * e) {
    lv_obj_t * o = lv_event_get_target(e);
    ef_t * s = lv_obj_get_user_data(o);
    lv_draw_ctx_t * dc = lv_event_get_draw_ctx(e);
    if (!s) return;
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    geo_t g;
    geo(o, s->big, s->d.have[N_BAT], &g);
    const ef_data_t * d = &s->d;
    int ox = a.x1, oy = a.y1;
    int fv_px = s->big ? 22 : 14;                         /* values (fit_font may go smaller) */
    const lv_font_t * fn = SF(16);                       /* names */
    char b1[32], b2[48];

    /* the lines, faint; their dots are objects of their own (the timer moves them) */
    for (int i = 0; i < N_NODES; i++) {
        if (!d->have[i] || i == N_GAS) continue;   /* gas stands on its own */
        int x1, y1, x2, y2, len;
        seg(&g, i, &x1, &y1, &x2, &y2, &len);
        lv_draw_line_dsc_t ld; lv_draw_line_dsc_init(&ld);
        ld.color = lv_color_hex(NODE_COL[i]); ld.width = s->big ? 3 : 2; ld.opa = LV_OPA_50;
        lv_point_t p1 = { (lv_coord_t)(ox + x1), (lv_coord_t)(oy + y1) }, p2 = { (lv_coord_t)(ox + x2), (lv_coord_t)(oy + y2) };
        lv_draw_line(dc, &ld, &p1, &p2);
    }

    /* the nodes */
    for (int i = 0; i < N_NODES; i++) {
        if (!d->have[i]) continue;
        int cx = ox + g.nx[i], cy = oy + g.ny[i], r = g.rn;
        lv_draw_rect_dsc_t rd; lv_draw_rect_dsc_init(&rd);
        rd.bg_color = lv_color_hex(THEME_CARD_BG); rd.radius = LV_RADIUS_CIRCLE;
        rd.border_color = lv_color_hex(NODE_COL[i]); rd.border_width = s->big ? 4 : 3;
        lv_area_t c = { (lv_coord_t)(cx - r), (lv_coord_t)(cy - r), (lv_coord_t)(cx + r), (lv_coord_t)(cy + r) };
        lv_draw_rect(dc, &rd, &c);
        int ir = r * 30 / 100, iy = cy - r * 38 / 100;        /* the picture in the upper half */
        if (i == N_SUN)  draw_sun(dc, cx, iy, ir * 2, NODE_COL[i]);
        if (i == N_GRID) draw_pylon(dc, cx, iy, ir, NODE_COL[i]);
        if (i == N_GAS) {
            /* icon_flame is 32 x 40: scaled to the picture's height around its centre */
            lv_draw_img_dsc_t id; lv_draw_img_dsc_init(&id);
            id.zoom = (uint16_t)(256 * ir * 2 / 40);
            if (id.zoom < 64) id.zoom = 64;
            id.recolor = lv_color_hex(NODE_COL[i]); id.recolor_opa = LV_OPA_COVER;
            id.pivot.x = 16; id.pivot.y = 20;
            lv_area_t ia = { (lv_coord_t)(cx - 16), (lv_coord_t)(iy - 20), (lv_coord_t)(cx + 15), (lv_coord_t)(iy + 19) };
            lv_draw_img(dc, &id, &ia, &icon_flame);
        }
        if (i == N_EV) {
            lv_draw_label_dsc_t ld; lv_draw_label_dsc_init(&ld);
            ld.font = s->big ? &lv_font_montserrat_24 : &lv_font_montserrat_16; ld.color = lv_color_hex(NODE_COL[i]);
            ld.align = LV_TEXT_ALIGN_CENTER;
            int lh = lv_font_get_line_height(ld.font);
            lv_area_t la = { (lv_coord_t)(cx - r), (lv_coord_t)(iy - lh / 2), (lv_coord_t)(cx + r), (lv_coord_t)(iy + lh / 2) };
            lv_draw_label(dc, &ld, &la, LV_SYMBOL_CHARGE, NULL);
        }
        if (i == N_BAT) {                 /* the battery symbol shows the charge level */
            lv_draw_label_dsc_t ld; lv_draw_label_dsc_init(&ld);
            ld.font = s->big ? &lv_font_montserrat_24 : &lv_font_montserrat_16; ld.color = lv_color_hex(NODE_COL[i]);
            ld.align = LV_TEXT_ALIGN_CENTER;
            int lh = lv_font_get_line_height(ld.font);
            float c = d->bat_soc;
            const char * sym = c < 0 ? LV_SYMBOL_BATTERY_3 : c >= 90 ? LV_SYMBOL_BATTERY_FULL : c >= 60 ? LV_SYMBOL_BATTERY_3
                             : c >= 35 ? LV_SYMBOL_BATTERY_2 : c >= 10 ? LV_SYMBOL_BATTERY_1 : LV_SYMBOL_BATTERY_EMPTY;
            lv_area_t la = { (lv_coord_t)(cx - r), (lv_coord_t)(iy - lh / 2), (lv_coord_t)(cx + r), (lv_coord_t)(iy + lh / 2) };
            lv_draw_label(dc, &ld, &la, sym, NULL);
        }
        if (i == N_GAS) fmt_num1(b1, sizeof b1, d->gas_today_m3, "m3");
        else fmt_w(b1, sizeof b1, flow_w(d, i));
        text_at(dc, fit_font(b1, r * 2 - rd.border_width * 2 - SX(6), fv_px), THEME_TEXT_HI, cx, cy + r * 5 / 100, r * 2, b1);

        if (!s->big) continue;
        /* name and details beside the node, towards the middle (as the photo) */
        int left = i == N_SUN || i == N_GRID || i == N_BAT;
        int tx = left ? cx + r + SX(10) : cx - r - SX(10);
        int tw = SX(220);
        lv_draw_label_dsc_t ld; lv_draw_label_dsc_init(&ld);
        ld.font = fn; ld.align = left ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_RIGHT;
        int lh = lv_font_get_line_height(fn);
        const char * name = i == N_SUN ? tr("Zon", "Sun") : i == N_GRID ? tr("Net", "Grid")
                          : i == N_GAS ? "Gas" : i == N_BAT ? tr("Thuisbatterij", "Home battery") : d->ev_name;
        b2[0] = 0;
        if (i == N_SUN && d->sun_today_kwh >= 0) { fmt_num1(b1, sizeof b1, d->sun_today_kwh, "kWh"); snprintf(b2, sizeof b2, "%s %s", tr("Vandaag:", "Today:"), b1); }
        char b3[80] = "";
        if (i == N_GRID) {                                  /* the power is in the circle; which way it goes is in the name */
            if (d->grid_w > 5)  name = tr("Net: afname", "Grid: import");
            if (d->grid_w < -5) name = tr("Net: terug", "Grid: export");
            if (d->in_today_kwh >= 0) { fmt_num1(b1, sizeof b1, d->in_today_kwh, "kWh"); snprintf(b2, sizeof b2, "%s %s", tr("Vandaag:", "Today:"), b1); }
            if (d->out_today_kwh >= 0) { fmt_num1(b1, sizeof b1, d->out_today_kwh, "kWh"); snprintf(b3, sizeof b3, "%s %s", tr("Terug:", "Export:"), b1); }
        }
        if (i == N_GAS) snprintf(b2, sizeof b2, "%s", d->gas_burning ? tr("Ketel brandt", "Boiler on") : tr("Vandaag", "Today"));
        if (i == N_BAT) {
            const char * st = d->bat_w > 5 ? tr("Ontladen", "Discharging") : d->bat_w < -5 ? tr("Laden", "Charging") : tr("Rust", "Idle");
            if (d->bat_soc >= 0) snprintf(b2, sizeof b2, "%s, %d %%", st, (int)(d->bat_soc + 0.5f));
            else snprintf(b2, sizeof b2, "%s", st);
        }
        int ty = cy - lh;
        lv_area_t na = { (lv_coord_t)(left ? tx : tx - tw), (lv_coord_t)ty, (lv_coord_t)(left ? tx + tw : tx), (lv_coord_t)(ty + lh) };
        ld.color = lv_color_hex(NODE_COL[i]);
        lv_draw_label(dc, &ld, &na, name, NULL);
        if (b2[0]) {
            na.y1 += lh; na.y2 += lh;
            ld.color = lv_color_hex(THEME_TEXT_DIM);
            lv_draw_label(dc, &ld, &na, b2, NULL);
        }
        if (b3[0]) {
            na.y1 += lh; na.y2 += lh;
            ld.color = lv_color_hex(THEME_TEXT_DIM);
            lv_draw_label(dc, &ld, &na, b3, NULL);
        }
    }

    /* the house: a ring of sun (yellow), battery (purple) and grid (blue) around it */
    {
        int cx = ox + g.hx, cy = oy + g.hy, r = g.rh;
        lv_draw_rect_dsc_t rd; lv_draw_rect_dsc_init(&rd);
        rd.bg_color = lv_color_hex(THEME_BTN_BG); rd.radius = LV_RADIUS_CIRCLE; rd.border_width = 0;
        lv_area_t c = { (lv_coord_t)(cx - r), (lv_coord_t)(cy - r), (lv_coord_t)(cx + r), (lv_coord_t)(cy + r) };
        lv_draw_rect(dc, &rd, &c);
        lv_draw_arc_dsc_t ad; lv_draw_arc_dsc_init(&ad);
        ad.width = s->big ? 8 : 5; ad.rounded = 0;
        lv_point_t ctr = { (lv_coord_t)cx, (lv_coord_t)cy };
        if (d->home_w + d->ev_w > 1) {
            /* clockwise from the top: sun, battery, grid. A whole ring is 0..360: 270..270
             * would draw nothing. */
            int deg[3] = { (int)(d->share_sun * 360.0f + 0.5f), (int)(d->share_bat * 360.0f + 0.5f), 0 };
            if (deg[0] + deg[1] > 360) deg[1] = 360 - deg[0];
            deg[2] = 360 - deg[0] - deg[1];
            static const int WHO[3] = { N_SUN, N_BAT, N_GRID };
            int at = 270;
            for (int k = 0; k < 3; k++) {
                if (deg[k] <= 0) continue;
                ad.color = lv_color_hex(NODE_COL[WHO[k]]);
                if (deg[k] >= 360) lv_draw_arc(dc, &ad, &ctr, (uint16_t)r, 0, 360);
                else lv_draw_arc(dc, &ad, &ctr, (uint16_t)r, (uint16_t)(at % 360), (uint16_t)((at + deg[k]) % 360));
                at += deg[k];
            }
        } else {
            ad.color = lv_color_hex(THEME_BORDER);
            lv_draw_arc(dc, &ad, &ctr, (uint16_t)r, 0, 360);
        }
        lv_draw_label_dsc_t ld; lv_draw_label_dsc_init(&ld);
        ld.font = s->big ? &lv_font_montserrat_24 : &lv_font_montserrat_16; ld.color = lv_color_hex(THEME_TEXT_HI);
        ld.align = LV_TEXT_ALIGN_CENTER;
        fmt_w(b1, sizeof b1, d->home_w);
        const lv_font_t * fh = fit_font(b1, r * 2 - (int)ad.width * 2 - SX(6), s->big ? 28 : 18);
        /* the house symbol over the watts, the two centred together */
        int lh = lv_font_get_line_height(ld.font), th = lv_font_get_line_height(fh);
        int top = cy - (lh + th) / 2;
        lv_area_t la = { (lv_coord_t)(cx - r), (lv_coord_t)top, (lv_coord_t)(cx + r), (lv_coord_t)(top + lh) };
        lv_draw_label(dc, &ld, &la, LV_SYMBOL_HOME, NULL);
        text_at(dc, fh, THEME_TEXT_HI, cx, top + lh - 2, r * 2, b1);
        if (s->big && !d->have[N_BAT]) {   /* with a battery its line runs there (and the house's total is not known) */
            text_at(dc, fn, THEME_TEXT_DIM, cx, cy + r + SY(8), SX(200), tr("Huis", "Home"));
            if (d->house_today_kwh >= 0) {
                char b3[80];
                fmt_num1(b1, sizeof b1, d->house_today_kwh, "kWh");
                snprintf(b3, sizeof b3, "%s %s%s", tr("Vandaag:", "Today:"), b1, d->have[N_EV] ? tr(" (met EV)", " (with EV)") : "");
                text_at(dc, fn, THEME_TEXT_DIM, cx, cy + r + SY(8) + lv_font_get_line_height(fn), SX(300), b3);
            }
        }
    }
}

/* the dots: speed with the power, standing still below a few watts */
static void ef_tick(lv_timer_t * t) {
    lv_obj_t * o = t->user_data;
    ef_t * s = lv_obj_get_user_data(o);
    if (!s || !lv_obj_is_visible(o)) return;
    geo_t g;
    geo(o, s->big, s->d.have[N_BAT], &g);
    float dt = t->period / 1000.0f;
    for (int i = 0; i < N_NODES; i++) {
        float w = s->d.have[i] ? flow_w(&s->d, i) : 0;
        int x1, y1, x2, y2, len;
        seg(&g, i, &x1, &y1, &x2, &y2, &len);
        int gap = s->big ? SX(36) : SX(26);
        int n = len > gap ? len / gap : 0;
        if (n > DOTS_PER_LINE) n = DOTS_PER_LINE;
        int moving = (w > 5 || w < -5) && n > 0;
        if (moving) {
            float aw = w < 0 ? -w : w;
            float v = (float)SX(30) + (float)SX(170) * energy_bar_ratio(aw);   /* px a second */
            float step = v * dt / (float)(len > 0 ? len : 1);
            s->phase[i] += w > 0 ? step : -step;
            while (s->phase[i] >= 1.0f / n) s->phase[i] -= 1.0f / n;
            while (s->phase[i] < 0) s->phase[i] += 1.0f / n;
        }
        for (int k = 0; k < DOTS_PER_LINE; k++) {
            lv_obj_t * dot = s->dot[i][k];
            if (!dot) continue;
            if (!moving || k >= n) { if (!lv_obj_has_flag(dot, LV_OBJ_FLAG_HIDDEN)) lv_obj_add_flag(dot, LV_OBJ_FLAG_HIDDEN); continue; }
            float f = s->phase[i] + (float)k / n;
            int x = x1 + (int)((x2 - x1) * f), y = y1 + (int)((y2 - y1) * f);
            int sz = lv_obj_get_width(dot);
            lv_obj_set_pos(dot, x - sz / 2, y - sz / 2);
            if (lv_obj_has_flag(dot, LV_OBJ_FLAG_HIDDEN)) lv_obj_clear_flag(dot, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static void ef_del(lv_event_t * e) {
    ef_t * s = lv_obj_get_user_data(lv_event_get_target(e));
    if (!s) return;
    if (s->tmr) lv_timer_del(s->tmr);
    free(s);
}

static lv_obj_t * ef_create(lv_obj_t * parent, int w, int h, int big) {
    lv_obj_t * o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, w, h);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(o, LV_OBJ_FLAG_EVENT_BUBBLE);
    ef_t * s = calloc(1, sizeof *s);
    if (!s) return o;
    s->big = big;
    lv_obj_set_user_data(o, s);
    int sz = big ? 10 : 7;
    for (int i = 0; i < N_NODES; i++)
        for (int k = 0; k < DOTS_PER_LINE; k++) {
            lv_obj_t * dot = lv_obj_create(o);
            lv_obj_remove_style_all(dot);
            lv_obj_set_size(dot, sz, sz);
            lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_color(dot, lv_color_hex(NODE_COL[i]), 0);
            lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
            lv_obj_clear_flag(dot, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_flag(dot, LV_OBJ_FLAG_HIDDEN);
            s->dot[i][k] = dot;
        }
    lv_obj_add_event_cb(o, ef_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(o, ef_del, LV_EVENT_DELETE, NULL);
#ifdef TOON1
    s->tmr = lv_timer_create(ef_tick, 100, o);    /* 10 steps a second on the slow Toon 1 */
#else
    s->tmr = lv_timer_create(ef_tick, 50, o);
#endif
    return o;
}

/* new data: redraw only when what is shown changed */
static void ef_refresh(lv_obj_t * o) {
    ef_t * s = o ? lv_obj_get_user_data(o) : NULL;
    if (!s) return;
    ef_data_t d;
    ef_read(&d);
    if (memcmp(&d, &s->d, sizeof d)) {
        s->d = d;
        lv_obj_invalidate(o);
    }
}

/* ---- the home tile ----------------------------------------------------------- */
static lv_obj_t * g_tile, * g_tile_ef;

void eflow_tile_build(lv_obj_t * tile, lv_obj_t * title) {
    g_tile = tile;
    if (title) lv_obj_add_flag(title, LV_OBJ_FLAG_HIDDEN);       /* the picture says it all */
    lv_obj_update_layout(tile);
    int w = lv_obj_get_content_width(tile), h = lv_obj_get_content_height(tile);
    g_tile_ef = ef_create(tile, w, h, 0);
    lv_obj_center(g_tile_ef);
    ef_refresh(g_tile_ef);
}
void eflow_tile_update(void) { if (g_tile_ef) ef_refresh(g_tile_ef); }
/* A preview of the tile for the "Tegel toevoegen" window (tile_preview.c); leaves the home tile alone. */
void eflow_tile_preview(lv_obj_t * tile, lv_obj_t * title) {
    lv_obj_t * s_tile = g_tile, * s_ef = g_tile_ef;
    eflow_tile_build(tile, title);
    g_tile = s_tile; g_tile_ef = s_ef;
}
void eflow_tile_forget(void) { g_tile = g_tile_ef = NULL; }

/* ---- the full page ---------------------------------------------------------- */
static lv_obj_t * g_page_ef;
static lv_timer_t * g_page_tmr;

static void page_tick(lv_timer_t * t) { (void)t; if (g_page_ef) ef_refresh(g_page_ef); }
static lv_obj_t * g_page_root;
static lv_obj_t * g_ev_popup;                    /* the EV-lader question, a child of the page */
static void page_del(lv_event_t * e) {
    (void)e;
    if (g_page_tmr) { lv_timer_del(g_page_tmr); g_page_tmr = NULL; }
    g_page_ef = NULL; g_page_root = NULL; g_ev_popup = NULL;   /* the popup goes with the page */
}

/* Where a value comes from: a Home Assistant entity or a Domoticz device, or none (the EV
 * charger's power, the battery's power, its charge level). The themed popup of the layout
 * editors (le_popup), so it looks like the rest. */
static int g_src_slot;                           /* TILE_EXT_EFLOW / _EBAT / _ESOC */
static void ev_popup_close(void) { if (g_ev_popup) { lv_obj_del(g_ev_popup); g_ev_popup = NULL; } }
static void src_none(lv_event_t * e) {
    (void)e; ev_popup_close();
    tile_ext_bind(g_src_slot, TEXT_NONE, NULL, NULL);
    if (g_page_ef) ef_refresh(g_page_ef);
}
static void src_dz(lv_event_t * e) { (void)e; ev_popup_close(); screen_ext_picker_open_tile(g_src_slot, 1); }
static void src_ha(lv_event_t * e) { (void)e; ev_popup_close(); screen_ext_picker_open_tile(g_src_slot, 0); }
static void src_popup(int slot, const char * title, const char * what) {
    char cur[160], body[300];
    g_src_slot = slot;
    tile_ext_describe(slot, cur, sizeof cur);
    snprintf(body, sizeof body, "%s %s", what, cur[0] ? cur : tr("Nu: geen", "Now: none"));
    g_ev_popup = le_popup(g_page_root, title, body,
                          tr("Geen", "None"), src_none, "Domoticz", src_dz, "Home Assistant", src_ha);
}
static void on_ev_btn(lv_event_t * e) {
    (void)e;
    if (g_ev_popup || !g_page_root) return;
    src_popup(TILE_EXT_EFLOW, tr("EV-lader", "EV charger"),
              tr("Vermogen van de laadpaal (W of kW).", "The charger's power (W or kW)."));
}

/* the home battery: its power, its charge level, and which sign is discharging */
static void bat_menu(void);
static void bat_power(lv_event_t * e) {
    (void)e; ev_popup_close();
    src_popup(TILE_EXT_EBAT, tr("Thuisbatterij", "Home battery"),
              tr("Vermogen van de batterij (W of kW).", "The battery's power (W or kW)."));
}
static void bat_soc(lv_event_t * e) {
    (void)e; ev_popup_close();
    src_popup(TILE_EXT_ESOC, tr("Thuisbatterij", "Home battery"),
              tr("Laadniveau van de batterij (%).", "The battery's charge level (%)."));
}
static void bat_flip(lv_event_t * e) {
    (void)e; ev_popup_close();
    settings.eflow_bat_inv = !settings.eflow_bat_inv;
    settings_save();
    if (g_page_ef) ef_refresh(g_page_ef);
    bat_menu();                                  /* again, with the new sign */
}
static void bat_menu(void) {
    if (g_ev_popup || !g_page_root) return;
    char p[160], c[160], body[420];
    tile_ext_describe(TILE_EXT_EBAT, p, sizeof p);
    tile_ext_describe(TILE_EXT_ESOC, c, sizeof c);
    snprintf(body, sizeof body, "%s %s\n%s %s\n%s",
             tr("Vermogen:", "Power:"), p[0] ? p : tr("geen", "none"),
             tr("Laadniveau:", "Charge level:"), c[0] ? c : tr("geen", "none"),
             settings.eflow_bat_inv ? tr("Positief vermogen = laden.", "Positive power = charging.")
                                    : tr("Positief vermogen = ontladen.", "Positive power = discharging."));
    g_ev_popup = le_popup(g_page_root, tr("Thuisbatterij", "Home battery"), body,
                          tr("Omdraaien", "Flip sign"), bat_flip, tr("Laadniveau", "Charge level"), bat_soc,
                          tr("Vermogen", "Power"), bat_power);
}
static void on_bat_btn(lv_event_t * e) { (void)e; bat_menu(); }

static lv_obj_t * page_build(void) {
    ui_page_t pg = ui_page_create(tr("Energiestroom", "Energy flow"), 0);
    ui_page_add_button(&pg, tr("EV-lader", "EV charger"), on_ev_btn, NULL);
    ui_page_add_button(&pg, tr("Thuisbatterij", "Home battery"), on_bat_btn, NULL);
    g_page_root = pg.root;
    lv_obj_update_layout(pg.root);
    int w = lv_obj_get_width(pg.content), h = lv_obj_get_height(pg.content);
    g_page_ef = ef_create(pg.content, w - SX(24), h - SY(12), 1);
    lv_obj_align(g_page_ef, LV_ALIGN_TOP_MID, 0, 0);
    ef_refresh(g_page_ef);
    lv_obj_add_event_cb(g_page_ef, page_del, LV_EVENT_DELETE, NULL);
    g_page_tmr = lv_timer_create(page_tick, 1000, NULL);
    return pg.root;
}

void eflow_open_page(void) { ui_push_owned(page_build()); }

#ifdef SIM
lv_obj_t * eflow_sim_page(void) {
    lv_obj_t * p = page_build();
    if (getenv("SIM_EFLOW_EV")) on_ev_btn(NULL);     /* the EV-lader question, for screenshots */
    if (getenv("SIM_EFLOW_BAT")) bat_menu();         /* the battery menu */
    return p;
}
#endif
