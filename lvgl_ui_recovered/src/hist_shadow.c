/*
 * hist_shadow: our own history store (hist_store.c) running next to hcb_rrd,
 * backlog #121 step B2 (docs/ENECO-INVENTORY.md section 7).
 *
 * Only active when /mnt/data/freetoon_hist/enabled exists, so a release
 * writes nothing new to a Toon until we decide so. Then:
 *   - everything FreeToon writes to hcb_rrd through hist_write (HomeWizard,
 *     ESPHome P1, solar, plugs) is written into our store too
 *     (hist_shadow_write, called by hist_eneco.c);
 *   - what hcb_rrd samples by itself is fed here once a minute: the meter
 *     adapter's counters and power, the CH pressure and the boiler flow /
 *     return temperatures;
 *   - closed bins go to flash every 10 minutes;
 *   - every 6 hours the last 24 hours of each series are compared with
 *     hcb_rrd, one log line per archive ("[hist-shadow] ...").
 * Reading still comes from hcb_rrd (hist_read); that switches in step B5.
 */
#include "hist_shadow.h"
#include "hist_store.h"
#include "hist.h"
#include "settings.h"
#include "rrd_push.h"
#include "boxtalk.h"
#include "meteradapter.h"
#include "zwave.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/statvfs.h>

#ifndef HIST_DIR
#define HIST_DIR "/mnt/data/freetoon_hist"
#endif
#define FEED_S      60
#define FLUSH_S     600
#define COMPARE_S   (6 * 3600)

/* ---- the series and their archives (design table) ------------------- */
static const hs_arch_def_t A_COUNTER[] = { { "5yrhours", 3600, 43830, HS_LAST }, { "10yrdays", 86400, 3653, HS_LAST } };
static const hs_arch_def_t A_WATER[]   = { { "10yrhours", 3600, 87660, HS_LAST } };
static const hs_arch_def_t A_FLOW[]    = { { "5min", 300, 8928, HS_AVG } };
static const hs_arch_def_t A_PRESS[]   = { { "30days", 60, 43200, HS_LAST } };
static const hs_arch_def_t A_BOILER[]  = { { "30days", 60, 43200, HS_LAST }, { "year", 3600, 8765, HS_AVG } };
static const hs_arch_def_t A_PLUG[]    = { { "1monthhour", 3600, 744, HS_LAST }, { "1yearday", 86400, 365, HS_LAST } };

typedef struct {
    const char * name;
    int scale;                       /* stored as round(v * 10^scale) */
    const hs_arch_def_t * a;
    int na;
} series_def_t;

#define N_OF(x) ((int)(sizeof (x) / sizeof (x)[0]))
static const series_def_t SERIES[] = {
    { "elec_quantity_nt",           0, A_COUNTER, N_OF(A_COUNTER) },
    { "elec_quantity_lt",           0, A_COUNTER, N_OF(A_COUNTER) },
    { "elec_quantity_nt_produ",     0, A_COUNTER, N_OF(A_COUNTER) },
    { "elec_quantity_lt_produ",     0, A_COUNTER, N_OF(A_COUNTER) },
    { "elec_quantity",              0, A_COUNTER, N_OF(A_COUNTER) },
    { "gas_quantity",               0, A_COUNTER, N_OF(A_COUNTER) },
    { "elec_solar_quantity",        0, A_COUNTER, N_OF(A_COUNTER) },
    { "water_quantity",             0, A_WATER,   N_OF(A_WATER) },
    { "elec_flow",                  0, A_FLOW,    N_OF(A_FLOW) },
    { "elec_produ_flow",            0, A_FLOW,    N_OF(A_FLOW) },
    { "elec_solar_flow",            0, A_FLOW,    N_OF(A_FLOW) },
    { "gas_flow",                   0, A_FLOW,    N_OF(A_FLOW) },
    { "water_flow",                 2, A_FLOW,    N_OF(A_FLOW) },
    { "thermstat_boilerChPressure", 2, A_PRESS,   N_OF(A_PRESS) },
    { "thermstat_boilerTemp",       2, A_BOILER,  N_OF(A_BOILER) },
    { "thermstat_boilerRetTemp",    2, A_BOILER,  N_OF(A_BOILER) },
};
#define N_SERIES N_OF(SERIES)

