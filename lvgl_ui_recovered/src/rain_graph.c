/* rain_graph: see rain_graph.h */
#include "rain_graph.h"
#include "display.h"
#include "i18n.h"
#include "theme.h"
#include "settings.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define EPS 0.05f            /* below this much rain (mm/u) it counts as dry */
#define MAX_LABELS 16

/* Everything the picture depends on; compared as a whole to skip redraws. */
typedef struct {
    int state;                         /* 0 loading, 1 rain in the graph, 2 dry */
    int gn, gstep, gstart;             /* graph series */
    float g[RG_MAX_POINTS];
    int has_day, day_start;            /* 24 h overview */
    float day[RG_DAY_SLOTS];
    int now;                           /* minute of the day */
    int lang, light;
} rg_content_t;

struct rg {
    lv_obj_t * obj;
    unsigned flags;
    uint32_t bg;
    int corner_w, corner_h;
    rg_content_t c;
};

/* ---- small helpers ------------------------------------------------------ */

static int hm_min(const char * s) {
    int h, m;
    if (!s || sscanf(s, "%d:%d", &h, &m) != 2) return -1;
    return h * 60 + m;
}

static void fmt_clock(char * out, size_t n, int minute) {
    minute = ((minute % 1440) + 1440) % 1440;
    snprintf(out, n, "%d:%02d", minute / 60, minute % 60);
}

static void fmt_mm(char * out, size_t n, float mm) {
    snprintf(out, n, "%.1f", (double)mm);
    if (settings.language != LANG_EN)
        for (char * p = out; *p; p++) if (*p == '.') *p = ',';
}

