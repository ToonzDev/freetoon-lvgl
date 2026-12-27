/*
 * Statistics data: stats_fetch*() read one RRA archive through the history
 * interface (hist.h: hcb_rrd, or FreeToon's own store) into a stats_series_t
 * with display labels. Below that, the plain HTTP GET to this Toon's (or, in
 * client mode, the master's) hcb_rrd / hdrv_* that hist_eneco.c and others use
 * (stats_http_get*). The web build does the GET with a synchronous XHR.
 */
#include "stats.h"
#include "hist.h"
#include "settings.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <math.h>
#include <time.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/time.h>

#ifdef WASM_BUILD
#include <emscripten.h>
/* Synchronous XHR (yes, deprecated but still works on main thread in Firefox
 * + Chromium) is the simplest way to keep stats_fetch synchronous in WASM.
 * emscripten_fetch's SYNCHRONOUS mode doesn't work on the main thread even
 * with ASYNCIFY unless we spin up a fetch worker, and that's a bigger config
 * change. For our few-hundred-KB RRD JSON fetched once per stats-open the
 * UI stall is <500 ms on LAN — acceptable. */
EM_JS(int, wasm_sync_xhr, (const char * url_p, char * out_p, int outsz), {
    var url = UTF8ToString(url_p);
    var xhr = new XMLHttpRequest();
    try {
        xhr.open('GET', url, false);            // false = synchronous
        xhr.send();
    } catch(e) {
        console.warn('[stats] xhr open/send failed:', e);
        return -1;
    }
    if (xhr.status !== 200) {
        console.warn('[stats] xhr status', xhr.status, 'for', url);
        return -1;
    }
    var body = xhr.responseText;
    var n = lengthBytesUTF8(body);
    if (n + 1 > outsz) n = outsz - 1;
    stringToUTF8(body, out_p, outsz);
    return n;
});

int stats_web_get(const char * path, char * out, size_t outsz) {
    return wasm_sync_xhr(path, out, (int)outsz) < 0 ? -1 : 0;
}

static int http_get_body(const char * path_qs, char * out, size_t outsz) {
    const char * qs = strchr(path_qs, '?');
    if (!qs) return -1;
    char url[768];
    snprintf(url, sizeof url, "/api/rrd?%s", qs + 1);
    /* Synthesise the HTTP framing the rest of stats.c expects so its
     * strstr("\r\n\r\n") body-split still finds the body start. */
    const char hdr[] = "HTTP/1.0 200 OK\r\n\r\n";
    size_t hlen = sizeof hdr - 1;
    if (hlen + 1 >= outsz) return -1;
    memcpy(out, hdr, hlen);
    int n = wasm_sync_xhr(url, out + hlen, (int)(outsz - hlen));
    if (n <= 0) { out[hlen] = 0; return -1; }
    return 0;
}
#else
/* #121: a FreeToon master answers history reads on its PWA port
 * (/api/rrd?<getRrdData query>): from its own store on ReToon, where there
 * is no hcb_rrd nor lighttpd, else proxied to its hcb_rrd. 0 = a 200 answer
 * in out (headers included); anything else -> the stock ports as before
 * (an older master, or one with the web login on). */
#include "client_link.h"
#define MASTER_PWA_PORT "10081"
static int master_api_rrd(const char * qs, char * out, size_t outsz, int timeout_s) {
    char host[64];
    snprintf(host, sizeof host, "%s", settings.master_host);
    char * colon = strchr(host, ':');
    if (colon) *colon = 0;
    struct addrinfo hints, * res = NULL, * rp;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, MASTER_PWA_PORT, &hints, &res) != 0 || !res) return -1;
    int s = -1;
    for (rp = res; rp; rp = rp->ai_next) {
        s = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (s < 0) continue;
        struct timeval tv = { .tv_sec = timeout_s > 0 ? timeout_s : 4, .tv_usec = 0 };
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
        if (connect(s, rp->ai_addr, rp->ai_addrlen) == 0) break;
        close(s);
        s = -1;
    }
    freeaddrinfo(res);
    if (s < 0) return -1;
    size_t rsz = strlen(qs) + strlen(host) + 96;
    char * req = malloc(rsz);
    if (!req) { close(s); return -1; }
    int n = snprintf(req, rsz, "GET /api/rrd?%s HTTP/1.0\r\nHost: %s\r\nConnection: close\r\n\r\n", qs, host);
    int sent = n > 0 && (size_t)n < rsz && send(s, req, (size_t)n, 0) == n;
    free(req);
    if (!sent) { close(s); return -1; }
    size_t got = 0;
    while (got < outsz - 1) {
        ssize_t k = recv(s, out + got, outsz - 1 - got, 0);
        if (k <= 0) break;
        got += (size_t)k;
    }
    out[got] = 0;
    close(s);
    int status = 0;
    if (sscanf(out, "HTTP/%*d.%*d %d", &status) == 1 && status == 200 && strstr(out, "\r\n\r\n"))
        return 0;
    /* a master with its web login on answers 302 to /login: again with the
     * client's master login (a ReToon master has no hcb_rrd on port 80 to
     * fall back to) */
    if (status == 302 || status == 401) {
        out[0] = 0;
        if (client_link_master_rrd(qs, out, outsz) == 0 && out[0] == '{') return 0;
    }
    static int logged;
    if (!logged++) fprintf(stderr, "[stats] master %s:%s /api/rrd: no answer (%d), using its port 80\n",
                           host, MASTER_PWA_PORT, status);
    out[0] = 0;
    return -1;
}