/* Plug counters have names chosen at run time; they get the plug layout. */
#define MAX_PLUGS 12
typedef struct { char name[64]; hs_t * s; } plug_t;

static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;
static hs_t * g_store[N_SERIES];
static plug_t g_plug[MAX_PLUGS];
static int    g_nplug;
static int    g_on = -1;          /* -1 = not checked yet */
static int    g_read_own;         /* B5: hist_read from our own store (file "read_own") */

static int enabled(void) {
    if (g_on < 0) {
        struct stat st;
        g_on = stat(HIST_DIR "/enabled", &st) == 0;
        if (g_on) fprintf(stderr, "[hist-shadow] on: own history store in " HIST_DIR "\n");
        g_read_own = g_on && stat(HIST_DIR "/read_own", &st) == 0;
        if (g_read_own) fprintf(stderr, "[hist-shadow] read_own: statistics are read from the own store\n");
    }
    return g_on;
}

static int find_series(const char * name) {
    for (int i = 0; i < N_SERIES; i++) if (!strcmp(SERIES[i].name, name)) return i;
    return -1;
}

static int safe_name(const char * n) {
    if (!n || !n[0] || strlen(n) > 63) return 0;   /* plug loggers are ~50 characters */
    for (const char * c = n; *c; c++)
        if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '_' || *c == '-'))
            return 0;
    return 1;
}

/* Room for a new store file: its full size (it is created at that size)
 * plus a margin for the rest of the Toon. A Toon 1 has ~12 MB free on the
 * volume /mnt/data shares with the system. */
#define FREE_MARGIN (5L * 1024 * 1024)
static int room_for(const hs_arch_def_t * a, int n, const char * name) {
    long need = 512;
    for (int i = 0; i < n; i++) need += (long)a[i].nbins * 4;
    struct statvfs v;
    if (statvfs(HIST_DIR, &v) != 0) return 1;                  /* unknown: let hs_open try */
    long long avail = (long long)v.f_bavail * (long long)v.f_frsize;
    if (avail >= need + FREE_MARGIN) return 1;
    static int warned;
    if (warned++ < 5)
        fprintf(stderr, "[hist-shadow] %s: not created, %lld KB free and %ld KB needed (+%ld KB kept free)\n",
                name, avail / 1024, need / 1024, FREE_MARGIN / 1024);
    return 0;
}

/* The store of a named series, opened on first use (g_mtx held). */
static hs_t * store_for(const char * name, int plug_ok) {
    char path[160];
    int i = find_series(name);
    if (i >= 0) {
        if (!g_store[i]) {
            snprintf(path, sizeof path, HIST_DIR "/%s.fth", name);
            if (access(path, F_OK) != 0 && !room_for(SERIES[i].a, SERIES[i].na, name)) return NULL;
            g_store[i] = hs_open(path, SERIES[i].scale, SERIES[i].a, SERIES[i].na);
            if (!g_store[i]) fprintf(stderr, "[hist-shadow] cannot open %s\n", path);
        }
        return g_store[i];
    }
    if (!plug_ok || !safe_name(name)) return NULL;
    for (int k = 0; k < g_nplug; k++) if (!strcmp(g_plug[k].name, name)) return g_plug[k].s;
    if (g_nplug == MAX_PLUGS) return NULL;
    snprintf(path, sizeof path, HIST_DIR "/%s.fth", name);
    if (access(path, F_OK) != 0 && !room_for(A_PLUG, N_OF(A_PLUG), name)) return NULL;
    hs_t * s = hs_open(path, 0, A_PLUG, N_OF(A_PLUG));
    if (!s) return NULL;
    snprintf(g_plug[g_nplug].name, sizeof g_plug[0].name, "%s", name);
    g_plug[g_nplug++].s = s;
    return s;
}

