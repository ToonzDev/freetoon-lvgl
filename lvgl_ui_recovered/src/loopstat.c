/* loopstat.c -- see loopstat.h. */
#ifdef SIM
#define _GNU_SOURCE     /* dladdr: the sim names the callbacks */
#include <dlfcn.h>
#endif
#include "loopstat.h"
#include "screens.h"   /* ui_is_dimmed */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define LS_MAX 160

static volatile sig_atomic_t g_req;    /* seconds requested, 0 = none */
static int      g_active, g_secs;
static double   g_t0_ms, g_cpu0_ms, g_mark_ms, g_handler_ms, g_other_ms;
static uint32_t g_passes;
static long     g_tick0, g_vcs0, g_ivcs0;

/* the display driver's callbacks, wrapped while measuring */
static lv_disp_drv_t * g_drv;
static void (*g_orig_flush)(lv_disp_drv_t *, const lv_area_t *, lv_color_t *);
static void (*g_orig_monitor)(lv_disp_drv_t *, uint32_t, uint32_t);
static uint32_t g_refr_n, g_refr_ms, g_flush_n;
static uint64_t g_refr_px, g_flush_px;
static double   g_flush_cpu_ms;

static struct { lv_timer_t * t; lv_timer_cb_t cb; } g_wrap[LS_MAX];
static int g_nwrap;
static struct { lv_timer_cb_t cb; uint32_t runs, period; double ms, max_ms; } g_st[LS_MAX];
static int g_nst;

static double now_ms(clockid_t c) {
    struct timespec t;
    clock_gettime(c, &t);
    return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}
static double cpu_ms(void) { return now_ms(CLOCK_THREAD_CPUTIME_ID); }

/* The main thread's utime+stime (clock ticks) and context switches, as the
 * device check reads them, so both numbers can be compared. */
