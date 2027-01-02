/* month_report: the web pages /maand and /jaar, see month_report.h. */
#include "month_report.h"
#include "daytemp.h"
#include "degday.h"
#include "energy_prices.h"
#include "hist.h"
#include "i18n.h"
#include "nightuse.h"
#include "settings.h"
#include "stats_night.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define DAY       86400L
#define MAX_DAILY 1400                  /* daily readings of one meter: gas goes back to the summer two years ago */
#define MAX_STEP  4000000.0             /* Wh or litres between two readings: more is a glitch, as in Statistieken */
#define WAIT_MS   5000                  /* for prices and temperatures; after that the page comes and asks again */
#define MAX_AGAIN 12
#define YEAR_AGAIN 40                   /* two years of prices take longer, the first time */

enum { U_GAS, U_IN, U_OUT, U_SUN, U_WATER, U_N };
enum { M_THIS, M_BEFORE, M_YEAR, M_N };                 /* the month, the month before, the same month a year before */

typedef struct {
    int    year, month;                 /* 1..12 */
    int    first, days, cnt;            /* day number of the 1st; days in the month; days that count */
    double use[U_N][31];                /* per day, kWh or m3; NaN = not known */
    int    have[U_N];                   /* days with a value */
    double sum[U_N];
    double house;                       /* bought + made - delivered, kWh; NaN = not known */
    int    part;                        /* a year of which house and own are known for some months only */
    double own;                         /* made - delivered: solar power used in the house itself, kWh; NaN = not known */
    double eur[2];                      /* [EP_ELEC], [EP_GAS]; NaN = not known */
    dd_sum_t dd;                        /* gas and degree days, over the same days */
    double fig;                         /* m3 per degree day without hot water; NaN = none */
    long   gd;                          /* degree days x 100 of all days that count; -1 = a temperature is missing */
    double temp;                        /* average outdoor temperature; NaN = not known */
    int    night, night_month;          /* W, NU_NONE = not known; a year: of this month */
} mon_t;

typedef struct { char * s; size_t n, cap; int bad; } sb_t;

static void put(sb_t * b, const char * fmt, ...) __attribute__((format(printf, 2, 3)));
static void put(sb_t * b, const char * fmt, ...) {
    if (b->bad) return;
    for (;;) {
        va_list ap;
        va_start(ap, fmt);
        int k = vsnprintf(b->s ? b->s + b->n : NULL, b->cap - b->n, fmt, ap);
        va_end(ap);
        if (k < 0) { b->bad = 1; return; }
        if (b->n + (size_t)k + 1 <= b->cap) { b->n += (size_t)k; return; }
        size_t cap = (b->cap ? b->cap * 2 : 32768) + (size_t)k;
        char * s = realloc(b->s, cap);
        if (!s) { b->bad = 1; return; }
        b->s = s;
        b->cap = cap;
    }
}
static void put_esc(sb_t * b, const char * t) {
    for (; *t; t++) {
        if (*t == '<') put(b, "&lt;");
        else if (*t == '>') put(b, "&gt;");
        else if (*t == '&') put(b, "&amp;");
        else if (*t == '"') put(b, "&quot;");
        else put(b, "%c", *t);
    }
}

/* ---- numbers as text ---- */
typedef struct { char s[32]; } txt_t;
static txt_t num(double v, int dec) {
    txt_t t;
    if (isnan(v)) { snprintf(t.s, sizeof t.s, "&ndash;"); return t; }
    double half = dec == 0 ? 0.5 : dec == 1 ? 0.05 : dec == 2 ? 0.005 : 0.0005;
    if (v < 0 && v > -half) v = 0;                              /* no "-0" */
    char raw[32];
    snprintf(raw, sizeof raw, "%.*f", dec, v);
    int nl = settings.language != LANG_EN;
    const char * p = raw;
    size_t o = 0;
    if (*p == '-') t.s[o++] = *p++;
    size_t whole = strcspn(p, ".");
    for (size_t i = 0; p[i] && o < sizeof t.s - 2; i++) {
        if (i < whole && i > 0 && whole > 3 && (whole - i) % 3 == 0) t.s[o++] = nl ? '.' : ',';
        t.s[o++] = p[i] == '.' ? (nl ? ',' : '.') : p[i];
    }
    t.s[o] = 0;
    return t;
}
static int pct_part(double part, double all) { return all > 0 ? (int)floor(part / all * 100.0 + 0.5) : 0; }
static int pct_of(double now, double then) { return (int)floor((now - then) / then * 100.0 + 0.5); }

/* ---- readings ---- */
/* Daily readings of one meter from day d0 up to and including the one at 00:00 UTC of day d1. */
static int read_daily(const char * series, int d0, int d1, hist_pt_t * r, int max, int * err) {
    int n = hist_read(series, "10yrdays", (d0 - 1) * DAY, d1 * DAY, max, r, HIST_SLOW);
    if (n == HIST_EUNREACH) *err = 1;
    return n > 0 ? n : 0;
}
/* Water has hours only: the reading at 00:00 UTC of each day is what the daily archive of the others holds. */
static int read_daily_water(int d0, int d1, hist_pt_t * r, int max, int * err) {
    int cap = (d1 - d0 + 2) * 24 + 8, k = 0;
    hist_pt_t * h = malloc((size_t)cap * sizeof *h);
    if (!h) return 0;
    int n = hist_read("water_quantity", "10yrhours", d0 * DAY - 3600, d1 * DAY, cap, h, HIST_SLOW);
    if (n == HIST_EUNREACH) *err = 1;
    for (int i = 0; i < n && k < max; i++) if (h[i].ts % DAY == 0) r[k++] = h[i];
    free(h);
    return k;
}
/* Adds the use between the readings to the days of the month. A stretch without readings is spread over its days; a drop
 * (a new meter) and a jump that cannot be true count as nothing. */
static void add_days(const hist_pt_t * r, int n, mon_t * m, double * day) {
    double prev = NAN;
    int dp = 0;
    for (int i = 0; i < n; i++) {
        double v = r[i].v;
        if (isnan(v) || v < -1e10 || v > 1e10) continue;
        int d = (int)(r[i].ts / DAY);
        if (!isnan(prev) && d > dp && v >= prev && v - prev <= MAX_STEP) {
            double each = (v - prev) / 1000.0 / (d - dp);
            for (int k = dp; k < d; k++) {
                int x = k - m->first;
                if (x < 0 || x >= m->cnt) continue;
                day[x] = isnan(day[x]) ? each : day[x] + each;
            }
        }
        prev = v;
        dp = d;
    }
}
static void balance(mon_t * m) {
    /* what the house used itself: only when all three are known for the whole period */
    int all = m->have[U_IN] == m->cnt && m->have[U_SUN] == m->cnt && m->have[U_OUT] == m->cnt && m->cnt > 0;
    m->house = all && m->sum[U_SUN] > 0 ? m->sum[U_IN] + m->sum[U_SUN] - m->sum[U_OUT] : NAN;
    if (m->house < 0) m->house = NAN;
    /* The delivered counter only runs while there is power left over, so this is right whatever the hours of the use.
     * Nothing delivered at all in a month: more likely a meter that does not tell than a house that used everything.
     * A little more delivered than made: two meters that differ slightly, so 0; much more: not all panels are measured. */
    m->own = !isnan(m->house) && m->sum[U_OUT] > 0 && m->sum[U_OUT] <= m->sum[U_SUN] * 1.02 ? m->sum[U_SUN] - m->sum[U_OUT] : NAN;
    if (m->own < 0) m->own = 0;
}
static void total(mon_t * m) {
    for (int u = 0; u < U_N; u++) {
        m->have[u] = 0;
        m->sum[u] = 0;
        for (int k = 0; k < m->cnt; k++) if (!isnan(m->use[u][k])) { m->sum[u] += m->use[u][k]; m->have[u]++; }
        if (!m->have[u]) m->sum[u] = NAN;
    }
    balance(m);
}
/* Enough of the days there to compare two months? */
static int whole(const mon_t * m, int u) { return m->cnt > 0 && m->have[u] * 100 >= m->cnt * 95; }

static double reading_at(const hist_pt_t * r, int n, int day) {
    for (int i = 0; i < n; i++) if (r[i].ts == day * DAY) return r[i].v / 1000.0;
    return NAN;
}

/* ---- the months ---- */
static void month_set(mon_t * m, int year, int month) {
    memset(m, 0, sizeof *m);
    while (month < 1)  { month += 12; year--; }
    m->year = year;
    m->month = month;
    m->first = dd_day(year, month, 1);
    m->days = dd_day(month == 12 ? year + 1 : year, month == 12 ? 1 : month + 1, 1) - m->first;
    m->cnt = m->days;
    for (int u = 0; u < U_N; u++) for (int k = 0; k < 31; k++) m->use[u][k] = NAN;
    m->eur[0] = m->eur[1] = m->fig = m->temp = m->house = m->own = NAN;
    m->gd = -1;
    m->night = NU_NONE;
}