/* ---- copies of what FreeToon writes to hcb_rrd ----------------------- */
void hist_shadow_write(const char * series, const char * res, const hist_pt_t * pts, int n) {
    if (!enabled() || !series || series[0] == '@' || !res || n <= 0) return;
    int plug = !strcmp(res, "1monthhour") || !strcmp(res, "1yearday");
    pthread_mutex_lock(&g_mtx);
    hs_t * s = store_for(series, plug);
    if (s)
        for (int k = 0; k < n; k++)
            if (!isnan(pts[k].v)) hs_put(s, res, pts[k].ts, pts[k].v);
    pthread_mutex_unlock(&g_mtx);
}

/* ---- feeding what hcb_rrd samples by itself ------------------------- */
static void add(const char * name, long now, double v) {
    if (isnan(v)) return;
    pthread_mutex_lock(&g_mtx);
    hs_t * s = store_for(name, 0);
    if (s) hs_add(s, now, v);
    pthread_mutex_unlock(&g_mtx);
}

/* What hcb_rrd samples by itself: each stock logger names a device, a
 * service and a state variable (deviceUuid / deviceSvc / deviceVar in its
 * config); hcb_rrd queries that over BoxTalk. On a Toon with a meter adapter
 * the devices are hdrv_p1's output devices ("elec_house_nt", ...), not the
 * Z-Wave devices. We send the same QueryStateVariable once a minute and
 * store the answer (hist_shadow_on_response, matched by request id).
 * Earlier tries: happ_pwrusage's meterReading (changes only now and then)
 * and hdrv_zwave's device list (other devices than the loggers follow).
 * A logger set to "placeholder" (a P1 source: FreeToon writes it, which
 * reaches us through hist_shadow_write) or without a device gives nothing,
 * as in hcb_rrd. */
static const char * const DEVICE_FED[] = {
    "elec_quantity_nt", "elec_quantity_lt", "elec_quantity_nt_produ", "elec_quantity_lt_produ",
    "elec_quantity", "gas_quantity", "elec_solar_quantity", "water_quantity",
    "elec_flow", "elec_produ_flow", "elec_solar_flow", "gas_flow", "water_flow",
};
#define N_DEVICE_FED N_OF(DEVICE_FED)
#define DEVMAP_REFRESH_S 600
#define ANSWER_MAX_S     50        /* an answer later than this is dropped */

typedef struct {
    char dev[48], svc[48], var[48];     /* dev "" = not sampled */
    char reqid[32];                     /* the open query, "" = none */
    long asked;
} src_t;
static src_t g_src[N_DEVICE_FED];
static long  g_src_at;
static pthread_mutex_t g_src_mtx = PTHREAD_MUTEX_INITIALIZER;
static int   g_answers_logged;

static void refresh_sources(long now) {
    if (g_src_at && now - g_src_at < DEVMAP_REFRESH_S) return;
    g_src_at = now;
    char line[900];
    int o = 0;
    for (int i = 0; i < N_DEVICE_FED; i++) {
        char d[96] = "", sv[96] = "", v[96] = "";
        int rc = rrd_logger_source(DEVICE_FED[i], d, sizeof d, sv, sizeof sv, v, sizeof v);
        if (rc != 0 || !strcmp(d, "placeholder") || strlen(d) >= sizeof g_src[0].dev ||
            !sv[0] || strlen(sv) >= sizeof g_src[0].svc || !v[0] || strlen(v) >= sizeof g_src[0].var)
            d[0] = 0;
        if (rc == 0 && o < (int)sizeof line - 100)
            o += snprintf(line + o, sizeof line - (size_t)o, " %s=%.8s/%s", DEVICE_FED[i],
                          d[0] ? d : "-", d[0] ? v : "");
        pthread_mutex_lock(&g_src_mtx);
        snprintf(g_src[i].dev, sizeof g_src[i].dev, "%s", d);
        snprintf(g_src[i].svc, sizeof g_src[i].svc, "%s", sv);
        snprintf(g_src[i].var, sizeof g_src[i].var, "%s", v);
        pthread_mutex_unlock(&g_src_mtx);
    }
    fprintf(stderr, "[hist-shadow] sampling:%s\n", o ? line : " none");
}