/* `local`: always this Toon (127.0.0.1), also in client mode, where the
 * requests otherwise go to the master (its hcb_rrd, hdrv_zwave, ...). */
static int http_get_body_at(const char * path_qs, char * out, size_t outsz, int local, int timeout_s) {
    /* a FreeToon master: its history through :10081 first (#121) */
    if (!local && settings.client_mode && settings.master_host[0] &&
        !strncmp(path_qs, "hcb_rrd?action=getRrdData", 25) && client_link_master_is_freetoon() &&
        master_api_rrd(path_qs + 8, out, outsz, timeout_s) == 0)   /* + 8: skip "hcb_rrd?" */
        return 0;
    const char * host = "127.0.0.1";
    char host_buf[64];
    char port_buf[16] = "80";
    int custom_port = 0;
    if (!local && settings.client_mode && settings.master_host[0]) {
        snprintf(host_buf, sizeof(host_buf), "%s", settings.master_host);
        char * colon = strchr(host_buf, ':');
        if (colon) {
            *colon = '\0';
            snprintf(port_buf, sizeof(port_buf), "%s", colon + 1);
            custom_port = 1;
        } else {
            snprintf(port_buf, sizeof(port_buf), "80");
        }
        host = host_buf;
    }

    /* Which port first: this Toon answers on its internal HTTP port 10080; a
     * master is asked on its public port 80 first. The other one is the fallback. */
    const char * ports[2];
    int nports = 1;
    if (custom_port) {
        ports[0] = port_buf;
        nports = 1;
    } else if (!local && settings.client_mode) {
        ports[0] = "80";
        ports[1] = "10080";
        nports = 2;
    } else {
        ports[0] = "10080";
        ports[1] = "80";
        nports = 2;
    }

    int s = -1;
    for (int pi = 0; pi < nports && s < 0; pi++) {
        struct addrinfo hints, *res = NULL, *rp;
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;

        if (getaddrinfo(host, ports[pi], &hints, &res) != 0 || !res) {
            continue;
        }

        for (rp = res; rp != NULL; rp = rp->ai_next) {
            s = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
            if (s < 0) continue;
            struct timeval tv = { .tv_sec = timeout_s > 0 ? timeout_s : 4, .tv_usec = 0 };
            setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
            if (connect(s, rp->ai_addr, rp->ai_addrlen) == 0) break;
            close(s);
            s = -1;
        }
        freeaddrinfo(res);
    }
    if (s < 0) return -1;

    /* sized to the path: history writes (hist_write) send hundreds of
     * samples in the query string */
    size_t rsz = strlen(path_qs) + strlen(host) + 96;
    char * req = malloc(rsz);
    if (!req) { close(s); return -1; }
    int n = snprintf(req, rsz,
        "GET /%s HTTP/1.0\r\nHost: %s\r\nConnection: close\r\n\r\n",
        path_qs, host);
    if (n < 0 || (size_t)n >= rsz || send(s, req, (size_t)n, 0) != n) { free(req); close(s); return -1; }
    free(req);
    /* Read until the peer closes (HTTP/1.0, Connection: close) or out is full;
       a longer answer is cut off silently. */
    size_t got = 0;
    while (got < outsz - 1) {
        ssize_t k = recv(s, out + got, outsz - 1 - got, 0);
        if (k <= 0) break;
        got += (size_t)k;
    }
    out[got] = 0;
    close(s);
    return 0;
}
static int http_get_body(const char * path_qs, char * out, size_t outsz) {
    return http_get_body_at(path_qs, out, outsz, 0, 4);
}
#endif

/* Raw hcb_rrd GET ("hcb_rrd?action=..."), headers included. Reentrant
 * (no static buffers), so usable from a worker thread. */
int stats_fetch_raw(const char * path_qs, char * out, size_t outsz) {
    return http_get_body(path_qs, out, outsz);
}

