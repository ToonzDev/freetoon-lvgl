/* The block Stroomprijs of the dim screen: see dim_prices.h. */
#include "dim_prices.h"
#include "energy_prices.h"
#include "ui_style.h"
#include "ui_lazy.h"
#include "settings.h"
#include "display.h"
#include "i18n.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <time.h>

#define MIN_SLOTS 12                    /* late in the morning only a few hours are known: no giant bars */
#define CHEAP_HOURS 2                   /* as on the Energieprijzen screen and the Energie tile */
#define AGAIN 15

static dim_prices_t g;
static const uint32_t COL[] = { 0, 0x4aa3ff, 0x3ccf7a, 0xff9a3c };      /* DP_*; the colours of Energieprijzen */

static struct tm local_tm(long h) {
    time_t t = (time_t)(h * 3600);
    struct tm tm;
    localtime_r(&t, &tm);
    return tm;
}
static int hour_of(long h) { return local_tm(h).tm_hour; }
static const lv_font_t * small(void) { return SF(14); }

/* The bars, a line at zero when a price is below it, and the hours under them. */
static void draw(lv_event_t * e) {
    lv_obj_t * o = lv_event_get_target(e);
    lv_draw_ctx_t * dc = lv_event_get_draw_ctx(e);
    if (o != g.bars || g.n <= 0 || g.slots <= 0) return;
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    int W = lv_area_get_width(&a), lab = lv_font_get_line_height(small()) + 2, H = lv_area_get_height(&a) - lab;
    float lo = 0, hi = 0.05f;
    for (int i = 0; i < g.n; i++) if (!isnan(g.v[i])) { if (g.v[i] > hi) hi = g.v[i]; if (g.v[i] < lo) lo = g.v[i]; }
    int y0 = a.y1 + (int)((float)H * hi / (hi - lo));
    lv_draw_rect_dsc_t r;
    lv_draw_rect_dsc_init(&r);
    r.radius = 2;
    for (int i = 0; i < g.n; i++) {
        if (isnan(g.v[i])) continue;
        int x = a.x1 + i * W / g.slots, x2 = a.x1 + (i + 1) * W / g.slots, gap = x2 - x > 8 ? 3 : 1;
        int bh = (int)(fabsf(g.v[i]) / (hi - lo) * (float)H);
        if (bh < 2) bh = 2;
        lv_area_t b = { (lv_coord_t)x, (lv_coord_t)(g.v[i] >= 0 ? y0 - bh : y0), (lv_coord_t)(x2 - gap - 1), (lv_coord_t)(g.v[i] >= 0 ? y0 - 1 : y0 + bh - 1) };
        r.bg_color = lv_color_hex(COL[g.c[i]]);
        lv_draw_rect(dc, &r, &b);
    }
    if (lo < 0) {
        lv_area_t z = { a.x1, (lv_coord_t)y0, a.x2, (lv_coord_t)y0 };
        r.radius = 0; r.bg_color = lv_color_hex(g.grey);
        lv_draw_rect(dc, &r, &z);
    }
    /* "nu" under the first bar, then every third hour of the clock (every sixth when that is too tight) */
    lv_draw_label_dsc_t l;
    lv_draw_label_dsc_init(&l);
    l.font = small();
    l.color = lv_color_hex(g.grey);
    int tw = lv_txt_get_width("00", 2, small(), 0, LV_TEXT_FLAG_NONE), step = 3 * W / g.slots < tw + 6 ? 6 : 3, free_x = a.x1;
    for (int i = 0; i < g.n; i++) {
        int hr = hour_of(g.h0 + i);
        if (i && hr % step) continue;
        char t[8];
        if (i) snprintf(t, sizeof t, "%02d", hr);
        else   snprintf(t, sizeof t, "%s", tr("nu", "now"));
        int w = lv_txt_get_width(t, (uint32_t)strlen(t), small(), 0, LV_TEXT_FLAG_NONE), x = a.x1 + i * W / g.slots;
        if (x < free_x || x + w > a.x2 + 1) continue;
        lv_area_t at = { (lv_coord_t)x, (lv_coord_t)(a.y2 - lab + 3), (lv_coord_t)(x + w), a.y2 };
        lv_draw_label(dc, &l, &at, t, NULL);
        free_x = x + w + 5;
    }
}
static void gone(lv_event_t * e) { if (lv_event_get_target(e) == g.bars) memset(&g, 0, sizeof g); }

static lv_obj_t * label(lv_obj_t * box, const lv_font_t * f, uint32_t col) {
    lv_obj_t * l = lv_label_create(box);
    ui_obj_set_style_text_font(l, f, 0);
    ui_obj_set_style_text_color(l, lv_color_hex(col), 0);
    ui_label_set_text(l, "");
    return l;
}

