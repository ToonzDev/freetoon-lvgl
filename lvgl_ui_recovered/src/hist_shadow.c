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
 * Reading still comes from hcb_rrd (hist_read), except with the switch file
 * "read_own" for imported series (step B5).
 *
 * On ReToon (hist_own_only, backlog #121 without Eneco) this store is the
 * only one: always on, every series read from and written to it, imported or
 * not. It is fed from FreeToon's own sources instead of BoxTalk, once a
 * minute: the meter readings and power of the energy source (energy.h: the
 * meter adapter through FreeToon's own Z-Wave driver, ESPHome P1, HA), the
 * boiler values from the ReToon bridge (toon_state), and the Z-Wave plug
 * counters from the own driver. A HomeWizard P1 / water meter / sockets and
 * solar write through hist_write, as on stock. No comparison, no import.
 * hist_ready_for_retoon() (stock) checks that the import is complete before
 * the switch, and then switches "read_own" on, so that after a return to the
 * original software the statistics of the ReToon period are read from here.
 * Back on the original software the ReToon period is also written into
 * hcb_rrd once (writeback_retoon), for the Eneco interface.
 */
#include "hist_shadow.h"
#include "hist_store.h"
#include "hist.h"
#include "settings.h"
#include "energy_loggers.h"   /* the source of each value */
#include "i18n.h"
#include "rrd_push.h"
#include "boxtalk.h"
#include "meteradapter.h"
#include "zwave.h"
#include "energy.h"
#include "homewizard.h"
#include "platform.h"
#include "http.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <errno.h>
#include <fcntl.h>
#include <dirent.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/statvfs.h>

#ifndef HIST_DIR
#define HIST_DIR "/mnt/data/freetoon_hist"
#endif
/* A Toon 1 under ReToon mounts the volume that holds the stock /mnt/data at
 * /mnt/data itself (docs/RETOON.md 4.1): the stock folder may then show up
 * one level down. Not verified on a device; used only when HIST_DIR is
 * missing there. */
#define HIST_DIR_T1_RETOON "/mnt/data/mnt/data/freetoon_hist"

int hist_own_only(void) { return platform_is_retoon(); }

/* The store's folder: TOONUI_HIST_DIR (sim / tests), else HIST_DIR. */
static char g_dir[200];
/* once-only set-up without pthread_once (not in the ABI baselines) */
static pthread_mutex_t g_dir_mtx = PTHREAD_MUTEX_INITIALIZER;
static volatile int g_dir_done;
static void dir_init(void) {
    const char * e = getenv("TOONUI_HIST_DIR");
    if (e && *e) snprintf(g_dir, sizeof g_dir, "%s", e);
    else if (hist_own_only() && access(HIST_DIR, F_OK) != 0 && access(HIST_DIR_T1_RETOON, F_OK) == 0)
        snprintf(g_dir, sizeof g_dir, "%s", HIST_DIR_T1_RETOON);
    else snprintf(g_dir, sizeof g_dir, "%s", HIST_DIR);
}
static const char * hdir(void) {
    if (!g_dir_done) {
        pthread_mutex_lock(&g_dir_mtx);
        if (!g_dir_done) { dir_init(); __sync_synchronize(); g_dir_done = 1; }
        pthread_mutex_unlock(&g_dir_mtx);
    }
    return g_dir;
}
/* mkdir -p through the shell: a direct mkdir() would import mkdir@GLIBC_2.4,
 * which is not in the ABI baselines (see 6ab5c24). Paths are FreeToon's own
 * (no quotes); 0 = the folder exists. */
static int mkdir_p(const char * dir) {
    if (!dir || !dir[0] || strchr(dir, '\'')) return -1;
    struct stat st;
    if (stat(dir, &st) == 0 && S_ISDIR(st.st_mode)) return 0;
    char cmd[400];
    snprintf(cmd, sizeof cmd, "mkdir -p '%s' 2>/dev/null", dir);
    if (system(cmd) != 0) return -1;
    return (stat(dir, &st) == 0 && S_ISDIR(st.st_mode)) ? 0 : -1;
}
#define FEED_S      60
#define FLUSH_S     600
#define COMPARE_S   (6 * 3600)

/* ---- the series and their archives (design table) ------------------- */
/* { archive name, bin length in s, bins, consolidation }: the bins cover the
 * name's period (5yrhours = 5 x 8766 h = 43830); 4 bytes per bin on flash. */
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
static volatile int g_on = -1;    /* -1 = not checked yet */
static int    g_read_own;         /* B5: hist_read from our own store (file "read_own") */
static pthread_mutex_t g_on_mtx = PTHREAD_MUTEX_INITIALIZER;

static void on_init(void) {
    struct stat st;
    char p[260];
    if (hist_own_only()) {           /* ReToon: the only store, always on */
        mkdir_p(hdir());
        g_read_own = 1;
        g_on = 1;
        fprintf(stderr, "[hist-shadow] ReToon: the own history store in %s is the only one\n", hdir());
        return;
    }
    snprintf(p, sizeof p, "%s/enabled", hdir());
    int on = stat(p, &st) == 0;
    if (on) fprintf(stderr, "[hist-shadow] on: own history store in %s\n", hdir());
    snprintf(p, sizeof p, "%s/read_own", hdir());
    g_read_own = on && stat(p, &st) == 0;
    if (g_read_own) fprintf(stderr, "[hist-shadow] read_own: statistics are read from the own store\n");
    g_on = on;
}

static int enabled(void) {
    if (g_on < 0) {
        pthread_mutex_lock(&g_on_mtx);
        if (g_on < 0) on_init();
        pthread_mutex_unlock(&g_on_mtx);
    }
    return g_on == 1;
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
static volatile int g_no_room;    /* a store file was not made for lack of room */
static int room_for(const hs_arch_def_t * a, int n, const char * name) {
    long need = 512;
    for (int i = 0; i < n; i++) need += (long)a[i].nbins * 4;
    struct statvfs v;
    if (statvfs(hdir(), &v) != 0) return 1;                    /* unknown: let hs_open try */
    long long avail = (long long)v.f_bavail * (long long)v.f_frsize;
    if (avail >= need + FREE_MARGIN) return 1;
    g_no_room = 1;
    static int warned;
    if (warned++ < 5)
        fprintf(stderr, "[hist-shadow] %s: not created, %lld KB free and %ld KB needed (+%ld KB kept free)\n",
                name, avail / 1024, need / 1024, FREE_MARGIN / 1024);
    return 0;
}

/* On ReToon every series the store keeps is complete in the own store: what
 * existed before was imported (hist_ready_for_retoon), anything else is new
 * there. Mark it as such (the same "<series>.imported" marker), so after a
 * return to the original software read_own serves it from the own store too
 * and its ReToon period does not show as a gap (user question 2026-12-10). */
static void mark_own_on_retoon(const char * name) {
    if (!hist_own_only()) return;
    char mark[320];
    snprintf(mark, sizeof mark, "%s/%s.imported", hdir(), name);
    if (access(mark, F_OK) == 0) return;
    FILE * f = fopen(mark, "w");
    if (!f) return;
    fprintf(f, "retoon %ld\n", (long)time(NULL));        /* not imported: kept since this time */
    fclose(f);
    fprintf(stderr, "[hist-shadow] %s: new on ReToon, marked as the own store's series\n", name);
}

/* The store of a named series, opened on first use (g_mtx held). */
static hs_t * store_for(const char * name, int plug_ok) {
    char path[300];
    int i = find_series(name);
    if (i >= 0) {
        if (!g_store[i]) {
            snprintf(path, sizeof path, "%s/%s.fth", hdir(), name);
            if (access(path, F_OK) != 0 && !room_for(SERIES[i].a, SERIES[i].na, name)) return NULL;
            g_store[i] = hs_open(path, SERIES[i].scale, SERIES[i].a, SERIES[i].na);
            if (!g_store[i]) fprintf(stderr, "[hist-shadow] cannot open %s\n", path);
            else mark_own_on_retoon(name);
        }
        return g_store[i];
    }
    if (!plug_ok || !safe_name(name)) return NULL;
    for (int k = 0; k < g_nplug; k++) if (!strcmp(g_plug[k].name, name)) return g_plug[k].s;
    if (g_nplug == MAX_PLUGS) return NULL;
    snprintf(path, sizeof path, "%s/%s.fth", hdir(), name);
    if (access(path, F_OK) != 0 && !room_for(A_PLUG, N_OF(A_PLUG), name)) return NULL;
    hs_t * s = hs_open(path, 0, A_PLUG, N_OF(A_PLUG));
    if (!s) return NULL;
    mark_own_on_retoon(name);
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

static void feed_own(long now);

/* Water from the meter adapter (own Z-Wave driver), through energy.h's one
 * water source: water_quantity in litres, water_flow in L/min, as hcb_rrd's
 * loggers and homewizard.c. A HomeWizard / ToonWater meter writes those
 * series itself (homewizard.c), and on stock hcb_rrd samples Eneco's own
 * water reader: only the adapter is fed here. */
static void feed_water(long now) {
    if (water_source() != WATER_SRC_ADAPTER) return;
    double m3 = water_raw_m3();
    if (m3 > 0) add("water_quantity", now, m3 * 1000.0);
    add("water_flow", now, water_now_lpm());
}

static void retoon_pending_mark(long now);
static void feed(long now) {
    if (hist_own_only()) {
        feed_own(now);                     /* ReToon: no BoxTalk */
        retoon_pending_mark(now);          /* the start of the ReToon period, once */
    } else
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
        feed_water(now);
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

static volatile int g_import_running;   /* the import thread is busy */
static volatile int g_import_unreach;   /* hcb_rrd did not answer during the last run */
/* The last finished run left series not imported (other than hcb_rrd not
 * answering): how many and which, for hist_ready_for_retoon's message (g_imp_mtx).
 * A forum report (2026-12-17) showed "12 van 16" for good: the run had ended
 * with 4 failures, but the screen kept saying it was busy and started a new
 * run every 5 s. */
static int  g_import_failed_n;
static char g_import_failed[200];

/* A series' marker: 0 = none, 1 = imported from hcb_rrd, 2 = kept on ReToon
 * since *since ("retoon <time>", mark_own_on_retoon): complete in the own
 * store from that time on, but anything hcb_rrd has from before was never
 * imported. read_own serves both; on the original software a 2 is imported
 * once more, for the time before *since only. */
static int marker_state(const char * name, long * since) {
    char mark[300], word[16] = "";
    long t = 0;
    snprintf(mark, sizeof mark, "%s/%s.imported", hdir(), name);
    FILE * f = fopen(mark, "r");
    if (!f) return 0;
    int got = fscanf(f, "%15s %ld", word, &t);
    fclose(f);
    if (got >= 1 && !strcmp(word, "retoon")) {
        if (since) *since = got == 2 ? t : 0;
        return 2;
    }
    return 1;
}

static int import_one(const char * name, int scale, const hs_arch_def_t * defs, int na, int plug) {
    char mark[300];
    snprintf(mark, sizeof mark, "%s/%s.imported", hdir(), name);
    long cutoff = 0;                                     /* 0 = all of hcb_rrd */
    int ms = marker_state(name, &cutoff);
    if (ms == 1) return 0;
    if (ms == 2) {
        if (hist_own_only() || cutoff <= 0) return 0;    /* on ReToon there is no hcb_rrd */
        fprintf(stderr, "[hist-import] %s: kept on ReToon since %ld; importing what hcb_rrd has from before\n",
                name, cutoff);
    } else {
        cutoff = 0;
    }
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
            g_import_unreach = 1;
            for (int k = 0; k <= a; k++) free(pts[k]);
            return -1;
        }
        /* after ReToon: only the time before the series was kept there (a
         * value hcb_rrd may have put in that period is not ours to import) */
        if (cutoff > 0) {
            int m = 0;
            for (int k = 0; k < n; k++) if (pts[a][k].ts < cutoff) pts[a][m++] = pts[a][k];
            n = m;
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
        if (rc == 0 && hs_sync(s) != 0) {
            rc = -1;                                     /* e.g. a full data partition (UBIFS on a Toon 1) */
            fprintf(stderr, "[hist-import] %s: writing the store failed (%s)\n", name, strerror(errno));
        } else if (!s) {
            fprintf(stderr, "[hist-import] %s: no store file (cannot create or open it)\n", name);
        }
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
            /* the whole archive, not a range: a ranged read shows the open
             * bin (the one the minute feed is filling) as empty, as hcb_rrd
             * does, so an imported value that landed in it never compared
             * equal and the series stayed unimported at every run (suspected
             * for a forum report, "12 van 16", 2026-12-17). max >= nbins, so
             * nothing is thinned out. */
            int nb = hs_read(s, ad->name, 0, 0, max, back);
            for (int k = 0, j = 0; k < npt[a]; k++) {
                if (isnan(pts[a][k].v)) continue;
                while (j < nb && back[j].ts < pts[a][k].ts) j++;
                /* the newest bin may still be filling (the minute feed writes
                 * into it): its value can have moved on since; not compared */
                if (j == nb - 1 && back[j].ts == pts[a][k].ts) continue;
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

/* ---- the ReToon period back into hcb_rrd (user request 2026-12-17) -----
 * hcb_rrd does not run on ReToon. Back on the original software it does not
 * leave the period empty: it repeats the last value until it runs again
 * (seen on .16, 2026-12-09/10), so the Eneco interface (qt-gui) shows a flat
 * line and then the whole period's usage in one bin. FreeToon's own store
 * has the real values (it was the only store on ReToon).
 *
 * On ReToon: the file "retoon_pending" gets the start of the period
 * ("start <time> tries 0"), once, until the write-back has run.
 * On the original software (after the import): every value the own store
 * has from that start until this boot is written into hcb_rrd (hist_write:
 * an existing bin is overwritten), series by series, archive by archive.
 * Empty bins are skipped, so a time the own store was not fed (e.g. qt-gui
 * ran instead of FreeToon) keeps what hcb_rrd recorded itself. An archive
 * or series hcb_rrd lacks is skipped. When hcb_rrd does not answer, the file
 * stays (tries + 1) and the next start tries again; after WB_MAX_TRIES it is
 * given up. Several ReToon starts in a row (Always start ReToon) count as
 * one period: the file is only written when absent.
 *
 * Afterwards the period is checked (#183): on a real Toon the gas per day
 * had the old reading again for every day of the period, while the gas per
 * hour and the electricity were right. Probably hcb_rrd repeats its last
 * value over the gap when the first new reading comes, and for gas that can
 * be after the write-back. So the file stays, with the end of the period,
 * and 1, 3, 6, 12 and 24 hours later the hours and days of the meters are
 * compared; what differs is written again. Then the file goes. */
#define WB_FILE      "retoon_pending"
#define WB_MAX_TRIES 5
static const int WB_CHECK_H[] = { 1, 3, 6, 12, 24 };
#define WB_CHECKS    N_OF(WB_CHECK_H)

/* "start S tries T" = to be written back; with " end E wrote W checks C" =
 * written back at W, C of the checks done. */
typedef struct { long start; int tries; long end, wrote; int checks; } wb_t;

static void wb_path(char * p, size_t n) { snprintf(p, n, "%s/%s", hdir(), WB_FILE); }
static long boot_time(void);

static int wb_load(wb_t * w) {                         /* 1 = there is a file */
    char p[300];
    memset(w, 0, sizeof *w);
    wb_path(p, sizeof p);
    FILE * f = fopen(p, "r");
    if (!f) return 0;
    int got = fscanf(f, "start %ld tries %d end %ld wrote %ld checks %d", &w->start, &w->tries, &w->end, &w->wrote, &w->checks);
    fclose(f);
    if (got < 1) w->start = 0;
    if (got < 5) { w->end = w->wrote = 0; w->checks = 0; }
    return 1;
}

static int wb_save(const wb_t * w) {
    char p[300];
    wb_path(p, sizeof p);
    FILE * f = fopen(p, "w");
    if (!f) return -1;
    fprintf(f, "start %ld tries %d", w->start, w->tries);
    if (w->end) fprintf(f, " end %ld wrote %ld checks %d", w->end, w->wrote, w->checks);
    fputc('\n', f);
    fflush(f); fsync(fileno(f));
    fclose(f);
    return 0;
}

/* The start is when this Toon started up on ReToon (not FreeToon's first
 * minute): the same for a fresh switch, and for a Toon that was on ReToon
 * before this FreeToon version it covers at least the current ReToon run. */
static void retoon_pending_mark(long now) {
    static int done;
    if (done || !hist_own_only()) return;
    wb_t w;
    if (wb_load(&w)) {
        if (w.end) {                                   /* back on ReToon before the checks were done: */
            w.end = 0; w.tries = 0;                    /* the whole period once more, from its start */
            if (wb_save(&w) != 0) return;
        }
        done = 1;
        return;
    }
    long start = boot_time();
    if (start < 1600000000L || start > now) start = now;   /* unknown: from now */
    w.start = start;
    if (wb_save(&w) != 0) return;                      /* read-only right now: next minute */
    done = 1;
    fprintf(stderr, "[hist-wb] ReToon period starts %ld: written back to hcb_rrd on the original software\n", start);
}

/* this boot's start (the end of the ReToon period), 0 = unknown */
static long boot_time(void) {
    const char * e = getenv("TOONUI_BOOT_TIME");       /* host test */
    if (e && *e) return atol(e);
    FILE * f = fopen("/proc/uptime", "r");
    double up = 0;
    if (!f) return 0;
    int ok = fscanf(f, "%lf", &up) == 1;
    fclose(f);
    return ok && up > 0 ? (long)time(NULL) - (long)up : 0;
}

static void wb_pause(void) {                           /* hcb_rrd is slow on a Toon 1 */
    if (!getenv("TOONUI_BOOT_TIME")) sleep(1);         /* (not in the host test) */
}

/* One series: its archives' own values in [from, to] into hcb_rrd. Returns
 * the number written, or -1 when hcb_rrd did not answer. *refused counts the
 * archives hcb_rrd refused (no such logger / archive). */
static int writeback_one(const char * name, const hs_arch_def_t * defs, int na,
                         long from, long to, int * refused) {
    int total = 0;
    for (int a = 0; a < na; a++) {
        const hs_arch_def_t * ad = &defs[a];
        /* only what this archive still covers (a long period would make
         * the 1-minute archives far bigger than they are) */
        long oldest = (long)time(NULL) - (long)ad->bin_len * ad->nbins;
        long af = from > oldest ? from : oldest;
        if (af >= to) continue;
        int max = (int)((to - af) / ad->bin_len) + 5;
        hist_pt_t * pts = malloc(sizeof *pts * (size_t)(max + 1));
        if (!pts) return -1;
        /* one bin earlier: a ranged read leaves out the bin that `af` is in,
         * and the day of the switch to ReToon was closed on ReToon */
        int n = hist_shadow_own_read(name, ad->name, af - ad->bin_len, to, max, pts, 0);
        int m = 0;
        for (int k = 0; k < n; k++)                    /* values only, inside the period */
            if (!isnan(pts[k].v) && pts[k].ts >= af && pts[k].ts <= to) pts[m++] = pts[k];
        /* a ranged read shows the open bin as empty (as hcb_rrd does); the
         * last bin of the ReToon period is often still open: take it from
         * the newest value */
        hist_pt_t last;
        if (hist_shadow_own_read(name, ad->name, 0, 0, 1, &last, 0) == 1 && !isnan(last.v) &&
            last.ts >= af && last.ts <= to && (m == 0 || pts[m - 1].ts < last.ts))
            pts[m++] = last;
        if (m > 0) {
            int w = hist_write(name, ad->name, pts, m);
            if (w == HIST_EUNREACH) { free(pts); return -1; }
            if (w < 0) {
                (*refused)++;
                fprintf(stderr, "[hist-wb] %s/%s: hcb_rrd refused (%d), skipped\n", name, ad->name, w);
            } else {
                total += w;
            }
            wb_pause();
        }
        free(pts);
    }
    return total;
}

static void writeback_retoon(void) {
    if (hist_own_only()) return;
    char p[300];
    wb_path(p, sizeof p);
    wb_t st;
    if (!wb_load(&st) || st.end) return;               /* nothing, or written back already: wb_check */
    long start = st.start, end = boot_time();
    if (start < 1600000000L || end <= start) {
        fprintf(stderr, "[hist-wb] %s unusable (start %ld, boot %ld): removed\n", p, start, end);
        unlink(p);
        return;
    }
    time_t t0 = time(NULL);
    int written = 0, refused = 0, unreach = 0;
    for (int i = 0; i < N_SERIES && !unreach; i++) {
        int w = writeback_one(SERIES[i].name, SERIES[i].a, SERIES[i].na, start, end, &refused);
        if (w < 0) unreach = 1; else written += w;
    }
    static char pn[MAX_PLUGS][64], pd[MAX_PLUGS][48];
    int np = unreach ? 0 : hist_own_plugs(pn, pd, MAX_PLUGS);
    for (int k = 0; k < np && !unreach; k++) {
        int w = writeback_one(pn[k], A_PLUG, N_OF(A_PLUG), start, end, &refused);
        if (w < 0) unreach = 1; else written += w;
    }
    if (unreach && ++st.tries < WB_MAX_TRIES) {
        wb_save(&st);
        fprintf(stderr, "[hist-wb] hcb_rrd did not answer: ReToon period written back at the next start "
                        "(try %d of %d; %d values so far)\n", st.tries, WB_MAX_TRIES, written);
        return;
    }
    st.end = end; st.wrote = (long)time(NULL); st.checks = 0;
    if (unreach || wb_save(&st) != 0) unlink(p);
    fprintf(stderr, "[hist-wb] ReToon period %ld..%ld %s: %d values into hcb_rrd in %ld s, %d archives "
                    "hcb_rrd does not have\n", start, end, unreach ? "given up" : "written back",
            written, (long)(time(NULL) - t0), refused);
}

/* One archive of a meter: our own closed bins in (from, to] next to those of
 * hcb_rrd; the ones that differ are written again. The number written, or -1
 * when hcb_rrd did not answer. */
static int wb_check_one(const char * name, const hs_arch_def_t * ad, long from, long to) {
    enum { N = 1000 };
    int fixed = 0, seen = 0;
    long oldest = (long)time(NULL) - (long)ad->bin_len * (ad->nbins - 1);
    if (from < oldest) from = oldest;
    hist_pt_t * own = malloc(sizeof *own * (N + 4)), * ref = malloc(sizeof *ref * (N + 4));
    if (!own || !ref) { free(own); free(ref); return 0; }
    for (long a = from; a < to; a += (long)ad->bin_len * N) {
        long b = a + (long)ad->bin_len * N;
        if (b > to) b = to;
        /* one bin earlier, see writeback_one; a < time <= b */
        int no = hist_shadow_own_read(name, ad->name, a - ad->bin_len, b, N + 3, own, 0);
        if (no <= 0) continue;                         /* not kept here */
        int nr = hist_read(name, ad->name, a - ad->bin_len, b, N + 3, ref, HIST_LOCAL | HIST_ENECO | HIST_SLOW);
        if (nr == HIST_EUNREACH) { fixed = -1; break; }
        if (nr < 0) break;                             /* hcb_rrd does not have it */
        int m = 0;
        for (int i = 0, j = 0; i < no; i++) {
            if (isnan(own[i].v) || own[i].ts <= a || own[i].ts > b) continue;
            while (j < nr && ref[j].ts < own[i].ts) j++;
            seen++;
            if (j < nr && ref[j].ts == own[i].ts && !isnan(ref[j].v) && fabs(ref[j].v - own[i].v) <= 1.0) continue;
            own[m++] = own[i];
        }
        if (!m) continue;
        int w = hist_write(name, ad->name, own, m);
        if (w == HIST_EUNREACH) { fixed = -1; break; }
        if (w < 0) break;
        fixed += w;
        wb_pause();
    }
    free(own); free(ref);
    if (fixed > 0)
        fprintf(stderr, "[hist-wb] check: %s/%s: %d of %d values of the ReToon period were different, written again\n",
                name, ad->name, fixed, seen);
    return fixed;
}

/* Every minute on the original software: is one of the checks due? */
static void wb_check(long now) {
    static long not_before;                            /* hcb_rrd did not answer: in an hour */
    wb_t st;
    if (now < not_before || g_import_running || !wb_load(&st) || !st.end) return;
    int due = 0;                                       /* several overdue (the Toon was off): one will do */
    while (due < WB_CHECKS && now - st.wrote >= WB_CHECK_H[due] * 3600L) due++;
    if (due <= st.checks && st.checks < WB_CHECKS) return;
    int fixed = 0, unreach = 0;
    for (int i = 0; i < N_SERIES && !unreach; i++) {
        if (SERIES[i].a != A_COUNTER && SERIES[i].a != A_WATER) continue;   /* the meters */
        for (int a = 0; a < SERIES[i].na && !unreach; a++) {
            int w = wb_check_one(SERIES[i].name, &SERIES[i].a[a], st.start, st.end);
            if (w < 0) unreach = 1; else fixed += w;
        }
    }
    static char pn[MAX_PLUGS][64], pd[MAX_PLUGS][48];
    int np = unreach ? 0 : hist_own_plugs(pn, pd, MAX_PLUGS);
    for (int k = 0; k < np && !unreach; k++)
        for (int a = 0; a < N_OF(A_PLUG) && !unreach; a++) {
            int w = wb_check_one(pn[k], &A_PLUG[a], st.start, st.end);
            if (w < 0) unreach = 1; else fixed += w;
        }
    if (unreach) {
        not_before = now + 3600;
        fprintf(stderr, "[hist-wb] check: hcb_rrd did not answer, again in an hour\n");
        return;
    }
    st.checks = due;
    fprintf(stderr, "[hist-wb] check %d of %d of the ReToon period: %d values written again\n", due, WB_CHECKS, fixed);
    if (due < WB_CHECKS && wb_save(&st) == 0) return;
    char p[300];
    wb_path(p, sizeof p);
    unlink(p);
}

static void write_plug_map(void);
static pthread_mutex_t g_imp_mtx = PTHREAD_MUTEX_INITIALIZER;

/* arg NULL: at start, after IMPORT_DELAY_S; non-NULL: at once (asked by
 * hist_ready_for_retoon). One run at a time. */
static void * import_thread(void * arg) {
    if (!arg) sleep(IMPORT_DELAY_S);
    while ((long)time(NULL) < 1600000000L) sleep(60);   /* clock not set yet */
    pthread_mutex_lock(&g_imp_mtx);
    int busy = g_import_running;
    if (!busy) { g_import_running = 1; g_import_unreach = 0; g_no_room = 0; }
    pthread_mutex_unlock(&g_imp_mtx);
    if (busy) return NULL;
    char p[300];
    /* "touch .../reimport": import everything again */
    snprintf(p, sizeof p, "%s/reimport", hdir());
    if (access(p, F_OK) == 0) {
        unlink(p);
        for (int i = 0; i < N_SERIES; i++) {
            snprintf(p, sizeof p, "%s/%s.imported", hdir(), SERIES[i].name);
            unlink(p);
        }
        static char pl[MAX_PLUGS][64];
        int npl = rrd_loggers_with_rra("1monthhour", pl, MAX_PLUGS);
        for (int k = 0; k < npl; k++) {
            snprintf(p, sizeof p, "%s/%.64s.imported", hdir(), pl[k]);
            if (safe_name(pl[k])) unlink(p);
        }
    }
    int failed = 0;
    char names[sizeof g_import_failed] = "";
    size_t nl = 0;
#define NOTE_FAILED(nm) do { failed++; \
        if (nl < sizeof names - 1) { \
            int w_ = snprintf(names + nl, sizeof names - nl, "%s%s", nl ? ", " : "", (nm)); \
            nl = (w_ > 0 && nl + (size_t)w_ < sizeof names) ? nl + (size_t)w_ : sizeof names - 1; } \
    } while (0)
    for (int i = 0; i < N_SERIES; i++) if (import_series(i) != 0) NOTE_FAILED(SERIES[i].name);
    /* the plug counters (Z-Wave plugs, HomeWizard sockets): names from
     * hcb_rrd's config, the plug layout (1monthhour + 1yearday) */
    static char plugs[MAX_PLUGS][64];
    int np = rrd_loggers_with_rra("1monthhour", plugs, MAX_PLUGS);
    for (int k = 0; k < np; k++)
        if (safe_name(plugs[k]) && import_one(plugs[k], 0, A_PLUG, N_OF(A_PLUG), 1) != 0) NOTE_FAILED(plugs[k]);
#undef NOTE_FAILED
    write_plug_map();               /* which plug is which Z-Wave node, for ReToon */
    if (failed) fprintf(stderr, "[hist-import] %d series not done (%s), again at the next start\n", failed, names);
    writeback_retoon();             /* a ReToon period: into hcb_rrd as well */
    pthread_mutex_lock(&g_imp_mtx);
    g_import_failed_n = failed;
    snprintf(g_import_failed, sizeof g_import_failed, "%s", names);
    g_import_running = 0;
    pthread_mutex_unlock(&g_imp_mtx);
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
        if (hist_own_only()) continue;                  /* ReToon: no hcb_rrd to compare with */
        wb_check(now);                                  /* a ReToon period that was written back */
        /* "touch .../compare_now": flush and compare at once (testing) */
        char p[300];
        snprintf(p, sizeof p, "%s/compare_now", hdir());
        int asked = access(p, F_OK) == 0;
        if (asked) { unlink(p); flush_all(); }
        if (asked || now - last_cmp >= COMPARE_S) { compare_all(now); last_cmp = now; }
    }
    return NULL;
}

static volatile int g_thread_started;

static int start_threads(int import_now) {
    pthread_mutex_lock(&g_imp_mtx);
    int start_feed = !g_thread_started;
    g_thread_started = 1;
    pthread_mutex_unlock(&g_imp_mtx);
    if (start_feed) {
        pthread_t t;
        if (pthread_create(&t, NULL, shadow_thread, NULL) != 0) {
            g_thread_started = 0;
            return -1;
        }
        pthread_detach(t);
    }
    if (hist_own_only()) return 0;                      /* ReToon: nothing to import */
    if (start_feed || import_now) {
        pthread_t ti;
        if (pthread_create(&ti, NULL, import_thread, import_now ? (void *)1 : NULL) == 0) pthread_detach(ti);
    }
    return 0;
}

int hist_shadow_start(void) {
    if (!enabled()) return 0;
    if (settings.client_mode) return 0;               /* a client keeps no history */
    return start_threads(0);
}

/* B5: serve a read from our own store, when "read_own" is switched on and
 * this series has been imported (so its history is complete) and has the
 * archive asked. 1 = served (*n = count), 0 = let hcb_rrd answer. */
int hist_shadow_read(const char * series, const char * res, long from, long to,
                     int max, hist_pt_t * out, int * n) {
    if (g_on != 1 || !g_read_own || !series || series[0] == '@' || !res) return 0;
    if (!safe_name(series)) return 0;
    char mark[300], path[300];
    snprintf(mark, sizeof mark, "%s/%s.imported", hdir(), series);
    snprintf(path, sizeof path, "%s/%s.fth", hdir(), series);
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
    if (!enabled() || hist_own_only()) return;
    flush_all();
    compare_all((long)time(NULL));
}

/* ==== Without Eneco: ReToon (hist_own_only) =============================
 * Our own store is the only one. Reads never make a file; writes make the
 * series' file as on stock (design layouts, the plug layout for the plug
 * archives). */
static int is_plug_res(const char * res) {
    return res && (!strcmp(res, "1monthhour") || !strcmp(res, "1yearday"));
}

/* The store of a series that has a file (g_mtx held); NULL = none. */
static hs_t * store_existing(const char * name) {
    char path[300];
    int i = find_series(name);
    if (i >= 0 && g_store[i]) return g_store[i];
    if (i < 0)
        for (int k = 0; k < g_nplug; k++) if (!strcmp(g_plug[k].name, name)) return g_plug[k].s;
    snprintf(path, sizeof path, "%s/%s.fth", hdir(), name);
    if (access(path, F_OK) != 0) return NULL;
    return store_for(name, i < 0);
}

int hist_shadow_own_read(const char * series, const char * res, long from, long to,
                         int max, hist_pt_t * out, int flags) {
    if (!series || !res || !out || max <= 0) return HIST_EERROR;
    if (flags & HIST_ENECO) return HIST_EUNREACH;           /* there is no hcb_rrd */
    enabled();
    if (series[0] == '@' || !safe_name(series)) return HIST_ENOSERIES;
    pthread_mutex_lock(&g_mtx);
    hs_t * s = store_existing(series);
    pthread_mutex_unlock(&g_mtx);
    if (!s) return HIST_ENOSERIES;
    return hs_read(s, res, from, to, max, out);
}

int hist_shadow_own_write(const char * series, const char * res, const hist_pt_t * pts, int n) {
    if (!series || !res || !pts || n < 0) return HIST_EERROR;
    enabled();
    if (series[0] == '@' || !safe_name(series)) return HIST_ENOSERIES;
    int plug = is_plug_res(res);
    int known = plug || find_series(series) >= 0;
    int w = 0, bad = 0;
    pthread_mutex_lock(&g_mtx);
    hs_t * s = store_for(series, plug);
    if (s)
        for (int k = 0; k < n; k++) {
            if (isnan(pts[k].v)) continue;
            if (hs_put(s, res, pts[k].ts, pts[k].v) == 0) w++; else bad++;
        }
    pthread_mutex_unlock(&g_mtx);
    if (!s) return known ? HIST_EUNREACH : HIST_ENOSERIES;   /* no room / no such series */
    if (!w && bad) return HIST_EERROR;                         /* no such archive */
    return w;
}

int hist_own_has(const char * series) {
    if (!series || !safe_name(series)) return 0;
    enabled();
    char path[300];
    snprintf(path, sizeof path, "%s/%s.fth", hdir(), series);
    return access(path, F_OK) == 0;
}


int hist_own_backup(const char * series, const char * dir) {
    if (!series || !dir || !safe_name(series)) return -1;
    enabled();
    pthread_mutex_lock(&g_mtx);
    hs_t * s = store_existing(series);
    pthread_mutex_unlock(&g_mtx);
    if (!s || hs_sync(s) != 0 || mkdir_p(dir) != 0) return -1;
    char src[300], dst[400];
    snprintf(src, sizeof src, "%s/%s.fth", hdir(), series);
    snprintf(dst, sizeof dst, "%s/%s.fth", dir, series);
    int in = open(src, O_RDONLY), out = in >= 0 ? open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0644) : -1;
    int rc = (in >= 0 && out >= 0) ? 0 : -1;
    char buf[8192];
    ssize_t r;
    while (rc == 0 && (r = read(in, buf, sizeof buf)) != 0) {
        if (r < 0) { if (errno == EINTR) continue; rc = -1; break; }
        for (ssize_t o = 0; o < r; ) {
            ssize_t k = write(out, buf + o, (size_t)(r - o));
            if (k < 0) { if (errno == EINTR) continue; rc = -1; break; }
            o += k;
        }
    }
    if (rc == 0 && fsync(out) != 0) rc = -1;
    if (in >= 0) close(in);
    if (out >= 0 && close(out) != 0) rc = -1;
    if (rc == 0) fprintf(stderr, "[hist] %s backed up to %s\n", series, dir);
    return rc;
}

/* ---- the plug map: which plug counter belongs to which Z-Wave node ----
 * "<name> <node> <device uuid or ->" per line, written on stock after the
 * import from hcb_rrd's config and hdrv_zwave's device list (node 0 = not a
 * Z-Wave plug, e.g. a HomeWizard socket). On ReToon FreeToon's own driver
 * reports plugs by node number only. */
#define PLUG_MAP "plugs.map"

static int node_of_dev(const char * dev, const zwave_node_t * st, int ns) {
    if (!dev || !dev[0]) return 0;
    for (int k = 0; k < ns; k++)
        if (st[k].uuid[0] && !strcmp(st[k].uuid, dev) && st[k].node_id > 0) return st[k].node_id;
    const char * d = strstr(dev, "dev_");                     /* "<host>:dev_10" */
    if (d) { int n = atoi(d + 4); if (n > 0 && n < 233) return n; }
    return 0;
}

static void write_plug_map(void) {
    static char names[MAX_PLUGS][64];
    static zwave_node_t st[ZWAVE_NODE_MAX];
    int n = rrd_loggers_with_rra("1monthhour", names, MAX_PLUGS);
    int ns = zwave_read_status(st, ZWAVE_NODE_MAX);
    if (ns < 0) ns = 0;
    char path[300], tmp[310];
    snprintf(path, sizeof path, "%s/" PLUG_MAP, hdir());
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE * f = fopen(tmp, "w");
    if (!f) return;
    for (int i = 0; i < n; i++) {
        if (!safe_name(names[i])) continue;
        char dev[96] = "";
        rrd_logger_device(names[i], dev, sizeof dev);
        int node = strncmp(names[i], "hw_socket_qtty_", 15) ? node_of_dev(dev, st, ns) : 0;
        int ok = dev[0] != 0;
        for (const char * c = dev; *c; c++) if (*c == ' ' || *c == '\n') ok = 0;
        fprintf(f, "%s %d %s\n", names[i], node, ok ? dev : "-");
    }
    fflush(f);
    fsync(fileno(f));
    if (fclose(f) == 0 && rename(tmp, path) == 0)
        fprintf(stderr, "[hist-import] plug map: %d plug counter(s), %d Z-Wave node(s) known\n", n, ns);
    else unlink(tmp);
}

/* Without a map entry (a store imported before plugs.map existed, as on .16
 * 2026-12-09): happ_smartplug names a plug's counter "plug_elec_qtty_" +
 * its hdrv_zwave uuid without the first character, and FreeToon's own
 * driver keeps that uuid for imported nodes, so counter and node match by
 * the uuid's tail. */
static int eneco_plug_tail_match(const char * logger, const char * uuid) {
    if (strncmp(logger, "plug_elec_qtty_", 15) || !uuid || !uuid[0]) return 0;
    const char * tail = logger + 15;
    size_t lt = strlen(tail), lu = strlen(uuid);
    return lt >= 20 && lu >= lt && !strcmp(uuid + lu - lt, tail);
}

/* The uuid FreeToon's Z-Wave driver gives `node` ("" if unknown). */
static void uuid_of_node(int node, char * out, size_t n) {
    static zwave_node_t st[ZWAVE_NODE_MAX];
    static pthread_mutex_t mtx = PTHREAD_MUTEX_INITIALIZER;
    out[0] = 0;
    pthread_mutex_lock(&mtx);
    int ns = zwave_read_status(st, ZWAVE_NODE_MAX);
    for (int k = 0; k < ns; k++)
        if (st[k].node_id == node) { snprintf(out, n, "%s", st[k].uuid); break; }
    pthread_mutex_unlock(&mtx);
}

/* The name of the plug counter for Z-Wave node `node`: the map, else an
 * Eneco counter in the store that matches the node's uuid, else
 * "smartplug_<node>" (the name plugs.c uses for a plug without one). */
static void plug_name_for_node(int node, char * out, size_t n) {
    char path[300], line[256];
    snprintf(path, sizeof path, "%s/" PLUG_MAP, hdir());
    snprintf(out, n, "smartplug_%d", node);
    FILE * f = fopen(path, "r");
    if (f) {
        int hit = 0;
        while (!hit && fgets(line, sizeof line, f)) {
            char nm[64];
            int nd;
            if (sscanf(line, "%63s %d", nm, &nd) == 2 && nd == node && safe_name(nm)) {
                snprintf(out, n, "%s", nm);
                hit = 1;
            }
        }
        fclose(f);
        if (hit) return;
    }
    char uuid[64];
    uuid_of_node(node, uuid, sizeof uuid);
    if (!uuid[0]) return;
    DIR * d = opendir(hdir());
    if (!d) return;
    struct dirent * e;
    while ((e = readdir(d)) != NULL) {
        size_t l = strlen(e->d_name);
        if (l < 5 || l - 4 >= 64 || strcmp(e->d_name + l - 4, ".fth")) continue;
        char nm[64];
        snprintf(nm, sizeof nm, "%.*s", (int)(l - 4), e->d_name);
        if (safe_name(nm) && eneco_plug_tail_match(nm, uuid)) { snprintf(out, n, "%s", nm); break; }
    }
    closedir(d);
}

static int plug_node_by_name(const char * name) {
    char path[300], line[256];
    snprintf(path, sizeof path, "%s/" PLUG_MAP, hdir());
    if (!strncmp(name, "smartplug_", 10)) return atoi(name + 10);
    int node = 0;
    FILE * f = fopen(path, "r");
    if (f) {
        while (fgets(line, sizeof line, f)) {
            char nm[64];
            int nd;
            if (sscanf(line, "%63s %d", nm, &nd) == 2 && !strcmp(nm, name)) { node = nd; break; }
        }
        fclose(f);
    }
    if (node > 0 || strncmp(name, "plug_elec_qtty_", 15) || !zwave_own_driver()) return node;
    static zwave_node_t st[ZWAVE_NODE_MAX];      /* no map entry: match by uuid tail */
    static pthread_mutex_t mtx = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&mtx);
    int ns = zwave_read_status(st, ZWAVE_NODE_MAX);
    for (int k = 0; k < ns && !node; k++)
        if (st[k].node_id > 0 && eneco_plug_tail_match(name, st[k].uuid)) node = st[k].node_id;
    pthread_mutex_unlock(&mtx);
    return node;
}

static int cmp_name(const void * a, const void * b) { return strcmp((const char *)a, (const char *)b); }

int hist_own_plugs(char names[][64], char devs[][48], int max) {
    enabled();
    DIR * d = opendir(hdir());
    if (!d) return 0;
    char found[MAX_PLUGS * 2][64];
    int n = 0;
    struct dirent * e;
    while ((e = readdir(d)) != NULL && n < (int)(sizeof found / sizeof found[0])) {
        size_t l = strlen(e->d_name);
        if (l < 5 || l - 4 >= 64 || strcmp(e->d_name + l - 4, ".fth")) continue;
        char nm[64];
        snprintf(nm, sizeof nm, "%.*s", (int)(l - 4), e->d_name);
        if (find_series(nm) >= 0 || !safe_name(nm)) continue;
        snprintf(found[n++], 64, "%s", nm);
    }
    closedir(d);
    qsort(found, (size_t)n, sizeof found[0], cmp_name);
    if (n > max) n = max;
    for (int i = 0; i < n; i++) {
        snprintf(names[i], 64, "%.63s", found[i]);
        int node = strncmp(found[i], "hw_socket_qtty_", 15) ? plug_node_by_name(found[i]) : 0;
        if (node > 0) snprintf(devs[i], 48, "dev_%d", node);
        else devs[i][0] = 0;
    }
    return n;
}

/* ---- feeding on ReToon ------------------------------------------------ */
#define OWN_METERS_URL "http://127.0.0.1:10082/meters"
#define PLUG_READING_MAX_AGE_S 600

/* Z-Wave plug counters from FreeToon's own driver (its /meters, the same
 * answer meteradapter_own.c reads): every node except the meter adapter
 * that reports an electricity counter in kWh. */
static void feed_plugs(long now) {
    if (!zwave_own_driver()) return;
    static char body[16384];                 /* the feed thread only */
    if (http_fetch_to(OWN_METERS_URL, body, sizeof body, 3) != 0) return;
    const char * p = strstr(body, "\"readings\":[");
    if (!p) return;
    enum { RMAX = 64 };
    struct { int node, ep; long age; double v; int kwh, gas; } r[RMAX];
    int nr = 0;
    while (nr < RMAX && (p = strchr(p, '{')) != NULL) {
        const char * end = strchr(p, '}');
        if (!end) break;
        const char * v;
        char type[16] = "", unit[8] = "", rate[12] = "";
        memset(&r[nr], 0, sizeof r[nr]);
        r[nr].v = NAN;
        if ((v = strstr(p, "\"node\":")) && v < end) r[nr].node = atoi(v + 7);
        if ((v = strstr(p, "\"ep\":")) && v < end) r[nr].ep = atoi(v + 5);
        if ((v = strstr(p, "\"age_s\":")) && v < end) r[nr].age = atol(v + 8);
        if ((v = strstr(p, "\"value\":")) && v < end) r[nr].v = strtod(v + 8, NULL);
        if ((v = strstr(p, "\"type\":\"")) && v < end) sscanf(v + 8, "%15[^\"]", type);
        if ((v = strstr(p, "\"unit\":\"")) && v < end) sscanf(v + 8, "%7[^\"]", unit);
        if ((v = strstr(p, "\"rate\":\"")) && v < end) sscanf(v + 8, "%11[^\"]", rate);
        r[nr].kwh = !strcmp(type, "electric") && !strcmp(unit, "kWh") && strcmp(rate, "export");
        r[nr].gas = !strcmp(type, "gas");
        nr++;
        p = end + 1;
    }
    /* the meter adapter: gas on endpoint 1 or a counter on endpoint 4 / 6
     * (as meteradapter_own.c decides) */
    int meter = 0;
    for (int i = 0; i < nr && !meter; i++)
        if ((r[i].ep == 1 && r[i].gas) || ((r[i].ep == 4 || r[i].ep == 6) && r[i].kwh)) meter = r[i].node;
    for (int i = 0; i < nr; i++) {
        if (!r[i].kwh || r[i].node <= 0 || r[i].node == meter || isnan(r[i].v) || r[i].v < 0 ||
            r[i].age > PLUG_READING_MAX_AGE_S) continue;
        int dup = 0;                         /* one counter per node: the lowest endpoint */
        for (int j = 0; j < nr && !dup; j++)
            if (j != i && r[j].kwh && r[j].node == r[i].node && (r[j].ep < r[i].ep || (r[j].ep == r[i].ep && j < i)))
                dup = 1;
        if (dup) continue;
        char name[64];
        plug_name_for_node(r[i].node, name, sizeof name);
        pthread_mutex_lock(&g_mtx);
        hs_t * s = store_for(name, 1);
        if (s) hs_add(s, now, r[i].v * 1000.0);       /* kWh -> Wh, as hcb_rrd's plug loggers */
        pthread_mutex_unlock(&g_mtx);
    }
}

/* Everything hcb_rrd sampled by itself, from FreeToon's own sources. */
static void feed_own(long now) {
    /* A HomeWizard P1 / water meter: homewizard.c writes those series itself
     * through hist_write, as on stock (same values and tariff mapping as the
     * history imported from hcb_rrd), so they are not sampled here too. */
    int hw_p1 = hw_state.connected_p1;
    int hw_power = hw_p1 && ENERGY_HW_WRITES(ENERGY_VAL_POWER);   /* per value: it may have another source */
    int hw_elec  = hw_p1 && ENERGY_HW_WRITES(ENERGY_VAL_ELEC);
    int hw_gas   = hw_p1 && ENERGY_HW_WRITES(ENERGY_VAL_GAS);
    /* the meter, whatever the other energy source (energy.h): Wh and litres */
    energy_readings_t r;
    if ((!hw_elec || !hw_gas) && energy_readings(&r)) {
        if (!hw_elec) {
            add("elec_quantity_nt", now, r.elec_normal_wh);       /* add() skips NaN */
            add("elec_quantity_lt", now, r.elec_low_wh);
            add("elec_quantity_nt_produ", now, r.prod_normal_wh);
            add("elec_quantity_lt_produ", now, r.prod_low_wh);
        }
        if (!hw_gas) add("gas_quantity", now, r.gas_l);
    }
    if (!hw_power && energy_connected()) {
        float w = energy_power_w();                  /* net: negative while exporting */
        if (isfinite(w)) add("elec_flow", now, w);
    }
    feed_water(now);                                 /* the adapter's water meter */
    feed_plugs(now);
    /* the boiler (CH pressure, flow / return temperature) comes from the
     * ReToon bridge into toon_state: fed by feed() for every platform */
}

/* ---- /api/rrd and a client Toon (hist.h) ------------------------------ */
#define RRD_API_MAX 20000

static char * err_json(const char * e) {
    size_t n = strlen(e) + 48;
    char * b = malloc(n);
    if (b) snprintf(b, n, "{\"result\": \"error\", \"error\": \"%s\"}", e);
    return b;
}

int hist_rrd_answer(const char * query, char ** body) {
    if (!body) return 0;
    *body = NULL;
    hist_query_t q;
    int ok = hist_query_parse(query, &q) == 0 && q.get;
    /* from without to: up to now, as hcb_rrd (the Domoticz Toon plugin asks
     * only the last minutes like this); hs_read would give the whole series */
    if (q.from > 0 && q.to <= 0) q.to = (long)time(NULL);
    int own = hist_own_only();
    if (!own) {
        enabled();
        if (!ok || g_on != 1 || !g_read_own) return 0;       /* stock: hcb_rrd answers */
    } else if (!ok) {
        *body = err_json(q.series[0] && q.res[0] ? "only getRrdData is supported" : "missing loggerName or rra");
        return *body != NULL;
    }
    int max = q.max > 0 && q.max < RRD_API_MAX ? q.max : RRD_API_MAX;
    hist_pt_t * pts = malloc(sizeof *pts * (size_t)max);
    if (!pts) return 0;
    int n;
    if (own) n = hist_shadow_own_read(q.series, q.res, q.from, q.to, max, pts, HIST_LOCAL);
    else if (!hist_shadow_read(q.series, q.res, q.from, q.to, max, pts, &n)) { free(pts); return 0; }
    if (n == HIST_ENOSERIES) *body = err_json("unknown logger");
    else if (n < 0) *body = err_json("read failed");
    else *body = hist_format_rrd(pts, n, q.readable, q.null_nan);
    free(pts);
    return *body != NULL;
}

/* ---- stock: ready for the switch to ReToon? (hist.h) ------------------ */
static void checkpoint_all(void) {
    pthread_mutex_lock(&g_mtx);
    for (int i = 0; i < N_SERIES; i++) if (g_store[i]) hs_checkpoint(g_store[i]);
    for (int k = 0; k < g_nplug; k++) hs_checkpoint(g_plug[k].s);
    pthread_mutex_unlock(&g_mtx);
}

/* After hist_ready_for_retoon() said "not yet": 1 when waiting helps (the
 * import is running, the plug map is being written, hcb_rrd may come back),
 * so the "Naar ReToon" dialog retries by itself; 0 when the user has to act
 * (too little room, the store cannot be made). */
static int g_ready_transient = 0;
int hist_ready_transient(void) { return g_ready_transient; }

const char * hist_ready_for_retoon(void) {
    static char msg[720];
    char p[300];
    g_ready_transient = 0;
    if (hist_own_only()) return NULL;
    if (settings.client_mode) return NULL;         /* a client keeps no history: its master's stays */
    if (!enabled()) {                              /* the store is off: switch it on now */
        mkdir_p(hdir());
        snprintf(p, sizeof p, "%s/enabled", hdir());
        FILE * f = fopen(p, "w");
        if (!f) {
            snprintf(msg, sizeof msg, tr("De statistieken kunnen niet worden overgezet: FreeToon's eigen "
                     "opslag (%s) is niet te maken (%s).",
                     "The statistics cannot be moved: FreeToon's own store (%s) "
                     "cannot be created (%s)."), hdir(), strerror(errno));
            return msg;
        }
        fclose(f);
        g_on = 1;
        fprintf(stderr, "[hist-shadow] switched on for the move to ReToon\n");
    }
    /* every series FreeToon shows: the design series and hcb_rrd's plug
     * counters; a series hcb_rrd lacks is marked too (nothing to import) */
    int total = 0, done = 0;
    for (int i = 0; i < N_SERIES; i++) {
        total++;
        done += marker_state(SERIES[i].name, NULL) == 1;     /* a ReToon marker is imported again first */
    }
    static char plugs[MAX_PLUGS][64];                /* the UI thread only */
    int np = rrd_loggers_with_rra("1monthhour", plugs, MAX_PLUGS);
    for (int k = 0; k < np; k++) {
        if (!safe_name(plugs[k])) continue;
        total++;
        done += marker_state(plugs[k], NULL) == 1;
    }
    snprintf(p, sizeof p, "%s/" PLUG_MAP, hdir());
    int have_map = access(p, F_OK) == 0;
    if (done == total && have_map) {
        /* After a later return to the original software, read the statistics
         * from the own store (B5 "read_own", read at start), or the ReToon
         * period would show empty: hcb_rrd did not run then. There the store
         * keeps being fed (enabled: hist_shadow_start runs the feed thread at
         * every start) and so does hcb_rrd, so nothing is lost either way.
         * Takes effect at the next start; deleting the file reads hcb_rrd
         * again. */
        snprintf(p, sizeof p, "%s/read_own", hdir());
        if (access(p, F_OK) != 0) {
            FILE * f = fopen(p, "w");
            if (!f) {
                snprintf(msg, sizeof msg, tr("De statistieken kunnen niet worden overgezet: %s is niet te "
                         "maken (%s).",
                         "The statistics cannot be moved: %s cannot be created (%s)."),
                         p, strerror(errno));
                return msg;
            }
            fclose(f);
            fprintf(stderr, "[hist-shadow] read_own switched on for after a return from ReToon\n");
        }
        start_threads(0);                          /* keep feeding until the switch */
        checkpoint_all();                          /* everything on flash, open periods too */
        fprintf(stderr, "[hist-shadow] ready for ReToon: %d series in the own store\n", total);
        return NULL;
    }
    int running = g_import_running;
    /* the last run has ended and left series out (not for lack of room, and
     * hcb_rrd did answer): say so once, with their names, and wait for the
     * user. The next call (the button again) starts a new run; so does the
     * next start of FreeToon. */
    pthread_mutex_lock(&g_imp_mtx);
    int failed_n = running ? 0 : g_import_failed_n;
    char failed[sizeof g_import_failed];
    snprintf(failed, sizeof failed, "%s", g_import_failed);
    if (failed_n) g_import_failed_n = 0;
    pthread_mutex_unlock(&g_imp_mtx);
    if (failed_n > 0 && !g_import_unreach && !g_no_room) {
        g_ready_transient = 0;
        snprintf(msg, sizeof msg, tr("De statistieken konden niet allemaal worden overgezet (%d van %d klaar). "
                 "Niet gelukt: %s. De reden staat in het logboek (regels met [hist-import]). "
                 "Probeer het later opnieuw; FreeToon probeert het ook bij elke start.",
                 "Not all statistics could be moved (%d of %d done). Failed: %s. The reason is in the "
                 "log (lines with [hist-import]). Try again later; FreeToon also tries at every start."),
                 done, total, failed);
        fprintf(stderr, "[hist-shadow] not ready for ReToon: %d of %d series imported, the last run left out: %s\n",
                done, total, failed);
        return msg;
    }
    if (!running) start_threads(1);                /* import now (also writes the plug map) */
    /* waiting helps (the screen retries by itself) unless there is no room */
    g_ready_transient = !g_no_room;
    if (g_no_room)
        snprintf(msg, sizeof msg, tr("Er is te weinig vrije ruimte om de statistieken over te zetten naar "
                 "FreeToon's eigen opslag (%d van %d klaar). Maak ruimte vrij en probeer het opnieuw.",
                 "There is too little free space to move the statistics to FreeToon's own store "
                 "(%d of %d done). Free up some space and try again."), done, total);
    else if (g_import_unreach && !running)
        snprintf(msg, sizeof msg, "%s", tr("De statistieken konden nog niet worden overgezet: de statistiekendienst "
                 "van de Toon (hcb_rrd) antwoordt niet. Probeer het over een paar minuten opnieuw.",
                 "The statistics could not be moved yet: the Toon's statistics service "
                 "(hcb_rrd) does not answer. Try again in a few minutes."));
    else if (done == total)
        snprintf(msg, sizeof msg, "%s", tr("De statistieken worden klaargezet voor ReToon. Probeer het over een "
                 "minuut opnieuw.",
                 "The statistics are being prepared for ReToon. Try again in a minute."));
    else
        snprintf(msg, sizeof msg, tr("De statistieken worden eerst overgezet naar FreeToon's eigen opslag "
                 "(%d van %d klaar). Dat duurt een paar minuten; probeer het daarna opnieuw.",
                 "The statistics are first moved to FreeToon's own store "
                 "(%d of %d done). That takes a few minutes; try again afterwards."), done, total);
    fprintf(stderr, "[hist-shadow] not ready for ReToon: %d of %d series imported%s\n",
            done, total, have_map ? "" : ", no plug map yet");
    return msg;
}

/* One feed round now, as the feed thread does every minute (host test). */
void hist_shadow_feed_now(long now) {
    if (enabled()) feed(now);
}

void hist_shadow_writeback_now(void) {
    if (enabled()) writeback_retoon();
}

void hist_shadow_wb_check_now(long now) {
    if (enabled() && !hist_own_only()) wb_check(now);
}
