/*
 * gas_flow.h — 5-minute gas flow for hcb_rrd's gas_flow logger, from the
 * HomeWizard P1's gas readings and the meter's own timestamp of each one.
 *
 * Stock gas_flow (5min, L/h) is filled by hcb_rrd from a meter adapter. With
 * a P1 as energy source nothing fills it, so Statistics > Gas > "Nu" falls
 * back to hourly bars. A DSMR 5 meter sends a gas reading every 5 minutes,
 * stamped a few seconds after a 5-minute boundary ("gas_timestamp" /
 * external[].timestamp, YYMMDDhhmmss, local time). Using that stamp, not the
 * poll time, puts every reading in its own bin:
 *   - flow = (m3 now - m3 before) / (stamp now - stamp before), in L/h, so a
 *     missed reading gives the right average over 10 minutes, not a double bin
 *   - bin  = the stamp rounded to the nearest 5-minute boundary (a meter clock
 *     a few seconds early still lands in the right bin); hcb_rrd labels a bin
 *     with its end, so a reading at 14:45:06 (use 14:40-14:45) goes to 14:45
 *   - only closed bins can be written, so a bin that is still open (a reading
 *     stamped 14:44:58 seen at 14:44:59) waits until its end has passed
 *
 * Header-only, no I/O: the caller does the hist_put. Tested by
 * tests/gas_flow_test.c (make test-gas-flow in src/).
 */
#ifndef GAS_FLOW_H
#define GAS_FLOW_H

#include <time.h>

#define GAS_FLOW_BIN_S     300     /* gas_flow's 5min archive */
#define GAS_FLOW_MAX_GAP_S 3600    /* longer between readings: start over */
#define GAS_FLOW_WRITE_LAG 2       /* seconds after a bin's end before writing it */

typedef struct {
    double last_m3;      /* previous reading, 0 = none yet */
    long   last_ts;      /* its meter stamp as epoch seconds */
    long   pend_bin;     /* bin (end) still to write, 0 = none */
    double pend_lph;     /* its flow in L/h */
} gas_flow_t;

/* YYMMDDhhmmss in local time (as the P1 reports it) -> epoch seconds, 0 = bad. */
static inline long gas_flow_meter_ts(double stamp) {
    if (stamp < 1e11 || stamp >= 1e12) return 0;     /* 12 digits: yy >= 10 */
    long long s = (long long)stamp;
    struct tm tm = {0};
    tm.tm_sec  = (int)(s % 100); s /= 100;
    tm.tm_min  = (int)(s % 100); s /= 100;
    tm.tm_hour = (int)(s % 100); s /= 100;
    tm.tm_mday = (int)(s % 100); s /= 100;
    tm.tm_mon  = (int)(s % 100) - 1; s /= 100;
    tm.tm_year = (int)(s % 100) + 100;               /* 20yy */
    if (tm.tm_sec > 59 || tm.tm_min > 59 || tm.tm_hour > 23 ||
        tm.tm_mday < 1 || tm.tm_mday > 31 || tm.tm_mon < 0 || tm.tm_mon > 11) return 0;
    tm.tm_isdst = -1;                                /* the meter follows local DST */
    time_t t = mktime(&tm);
    return t == (time_t)-1 ? 0 : (long)t;
}

/* A poll's reading. A new stamp after a usable earlier one queues a bin. */
static inline void gas_flow_feed(gas_flow_t * g, double m3, long ts) {
    if (m3 <= 0 || ts <= 0) return;
    if (ts == g->last_ts) return;                    /* same reading, polled again */
    long dt = ts - g->last_ts;
    if (g->last_ts > 0 && dt > 0 && dt <= GAS_FLOW_MAX_GAP_S && m3 >= g->last_m3) {
        long bin = (ts + GAS_FLOW_BIN_S / 2) / GAS_FLOW_BIN_S * GAS_FLOW_BIN_S;
        g->pend_bin = bin;
        g->pend_lph = (m3 - g->last_m3) * 1000.0 * 3600.0 / (double)dt;
    }
    /* first reading, stamp going back, counter dropping (new meter) or a long
     * gap: only a new baseline */
    g->last_m3 = m3;
    g->last_ts = ts;
}

/* For a source without the meter's stamp (ESPHome P1, Home Assistant): a
 * reading counts as stamped when it is first seen changed, and an unchanged
 * counter is fed again once a full bin has passed, so no use gives 0 bins
 * instead of gaps. *seen_m3 / *seen_at are the caller's (start at 0). Coarser
 * than the stamp path: a change seen near a boundary can shift one bin. */
static inline void gas_flow_feed_polled(gas_flow_t * g, double m3, long now,
                                        double * seen_m3, long * seen_at) {
    if (m3 <= 0 || now <= 0) return;
    if (m3 != *seen_m3 || now - *seen_at >= GAS_FLOW_BIN_S) {
        *seen_m3 = m3;
        *seen_at = now;
        gas_flow_feed(g, m3, now);
    }
}

/* 1 = write *bin with *lph now (and the queued bin is cleared). */
static inline int gas_flow_take(gas_flow_t * g, long now, long * bin, double * lph) {
    if (!g->pend_bin || now < g->pend_bin + GAS_FLOW_WRITE_LAG) return 0;
    *bin = g->pend_bin;
    *lph = g->pend_lph;
    g->pend_bin = 0;
    return 1;
}

#endif /* GAS_FLOW_H */
