/*
 * hist.c: helpers on top of the history interface (hist.h) that work the
 * same whatever store sits behind it.
 */
#include "hist.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DELTA_MAX 64   /* a day of hourly samples, with room to spare */

/* Seconds in a bin of a counter's archive, 0 = not known. */
static long bin_len(const char * res) {
    return strstr(res, "hours") ? 3600 : strstr(res, "days") ? 86400 : !strcmp(res, "5min") ? 300 : 0;
}

/* A bin is labelled with its END, and a ranged read gives the bins that START at or after `from`: asked from 00:00 the
 * first reading was the one of 01:00, and the first hour of the day was missing in "today". So ask one bin more, and
 * take the reading at `from` as the start. The bin that is still filling comes back empty in a ranged read; up to now,
 * its reading so far is asked separately (the current hour was missing too). */
int hist_delta(const char * series, const char * res, long from, long to,
               double * delta, double * latest, int flags) {
    hist_pt_t pts[DELTA_MAX];
    int n = hist_read(series, res, from - bin_len(res), to, DELTA_MAX - 1, pts, flags);
    if (n < 0) return n;
    if (to >= (long)time(NULL) - 120) {
        hist_pt_t live;
        if (hist_last(series, res, &live.v, &live.ts, flags) == 0 && !isnan(live.v) && (!n || live.ts >= pts[n - 1].ts))
            pts[n++] = live;
    }
    /* Sum the rises instead of last - first: when the meter is replaced
     * mid-period the counter drops to near 0 and last < first, which would
     * discard the whole period. A drop is skipped; usage after it is still
     * counted.
     * But a drop that comes back up to where it was is no new meter: after a
     * power cut the Toon gives the last reading it had saved, until the meter
     * sends a new one (gas: up to an hour or more). That way back up is not
     * use: count on from the reading before the drop (peak, with the sum up
     * to there). */
    double first = -1.0, last = -1.0, sum = 0.0, peak = -1.0, peak_sum = 0.0;
    int used = 0;
    for (int i = 0; i < n; i++) {
        double v = pts[i].v;
        if (isnan(v) || v < 0.0 || pts[i].ts < from) continue;
        if (first < 0.0) first = v;
        else if (v > last) sum += v - last;
        if (v >= peak) {
            if (peak >= 0.0 && last < peak) sum = peak_sum + (v - peak);
            peak = v;
            peak_sum = sum;
        }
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

/* ---- hcb_rrd's getRrdData request and answer (for /api/rrd, hist.h) ---- */
#include <stdio.h>
#include <string.h>
#include <time.h>

/* value of key in a query string, %XX and '+' decoded; 1 = present */
static int qs_get(const char * qs, const char * key, char * out, size_t n) {
    size_t kl = strlen(key);
    for (const char * p = qs; p && *p; ) {
        const char * amp = strchr(p, '&');
        const char * end = amp ? amp : p + strlen(p);
        if ((size_t)(end - p) > kl && !strncmp(p, key, kl) && p[kl] == '=') {
            size_t o = 0;
            for (const char * c = p + kl + 1; c < end && o + 1 < n; c++) {
                if (*c == '%' && c + 2 < end) {
                    char hx[3] = { c[1], c[2], 0 };
                    char * e;
                    long v = strtol(hx, &e, 16);
                    if (e == hx + 2) { out[o++] = (char)v; c += 2; continue; }
                }
                out[o++] = *c == '+' ? ' ' : *c;
            }
            out[o] = 0;
            return 1;
        }
        p = amp ? amp + 1 : NULL;
    }
    if (n) out[0] = 0;
    return 0;
}

int hist_query_parse(const char * qs, hist_query_t * q) {
    memset(q, 0, sizeof *q);
    if (!qs) return -1;
    char v[96];
    if (qs_get(qs, "action", v, sizeof v)) q->get = !strcmp(v, "getRrdData");
    /* a name too long for the field is refused, not cut short */
    if (qs_get(qs, "loggerName", v, sizeof v) && v[0]) {
        if (strlen(v) < sizeof q->series) memcpy(q->series, v, strlen(v) + 1);
    } else if (qs_get(qs, "logger", v, sizeof v) && v[0]) {
        if (strlen(v) + 1 < sizeof q->series) { q->series[0] = '@'; memcpy(q->series + 1, v, strlen(v) + 1); }
    }
    if (qs_get(qs, "rra", v, sizeof v) && strlen(v) < sizeof q->res) memcpy(q->res, v, strlen(v) + 1);
    if (qs_get(qs, "from", v, sizeof v)) q->from = strtol(v, NULL, 10);
    if (qs_get(qs, "to", v, sizeof v))   q->to   = strtol(v, NULL, 10);
    if (qs_get(qs, "samples", v, sizeof v)) q->max = atoi(v);
    if (qs_get(qs, "readableTime", v, sizeof v)) q->readable = atoi(v) != 0;
    if (qs_get(qs, "nullForNaN", v, sizeof v))   q->null_nan = atoi(v) != 0;
    if (q->max < 0) q->max = 0;
    return (q->series[0] && q->res[0]) ? 0 : -1;
}

char * hist_format_rrd(const hist_pt_t * pts, int n, int readable, int null_nan) {
    size_t cap = (size_t)(n > 0 ? n : 0) * 48 + 8;
    char * b = malloc(cap);
    if (!b) return NULL;
    size_t o = 0;
    b[o++] = '{';
    for (int i = 0; i < n; i++) {
        char key[32];
        if (readable) {
            time_t t = (time_t)pts[i].ts;
            struct tm tm;
            localtime_r(&t, &tm);
            strftime(key, sizeof key, "%d-%m-%Y %H:%M:%S", &tm);
        } else {
            snprintf(key, sizeof key, "%ld", pts[i].ts);
        }
        char val[32];
        if (isnan(pts[i].v)) snprintf(val, sizeof val, "%s", null_nan ? "null" : "NaN");
        else snprintf(val, sizeof val, "%.10g", pts[i].v);
        o += (size_t)snprintf(b + o, cap - o, "%s\"%s\": %s", i ? ", " : " ", key, val);
    }
    snprintf(b + o, cap - o, "%s}", n ? " " : "");
    return b;
}
