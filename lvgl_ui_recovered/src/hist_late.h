/*
 * hist_late.h — a meter reading that comes late does not replace the one that
 * is stored.
 *
 * The first tick after a start writes the current hour and day, whose bins
 * closed at the last whole hour and at midnight UTC. That is right just after
 * the mark; later on it put the reading of now in them, so the use since
 * midnight moved to the day before (seen on a Toon 1: days holding the reading
 * of around noon). The write is still needed when the bin is empty or holds
 * another source's number (a meter adapter that stopped).
 *
 * Header-only; tested by tests/hist_late_test.c (make test-hist-late in src/).
 */
#ifndef HIST_LATE_H
#define HIST_LATE_H
#include "hist.h"

#define HIST_ON_TIME_S 120            /* this soon after the mark: just write */
#define HIST_LATE_HOUR_MAX 30000.0    /* more use than this in the bin: not this meter's (as the graphs) */
#define HIST_LATE_DAY_MAX  200000.0

/* 1 = leave the bin that ended at ts alone. v: the reading now (Wh or dm3).
 * `res` is an hourly or, with day = 1, a daily archive. A store that does not
 * answer now is left alone too. The read starts a whole bin earlier: hcb_rrd
 * leaves a bin out when only its last part is asked for (so hist_value_at,
 * which goes back an hour, never finds a day). */
static inline int hist_late_keep(long now, const char * series, const char * res, int day, long ts, double v) {
    if (now < ts + HIST_ON_TIME_S) return 0;
    hist_pt_t p[8];
    int n = hist_read(series, res, ts - (day ? 86400 : 3600), ts + 60, 8, p, HIST_LOCAL);
    if (n < 0) return 1;
    for (int i = 0; i < n; i++)
        if (p[i].ts == ts)          /* NaN (no data) fails every comparison: written */
            return p[i].v > 0 && p[i].v <= v && v - p[i].v <= (day ? HIST_LATE_DAY_MAX : HIST_LATE_HOUR_MAX);
    return 0;
}

#endif /* HIST_LATE_H */
