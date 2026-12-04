/*
 * hist.c: helpers on top of the history interface (hist.h) that work the
 * same whatever store sits behind it.
 */
#include "hist.h"
#include <math.h>
#include <stdlib.h>

#define DELTA_MAX 64   /* a day of hourly samples, with room to spare */

int hist_delta(const char * series, const char * res, long from, long to,
               double * delta, double * latest, int flags) {
    hist_pt_t pts[DELTA_MAX];
    int n = hist_read(series, res, from, to, DELTA_MAX, pts, flags);
    if (n < 0) return n;
    /* Sum the rises instead of last - first: when the meter is replaced
     * mid-period the counter drops to near 0 and last < first, which would
     * discard the whole period. A drop is skipped; usage after it is still
     * counted. */
    double first = -1.0, last = -1.0, sum = 0.0;
    int used = 0;
    for (int i = 0; i < n; i++) {
        double v = pts[i].v;
        if (isnan(v) || v < 0.0) continue;
        if (first < 0.0) first = v;
        else if (v > last) sum += v - last;
        last = v;
        used++;
    }
    if (!used) return 0;
    if (delta) *delta = sum;
    if (latest) *latest = last;
    return used;
}

int hist_value_at(const char * series, const char * res, long ts, double * v, int flags) {
    hist_pt_t pts[8];
    /* the period ending at ts and a little after it, so the store has the
     * sample in range whatever its bin length (up to an hour) */
    int n = hist_read(series, res, ts - 3600, ts + 60, 8, pts, flags);
    if (n < 0) return n;
    for (int i = 0; i < n; i++)
        if (pts[i].ts == ts && !isnan(pts[i].v)) { if (v) *v = pts[i].v; return 1; }
    return 0;
}

int hist_newest(const char * series, const char * res, long from, long to,
                double * v, long * ts, int flags) {
    /* enough for the periods callers ask (a few days of hours, a year of days) */
    enum { NEWEST_MAX = 512 };
    hist_pt_t * pts = malloc(sizeof *pts * NEWEST_MAX);
    if (!pts) return HIST_EUNREACH;
    int n = hist_read(series, res, from, to, NEWEST_MAX, pts, flags);
    int found = 0;
    for (int i = n - 1; i >= 0; i--) {
        if (isnan(pts[i].v)) continue;
        if (v) *v = pts[i].v;
        if (ts) *ts = pts[i].ts;
        found = 1;
        break;
    }
    free(pts);
    return n < 0 ? n : found;
}

int hist_put(const char * series, const char * res, long ts, double v) {
    hist_pt_t pt = { ts, v };
    return hist_write(series, res, &pt, 1) == 1 ? 0 : -1;
}