/* "requestid" attribute of the answer, or its <requestId> element. */
static int response_reqid(const char * xml, char * out, size_t n) {
    const char * p = strstr(xml, "requestid=\"");
    const char * e;
    if (p) { p += 11; e = strchr(p, '"'); }
    else if ((p = strstr(xml, "<requestId>")) != NULL) { p += 11; e = strchr(p, '<'); }
    else return 0;
    if (!e || (size_t)(e - p) >= n) return 0;
    snprintf(out, n, "%.*s", (int)(e - p), p);
    return 1;
}

int hist_shadow_on_response(const char * xml) {
    if (g_on != 1 || !xml) return 0;
    char rid[32];
    if (!response_reqid(xml, rid, sizeof rid)) return 0;
    int idx = -1;
    char var[48] = "";
    long now = (long)time(NULL);
    pthread_mutex_lock(&g_src_mtx);
    for (int i = 0; i < N_DEVICE_FED && idx < 0; i++)
        if (g_src[i].reqid[0] && !strcmp(g_src[i].reqid, rid)) {
            idx = i;
            snprintf(var, sizeof var, "%s", g_src[i].var);
            g_src[i].reqid[0] = 0;
            if (now - g_src[i].asked > ANSWER_MAX_S) idx = -2;     /* too late */
        }
    pthread_mutex_unlock(&g_src_mtx);
    if (idx == -1) return 0;                      /* not ours */
    if (idx == -2) return 1;
    /* <Var>value</Var>; NaN / empty = no value */
    char open[64];
    snprintf(open, sizeof open, "<%s>", var);
    const char * p = strstr(xml, open);
    double v = NAN;
    if (p) {
        char * e;
        p += strlen(open);
        v = strtod(p, &e);
        if (e == p) v = NAN;
    }
    if (g_answers_logged < 3 && ++g_answers_logged)
        fprintf(stderr, "[hist-shadow] answer %s = %s\n", DEVICE_FED[idx], isnan(v) ? "no value" : "ok");
    if (!isnan(v)) add(DEVICE_FED[idx], now, v);
    return 1;
}

/* Devices also send their values as notifications on the bus (the meter
 * adapter's power every few seconds); hcb_rrd takes those, so a 5-minute
 * average is built from all of them, not from one query a minute. */
void hist_shadow_on_notify(const char * src_uuid, const char * xml) {
    if (g_on != 1 || !src_uuid || !src_uuid[0] || !xml) return;
    int idx[N_DEVICE_FED], n = 0;
    char var[N_DEVICE_FED][48];
    pthread_mutex_lock(&g_src_mtx);
    for (int i = 0; i < N_DEVICE_FED; i++)
        if (g_src[i].dev[0] && !strcmp(g_src[i].dev, src_uuid)) {
            idx[n] = i;
            snprintf(var[n], sizeof var[n], "%s", g_src[i].var);
            n++;
        }
    pthread_mutex_unlock(&g_src_mtx);
    long now = (long)time(NULL);
    for (int k = 0; k < n; k++) {
        char open[64];
        snprintf(open, sizeof open, "<%.48s>", var[k]);
        const char * p = strstr(xml, open);
        if (!p) continue;
        char * e;
        p += strlen(open);
        double v = strtod(p, &e);
        if (e != p && !isnan(v)) add(DEVICE_FED[idx[k]], now, v);
    }
}