/* ---- euros ---- */
/* 0 = the costs are known, 1 = prices are still coming. A day of a dynamic contract has its own price, weighted by the hours
 * in which the gas or electricity was used (energy_prices.h); else the rate that is filled in now. */
static int cost(mon_t * m, int com) {
    int u = com == EP_GAS ? U_GAS : U_IN;
    if (!m->have[u]) return 0;
    if (!ep_dynamic(com)) {
        double rate = com == EP_GAS ? settings.rate_gas_m3 : settings.rate_elec_kwh;
        if (rate > 0) m->eur[com] = m->sum[u] * rate;
        return 0;
    }
    double eur = 0, mk;
    int rough = 0;
    for (int k = 0; k < m->cnt; k++) {
        if (isnan(m->use[u][k])) continue;
        int got = ep_day_market(com == EP_GAS ? EP_K_GAS : EP_K_ELEC, m->first + k, &mk);
        if (!got) return 1;
        if (got == 2) rough = 1;                                /* the day's average, not weighted (yet) */
        eur += m->use[u][k] * ep_allin(com, mk);
    }
    m->eur[com] = eur;
    return rough;
}
/* `run` months in a row are asked for at once: 1 for single months, 12 for a year. */
static int costs(mon_t * m, int n, int run) {
    if (!ep_dynamic_any()) { for (int k = 0; k < n; k++) { cost(&m[k], EP_ELEC); cost(&m[k], EP_GAS); } return 0; }
    for (int com = 0; com < 2; com++) for (int k = 0; k < n && ep_dynamic(com); k += run) {
        int a = k, b = k + run - 1, u = com == EP_GAS ? U_GAS : U_IN;
        while (a <= b && !m[a].have[u]) a++;
        while (b > a && !m[b].have[u]) b--;
        if (a > b) continue;
        if (com == EP_GAS) ep_request_days(EP_K_GAS, "gas_quantity", NULL, m[a].first, m[b].first + m[b].cnt - 1);
        else ep_request_days(EP_K_ELEC, "elec_quantity_nt", "elec_quantity_lt", m[a].first, m[b].first + m[b].cnt - 1);
    }
    for (int ms = 0; ; ms += 100) {
        int wait = 0;
        for (int k = 0; k < n; k++) wait += cost(&m[k], EP_ELEC) + cost(&m[k], EP_GAS);
        /* nothing left to fetch: what is still rough stays so (a day without hourly readings) */
        if (!wait || ms >= WAIT_MS || (ms >= 300 && !ep_busy())) return wait && ep_busy();
        usleep(100 * 1000);
    }
}

/* ---- the weather ---- */
static void weather(mon_t * m, const dd_temps_t * t, const hist_pt_t * gas, int ngas) {
    long gd = 0, sum = 0;
    int n = 0;
    for (int k = 0; k < m->cnt; k++) {
        int i = m->first + k - t->first;
        if (i < 0 || i >= t->n || t->t[i] == DD_NO_TEMP) continue;
        gd += dd_weighted(t->t[i], m->month);
        sum += t->t[i];
        n++;
    }
    if (!n || n < m->cnt) return;
    m->gd = gd;
    m->temp = sum / 10.0 / n;
    if (!whole(m, U_GAS)) return;
    dd_sum(gas, ngas, t, m->first, m->first + m->cnt, &m->dd);
    /* the summer before it says what hot water and cooking take */
    m->fig = dd_figure(&m->dd, dd_baseload(gas, ngas, m->month >= 9 ? m->year : m->year - 1));
}

/* ---- the page ---- */
static const char * const COL_GAS = "#c2570c", * const COL_IN = "#6d4bc4", * const COL_SUN = "#d08700", * const COL_TEMP = "#2a78d6";

static const char * month_name(int month) { return i18n_month_long(month - 1); }

/* A round number just above v, for the axis; half of it is one too. */
static double nice_top(double v) {
    if (v <= 0) return 1;
    double p = pow(10, floor(log10(v)));
    static const double s[] = { 1, 2, 3, 4, 5, 6, 8, 10 };
    for (unsigned i = 0; i < sizeof s / sizeof s[0]; i++) if (s[i] * p >= v) return s[i] * p;
    return 10 * p;
}
#define CW 720                          /* the width of a chart; CL is left of it for the axis */
#define CL 40
static double day_x(const mon_t * m, int k) { return CL + (CW - CL - 4) * (k + 0.5) / m->days; }
static void axis_days(sb_t * b, const mon_t * m, int y) {
    for (int k = 0; k < m->days; k++)
        if (k == 0 || (k + 1) % 5 == 0) put(b, "<text x=\"%.1f\" y=\"%d\" class=\"ax\" text-anchor=\"middle\">%d</text>", day_x(m, k), y, k + 1);
}
/* Bars per day: a, and next to it c when it is not NULL. */
static void chart_bars(sb_t * b, const mon_t * m, const double * a, const char * ca, const char * na,
                       const double * c, const char * cc, const char * nc, const char * unit, int h) {
    double top = 0;
    for (int k = 0; k < m->cnt; k++) {
        if (a[k] > top) top = a[k];
        if (c && c[k] > top) top = c[k];
    }
    top = nice_top(top);
    int dec = top / 2 != floor(top / 2) ? 1 : 0;
    put(b, "<svg viewBox=\"0 0 %d %d\" role=\"img\">", CW, h + 24);
    for (int g = 0; g <= 2; g++) {
        double y = 6 + h * (1 - g / 2.0);
        put(b, "<line x1=\"%d\" x2=\"%d\" y1=\"%.1f\" y2=\"%.1f\" class=\"gr\"/><text x=\"%d\" y=\"%.1f\" class=\"ax\" text-anchor=\"end\">%s</text>",
            CL, CW, y, y, CL - 6, y + 4, num(top * g / 2, dec).s);
    }
    double slot = (double)(CW - CL - 4) / m->days, w = c ? slot * 0.36 : slot * 0.66;
    for (int s = 0; s < (c ? 2 : 1); s++) {
        const double * v = s ? c : a;
        for (int k = 0; k < m->cnt; k++) {
            if (isnan(v[k]) || v[k] <= 0) continue;
            double bh = h * v[k] / top, x = day_x(m, k) - (c ? w + 1 : w / 2) + s * (w + 2);
            put(b, "<rect x=\"%.1f\" y=\"%.1f\" width=\"%.1f\" height=\"%.1f\" rx=\"1.5\" fill=\"%s\"><title>%d %s: %s %s %s</title></rect>",
                x, 6 + h - bh, w, bh, s ? cc : ca, k + 1, month_name(m->month), s ? nc : na, num(v[k], 1).s, unit);
        }
    }
    axis_days(b, m, h + 21);
    put(b, "</svg>");
}
static void chart_temp(sb_t * b, const mon_t * m, const dd_temps_t * t, int h) {
    int lo = 1000, hi = -1000;
    for (int k = 0; k < m->cnt; k++) {
        int v = t->t[m->first + k - t->first];
        if (v < lo) lo = v;
        if (v > hi) hi = v;
    }
    /* a line every 5 degrees, every 10 when it differs more; so 0 is one of them, and it is darker */
    int step = 50;
    if (floor(hi / 50.0) - floor(lo / 50.0) >= 3) step = 100;
    lo = (int)floor(lo / (double)step) * step;
    hi = -(int)floor(-hi / (double)step) * step;
    if (hi == lo) hi += step;
    put(b, "<svg viewBox=\"0 0 %d %d\" role=\"img\">", CW, h + 12);
    for (int g = lo; g <= hi; g += step) {
        double y = 6 + h * (double)(hi - g) / (hi - lo);
        put(b, "<line x1=\"%d\" x2=\"%d\" y1=\"%.1f\" y2=\"%.1f\" class=\"%s\"/><text x=\"%d\" y=\"%.1f\" class=\"ax\" text-anchor=\"end\">%d&deg;</text>",
            CL, CW, y, y, g ? "gr" : "gr ze", CL - 6, y + 4, g / 10);
    }
    put(b, "<polyline fill=\"none\" stroke=\"%s\" stroke-width=\"2\" stroke-linejoin=\"round\" points=\"", COL_TEMP);
    for (int k = 0; k < m->cnt; k++)
        put(b, "%.1f,%.1f ", day_x(m, k), 6 + h * (double)(hi - t->t[m->first + k - t->first]) / (hi - lo));
    put(b, "\"/>");
    double slot = (double)(CW - CL - 4) / m->days;              /* point at a day: its temperature */
    for (int k = 0; k < m->cnt; k++)
        put(b, "<rect x=\"%.1f\" y=\"0\" width=\"%.1f\" height=\"%d\" fill=\"transparent\"><title>%d %s: %s&deg;</title></rect>",
            day_x(m, k) - slot / 2, slot, h + 12, k + 1, month_name(m->month), num(t->t[m->first + k - t->first] / 10.0, 1).s);
    put(b, "</svg>");
}

