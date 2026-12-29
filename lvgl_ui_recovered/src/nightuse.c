/* nightuse: what a house uses at night, see nightuse.h. */
#include "nightuse.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MAX_HOUR_WH  20000
#define BLOCK_MIN    14                 /* nights with a reading in a block of 28 */
#define QUICK_NIGHTS 4

/* ---- from counter to nights ---- */
void nu_add_counter(const hist_pt_t * r, int n, long h0, int nh, int * use) {
    long   ph = 0;
    double pv = NAN;
    for (int i = 0; i < n; i++) {
        long h = (r[i].ts + 1800) / 3600;
        /* a reading is the meter at the END of its hour: this one minus the one before is the hour in between */
        if (!isnan(r[i].v) && !isnan(pv) && h == ph + 1 && ph >= h0 && ph < h0 + nh) {
            double d = r[i].v - pv;
            if (d >= 0 && d < MAX_HOUR_WH) {
                int k = (int)(ph - h0);
                use[k] = (use[k] == NU_NONE ? 0 : use[k]) + (int)(d + 0.5);
            }
        }
        ph = h;
        pv = r[i].v;
    }
}

static long local_hour(int day, int hour) {
    struct tm tm;
    int y, m, d;
    memset(&tm, 0, sizeof tm);
    dd_date(day, &y, &m, &d);
    tm.tm_year = y - 1900;
    tm.tm_mon = m - 1;
    tm.tm_mday = d;
    tm.tm_hour = hour;
    tm.tm_isdst = -1;
    return (long)mktime(&tm) / 3600;
}

int nu_night(const int * use, long h0, int nh, int day, int until) {
    long a = local_hour(day, 0), e = local_hour(day, until);        /* 5 or 7 hours when the clock changes */
    int low = NU_NONE, have = 0;
    for (long h = a; h < e; h++) {
        int u = h >= h0 && h < h0 + nh ? use[h - h0] : NU_NONE;
        if (u <= 0) continue;
        have++;
        if (low == NU_NONE || u < low) low = u;
    }
    return have > 0 && have >= (int)(e - a) - 1 ? low : NU_NONE;
}

/* ---- the nights ---- */
int nu_get(const nu_nights_t * t, int day) {
    int i = day - t->first;
    return i >= 0 && i < t->n ? t->w[i] : NU_NONE;
}

static int by_size(const void * a, const void * b) { return *(const short *)a - *(const short *)b; }
static int median_of(short * v, int n) {
    if (n < 1) return NU_NONE;
    qsort(v, (size_t)n, sizeof *v, by_size);
    return n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2] + 1) / 2;
}

int nu_median(const nu_nights_t * t, int from, int to, int need, int * count) {
    short v[366];
    int n = 0;
    for (int d = from; d < to && n < 366; d++) {
        int w = nu_get(t, d);
        if (w != NU_NONE) v[n++] = (short)w;
    }
    if (count) *count = n;
    return n < need ? NU_NONE : median_of(v, n);
}

int nu_normal(const nu_nights_t * t, int day, int blocks) {
    int hi = NU_NONE, have = 0;
    for (int k = 1; k <= 3; k++) {
        int m = nu_median(t, day - k * NU_BLOCK, day - (k - 1) * NU_BLOCK, BLOCK_MIN, NULL);
        if (m == NU_NONE) continue;
        have++;
        if (m > hi) hi = m;
    }
    return have >= blocks ? hi : NU_NONE;
}

int nu_pct(int now, int then) {
    int p = 200 * (now - then) / then;                              /* halves, to round */
    return p >= 0 ? (p + 1) / 2 : -((1 - p) / 2);
}

static int above(int w, int normal, int pct) { return w * 100 > normal * (100 + pct) && w - normal > 25; }