static void feed(long now) {
    /* FreeToon's own Z-Wave driver: no Eneco device answers a query; the
     * meter adapter's values come from the driver into meter_state
     * (meteradapter_own.c). Counters in Wh / litres, power in W, as the
     * hcb_rrd loggers. (gas_flow is left out: its unit is not known yet.) */
    if (zwave_own_driver()) {
        if (meter_state.reading_elec_normal_wh > 0) add("elec_quantity_nt", now, meter_state.reading_elec_normal_wh);
        if (meter_state.reading_elec_low_wh > 0)    add("elec_quantity_lt", now, meter_state.reading_elec_low_wh);
        if (meter_state.reading_prod_normal_wh >= 0 && meter_state.reading_elec_normal_wh > 0)
            add("elec_quantity_nt_produ", now, meter_state.reading_prod_normal_wh);
        if (meter_state.reading_prod_low_wh >= 0 && meter_state.reading_elec_low_wh > 0)
            add("elec_quantity_lt_produ", now, meter_state.reading_prod_low_wh);
        if (meter_state.reading_gas_l > 0) add("gas_quantity", now, meter_state.reading_gas_l);
        if (meter_state.connected) add("elec_flow", now, meter_state.power_w);
    } else {
    refresh_sources(now);
    for (int i = 0; i < N_DEVICE_FED; i++) {
        src_t q;
        pthread_mutex_lock(&g_src_mtx);
        q = g_src[i];
        pthread_mutex_unlock(&g_src_mtx);
        if (!q.dev[0]) continue;
        /* our own request id, registered before sending: a fast device can
         * answer before boxtalk_query_var returns */
        static unsigned seq;
        char rid[32];
        snprintf(rid, sizeof rid, "hs%d-%u", (int)getpid(), ++seq);
        pthread_mutex_lock(&g_src_mtx);
        snprintf(g_src[i].reqid, sizeof g_src[i].reqid, "%s", rid);
        g_src[i].asked = now;
        pthread_mutex_unlock(&g_src_mtx);
        if (boxtalk_query_var(q.dev, q.svc, q.var, rid) != 0) {
            pthread_mutex_lock(&g_src_mtx);
            g_src[i].reqid[0] = 0;
            pthread_mutex_unlock(&g_src_mtx);
        }
    }
    }
    /* the boiler, as hcb_rrd's thermstat_* loggers sample it */
    if (toon_state.water_pressure > 0.05f) add("thermstat_boilerChPressure", now, toon_state.water_pressure);
    if (toon_state.boiler_out_temp > 0.0f) add("thermstat_boilerTemp", now, toon_state.boiler_out_temp);
    if (toon_state.boiler_in_temp > 0.0f)  add("thermstat_boilerRetTemp", now, toon_state.boiler_in_temp);
}

static void flush_all(void) {
    pthread_mutex_lock(&g_mtx);
    for (int i = 0; i < N_SERIES; i++) if (g_store[i]) hs_flush(g_store[i]);
    for (int k = 0; k < g_nplug; k++) hs_flush(g_plug[k].s);
    pthread_mutex_unlock(&g_mtx);
}

/* ---- comparison with hcb_rrd ---------------------------------------- */
static void compare_one(hs_t * s, const char * name, const hs_arch_def_t * a, int scale, long now) {
    enum { CMP_MAX = 1500 };
    /* the closed bins of the last day (for a day archive: the last closed day) */
    long to = now - a->bin_len, from = to - (a->bin_len >= 86400 ? a->bin_len : 86400);
    hist_pt_t * own = malloc(sizeof *own * CMP_MAX), * ref = malloc(sizeof *ref * CMP_MAX);
    if (!own || !ref) { free(own); free(ref); return; }
    int no = hs_read(s, a->name, from, to, CMP_MAX, own);
    int nr = hist_read(name, a->name, from, to, CMP_MAX, ref, HIST_LOCAL | HIST_ENECO);
    if (no < 0 || nr < 0) {
        fprintf(stderr, "[hist-shadow] %s/%s: not compared (own %d, hcb_rrd %d)\n", name, a->name, no, nr);
        free(own); free(ref);
        return;
    }
    /* equal = within one stored unit (1 Wh, 0.01 bar, ...) */
    double unit = 1.0;
    for (int k = 0; k < scale; k++) unit /= 10.0;
    int both = 0, equal = 0, only_own = 0, only_ref = 0;
    double maxdiff = 0, maxrel = 0, sumdiff = 0;
    long worst_ts = 0;
    for (int i = 0, j = 0; i < no || j < nr; ) {
        long ti = i < no ? own[i].ts : 0x7fffffffL, tj = j < nr ? ref[j].ts : 0x7fffffffL;
        if (ti < tj) { if (!isnan(own[i].v)) only_own++; i++; continue; }
        if (tj < ti) { if (!isnan(ref[j].v)) only_ref++; j++; continue; }
        int vo = !isnan(own[i].v), vr = !isnan(ref[j].v);
        if (vo && vr) {
            both++;
            double d = fabs(own[i].v - ref[j].v);
            double rel = d / (fabs(ref[j].v) > 1e-9 ? fabs(ref[j].v) : 1.0);
            if (d <= unit + 1e-9) equal++;
            sumdiff += d;
            if (d > maxdiff) { maxdiff = d; maxrel = rel; worst_ts = tj; }
        } else if (vo) only_own++;
        else if (vr) only_ref++;
        i++; j++;
    }
    if (both || only_own || only_ref)
        fprintf(stderr, "[hist-shadow] %s/%s last 24h: %d bins in both, %d equal; only own %d, only hcb_rrd %d; "
                        "average difference %.3f, largest %.3f (%.1f%%) at %ld\n",
                name, a->name, both, equal, only_own, only_ref, both ? sumdiff / both : 0.0,
                maxdiff, maxrel * 100.0, worst_ts);
    free(own); free(ref);
}

