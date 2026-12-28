/*
 * flow_avg.h: the power of a P1 meter as an average over five minutes.
 *
 * hcb_rrd averages what it samples (the meter adapter's elec_flow, every elec_produ_flow and elec_solar_flow), but for
 * a HomeWizard, ESPHome or Home Assistant meter FreeToon wrote the one reading at the mark. With clouds or an oven
 * that switches that is not the power of those five minutes, and "import + sun - export" (use_sun.h) then jumps.
 *
 * Header-only, no I/O; tested by tests/use_sun_test.c and tests/energy_rrd_test.c.
 */
#ifndef FLOW_AVG_H
#define FLOW_AVG_H

typedef struct { long bin; double sum; int n; } flow_avg_t;      /* start with { 0 }, also at another source */

/* Every tick. have = 0: no reading now. 1 = five minutes closed: *ts is their end, *avg their average. The first
 * minutes after a start count from there; a period that ended before the start gives nothing (its value is stored). */
static inline int flow_avg_feed(flow_avg_t * a, long now, int have, double w, long * ts, double * avg) {
    long b = now - now % 300;
    int out = 0;
    if (b != a->bin) {
        if (a->bin && b > a->bin && a->n > 0) { *ts = a->bin + 300; *avg = a->sum / a->n; out = 1; }
        a->bin = b; a->sum = 0; a->n = 0;
    }
    if (have) { a->sum += w; a->n++; }
    return out;
}

#endif