void nu_judge(const nu_nights_t * t, int day, nu_state_t * s) {
    memset(s, 0, sizeof *s);
    s->now = nu_get(t, day);
    s->normal = nu_normal(t, day - QUICK_NIGHTS + 1, 1);
    if (s->normal == NU_NONE) return;                               /* NU_NEW */

    /* back from the last night: how long has it been above normal? A night without a reading does not end it. */
    int have = 0, high = 1;
    for (int d = day; d > day - QUICK_NIGHTS; d--) {
        int w = nu_get(t, d);
        if (w == NU_NONE) continue;
        have++;
        if (!above(w, s->normal, 15)) high = 0;
    }
    int quick = have >= QUICK_NIGHTS - 1 && high;
    if (quick || (s->now != NU_NONE && above(s->now, s->normal, 15))) {
        s->kind = NU_MORE;
        for (int d = day; d > day - NU_BLOCK; d--) {
            int w = nu_get(t, d);
            if (w == NU_NONE) continue;
            if (!above(w, s->normal, 15)) break;
            s->since = d;
        }
        int w = s->now != NU_NONE ? s->now : nu_median(t, day - QUICK_NIGHTS + 1, day + 1, 1, NULL);
        s->pct = nu_pct(w, s->normal);
        if (quick) {
            s->alarm = NU_QUICK;
            s->more = nu_median(t, day - QUICK_NIGHTS + 1, day + 1, 1, NULL) - s->normal;
        }
        return;
    }

    int block = nu_median(t, day - NU_BLOCK + 1, day + 1, 20, NULL), before = nu_normal(t, day - NU_BLOCK + 1, 2);
    int lately = nu_median(t, day - NU_BLOCK / 2 + 1, day + 1, 10, NULL);       /* still, and by how much now */
    if (block != NU_NONE && before != NU_NONE && lately != NU_NONE && above(block, before, 10) && above(lately, before, 10)) {
        s->kind = NU_LASTING;
        s->alarm = NU_SLOW;
        s->normal = before;
        s->pct = nu_pct(lately, before);
        s->more = lately - before;
        return;
    }

    s->kind = NU_SAME;
    if (s->now == NU_NONE) return;
    s->pct = nu_pct(s->now, s->normal);
    if (s->now * 100 < s->normal * 85) s->kind = NU_LESS;
}

/* ---- the message ---- */
int nu_tell(const nu_state_t * s, int day, int told) {
    if (s->alarm == NU_QUIET) return 0;
    /* a day in the future: the clock was wrong when it was told */
    return !told || told > day || day - told > (s->alarm == NU_QUICK ? NU_AGAIN_QUICK : NU_AGAIN_SLOW);
}

int nu_over(const nu_nights_t * t, int day, int told_normal) {
    int m = nu_median(t, day - QUICK_NIGHTS + 1, day + 1, QUICK_NIGHTS - 1, NULL);
    return m != NU_NONE && m * 100 <= told_normal * 105;
}

/* ---- months and years ---- */
int nu_month(const nu_nights_t * t, int year, int month, int last) {
    int a = dd_day(year, month, 1), e = month == 12 ? dd_day(year + 1, 1, 1) : dd_day(year, month + 1, 1);
    return nu_median(t, a, e, last >= a && last < e ? 5 : 10, NULL);
}

int nu_year(const nu_nights_t * t, int year, int last, int * before) {
    short then[366], all[366];
    int n = 0, pairs = 0, a = dd_day(year, 1, 1), e = dd_day(year + 1, 1, 1);
    if (last + 1 < e) e = last + 1;
    for (int d = a; d < e && n < 366; d++) {
        int w = nu_get(t, d), y, m, md;
        if (w == NU_NONE) continue;
        all[n++] = (short)w;
        dd_date(d, &y, &m, &md);
        if (m == 2 && md == 29) continue;
        int p = nu_get(t, dd_day(year - 1, m, md));
        if (p == NU_NONE) continue;
        then[pairs++] = (short)p;
    }
    *before = NU_NONE;
    if (n < 5) return NU_NONE;
    if (pairs * 10 >= n * 8) *before = median_of(then, pairs);
    return median_of(all, n);
}
