/*
 * hist_eneco: the history interface (hist.h) on Eneco's hcb_rrd.
 *
 * Reads go to hcb_rrd's getRrdData over HTTP, through the stats.c transport
 * (127.0.0.1:10080, or the master in client mode; /api/rrd in the web
 * build). hcb_rrd answers
 *     { "1796396400": 1234.5, "1796400000": null, ... }       unix-time keys
 *     { "04-12-2026 16:00:00": 1234.5, ... }                  readableTime=1
 *     {"result": "error", "error": "unknown logger"}
 * with null or NaN for a period without data. We ask for unix-time keys;
 * the parser takes both forms.
 */
#include "hist.h"
#include "stats.h"
#include "hist_shadow.h"
#include "settings.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <ctype.h>
#include <pthread.h>

/* "DD-MM-YYYY HH:MM:SS" (the Toon's local time) -> unix time; 0 if not. */
static long readable_to_ts(const char * k, size_t len) {
    int d, mo, y, h, mi, s;
    if (len < 19 || sscanf(k, "%2d-%2d-%4d %2d:%2d:%2d", &d, &mo, &y, &h, &mi, &s) != 6) return 0;
    struct tm tm;
    memset(&tm, 0, sizeof tm);
    tm.tm_mday = d; tm.tm_mon = mo - 1; tm.tm_year = y - 1900;
    tm.tm_hour = h; tm.tm_min = mi; tm.tm_sec = s;
    tm.tm_isdst = -1;
    return (long)mktime(&tm);
}

int hist_parse(const char * body, hist_pt_t * out, int max) {
    if (!body) return HIST_EERROR;
    const char * p = strstr(body, "\r\n\r\n");
    p = p ? p + 4 : body;
    if (strstr(p, "\"error\"")) return strstr(p, "unknown logger") ? HIST_ENOSERIES : HIST_EERROR;
    int n = 0;
    while (n < max) {
        const char * ks = strchr(p, '"');
        if (!ks) break;
        const char * ke = strchr(ks + 1, '"');
        if (!ke) break;
        size_t klen = (size_t)(ke - ks - 1);
        const char * colon = strchr(ke + 1, ':');
        if (!colon) break;
        const char * v = colon + 1;
        while (*v == ' ') v++;
        double val;
        if (!strncmp(v, "null", 4))     { val = NAN; p = v + 4; }
        else if (!strncmp(v, "NaN", 3)) { val = NAN; p = v + 3; }
        else {
            char * end;
            val = strtod(v, &end);
            if (end == v) { p = ke + 1; continue; }   /* not a sample */
            p = end;
        }
        long ts = 0;
        /* a short all-digit key is unix time, else try the readableTime form */
        if (klen > 0 && klen <= 12 && isdigit((unsigned char)ks[1])) ts = strtol(ks + 1, NULL, 10);
        else ts = readable_to_ts(ks + 1, klen);
        if (ts <= 0) continue;            /* some other key */
        out[n].ts = ts;
        out[n].v  = val;
        n++;
    }
    return n;
}

int hist_read(const char * series, const char * res, long from, long to,
              int max, hist_pt_t * out, int flags) {
    if (!series || !series[0] || !res || !out || max <= 0) return HIST_EERROR;
    /* ReToon: no hcb_rrd; our own store is the only one (hist_own_only).
     * Not for a client: it shows its master's history (below, through the
     * master's /api/rrd), as on stock; its own store only holds what it had
     * before it became a client (.16, 2026-12-17: Nu / Uren empty, Dagen old). */
    if (hist_own_only() && (!settings.client_mode || (flags & HIST_LOCAL)))
        return hist_shadow_own_read(series, res, from, to, max, out, flags);
    /* B5: this Toon's own store, when switched on (a client keeps asking its
     * master's hcb_rrd) */
    {
        int own_n;
        if (!(flags & HIST_ENECO) && (!settings.client_mode || (flags & HIST_LOCAL)) &&
            hist_shadow_read(series, res, from, to, max, out, &own_n))
            return own_n;
    }
    /* "@<uuid>": the logger by its uuid (hcb_rrd "logger=") */
    const char * key = "loggerName";
    if (series[0] == '@') { key = "logger"; series++; }
    char qs[400];
    if (from > 0 && to > from)
        snprintf(qs, sizeof qs, "hcb_rrd?action=getRrdData&%s=%s&rra=%s&from=%ld&to=%ld&nullForNaN=1&samples=%d",
                 key, series, res, from, to, max);
    else
        snprintf(qs, sizeof qs, "hcb_rrd?action=getRrdData&%s=%s&rra=%s&nullForNaN=1&samples=%d",
                 key, series, res, max);
    /* ~30 bytes per sample ("1796396400": 12345678.123,) plus headers */
    size_t bsz = (size_t)max * 40 + 4096;
    char * body = malloc(bsz);
    if (!body) return HIST_EUNREACH;
    int rc = stats_http_get_timeout(qs, body, bsz, (flags & HIST_LOCAL) != 0,
                                    (flags & HIST_QUICK) ? 2 : (flags & HIST_SLOW) ? 60 : 4);
    if (rc != 0 || !body[0]) { free(body); return HIST_EUNREACH; }
    int n = hist_parse(body, out, max);
    free(body);
    return n;
}

