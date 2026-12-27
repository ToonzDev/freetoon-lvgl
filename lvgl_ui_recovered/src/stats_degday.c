/* stats_degday: gas per degree day, winter by winter, see stats_degday.h. */
#include "stats_degday.h"
#include "bgjob.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MAX_READINGS 3800               /* "10yrdays" keeps 3653 */
#define AGAIN_S      3600               /* read the gas again after this: a new day */

static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;
static sdd_t    D;                      /* the last result; temps, temp_state and station are filled in sdd_get() */
static int      g_busy;
static unsigned g_version, g_temps_seen;
static long     g_done_at;
#ifdef SIM
static const char * g_sim;
#endif

static void winter(const hist_pt_t * r, int n, const dd_temps_t * t, int year, int upto, sdd_winter_t * out) {
    dd_winter_t w, same, whole;
    memset(out, 0, sizeof *out);
    dd_winter(r, n, t, year, upto, &w);
    dd_winter_before(r, n, t, &w, &same);                       /* up to the same date */
    dd_winter(r, n, t, year - 1, 1 << 30, &whole);
    out->year = year;
    out->upto = w.upto;
    out->running = w.upto < dd_day(year + 1, 5, 1);
    out->fig = dd_figure(&w.total, w.base);
    out->gas = w.total.gas;
    out->gd = w.total.gd / 100.0;
    out->fig_before = dd_figure(&same.total, same.base);
    out->cmp = dd_compare(&w, &same, &out->pct);
    for (int k = 0; k < DD_WINTER_MONTHS; k++) {
        out->month[k] = dd_figure(&w.month[k], w.base);
        /* the running month: the same dates; a month still to come: the whole month, as a preview */
        int started = same.month[k].span > 0;
        out->before[k] = started ? dd_figure(&same.month[k], same.base) : dd_figure(&whole.month[k], whole.base);
    }
}

static void calc(const hist_pt_t * r, int n, const dd_temps_t * t, sdd_t * d) {
    memset(d, 0, sizeof *d);
    d->done = 1;
    int real = 0;
    for (int i = 0; i < n && real < 2; i++) real += !isnan(r[i].v);
    d->gas = real > 1;
    int upto = dd_known_upto(r, n, t);
    if (!upto) return;
    int y, m, day;
    dd_date(upto - 1, &y, &m, &day);
    int last = m >= 10 ? y : y - 1;
    for (int k = last - SDD_MAX + 1; k <= last; k++) {
        sdd_winter_t * w = &d->w[d->n];
        winter(r, n, t, k, upto, w);
        /* the running winter also counts while it is too short for a figure */
        if (!isnan(w->fig) || (k == last && w->running && w->gd > 0)) d->n++;
    }
}

static void work(void) {
    hist_pt_t * r = malloc(MAX_READINGS * sizeof *r);
    short * t = malloc(DD_MAX_DAYS * sizeof *t);
    sdd_t * d = malloc(sizeof *d);
    daytemp_t dt;
    int ok = 0;
    if (r && t && d) {
        int n = hist_read("gas_quantity", "10yrdays", 0, 0, MAX_READINGS, r, HIST_SLOW);
        if (n >= 0 || n == HIST_ENOSERIES) {
            daytemp_get(&dt, t);
            calc(r, n > 0 ? n : 0, &dt.temps, d);
            ok = 1;
        } else {
            fprintf(stderr, "[degday] the gas history cannot be read (%d)\n", n);
        }
    }
    pthread_mutex_lock(&g_mtx);
    if (ok) { D = *d; g_temps_seen = dt.data; }
    else    D.failed = 1;
    g_done_at = (long)time(NULL) - (ok ? 0 : AGAIN_S - 60);     /* not read: again in a minute */
    g_busy = 0;
    g_version++;
    pthread_mutex_unlock(&g_mtx);
    free(r);
    free(t);
    free(d);
}

#ifndef WASM_BUILD
static void * worker(void * arg) {
    (void)arg;
    bg_thread_begin(BG_PRIO_USER);                              /* a screen is waiting for it */
    work();
    return NULL;
}
#endif

