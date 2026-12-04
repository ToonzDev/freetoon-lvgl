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

/* Parse a store answer (hcb_rrd getRrdData JSON, with or without HTTP
 * headers) into out[]. Exposed for hist_eneco.c and its test. Returns the
 * count, or HIST_ENOSERIES / HIST_EERROR for an error answer. */
int hist_parse(const char * body, hist_pt_t * out, int max);

#endif
