/* One background fetch at a time, at low priority. See bgjob.h. */
#include "bgjob.h"
#include "shell_util.h"
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define BG_NICE        5     /* nice level of a background fetch, so touch and drawing win */
#define BG_LOCK_WAIT_S 120   /* longest wait for the turn; then the job runs anyway */
#define BG_USER_MAX_S  20    /* how long a job stays at BG_PRIO_USER */
#define BG_TURN_MAX_S  150   /* a turn held longer than this (a hung job) is taken over */

static pthread_mutex_t g_cnt = PTHREAD_MUTEX_INITIALIZER;     /* guards everything below */
static int  g_wait[BG_PRIOS];       /* threads waiting for the turn, per priority */
static int  g_busy;                   /* a job holds the turn (a flag, not a second mutex:
                                       * pthread_mutex_trylock is not in the Toon 1 ABI baseline) */
static long g_busy_since;             /* mono s when the current turn was taken */
static unsigned g_turn;               /* numbers the turns, so a job whose turn was taken over
                                       * does not free the next holder's turn when it ends */
static int  g_active;                 /* jobs waiting for the turn or running */
static long g_last_end;               /* mono s when the last job ended (0: none yet) */
static int  g_nice = -1;              /* -1 unknown, 2 being probed, 0 no `nice` command, 1 yes */

static __thread int t_prio;           /* BG_PRIO_* of this thread */
static __thread int t_back;           /* its priority before bg_set_prio(BG_PRIO_USER) */
static __thread long t_user_until;    /* mono s until which BG_PRIO_USER holds */
static __thread int t_bg;             /* this thread is a background fetch thread */
static __thread int t_depth;          /* nested bg_popen/bg_system calls */
static __thread unsigned t_owns;      /* the turn number this thread holds (0: none) */

static long mono_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec;
}

static long g_t0;                     /* mono s at the first bg call (process start, roughly) */

void bg_thread_begin(int prio) {
    t_prio = (prio >= 0 && prio < BG_PRIOS) ? prio : BG_PRIOS - 1;
    pthread_mutex_lock(&g_cnt);
    if (!g_t0) g_t0 = mono_s();
    int need = (g_nice == -1);
    if (need) g_nice = 2;                 /* only this thread probes; the others run un-niced meanwhile */
    pthread_mutex_unlock(&g_cnt);
    if (need) {
        /* once: does this Toon have a `nice` command? (busybox usually does) */
        int ok = (system("nice -n 5 true >/dev/null 2>&1") == 0);
        pthread_mutex_lock(&g_cnt);
        g_nice = ok;
        pthread_mutex_unlock(&g_cnt);
        if (!ok) fprintf(stderr, "[bg] no `nice` command: background fetches keep normal priority\n");
    }
    t_bg = 1;
}

void bg_set_prio(int prio) {
    int p = (prio >= 0 && prio < BG_PRIOS) ? prio : BG_PRIOS - 1;
    if (p == BG_PRIO_USER && t_prio != BG_PRIO_USER) {
        t_back = t_prio;                              /* where it drops back to */
        t_user_until = mono_s() + BG_USER_MAX_S;
    }
    t_prio = p;
}

static void bg_enter(void) {
    if (t_depth++ > 0) return;                      /* nested: this thread already has its turn */
    /* A long user job (a price chart backfilling years in chunks) goes first only for its
     * first BG_USER_MAX_S; after that it takes turns like the background fetches. */
    if (t_prio == BG_PRIO_USER && mono_s() > t_user_until) t_prio = t_back;
    pthread_mutex_lock(&g_cnt);
    g_active++;
    g_wait[t_prio]++;
    pthread_mutex_unlock(&g_cnt);
    long give_up = mono_s() + BG_LOCK_WAIT_S;
    t_owns = 0;
    for (;;) {
        pthread_mutex_lock(&g_cnt);
        long now = mono_s();
        int got = !g_busy || now - g_busy_since > BG_TURN_MAX_S;   /* free, or its holder hangs */
        for (int p = 0; got && p < t_prio; p++)
            if (g_wait[p] > 0) got = 0;              /* a more important job is waiting */
        if (got) {
            if (g_busy) fprintf(stderr, "[bg] a job held the turn for %ld s: taken over\n", now - g_busy_since);
            g_busy = 1;
            g_busy_since = now;
            if (++g_turn == 0) g_turn = 1;
            t_owns = g_turn;
        }
        pthread_mutex_unlock(&g_cnt);
        if (got) break;
        if (mono_s() >= give_up) break;             /* run anyway: never block for long */
        usleep(100000);
    }
    pthread_mutex_lock(&g_cnt);
    g_wait[t_prio]--;
    pthread_mutex_unlock(&g_cnt);
}

static void bg_leave(void) {
    if (--t_depth > 0) return;
    pthread_mutex_lock(&g_cnt);
    if (t_owns && t_owns == g_turn) g_busy = 0;   /* not if the turn was taken over meanwhile */
    t_owns = 0;
    g_active--;
    g_last_end = mono_s();
    pthread_mutex_unlock(&g_cnt);
}

/* The command with `nice` in front. A plain command gets the prefix as it is;
 * a compound one (&&, |, ;, braces) is wrapped in `sh -c '...'` so that all
 * of it runs niced. Returns a malloc'ed string. */
static char * wrap(const char * cmd) {
    size_t n = strlen(cmd) * 4 + 48;
    char * w = malloc(n);
    if (!w) return NULL;
    pthread_mutex_lock(&g_cnt);
    int nice_ok = (g_nice == 1);
    pthread_mutex_unlock(&g_cnt);
    if (!nice_ok) { snprintf(w, n, "%s", cmd); return w; }
    if (!strpbrk(cmd, "&|;{}()")) {
        snprintf(w, n, "nice -n %d %s", BG_NICE, cmd);
        return w;
    }
    char * q = malloc(n);
    if (!q) { free(w); return NULL; }
    if (!sh_quote(q, n, cmd)) { free(q); free(w); return NULL; }
    snprintf(w, n, "nice -n %d sh -c %s", BG_NICE, q);
    free(q);
    return w;
}

FILE * bg_popen(const char * cmd, const char * mode) {
    if (!t_bg) return popen(cmd, mode);
    bg_enter();
    char * w = wrap(cmd);
    FILE * f = w ? popen(w, mode) : NULL;
    free(w);
    if (!f) bg_leave();
    return f;
}

int bg_pclose(FILE * f) {
    int rc = pclose(f);
    if (t_bg && t_depth > 0) bg_leave();
    return rc;
}

int bg_system(const char * cmd) {
    if (!t_bg) return system(cmd);
    bg_enter();
    char * w = wrap(cmd);
    int rc = w ? system(w) : -1;
    free(w);
    bg_leave();
    return rc;
}

void bg_wait_idle(int min_age_s, int quiet_s, int max_s) {
    long start = mono_s();
    for (;;) {
        long now = mono_s();
        pthread_mutex_lock(&g_cnt);
        int  active = g_active;
        long last = g_last_end;
        long t0 = g_t0 ? g_t0 : start;
        pthread_mutex_unlock(&g_cnt);
        int old_enough = (now - t0) >= min_age_s;
        int quiet = (active == 0) && (last == 0 || (now - last) >= quiet_s);
        if (old_enough && quiet) return;
        if (now - start >= max_s) return;
        sleep(2);
    }
}
