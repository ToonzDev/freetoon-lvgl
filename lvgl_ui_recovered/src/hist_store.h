#ifndef TOON_HIST_STORE_H
#define TOON_HIST_STORE_H
/*
 * hist_store: FreeToon's own history store (backlog #121, step B; design in
 * docs/ENECO-INVENTORY.md section 7). One file per series, holding one or
 * more archives ("5yrhours", "10yrdays", ...): a ring of 32-bit whole
 * numbers, one per bin, like RRD but without floating point when storing
 * (the Toon 1 has no FPU) and written a few bytes at a time.
 *
 * Bins are aligned to the epoch and labelled with their end time, as hcb_rrd
 * does: a sample at time t lands in the bin ending at ceil(t / bin_len) *
 * bin_len. Reading returns hcb_rrd's shape (hist_pt_t, NaN = no data),
 * including the still open bin (empty on a ranged read, see hs_read).
 *
 * Thread-safe per store (one mutex each).
 */
#include "hist.h"

#define HS_LAST 0     /* the bin keeps the last sample (meter counters) */
#define HS_AVG  1     /* the bin keeps the average of its samples */
#define HS_MAX_ARCH 4

typedef struct {
    const char * name;   /* "5yrhours", "10yrdays", "5min", ... (max 15 chars) */
    int bin_len;         /* seconds */
    int nbins;
    int cons;            /* HS_LAST / HS_AVG */
} hs_arch_def_t;

typedef struct hs hs_t;

/* Open the store at `path`, creating it when missing. `scale`: values are
 * kept as round(v * 10^scale). A file whose archives differ from `defs` is
 * moved aside to "<path>.old" and a new one created. NULL on failure. */
hs_t * hs_open(const char * path, int scale, const hs_arch_def_t * defs, int n);

/* A live sample: updates the open bin of every archive. NaN is ignored.
 * A sample older than an archive's open bin is ignored for that archive. */
int hs_add(hs_t * s, long ts, double v);

/* Set the bin of archive `res` that contains ts to v (import, hist_write).
 * NaN is ignored. 0 = ok, -1 = no such archive or outside its range. */
int hs_put(hs_t * s, const char * res, long ts, double v);

/* Write the closed bins to the file (a few bytes each, in place) and the
 * header. Call every few minutes and before exit. 0 = ok. */
int hs_flush(hs_t * s);

/* As hcb_rrd's getRrdData: the bins of `res` that start at or after `from`
 * (a bin is labelled by its end) up to the one containing `to`, oldest
 * first; 0/0 = the whole archive. A ranged read shows the still open bin
 * as empty (NAN), as hcb_rrd does. More than `max` bins: every g-th bin
 * (g = count / max, rounded down) ending at the newest, the first `max` of
 * those. Returns the count, or HIST_ENOSERIES when there is no archive `res`. */
int hs_read(hs_t * s, const char * res, long from, long to, int max, hist_pt_t * out);

/* hs_flush, then make sure it is on flash (fsync). 0 = ok. */
int hs_sync(hs_t * s);

/* Before the process stops: the open bins too, then hs_sync. The store
 * stays usable. 0 = ok. */
int hs_checkpoint(hs_t * s);

/* Totals since start, all stores: bytes and calls written, fsyncs. */
void hs_stats(unsigned long long * bytes, unsigned long long * writes, unsigned long long * syncs);

/* Flush and close. */
void hs_close(hs_t * s);

#endif
