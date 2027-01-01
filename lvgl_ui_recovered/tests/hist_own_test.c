/* Host test for the history store without Eneco (backlog #121, ReToon):
 * hist_read / hist_write on the own store only, /api/rrd answers in hcb_rrd's
 * format, the plug list, backups, and the stock check before the switch
 * (hist_ready_for_retoon). Everything outside hist*.c is stubbed here.
 * make test-hist (in src/) */
#include "../src/hist.h"
#include "../src/hist_shadow.h"
#include "../src/settings.h"
#include "../src/boxtalk.h"
#include "../src/meteradapter.h"
#include "../src/homewizard.h"
#include "../src/energy.h"
#include "../src/zwave.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

/* ---- stubs ---- */
static int g_retoon = 1;
int platform_is_retoon(void) { return g_retoon; }
settings_t settings;
toon_state_t toon_state;
meter_state_t meter_state;
hw_state_t hw_state;
static int stock_http_calls;
/* the write-back test: hcb_rrd answers setRrdData ("year" is unknown to
 * it), and what was written is kept in g_sets */
static int g_hcb_up;
static char g_sets[20000];
/* the check after the write-back (#183): getRrdData of the gas per day answers
 * with the old reading for every day, as on the real Toon; hourly gas with the
 * right ones. Every other series: unknown. */
static long g_day[4], g_hour; static double g_day_v[4], g_hour_v;
static int g_gets;
int stats_http_get_timeout(const char * q, char * o, size_t n, int l, int t) {
    (void)l; (void)t; stock_http_calls++; o[0] = 0;
    if (q && g_hcb_up && strstr(q, "action=getRrdData")) {
        g_gets++;
        if (strstr(q, "loggerName=gas_quantity&rra=10yrdays"))
            snprintf(o, n, "{\"%ld\": %.0f, \"%ld\": %.0f, \"%ld\": %.0f, \"%ld\": null}", g_day[0], g_day_v[0],
                     g_day[1], g_day_v[1], g_day[2], g_day_v[2], g_day[3]);
        else if (strstr(q, "loggerName=gas_quantity&rra=5yrhours"))
            snprintf(o, n, "{\"%ld\": %.0f}", g_hour, g_hour_v);
        else snprintf(o, n, "{\"result\": \"error\", \"error\": \"unknown logger\"}");
        return 0;
    }
    if (!q || !g_hcb_up || !strstr(q, "action=setRrdData")) return -1;
    size_t used = strlen(g_sets);
    snprintf(g_sets + used, sizeof g_sets - used, "%s\n", q);
    snprintf(o, n, "%s", strstr(q, "rra=year") ? "{\"result\": \"error\", \"error\": \"unknown rra\"}"
                                               : "{\"result\": \"ok\"}");
    return 0;
}
int boxtalk_query_var(const char * d, const char * s, const char * v, const char * r) {
    (void)d; (void)s; (void)v; (void)r; return -1;
}
int rrd_logger_source(const char * n, char * d, size_t ds, char * s, size_t ss, char * v, size_t vs) {
    (void)n; (void)d; (void)ds; (void)s; (void)ss; (void)v; (void)vs; return -2;
}
static int g_stock_plugs;      /* plug loggers in the (stub) hcb_rrd config */
int rrd_loggers_with_rra(const char * rra, char names[][64], int max) {
    (void)rra;
    int n = 0;
    if (g_stock_plugs && n < max) snprintf(names[n++], 64, "smartplug_10");
    if (g_stock_plugs > 1 && n < max) snprintf(names[n++], 64, "hw_socket_qtty_abc");
    return n;
}
int rrd_logger_device(const char * name, char * dev, size_t n) {
    snprintf(dev, n, "%s", !strcmp(name, "smartplug_10") ? "eneco-001-1:dev_10" : "");
    return 0;
}
static int g_own_driver;
int zwave_own_driver(void) { return g_own_driver; }
int zwave_read_status(zwave_node_t * out, int max) { (void)out; (void)max; return -1; }
/* the own driver's /meters: node 4 = the meter adapter, node 10 = a plug
 * (two endpoints), node 12 = a plug with a stale reading */
