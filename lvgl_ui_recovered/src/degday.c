/* degday: gas use corrected for the weather, see degday.h. Host test: make test-degday. */
#include "degday.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define DAY_S      86400L
#define MAX_M3_DAY 250.0        /* more than a house's meter can pass in a day (G6: 10 m3/h): another meter */

/* ---- dates (proleptic Gregorian, no time zone) ---- */
int dd_day(int y, int m, int d) {
    y -= m <= 2;
    int era = (y >= 0 ? y : y - 399) / 400;
    int yoe = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

void dd_date(int day, int * y, int * m, int * d) {
    int z = day + 719468;
    int era = (z >= 0 ? z : z - 146096) / 146097;
    int doe = z - era * 146097;
    int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp < 10 ? mp + 3 : mp - 9;
    *y = yoe + era * 400 + (*m <= 2);
}

/* ---- the server's file ---- */
/* strspn() is not in the Toons' symbol list */
static const char * skip_space(const char * p) {
    while (*p == ' ' || *p == '\r' || *p == '\n') p++;
    return p;
}

static int next_int(const char ** p, long * v) {
    char * e;
    *v = strtol(*p, &e, 10);
    if (e == *p) return 0;
    *p = e;
    return 1;
}

int dd_parse_temps(const char * text, short * out, int max, int * first, int * station) {
    static const char MAGIC[] = "daytemp 1 ";
    if (!text || strncmp(text, MAGIC, sizeof MAGIC - 1) != 0) return -1;
    const char * p = text + sizeof MAGIC - 1;
    long st, ymd, n;
    if (!next_int(&p, &st) || !next_int(&p, &ymd) || !next_int(&p, &n)) return -1;
    int y = (int)(ymd / 10000), m = (int)(ymd / 100 % 100), d = (int)(ymd % 100);
    if (st <= 0 || y < 1970 || y > 2200 || n <= 0 || n > max) return -1;
    int day = dd_day(y, m, d), y2, m2, d2;
    dd_date(day, &y2, &m2, &d2);
    if (m < 1 || m > 12 || y2 != y || m2 != m || d2 != d) return -1;   /* 20260231 */
    for (long i = 0; i < n; i++) {
        p = skip_space(p);
        if (*p == '-' && (p[1] == ' ' || p[1] == '\r' || p[1] == '\n' || !p[1])) { out[i] = DD_NO_TEMP; p++; continue; }
        long v;
        if (!next_int(&p, &v) || v < -300 || v > 400) return -1;
        if (*p && !strchr(" \r\n", *p)) return -1;                     /* "12.5", "12x" */
        out[i] = (short)v;
    }
    p = skip_space(p);
    if (strncmp(p, "end", 3) != 0) return -1;                          /* cut off, or not the number of days it says */
    *first = day;
    *station = (int)st;
    return (int)n;
}

/* ---- a period ---- */
int dd_weighted(int t10, int month) {
    if (t10 >= 180) return 0;
    int w = (month >= 11 || month <= 2) ? 11 : (month == 3 || month == 10) ? 10 : 8;
    return (180 - t10) * w;                                            /* 0.1 °C x 0.1 */
}

static int temp_of(const dd_temps_t * t, int day) {
    int i = day - t->first;
    return i >= 0 && i < t->n ? t->t[i] : DD_NO_TEMP;
}

/* The bins are labelled at 0 h UTC; round, should a store be a little off. */
static int pt_day(const hist_pt_t * p) { return (int)((p->ts + DAY_S / 2) / DAY_S); }

void dd_sum(const hist_pt_t * r, int n, const dd_temps_t * t, int from, int to, dd_sum_t * out) {
    memset(out, 0, sizeof *out);
    if (to <= from) return;
    out->span = to - from;
    int d0 = 0, have = 0;
    double v0 = 0;
    for (int i = 0; i < n; i++) {
        if (isnan(r[i].v)) continue;
        int d1 = pt_day(&r[i]);
        if (d1 < from) continue;
        if (d1 > to) break;
        if (have && d1 > d0) {
            double use = (r[i].v - v0) / 1000.0;                       /* litres -> m3 */
            int ok = use >= 0 && use <= MAX_M3_DAY * (d1 - d0);
            long gd = 0;
            if (ok && t) {
                int y, m, d;
                dd_date(d0, &y, &m, &d);
                for (int k = d0; k < d1; k++) {
                    int tk = temp_of(t, k);
                    if (tk == DD_NO_TEMP) { ok = 0; break; }
                    if (k > d0 && ++d > 28) dd_date(k, &y, &m, &d);    /* the month can only change after the 28th */
                    gd += dd_weighted(tk, m);
                }
            }
            if (ok) { out->gas += use; out->gd += gd; out->days += d1 - d0; }
        }
        d0 = d1; v0 = r[i].v; have = 1;
    }
}

static int covered(const dd_sum_t * s) {
    return s->span > 0 && s->days * 100 >= s->span * DD_MIN_COVER;
}

double dd_figure(const dd_sum_t * s, double base) {
    if (!covered(s) || s->gd < DD_MIN_GD * 100L) return NAN;
    double g = s->gas - (base > 0 ? base * s->days : 0);
    return g > 0 ? g / (s->gd / 100.0) : 0;                            /* < 0: away from home, less than in summer */
}

double dd_baseload(const hist_pt_t * r, int n, int year) {
    static const int near_[] = { 0, 1, -1, 2, -2, 3, -3, 4, -4, 5, -5, 6, -6, 7, -7, 8, -8, 9, -9, 10, -10 };
    for (unsigned i = 0; i < sizeof near_ / sizeof near_[0]; i++) {
        dd_sum_t s;
        int y = year + near_[i];
        dd_sum(r, n, NULL, dd_day(y, 7, 1), dd_day(y, 9, 1), &s);
        if (covered(&s)) return s.gas / s.days;
    }
    return -1;
}

/* ---- winters ---- */
int dd_known_upto(const hist_pt_t * r, int n, const dd_temps_t * t) {
    int k = t->n;
    while (k > 0 && t->t[k - 1] == DD_NO_TEMP) k--;
    while (n > 0 && isnan(r[n - 1].v)) n--;
    if (!k || !n) return 0;
    int a = t->first + k, b = pt_day(&r[n - 1]);
    return a < b ? a : b;
}

void dd_winter(const hist_pt_t * r, int n, const dd_temps_t * t, int year, int upto, dd_winter_t * out) {
    memset(out, 0, sizeof *out);
    out->year = year;
    int start = dd_day(year, 10, 1), end = dd_day(year + 1, 5, 1);
    if (upto > end) upto = end;
    if (upto < start) upto = start;
    out->upto = upto;
    out->base = dd_baseload(r, n, year);
    for (int k = 0; k < DD_WINTER_MONTHS; k++) {
        int a = k < 3 ? dd_day(year, 10 + k, 1) : dd_day(year + 1, k - 2, 1);
        int b = k < 2 ? dd_day(year, 11 + k, 1) : dd_day(year + 1, k - 1, 1);
        if (b > upto) b = upto;
        dd_sum(r, n, t, a, b, &out->month[k]);
    }
    dd_sum(r, n, t, start, upto, &out->total);
}

void dd_winter_before(const hist_pt_t * r, int n, const dd_temps_t * t, const dd_winter_t * cur, dd_winter_t * out) {
    int y, m, d;
    dd_date(cur->upto, &y, &m, &d);
    dd_winter(r, n, t, cur->year - 1, dd_day(y - 1, m, d), out);
}

dd_cmp_t dd_compare(const dd_winter_t * cur, const dd_winter_t * prev, double * pct) {
    double a = dd_figure(&cur->total, cur->base), b = dd_figure(&prev->total, prev->base);
    if (isnan(a) || isnan(b) || b <= 0) {
        /* the first weeks of a winter: too short rather than "no data", when last winter is there */
        return cur->total.span < DD_MIN_COMPARE_DAYS && prev->total.days > 0 ? DD_CMP_SHORT : DD_CMP_NONE;
    }
    if (cur->total.days < DD_MIN_COMPARE_DAYS || prev->total.days < DD_MIN_COMPARE_DAYS) return DD_CMP_SHORT;
    double p = (a / b - 1) * 100;
    if (pct) *pct = p;
    return p <= -DD_SAME_PCT ? DD_CMP_LESS : p >= DD_SAME_PCT ? DD_CMP_MORE : DD_CMP_SAME;
}