static void compare_all(long now) {
    /* the stores are thread-safe; g_mtx only guards the table, and the
     * comparison reads hcb_rrd over HTTP, so copy the pointers first */
    hs_t * st[N_SERIES + MAX_PLUGS];
    const char * nm[N_SERIES + MAX_PLUGS];
    const hs_arch_def_t * ad[N_SERIES + MAX_PLUGS];
    int na[N_SERIES + MAX_PLUGS], sc[N_SERIES + MAX_PLUGS], n = 0;
    pthread_mutex_lock(&g_mtx);
    for (int i = 0; i < N_SERIES; i++)
        if (g_store[i]) { st[n] = g_store[i]; nm[n] = SERIES[i].name; ad[n] = SERIES[i].a; na[n] = SERIES[i].na; sc[n] = SERIES[i].scale; n++; }
    for (int k = 0; k < g_nplug; k++) { st[n] = g_plug[k].s; nm[n] = g_plug[k].name; ad[n] = A_PLUG; na[n] = N_OF(A_PLUG); sc[n] = 0; n++; }
    pthread_mutex_unlock(&g_mtx);
    for (int k = 0; k < n; k++)
        for (int a = 0; a < na[k]; a++) compare_one(st[k], nm[k], &ad[k][a], sc[k], now);
}

/* ---- B3: one-time import of hcb_rrd's history ----------------------- */
/* Per series: read every archive whole from hcb_rrd, write it into our
 * store, make sure it is on flash, read it back and compare, and only then
 * write the marker <series>.imported. An interrupted import runs again at
 * the next start; writing the same values twice changes nothing. A series
 * hcb_rrd lacks, or that has no value at all, gets no file. */
#define IMPORT_DELAY_S 300      /* after start: let the Toon finish booting */
#define IMPORT_PAUSE_S 5        /* between archives: hcb_rrd is slow on a Toon 1 */

