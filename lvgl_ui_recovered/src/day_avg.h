#ifndef TOON_DAY_AVG_H
#define TOON_DAY_AVG_H
/*
 * What is normal for a day: the average of the last two weeks, for the line on the day bars of the dim screen (as on
 * the original Toon; BACKLOG #189).
 *
 * From the daily meter readings in the history (hist.h), so from 00:00 UTC, as in Statistieken; today does not count.
 * A client Toon reads its master's. Read in the background, every three hours.
 */
#include "hist.h"
#include <math.h>

enum { DAVG_ELEC, DAVG_GAS, DAVG_SUN, DAVG_WATER, DAVG_N };

/* kWh (bought from the grid; made by the panels) or m3 per day, < 0 = not known. Any thread; no I/O. */
float day_avg_get(int what);
/* The thread, once at the start. 0 = ok. */
int   day_avg_start(void);

#define DAVG_DAYS     14
#define DAVG_MIN_DAYS 3             /* fewer days say nothing yet */
#define DAVG_MAX_DAY  300000.0      /* Wh or litres: more in a day is a glitch (as DAY_MAX_WH) */

/* The average rise per day of a counter; NAN = fewer than DAVG_MIN_DAYS days. r: one reading per day, oldest first. A drop
 * (a new meter) or an impossible jump does not count, and its days do not either; a day without a reading does. */
static inline double day_avg_calc(const hist_pt_t * r, int n) {
    double prev = NAN, sum = 0;
    long tp = 0, days = 0;
    for (int i = 0; i < n; i++) {
        if (isnan(r[i].v)) continue;
        long d = (r[i].ts - tp + 43200) / 86400;
        double up = r[i].v - prev;
        if (!isnan(prev) && d > 0 && up >= 0 && up <= DAVG_MAX_DAY * (double)d) { sum += up; days += d; }
        prev = r[i].v;
        tp = r[i].ts;
    }
    return days >= DAVG_MIN_DAYS ? sum / (double)days : NAN;
}

#endif
