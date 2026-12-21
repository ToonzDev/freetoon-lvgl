/* loopstat.c -- see loopstat.h. */
#ifdef SIM
#define _GNU_SOURCE     /* dladdr: the sim names the callbacks */
#include <dlfcn.h>
#endif
#include "loopstat.h"
#include "screens.h"   /* ui_is_dimmed */
#include "lvgl/src/misc/lv_gc.h"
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
static double   g_wmark_ms, g_handler_wall_ms, g_handler_wall_max;
static double   g_idle_wall_ms, g_idle_wall_max;
static uint32_t g_passes;
static long     g_tick0, g_vcs0, g_ivcs0;

/* the display driver's callbacks, wrapped while measuring */
static lv_disp_drv_t * g_drv;
static void (*g_orig_flush)(lv_disp_drv_t *, const lv_area_t *, lv_color_t *);
static void (*g_orig_monitor)(lv_disp_drv_t *, uint32_t, uint32_t);
static uint32_t g_refr_n, g_refr_ms, g_flush_n;
static uint64_t g_refr_px, g_flush_px;
static double   g_flush_cpu_ms;

/* what gets redrawn: the invalidated areas (as LVGL's refresh timer finds
 * them), and the animations that run */
#define LS_AREAS 128
static struct { lv_area_t a; uint32_t n; } g_areas[LS_AREAS];
static int g_nareas;
#define LS_ANIMS 24
static struct { lv_anim_exec_xcb_t cb; void * var; uint32_t n; } g_anims[LS_ANIMS];
static int g_nanims;
static void note_inv_areas(lv_disp_t * d);

static struct { lv_timer_t * t; lv_timer_cb_t cb; } g_wrap[LS_MAX];
static int g_nwrap;
/* ms/max_ms: the callback's CPU; wall_ms/max_wall_ms: its wall-clock time, which also
 * counts time it spends blocked (a socket read, a lock) without using the CPU */
static struct { lv_timer_cb_t cb; uint32_t runs, period; double ms, max_ms, wall_ms, max_wall_ms; } g_st[LS_MAX];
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
    lv_disp_t * dp = lv_disp_get_default();
    if (dp && t == dp->refr_timer) note_inv_areas(dp);
    double a = cpu_ms(), aw = now_ms(CLOCK_MONOTONIC);
    cb(t);                                  /* may delete t: not touched after this */
    double d = cpu_ms() - a, dw = now_ms(CLOCK_MONOTONIC) - aw;
    if (k < LS_MAX) {
        g_st[k].runs++;
        g_st[k].ms += d;
        if (d > g_st[k].max_ms) g_st[k].max_ms = d;
        g_st[k].wall_ms += dw;
        if (dw > g_st[k].max_wall_ms) g_st[k].max_wall_ms = dw;
    }
}

/* Point every timer at tramp() so its CPU time is counted. Run on every pass:
 * timers created while measuring get wrapped too. */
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

/* the areas LVGL is about to redraw (read just before its refresh timer runs) */
static void note_inv_areas(lv_disp_t * d) {
    for (uint16_t k = 0; k < d->inv_p; k++) {
        const lv_area_t * a = &d->inv_areas[k];
        int i = 0;
        while (i < g_nareas && memcmp(&g_areas[i].a, a, sizeof *a)) i++;
        if (i == g_nareas && g_nareas < LS_AREAS) { g_areas[i].a = *a; g_areas[i].n = 0; g_nareas++; }
        if (i < LS_AREAS) g_areas[i].n++;
    }
}

static void sample_anims(void) {
    lv_anim_t * an;
    _LV_LL_READ(&LV_GC_ROOT(_lv_anim_ll), an) {
        int i = 0;
        while (i < g_nanims && !(g_anims[i].cb == an->exec_cb && g_anims[i].var == an->var)) i++;
        if (i == g_nanims && g_nanims < LS_ANIMS) {
            g_anims[i].cb = an->exec_cb; g_anims[i].var = an->var; g_anims[i].n = 0; g_nanims++;
        }
        if (i < LS_ANIMS) g_anims[i].n++;
    }
}

/* the deepest visible object that holds area a */
static lv_obj_t * obj_at(lv_obj_t * o, const lv_area_t * a) {
    if (!o || lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) || !_lv_area_is_in(a, &o->coords, 0)) return NULL;
    for (int i = (int)lv_obj_get_child_cnt(o) - 1; i >= 0; i--) {
        lv_obj_t * r = obj_at(lv_obj_get_child(o, i), a);
        if (r) return r;
    }
    return o;
}

static void print_obj(const char * tag, lv_obj_t * o) {
    if (!o) { fprintf(stderr, "[loopstat]       %s: none\n", tag); return; }
    lv_obj_t * p = lv_obj_get_parent(o);
    fprintf(stderr, "[loopstat]       %s: obj %p class %p at %d,%d %dx%d, parent %p class %p, %u children\n",
            tag, (void *)o, (void *)o->class_p, o->coords.x1, o->coords.y1,
            lv_area_get_width(&o->coords), lv_area_get_height(&o->coords),
            (void *)p, p ? (void *)p->class_p : NULL, (unsigned)lv_obj_get_child_cnt(o));
}

