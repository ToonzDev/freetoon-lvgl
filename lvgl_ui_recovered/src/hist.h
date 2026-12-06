#ifndef TOON_HIST_H
#define TOON_HIST_H
/*
 * hist: FreeToon's history interface (backlog #121, step A).
 *
 * Every read or write of measured history (gas, electricity, water, solar,
 * plugs, CH pressure, ...) goes through these functions, so the store behind
 * them can be replaced without touching the screens. Today there is one
 * implementation, hist_eneco.c, on Eneco's hcb_rrd. Later our own store
 * (docs/ENECO-INVENTORY.md, step B) comes in behind the same calls.
 *
 * Names are still hcb_rrd's: a series is a logger name ("gas_quantity",
 * "elec_quantity_nt", ...) or "@<uuid>" for a logger addressed by uuid, and
 * a resolution is an archive name ("5min", "5yrhours", "10yrdays", ...). Our
 * own store will map these names.
 *
 * Reentrant (no static buffers): safe from worker threads. In client mode
 * the master's history is read, unless HIST_LOCAL is given.
 */
#include <stddef.h>

typedef struct {
    long   ts;   /* unix time of the sample (hcb_rrd: the end of its period) */
    double v;    /* the value; NaN = no data */
} hist_pt_t;

#define HIST_LOCAL 0x01   /* this Toon, also in client mode */
#define HIST_QUICK 0x02   /* short timeouts (2 s instead of 4): for poll threads that
                             must not stall long, e.g. the BoxTalk poll thread
                             that also drives the flame icon */
#define HIST_ENECO 0x08   /* always hcb_rrd, never our own store (comparison, import) */
#define HIST_SLOW  0x04   /* long timeouts (60 s): reading years of data, which
                             takes the store a while on a Toon 1 */

/* Samples of `series` at resolution `res`, oldest first, into out[0..max-1].
 * from/to (unix time) limit the period; 0/0 = the whole archive, which the
 * store then thins out to at most `max` samples.
 * Returns the number of samples (>= 0), HIST_EUNREACH when the store cannot
 * be reached, HIST_ENOSERIES when this Toon has no such series, HIST_EERROR
 * for another error answer. */
#define HIST_EUNREACH  (-1)
#define HIST_EERROR    (-2)
#define HIST_ENOSERIES (-3)
int hist_read(const char * series, const char * res, long from, long to,
              int max, hist_pt_t * out, int flags);

/* The newest sample of `series`. Returns 0 and fills *v (NaN = no data) and,
 * if ts is given, *ts; a negative HIST_E* code as hist_read. */
int hist_last(const char * series, const char * res, double * v, long * ts, int flags);

/* Usage of a meter counter over [from, to]: the sum of its rises (a drop,
 * e.g. a replaced meter, is skipped), in the counter's own unit (Wh, dm3).
 * *latest gets the newest reading. Returns the number of readings used
 * (0 = none in the period, *delta / *latest untouched) or a HIST_E* code. */
int hist_delta(const char * series, const char * res, long from, long to,
               double * delta, double * latest, int flags);

/* The sample stored for exactly time ts (e.g. a meter reading at 00:00).
 * Returns 1 and fills *v, 0 when there is none (or it has no value), or a
 * HIST_E* code. */
int hist_value_at(const char * series, const char * res, long ts, double * v, int flags);

/* The newest sample with a value in [from, to]. Returns 1 and fills *v (and
 * *ts if given), 0 when there is none, or a HIST_E* code. */
int hist_newest(const char * series, const char * res, long from, long to,
                double * v, long * ts, int flags);

/* Write samples into `series` at resolution `res` (this Toon's store, also
 * in client mode). Samples without a value (NaN) are skipped; an existing
 * sample for the same period is overwritten. Returns the number written or
 * a HIST_E* code (the store refuses e.g. a time outside the archive). */
int hist_write(const char * series, const char * res, const hist_pt_t * pts, int n);
/* One sample; 0 on success. */
int hist_put(const char * series, const char * res, long ts, double v);

/* Parse a store answer (hcb_rrd getRrdData JSON, with or without HTTP
 * headers) into out[]. Exposed for hist_eneco.c and its test. Returns the
 * count, or HIST_ENOSERIES / HIST_EERROR for an error answer. */
int hist_parse(const char * body, hist_pt_t * out, int max);

#endif