int http_fetch_to(const char * u, char * o, size_t n, int t) {
    (void)t;
    if (!strstr(u, "/meters")) return -1;
    snprintf(o, n, "{\"readings\":["
        "{\"node\":4,\"ep\":1,\"type\":\"gas\",\"rate\":\"import\",\"unit\":\"m3\",\"value\":9482.591,\"age_s\":3},"
        "{\"node\":4,\"ep\":4,\"type\":\"electric\",\"rate\":\"import\",\"unit\":\"kWh\",\"value\":7587.046,\"age_s\":3},"
        "{\"node\":10,\"ep\":0,\"type\":\"electric\",\"rate\":\"import\",\"unit\":\"kWh\",\"value\":68.26,\"age_s\":5},"
        "{\"node\":10,\"ep\":1,\"type\":\"electric\",\"rate\":\"import\",\"unit\":\"kWh\",\"value\":1.5,\"age_s\":5},"
        "{\"node\":10,\"ep\":0,\"type\":\"electric\",\"rate\":\"import\",\"unit\":\"W\",\"value\":12,\"age_s\":5},"
        "{\"node\":12,\"ep\":0,\"type\":\"electric\",\"rate\":\"import\",\"unit\":\"kWh\",\"value\":3.0,\"age_s\":9000}]}");
    return 0;
}
static int g_readings;
static double g_nt = 7587046;
int energy_readings(energy_readings_t * r) {
    r->elec_normal_wh = g_nt; r->elec_low_wh = 7499868; r->prod_normal_wh = NAN; r->prod_low_wh = NAN;
    r->gas_l = 9482591; r->source = "test";
    return g_readings;
}
int energy_connected(void) { return g_readings; }
float energy_power_w(void) { return 512.4f; }
static int g_water_src;        /* energy.h's water source (WATER_SRC_*) */
int water_source(void) { return g_water_src; }
double water_raw_m3(void) { return g_water_src ? 512.25 : -1.0; }
float water_now_lpm(void) { return g_water_src ? 7.5f : 0.0f; }

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static long file_size(const char * p) { struct stat st; return stat(p, &st) == 0 ? (long)st.st_size : -1; }

typedef struct { int n; long start; int tries; long end, wrote; int checks; } wb_file_t;
static void wb_file(const char * p, wb_file_t * w) {
    memset(w, 0, sizeof *w);
    FILE * f = fopen(p, "r");
    if (!f) return;
    w->n = fscanf(f, "start %ld tries %d end %ld wrote %ld checks %d", &w->start, &w->tries, &w->end, &w->wrote, &w->checks);
    fclose(f);
}