int hist_last(const char * series, const char * res, double * v, long * ts, int flags) {
    hist_pt_t pt;
    int n = hist_read(series, res, 0, 0, 1, &pt, flags);
    if (n < 0) return n;
    if (n == 0) { if (v) *v = NAN; if (ts) *ts = 0; return 0; }
    if (v) *v = pt.v;
    if (ts) *ts = pt.ts;
    return 0;
}

/* setRrdData: GET /hcb_rrd?action=setRrdData&loggerName=X&rra=Y&samples=
 * URL-encoded {"<ts>":<value>,...}; hcb_rrd answers {"result":"ok"} or an
 * error ("unknown logger", "trying to write ... after RRA range"). Sent
 * in-process, in batches (the old rrd_push started a curl per sample). */
#define WRITE_BATCH 400

int hist_write(const char * series, const char * res, const hist_pt_t * pts, int n) {
    if (!series || !series[0] || !res || !pts || n < 0) return HIST_EERROR;
    if (hist_own_only()) return hist_shadow_own_write(series, res, pts, n);   /* ReToon */
    /* step B2: our own store gets a copy, also of a series hcb_rrd lacks
     * (a shortcut through this backend for the shadow phase only) */
    hist_shadow_write(series, res, pts, n);
    const char * key = "loggerName";
    if (series[0] == '@') { key = "logger"; series++; }
    size_t cap = (size_t)WRITE_BATCH * 48 + 512;
    char * qs = malloc(cap);
    char resp[512];
    if (!qs) return HIST_EUNREACH;
    int written = 0, i = 0;
    while (i < n) {
        int len = snprintf(qs, cap, "hcb_rrd?action=setRrdData&%s=%s&rra=%s&samples=%%7B", key, series, res);
        int in_batch = 0;
        for (; i < n && in_batch < WRITE_BATCH; i++) {
            if (isnan(pts[i].v)) continue;   /* hcb_rrd would store a NaN as 0 */
            len += snprintf(qs + len, cap - (size_t)len, "%s%%22%ld%%22%%3A%.3f",
                            in_batch ? "%2C" : "", pts[i].ts, pts[i].v);
            in_batch++;
        }
        if (!in_batch) break;
        snprintf(qs + len, cap - (size_t)len, "%%7D");
        /* always this Toon's own hcb_rrd (local = 1), also in client mode */
        if (stats_http_get_timeout(qs, resp, sizeof resp, 1, 3) != 0 || !resp[0]) { free(qs); return HIST_EUNREACH; }
        if (!strstr(resp, "\"ok\"")) {
            int rc = strstr(resp, "unknown logger") ? HIST_ENOSERIES : HIST_EERROR;
            /* once per series/resolution: a missing logger would otherwise
             * log on every push */
            static char seen[24][64];
            static int nseen;
            static pthread_mutex_t seen_mtx = PTHREAD_MUTEX_INITIALIZER;
            char k[64];
            snprintf(k, sizeof k, "%s/%s", series, res);
            int known = 0;
            pthread_mutex_lock(&seen_mtx);
            for (int j = 0; j < nseen && !known; j++) known = !strcmp(seen[j], k);
            if (!known && nseen < 24) snprintf(seen[nseen++], sizeof seen[0], "%s", k);
            pthread_mutex_unlock(&seen_mtx);
            if (!known) {
                const char * body = strstr(resp, "\r\n\r\n");
                fprintf(stderr, "[hist] write %s refused (logged once): %.160s\n", k, body ? body + 4 : resp);
            }
            free(qs);
            return written ? written : rc;
        }
        written += in_batch;
    }
    free(qs);
    return written;
}