/* One line of the table: this month, the month before and the difference, last year and the difference. A year has n = 2. */
static void row(sb_t * b, const char * name, const char * unit, const double * v, const int * ok, int n, int dec, int bold) {
    if (isnan(v[M_THIS])) return;
    int eur = !strcmp(unit, "&euro;");
    put(b, "<tr%s><td>%s</td>", bold ? " class=\"b\"" : "", name);
    for (int k = 0; k < n; k++) {
        if (isnan(v[k])) put(b, "<td>&ndash;</td>");
        else if (eur) put(b, "<td>&euro;&nbsp;%s</td>", num(v[k], dec).s);
        else put(b, "<td>%s&nbsp;%s%s</td>", num(v[k], dec).s, unit, ok[k] ? "" : "&nbsp;*");
        if (k == M_THIS) continue;
        if (!isnan(v[k]) && ok[M_THIS] && ok[k] && v[k] > 0) {
            int p = pct_of(v[M_THIS], v[k]);
            if (p > 999) put(b, "<td class=\"p\"></td>");
            else put(b, "<td class=\"p\">%s%d%%</td>", p > 0 ? "+" : p < 0 ? "&minus;" : "", abs(p));
        } else put(b, "<td class=\"p\"></td>");
    }
    put(b, "</tr>");
}
static void row_use(sb_t * b, const mon_t * m, int n, int u, const char * name, const char * unit, int * star) {
    double v[M_N];
    int ok[M_N];
    for (int k = 0; k < n; k++) {
        v[k] = m[k].sum[u];
        ok[k] = whole(&m[k], u);
        if (!isnan(v[k]) && !ok[k] && !isnan(m[M_THIS].sum[u])) *star = 1;
    }
    row(b, name, unit, v, ok, n, u == U_WATER ? 1 : 0, 0);
}
static void row_eur(sb_t * b, const mon_t * m, int n, int what, const char * name) {       /* EP_ELEC, EP_GAS, 2 = together */
    double v[M_N];
    int ok[M_N];
    for (int k = 0; k < n; k++) {
        v[k] = what < 2 ? m[k].eur[what] : m[k].eur[0] + m[k].eur[1];
        ok[k] = (what == EP_GAS || whole(&m[k], U_IN)) && (what == EP_ELEC || whole(&m[k], U_GAS));
    }
    row(b, name, "&euro;", v, ok, n, 0, what == 2);
}

/* The day with the most and the least of it. */
static void extremes(sb_t * b, const mon_t * m, int u, const char * name, const char * unit) {
    int hi = -1, lo = -1;
    for (int k = 0; k < m->cnt; k++) {
        double v = m->use[u][k];
        if (isnan(v)) continue;
        if (hi < 0 || v > m->use[u][hi]) hi = k;
        if (lo < 0 || v < m->use[u][lo]) lo = k;
    }
    if (m->have[u] < 7 || hi == lo) return;
    put(b, "<tr><td>%s</td><td>%s <b>%d %s</b> (%s&nbsp;%s), %s <b>%d %s</b> (%s&nbsp;%s)</td></tr>", name,
        tr("meest op", "most on"), hi + 1, month_name(m->month), num(m->use[u][hi], 1).s, unit,
        tr("minst op", "least on"), lo + 1, month_name(m->month), num(m->use[u][lo], 1).s, unit);
}

/* The standby use went up: how much, and what that costs in a year. Next to last year, else next to the month before.
 * "Up" is what the slow check of nightuse.h calls it: more than 10 % and 25 W; not in the first two weeks of a month. */
static void standby_rise(sb_t * b, const mon_t * m) {
    const mon_t * a = &m[M_THIS];
    if (a->cnt < 14) return;
    for (int k = 0; k < 2; k++) {
        const mon_t * r = k ? &m[M_BEFORE] : &m[M_YEAR];
        int d = a->night - r->night;
        if (r->night <= 0 || d < 25 || d * 10 <= r->night) continue;
        put(b, "<br>");
        if (k) put(b, tr("Dat is <b>%d W meer</b> dan in %s", "That is <b>%d W more</b> than in %s"), d, month_name(r->month));
        else   put(b, tr("Dat is <b>%d W meer</b> dan vorig jaar", "That is <b>%d W more</b> than last year"), d);
        if (!isnan(a->eur[EP_ELEC]) && a->sum[U_IN] > 0) {
            double y = d * 24 * 365.25 / 1000 * a->eur[EP_ELEC] / a->sum[U_IN];
            put(b, tr(". Blijft dat zo, dan kost het ongeveer <b>&euro;&nbsp;%s per jaar</b>", ". If it stays, it costs about <b>&euro;&nbsp;%s a year</b>"),
                num(floor(y / 5 + 0.5) * 5, 0).s);
        }
        put(b, ".");
        return;
    }
}

/* From this difference on the gas per degree day is told as more or less. Finer than the 10 % of Statistieken
 * (DD_SAME_PCT): a whole month says more than a week. */
#define GAS_TELL_PCT 5
static void in_short(sb_t * b, const mon_t * m) {
    const mon_t * a = &m[M_THIS], * y = &m[M_YEAR];
    put(b, "<div class=\"short\">");
    size_t start = b->n;
    if (!isnan(a->temp) && !isnan(y->temp)) {
        double d = a->temp - y->temp;                           /* degrees: "39% colder" says little in September */
        if (fabs(d) < 0.5) put(b, "<p>%s</p>", tr("Het was buiten ongeveer even warm als vorig jaar.", "It was about as warm outside as last year."));
        else put(b, tr("<p>Het was buiten gemiddeld <b>%s&deg; %s</b> dan vorig jaar.</p>", "<p>It was <b>%s&deg; %s</b> outside on average than last year.</p>"),
                 num(fabs(d), 1).s, d < 0 ? tr("kouder", "colder") : tr("warmer", "warmer"));
    }
    if (!isnan(a->fig) && !isnan(y->fig) && y->fig > 0) {
        int p = pct_of(a->fig, y->fig);
        if (abs(p) < GAS_TELL_PCT)
            put(b, "<p>%s</p>", tr("Rekening houdend met het weer gebruikte je <b>ongeveer evenveel gas</b>.",
                                   "Allowing for the weather you used <b>about the same amount of gas</b>."));
        else
            put(b, tr("<p>Rekening houdend met het weer gebruikte je <b>%d%% %s gas</b>.</p>",
                      "<p>Allowing for the weather you used <b>%d%% %s gas</b>.</p>"), abs(p), p < 0 ? tr("minder", "less") : tr("meer", "more"));
    } else if (whole(a, U_GAS) && whole(y, U_GAS) && y->sum[U_GAS] > 0) {
        int p = pct_of(a->sum[U_GAS], y->sum[U_GAS]);
        if (p) put(b, tr("<p>Je gebruikte <b>%d%% %s gas</b> dan vorig jaar.</p>", "<p>You used <b>%d%% %s gas</b> than last year.</p>"),
                   abs(p), p < 0 ? tr("minder", "less") : tr("meer", "more"));
    }
    /* electricity: what the house used where that is known, else what was bought */
    double e = a->house, ey = y->house;
    int own = !isnan(e) && !isnan(ey);
    if (!own) { e = whole(a, U_IN) ? a->sum[U_IN] : NAN; ey = whole(y, U_IN) ? y->sum[U_IN] : NAN; }
    if (!isnan(e) && !isnan(ey) && ey > 0) {
        int p = pct_of(e, ey);
        const char * what = own || isnan(a->sum[U_SUN]) ? tr("stroom", "electricity") : tr("stroom van het net", "electricity from the grid");
        if (abs(p) < 3) put(b, tr("<p>Je gebruikte <b>ongeveer evenveel %s</b> als vorig jaar.</p>", "<p>You used <b>about as much %s</b> as last year.</p>"), what);
        else put(b, tr("<p>Je gebruikte <b>%d%% %s %s</b> dan vorig jaar.</p>", "<p>You used <b>%d%% %s %s</b> than last year.</p>"),
                 abs(p), p < 0 ? tr("minder", "less") : tr("meer", "more"), what);
    }
    if (b->n == start) put(b, "<p>%s</p>", tr("Er is nog geen vergelijking met vorig jaar: de Toon heeft daar geen meterstanden van.",
                                              "There is no comparison with last year yet: the Toon has no meter readings of it."));
    if (!isnan(a->own)) {                                       /* the panels: how much of it was used at home, and how far that goes */
        put(b, tr("<p>Van je zonnestroom gebruikte je <b>%d%% zelf</b>", "<p>You used <b>%d%% of your solar power yourself</b>"), pct_part(a->own, a->sum[U_SUN]));
        if (!isnan(y->own)) put(b, tr(" (vorig jaar %d%%)", " (last year %d%%)"), pct_part(y->own, y->sum[U_SUN]));
        put(b, tr(". Dat was %d%% van alle stroom in huis.</p>", ". That was %d%% of all electricity in the house.</p>"), pct_part(a->own, a->house));
    }
    put(b, "</div>");
}

