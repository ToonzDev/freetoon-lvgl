#ifndef TOON_STATS_H
#define TOON_STATS_H

#include <stddef.h>

/* hcb_rrd HTTP fetch + JSON parse for the stats screen.
   The endpoint returns: {"DD-MM-YYYY HH:MM:SS": value, ...}
   We parse into parallel arrays of timestamps + floats (NaN = null/missing). */

#define STATS_MAX_SAMPLES 512

typedef struct {
    int    n;
    double samples[STATS_MAX_SAMPLES];   /* value per slot (NaN for null) */
    char   labels[STATS_MAX_SAMPLES][20]; /* "DD-MM HH:MM" short label */
    char   year2[STATS_MAX_SAMPLES][3];   /* 2-digit year ("26") for the Year view */
    double min, max;
} stats_series_t;

/* Fetch raw history JSON for a given loggerName + rra. Returns 0 on success.
 * Parsed values land in `out` (max STATS_MAX_SAMPLES samples).
 *
 * `window_seconds` requests only the last N seconds of data via
 * hcb_rrd's `from=<unix>&to=<unix>` params. Pass 0 to omit the
 * time-range filter (full archive). Crucial for the period tabs —
 * without it `samples=N` downsamples across the entire 5-year (or
 * 10-year) RRA span, so Week appeared to show ~21 days.
 *
 * `max_samples` is the secondary cap, applied after the time
 * window. STATS_MAX_SAMPLES (=512) is the safe default that fits
 * the chart and the in-process buffer. */
int stats_fetch(const char * logger_name, const char * rra,
                long window_seconds, int max_samples,
                stats_series_t * out);

/* Raw GET of a local HCB web path (e.g. "hdrv_zwave?action=getDevices.json"),
 * same transport as the rrd fetches (master in client mode). out holds the
 * HTTP response incl. headers. 0 on success. */
int stats_http_get(const char * path_qs, char * out, size_t outsz);
int stats_http_get_local(const char * path_qs, char * out, size_t outsz);   /* this Toon, also in client mode */
/* Either of the above with its socket timeout in seconds (default 4). */
int stats_http_get_timeout(const char * path_qs, char * out, size_t outsz, int local, int timeout_s);

/* Fetch raw history JSON for an explicit [from_ts, to_ts] time range. */
int stats_fetch_range(const char * logger_name, const char * rra,
                      long from_ts, long to_ts, int max_samples,
                      stats_series_t * out);


/* Raw hcb_rrd GET ("hcb_rrd?action=..."), HTTP headers included in `out`.
 * Reentrant (no static buffers): safe from a worker thread. 0 on success. */
#include <stddef.h>
int stats_fetch_raw(const char * path_qs, char * out, size_t outsz);

#endif