static int import_one(const char * name, int scale, const hs_arch_def_t * defs, int na, int plug) {
    char mark[160];
    snprintf(mark, sizeof mark, HIST_DIR "/%s.imported", name);
    if (access(mark, F_OK) == 0) return 0;
    long now = (long)time(NULL);
    hist_pt_t * pts[HS_MAX_ARCH] = { 0 };
    int npt[HS_MAX_ARCH] = { 0 }, total = 0, missing = 0;
    time_t t0 = time(NULL);
    for (int a = 0; a < na; a++) {
        const hs_arch_def_t * ad = &defs[a];
        int max = ad->nbins + 2;
        pts[a] = malloc(sizeof *pts[a] * (size_t)max);
        if (!pts[a]) { missing = -1; break; }
        int n = hist_read(name, ad->name, now - (long)ad->bin_len * ad->nbins, now, max, pts[a],
                          HIST_LOCAL | HIST_SLOW | HIST_ENECO);
        if (n == HIST_ENOSERIES) { missing++; npt[a] = 0; continue; }
        if (n < 0) {                                     /* hcb_rrd not reachable: try later */
            fprintf(stderr, "[hist-import] %s/%s: hcb_rrd did not answer (%d), next start\n", name, ad->name, n);
            for (int k = 0; k <= a; k++) free(pts[k]);
            return -1;
        }
        npt[a] = n;
        for (int k = 0; k < n; k++) if (!isnan(pts[a][k].v)) total++;
        sleep(IMPORT_PAUSE_S);
    }
    int rc = 0;
    if (missing < 0) rc = -1;
    else if (total > 0) {
        pthread_mutex_lock(&g_mtx);
        hs_t * s = store_for(name, plug);
        pthread_mutex_unlock(&g_mtx);
        if (!s) rc = -1;
        for (int a = 0; a < na && rc == 0; a++)
            for (int k = 0; k < npt[a]; k++)
                if (!isnan(pts[a][k].v)) hs_put(s, defs[a].name, pts[a][k].ts, pts[a][k].v);
        if (rc == 0 && hs_sync(s) != 0) rc = -1;
        /* read back and compare: whole numbers in the store, so allow the
         * rounding of the scale */
        double tol = 0.5;
        for (int k = 0; k < scale; k++) tol /= 10.0;
        int checked = 0, equal = 0;
        for (int a = 0; a < na && rc == 0; a++) {
            const hs_arch_def_t * ad = &defs[a];
            int max = ad->nbins + 2;
            hist_pt_t * back = malloc(sizeof *back * (size_t)max);
            if (!back) { rc = -1; break; }
            int nb = hs_read(s, ad->name, now - (long)ad->bin_len * ad->nbins, now, max, back);
            for (int k = 0, j = 0; k < npt[a]; k++) {
                if (isnan(pts[a][k].v)) continue;
                while (j < nb && back[j].ts < pts[a][k].ts) j++;
                checked++;
                if (j < nb && back[j].ts == pts[a][k].ts && fabs(back[j].v - pts[a][k].v) <= tol + 1e-9) equal++;
            }
            free(back);
        }
        fprintf(stderr, "[hist-import] %s: %d values from hcb_rrd in %ld s; read back %d, equal %d\n",
                name, total, (long)(time(NULL) - t0), checked, equal);
        if (rc == 0 && equal != checked) rc = -1;        /* keep it unmarked: try again next start */
    } else {
        fprintf(stderr, "[hist-import] %s: nothing in hcb_rrd%s\n", name, missing ? " (no such logger)" : "");
    }
    for (int a = 0; a < na; a++) free(pts[a]);
    if (rc == 0) {
        FILE * f = fopen(mark, "w");
        if (f) { fprintf(f, "%ld %d\n", (long)time(NULL), total); fflush(f); fsync(fileno(f)); fclose(f); }
    }
    return rc;
}

static int import_series(int i) {
    return import_one(SERIES[i].name, SERIES[i].scale, SERIES[i].a, SERIES[i].na, 0);
}

static void * import_thread(void * arg) {
    (void)arg;
    sleep(IMPORT_DELAY_S);
    while ((long)time(NULL) < 1600000000L) sleep(60);   /* clock not set yet */
    /* "touch .../reimport": import everything again */
    if (access(HIST_DIR "/reimport", F_OK) == 0) {
        unlink(HIST_DIR "/reimport");
        for (int i = 0; i < N_SERIES; i++) {
            char mark[160];
            snprintf(mark, sizeof mark, HIST_DIR "/%s.imported", SERIES[i].name);
            unlink(mark);
        }
        static char pl[MAX_PLUGS][64];
        int npl = rrd_loggers_with_rra("1monthhour", pl, MAX_PLUGS);
        for (int k = 0; k < npl; k++) {
            char mark[160];
            snprintf(mark, sizeof mark, HIST_DIR "/%.64s.imported", pl[k]);
            if (safe_name(pl[k])) unlink(mark);
        }
    }
    int failed = 0;
    for (int i = 0; i < N_SERIES; i++) if (import_series(i) != 0) failed++;
    /* the plug counters (Z-Wave plugs, HomeWizard sockets): names from
     * hcb_rrd's config, the plug layout (1monthhour + 1yearday) */
    static char plugs[MAX_PLUGS][64];
    int np = rrd_loggers_with_rra("1monthhour", plugs, MAX_PLUGS);
    for (int k = 0; k < np; k++)
        if (safe_name(plugs[k]) && import_one(plugs[k], 0, A_PLUG, N_OF(A_PLUG), 1) != 0) failed++;
    if (failed) fprintf(stderr, "[hist-import] %d series not done, again at the next start\n", failed);
    return NULL;
}