int main(void) {
    wb_file_t wf;
    char dir[] = "/tmp/hist_own_test_XXXXXX";
    if (!mkdtemp(dir)) { perror("mkdtemp"); return 1; }
    setenv("TOONUI_HIST_DIR", dir, 1);
    setenv("TZ", "UTC", 1);
    tzset();

    /* ---- ReToon: the own store is the only one ---- */
    CHECK(hist_own_only() == 1);
    hist_pt_t out[64];
    CHECK(hist_read("gas_quantity", "5yrhours", 0, 0, 10, out, 0) == HIST_ENOSERIES);   /* no file yet */
    CHECK(!hist_own_has("gas_quantity"));
    char p[400];
    snprintf(p, sizeof p, "%s/gas_quantity.fth", dir);
    CHECK(access(p, F_OK) != 0);                                     /* a read makes no file */
    long t0 = 1796396400L;                                           /* a whole hour */
    hist_pt_t w[3] = { { t0, 1000 }, { t0 + 3600, NAN }, { t0 + 7200, 1250.4 } };
    CHECK(hist_write("gas_quantity", "5yrhours", w, 3) == 2);
    CHECK(hist_own_has("gas_quantity"));
    int n = hist_read("gas_quantity", "5yrhours", t0 - 3600, t0 + 7200, 10, out, 0);
    CHECK(n == 3);
    if (n == 3) {
        CHECK(out[0].ts == t0 && out[0].v == 1000);
        CHECK(out[1].ts == t0 + 3600 && isnan(out[1].v));
        CHECK(out[2].ts == t0 + 7200 && out[2].v == 1250);          /* whole Wh / dm3 */
    }
    double v; long ts;
    CHECK(hist_last("gas_quantity", "5yrhours", &v, &ts, HIST_LOCAL) == 0 && v == 1250 && ts == t0 + 7200);
    CHECK(hist_read("gas_quantity", "nosuch", 0, 0, 10, out, 0) == HIST_ENOSERIES);
    CHECK(hist_read("gas_quantity", "5yrhours", 0, 0, 10, out, HIST_ENECO) == HIST_EUNREACH);
    CHECK(hist_read("@abc-123", "1monthhour", 0, 0, 10, out, 0) == HIST_ENOSERIES);
    CHECK(hist_read("../etc", "5yrhours", 0, 0, 10, out, 0) == HIST_ENOSERIES);
    CHECK(hist_write("not_a_series", "5yrhours", w, 1) == HIST_ENOSERIES);
    CHECK(hist_write("gas_quantity", "1monthhour", w, 1) == HIST_EERROR);   /* no such archive */
    double d, latest;
    CHECK(hist_delta("gas_quantity", "5yrhours", t0 - 3600, t0 + 7200, &d, &latest, 0) == 2 &&
          d == 250 && latest == 1250);
    CHECK(stock_http_calls == 0);                                    /* nothing asked from hcb_rrd */

    /* plug counters: any name with the plug archives */
    CHECK(hist_put("hw_socket_qtty_abc", "1monthhour", t0, 5000) == 0);
    CHECK(hist_put("smartplug_10", "1monthhour", t0, 7000) == 0);
    FILE * f;
    snprintf(p, sizeof p, "%s/plugs.map", dir);
    f = fopen(p, "w");
    fprintf(f, "smartplug_10 10 eneco-001-1:dev_10\nhw_socket_qtty_abc 0 -\n");
    fclose(f);
    char names[8][64], devs[8][48];
    int np = hist_own_plugs(names, devs, 8);
    CHECK(np == 2);
    if (np == 2) {
        CHECK(!strcmp(names[0], "hw_socket_qtty_abc") && devs[0][0] == 0);
        CHECK(!strcmp(names[1], "smartplug_10") && !strcmp(devs[1], "dev_10"));
    }
    CHECK(hist_read("smartplug_10", "1monthhour", t0 - 3600, t0, 4, out, 0) == 1 && out[0].v == 7000);

    /* /api/rrd: hcb_rrd's request and answer */
    hist_query_t q;
    CHECK(hist_query_parse("action=getRrdData&loggerName=smart%5Fplug&rra=5min&from=10&to=20&samples=5&nullForNaN=1&readableTime=1", &q) == 0);
    CHECK(q.get && !strcmp(q.series, "smart_plug") && !strcmp(q.res, "5min") && q.from == 10 && q.to == 20 &&
          q.max == 5 && q.null_nan && q.readable);
    CHECK(hist_query_parse("action=getRrdData&logger=ab-12&rra=1yearday", &q) == 0 && !strcmp(q.series, "@ab-12"));
    CHECK(hist_query_parse("action=getRrdData&rra=5min", &q) == -1);
    char qs[256], * body = NULL;
    snprintf(qs, sizeof qs, "action=getRrdData&loggerName=gas_quantity&rra=5yrhours&from=%ld&to=%ld&nullForNaN=1&samples=10",
             t0 - 3600, t0 + 7200);
    CHECK(hist_rrd_answer(qs, &body) == 1 && body);
    if (body) {
        char want[200];
        snprintf(want, sizeof want, "{ \"%ld\": 1000, \"%ld\": null, \"%ld\": 1250 }", t0, t0 + 3600, t0 + 7200);
        CHECK(!strcmp(body, want));
        if (strcmp(body, want)) printf("  got  %s\n  want %s\n", body, want);
        hist_pt_t back[8];
        CHECK(hist_parse(body, back, 8) == 3 && back[2].v == 1250 && isnan(back[1].v));
        free(body); body = NULL;
    }
    snprintf(qs, sizeof qs, "action=getRrdData&loggerName=gas_quantity&rra=5yrhours&from=%ld&to=%ld&readableTime=1",
             t0 - 3600, t0 + 3600);
    CHECK(hist_rrd_answer(qs, &body) == 1 && body && strstr(body, "\"04-12-2026 16:00:00\": NaN"));
    if (body) { printf("  readable: %s\n", body); free(body); body = NULL; }
    CHECK(hist_rrd_answer("action=getRrdData&loggerName=nosuch&rra=5min", &body) == 1 && body &&
          strstr(body, "unknown logger") && hist_parse(body, out, 4) == HIST_ENOSERIES);
    free(body); body = NULL;
    CHECK(hist_rrd_answer("action=setRrdData&loggerName=gas_quantity&rra=5yrhours&samples=%7B%7D", &body) == 1 &&
          body && strstr(body, "\"error\""));
    free(body); body = NULL;

    /* the feed on ReToon: FreeToon's own sources, no BoxTalk */
    g_readings = 1;
    g_own_driver = 1;
    toon_state.water_pressure = 1.62f; toon_state.boiler_out_temp = 55.5f; toon_state.boiler_in_temp = 40.25f;
    snprintf(p, sizeof p, "%s/plugs.map", dir);
    f = fopen(p, "w");
    fprintf(f, "elec_plug_tuin 10 eneco-001-1:dev_10\n");           /* node 10 had this hcb_rrd logger */
    fclose(f);
    long tf = t0 + 10 * 86400L + 125;
    char rtboot[32];
    snprintf(rtboot, sizeof rtboot, "%ld", tf - 3600);              /* ReToon started an hour ago */
    setenv("TOONUI_BOOT_TIME", rtboot, 1);
    hist_shadow_feed_now(tf);
    unsetenv("TOONUI_BOOT_TIME");
    CHECK(hist_last("elec_quantity_nt", "5yrhours", &v, NULL, 0) == 0 && v == 7587046);
    CHECK(hist_last("elec_quantity_lt", "10yrdays", &v, NULL, 0) == 0 && v == 7499868);
    CHECK(hist_last("gas_quantity", "5yrhours", &v, &ts, 0) == 0 && v == 9482591 && ts == t0 + 10 * 86400L + 3600);
    CHECK(hist_read("elec_quantity_nt_produ", "5yrhours", 0, 0, 4, out, 0) == HIST_ENOSERIES);   /* no export: no file */
    CHECK(hist_last("elec_flow", "5min", &v, NULL, 0) == 0 && v == 512);                       /* whole W */
    CHECK(hist_read("water_quantity", "10yrhours", 0, 0, 4, out, 0) == HIST_ENOSERIES);      /* HomeWizard: homewizard.c */
    CHECK(hist_last("thermstat_boilerChPressure", "30days", &v, NULL, 0) == 0 && fabs(v - 1.62) < 0.006);
    CHECK(hist_last("thermstat_boilerTemp", "year", &v, NULL, 0) == 0 && fabs(v - 55.5) < 0.006);
    CHECK(hist_last("thermstat_boilerRetTemp", "30days", &v, NULL, 0) == 0 && fabs(v - 40.25) < 0.006);
    CHECK(hist_last("elec_plug_tuin", "1monthhour", &v, NULL, 0) == 0 && v == 68260);          /* kWh -> Wh, ep 0 */
    CHECK(hist_read("smartplug_4", "1monthhour", 0, 0, 4, out, 0) == HIST_ENOSERIES);          /* the meter adapter */
    CHECK(hist_read("smartplug_12", "1monthhour", 0, 0, 4, out, 0) == HIST_ENOSERIES);         /* stale reading */
    /* a later sample in the same hour: the average for "year", as hcb_rrd */
    toon_state.boiler_out_temp = 60.5f;
    hist_shadow_feed_now(tf + 60);
    CHECK(hist_last("thermstat_boilerTemp", "year", &v, NULL, 0) == 0 && fabs(v - 58.0) < 0.006);
    CHECK(hist_last("thermstat_boilerTemp", "30days", &v, NULL, 0) == 0 && fabs(v - 60.5) < 0.006);
    /* a HomeWizard P1 writes its own series (homewizard.c), not sampled here */
    hw_state.connected_p1 = 1;
    g_nt = 9999999;
    hist_shadow_feed_now(tf + 120);
    CHECK(hist_last("elec_quantity_nt", "5yrhours", &v, NULL, 0) == 0 && v == 7587046);
    hw_state.connected_p1 = 0;
    /* water: a HomeWizard / Eneco source is not sampled here, the meter
     * adapter's is (energy.h water_source) */
    g_water_src = WATER_SRC_HOMEWIZARD;
    hist_shadow_feed_now(tf + 180);
    CHECK(hist_read("water_quantity", "10yrhours", 0, 0, 4, out, 0) == HIST_ENOSERIES);
    CHECK(hist_read("water_flow", "5min", 0, 0, 4, out, 0) == HIST_ENOSERIES);
    g_water_src = WATER_SRC_ADAPTER;
    hist_shadow_feed_now(tf + 240);
    CHECK(hist_last("water_quantity", "10yrhours", &v, NULL, 0) == 0 && v == 512250);         /* litres */
    CHECK(hist_last("water_flow", "5min", &v, NULL, 0) == 0 && fabs(v - 7.5) < 0.006);        /* L/min */
    g_water_src = WATER_SRC_NONE;
    g_readings = 0;
    np = hist_own_plugs(names, devs, 8);
    CHECK(np == 3 && !strcmp(names[0], "elec_plug_tuin") && !strcmp(devs[0], "dev_10"));
    CHECK(stock_http_calls == 0);

    /* backup before a history repair */
    char bdir[400];
    snprintf(bdir, sizeof bdir, "%s/backup/20261209-1200", dir);
    CHECK(hist_own_backup("gas_quantity", bdir) == 0);
    char b1[500], b2[500];
    snprintf(b1, sizeof b1, "%s/gas_quantity.fth", dir);
    snprintf(b2, sizeof b2, "%s/gas_quantity.fth", bdir);
    CHECK(file_size(b2) > 0 && file_size(b2) == file_size(b1));
    CHECK(hist_own_backup("nosuch", bdir) == -1);

    /* the start of the ReToon period, kept for the write-back on stock */
    snprintf(p, sizeof p, "%s/retoon_pending", dir);
    long g_pending_start = 0;
    int ptries = -1;
    f = fopen(p, "r");
    CHECK(f != NULL);
    if (f) { CHECK(fscanf(f, "start %ld tries %d", &g_pending_start, &ptries) == 2 && ptries == 0); fclose(f); }

    /* ---- stock: ready for ReToon? ---- */
    g_retoon = 0;
    stock_http_calls = 0;
    g_stock_plugs = 2;
    snprintf(p, sizeof p, "%s/plugs.map", dir);
    unlink(p);
    const char * why = hist_ready_for_retoon();
    CHECK(why != NULL);
    if (why) printf("  not ready: %s\n", why);
    /* the import ran (hcb_rrd stubbed away: nothing imported), give it a moment */
    for (int i = 0; i < 50 && access(p, F_OK) != 0; i++) usleep(100 * 1000);
    CHECK(access(p, F_OK) == 0);                                     /* the plug map was written */
    /* until the import run ends (it also tries the ReToon write-back): while it runs the answer
     * is a progress text; under load (make -j) that can take more than a moment */
    why = NULL;
    for (int i = 0; i < 50; i++) {
        usleep(100 * 1000);
        why = hist_ready_for_retoon();
        if (why && strstr(why, "hcb_rrd")) break;
    }
    CHECK(why != NULL && strstr(why, "hcb_rrd"));                     /* hcb_rrd did not answer */
    if (why) printf("  not ready: %s\n", why);
    /* every series imported -> ready */
    const char * all[] = { "elec_quantity_nt", "elec_quantity_lt", "elec_quantity_nt_produ", "elec_quantity_lt_produ",
                           "elec_quantity", "gas_quantity", "elec_solar_quantity", "water_quantity", "elec_flow",
                           "elec_produ_flow", "elec_solar_flow", "gas_flow", "water_flow",
                           "thermstat_boilerChPressure", "thermstat_boilerTemp", "thermstat_boilerRetTemp",
                           "smartplug_10", NULL };
    for (int i = 0; all[i]; i++) {
        snprintf(p, sizeof p, "%s/%s.imported", dir, all[i]);
        f = fopen(p, "w"); fclose(f);
    }
    why = hist_ready_for_retoon();
    CHECK(why != NULL);                                              /* the HomeWizard socket is missing */
    if (why) printf("  not ready: %s\n", why);
    char ro[400];
    snprintf(ro, sizeof ro, "%s/read_own", dir);
    CHECK(access(ro, F_OK) != 0);                                    /* not before the import is complete */
    snprintf(p, sizeof p, "%s/hw_socket_qtty_abc.imported", dir);
    f = fopen(p, "w"); fclose(f);
    CHECK(hist_ready_for_retoon() == NULL);
    CHECK(access(ro, F_OK) == 0);                                    /* after a return: read from the own store */
    settings.client_mode = 1;
    g_stock_plugs = 0;
    CHECK(hist_ready_for_retoon() == NULL);                           /* a client has nothing to move */
    settings.client_mode = 0;

    /* ---- back on the original software: the ReToon period into hcb_rrd ---- */
    usleep(500 * 1000);                    /* the import thread above (it tries a write-back too) ends */
    snprintf(p, sizeof p, "%s/retoon_pending", dir);
    long wstart = 0;
    int wtries = -1;
    CHECK(g_pending_start == tf - 3600);                             /* the ReToon boot, not the first feed */
    f = fopen(p, "w");                                               /* again from try 0 */
    if (f) { fprintf(f, "start %ld tries 0\n", tf); fclose(f); }
    char bt[32];
    snprintf(bt, sizeof bt, "%ld", tf + 7200);                        /* this boot: after the period */
    setenv("TOONUI_BOOT_TIME", bt, 1);
    g_hcb_up = 0;                                                    /* hcb_rrd not answering */
    hist_shadow_writeback_now();
    f = fopen(p, "r");
    CHECK(f != NULL);                                                /* kept for the next start */
    if (f) { CHECK(fscanf(f, "start %ld tries %d", &wstart, &wtries) == 2 && wtries == 1); fclose(f); }
    g_hcb_up = 1;
    g_sets[0] = 0;
    hist_shadow_writeback_now();
    wb_file(p, &wf);                                                 /* kept for the checks */
    CHECK(wf.n == 5 && wf.start == tf && wf.end == tf + 7200 && wf.checks == 0 && labs(wf.wrote - (long)time(NULL)) < 30);
    char want[200];
    /* the boiler temperature fed at tf + 60 (60.5): its 30days bin */
    const char * bl = strstr(g_sets, "loggerName=thermstat_boilerTemp&rra=30days");
    CHECK(bl != NULL && strstr(bl, "%3A60.500") != NULL);
    CHECK(strstr(g_sets, "loggerName=water_quantity&rra=10yrhours") != NULL);
    CHECK(strstr(g_sets, "loggerName=elec_plug_tuin&rra=1monthhour") != NULL);
    snprintf(want, sizeof want, "%%22%ld%%22", t0);                   /* before the period: not written */
    CHECK(strstr(g_sets, want) == NULL);
    CHECK(strstr(g_sets, "loggerName=thermstat_boilerTemp&rra=year") != NULL);   /* tried, refused, skipped */
    if (fails) printf("%s", g_sets);
    /* written back already: not again at the next start */
    stock_http_calls = 0;
    hist_shadow_writeback_now();
    CHECK(stock_http_calls == 0);

    setenv("TOONUI_BOOT_TIME", bt, 1);
    /* ---- the checks afterwards (#183): three days on ReToon, and hcb_rrd
     * has the old gas reading for each of them ---- */
    {
        long d0 = (tf / 86400 - 10) * 86400, S = d0 + 43200, E = d0 + 3 * 86400 + 3600, W = tf;
        hist_pt_t dp[5], hp;
        for (int k = 0; k < 5; k++) { dp[k].ts = d0 + k * 86400L; dp[k].v = 100000 + 4000 * k; }
        CHECK(hist_shadow_own_write("gas_quantity", "10yrdays", dp, 5) == 5);
        hp.ts = d0 + 86400; hp.v = 104000;
        CHECK(hist_shadow_own_write("gas_quantity", "5yrhours", &hp, 1) == 1);
        for (int k = 0; k < 4; k++) { g_day[k] = d0 + k * 86400L; g_day_v[k] = 100000; }
        g_hour = hp.ts; g_hour_v = hp.v;
        f = fopen(p, "w");
        fprintf(f, "start %ld tries 0 end %ld wrote %ld checks 0\n", S, E, W); fclose(f);
        g_sets[0] = 0; g_gets = 0;
        hist_shadow_wb_check_now(W + 3500);                          /* not an hour yet */
        CHECK(g_gets == 0 && !g_sets[0]);
        hist_shadow_wb_check_now(W + 3600);
        CHECK(strstr(g_sets, "loggerName=gas_quantity&rra=10yrdays") != NULL);
        for (int k = 0; k < 5; k++) {                                /* days 1, 2 and 3; 0 and 4 are outside the period */
            snprintf(want, sizeof want, "%%22%ld%%22%%3A%ld.000", dp[k].ts, 100000L + 4000 * k);
            CHECK((strstr(g_sets, want) != NULL) == (k >= 1 && k <= 3));
        }
        snprintf(want, sizeof want, "%%22%ld%%22%%3A104000.000%%7D", hp.ts);
        const char * hl = strstr(g_sets, "rra=5yrhours"), * he = hl ? strchr(hl, '\n') : NULL;
        const char * hv = hl ? strstr(hl, want) : NULL;
        CHECK(!hv || (he && hv > he));                               /* that hour is right already: left alone */
        wb_file(p, &wf);
        CHECK(wf.n == 5 && wf.checks == 1 && wf.start == S && wf.end == E && wf.wrote == W);
        g_gets = 0; g_sets[0] = 0;
        hist_shadow_wb_check_now(W + 7200);                          /* the next one is at three hours */
        CHECK(g_gets == 0);
        g_day_v[1] = 104000; g_day_v[2] = 108000;                    /* repaired, day 3 still missing */
        hist_shadow_wb_check_now(W + 7 * 3600);                      /* two overdue: one run */
        wb_file(p, &wf);
        CHECK(wf.n == 5 && wf.checks == 3);
        snprintf(want, sizeof want, "samples=%%7B%%22%ld%%22%%3A112000.000%%7D", dp[3].ts);
        CHECK(strstr(g_sets, want) != NULL);                         /* only that one */

        g_hcb_up = 0; g_sets[0] = 0;                                 /* hcb_rrd away: still due, asked again after an hour */
        hist_shadow_wb_check_now(W + 12 * 3600);
        wb_file(p, &wf);
        CHECK(wf.n == 5 && wf.checks == 3);
        g_hcb_up = 1; g_gets = 0;
        hist_shadow_wb_check_now(W + 12 * 3600 + 60);
        CHECK(g_gets == 0);
        hist_shadow_wb_check_now(W + 25 * 3600);                     /* the last one: the file goes */
        CHECK(g_gets > 0 && access(p, F_OK) != 0);
        /* the last write-back from the day of the switch on */
        f = fopen(p, "w"); fprintf(f, "start %ld tries 0\n", S); fclose(f);
        snprintf(bt, sizeof bt, "%ld", E);
        setenv("TOONUI_BOOT_TIME", bt, 1);
        g_sets[0] = 0;
        hist_shadow_writeback_now();
        for (int k = 0; k < 5; k++) {
            snprintf(want, sizeof want, "%%22%ld%%22%%3A%ld.000", dp[k].ts, 100000L + 4000 * k);
            CHECK((strstr(g_sets, want) != NULL) == (k >= 1 && k <= 3));
        }
        unlink(p);
        stock_http_calls = 0;                                        /* nothing pending: nothing asked */
        hist_shadow_writeback_now();
        hist_shadow_wb_check_now(W + 100 * 3600);
        CHECK(stock_http_calls == 0);
    }
    unsetenv("TOONUI_BOOT_TIME");

    char cmd[300];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
    if (system(cmd) != 0) printf("cleanup failed\n");
    printf("hist_own_test: %s\n", fails ? "FAILED" : "OK");
    return fails ? 1 : 0;
}
