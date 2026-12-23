/*
 * stats_now.h — the big number next to the Statistics "Nu" graph, taken from
 * the graph's own samples so the two agree.
 *
 *   - this hour ("Huidig"): the newest 5-minute value. For gas that is the only
 *     real "now": the meter reports every 5 minutes, and the sources' own
 *     hourly figure is the past 60 minutes added up.
 *   - an earlier hour ("Gemiddelde"): the average of the samples shown.
 *
 * Header-only; tested by tests/stats_now_test.c (make test-stats-now in src/).
 */
#ifndef STATS_NOW_H
#define STATS_NOW_H
#include <math.h>

#define STATS_NOW_MAX_OPEN 3   /* newest slots that may be empty: the open one, one not yet written, one lost */

/* The newest value, NAN when the last STATS_NOW_MAX_OPEN + 1 slots are all empty. */
static inline double stats_now_latest(const double * v, int n) {
    for (int i = n - 1; i >= 0 && i >= n - 1 - STATS_NOW_MAX_OPEN; i--)
        if (!isnan(v[i])) return v[i];
    return NAN;
}

/* The average of the values there are, NAN for none. */
static inline double stats_now_average(const double * v, int n) {
    double sum = 0; int have = 0;
    for (int i = 0; i < n; i++)
        if (!isnan(v[i])) { sum += v[i]; have++; }
    return have ? sum / have : NAN;
}

#endif /* STATS_NOW_H */
