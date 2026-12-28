#ifndef TOON_HIST_H
#define TOON_HIST_H
/*
 * hist: FreeToon's history interface (backlog #121, step A).
 *
 * Every read or write of measured history (gas, electricity, water, solar,
 * plugs, CH pressure, ...) goes through these functions, so the store behind
 * them can be replaced without touching the screens. The entry points are in
 * hist_eneco.c, on Eneco's hcb_rrd; our own store (hist_store.c through
 * hist_shadow.c, docs/ENECO-INVENTORY.md step B) sits behind the same calls:
 * it shadows hcb_rrd when switched on, answers reads for imported series
 * with "read_own", and is the only store on ReToon.
 *
 * Names are still hcb_rrd's: a series is a logger name ("gas_quantity",
 * "elec_quantity_nt", ...) or "@<uuid>" for a logger addressed by uuid, and
 * a resolution is an archive name ("5min", "5yrhours", "10yrdays", ...). Our
 * own store (hist_store.c via hist_shadow.c) uses the same names; on ReToon
 * it is the only store (hist_own_only).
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
#define HIST_QUICK 0x02   /* short timeouts (2 s instead of 4, hcb_rrd only): for poll threads that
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
 * From the reading at `from` (00:00 for "today"); with `to` = now up to the
 * newest reading, the running hour included.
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

/* ---- without Eneco (backlog #121, ReToon) ------------------------------
 * 1 when our own store (hist_shadow.c) is the only store: on ReToon, where
 * hcb_rrd does not run. Every read and write then goes to it, for every
 * series, imported or not; nothing is asked over BoxTalk or HTTP. */
int hist_own_only(void);

/* The web app's /api/rrd and a client Toon (through the master's :10081)
 * ask with hcb_rrd's getRrdData query string; answered from our own store
 * in hcb_rrd's format when that is where this Toon's history is (ReToon, or
 * read_own with the series imported). 1 = answered: *body is a malloc'd
 * JSON text (an error object for a bad or unknown request); 0 = not ours,
 * ask hcb_rrd. In hist_shadow.c. */
int hist_rrd_answer(const char * query, char ** body);

/* Pure helpers for that (hist.c, host-tested). */
typedef struct {
    char series[72];      /* loggerName, or "@<uuid>" for logger= */
    char res[24];         /* rra */
    long from, to;        /* 0/0 = the whole archive */
    int  max;             /* samples (0 = not given) */
    int  readable;        /* readableTime=1: "DD-MM-YYYY HH:MM:SS" keys (local time) */
    int  null_nan;        /* nullForNaN=1: null instead of NaN */
    int  get;             /* action=getRrdData */
} hist_query_t;
/* 0 = parsed (q->get tells whether it is a read), -1 = no logger / rra. */
int hist_query_parse(const char * qs, hist_query_t * q);
/* hcb_rrd's answer for pts[0..n-1]: { "<ts>": v, ... }. malloc'd. */
char * hist_format_rrd(const hist_pt_t * pts, int n, int readable, int null_nan);

/* Stock software, before handing over to ReToon (platform_start_retoon):
 * NULL when every series FreeToon shows is in our own store (imported from
 * hcb_rrd and fed since), else a Dutch text for the screen saying why not
 * yet. When the import has not run it is started (the store switched on if
 * needed); calling again later shows the progress. On ReToon: NULL. */
const char * hist_ready_for_retoon(void);
int hist_ready_transient(void);       /* after a "not yet": 1 = waiting helps */

/* ReToon: the plug counters in our own store (Z-Wave plugs and HomeWizard
 * sockets; hcb_rrd's plug loggers after the import, "smartplug_<node>" for
 * a plug that came later): names, and the Z-Wave device uuid when known
 * ("" for a HomeWizard socket). Returns the count. For plugs.c. */
int hist_own_plugs(char names[][64], char devs[][48], int max);

/* 1 when our own store has a file for `series` (ReToon: rrd_logger_exists). */
int hist_own_has(const char * series);
/* Copy the series' file into `dir` (made when missing), written to flash
 * first: the backup before a history repair on ReToon. 0 = ok. */
int hist_own_backup(const char * series, const char * dir);

#endif