/* ---- the thread ----------------------------------------------------- */
static void * shadow_thread(void * arg) {
    (void)arg;
    long last_flush = (long)time(NULL), last_cmp = last_flush;
    for (;;) {
        sleep(FEED_S);
        long now = (long)time(NULL);
        if (now < 1600000000L) continue;               /* clock not set yet */
        feed(now);
        if (now - last_flush >= FLUSH_S) { flush_all(); last_flush = now; }
        /* B4: what the store writes to flash, once an hour */
        static long last_stat;
        static unsigned long long prev_b, prev_w, prev_s;
        if (!last_stat) last_stat = now;
        if (now - last_stat >= 3600) {
            unsigned long long b, w, sy;
            hs_stats(&b, &w, &sy);
            fprintf(stderr, "[hist-shadow] flash last hour: %llu bytes in %llu writes, %llu fsyncs (since start %llu bytes)\n",
                    b - prev_b, w - prev_w, sy - prev_s, b);
            prev_b = b; prev_w = w; prev_s = sy;
            last_stat = now;
        }
        /* "touch .../compare_now": flush and compare at once (testing) */
        int asked = access(HIST_DIR "/compare_now", F_OK) == 0;
        if (asked) { unlink(HIST_DIR "/compare_now"); flush_all(); }
        if (asked || now - last_cmp >= COMPARE_S) { compare_all(now); last_cmp = now; }
    }
    return NULL;
}

int hist_shadow_start(void) {
    if (!enabled()) return 0;
    if (settings.client_mode) return 0;               /* a client keeps no history */
    pthread_t t;
    if (pthread_create(&t, NULL, shadow_thread, NULL) != 0) return -1;
    pthread_detach(t);
    pthread_t ti;
    if (pthread_create(&ti, NULL, import_thread, NULL) == 0) pthread_detach(ti);
    return 0;
}

/* B5: serve a read from our own store, when "read_own" is switched on and
 * this series has been imported (so its history is complete) and has the
 * archive asked. 1 = served (*n = count), 0 = let hcb_rrd answer. */
int hist_shadow_read(const char * series, const char * res, long from, long to,
                     int max, hist_pt_t * out, int * n) {
    if (g_on != 1 || !g_read_own || !series || series[0] == '@' || !res) return 0;
    if (!safe_name(series)) return 0;
    char mark[160], path[160];
    snprintf(mark, sizeof mark, HIST_DIR "/%s.imported", series);
    snprintf(path, sizeof path, HIST_DIR "/%s.fth", series);
    if (access(mark, F_OK) != 0 || access(path, F_OK) != 0) return 0;
    int plug = !strcmp(res, "1monthhour") || !strcmp(res, "1yearday");
    pthread_mutex_lock(&g_mtx);
    hs_t * s = store_for(series, plug);
    pthread_mutex_unlock(&g_mtx);
    if (!s) return 0;
    int r = hs_read(s, res, from, to, max, out);
    if (r < 0) return 0;                       /* no such archive here: hcb_rrd */
    *n = r;
    return 1;
}

void hist_shadow_stop(void) {
    if (g_on != 1) return;
    pthread_mutex_lock(&g_mtx);
    int n = 0;
    for (int i = 0; i < N_SERIES; i++) if (g_store[i] && hs_checkpoint(g_store[i]) == 0) n++;
    for (int k = 0; k < g_nplug; k++) if (hs_checkpoint(g_plug[k].s) == 0) n++;
    pthread_mutex_unlock(&g_mtx);
    fprintf(stderr, "[hist-shadow] stop: %d series written\n", n);
}

void hist_shadow_compare_now(void) {
    if (!enabled()) return;
    flush_all();
    compare_all((long)time(NULL));
}