static void head(sb_t * b, const char * title, const char * refresh) {
    put(b, "<!DOCTYPE html><html lang=\"%s\"><head><meta charset=\"utf-8\">"
           "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">", tr("nl", "en"));
    if (refresh) put(b, "<meta http-equiv=\"refresh\" content=\"6;url=%s\">", refresh);       /* prices or temperatures are still coming in */
    put(b, "<title>FreeToon - %s</title><style>"
           "body{font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,sans-serif;background:#0f1a2a;color:#1f2937;margin:0;padding:20px;line-height:1.4;font-size:14px}"
           ".bar,.sheet{max-width:760px;margin:0 auto}.bar{display:flex;gap:8px;flex-wrap:wrap;margin-bottom:14px}"
           ".btn{background:#334155;color:#e2e8f0;border:0;padding:9px 16px;border-radius:6px;font-size:14px;font-family:inherit;cursor:pointer;text-decoration:none}"
           ".btn.go{background:#2563eb;color:#fff;margin-left:auto}.off{opacity:.4;pointer-events:none}"
           ".sheet{background:#fff;border-radius:12px;padding:28px 32px;box-sizing:border-box}"
           "h1{font-size:24px;margin:0;color:#0f172a}h2{font-size:15px;margin:18px 0 4px;color:#0f172a}.sub{color:#64748b;margin:2px 0 0;font-size:13px}"
           ".short{background:#eef4fb;border-radius:8px;padding:10px 16px;margin:14px 0 4px;font-size:15px}.short p{margin:3px 0}"
           "table{border-collapse:collapse;width:100%%}td,th{padding:4px 6px;border-bottom:1px solid #e2e8f0;text-align:right;font-weight:400;font-variant-numeric:tabular-nums}"
           "th{color:#64748b;font-size:12.5px;vertical-align:bottom}td:first-child,th:first-child{text-align:left;padding-left:0}td.p{color:#64748b;text-align:left;width:46px;font-size:12.5px}"
           "tr.b td{font-weight:600}.c td a{color:inherit;text-decoration:none}.c th{white-space:normal}.l td{text-align:left}.l td:first-child{color:#64748b;width:150px;vertical-align:top}"
           ".key{color:#475569;font-size:12.5px;margin:0 0 2px}.key i{display:inline-block;width:10px;height:10px;border-radius:2px;margin:0 5px 0 0}.key span{margin-right:16px}"
           "svg{display:block;width:100%%;height:auto}.ax{font-size:11px;fill:#64748b}.gr{stroke:#e2e8f0;stroke-width:1}.gr.ze{stroke:#94a3b8}.note{color:#64748b;font-size:12px;margin:6px 0 0}"
           "@media(max-width:600px){.ax{font-size:20px}body{padding:8px}.sheet{padding:16px 12px}table{font-size:12px}td,th{padding:4px 3px}td.p{width:34px;font-size:11px}.l td:first-child{width:90px}}"
           "@page{size:A4;margin:8mm 13mm}"
           "@media print{body{background:#fff;padding:0;font-size:11.5px;line-height:1.2}.bar{display:none}.sheet{max-width:none;padding:0;border-radius:0}h1{font-size:20px}.short{font-size:12.5px;padding:6px 12px;margin:8px 0 2px}.short p{margin:1px 0}"
           "svg,rect,.short,.key i{-webkit-print-color-adjust:exact;print-color-adjust:exact}h2{font-size:13px;margin:6px 0 1px;break-after:avoid}table,svg{break-inside:avoid}td,th{padding:1px 6px}th,td.p,.note,.key{font-size:10.5px}.note{margin-top:3px}}"
           "</style></head><body>", title);
}

/* The lines of the first table, its end and what is to be said about it. Returns whether there are solar panels. */
static int table_rows(sb_t * b, const mon_t * m, int n, int pending) {
    const mon_t * a = &m[M_THIS];
    int star = 0;
    int sun = !isnan(a->sum[U_SUN]) && a->sum[U_SUN] > 0;
    row_use(b, m, n, U_GAS, "Gas", "m&sup3;", &star);
    row_use(b, m, n, U_IN, sun ? tr("Stroom van het net", "Electricity from the grid") : tr("Stroom", "Electricity"), "kWh", &star);
    if (sun) row_use(b, m, n, U_SUN, tr("Zonnepanelen", "Solar panels"), "kWh", &star);
    if (!isnan(a->own)) {
        double v[M_N];
        int ok[M_N];
        for (int k = 0; k < n; k++) { v[k] = m[k].own; ok[k] = !m[k].part; if (m[k].part && !isnan(v[k])) star = 1; }
        row(b, tr("Zonnestroom zelf gebruikt", "Solar power used yourself"), "kWh", v, ok, n, 0, 0);
    }
    if (a->sum[U_OUT] > 0) row_use(b, m, n, U_OUT, tr("Teruggeleverd", "Delivered back"), "kWh", &star);
    if (!isnan(a->house)) {
        double v[M_N];
        int ok[M_N];
        for (int k = 0; k < n; k++) { v[k] = m[k].house; ok[k] = !m[k].part; }
        row(b, tr("In huis gebruikt", "Used in the house"), "kWh", v, ok, n, 0, 0);
    }
    if (a->sum[U_WATER] > 0) row_use(b, m, n, U_WATER, "Water", "m&sup3;", &star);
    row_eur(b, m, n, EP_ELEC, tr("Kosten stroom", "Cost of electricity"));
    row_eur(b, m, n, EP_GAS, tr("Kosten gas", "Cost of gas"));
    row_eur(b, m, n, 2, tr("Kosten samen", "Cost together"));
    put(b, "</table>");
    int cost_any = !isnan(a->eur[0]) || !isnan(a->eur[1]);
    int de = ep_dynamic(EP_ELEC) && a->have[U_IN], dg = ep_dynamic(EP_GAS) && a->have[U_GAS];
    put(b, "<p class=\"note\">");
    if (star) put(b, "%s ", tr("* Niet van alle dagen is er een meterstand.", "* Not every day has a meter reading."));
    if (pending) put(b, "%s ", tr("De prijzen worden nog opgehaald; de kosten veranderen nog.", "The prices are still being fetched; the costs will change."));
    else if ((de && isnan(a->eur[EP_ELEC])) || (dg && isnan(a->eur[EP_GAS])))
        put(b, "%s ", tr("De prijzen zijn nu niet op te halen: probeer het later nog eens.", "The prices cannot be fetched now: try again later."));
    if (cost_any) {
        if (de || dg)
            put(b, "%s ", de && dg ? tr("Kosten: elke dag met de prijzen van die dag, naar de uren waarin je verbruikte.", "Costs: each day at the prices of that day, by the hours in which you used it.")
                          : de ? tr("Kosten: stroom met de prijzen van elke dag, naar de uren waarin je verbruikte; gas met je tarief van nu.", "Costs: electricity at the prices of each day, by the hours in which you used it; gas at your rate of now.")
                               : tr("Kosten: gas met de prijzen van elke dag; stroom met je tarief van nu.", "Costs: gas at the prices of each day; electricity at your rate of now."));
        else put(b, "%s ", tr("Kosten: alle maanden met de tarieven die nu op je Toon staan.", "Costs: all months at the rates that are on your Toon now."));
        put(b, "%s", tr("Zonder vaste kosten", "Without fixed charges"));
        put(b, "%s", a->sum[U_OUT] > 0 ? tr(" en zonder wat je voor teruglevering krijgt.", " and without what you get for delivering back.") : ".");
    }
    put(b, "</p>");
    return sun;
}

/* A dynamic contract: what it came down to, next to `when`. */
static void paid(sb_t * b, const mon_t * a, const mon_t * c, const char * when) {
    for (int com = 0; com < 2; com++) {                         /* a dynamic contract: what it came down to */
        int u = com == EP_GAS ? U_GAS : U_IN;
        if (!ep_dynamic(com) || isnan(a->eur[com]) || !(a->sum[u] > 0)) continue;
        const char * unit = com == EP_GAS ? "m&sup3;" : "kWh";
        put(b, "<tr><td>%s</td><td>%s <b>&euro;&nbsp;%s</b> per %s", com == EP_GAS ? tr("Gasprijs", "Gas price") : tr("Stroomprijs", "Electricity price"),
            tr("je betaalde gemiddeld", "you paid on average"), num(a->eur[com] / a->sum[u], com == EP_GAS ? 2 : 3).s, unit);
        if (!isnan(c->eur[com]) && c->sum[u] > 0)
            put(b, tr(", in %s &euro;&nbsp;%s", ", in %s &euro;&nbsp;%s"), when,
                num(c->eur[com] / c->sum[u], com == EP_GAS ? 2 : 3).s);
        put(b, "</td></tr>");
    }
}

/* The readings at the start and the end. */
static void meters(sb_t * b, const mon_t * a, const hist_pt_t * const * r, const int * nr, int with_year) {
    static const char * const nl[6] = { "Stroom normaal", "Stroom laag", "Teruglevering normaal", "Teruglevering laag", "Gas", "Water" };
    static const char * const en[6] = { "Electricity normal", "Electricity low", "Delivered normal", "Delivered low", "Gas", "Water" };
    int head = 0, d1 = a->first + a->cnt;
    for (int i = 0; i < 6; i++) {
        double v0 = reading_at(r[i], nr[i], a->first), v1 = reading_at(r[i], nr[i], d1);
        if (isnan(v1) || v1 <= 0 || ((i == 2 || i == 3) && !(a->sum[U_OUT] > 0))) continue;
        if (i == 5) { v0 += settings.water_offset_m3; v1 += settings.water_offset_m3; }
        if (!head++) {
            int y, mo, d;
            dd_date(d1, &y, &mo, &d);
            char y0[8] = "", y1[8] = "";
            if (with_year) { snprintf(y0, sizeof y0, " %d", a->year); snprintf(y1, sizeof y1, " %d", y); }
            put(b, "<h2>%s</h2><table><tr><th></th><th>1 %s%s</th><th>%d %s%s</th><th>%s</th></tr>", tr("Meterstanden", "Meter readings"),
                month_name(a->month), y0, d, month_name(mo), y1, tr("verschil", "difference"));
        }
        const char * unit = i < 4 ? "kWh" : "m&sup3;";
        int dec = i < 4 ? 0 : 1;
        put(b, "<tr><td>%s</td><td>%s</td><td>%s&nbsp;%s</td>", tr(nl[i], en[i]), num(v0, dec).s, num(v1, dec).s, unit);
        if (v1 >= v0) put(b, "<td>%s&nbsp;%s</td></tr>", num(v1 - v0, dec).s, unit);
        else put(b, "<td>&ndash;</td></tr>");                   /* a new meter, or no reading at the start */
    }
    if (head) {
        time_t t0 = a->first * DAY;
        struct tm tm;
        localtime_r(&t0, &tm);
        put(b, tr("</table><p class=\"note\">Standen van %d uur in de nacht, zoals de Toon ze bewaart.</p>",
                  "</table><p class=\"note\">Readings of %d o'clock at night, as the Toon keeps them.</p>"), tm.tm_hour);
    }
}

static void page(sb_t * b, const mon_t * m, const hist_pt_t * const * r, const int * nr, const dd_temps_t * t,
                 const daytemp_t * dt, int pending, int fetching, int again, int unread, int now_y, int now_m) {
    const mon_t * a = &m[M_THIS];
    int running = a->cnt < a->days;
    char title[80], url[60];
    snprintf(title, sizeof title, "%s %s %d", tr("Maandoverzicht", "Monthly report"), month_name(a->month), a->year);
    snprintf(url, sizeof url, "/maand?m=%04d-%02d&amp;w=%d", a->year, a->month, again + 1);
    head(b, title, (pending || fetching) && again < MAX_AGAIN ? url : NULL);

    /* the buttons: not on paper */
    int py = a->month == 1 ? a->year - 1 : a->year, pm = a->month == 1 ? 12 : a->month - 1;
    int ny = a->month == 12 ? a->year + 1 : a->year, nm = a->month == 12 ? 1 : a->month + 1;
    int last = a->year * 12 + a->month >= now_y * 12 + now_m;
    put(b, "<div class=\"bar\"><a class=\"btn\" href=\"/maand?m=%04d-%02d\">&lsaquo; %s</a>"
           "<a class=\"btn%s\" href=\"/maand?m=%04d-%02d\">%s &rsaquo;</a><a class=\"btn\" href=\"/jaar?j=%d\">%s %d</a><a class=\"btn\" href=\"/\">%s</a>"
           "<button class=\"btn go\" onclick=\"window.print()\">%s</button></div>",
        py, pm, month_name(pm), last ? " off" : "", ny, nm, month_name(nm), a->year, tr("Jaar", "Year"), a->year, tr("Naar de Toon", "To the Toon"), tr("Afdrukken", "Print"));

    put(b, "<div class=\"sheet\"><h1>%s %s %d</h1><p class=\"sub\">", tr("Maandoverzicht", "Monthly report"), month_name(a->month), a->year);
    if (running) put(b, tr("Tot en met %d %s, naast evenveel dagen van de andere maanden.", "Up to and including %d %s, next to as many days of the other months."),
                     a->cnt, month_name(a->month));
    else put(b, "%s", tr("Gemaakt door je Toon met FreeToon.", "Made by your Toon with FreeToon."));
    put(b, "</p>");

    int any = 0;
    for (int u = 0; u < U_N; u++) any += a->have[u];
    if (!any) {
        put(b, "<p>%s</p></div></body></html>",
            unread ? tr("De meterstanden zijn nu niet te lezen. Probeer het over een minuut nog eens.", "The meter readings cannot be read now. Try again in a minute.")
            : running && !a->cnt ? tr("De maand is net begonnen: morgen staat hier de eerste dag.", "The month has just begun: the first day is here tomorrow.")
            : tr("Van deze maand heeft de Toon geen meterstanden.", "The Toon has no meter readings of this month."));
        return;
    }

    in_short(b, m);

    /* the table */
    put(b, "<table><tr><th></th><th>%s %d</th><th>%s %d</th><th></th><th>%s %d</th><th></th></tr>",
        month_name(a->month), a->year, month_name(m[M_BEFORE].month), m[M_BEFORE].year, month_name(m[M_YEAR].month), m[M_YEAR].year);
    int sun = table_rows(b, m, M_N, pending);

    /* per day */
    if (a->have[U_GAS] && a->sum[U_GAS] > 0) {
        put(b, "<h2>%s</h2>", tr("Gas per dag (m&sup3;)", "Gas per day (m&sup3;)"));
        chart_bars(b, a, a->use[U_GAS], COL_GAS, "gas", NULL, NULL, NULL, "m&sup3;", 80);
        if (a->gd >= 0) {
            put(b, "<p class=\"key\">%s</p>", tr("Buitentemperatuur, gemiddeld per dag", "Outdoor temperature, average of the day"));
            chart_temp(b, a, t, 60);
        }
    }
    if (a->have[U_IN]) {
        put(b, "<h2>%s</h2>", tr("Stroom per dag (kWh)", "Electricity per day (kWh)"));
        if (sun) put(b, "<p class=\"key\"><span><i style=\"background:%s\"></i>%s</span><span><i style=\"background:%s\"></i>%s</span></p>",
                     COL_IN, tr("van het net", "from the grid"), COL_SUN, tr("zonnepanelen", "solar panels"));
        chart_bars(b, a, a->use[U_IN], COL_IN, sun ? tr("van het net", "from the grid") : tr("stroom", "electricity"),
                   sun ? a->use[U_SUN] : NULL, COL_SUN, tr("zonnepanelen", "solar panels"), "kWh", 80);
    }

    /* what stood out */
    put(b, "<h2>%s</h2><table class=\"l\">", tr("Wat opviel", "What stood out"));
    extremes(b, a, U_GAS, "Gas", "m&sup3;");
    extremes(b, a, U_IN, sun ? tr("Stroom van het net", "From the grid") : tr("Stroom", "Electricity"), "kWh");
    if (sun) extremes(b, a, U_SUN, tr("Zonnepanelen", "Solar panels"), "kWh");
    if (a->night != NU_NONE) {
        put(b, tr("<tr><td>Sluipverbruik</td><td><b>%d W</b> in de nacht", "<tr><td>Standby use</td><td><b>%d W</b> at night"), a->night);
        if (m[M_BEFORE].night > 0) put(b, tr(", in %s %d W", ", in %s %d W"), month_name(m[M_BEFORE].month), m[M_BEFORE].night);
        if (m[M_YEAR].night > 0)   put(b, tr(", vorig jaar %d W", ", last year %d W"), m[M_YEAR].night);
        standby_rise(b, m);
        put(b, "</td></tr>");
    }
    if (!isnan(a->temp)) {
        put(b, tr("<tr><td>Weer</td><td>gemiddeld <b>%s&deg;</b> buiten", "<tr><td>Weather</td><td><b>%s&deg;</b> outside on average"), num(a->temp, 1).s);
        if (!isnan(m[M_YEAR].temp)) put(b, tr(", vorig jaar %s&deg;", ", last year %s&deg;"), num(m[M_YEAR].temp, 1).s);
        put(b, " (KNMI ");
        put_esc(b, dt->name);
        put(b, ")</td></tr>");
    }
    if (!isnan(a->fig)) {
        put(b, tr("<tr><td>Gas per graaddag</td><td><b>%s m&sup3;</b>", "<tr><td>Gas per degree day</td><td><b>%s m&sup3;</b>"), num(a->fig, 2).s);
        if (!isnan(m[M_YEAR].fig)) put(b, tr(", vorig jaar %s m&sup3;", ", last year %s m&sup3;"), num(m[M_YEAR].fig, 2).s);
        put(b, "</td></tr>");
    }
    paid(b, a, &m[M_BEFORE], month_name(m[M_BEFORE].month));
    put(b, "</table>");

    meters(b, a, r, nr, 0);
    put(b, "</div></body></html>");
}

/* ---- the year: twelve months, and twelve of the year before ---- */
enum { Y_THIS, Y_BEFORE, Y_N };
typedef struct { mon_t m[Y_N][12]; mon_t sum[M_N]; } year_t;                /* sum[M_THIS] and sum[M_YEAR]: whole years */
static const char * const PALE_GAS = "#eab795", * const PALE_IN = "#c3b4e6", * const COL_BACK = "#f0cf8a";

/* The months added up. Where the year as a whole does not tell what the house used (panels or a meter since the summer), the
 * months that do are taken together: then there is a * with it. */
static void year_sum(mon_t * y, const mon_t * m, int year) {
    month_set(y, year, 1);
    y->days = dd_day(year + 1, 1, 1) - y->first;
    y->cnt = 0;
    for (int k = 0; k < 12; k++) y->cnt += m[k].cnt;
    for (int u = 0; u < U_N; u++) {
        double v = 0;
        y->have[u] = 0;
        for (int k = 0; k < 12; k++) if (m[k].have[u]) { v += m[k].sum[u]; y->have[u] += m[k].have[u]; }
        y->sum[u] = y->have[u] ? v : NAN;
    }
    balance(y);
    if (!isnan(y->house)) return;
    double house = 0, own = 0, sun = 0;
    for (int k = 0; k < 12; k++) if (!isnan(m[k].own)) { house += m[k].house; own += m[k].own; sun += m[k].sum[U_SUN]; }
    if (!(sun > 0)) return;
    y->house = house;
    y->own = own;
    y->part = 1;
}
static void year_eur(mon_t * y, const mon_t * m) {
    for (int com = 0; com < 2; com++) {
        int u = com == EP_GAS ? U_GAS : U_IN;
        double v = 0;
        for (int k = 0; k < 12; k++) if (m[k].have[u]) v += m[k].eur[com];      /* NaN when one is not known */
        if (y->have[u]) y->eur[com] = v;
    }
}
static void year_weather(mon_t * y, const mon_t * m, const dd_temps_t * t, const hist_pt_t * gas, int ngas) {
    double sum = 0;
    for (int k = 0; k < 12; k++) {
        if (!m[k].cnt) continue;
        if (isnan(m[k].temp)) return;
        sum += m[k].temp * m[k].cnt;
    }
    if (!y->cnt) return;
    y->temp = sum / y->cnt;
    if (!whole(y, U_GAS)) return;
    dd_sum(gas, ngas, t, y->first, y->first + y->cnt, &y->dd);
    y->fig = dd_figure(&y->dd, dd_baseload(gas, ngas, y->year));
}

/* Two bars per month next to each other, or on each other (stack: both are parts of one thing). */
static void chart_months(sb_t * b, const mon_t * a, int ua, const char * ca, const char * na,
                         const mon_t * c, int uc, const char * cc, const char * nc, int stack, const char * unit, int h) {
    enum { OWN = U_N };                                         /* ua: what was used at home itself */
    double v[2][12], top = 0;
    for (int k = 0; k < 12; k++) {
        v[0][k] = ua == OWN ? a[k].own : a[k].sum[ua];
        v[1][k] = c[k].sum[uc];
        for (int s = 0; s < 2; s++) if (isnan(v[s][k])) v[s][k] = 0;
        double hi = stack ? v[0][k] + v[1][k] : v[0][k] > v[1][k] ? v[0][k] : v[1][k];
        if (hi > top) top = hi;
    }
    top = nice_top(top);
    int dec = top / 2 != floor(top / 2) ? 1 : 0;
    put(b, "<p class=\"key\"><span><i style=\"background:%s\"></i>%s</span><span><i style=\"background:%s\"></i>%s</span></p>",
        stack ? ca : cc, stack ? na : nc, stack ? cc : ca, stack ? nc : na);
    put(b, "<svg viewBox=\"0 0 %d %d\" role=\"img\">", CW, h + 24);
    for (int g = 0; g <= 2; g++) {
        double y = 6 + h * (1 - g / 2.0);
        put(b, "<line x1=\"%d\" x2=\"%d\" y1=\"%.1f\" y2=\"%.1f\" class=\"gr\"/><text x=\"%d\" y=\"%.1f\" class=\"ax\" text-anchor=\"end\">%s</text>",
            CL, CW, y, y, CL - 6, y + 4, num(top * g / 2, dec).s);
    }
    double slot = (CW - CL - 4) / 12.0, w = slot * (stack ? 0.5 : 0.34);
    for (int k = 0; k < 12; k++) {
        double mid = CL + slot * (k + 0.5), up = 0;
        for (int s = 0; s < 2; s++) {
            double bh = h * v[s][k] / top;
            /* next to each other: the year before on the left */
            double x = stack ? mid - w / 2 : s ? mid - w - 1 : mid + 1;
            if (bh > 0) put(b, "<rect x=\"%.1f\" y=\"%.1f\" width=\"%.1f\" height=\"%.1f\" rx=\"1.5\" fill=\"%s\"><title>%s: %s %s %s</title></rect>",
                            x, 6 + h - up - bh, w, bh > 1.5 && s && stack && up > 0 ? bh - 1 : bh, s ? cc : ca, month_name(k + 1), s ? nc : na, num(v[s][k], 0).s, unit);
            if (stack) up += bh;
        }
        put(b, "<text x=\"%.1f\" y=\"%d\" class=\"ax\" text-anchor=\"middle\">%s</text>", mid, h + 21, i18n_month_short(k));
    }
    put(b, "</svg>");
}

/* The month with the most and the least of it. */
static void extreme_months(sb_t * b, const mon_t * m, int u, const char * name, const char * unit) {
    int hi = -1, lo = -1, n = 0;
    for (int k = 0; k < 12; k++) {
        if (!whole(&m[k], u) || m[k].cnt < m[k].days) continue;             /* whole months only */
        n++;
        if (hi < 0 || m[k].sum[u] > m[hi].sum[u]) hi = k;
        if (lo < 0 || m[k].sum[u] < m[lo].sum[u]) lo = k;
    }
    if (n < 3 || hi == lo) return;
    put(b, "<tr><td>%s</td><td>%s <b>%s</b> (%s&nbsp;%s), %s <b>%s</b> (%s&nbsp;%s)</td></tr>", name,
        tr("meest in", "most in"), month_name(hi + 1), num(m[hi].sum[u], 0).s, unit, tr("minst in", "least in"), month_name(lo + 1), num(m[lo].sum[u], 0).s, unit);
}

/* All months in a table: only what there is. */
static void month_table(sb_t * b, const mon_t * m, const mon_t * a, int sun) {
    enum { OWN = U_N, EUR, COLS };
    static const int order[] = { U_GAS, U_IN, U_SUN, OWN, U_OUT, U_WATER, EUR };
    const char * const title[COLS] = { [U_GAS] = "Gas", [U_IN] = sun ? tr("Van het net", "From the grid") : tr("Stroom", "Electricity"), [U_SUN] = tr("Zon", "Solar"),
        [OWN] = tr("Zelf gebruikt", "Used yourself"), [U_OUT] = tr("Terug", "Delivered"), [U_WATER] = "Water", [EUR] = tr("Kosten", "Costs") };
    int show[COLS];
    for (int u = 0; u < U_N; u++) show[u] = a->sum[u] > 0;
    show[OWN] = !isnan(a->own);
    show[EUR] = !isnan(a->eur[0]) || !isnan(a->eur[1]);
    put(b, "<h2>%s</h2><table class=\"c\"><tr><th></th>", tr("Per maand", "Per month"));
    for (unsigned i = 0; i < sizeof order / sizeof order[0]; i++) if (show[order[i]]) put(b, "<th>%s</th>", title[order[i]]);
    put(b, "</tr>");
    for (int k = 0; k < 12; k++) {
        if (!m[k].cnt) continue;
        put(b, "<tr><td><a href=\"/maand?m=%04d-%02d\">%s</a></td>", m[k].year, k + 1, month_name(k + 1));
        for (unsigned i = 0; i < sizeof order / sizeof order[0]; i++) {
            int u = order[i];
            if (!show[u]) continue;
            double v = u == OWN ? m[k].own : u < U_N ? m[k].sum[u] : 0;
            if (u == EUR) {
                v = (m[k].have[U_IN] && !isnan(a->eur[EP_ELEC]) ? m[k].eur[EP_ELEC] : 0) + (m[k].have[U_GAS] && !isnan(a->eur[EP_GAS]) ? m[k].eur[EP_GAS] : 0);
                if (!m[k].have[U_IN] && !m[k].have[U_GAS]) v = NAN;
            }
            if (isnan(v)) put(b, "<td>&ndash;</td>");
            else if (u == EUR) put(b, "<td>&euro;&nbsp;%s</td>", num(v, 0).s);
            else put(b, "<td>%s&nbsp;%s</td>", num(v, u == U_WATER ? 1 : 0).s, u == U_GAS || u == U_WATER ? "m&sup3;" : "kWh");
        }
        put(b, "</tr>");
    }
    put(b, "</table>");
}

static void year_page(sb_t * b, const year_t * y, const hist_pt_t * const * r, const int * nr, const daytemp_t * dt,
                      int pending, int fetching, int again, int unread, int now_y) {
    const mon_t * a = &y->sum[M_THIS], * p = &y->sum[M_YEAR];
    int running = a->cnt < a->days, tm = 0, td = 0, ty;
    char title[80], url[60];
    snprintf(title, sizeof title, "%s %d", tr("Jaaroverzicht", "Yearly report"), a->year);
    snprintf(url, sizeof url, "/jaar?j=%04d&amp;w=%d", a->year, again + 1);
    head(b, title, (pending || fetching) && again < YEAR_AGAIN ? url : NULL);

    put(b, "<div class=\"bar\"><a class=\"btn\" href=\"/jaar?j=%04d\">&lsaquo; %d</a>"
           "<a class=\"btn%s\" href=\"/jaar?j=%04d\">%d &rsaquo;</a><a class=\"btn\" href=\"/maand\">%s</a><a class=\"btn\" href=\"/\">%s</a>"
           "<button class=\"btn go\" onclick=\"window.print()\">%s</button></div>",
        a->year - 1, a->year - 1, a->year >= now_y ? " off" : "", a->year + 1, a->year + 1, tr("Maandoverzicht", "Monthly report"),
        tr("Naar de Toon", "To the Toon"), tr("Afdrukken", "Print"));
    put(b, "<div class=\"sheet\"><h1>%s</h1><p class=\"sub\">", title);
    if (running && a->cnt) {
        dd_date(a->first + a->cnt - 1, &ty, &tm, &td);
        put(b, tr("Tot en met %d %s, naast dezelfde dagen van %d.", "Up to and including %d %s, next to the same days of %d."), td, month_name(tm), a->year - 1);
    } else put(b, "%s", tr("Gemaakt door je Toon met FreeToon.", "Made by your Toon with FreeToon."));
    put(b, "</p>");

    int any = 0;
    for (int u = 0; u < U_N; u++) any += a->have[u];
    if (!any) {
        put(b, "<p>%s</p></div></body></html>",
            unread ? tr("De meterstanden zijn nu niet te lezen. Probeer het over een minuut nog eens.", "The meter readings cannot be read now. Try again in a minute.")
            : running && !a->cnt ? tr("Het jaar is net begonnen: morgen staat hier de eerste dag.", "The year has just begun: the first day is here tomorrow.")
            : tr("Van dit jaar heeft de Toon geen meterstanden.", "The Toon has no meter readings of this year."));
        return;
    }
    in_short(b, y->sum);

    put(b, "<table><tr><th></th><th>%d</th><th>%d</th><th></th></tr>", a->year, p->year);
    const mon_t two[2] = { *a, *p };
    int sun = table_rows(b, two, 2, pending);

    const mon_t * m = y->m[Y_THIS], * q = y->m[Y_BEFORE];
    char t0[8], t1[8];
    snprintf(t0, sizeof t0, "%d", a->year);
    snprintf(t1, sizeof t1, "%d", p->year);
    if (a->sum[U_GAS] > 0) {
        put(b, "<h2>%s</h2>", tr("Gas per maand (m&sup3;)", "Gas per month (m&sup3;)"));
        chart_months(b, m, U_GAS, COL_GAS, t0, q, U_GAS, PALE_GAS, t1, 0, "m&sup3;", 80);
    }
    if (a->sum[U_IN] > 0) {
        put(b, "<h2>%s</h2>", sun ? tr("Stroom van het net per maand (kWh)", "Electricity from the grid per month (kWh)") : tr("Stroom per maand (kWh)", "Electricity per month (kWh)"));
        chart_months(b, m, U_IN, COL_IN, t0, q, U_IN, PALE_IN, t1, 0, "kWh", 80);
    }
    if (!isnan(a->own)) {
        put(b, "<h2>%s</h2>", tr("Zonnestroom per maand (kWh)", "Solar power per month (kWh)"));
        chart_months(b, m, U_N, COL_SUN, tr("zelf gebruikt", "used yourself"), m, U_OUT, COL_BACK, tr("teruggeleverd", "delivered back"), 1, "kWh", 80);
    } else if (sun) {
        put(b, "<h2>%s</h2>", tr("Zonnestroom per maand (kWh)", "Solar power per month (kWh)"));
        chart_months(b, m, U_SUN, COL_SUN, t0, q, U_SUN, COL_BACK, t1, 0, "kWh", 80);
    }
    month_table(b, m, a, sun);

    put(b, "<h2>%s</h2><table class=\"l\">", tr("Wat opviel", "What stood out"));
    extreme_months(b, m, U_GAS, "Gas", "m&sup3;");
    extreme_months(b, m, U_IN, sun ? tr("Stroom van het net", "From the grid") : tr("Stroom", "Electricity"), "kWh");
    if (sun) extreme_months(b, m, U_SUN, tr("Zonnepanelen", "Solar panels"), "kWh");
    if (a->night > 0) {                                         /* of its last whole month */
        put(b, tr("<tr><td>Sluipverbruik</td><td><b>%d W</b> in de nacht in %s", "<tr><td>Standby use</td><td><b>%d W</b> at night in %s"), a->night, month_name(a->night_month));
        if (p->night > 0) put(b, tr(", een jaar eerder %d W", ", a year before %d W"), p->night);
        put(b, "</td></tr>");
    }
    if (!isnan(a->temp)) {
        put(b, tr("<tr><td>Weer</td><td>gemiddeld <b>%s&deg;</b> buiten", "<tr><td>Weather</td><td><b>%s&deg;</b> outside on average"), num(a->temp, 1).s);
        if (!isnan(p->temp)) put(b, tr(", in %d %s&deg;", ", in %d %s&deg;"), p->year, num(p->temp, 1).s);
        put(b, " (KNMI ");
        put_esc(b, dt->name);
        put(b, ")</td></tr>");
    }
    if (!isnan(a->fig)) {
        put(b, tr("<tr><td>Gas per graaddag</td><td><b>%s m&sup3;</b>", "<tr><td>Gas per degree day</td><td><b>%s m&sup3;</b>"), num(a->fig, 2).s);
        if (!isnan(p->fig)) put(b, tr(", in %d %s m&sup3;", ", in %d %s m&sup3;"), p->year, num(p->fig, 2).s);
        put(b, "</td></tr>");
    }
    paid(b, a, p, t1);
    put(b, "</table>");
    meters(b, a, r, nr, 1);
    put(b, "</div></body></html>");
}

static int query_int(const char * q, const char * key, int * a, int * c) {
    for (const char * p = q; p && *p; p = strchr(p, '&') ? strchr(p, '&') + 1 : NULL)
        if (!strncmp(p, key, strlen(key))) return sscanf(p + strlen(key), "%d-%d", a, c);
    return 0;
}

char * month_report_html(const char * query) {
    time_t now = time(NULL);
    int today = (int)(now / DAY), ty, tm, td;                   /* UTC, as the days of the history */
    dd_date(today, &ty, &tm, &td);
    int year = tm == 1 ? ty - 1 : ty, month = tm == 1 ? 12 : tm - 1, again = 0, y = 0, mo = 0;
    if (query_int(query, "m=", &y, &mo) == 2 && y >= 2012 && y <= ty && mo >= 1 && mo <= 12 && y * 12 + mo <= ty * 12 + tm) { year = y; month = mo; }
    query_int(query, "w=", &again, &mo);
    if (again < 0) again = 0;

    static const char * const series[5] = { "elec_quantity_nt", "elec_quantity_lt", "elec_quantity_nt_produ", "elec_quantity_lt_produ", "gas_quantity" };
    enum { R_WATER = 5, R_SUN = 6, R_N = 7 };
    mon_t * m = malloc(M_N * sizeof *m);
    hist_pt_t * r[R_N];
    int nr[R_N] = {0}, err = 0, oom = !m;
    for (int i = 0; i < R_N; i++) if (!(r[i] = malloc(MAX_DAILY * sizeof **r))) oom = 1;
    hist_pt_t * w = malloc(64 * sizeof *w);
    short * temps = malloc(DD_MAX_DAYS * sizeof *temps);
    char * out = NULL;
    if (oom || !w || !temps) goto done;

    month_set(&m[M_THIS], year, month);
    month_set(&m[M_BEFORE], year, month - 1);
    month_set(&m[M_YEAR], year - 1, month);
    if (today < m[M_THIS].first + m[M_THIS].days) {             /* the running month: whole days only */
        m[M_THIS].cnt = today - m[M_THIS].first;
        for (int k = 1; k < M_N; k++) if (m[k].cnt > m[M_THIS].cnt) m[k].cnt = m[M_THIS].cnt;
    }
    daytemp_want();                                             /* starts a fetch when they are behind */

    int d1 = m[M_THIS].first + m[M_THIS].cnt, d0 = m[M_YEAR].first - 10;
    for (int i = 0; i < 5 && !err; i++) {
        /* gas from the summer before last year's winter: hot water and cooking (dd_baseload) */
        int from = i == 4 ? dd_day(m[M_YEAR].month >= 9 ? year - 1 : year - 2, 7, 1) - 1 : d0;
        nr[i] = read_daily(series[i], from, d1, r[i], MAX_DAILY, &err);
        for (int k = 0; k < M_N; k++) add_days(r[i], nr[i], &m[k], m[k].use[i < 2 ? U_IN : i < 4 ? U_OUT : U_GAS]);
    }
    if (!err) nr[R_SUN] = read_daily("elec_solar_quantity", d0, d1, r[R_SUN], MAX_DAILY, &err);
    for (int k = 0; k < M_N; k++) add_days(r[R_SUN], nr[R_SUN], &m[k], m[k].use[U_SUN]);
    for (int k = 0; k < M_N && !err; k++) {
        int n = read_daily_water(m[k].first, m[k].first + m[k].cnt, w, 64, &err);
        add_days(w, n, &m[k], m[k].use[U_WATER]);
        if (k == M_THIS) { memcpy(r[R_WATER], w, (size_t)n * sizeof *w); nr[R_WATER] = n; }
        else if (k == M_BEFORE && !n) break;                    /* no water meter */
    }
    for (int k = 0; k < M_N; k++) total(&m[k]);

    int until = snight_until();
    for (int k = 0; k < M_N && !err; k++) {
        short nw[31];
        if (!m[k].have[U_IN] || snight_read(m[k].first, m[k].cnt, until, nw) != 0) continue;
        nu_nights_t nn = { m[k].first, m[k].cnt, nw };
        m[k].night = nu_median(&nn, m[k].first, m[k].first + m[k].cnt, 10, NULL);
    }
    int pending = costs(m, M_N, 1);

    daytemp_t dt;
    for (int ms = 0; ; ms += 100) {                             /* the first time they come from the server */
        daytemp_get(&dt, temps);
        if (dt.temps.n || !dt.busy || ms >= WAIT_MS) break;
        usleep(100 * 1000);
    }
    if (dt.temps.n) for (int k = 0; k < M_N; k++) weather(&m[k], &dt.temps, r[4], nr[4]);

    sb_t b = {0};
    page(&b, m, (const hist_pt_t * const *)r, nr, &dt.temps, &dt, pending, !dt.temps.n && dt.busy, again, err, ty, tm);
    if (b.bad) free(b.s);
    else out = b.s;
done:
    for (int i = 0; i < R_N; i++) free(r[i]);
    free(w);
    free(temps);
    free(m);
    return out;
}

int month_report_days(int year, int month) {
    static const char * const series[3] = { "elec_quantity_nt", "elec_quantity_lt", "gas_quantity" };
    mon_t * m = malloc(sizeof *m);
    hist_pt_t * r = malloc(64 * sizeof *r);
    int err = !m || !r, n = 0;
    if (!err) month_set(m, year, month);
    for (int i = 0; i < 3 && !err; i++) {
        int k = read_daily(series[i], m->first, m->first + m->cnt, r, 64, &err);
        add_days(r, k, m, m->use[i < 2 ? U_IN : U_GAS]);
    }
    for (int k = 0; !err && k < m->cnt; k++) n += !isnan(m->use[U_IN][k]) || !isnan(m->use[U_GAS][k]);
    free(r);
    free(m);
    return err ? -1 : n;
}

char * year_report_html(const char * query) {
    time_t now = time(NULL);
    int today = (int)(now / DAY), ty, tm, td, year, again = 0, v = 0, x = 0;
    dd_date(today, &ty, &tm, &td);
    year = ty - 1;
    if (query_int(query, "j=", &v, &x) >= 1 && v >= 2012 && v <= ty) year = v;
    query_int(query, "w=", &again, &x);
    if (again < 0) again = 0;

    static const char * const series[5] = { "elec_quantity_nt", "elec_quantity_lt", "elec_quantity_nt_produ", "elec_quantity_lt_produ", "gas_quantity" };
    enum { R_WATER = 5, R_SUN = 6, R_N = 7 };
    year_t * y = malloc(sizeof *y);
    hist_pt_t * r[R_N];
    int nr[R_N] = {0}, err = 0, oom = !y;
    for (int i = 0; i < R_N; i++) if (!(r[i] = malloc(MAX_DAILY * sizeof **r))) oom = 1;
    short * temps = malloc(DD_MAX_DAYS * sizeof *temps);
    char * out = NULL;
    if (oom || !temps) goto done;

    mon_t * const first = &y->m[Y_THIS][0], * const before = &y->m[Y_BEFORE][0];
    for (int k = 0; k < 12; k++) {
        month_set(&first[k], year, k + 1);
        month_set(&before[k], year - 1, k + 1);
        int cnt = today - first[k].first;                       /* whole days only, and as many of the year before */
        if (cnt >= first[k].days) continue;
        first[k].cnt = cnt > 0 ? cnt : 0;
        if (before[k].cnt > first[k].cnt) before[k].cnt = first[k].cnt;
    }
    daytemp_want();

    int d0 = before[0].first - 10, d1 = first[0].first;
    for (int k = 0; k < 12; k++) d1 += first[k].cnt;
    for (int i = 0; i < 5 && !err; i++) {
        nr[i] = read_daily(series[i], d0, d1, r[i], MAX_DAILY, &err);
        for (int k = 0; k < 24; k++) { mon_t * m = k < 12 ? &first[k] : &before[k - 12]; add_days(r[i], nr[i], m, m->use[i < 2 ? U_IN : i < 4 ? U_OUT : U_GAS]); }
    }
    if (!err) nr[R_SUN] = read_daily("elec_solar_quantity", d0, d1, r[R_SUN], MAX_DAILY, &err);
    for (int k = 0; k < 24; k++) { mon_t * m = k < 12 ? &first[k] : &before[k - 12]; add_days(r[R_SUN], nr[R_SUN], m, m->use[U_SUN]); }
    /* water: hours, so a month at a time; the newest first: nothing there = no water meter */
    for (int k = 11; k >= 0 && !err; k--) {
        int any = 0;
        for (int j = 0; j < 2 && !err; j++) {
            mon_t * m = j ? &before[k] : &first[k];
            if (!m->cnt) { any = 1; continue; }
            hist_pt_t w[40];
            int n = read_daily_water(m->first, m->first + m->cnt, w, 40, &err);
            add_days(w, n, m, m->use[U_WATER]);
            any += n;
            for (int i = 0; i < n && !j; i++)                   /* for the meter readings: the first and the last day */
                if (w[i].ts == first[0].first * DAY || w[i].ts == d1 * DAY) r[R_WATER][nr[R_WATER]++] = w[i];
        }
        if (!any) break;
    }
    for (int k = 0; k < 12; k++) { total(&first[k]); total(&before[k]); }
    memset(y->sum, 0, sizeof y->sum);
    year_sum(&y->sum[M_THIS], first, year);
    year_sum(&y->sum[M_YEAR], before, year - 1);

    /* the standby use: of the last whole month, and that month a year before */
    int last = 11, until = snight_until();
    while (last >= 0 && first[last].cnt < first[last].days) last--;
    for (int j = 0; j < 2 && last >= 0 && !err; j++) {
        mon_t * m = j ? &before[last] : &first[last], * to = &y->sum[j ? M_YEAR : M_THIS];
        short nw[31];
        if (!m->have[U_IN] || snight_read(m->first, m->cnt, until, nw) != 0) continue;
        nu_nights_t nn = { m->first, m->cnt, nw };
        to->night = nu_median(&nn, m->first, m->first + m->cnt, 10, NULL);
        to->night_month = last + 1;
    }
    int pending = costs(first, 24, 12);
    year_eur(&y->sum[M_THIS], first);
    year_eur(&y->sum[M_YEAR], before);

    daytemp_t dt;
    for (int ms = 0; ; ms += 100) {
        daytemp_get(&dt, temps);
        if (dt.temps.n || !dt.busy || ms >= WAIT_MS) break;
        usleep(100 * 1000);
    }
    if (dt.temps.n) {
        for (int k = 0; k < 24; k++) weather(k < 12 ? &first[k] : &before[k - 12], &dt.temps, r[4], nr[4]);
        year_weather(&y->sum[M_THIS], first, &dt.temps, r[4], nr[4]);
        year_weather(&y->sum[M_YEAR], before, &dt.temps, r[4], nr[4]);
    }
    sb_t b = {0};
    year_page(&b, y, (const hist_pt_t * const *)r, nr, &dt, pending, !dt.temps.n && dt.busy, again, err, ty);
    if (b.bad) free(b.s);
    else out = b.s;
done:
    for (int i = 0; i < R_N; i++) free(r[i]);
    free(temps);
    free(y);
    return out;
}
