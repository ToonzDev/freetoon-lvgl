/* What is normal for a day: see day_avg.h. */
#include "day_avg.h"
#include "settings.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#define DAY     86400L
#define AGAIN_S (3 * 3600)
#define RETRY_S 600             /* nothing known: the history is not up yet, or the first days */

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static float g_avg[DAVG_N] = { -1, -1, -1, -1 };

static double series_avg(const char * series, long today) {
    hist_pt_t r[DAVG_DAYS + 4];
    int n = hist_read(series, "10yrdays", (today - DAVG_DAYS) * DAY, today * DAY, DAVG_DAYS + 4, r, 0);
    return n > 0 ? day_avg_calc(r, n) : NAN;
}
/* Water has hours only: the reading at 00:00 UTC of each day. */
static double water_avg(long today) {
    enum { CAP = DAVG_DAYS * 24 + 8 };
    hist_pt_t * r = malloc(CAP * sizeof *r);
    if (!r) return NAN;
    int n = hist_read("water_quantity", "10yrhours", (today - DAVG_DAYS) * DAY, today * DAY, CAP, r, 0), k = 0;
    for (int i = 0; i < n; i++) if (r[i].ts % DAY == 0) r[k++] = r[i];
    double v = day_avg_calc(r, k);
    free(r);
    return v;
}

/* 1 = at least one is known */
static int day_avg_read(time_t now) {
    long today = (long)now / DAY;
    double v[DAVG_N], nt = series_avg("elec_quantity_nt", today), lt = series_avg("elec_quantity_lt", today);
    v[DAVG_ELEC] = isnan(nt) ? lt : isnan(lt) ? nt : nt + lt;      /* a meter with one tariff */
    v[DAVG_GAS] = series_avg("gas_quantity", today);
    v[DAVG_SUN] = series_avg("elec_solar_quantity", today);
    v[DAVG_WATER] = water_avg(today);
    int any = 0;
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < DAVG_N; i++) {
        g_avg[i] = isnan(v[i]) ? -1 : (float)(v[i] / 1000.0);
        if (g_avg[i] > 0) any = 1;
    }
    pthread_mutex_unlock(&g_mu);
    return any;
}

static void * avg_thread(void * arg) {
    (void)arg;
    sleep(45);                                  /* the history and the master first */
    for (;;) {
        time_t now = time(NULL);
        /* only the bars on the dim screen show it */
        if (!settings.show_dim_bars || now < 1600000000L) { sleep(60); continue; }
        sleep(day_avg_read(now) ? AGAIN_S : RETRY_S);
    }
    return NULL;
}

int day_avg_start(void) {
    pthread_t t;
    if (pthread_create(&t, NULL, avg_thread, NULL) != 0) return -1;
    pthread_detach(t);
    return 0;
}

float day_avg_get(int what) {
    if (what < 0 || what >= DAVG_N) return -1;
#ifdef SIM
    /* SIM_DAYAVG="<electricity>,<gas>,<sun>,<water>" in kWh / m3, -1 = not known */
    const char * sim = getenv("SIM_DAYAVG");
    if (sim) {
        float a[DAVG_N] = { -1, -1, -1, -1 };
        sscanf(sim, "%f,%f,%f,%f", &a[0], &a[1], &a[2], &a[3]);
        return a[what];
    }
#endif
    pthread_mutex_lock(&g_mu);
    float v = g_avg[what];
    pthread_mutex_unlock(&g_mu);
    return v;
}