void sdd_want(void) {
#ifdef SIM
    if (g_sim) return;
#endif
    daytemp_want();
    daytemp_t dt;
    daytemp_get(&dt, NULL);
    if (!dt.temps.n) return;                                    /* sdd_get() tells why */
    long now = (long)time(NULL);
    pthread_mutex_lock(&g_mtx);
    int go = !g_busy && (!g_done_at || now - g_done_at >= AGAIN_S || now < g_done_at || (D.done && dt.data != g_temps_seen));
    if (go) g_busy = 1;
    pthread_mutex_unlock(&g_mtx);
    if (!go) return;
#ifdef WASM_BUILD
    work();                                                     /* the browser: no threads, and fast enough */
#else
    pthread_t th;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&at, 256 * 1024);
    if (pthread_create(&th, &at, worker, NULL) != 0) {
        fprintf(stderr, "[degday] worker thread failed\n");
        pthread_mutex_lock(&g_mtx);
        g_busy = 0;
        pthread_mutex_unlock(&g_mtx);
    }
    pthread_attr_destroy(&at);
#endif
}

void sdd_get(sdd_t * out) {
#ifdef SIM
    if (g_sim) { *out = D; return; }
#endif
    daytemp_t dt;
    daytemp_get(&dt, NULL);
    pthread_mutex_lock(&g_mtx);
    *out = D;
    pthread_mutex_unlock(&g_mtx);
    out->temp_state = dt.busy && dt.state != DAYTEMP_TOO_FAR ? DAYTEMP_NONE : dt.state;
    out->temps = dt.temps.n > 0;
    memcpy(out->station, dt.name, sizeof out->station);
}

unsigned sdd_version(void) {
    pthread_mutex_lock(&g_mtx);
    unsigned v = g_version;
    pthread_mutex_unlock(&g_mtx);
    return v + daytemp_version();
}

#ifdef SIM
void sdd_sim(const char * kind) {
    g_sim = kind;
    memset(&D, 0, sizeof D);
    g_version++;
    if (!kind) { g_done_at = 0; return; }
    snprintf(D.station, sizeof D.station, "Groningen Airport Eelde");  /* the longest name */
    static const struct { const char * kind; daytemp_state_t st; } none[] = {
        { "far", DAYTEMP_TOO_FAR }, { "noplace", DAYTEMP_NO_PLACE }, { "failed", DAYTEMP_FAILED }, { "loading", DAYTEMP_NONE } };
    for (unsigned i = 0; i < sizeof none / sizeof none[0]; i++)
        if (!strcmp(kind, none[i].kind)) { D.temp_state = none[i].st; return; }

    /* winters 2017/18 .. 2026/27: the figure and how cold it was */
    static const double fig[10] = { .47, .46, .48, .47, .45, .38, .43, .41, .42, .35 };
    static const int    cold[10] = { 4, -6, 9, 0, 12, -8, -14, 6, 3, -4 };         /* 0.1 °C warmer */
    static short     t[DD_MAX_DAYS];
    static hist_pt_t r[MAX_READINGS];
    int first = dd_day(2016, 7, 1), from = !strcmp(kind, "first") ? dd_day(2026, 6, 1) : dd_day(2017, 7, 1);
    int end = !strcmp(kind, "short") ? dd_day(2026, 10, 24) : dd_day(2026, 12, 26), n = 0;
    double litres = 4321000;
    for (int d = first; d < end; d++) {
        int y, m, md;
        dd_date(d, &y, &m, &md);
        int w = (m >= 7 ? y : y - 1) - 2017, wi = w < 0 ? 0 : w;
        double yr = ((m - 1) * 30.4 + md - 20) / 365.0 * 6.2832;
        t[d - first] = (short)(103 - 72 * cos(yr) + cold[wi] + 28 * sin(d * 0.37) * cos(d * 0.083) + 15 * sin(d * 0.9));
        if (d >= from && strcmp(kind, "nogas") != 0) r[n++] = (hist_pt_t){ d * 86400L, litres };
        litres += 700 + (m >= 6 && m <= 8 ? 0 : 1000 * fig[wi] * (1 + 0.09 * sin(m * 2.1 + w)) * dd_weighted(t[d - first], m) / 100.0);
    }
    if (n) r[n++] = (hist_pt_t){ end * 86400L, litres };
    dd_temps_t tt = { first, end - first, t };
    char st[40];
    memcpy(st, D.station, sizeof st);
    calc(r, n, &tt, &D);
    memcpy(D.station, st, sizeof st);
    D.temps = 1;
    D.temp_state = DAYTEMP_OK;
}
#endif