static int obj_in_tree(void * v, lv_obj_t * o) {   /* is v an object in this tree? */
    if (!o) return 0;
    if ((void *)o == v) return 1;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++)
        if (obj_in_tree(v, lv_obj_get_child(o, i))) return 1;
    return 0;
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
    g_handler_wall_ms = g_handler_wall_max = 0;
    g_idle_wall_ms = g_idle_wall_max = 0;
    g_refr_n = g_refr_ms = g_flush_n = 0;
    g_refr_px = g_flush_px = 0;
    g_flush_cpu_ms = 0;
    g_nst = 0;
    g_nwrap = 0;
    g_nareas = g_nanims = 0;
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
    fprintf(stderr, "[loopstat]   lv_timer_handler wall clock %.1f ms/s, longest pass %.0f ms\n",
            g_handler_wall_ms / s, g_handler_wall_max);
    fprintf(stderr, "[loopstat]   ui_idle_tick wall clock %.1f ms/s, longest %.0f ms\n",
            g_idle_wall_ms / s, g_idle_wall_max);
    fprintf(stderr, "[loopstat]   redraws %.1f/s, %.0f px/s (%.2f screens/s), render %.1f ms/s; "
            "flush %.1f/s, %.0f px/s, %.1f ms/s CPU\n",
            g_refr_n / s, g_refr_px / s, g_refr_px / s / screen, g_refr_ms / s,
            g_flush_n / s, g_flush_px / s, g_flush_cpu_ms / s);
    /* most expensive first */
    for (int i = 0; i < g_nst; i++)
        for (int j = i + 1; j < g_nst; j++)
            if (g_st[j].wall_ms > g_st[i].wall_ms) { __typeof__(g_st[0]) x = g_st[i]; g_st[i] = g_st[j]; g_st[j] = x; }
    for (int i = 0; i < g_nst; i++) {
        char nb[48];
        fprintf(stderr, "[loopstat]   timer %-28s period %5u ms: %6.1f runs/s, %7.2f ms/s CPU, max %.1f ms; "
                "wall %.1f ms/s, max %.0f ms\n",
                cb_name(g_st[i].cb, nb, sizeof nb), g_st[i].period, g_st[i].runs / s,
                g_st[i].ms / s, g_st[i].max_ms, g_st[i].wall_ms / s, g_st[i].max_wall_ms);
    }
    for (int i = 0; i < g_nanims; i++)
        for (int j = i + 1; j < g_nanims; j++)
            if (g_anims[j].n > g_anims[i].n) { __typeof__(g_anims[0]) x = g_anims[i]; g_anims[i] = g_anims[j]; g_anims[j] = x; }
    for (int i = 0; i < g_nanims && i < 10; i++) {
        fprintf(stderr, "[loopstat]   anim exec %p var %p: in %.0f%% of passes\n", (void *)g_anims[i].cb,
                g_anims[i].var, g_passes ? g_anims[i].n * 100.0 / g_passes : 0.0);
        void * v = g_anims[i].var;
        if (obj_in_tree(v, lv_scr_act()) || obj_in_tree(v, lv_layer_top()) || obj_in_tree(v, lv_layer_sys()))
            print_obj("var", (lv_obj_t *)v);
    }
    for (int i = 0; i < g_nareas; i++)
        for (int j = i + 1; j < g_nareas; j++)
            if (g_areas[j].n > g_areas[i].n) { __typeof__(g_areas[0]) x = g_areas[i]; g_areas[i] = g_areas[j]; g_areas[j] = x; }
    for (int i = 0; i < g_nareas && i < 8; i++) {
        const lv_area_t * a = &g_areas[i].a;
        fprintf(stderr, "[loopstat]   flush area %d,%d-%d,%d (%dx%d): %.1f/s\n", a->x1, a->y1, a->x2, a->y2,
                lv_area_get_width(a), lv_area_get_height(a), g_areas[i].n / s);
        lv_obj_t * o = obj_at(lv_layer_sys(), a);
        if (!o || o == lv_layer_sys()) o = obj_at(lv_layer_top(), a);
        if (!o || o == lv_layer_top()) o = obj_at(lv_scr_act(), a);
        print_obj("under", o);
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
    g_wmark_ms = now_ms(CLOCK_MONOTONIC);
    sample_anims();
    return 0;
}

void loopstat_idle_tick(void (*fn)(void)) {
    if (!g_active) { fn(); return; }
    double a = now_ms(CLOCK_MONOTONIC);
    fn();
    double w = now_ms(CLOCK_MONOTONIC) - a;
    g_idle_wall_ms += w;
    if (w > g_idle_wall_max) g_idle_wall_max = w;
}

void loopstat_after_handler(void) {
    if (!g_active) return;
    double c = cpu_ms();
    g_handler_ms += c - g_mark_ms;
    g_mark_ms = c;
    double w = now_ms(CLOCK_MONOTONIC) - g_wmark_ms;
    g_handler_wall_ms += w;
    if (w > g_handler_wall_max) g_handler_wall_max = w;
}
