/*
 * gas_rewrite.h — write the closed hour's gas reading again once hcb_rrd
 * accepts it, after its own sample of that hour.
 *
 * Stock gas_quantity (and heat_quantity) has <sampleOffset>60</sampleOffset>,
 * part of Eneco's logger definition (hdrv_p1 creates these loggers): hcb_rrd
 * samples the logger's device 60 s after the hour, presumably because a DSMR 4
 * meter delivers its hourly gas reading just after the hour. Only hcb_rrd's own
 * sampling moves an archive on to the next bin, and until then the bin that
 * closed on the hour still counts as open: a write to it is refused ("trying
 * to write <ts> which is after RRA range"). push_to_rrd writes on the first
 * tick after the hour (~:00:01), so its gas write was refused, and each hour
 * held only hcb_rrd's own sample. When the logger is still bound to an old
 * meter-adapter device (rrd_push.c cannot always keep it on "placeholder":
 * seen on a Toon where the binding comes back ~20 s after every
 * SetObjectConfig), that sample is the adapter's frozen reading: every hour
 * holds the same number and the hourly gas graph shows no usage. A P1 value
 * only got in when toonui started mid-hour (it writes the current hour once
 * at start-up).
 *
 * The write 90 s after the hour comes after hcb_rrd's step, so it is accepted
 * and is the last write of that bin. Electricity has no sampleOffset (hcb_rrd
 * steps on the hour, push_to_rrd writes just after), so only gas needs this.
 *
 * It writes the reading of that moment, not the one from the hour: the meter
 * stamps its reading of the hour a few seconds after it, so on the first tick
 * the newest one is still 5 minutes old (DSMR 5; an hour for DSMR 4) and the
 * last use of each hour was counted in the next. The day that closed at the
 * same time gets the same reading.
 *
 * Header-only, no I/O: the caller does the hist_put. Tested by
 * tests/gas_rewrite_test.c (make test-gas-rewrite in src/).
 */
#ifndef GAS_REWRITE_H
#define GAS_REWRITE_H

/* sampleOffset (60 s) plus a margin for hcb_rrd's sampling to finish. */
#define GAS_REWRITE_DELAY_S 90

typedef struct {
    long   bin;      /* the closed hour (bin end) still to rewrite, 0 = none */
    double value;    /* the reading written on the hour, in m³ x 1000 */
} gas_rewrite_t;

/* On the hour: remember what was written into bin. */
static inline void gas_rewrite_arm(gas_rewrite_t * g, long bin, double value) {
    g->bin = bin;
    g->value = value;
}

/* 1 = rewrite g->bin with g->value now (and the pending rewrite is cleared).
 * A rewrite that is due after the next hour began is dropped: that bin is
 * long sampled and the new hour has armed its own. */
static inline int gas_rewrite_due(gas_rewrite_t * g, long now) {
    if (!g->bin) return 0;
    if (now < g->bin + GAS_REWRITE_DELAY_S) return 0;
    if (now >= g->bin + 3600) { g->bin = 0; return 0; }
    return 1;
}

/* What to write: `current` (m3 x 1000), the meter's reading now, when it is a
 * newer one that still belongs to the hour. Long after it (the poller stalled)
 * or with no or a lower reading: the one from the hour. */
#define GAS_REWRITE_FRESH_S 300
static inline double gas_rewrite_value(const gas_rewrite_t * g, long now, double current) {
    return now < g->bin + GAS_REWRITE_FRESH_S && current > g->value ? current : g->value;
}

/* 1 = the hour that closed also closed a day (hcb_rrd's days are UTC). */
static inline int gas_rewrite_day(const gas_rewrite_t * g) { return g->bin % 86400 == 0; }

static inline void gas_rewrite_done(gas_rewrite_t * g) { g->bin = 0; }

#endif /* GAS_REWRITE_H */