static void proc_counts(long * ticks, long * vcs, long * ivcs) {
    char path[64], line[512];
    *ticks = *vcs = *ivcs = -1;
    snprintf(path, sizeof path, "/proc/self/task/%d/stat", (int)getpid());
    FILE * f = fopen(path, "r");
    if (f) {
        if (fgets(line, sizeof line, f)) {
            const char * p = strrchr(line, ')');      /* comm may hold spaces */
            unsigned long ut = 0, st = 0;
            if (p && sscanf(p + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %lu %lu", &ut, &st) == 2)
                *ticks = (long)(ut + st);
        }
        fclose(f);
    }
    snprintf(path, sizeof path, "/proc/self/task/%d/status", (int)getpid());
    f = fopen(path, "r");
    if (f) {
        while (fgets(line, sizeof line, f)) {
            if (!strncmp(line, "voluntary_ctxt_switches:", 24))    *vcs  = strtol(line + 24, NULL, 10);
            if (!strncmp(line, "nonvoluntary_ctxt_switches:", 27)) *ivcs = strtol(line + 27, NULL, 10);
        }
        fclose(f);
    }
}

static void tramp(lv_timer_t * t) {
    lv_timer_cb_t cb = NULL;
    for (int i = 0; i < g_nwrap; i++) if (g_wrap[i].t == t) { cb = g_wrap[i].cb; break; }
    if (!cb) return;
    int k = 0;
    while (k < g_nst && g_st[k].cb != cb) k++;
    if (k == g_nst && g_nst < LS_MAX) { memset(&g_st[k], 0, sizeof g_st[k]); g_st[k].cb = cb; g_nst++; }
    if (k < LS_MAX) g_st[k].period = t->period;
    double a = cpu_ms();
    cb(t);                                   /* may delete t: not touched after this */
    double d = cpu_ms() - a;
    if (k < LS_MAX) {
        g_st[k].runs++;
        g_st[k].ms += d;
        if (d > g_st[k].max_ms) g_st[k].max_ms = d;
    }
}

static void wrap_timers(void) {
    for (lv_timer_t * t = lv_timer_get_next(NULL); t; t = lv_timer_get_next(t)) {
        if (t->timer_cb == tramp) continue;
        int i = 0;
        while (i < g_nwrap && g_wrap[i].t != t) i++;  /* a freed timer's address may come back */
        if (i == g_nwrap) { if (g_nwrap >= LS_MAX) continue; g_nwrap++; }
        g_wrap[i].t = t;
        g_wrap[i].cb = t->timer_cb;
        t->timer_cb = tramp;
    }
}

static void unwrap_timers(void) {
    for (lv_timer_t * t = lv_timer_get_next(NULL); t; t = lv_timer_get_next(t)) {
        if (t->timer_cb != tramp) continue;
        for (int i = 0; i < g_nwrap; i++)
            if (g_wrap[i].t == t) { t->timer_cb = g_wrap[i].cb; break; }
    }
    g_nwrap = 0;
}

static void flush_wrap(lv_disp_drv_t * drv, const lv_area_t * a, lv_color_t * px) {
    double c = cpu_ms();
    g_orig_flush(drv, a, px);
    g_flush_cpu_ms += cpu_ms() - c;
    g_flush_n++;
    g_flush_px += (uint64_t)lv_area_get_size(a);
}

static void monitor_wrap(lv_disp_drv_t * drv, uint32_t time, uint32_t px) {
    g_refr_n++;
    g_refr_ms += time;
    g_refr_px += px;
    if (g_orig_monitor) g_orig_monitor(drv, time, px);
}

static void on_sigusr2(int sig) { (void)sig; g_req = LOOPSTAT_DEFAULT_SECS; }

void loopstat_install_signal(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_sigusr2;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    sigaction(SIGUSR2, &sa, NULL);
}

void loopstat_request(int secs) { g_req = secs > 0 ? secs : LOOPSTAT_DEFAULT_SECS; }
int  loopstat_active(void)      { return g_active; }

static void start(lv_disp_drv_t * drv) {
    g_secs = g_req;
    g_req = 0;
    g_active = 1;
    g_passes = 0;
    g_handler_ms = g_other_ms = 0;
    g_refr_n = g_refr_ms = g_flush_n = 0;
    g_refr_px = g_flush_px = 0;
    g_flush_cpu_ms = 0;
    g_nst = 0;
    g_nwrap = 0;
    g_drv = drv;
    if (drv) {
        g_orig_flush = drv->flush_cb;
        g_orig_monitor = drv->monitor_cb;
        if (g_orig_flush) drv->flush_cb = flush_wrap;
        drv->monitor_cb = monitor_wrap;
    }
    proc_counts(&g_tick0, &g_vcs0, &g_ivcs0);
    g_t0_ms = now_ms(CLOCK_MONOTONIC);
    g_cpu0_ms = g_mark_ms = cpu_ms();
    fprintf(stderr, "[loopstat] measuring the UI loop for %d s\n", g_secs);
}

static const char * cb_name(lv_timer_cb_t cb, char * buf, size_t n) {
#ifdef SIM
    Dl_info di;
    if (dladdr((void *)cb, &di)) {
        if (di.dli_sname) return di.dli_sname;
        snprintf(buf, n, "+0x%lx", (unsigned long)((char *)cb - (char *)di.dli_fbase));
        return buf;
    }
#endif
    snprintf(buf, n, "%p", (void *)cb);
    return buf;
}

static void finish(void) {
    double wall = now_ms(CLOCK_MONOTONIC) - g_t0_ms;
    double cpu = cpu_ms() - g_cpu0_ms;
    long ticks, vcs, ivcs;
    proc_counts(&ticks, &vcs, &ivcs);
    unwrap_timers();
    if (g_drv) {
        if (g_orig_flush) g_drv->flush_cb = g_orig_flush;
        g_drv->monitor_cb = g_orig_monitor;
    }
    g_active = 0;
    double s = wall / 1000.0;
    if (s <= 0) s = 1;
    int hor = lv_disp_get_hor_res(NULL), ver = lv_disp_get_ver_res(NULL);
    double screen = (double)(hor > 0 ? hor : 1) * (ver > 0 ? ver : 1);
    fprintf(stderr, "[loopstat] %.1f s, %s: %.0f passes/s, main thread CPU %.1f ms/s (%.1f%%)",
            s, ui_is_dimmed() ? "dimmed" : "awake", g_passes / s, cpu / s, cpu / s / 10.0);
    if (ticks >= 0 && g_tick0 >= 0)
        fprintf(stderr, ", /proc utime+stime %.1f%%", (ticks - g_tick0) / s);   /* 100 ticks/s */
    if (vcs >= 0 && g_vcs0 >= 0)
        fprintf(stderr, ", ctx switches %.0f/s voluntary + %.0f/s involuntary",
                (vcs - g_vcs0) / s, (ivcs - g_ivcs0) / s);
    fprintf(stderr, "\n");
    fprintf(stderr, "[loopstat]   in lv_timer_handler %.1f ms/s, rest of the loop %.1f ms/s\n",
            g_handler_ms / s, g_other_ms / s);
    fprintf(stderr, "[loopstat]   redraws %.1f/s, %.0f px/s (%.2f screens/s), render %.1f ms/s; "
            "flush %.1f/s, %.0f px/s, %.1f ms/s CPU\n",
            g_refr_n / s, g_refr_px / s, g_refr_px / s / screen, g_refr_ms / s,
            g_flush_n / s, g_flush_px / s, g_flush_cpu_ms / s);
    /* most expensive first */
    for (int i = 0; i < g_nst; i++)
        for (int j = i + 1; j < g_nst; j++)
            if (g_st[j].ms > g_st[i].ms) { __typeof__(g_st[0]) x = g_st[i]; g_st[i] = g_st[j]; g_st[j] = x; }
    for (int i = 0; i < g_nst; i++) {
        char nb[48];
        fprintf(stderr, "[loopstat]   timer %-28s period %5u ms: %6.1f runs/s, %7.2f ms/s CPU, max %.1f ms\n",
                cb_name(g_st[i].cb, nb, sizeof nb), g_st[i].period, g_st[i].runs / s,
                g_st[i].ms / s, g_st[i].max_ms);
    }
}

int loopstat_pass_start(lv_disp_drv_t * drv) {
    if (!g_active) {
        if (!g_req) return 0;
        start(drv);
    } else {
        double c = cpu_ms();
        g_other_ms += c - g_mark_ms;
        g_mark_ms = c;
        if (now_ms(CLOCK_MONOTONIC) - g_t0_ms >= g_secs * 1000.0) { finish(); return 1; }
    }
    g_passes++;
    wrap_timers();
    return 0;
}

void loopstat_after_handler(void) {
    if (!g_active) return;
    double c = cpu_ms();
    g_handler_ms += c - g_mark_ms;
    g_mark_ms = c;
}