void dim_prices_create(lv_obj_t * box, int w, int h) {
    memset(&g, 0, sizeof g);
    const int px = SX(6), py = SY(4);
    const lv_font_t * big = h >= SY(220) && w >= SX(300) ? SF(28) : SF(22);
    g.w = w - 2 * px; g.h = h;
    g.now = label(box, big, 0xffffff);
    lv_obj_set_pos(g.now, px, py);
    g.per = label(box, small(), 0xffffff);
    g.low = label(box, SF(16), COL[DP_CHEAP]);
    g.msg = label(box, w < SX(200) ? small() : SF(16), 0xffffff);      /* "Loading prices..." on one line */
    lv_obj_set_width(g.msg, g.w);
    lv_obj_set_style_text_align(g.msg, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(g.msg);
    g.top = py + lv_font_get_line_height(big) + SY(4);
    g.fit = g.w / SX(10);
    if (g.fit > DP_MAX) g.fit = DP_MAX;
    if (g.fit < MIN_SLOTS) g.fit = MIN_SLOTS;
    lv_obj_t * o = lv_obj_create(box);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, px, g.top);
    lv_obj_set_size(o, g.w, h - g.top - SY(4));
    ui_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(o, draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(o, gone, LV_EVENT_DELETE, NULL);
    g.bars = o;
    g.h0 = -1;
}

static int text_w(lv_obj_t * l) {
    const char * t = lv_label_get_text(l);
    return lv_txt_get_width(t, (uint32_t)strlen(t), lv_obj_get_style_text_font(l, LV_PART_MAIN), 0, LV_TEXT_FLAG_NONE);
}
static void show(lv_obj_t * o, int on) {
    if (on) ui_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN);
    else    ui_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

static void look_up(long h0) {
    float v[DP_MAX];
    unsigned char c[DP_MAX];
    int n = 0;
    long cheap = 0; double avg = 0, q1 = 0, q3 = 0;
    int have_cheap = 0, q = 0, day = -1;
    memset(v, 0, sizeof v); memset(c, 0, sizeof c);
    if (ep_dynamic(EP_ELEC)) {
        have_cheap = ep_cheapest(CHEAP_HOURS, &cheap, &avg);
        cheap /= 3600;
        for (int i = 0; i < g.fit; i++) {
            double mk;
            v[i] = NAN;
            if (!ep_market_at(EP_ELEC, (h0 + i) * 3600, &mk)) continue;
            double p = ep_allin(EP_ELEC, mk);
            int d = local_tm(h0 + i).tm_yday;                       /* cheap and expensive within its own day */
            if (d != day) { q = ep_quartiles_at((h0 + i) * 3600, &q1, &q3); day = d; }
            v[i] = (float)p;
            c[i] = q && p <= q1 ? DP_CHEAP : q && p >= q3 ? DP_DEAR : DP_NORMAL;
            if (have_cheap && h0 + i >= cheap && h0 + i < cheap + CHEAP_HOURS) c[i] = DP_CHEAP;
            n = i + 1;
        }
    }
    int slots = n < MIN_SLOTS ? MIN_SLOTS : n;
    if (h0 != g.h0 || n != g.n || slots != g.slots || memcmp(v, g.v, sizeof v) || memcmp(c, g.c, sizeof c)) lv_obj_invalidate(g.bars);
    g.h0 = h0; g.n = n; g.slots = slots;
    memcpy(g.v, v, sizeof v); memcpy(g.c, c, sizeof c);

    show(g.msg, n <= 0); show(g.now, n > 0); show(g.bars, n > 0);
    if (n <= 0) {
        show(g.per, 0); show(g.low, 0);
        ui_label_set_text(g.msg, !ep_dynamic(EP_ELEC) ? tr("Geen dynamisch stroomcontract", "No dynamic electricity contract")
                               : ep_busy() ? tr("Prijzen laden...", "Loading prices...") : tr("Geen prijzen (geen internet?)", "No prices (no internet?)"));
        return;
    }
    char t[40];
    if (isnan(v[0])) snprintf(t, sizeof t, "€ --");
    else {
        snprintf(t, sizeof t, "€ %.2f", (double)v[0]);
        char * d = settings.language == LANG_EN ? NULL : strchr(t, '.');
        if (d) *d = ',';
    }
    ui_label_set_text(g.now, t);
    ui_obj_set_style_text_color(g.now, lv_color_hex(c[0] == DP_CHEAP || c[0] == DP_DEAR ? COL[c[0]] : 0xffffff), 0);
    ui_label_set_text(g.per, tr("per kWh", "per kWh"));
    t[0] = 0;
    if (have_cheap && cheap > h0)
        snprintf(t, sizeof t, tr("laagst %s%02du", "lowest %s%02dh"), cheap - h0 >= 24 ? tr("morgen ", "tomorrow ") : "", hour_of(cheap));
    else if (have_cheap) snprintf(t, sizeof t, "%s", tr("nu het laagst", "lowest now"));
    ui_label_set_text(g.low, t);
    /* one line: the price, "per kWh" when there is room, and the cheapest time at the right */
    int x = lv_obj_get_style_x(g.now, LV_PART_MAIN), y = lv_obj_get_style_y(g.now, LV_PART_MAIN), gap = SX(8);
    int nw = text_w(g.now), pw = text_w(g.per), lw = text_w(g.low), low = t[0] && nw + gap + lw <= g.w;
    const lv_font_t * nf = lv_obj_get_style_text_font(g.now, LV_PART_MAIN), * lf = lv_obj_get_style_text_font(g.low, LV_PART_MAIN);
    int base = y + lv_font_get_line_height(nf) - nf->base_line;
    lv_obj_set_pos(g.per, x + nw + gap, base - lv_font_get_line_height(small()) + small()->base_line);
    lv_obj_set_pos(g.low, x + g.w - lw, base - lv_font_get_line_height(lf) + lf->base_line);
    show(g.low, low);
    show(g.per, nw + gap + pw + (low ? 2 * gap + lw : 0) <= g.w);
}

void dim_prices_update(uint32_t grey) {
    if (!g.bars) return;
    if (grey != g.grey) {
        g.grey = grey;
        ui_obj_set_style_text_color(g.per, lv_color_hex(grey), 0);
        ui_obj_set_style_text_color(g.msg, lv_color_hex(grey), 0);
        lv_obj_invalidate(g.bars);
    }
    long h0 = (long)time(NULL) / 3600;
    if (h0 == g.h0 && --g.wait > 0) return;
    g.wait = AGAIN;
    look_up(h0);
}

#ifdef SIM
dim_prices_t * dim_prices_sim(void) { return &g; }
#endif
