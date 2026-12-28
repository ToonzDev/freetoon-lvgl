/* stats_curve: see stats_curve.h (backlog #136, mock-up) */
#include "stats_curve.h"
#include "display.h"
#include "i18n.h"
#include "settings.h"
#include "theme.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct {
    float use[SC_MAX_POINTS], prod[SC_MAX_POINTS];
    float sun[SC_MAX_POINTS];    /* has_sun: the solar production, up from 0 (sc_set_sun) */
    int has_sun;
    int n, step_s, has_prod;
    long t0, now;
    uint32_t c_use, c_prod;
    int px0, pw;                 /* the plot's x range of the last draw (screen px) */
    int sel;                     /* the tapped sample, -1 = none */
} sc_t;

/* Own floor: a new libm import would need a refresh of the ABI baseline. */
static int ifloor(float x) { int i = (int)x; return ((float)i > x) ? i - 1 : i; }

static int text_w(const lv_font_t * f, const char * s) {
    lv_point_t p;
    lv_txt_get_size(&p, s, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return p.x;
}

static void draw_text(lv_draw_ctx_t * dc, const lv_font_t * f, lv_color_t col, int x, int y, const char * s) {
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.font = f; d.color = col; d.opa = LV_OPA_COVER;
    lv_area_t a = { (lv_coord_t)x, (lv_coord_t)y, (lv_coord_t)(x + text_w(f, s) + 2),
                    (lv_coord_t)(y + lv_font_get_line_height(f)) };
    lv_draw_label(dc, &d, &a, s, NULL);
}

static void draw_hline(lv_draw_ctx_t * dc, int x0, int x1, int y, lv_color_t c, int w) {
    lv_draw_line_dsc_t d; lv_draw_line_dsc_init(&d);
    d.color = c; d.width = (lv_coord_t)w; d.opa = LV_OPA_COVER;
    lv_point_t p1 = { (lv_coord_t)x0, (lv_coord_t)y }, p2 = { (lv_coord_t)x1, (lv_coord_t)y };
    lv_draw_line(dc, &d, &p1, &p2);
}

/* One pixel column filled between two fractional y values, the edge rows
 * partly transparent: an anti-aliased outline (as rain_graph.c). */
static void draw_vspan(lv_draw_ctx_t * dc, int x, float y0, float y1, lv_color_t c, int opa) {
    if (y1 <= y0 || y1 < (float)dc->clip_area->y1 || y0 > (float)dc->clip_area->y2 + 1.0f) return;   /* not in this strip */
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

/* The value at a pixel column covering samples [p0, p1): with more samples
 * than pixels the highest one (a kettle peak of 5 minutes stays visible),
 * with fewer a straight line between the two neighbours. NaN = no data. */
static float col_value(const float * v, int n, float p0, float p1) {
    if (p1 - p0 >= 1.0f) {
        int a = ifloor(p0), b = ifloor(p1);
        if (a < 0) a = 0;
        if (b > n - 1) b = n - 1;
        float m = NAN;
        for (int i = a; i <= b; i++) if (!isnan(v[i]) && (isnan(m) || v[i] > m)) m = v[i];
        return m;
    }
    float pos = 0.5f * (p0 + p1);
    if (pos < 0 || pos > (float)(n - 1)) return NAN;
    int i = ifloor(pos);
    if (i >= n - 1) return v[n - 1];
    float t = pos - (float)i;
    if (isnan(v[i]) || isnan(v[i + 1])) return isnan(v[i]) ? v[i + 1] : v[i];
    return v[i] + (v[i + 1] - v[i]) * t;
}

/* One pixel column of a line through y (the previous column was at yp): a vertical piece where it is steep, so the line
 * has no gaps. First in the background colour and a little wider: the line stays readable over a fill. */
static void draw_line_col(lv_draw_ctx_t * dc, int x, float yp, float y, float half, lv_color_t c, lv_color_t bg) {
    float a = y, b = y;
    if (!isnan(yp)) { float m = 0.5f * (yp + y); if (m < a) a = m; if (m > b) b = m; if (yp < a) a = yp; if (yp > b) b = yp; }
    int steep = b - a > 2.0f;                                  /* one column more to the left, or it is a hairline there */
    draw_vspan(dc, x, a - half - 1.5f, b + half + 1.5f, bg, LV_OPA_80);
    if (steep) draw_vspan(dc, x - 1, a - half, b + half, c, LV_OPA_COVER);
    draw_vspan(dc, x, a - half, b + half, c, LV_OPA_COVER);
}

/* A round step for the y axis: 1, 2 or 5 times a power of ten (W). */
static float nice_step(float range, int lines) {
    float raw = range / (float)lines, p = 1.0f;
    while (p * 10.0f <= raw) p *= 10.0f;
    float m = raw / p;
    return (m <= 1.0f ? 1.0f : m <= 2.0f ? 2.0f : m <= 5.0f ? 5.0f : 10.0f) * p;
}

static void fmt_kw(char * out, size_t n, float w) {
    if (fabsf(w) < 1000.0f) { snprintf(out, n, "%.0f W", (double)w); return; }
    float kw = w / 1000.0f;
    if (fabsf(kw - (float)(int)kw) < 0.05f) snprintf(out, n, "%d kW", (int)kw);
    else snprintf(out, n, "%.1f kW", (double)kw);
    if (settings.language != LANG_EN) for (char * p = out; *p; p++) if (*p == '.') *p = ',';
}

static void sc_draw(lv_event_t * e) {
    lv_obj_t * obj = lv_event_get_target(e);
    sc_t * s = lv_obj_get_user_data(obj);
    lv_draw_ctx_t * dc = lv_event_get_draw_ctx(e);
    if (!s || s->n < 2) return;
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    const lv_font_t * fL = SF(14);
    int lh = lv_font_get_line_height(fL);
    int light = settings.home_light_mode;
    lv_color_t c_txt = lv_color_hex(light ? THEME_TEXT_DIM : 0x88aabb), c_grid = lv_color_hex(light ? 0xb9c3d3 : 0x3a4658);
    lv_color_t c_use = lv_color_hex(s->c_use), c_prod = lv_color_hex(s->c_prod);

    /* scale: the highest usage on top, export (when there is any) below zero */
    float hi = 0, lo = 0;
    for (int i = 0; i < s->n; i++) {
        if (!isnan(s->use[i]) && s->use[i] > hi) hi = s->use[i];
        if (s->has_prod && !isnan(s->prod[i]) && -s->prod[i] < lo) lo = -s->prod[i];
        if (s->has_sun && !isnan(s->sun[i]) && s->sun[i] > hi) hi = s->sun[i];
    }
    if (hi < 500.0f) hi = 500.0f;
    float step = nice_step(hi - lo, 4);
    float top = step * (float)(int)(hi / step + 0.999f);
    float bot = lo < 0 ? -step * (float)(int)(-lo / step + 0.999f) : 0;

    /* plot area: y labels left, hours below */
    char buf[24];
    fmt_kw(buf, sizeof buf, top);
    int lab_w = text_w(fL, buf) + SX(8);
    int x0 = a.x1 + lab_w, x1 = a.x2 - SX(4);
    int y0 = a.y1 + lh / 2, y1 = a.y2 - lh - SY(6);
    if (s->has_sun) {                                         /* the key: a row under the hours */
        int kh = lh + SY(8), kx = x0, ky = a.y2 - lh, sw = SX(22);
        const char * names[3] = { tr("Huis", "Home"), tr("Zon", "Sun"), tr("Zon, in het huis gebruikt", "Sun, used at home") };
        y1 -= kh;
        for (int k = 0; k < 3; k++) {
            float mid = (float)ky + (float)lh / 2.0f;
            for (int x = 0; x < sw; x++) {
                if (k == 0) {
                    draw_vspan(dc, kx + x, mid - 5, mid + 6, c_use, LV_OPA_60);
                    draw_vspan(dc, kx + x, mid - 5, mid - 3, c_use, LV_OPA_COVER);
                } else if (k == 2) draw_vspan(dc, kx + x, mid - 5, mid + 6, c_prod, LV_OPA_60);
                else draw_vspan(dc, kx + x, mid - 1.25f, mid + 1.25f, c_prod, LV_OPA_COVER);
            }
            draw_text(dc, fL, lv_color_hex(THEME_TEXT_DIM), kx + sw + SX(8), ky, names[k]);
            kx += sw + SX(8) + text_w(fL, names[k]) + SX(28);
        }
    }
    int W = x1 - x0 + 1;
    float H = (float)(y1 - y0);
    s->px0 = x0; s->pw = W;
    #define YOF(w) ((float)y0 + (top - (w)) / (top - bot) * H)

    /* grid and y labels */
    for (float g = bot; g <= top + 0.5f; g += step) {
        int y = (int)(YOF(g) + 0.5f);
        draw_hline(dc, x0, x1, y, c_grid, g == 0 ? 2 : 1);
        fmt_kw(buf, sizeof buf, g);
        draw_text(dc, fL, c_txt, a.x1, y - lh / 2, g == 0 ? "0" : buf);
    }

    /* the curve: per column usage up from 0, export down from 0 */
    float zero = YOF(0);
    float span_s = (float)s->n * (float)s->step_s;           /* the day the samples cover */
    lv_color_t c_bg = lv_color_hex(THEME_BG);
    float yu_prev = NAN;
    for (int x = 0; x < W && s->has_sun; x++) {              /* the house and the sun in one chart (#146) */
        long tc = s->t0 + (long)((float)(x + 1) / (float)W * span_s);
        if (s->now && tc > s->now + s->step_s) break;
        float p0 = (float)x / (float)W * (float)s->n, p1 = (float)(x + 1) / (float)W * (float)s->n;
        float u = col_value(s->use, s->n, p0, p1), v = col_value(s->sun, s->n, p0, p1);
        if (isnan(u)) { yu_prev = NAN; continue; }
        float yu = YOF(u);
        float ys = !isnan(v) && v > 0 ? YOF(v < u ? v : u) : zero;
        draw_vspan(dc, x0 + x, ys, zero, c_prod, LV_OPA_60);                  /* covered by the sun */
        draw_vspan(dc, x0 + x, yu, ys, c_use, LV_OPA_60);                     /* from the grid */
        float yp = isnan(yu_prev) ? yu : yu_prev;
        draw_vspan(dc, x0 + x, yu < yp ? yu : yp, (yu < yp ? yp : yu) + 2.0f, c_use, LV_OPA_COVER);
        yu_prev = yu;
    }
    float ys_prev = NAN;
    for (int x = 0; x < W && s->has_sun; x++) {              /* the sun last: on top */
        long tc = s->t0 + (long)((float)(x + 1) / (float)W * span_s);
        if (s->now && tc > s->now + s->step_s) break;
        float v = col_value(s->sun, s->n, (float)x / (float)W * (float)s->n, (float)(x + 1) / (float)W * (float)s->n);
        if (isnan(v) || v <= 0) { ys_prev = NAN; continue; }          /* the night: no line on the zero line */
        float ys = YOF(v);
        draw_line_col(dc, x0 + x, ys_prev, ys, 1.25f, c_prod, c_bg);
        ys_prev = ys;
    }
    for (int x = 0; x < W && !s->has_sun; x++) {
        long tc = s->t0 + (long)((float)(x + 1) / (float)W * span_s);
        if (s->now && tc > s->now + s->step_s) break;         /* today: nothing after now */
        float p0 = (float)x / (float)W * (float)s->n, p1 = (float)(x + 1) / (float)W * (float)s->n;
        float u = col_value(s->use, s->n, p0, p1);
        if (!isnan(u) && u > 0) {
            float yt = YOF(u);
            draw_vspan(dc, x0 + x, yt, zero, c_use, LV_OPA_70);
            draw_vspan(dc, x0 + x, yt, yt + 2.0f, c_use, LV_OPA_COVER);      /* a brighter edge */
        }
        if (s->has_prod) {
            float p = col_value(s->prod, s->n, p0, p1);
            if (!isnan(p) && p > 0) draw_vspan(dc, x0 + x, zero, YOF(-p), c_prod, LV_OPA_80);
        }
    }

    /* hours along the bottom: every 2, 3, 4 or 6 hours, the smallest step
     * whose labels do not touch ("22:00" is the widest) */
    static const int STEPS[] = { 2, 3, 4, 6 };
    int every = 6;
    /* 1.5 label widths: the first and last label are pushed inward at the
     * edge, so on that side the whole label sits between two hour marks */
    int need = text_w(fL, "22:00") * 3 / 2 + SX(12);
    float hours = span_s / 3600.0f;
    for (int k = 0; k < 4; k++)
        if ((float)STEPS[k] / hours * (float)W >= (float)need) { every = STEPS[k]; break; }
    /* the window need not start at midnight (Uren: the last 24 hours): a
     * label at every local full hour divisible by the step, skipped where it
     * would touch the one before (the edges push labels inward) */
    int last_r = -10000;
    for (long t = (s->t0 + 3599) / 3600 * 3600; t <= s->t0 + (long)span_s; t += 3600) {
        time_t tt = (time_t)t;
        struct tm tm;
        localtime_r(&tt, &tm);
        if (tm.tm_min != 0 || tm.tm_hour % every) continue;   /* half-hour time zones: no labels */
        int x = x0 + (int)((float)(t - s->t0) / span_s * (float)W);
        snprintf(buf, sizeof buf, "%d:00", tm.tm_hour);
        int tw = text_w(fL, buf);
        int tx = x - tw / 2;
        if (tx < x0) tx = x0;
        if (tx + tw > a.x2) tx = a.x2 - tw;
        if (tx < last_r + SX(8)) continue;
        draw_text(dc, fL, c_txt, tx, y1 + SY(4), buf);
        last_r = tx + tw;
    }

    /* the tapped moment with the sun: "13:45  huis 640 W, zon 2,9 kW" and what went to or came from the grid */
    if (s->has_sun && s->sel >= 0 && s->sel < s->n && !isnan(s->use[s->sel])) {
        float u = s->use[s->sel], v = isnan(s->sun[s->sel]) ? 0 : s->sun[s->sel], net = u - v;
        int x = x0 + (int)(((float)s->sel + 0.5f) / (float)s->n * (float)W);
        lv_draw_line_dsc_t ld; lv_draw_line_dsc_init(&ld);
        ld.color = lv_color_hex(THEME_TEXT_HI); ld.width = 1; ld.opa = LV_OPA_70;
        lv_point_t q1 = { (lv_coord_t)x, (lv_coord_t)y0 }, q2 = { (lv_coord_t)x, (lv_coord_t)y1 };
        lv_draw_line(dc, &ld, &q1, &q2);
        time_t ts = (time_t)(s->t0 + (long)s->sel * s->step_s);
        struct tm tm;
        localtime_r(&ts, &tm);
        char vu[24], vs[24], vn[24], l1[64], l2[64];
        fmt_kw(vu, sizeof vu, u); fmt_kw(vs, sizeof vs, v); fmt_kw(vn, sizeof vn, fabsf(net));
        snprintf(l1, sizeof l1, tr("%d:%02d  huis %s, zon %s", "%d:%02d  home %s, sun %s"), tm.tm_hour, tm.tm_min, vu, vs);
        snprintf(l2, sizeof l2, net < 0 ? tr("%s terug naar het net", "%s back to the grid") : tr("%s van het net", "%s from the grid"), vn);
        const lv_font_t * fT = SF(16);
        int w1 = text_w(fT, l1), w2 = text_w(fL, l2), tw = w1 > w2 ? w1 : w2, th = lv_font_get_line_height(fT);
        int bx = x < x0 + W / 2 ? x + SX(12) : x - tw - SX(28);       /* beside the line: the moment itself stays in sight */
        if (bx < x0) bx = x0;
        lv_draw_rect_dsc_t rd; lv_draw_rect_dsc_init(&rd);
        rd.bg_color = lv_color_hex(THEME_CARD_BG); rd.bg_opa = LV_OPA_COVER; rd.radius = 6;
        rd.border_color = lv_color_hex(THEME_TEXT_DIM); rd.border_width = 1;
        lv_area_t ba = { (lv_coord_t)bx, (lv_coord_t)y0, (lv_coord_t)(bx + tw + SX(16)), (lv_coord_t)(y0 + th + lh + SY(8)) };
        lv_draw_rect(dc, &rd, &ba);
        draw_text(dc, fT, lv_color_hex(THEME_TEXT_HI), bx + SX(8), y0 + SY(4), l1);
        draw_text(dc, fL, lv_color_hex(THEME_TEXT_DIM), bx + SX(8), y0 + SY(4) + th, l2);
    }
    /* the tapped moment: a line, and "17:45  4,6 kW" in a box at the top */
    if (!s->has_sun && s->sel >= 0 && s->sel < s->n) {
        float v = s->use[s->sel];
        int exp = 0;
        if ((isnan(v) || v <= 0) && s->has_prod && !isnan(s->prod[s->sel]) && s->prod[s->sel] > 0) {
            v = s->prod[s->sel];
            exp = 1;
        }
        if (!isnan(v)) {
            int x = x0 + (int)(((float)s->sel + 0.5f) / (float)s->n * (float)W);
            lv_draw_line_dsc_t ld; lv_draw_line_dsc_init(&ld);
            ld.color = lv_color_hex(0xffffff); ld.width = 1; ld.opa = LV_OPA_70;
            lv_point_t q1 = { (lv_coord_t)x, (lv_coord_t)y0 }, q2 = { (lv_coord_t)x, (lv_coord_t)y1 };
            lv_draw_line(dc, &ld, &q1, &q2);
            time_t ts = (time_t)(s->t0 + (long)s->sel * s->step_s);
            struct tm tm;
            localtime_r(&ts, &tm);
            char val[24], txt[48];
            fmt_kw(val, sizeof val, v);
            snprintf(txt, sizeof txt, "%d:%02d  %s%s", tm.tm_hour, tm.tm_min, val,
                     exp ? tr(" terug", " export") : "");
            const lv_font_t * fT = SF(16);
            int tw = text_w(fT, txt), th = lv_font_get_line_height(fT);
            int bx = x - tw / 2 - SX(8);
            if (bx < x0) bx = x0;
            if (bx + tw + SX(16) > x1) bx = x1 - tw - SX(16);
            lv_draw_rect_dsc_t rd; lv_draw_rect_dsc_init(&rd);
            rd.bg_color = lv_color_hex(0x0e1a2a); rd.bg_opa = LV_OPA_COVER; rd.radius = 6;
            rd.border_color = exp ? c_prod : c_use; rd.border_width = 2;
            lv_area_t ba = { (lv_coord_t)bx, (lv_coord_t)y0, (lv_coord_t)(bx + tw + SX(16)), (lv_coord_t)(y0 + th + SY(8)) };
            lv_draw_rect(dc, &rd, &ba);
            draw_text(dc, fT, lv_color_hex(0xffffff), bx + SX(8), y0 + SY(4), txt);
        }
    }
    #undef YOF
}

/* A tap: the sample under the finger is shown (again: hidden). */
static void sc_click(lv_event_t * e) {
    lv_obj_t * obj = lv_event_get_target(e);
    sc_t * s = lv_obj_get_user_data(obj);
    lv_indev_t * in = lv_indev_get_act();
    if (!s || !in || s->pw <= 0 || s->n <= 0) return;
    lv_point_t p;
    lv_indev_get_point(in, &p);
    int slot = (int)((float)(p.x - s->px0) / (float)s->pw * (float)s->n);
    if (slot < 0 || slot >= s->n || slot == s->sel) slot = -1;
    s->sel = slot;
    lv_obj_invalidate(obj);
}

static void sc_delete(lv_event_t * e) {
    sc_t * s = lv_obj_get_user_data(lv_event_get_target(e));
    free(s);
}

lv_obj_t * sc_create(lv_obj_t * parent, int w, int h) {
    lv_obj_t * o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, w, h);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    sc_t * s = calloc(1, sizeof *s);
    if (s) { s->c_use = 0xaa77ff; s->c_prod = 0xeeaa22; s->sel = -1; }
    lv_obj_set_user_data(o, s);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(o, sc_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(o, sc_click, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(o, sc_delete, LV_EVENT_DELETE, NULL);
    return o;
}

void sc_set(lv_obj_t * obj, const float * use, const float * prod, int n, int step_s, long t0, long now) {
    sc_t * s = lv_obj_get_user_data(obj);
    if (!s) return;
    if (n > SC_MAX_POINTS) n = SC_MAX_POINTS;
    s->n = n; s->step_s = step_s; s->t0 = t0; s->now = now;
    s->has_prod = 0;
    s->has_sun = 0;
    s->sel = -1;
    for (int i = 0; i < n; i++) {
        s->use[i] = use ? use[i] : NAN;
        s->prod[i] = prod ? prod[i] : NAN;
        if (prod && !isnan(prod[i]) && prod[i] > 0) s->has_prod = 1;
    }
    lv_obj_invalidate(obj);
}

void sc_set_sun(lv_obj_t * obj, const float * sun) {
    sc_t * s = lv_obj_get_user_data(obj);
    if (!s) return;
    for (int i = 0; i < s->n; i++) s->sun[i] = sun ? sun[i] : NAN;
    s->has_sun = sun != NULL;
    lv_obj_invalidate(obj);
}

void sc_select(lv_obj_t * obj, int i) {
    sc_t * s = lv_obj_get_user_data(obj);
    if (!s) return;
    s->sel = i;
    lv_obj_invalidate(obj);
}

void sc_set_colours(lv_obj_t * obj, uint32_t use_rgb, uint32_t prod_rgb) {
    sc_t * s = lv_obj_get_user_data(obj);
    if (!s) return;
    s->c_use = use_rgb; s->c_prod = prod_rgb;
    lv_obj_invalidate(obj);
}
