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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <ctype.h>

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
                                    (flags & HIST_QUICK) ? 2 : 4);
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