static int text_w(const lv_font_t * f, const char * s) {
    lv_point_t p;
    lv_txt_get_size(&p, s, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return p.x;
}

/* The text drawn by the last redraw, for rg_check(): overlap and bounds are tested on these boxes. */
#define MAX_REC 48
static struct { lv_area_t a; char t[16]; } s_rec[MAX_REC];
static int s_nrec, s_rec_on = 1;
static lv_area_t s_rec_obj;

static void draw_text(lv_draw_ctx_t * dc, const lv_font_t * f, lv_color_t col, int x, int y, const char * s) {
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.font = f; d.color = col; d.opa = LV_OPA_COVER;
    lv_area_t a = { (lv_coord_t)x, (lv_coord_t)y, (lv_coord_t)(x + text_w(f, s) + 2),
                    (lv_coord_t)(y + lv_font_get_line_height(f)) };
    lv_draw_label(dc, &d, &a, s, NULL);
    if (s_rec_on && s_nrec < MAX_REC) {
        s_rec[s_nrec].a.x1 = (lv_coord_t)x; s_rec[s_nrec].a.y1 = (lv_coord_t)y;
        s_rec[s_nrec].a.x2 = (lv_coord_t)(x + text_w(f, s) - 1);      /* the ink, without the 2 px slack */
        s_rec[s_nrec].a.y2 = (lv_coord_t)(y + lv_font_get_line_height(f) - 1);
        snprintf(s_rec[s_nrec].t, sizeof s_rec[s_nrec].t, "%s", s);
        s_nrec++;
    }
}

/* Text with a 1 px outline in the background colour: stays readable on top of the graph. */
static void draw_text_halo(lv_draw_ctx_t * dc, const lv_font_t * f, lv_color_t col, lv_color_t halo,
                           int x, int y, const char * s) {
    s_rec_on = 0;
    for (int dx = -1; dx <= 1; dx++)
        for (int dy = -1; dy <= 1; dy++)
            if (dx || dy) draw_text(dc, f, halo, x + dx, y + dy, s);
    s_rec_on = 1;
    draw_text(dc, f, col, x, y, s);
}

static void draw_hline(lv_draw_ctx_t * dc, int x0, int x1, int y, lv_color_t c, int w) {
    lv_draw_line_dsc_t d; lv_draw_line_dsc_init(&d);
    d.color = c; d.width = (lv_coord_t)w; d.opa = LV_OPA_COVER;
    lv_point_t p1 = { (lv_coord_t)x0, (lv_coord_t)y }, p2 = { (lv_coord_t)x1, (lv_coord_t)y };
    lv_draw_line(dc, &d, &p1, &p2);
}

static void draw_vline(lv_draw_ctx_t * dc, int x, int y0, int y1, lv_color_t c, int w) {
    lv_draw_line_dsc_t d; lv_draw_line_dsc_init(&d);
    d.color = c; d.width = (lv_coord_t)w; d.opa = LV_OPA_COVER;
    lv_point_t p1 = { (lv_coord_t)x, (lv_coord_t)y0 }, p2 = { (lv_coord_t)x, (lv_coord_t)y1 };
    lv_draw_line(dc, &d, &p1, &p2);
}

/* ---- time labels along an axis, never overlapping ---------------------------- */

typedef struct { int prio, x, anchor; char text[12]; lv_color_t col; } label_t;   /* anchor: 0 left, 1 middle, 2 right */

typedef struct { label_t it[MAX_LABELS]; int n; } labels_t;

static void labels_add(labels_t * l, int prio, int x, int anchor, const char * text, lv_color_t col) {
    if (l->n >= MAX_LABELS) return;
    label_t * t = &l->it[l->n++];
    t->prio = prio; t->x = x; t->anchor = anchor; t->col = col;
    snprintf(t->text, sizeof t->text, "%s", text);
}

/* Draw by priority (lowest first); a label that would touch one already placed is left out. */
static void labels_draw(lv_draw_ctx_t * dc, labels_t * l, const lv_font_t * f, int y, int xmin, int xmax, int gap) {
    int tx0[MAX_LABELS], tx1[MAX_LABELS], nt = 0;
    for (int prio = 0; prio < 8; prio++) {
        for (int i = 0; i < l->n; i++) {
            label_t * t = &l->it[i];
            if (t->prio != prio) continue;
            int w = text_w(f, t->text);
            int x0 = t->anchor == 0 ? t->x : (t->anchor == 2 ? t->x - w : t->x - w / 2);
            if (x0 + w > xmax) x0 = xmax - w;
            if (x0 < xmin) x0 = xmin;
            int x1 = x0 + w, ok = 1;
            for (int k = 0; k < nt; k++)
                if (!(x1 + gap < tx0[k] || x0 > tx1[k] + gap)) { ok = 0; break; }
            if (!ok) continue;
            tx0[nt] = x0; tx1[nt] = x1; nt++;
            draw_text(dc, f, t->col, x0, y, t->text);
        }
    }
}

/* ---- what to say --------------------------------------------------------- */

static const char * level_name(float peak) {
    if (peak >= RG_MM_ZWAAR)  return tr("Zwaar", "Heavy");
    if (peak >= RG_MM_MIDDEL) return tr("Middel", "Medium");
    return tr("Licht", "Light");
}

/* Graph numbers shared by the texts and the drawing. */
typedef struct {
    int span;          /* minutes covered by the graph */
    int now_off;       /* minutes from the graph's left edge to now */
    int first_off;     /* minutes from the graph's left edge to the first rain at or after now; -1: none */
    int rain_now;      /* it rains now */
    float peak;
} rg_stats_t;

static void rg_stats(const rg_content_t * c, rg_stats_t * s) {
    memset(s, 0, sizeof *s);
    s->first_off = -1;
    if (c->gn < 2) return;
    s->span = (c->gn - (c->gstep >= 30 ? 0 : 1)) * c->gstep;       /* hourly data is drawn as bars: gn bars side by side */
    s->now_off = ((c->now - c->gstart) % 1440 + 1440) % 1440;
    if (s->now_off > s->span) s->now_off = 0;
    int i0 = s->now_off / c->gstep;
    if (i0 >= c->gn) i0 = c->gn - 1;
    for (int i = i0; i < c->gn; i++) if (c->g[i] > s->peak) s->peak = c->g[i];
    if (c->has_day) {
        /* the 5 minute overview knows better than hourly points when it starts */
        int slot0 = (((c->now - c->day_start) % 1440 + 1440) % 1440) / 5;
        for (int sl = slot0; sl < RG_DAY_SLOTS; sl++) {
            if (c->day[sl] <= EPS) continue;
            int off = ((c->day_start + sl * 5 - c->gstart) % 1440 + 1440) % 1440;
            if (sl == slot0) s->rain_now = 1;
            else if (off <= s->span) s->first_off = off;
            break;
        }
        if (s->rain_now || s->first_off >= 0) return;
    }
    for (int i = i0; i < c->gn; i++) {
        if (c->g[i] <= EPS) continue;
        if (i == i0) s->rain_now = 1; else s->first_off = i * c->gstep;
        break;
    }
}

typedef struct { int start, end; } blob_t;   /* minutes from the day series' slot 0 */

static int day_blobs(const rg_content_t * c, blob_t * out, int max) {
    int n = 0, in = 0;
    if (!c->has_day) return 0;
    for (int s = 0; s <= RG_DAY_SLOTS; s++) {
        int wet = s < RG_DAY_SLOTS && c->day[s] > EPS;
        if (wet && !in) { in = 1; if (n < max) out[n].start = s * 5; }
        else if (!wet && in) { in = 0; if (n < max) out[n++].end = s * 5; }
    }
    return n;
}

/* "tot 23:30", "tot morgen 14:30", "voor 24 uur" */
static void dry_sub(const rg_t * g, const lv_font_t * f, int maxw, char * out, size_t n) {
    const rg_content_t * c = &g->c;
    blob_t b[8];
    int nb = (g->flags & RG_SPAN_ONLY) ? 0 : day_blobs(c, b, 8);
    if (g->flags & RG_SPAN_ONLY) {
        int hours = (c->gn > 1) ? ((c->gn - 1) * c->gstep + 30) / 60 : 3;
        if (hours <= 3) snprintf(out, n, "%s", tr("voor 3 uur", "for 3 hours"));
        else snprintf(out, n, "%s", tr("voor 24 uur", "for 24 hours"));
        return;
    }
    if (nb == 0) { snprintf(out, n, "%s", tr("voor 24 uur", "for 24 hours")); return; }
    char t[12];
    fmt_clock(t, sizeof t, c->day_start + b[0].start);
    int tomorrow = (c->day_start + b[0].start) >= 1440;
    if (tomorrow) {
        snprintf(out, n, "%s %s %s", tr("tot", "until"), tr("morgen", "tomorrow"), t);
        if (text_w(f, out) <= maxw) return;       /* if it does not fit, leave "morgen" out */
    }
    snprintf(out, n, "%s %s", tr("tot", "until"), t);
}

/* ---- drawing ------------------------------------------------------------- */

static float smooth_at(const float * sm, int n, float pos) {
    if (pos <= 0) return sm[0];
    if (pos >= n - 1) return sm[n - 1];
    int i = (int)pos;
    float t = pos - (float)i;
    /* Catmull-Rom through the points: smooth (no flat spots at the points), clamped so it never dips below 0 */
    float p0 = sm[i > 0 ? i - 1 : i], p1 = sm[i], p2 = sm[i + 1], p3 = sm[i + 2 < n ? i + 2 : i + 1];
    float v = 0.5f * ((2 * p1) + (-p0 + p2) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t * t
                      + (-p0 + 3 * p1 - 3 * p2 + p3) * t * t * t);
    float lo = p1 < p2 ? p1 : p2, hi = p1 > p2 ? p1 : p2;
    if (v < lo) v = lo;                          /* no overshoot: a bump above the data peak would poke out of the graph */
    if (v > hi) v = hi;
    return v < 0 ? 0 : v;
}

/* Own floor: a new libm import would need a refresh of the ABI baseline (abi-check). */
static int ifloor(float x) { int i = (int)x; return ((float)i > x) ? i - 1 : i; }
/* Does this box touch a text drawn earlier in this redraw? */
static int rec_hit(int x1, int y1, int x2, int y2) {
    for (int i = 0; i < s_nrec; i++) {
        const lv_area_t * b = &s_rec[i].a;
        if (x1 <= b->x2 && b->x1 <= x2 && y1 <= b->y2 && b->y1 <= y2) return 1;
    }
    return 0;
}

/* Own square root (Newton): sqrtf would be a new libm import and need an ABI baseline refresh. */
static float fsqrt(float x) {
    if (x <= 0) return 0;
    float r = (x + 1.0f) * 0.5f;
    for (int i = 0; i < 10; i++) r = 0.5f * (r + x / r);
    return r;
}

/* Height (0..1) of a rain intensity in the graph; see the scale note in draw_graph(). */
static float yfrac(float mm, float top_mm) {
    if (mm <= 0) return 0;
    /* heavier than 10 mm/u: one smooth square-root scale up to the peak (no kink at Zwaar), so the
     * whole graph fits and the Zwaar line sits well below the top */
    if (top_mm > 10.0f) { float f = fsqrt(mm / top_mm); return f > 1.0f ? 1.0f : f; }
    if (mm <= RG_MM_LICHT)  return 0.17f * mm / RG_MM_LICHT;
    if (mm <= RG_MM_MIDDEL) return 0.17f + 0.25f * (mm - RG_MM_LICHT) / (RG_MM_MIDDEL - RG_MM_LICHT);
    if (mm <= RG_MM_ZWAAR)  return 0.42f + 0.38f * (mm - RG_MM_MIDDEL) / (RG_MM_ZWAAR - RG_MM_MIDDEL);
    float f = 0.80f + 0.20f * (mm - RG_MM_ZWAAR) / (top_mm - RG_MM_ZWAAR);
    return f > 1.0f ? 1.0f : f;
}

/* One pixel column filled between two (fractional) y values: the edge rows get partial opacity,
 * so the outline is anti-aliased and does not step. */
static void draw_vspan(lv_draw_ctx_t * dc, int x, float y0, float y1, lv_color_t c, int opa) {
    if (y1 <= y0) return;
    lv_draw_rect_dsc_t rd;
    lv_draw_rect_dsc_init(&rd);
    rd.bg_color = c; rd.border_width = 0; rd.radius = 0;
    int r0 = ifloor(y0), r1 = ifloor(y1);
    for (int pass = 0; pass < 3; pass++) {
        int ra, rb; float cov;
        if (pass == 0) { ra = rb = r0; cov = (r0 == r1) ? (y1 - y0) : (float)(r0 + 1) - y0; }
        else if (pass == 1) { if (r1 - r0 < 2) continue; ra = r0 + 1; rb = r1 - 1; cov = 1.0f; }
        else { if (r1 == r0) continue; ra = rb = r1; cov = y1 - (float)r1; }
        if (cov <= 0.02f) continue;
        rd.bg_opa = (lv_opa_t)(opa * cov);
        lv_area_t a = { (lv_coord_t)x, (lv_coord_t)ra, (lv_coord_t)x, (lv_coord_t)rb };
        lv_draw_rect(dc, &rd, &a);
    }
}

static void draw_graph(rg_t * g, lv_draw_ctx_t * dc, const lv_area_t * a) {
    const rg_content_t * c = &g->c;
    rg_stats_t st;
    rg_stats(c, &st);
    int W = a->x2 - a->x1 + 1, H = a->y2 - a->y1 + 1;
    int small = W < SX(200);
    int pad = SX(8);
    const lv_font_t * fT = small ? SF(14) : SF(16);
    const lv_font_t * fS = SF(9);
    const lv_font_t * fL = SF(9);
    lv_color_t col_hi = lv_color_hex(THEME_TEXT_HI), col_dim = lv_color_hex(THEME_TEXT_DIM);
    lv_color_t col_grid = lv_color_hex(THEME_OFF), col_now = lv_color_hex(THEME_TEXT_MUTED);
    lv_color_t col_bg = lv_color_hex(g->bg);
    lv_color_t col_fill = lv_color_hex(0x468ce6);
    lv_color_t col_line = lv_color_hex(settings.home_light_mode ? 0x1d4ed8 : 0x78b9ff);

    /* header */
    int hdr_h = 0;
    if (g->flags & RG_HEADER) {
        char title[40], sub[48], num[12];
        if (st.rain_now) snprintf(title, sizeof title, "%s", tr("Regen nu", "Rain now"));
        else {
            char t[12];
            fmt_clock(t, sizeof t, c->gstart + st.first_off);
            snprintf(title, sizeof title, "%s %s", tr("Regen om", "Rain at"), t);
        }
        fmt_mm(num, sizeof num, st.peak);
        snprintf(sub, sizeof sub, "%s, %s %s %s", level_name(st.peak), tr("tot", "up to"), num, tr("mm/u", "mm/h"));
        if (c->gstep >= 30) {
            /* 24 h view: the subtitle is the total amount of rain, nothing else (the peak has its own label) */
            float total = 0;
            for (int i = st.now_off / c->gstep; i < c->gn; i++) total += c->g[i] * (float)c->gstep / 60.0f;
            char tot[12];
            fmt_mm(tot, sizeof tot, total);
            snprintf(sub, sizeof sub, "%s %smm", tr("Totaal", "Total"), tot);
        } else if (text_w(fS, sub) > W - 2 * pad)       /* narrow tile: leave "tot" out */
            snprintf(sub, sizeof sub, "%s, %s %s", level_name(st.peak), num, tr("mm/u", "mm/h"));
        draw_text(dc, fT, col_hi, a->x1 + pad, a->y1 + SY(6), title);
        draw_text(dc, fS, col_dim, a->x1 + pad, a->y1 + SY(6) + lv_font_get_line_height(fT), sub);
        hdr_h = SY(6) + lv_font_get_line_height(fT) + lv_font_get_line_height(fS) + SY(6);
    }

    int gx0 = a->x1 + pad, gx1 = a->x2 - pad;
    int top = a->y1 + hdr_h;
    if (g->corner_h + SY(4) > hdr_h) top = a->y1 + g->corner_h + SY(4);
    if (top < a->y1 + SY(8)) top = a->y1 + SY(8);
    int lh = lv_font_get_line_height(fL);
    int base = a->y2 - lh - SY(8);
    int gh = base - top;
    if (gh < SY(20) || gx1 - gx0 < SX(40)) return;

    /* The y scale is not linear: Licht (1), Middel (2,5) and Zwaar (7,5 mm/u) sit at fixed, uneven
     * heights (17 %, 42 %, 80 % of the graph), so Licht is low and Middel keeps room for its name.
     * Rain above Zwaar is squeezed into the top 20 % up to 10 mm/u. Heavier than that (a cloudburst),
     * the scale changes to a smooth square root up to the peak: the graph always fits, the lines move
     * down and close together, and their names are left out where there is no room. */
    float top_mm = st.peak > 10.0f ? st.peak : 10.0f;
#define YF(mm) yfrac((mm), top_mm)
#define YPX(mm) ((int)(base - gh * YF(mm) + 0.5f))

    /* level lines (Licht always; Middel / Zwaar only when the rain reaches them) */
    struct { float mm; const char * name; int show; } lv3[3] = {
        { RG_MM_LICHT,  tr("Licht", "Light"),   1 },
        { RG_MM_MIDDEL, tr("Middel", "Medium"), st.peak >= RG_MM_MIDDEL },
        { RG_MM_ZWAAR,  tr("Zwaar", "Heavy"),   st.peak >= RG_MM_ZWAAR },
    };
    for (int i = 0; i < 3; i++)
        if (lv3[i].show) draw_hline(dc, gx0, gx1, YPX(lv3[i].mm), col_grid, 1);
    draw_hline(dc, gx0, gx1, base, col_grid, 1);

    /* 24 h view: a faint vertical line every 3 hours (clock time), behind the bars */
    if (c->gstep >= 30) {
        lv_color_t faint = lv_color_mix(col_grid, col_bg, LV_OPA_50);
        for (int m = ((c->gstart + 179) / 180) * 180; m - c->gstart <= st.span; m += 180) {
            int off = m - c->gstart;
            if (off <= 0 || off >= st.span) continue;
            draw_vline(dc, gx0 + (int)((long)(gx1 - gx0) * off / st.span), top, base, faint, 1);
        }
    }
    /* the curve: [1 2 1] smoothing of 5 minute data, cosine interpolation between points */
    float sm[RG_MAX_POINTS], tmp[RG_MAX_POINTS];
    memcpy(sm, c->g, sizeof(float) * c->gn);
    for (int pass = 0; pass < (c->gstep < 30 ? 2 : 0); pass++) {
        for (int i = 0; i < c->gn; i++) {
            float p = sm[i > 0 ? i - 1 : i], q = sm[i], r = sm[i < c->gn - 1 ? i + 1 : i];
            tmp[i] = (p + 2 * q + r) / 4;
        }
        memcpy(sm, tmp, sizeof(float) * c->gn);
    }
    /* Hourly data (the 24 h view) is drawn as one bar per hour: that is what the data is. 5 minute data
     * is drawn as a smooth curve. */
    int bars = c->gstep >= 30;
    int ncol = gx1 - gx0 + 1;
    if (bars) {
        for (int b = 0; b < c->gn; b++) {
            int xa = gx0 + (int)((long)(gx1 - gx0 + 1) * b / c->gn);
            int xb = gx0 + (int)((long)(gx1 - gx0 + 1) * (b + 1) / c->gn) - 1;
            if (xb - xa >= 4) xb--;                      /* a 1 px gap between bars when they are wide enough */
            if (c->g[b] <= EPS) continue;
            float ytop = (float)base - (float)gh * YF(c->g[b]);
            if (ytop < (float)top) ytop = (float)top;
            for (int x = xa; x <= xb; x++)
                draw_vspan(dc, x, ytop, (float)base, col_fill, LV_OPA_70);     /* one blue, the same as the 3 h graph */
        }
    } else {
    /* The outline is drawn column by column with fractional edges (anti-aliased), the stroke thick
     * enough along steep flanks to look 2 px wide whatever the slope. */
    float yfv[1400];
    if (ncol > 1400) ncol = 1400;
    for (int i = 0; i < ncol; i++) {
        float pos = (float)i / (float)(ncol - 1) * (float)(c->gn - 1);
        float v = smooth_at(sm, c->gn, pos);
        float yf = (float)base - (float)gh * YF(v);
        yfv[i] = yf < (float)top ? (float)top : yf;
    }
    float stroke = (float)(SY(2) < 2 ? 2 : SY(2));
    for (int i = 0; i < ncol; i++) {
        int x = gx0 + i;
        float yf = yfv[i];
        float ya = yfv[i > 0 ? i - 1 : i], yb = yfv[i + 1 < ncol ? i + 1 : i];
        /* the stroke spans from half way to the left neighbour to half way to the right one, so a steep
         * flank stays connected and a sharp peak does not grow a spike */
        float lo = yf, hi = yf, ma = (yf + ya) * 0.5f, mb = (yf + yb) * 0.5f;
        if (ma < lo) lo = ma; if (mb < lo) lo = mb;
        if (ma > hi) hi = ma; if (mb > hi) hi = mb;
        if (yf < (float)base) draw_vspan(dc, x, yf, (float)base, col_fill, LV_OPA_70);
        float b0 = lo - stroke * 0.5f, b1 = hi + stroke * 0.5f;
        if (b0 < (float)top) b0 = (float)top;
        if (b1 > (float)base) b1 = (float)base;
        if (yf < (float)base - 0.3f) draw_vspan(dc, x, b0, b1, col_line, LV_OPA_COVER);
    }
    }

    /* now (grey) and the first rain (white) */
#define XOF(min_off) (gx0 + (int)((long)(gx1 - gx0) * (min_off) / st.span))
    int x_now = XOF(st.now_off);
    draw_vline(dc, x_now, top, base + SY(3), col_now, 1);
    int x_first = -1;
    if (!st.rain_now && st.first_off > 0) {
        x_first = XOF(st.first_off);
        draw_vline(dc, x_first, top, base + SY(3), col_hi, 1);
    }

    /* level names on top of the graph, right aligned just above their line. Zwaar first, then Licht,
     * then Middel: when a block leaves no room for all names, Middel goes first, then Licht (the lines stay). */
    int ly_used0[3], ly_used1[3], n_used = 0;
    static const int name_order[3] = { 2, 0, 1 };
    for (int oi = 0; oi < 3; oi++) {
        int i = name_order[oi];
        if (!lv3[i].show) continue;
        int w = text_w(fL, lv3[i].name);
        int ly = YPX(lv3[i].mm) - lh - 1;
        int clash = 0;
        for (int k = 0; k < n_used; k++)
            if (!(ly + lh < ly_used0[k] || ly > ly_used1[k])) clash = 1;
        if (clash) continue;
        ly_used0[n_used] = ly; ly_used1[n_used] = ly + lh; n_used++;
        float cv = smooth_at(sm, c->gn, (float)(gx1 - w / 2 - 1 - gx0) / (float)(gx1 - gx0) * (float)(c->gn - 1));
        if (YPX(cv) <= ly + lh)      /* the rain reaches under the name: outline it so it stays readable */
            draw_text_halo(dc, fL, col_dim, lv_color_mix(col_fill, col_bg, LV_OPA_30), gx1 - w - 1, ly, lv3[i].name);
        else draw_text(dc, fL, col_dim, gx1 - w - 1, ly, lv3[i].name);
    }

    /* 24 h view: the highest hour gets its value, just above its bar (inside the bar when there is no room above) */
    if (c->gstep >= 30 && st.peak > EPS) {
        int bi = -1;
        float bv = 0;
        for (int i = st.now_off / c->gstep; i < c->gn; i++)
            if (c->g[i] > bv) { bv = c->g[i]; bi = i; }
        if (bi >= 0) {
            char pn[12], plab[28];
            fmt_mm(pn, sizeof pn, bv);
            snprintf(plab, sizeof plab, "%s %s", pn, tr("mm/u", "mm/h"));
            int pw = text_w(fL, plab);
            int xc = gx0 + (int)((long)(gx1 - gx0 + 1) * (2 * bi + 1) / (2 * c->gn));
            int px0 = xc - pw / 2;
            if (px0 + pw > gx1) px0 = gx1 - pw;
            if (px0 < gx0) px0 = gx0;
            int yb = YPX(bv);
            int py0 = yb - lh - 2;
            int inside = 0;
            if (py0 < top) { py0 = yb + 3; inside = 1; }
            int in_corner = g->corner_w > 0 && px0 + pw > a->x2 - g->corner_w && py0 < a->y1 + g->corner_h;
            if (!in_corner && !rec_hit(px0 - 2, py0, px0 + pw + 2, py0 + lh))
                draw_text(dc, fL, inside ? col_hi : col_dim, px0, py0, plab);
        }
    }

    /* times: first rain, now, round clock hours, nicely spaced; what does not fit is left out */
    labels_t L; L.n = 0;
    char t[12];
    if (x_first >= 0) {
        fmt_clock(t, sizeof t, c->gstart + st.first_off);
        labels_add(&L, 0, x_first, 1, t, col_hi);
    }
    labels_add(&L, 1, x_now, 0, tr("Nu", "Now"), col_now);
    int tick = (st.span <= 240) ? 60 : 180;           /* 3 h graph: every hour; 24 h graph: every 3 h, the 6 h ones first */
    int first_tick = ((c->gstart + tick - 1) / tick) * tick;
    for (int m = first_tick; m - c->gstart <= st.span; m += tick) {
        int off = m - c->gstart;
        if (off <= st.now_off) continue;
        fmt_clock(t, sizeof t, m);
        labels_add(&L, (tick == 180 && m % 360 != 0) ? 3 : 2, XOF(off), 1, t, col_dim);
    }
    labels_draw(dc, &L, fL, base + SY(5), a->x1 + pad, a->x2 - pad, SX(10));
#undef XOF
#undef YF
#undef YPX
}

static void draw_dry(rg_t * g, lv_draw_ctx_t * dc, const lv_area_t * a) {
    const rg_content_t * c = &g->c;
    int W = a->x2 - a->x1 + 1, H = a->y2 - a->y1 + 1;
    int small = W < SX(200);
    int pad = SX(8);
    const lv_font_t * fBig = (H >= SY(120)) ? SF(26) : SF(21);
    const lv_font_t * fS = SF(9);
    lv_color_t col_hi = lv_color_hex(THEME_TEXT_HI), col_dim = lv_color_hex(THEME_TEXT_DIM);
    lv_color_t col_grid = lv_color_hex(THEME_OFF), col_now = lv_color_hex(THEME_TEXT_MUTED);
    lv_color_t col_line = lv_color_hex(settings.home_light_mode ? 0x1d4ed8 : 0x78b9ff);
    (void)small;

    blob_t b[8];
    int nb = (g->flags & RG_SPAN_ONLY) ? 0 : day_blobs(c, b, 8);
    int lh = lv_font_get_line_height(fS);
    int y_strip = a->y2 - pad - lh - SY(8);
    int area_bottom = nb > 0 ? y_strip - SY(6) : a->y2;

    if (g->flags & RG_HEADER) {
        char sub[48];
        dry_sub(g, fS, W - 2 * pad, sub, sizeof sub);
        int blockh = lv_font_get_line_height(fBig) + lh;
        int y0 = a->y1 + ((area_bottom - a->y1) - blockh) / 2;
        if (y0 < a->y1 + SY(4)) y0 = a->y1 + SY(4);
        const char * title = tr("Droog", "Dry");
        draw_text(dc, fBig, col_hi, a->x1 + (W - text_w(fBig, title)) / 2, y0, title);
        draw_text(dc, fS, col_dim, a->x1 + (W - text_w(fS, sub)) / 2, y0 + lv_font_get_line_height(fBig), sub);
    }
    if (nb == 0) return;

    /* the next 24 hours: a grey line, a thick blue piece for every shower, ticks at 0, 6, 12 and 18 h */
    int x0 = a->x1 + pad, x1 = a->x2 - pad;
#define XM(min) (x0 + (int)((long)(x1 - x0) * (min) / 1440))
    int th = SY(5) < 3 ? 3 : SY(5);
    draw_hline(dc, x0, x1, y_strip, col_grid, 2);
    for (int hh = 0; hh < 24; hh += 6) {
        int off = ((hh * 60 - c->day_start) % 1440 + 1440) % 1440;
        draw_vline(dc, XM(off), y_strip - SY(3), y_strip + SY(3), col_grid, 1);
    }
    lv_draw_line_dsc_t ld; lv_draw_line_dsc_init(&ld);
    ld.color = col_line; ld.width = (lv_coord_t)th; ld.opa = LV_OPA_COVER;
    for (int i = 0; i < nb; i++) {
        int xs = XM(b[i].start), xe = XM(b[i].end);
        if (xe - xs < SX(4)) xe = xs + SX(4);
        lv_point_t p1 = { (lv_coord_t)xs, (lv_coord_t)y_strip }, p2 = { (lv_coord_t)xe, (lv_coord_t)y_strip };
        lv_draw_line(dc, &ld, &p1, &p2);
    }
    labels_t L; L.n = 0;
    char t[12];
    for (int i = 0; i < nb; i++) {
        fmt_clock(t, sizeof t, c->day_start + b[i].start);
        labels_add(&L, i == 0 ? 0 : 1, XM(b[i].start), 1, t, col_hi);
    }
    labels_add(&L, 2, x0, 0, tr("Nu", "Now"), col_now);
    int mid = ((0 - c->day_start) % 1440 + 1440) % 1440;
    labels_add(&L, 3, XM(mid), 1, "0:00", col_dim);
    labels_draw(dc, &L, fS, y_strip + SY(6), x0, x1, SX(10));
#undef XM
}

static void draw_loading(rg_t * g, lv_draw_ctx_t * dc, const lv_area_t * a) {
    (void)g;
    const lv_font_t * f = SF(14);
    draw_text(dc, f, lv_color_hex(THEME_TEXT_DIM), a->x1 + SX(8), a->y1 + SY(6), tr("Laden...", "Loading..."));
}

static void rg_draw_cb(lv_event_t * e) {
    rg_t * g = (rg_t *)lv_event_get_user_data(e);
    lv_draw_ctx_t * dc = lv_event_get_draw_ctx(e);
    lv_area_t a;
    lv_obj_get_coords(g->obj, &a);
    s_nrec = 0; s_rec_on = 1; s_rec_obj = a;
    if (g->c.state == 1) draw_graph(g, dc, &a);
    else if (g->c.state == 2) draw_dry(g, dc, &a);
    else draw_loading(g, dc, &a);
}

int rg_last_text_count(void) { return s_nrec; }

/* Layout check of the last redraw (the simulator's rain-test): no two texts touch, every text is
 * inside the block, and none sits in the corner kept free for buttons. Returns the number of
 * problems and describes them in report. */
int rg_check(rg_t * g, char * report, size_t n) {
    int bad = 0;
    size_t used = 0;
    if (report && n) report[0] = 0;
#define NOTE(...) do { bad++; if (report && used < n) used += (size_t)snprintf(report + used, n - used, __VA_ARGS__); } while (0)
    for (int i = 0; i < s_nrec; i++) {
        lv_area_t * a = &s_rec[i].a;
        if (a->x1 < s_rec_obj.x1 || a->x2 > s_rec_obj.x2 || a->y1 < s_rec_obj.y1 || a->y2 > s_rec_obj.y2)
            NOTE("\"%s\" outside the block; ", s_rec[i].t);
        if (g && g->corner_w > 0 && a->x2 > s_rec_obj.x2 - g->corner_w && a->y1 < s_rec_obj.y1 + g->corner_h)
            NOTE("\"%s\" in the button corner; ", s_rec[i].t);
        for (int k = i + 1; k < s_nrec; k++) {
            lv_area_t * b = &s_rec[k].a;
            if (a->x1 <= b->x2 && b->x1 <= a->x2 && a->y1 <= b->y2 && b->y1 <= a->y2)
                NOTE("\"%s\" overlaps \"%s\"; ", s_rec[i].t, s_rec[k].t);
        }
    }
#undef NOTE
    return bad;
}

static void rg_delete_cb(lv_event_t * e) {
    free(lv_event_get_user_data(e));
}

/* ---- public ---------------------------------------------------------------- */

rg_t * rg_create(lv_obj_t * parent, int w, int h, unsigned flags) {
    rg_t * g = calloc(1, sizeof *g);
    if (!g) return NULL;
    g->flags = flags;
    g->bg = 0x000000;
    g->obj = lv_obj_create(parent);
    lv_obj_remove_style_all(g->obj);
    lv_obj_set_size(g->obj, w, h);
    lv_obj_clear_flag(g->obj, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g->obj, rg_draw_cb, LV_EVENT_DRAW_MAIN, g);
    lv_obj_add_event_cb(g->obj, rg_delete_cb, LV_EVENT_DELETE, g);
    g->c.state = 0;
    return g;
}

lv_obj_t * rg_obj(rg_t * g) { return g ? g->obj : NULL; }

void rg_set_bg(rg_t * g, uint32_t rgb) {
    if (!g) return;
    g->bg = rgb;
    lv_obj_invalidate(g->obj);
}

void rg_reserve_corner(rg_t * g, int w, int h) {
    if (!g) return;
    g->corner_w = w; g->corner_h = h;
    lv_obj_invalidate(g->obj);
}

void rg_set_series(rg_t * g, const float * mm, int n, int step_min, int start_min,
                   const float * day, int day_start_min, int now_min) {
    if (!g) return;
    rg_content_t nc;
    memset(&nc, 0, sizeof nc);
    nc.now = now_min; nc.lang = settings.language; nc.light = settings.home_light_mode;
    if (!mm || n < 2 || step_min <= 0 || start_min < 0) {
        nc.state = 0;
    } else {
        if (n > RG_MAX_POINTS) n = RG_MAX_POINTS;
        nc.gn = n; nc.gstep = step_min; nc.gstart = start_min;
        float peak = 0;
        for (int i = 0; i < n; i++) { nc.g[i] = mm[i] > 0 ? mm[i] : 0; if (nc.g[i] > peak) peak = nc.g[i]; }
        nc.state = peak > EPS ? 1 : 2;
        if (day) {
            nc.has_day = 1; nc.day_start = day_start_min;
            for (int i = 0; i < RG_DAY_SLOTS; i++) nc.day[i] = day[i] > 0 ? day[i] : 0;
        }
    }
    if (memcmp(&nc, &g->c, sizeof nc) == 0) return;
    g->c = nc;
    lv_obj_invalidate(g->obj);
}

/* The 24 h overview from the snapshot: the 3 hour data (5 min) first, the hourly data after it. */
static void build_day(const buienradar_rain_snapshot_t * s, float * day, int * day_start) {
    int t3 = s->count_3h > 0 ? hm_min(s->points_3h[0].time_str) : -1;
    int t24 = s->count_24h > 0 ? hm_min(s->points_24h[0].time_str) : -1;
    int t0 = t3 >= 0 ? t3 : t24;
    *day_start = t0;
    for (int i = 0; i < RG_DAY_SLOTS; i++) day[i] = 0;
    if (t0 < 0) return;
    int rel[RAIN_MAX_POINTS_24H + 1] = {0};
    int n24 = (t24 >= 0) ? s->count_24h : 0, prev = t24, cur = 0;
    for (int i = 1; i < n24; i++) {
        int tm = hm_min(s->points_24h[i].time_str);
        int d = tm >= 0 ? ((tm - prev) % 1440 + 1440) % 1440 : 60;
        if (d == 0) d = 60;
        cur += d; rel[i] = cur; if (tm >= 0) prev = tm;
    }
    int off24 = t24 >= 0 ? ((t0 - t24) % 1440 + 1440) % 1440 : 0;
    for (int sl = 0; sl < RG_DAY_SLOTS; sl++) {
        int m = sl * 5;
        if (t3 >= 0 && m / 5 < s->count_3h) { day[sl] = s->points_3h[m / 5].mm; continue; }
        int rt = off24 + m;
        for (int i = n24 - 1; i >= 0; i--) {
            if (rel[i] > rt) continue;
            int len = (i + 1 < n24) ? rel[i + 1] - rel[i] : 60;
            if (rt < rel[i] + len) day[sl] = s->points_24h[i].mm;
            break;
        }
    }
}

void rg_set_snapshot(rg_t * g, const buienradar_rain_snapshot_t * s, rg_span_t span) {
    if (!g) return;
    time_t now_t = time(NULL);
    struct tm tmv;
    localtime_r(&now_t, &tmv);
    int now_min = tmv.tm_hour * 60 + tmv.tm_min;
    const rain_point_t * pts = span == RG_SPAN_24H ? s->points_24h : s->points_3h;
    int n = span == RG_SPAN_24H ? s->count_24h : s->count_3h;
    if (!s->is_valid || n < 2) { rg_set_series(g, NULL, 0, 0, 0, NULL, 0, now_min); return; }
    float mm[RG_MAX_POINTS];
    if (n > RG_MAX_POINTS) n = RG_MAX_POINTS;
    for (int i = 0; i < n; i++) mm[i] = pts[i].mm;
    float day[RG_DAY_SLOTS];
    int day_start;
    build_day(s, day, &day_start);
    rg_set_series(g, mm, n, span == RG_SPAN_24H ? 60 : 5, hm_min(pts[0].time_str),
                  day_start >= 0 ? day : NULL, day_start, now_min);
}