int stats_fetch_range(const char * logger_name, const char * rra,
                      long from_ts, long to_ts, int max_samples,
                      stats_series_t * series) {
    series->n = 0;
    series->min = +1e30; series->max = -1e30;
    if (max_samples <= 0 || max_samples > STATS_MAX_SAMPLES)
        max_samples = STATS_MAX_SAMPLES;
    /* through the history interface (hist.h); "@<uuid>" addresses a logger
     * by its uuid */
    hist_pt_t * pts = malloc(sizeof(hist_pt_t) * (size_t)max_samples);
    if (!pts) return -1;
    int n = hist_read(logger_name, rra, from_ts, to_ts, max_samples, pts, 0);
    if (n == HIST_EUNREACH) { free(pts); return -1; }
    if (n == HIST_ENOSERIES) {
        /* A logger this Toon doesn't have (e.g. the *_produ teruglevering
         * counters without a P1 export, asked for by every Elektriciteit
         * view): say so once per logger, not on every view. */
        static char seen[16][48];
        static int nseen;
        free(pts);
        for (int i = 0; i < nseen; i++)
            if (!strcmp(seen[i], logger_name)) return -2;
        if (nseen < 16) snprintf(seen[nseen++], sizeof seen[0], "%s", logger_name);
        fprintf(stderr, "[stats] %s: no such logger on this Toon (logged once)\n", logger_name);
        return -2;
    }
    if (n < 0) {
        fprintf(stderr, "[stats] %s/%s: error answer\n", logger_name, rra);
        free(pts);
        return -2;
    }
    for (int i = 0; i < n; i++) {
        double val = pts[i].v;
        /* Filter clearly bogus samples — water_flow once returned
         * -2,029,354 which dragged the chart's Y range so wide that
         * the real trace vanished. The cap has to stay above plausible
         * cumulative meter readings though: elec_quantity_nt is in Wh
         * and easily passes 1e6 (3.4 GWh meter = 3,452,227 Wh in the
         * current capture). Use ±1e10 — covers any house meter, still
         * catches the outlier values that wrecked the chart range. */
        if (!isnan(val) && (val < -1e10 || val > 1e10)) val = NAN;
        series->samples[series->n] = val;
        /* Short label "DD-MM HH:MM" and the 2-digit year (the Year view
         * buckets and labels across calendar years), in local time */
        time_t t = (time_t)pts[i].ts;
        struct tm tm;
        localtime_r(&t, &tm);
        strftime(series->labels[series->n], sizeof(series->labels[0]), "%d-%m %H:%M", &tm);
        strftime(series->year2[series->n], sizeof(series->year2[0]), "%y", &tm);
        if (!isnan(val)) {
            if (val < series->min) series->min = val;
            if (val > series->max) series->max = val;
        }
        series->n++;
    }
    free(pts);
    if (series->min > series->max) { series->min = 0; series->max = 0; }
    fprintf(stderr, "[stats] %s/%s: %d samples min=%.2f max=%.2f\n",
            logger_name, rra, series->n, series->min, series->max);
    return 0;
}

int stats_fetch(const char * logger_name, const char * rra,
                long window_seconds, int max_samples,
                stats_series_t * series) {
    if (window_seconds > 0) {
        long now = (long)time(NULL);
        return stats_fetch_range(logger_name, rra, now - window_seconds, now, max_samples, series);
    }
    return stats_fetch_range(logger_name, rra, 0, 0, max_samples, series);
}

int stats_http_get(const char * path_qs, char * out, size_t outsz) {
    if (!out || outsz < 2) return -1;
    out[0] = 0;
    return http_get_body(path_qs, out, outsz);
}

/* As stats_http_get, but always this Toon itself, also in client mode
 * (a client's own hdrv_zwave). The web build has only the one host. */
int stats_http_get_local(const char * path_qs, char * out, size_t outsz) {
    if (!out || outsz < 2) return -1;
    out[0] = 0;
#ifdef WASM_BUILD
    return http_get_body(path_qs, out, outsz);
#else
    return http_get_body_at(path_qs, out, outsz, 1, 4);
#endif
}

/* As stats_http_get / stats_http_get_local, with the socket timeout in
 * seconds (per connect, send and receive). For callers on a poll thread that
 * must not stall long (hist.h HIST_QUICK). */
int stats_http_get_timeout(const char * path_qs, char * out, size_t outsz, int local, int timeout_s) {
    if (!out || outsz < 2) return -1;
    out[0] = 0;
#ifdef WASM_BUILD
    (void)local; (void)timeout_s;
    return http_get_body(path_qs, out, outsz);
#else
    return http_get_body_at(path_qs, out, outsz, local, timeout_s);
#endif
}
