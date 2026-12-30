/* stats_night: the electricity a house uses at night, see stats_night.h. */
#include "stats_night.h"
#include "bgjob.h"
#include "i18n.h"
#include "lvgl.h"
#include "notify.h"
#include "settings.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CHUNK    100                    /* nights per question to the history: 2400 hours, small enough for a Toon 1 */
#define RECENT   (NU_BACK + 38)         /* a judgement, and the 30 nights of the first page */
#define EMPTY    4                      /* this many chunks without a night: before the first reading */
#define AGAIN_S  3600                   /* last night has no reading: look again after this */

static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;
static snight_t D;                      /* the last result */
static int      g_busy;
static unsigned g_version;
static long     g_done_at;
#ifdef SIM
static const char * g_sim;
#endif

/* ---- reading ---- */
static int last_night(int until) {      /* the day number of the last night that is over */
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    /* a few minutes for the store to write the last hour */
    int over = tm.tm_hour > until || (tm.tm_hour == until && tm.tm_min >= 5);
    return dd_day(tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday) - !over;
}

static int has_sun(void) {
    static const char * const s[] = { "elec_solar_quantity", "elec_quantity_nt_produ", "elec_quantity_lt_produ" };
    for (unsigned i = 0; i < sizeof s / sizeof s[0]; i++) {
        double v;
        long ts;
        if (hist_last(s[i], "5yrhours", &v, &ts, 0) == 0 && !isnan(v) && v > 0 && ts > (long)time(NULL) - 7 * 86400L) return 1;
    }
    return 0;
}

/* The nights of the mornings from .. from + n - 1 (n <= CHUNK) into w. 0 = ok, -1 = the history cannot be read. */
static int read_nights(int from, int n, int until, short * w, int * still) {
    enum { PAD = 12 };                  /* hours: local midnight is not that of UTC */
    int    nh = n * 24 + 2 * PAD, max = nh + 8;
    long   h0 = from * 24L - PAD;
    int  * use = malloc((size_t)nh * sizeof *use);
    hist_pt_t * r = malloc((size_t)max * sizeof *r);
    int rc = use && r ? 0 : -1;
    if (!rc) for (int i = 0; i < nh; i++) use[i] = NU_NONE;
    static const char * const s[2] = { "elec_quantity_nt", "elec_quantity_lt" };
    for (int k = 0; k < 2 && !rc; k++) {
        int got = hist_read(s[k], "5yrhours", h0 * 3600, (h0 + nh) * 3600, max, r, HIST_SLOW);
        if (got >= 0) nu_add_counter(r, got, h0, nh, use);
        else if (got != HIST_ENOSERIES) {
            fprintf(stderr, "[night] %s cannot be read (%d)\n", s[k], got);
            rc = -1;
        }
    }
    for (int i = 0; i < n && !rc; i++) {
        w[i] = (short)nu_night(use, h0, nh, from + i, until);
        int k = (from + i) * 24 - (int)h0;
        if (still && w[i] == NU_NONE && use[k] == 0 && use[k + 1] == 0) (*still)++;
    }
    free(use);
    free(r);
    return rc;
}
int snight_until(void) { return has_sun() ? 5 : 6; }
int snight_read(int from, int n, int until, short * w) { return read_nights(from, n, until, w, NULL); }

static void publish(const snight_t * d) {
    pthread_mutex_lock(&g_mtx);
    D = *d;
    g_version++;
    pthread_mutex_unlock(&g_mtx);
}

static void find_oldest(snight_t * d) {
    d->oldest = 0;
    for (int i = 0; i < SNI_MAX && !d->oldest; i++) if (d->w[i] != NU_NONE) d->oldest = d->last - (SNI_MAX - 1) + i;
}

static void work(int all) {
    snight_t * d = malloc(sizeof *d);
    int rc = d ? 0 : -1;
    if (!rc) {
        pthread_mutex_lock(&g_mtx);
        *d = D;
        pthread_mutex_unlock(&g_mtx);
        int until = snight_until(), last = last_night(until), day0 = last - (SNI_MAX - 1);
        int fresh = !d->done || d->until != until || last < d->last || last - d->last > 30;
        int from = last - (fresh ? RECENT : last - d->last + 2) + 1;
        if (fresh) {
            memset(d, 0, sizeof *d);
            for (int i = 0; i < SNI_MAX; i++) d->w[i] = NU_NONE;
        } else {
            int by = last - d->last;                                /* the days that passed */
            memmove(d->w, d->w + by, (size_t)(SNI_MAX - by) * sizeof d->w[0]);
            for (int i = SNI_MAX - by; i < SNI_MAX; i++) d->w[i] = NU_NONE;
        }
        d->until = until;
        d->last = last;
        int still = 0;
        for (int a = from; a <= last && !rc; a += CHUNK) {
            int n = last - a + 1 < CHUNK ? last - a + 1 : CHUNK;
            rc = read_nights(a, n, until, d->w + (a - day0), last - a < CHUNK ? &still : NULL);
        }
        if (!rc) {
            if (fresh) d->still = still;
            d->done = 1;
            d->failed = 0;
            find_oldest(d);
            publish(d);
        }
        if (!rc && all && !d->all) {
            int empty = 0;
            for (int e = last - RECENT; e >= day0 && !rc && empty < EMPTY; e -= CHUNK) {
                int a = e - CHUNK + 1 < day0 ? day0 : e - CHUNK + 1, n = e - a + 1, have = 0;
                rc = read_nights(a, n, until, d->w + (a - day0), NULL);
                for (int i = 0; i < n && !rc; i++) have += d->w[a - day0 + i] != NU_NONE;
                empty = have ? 0 : empty + 1;
            }
            if (!rc) {
                d->all = 1;
                find_oldest(d);
                publish(d);
            }
        }
    }
    pthread_mutex_lock(&g_mtx);
    if (rc) { D.failed = 1; g_version++; }
    g_done_at = (long)time(NULL) - (rc ? AGAIN_S - 60 : 0);         /* not read: again in a minute */
    g_busy = 0;
    pthread_mutex_unlock(&g_mtx);
    free(d);
}

#ifndef WASM_BUILD
static void * worker(void * arg) {
    bg_thread_begin(BG_PRIO_USER);                                  /* a screen is waiting for it */
    work(arg != NULL);
    return NULL;
}
#endif

void snight_want(int all) {
#ifdef SIM
    if (g_sim) return;
#endif
    long now = (long)time(NULL);
    pthread_mutex_lock(&g_mtx);
    int due = now - g_done_at >= AGAIN_S || now < g_done_at;
    int go = !g_busy && (!g_done_at || (D.failed ? due : !D.done || (all && !D.all) || last_night(D.until) != D.last ||
                                                         (due && D.w[SNI_MAX - 1] == NU_NONE)));
    if (go) g_busy = 1;
    pthread_mutex_unlock(&g_mtx);
    if (!go) return;
#ifdef WASM_BUILD
    work(all);                                                      /* the browser: no threads, and fast enough */
#else
    pthread_t th;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&at, 256 * 1024);
    if (pthread_create(&th, &at, worker, all ? (void *)&D : NULL) != 0) {
        fprintf(stderr, "[night] worker thread failed\n");
        pthread_mutex_lock(&g_mtx);
        g_busy = 0;
        pthread_mutex_unlock(&g_mtx);
    }
    pthread_attr_destroy(&at);
#endif
}

void snight_get(snight_t * out) {
    pthread_mutex_lock(&g_mtx);
    *out = D;
    pthread_mutex_unlock(&g_mtx);
}

unsigned snight_version(void) {
    pthread_mutex_lock(&g_mtx);
    unsigned v = g_version;
    pthread_mutex_unlock(&g_mtx);
    return v;
}

nu_nights_t snight_nights(const snight_t * s) { return (nu_nights_t){ s->last - (SNI_MAX - 1), SNI_MAX, s->w }; }

/* ---- the message ---- */
void snight_message(const nu_state_t * s, char * out, size_t n) {
    int w = (s->more + 2) / 5 * 5;                                  /* to 5 W */
    if (s->alarm == NU_SLOW) {
        snprintf(out, n, tr("Je huis gebruikt 's nachts al een paar weken %d W meer dan daarvoor. Is er iets bijgekomen?",
                            "At night your house has used %d W more for a few weeks now. Is something new switched on?"), w);
        return;
    }
    int y, m, d;
    dd_date(s->since, &y, &m, &d);
    if (settings.language == LANG_EN)
        snprintf(out, n, "At night your house uses %d W more than normal, since %d %s. Is something switched on?", w, d, i18n_month_long(m - 1));
    else
        snprintf(out, n, "Je huis gebruikt 's nachts %d W meer dan normaal, sinds %d %s. Staat er iets aan?", w, d, i18n_month_long(m - 1));
}

void snight_message_clear(void) { notify_clear("energy", "night_use"); }

/* The nights are in: raise the message (1), take it away (-1) or leave it (0). UI thread. */
static int morning(const snight_t * s) {
    nu_nights_t t = snight_nights(s);
    nu_state_t st;
    nu_judge(&t, s->last, &st);
    if (nu_tell(&st, s->last, settings.night_told_day)) {
        char msg[200];
        snight_message(&st, msg, sizeof msg);
        fprintf(stderr, "[night] %s: %d W more than %d W\n", st.alarm == NU_SLOW ? "a lasting rise" : "a rise", st.more, st.normal);
        notify_show("energy", "night_use", msg);
        settings.night_told_day = s->last;
        settings.night_told_w = st.normal;
        settings_save();
        return 1;
    }
    /* back to what it was then: the message can go; the day stays, so it does not come back tomorrow */
    if (settings.night_told_w > 0 && nu_over(&t, s->last, settings.night_told_w)) {
        fprintf(stderr, "[night] back to normal\n");
        snight_message_clear();
        settings.night_told_w = 0;
        settings_save();
        return -1;
    }
    return 0;
}

static snight_t g_check;                /* UI thread */
static void morning_tick(lv_timer_t * t) {
    static int waited = 0, checked = 0; /* checked: the day of the last check */
    (void)t;
    if (waited < 5) { waited++; return; }                           /* the Toon is starting: there is other work */
    if (settings.client_mode || !settings.night_check) return;
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    int today = dd_day(tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
    if (tm.tm_hour < 7 || tm.tm_year < 124 || checked == today) return;
    snight_want(0);
    snight_get(&g_check);
    if (!g_check.done || g_check.failed || g_check.last != today) return;
    checked = today;
    morning(&g_check);
}

void snight_start(void) {
    static lv_timer_t * tm = NULL;
    if (!tm) tm = lv_timer_create(morning_tick, 60000, NULL);
}

#ifdef SIM
int snight_sim_morning(void) {
    snight_get(&g_check);
    return morning(&g_check);
}

void snight_sim(const char * kind) {
    g_sim = kind;
    memset(&D, 0, sizeof D);
    g_done_at = 0;
    g_version++;
    if (!kind || !strcmp(kind, "loading")) return;
    if (!strcmp(kind, "failed")) { D.failed = 1; return; }
    D.done = D.all = 1;
    D.until = 6;
    D.last = dd_day(2026, 12, 29);
    int bat = !strcmp(kind, "battery"), first = dd_day(2024, 10, 9);
    D.still = bat ? 30 : 0;
    for (int i = 0; i < SNI_MAX; i++) {
        int day = D.last - (SNI_MAX - 1) + i, back = D.last - day, y, m, d;
        dd_date(day, &y, &m, &d);
        int w = (y == 2026 ? (m < 5 ? 117 : 97) : 113) + (m == 1 || m == 12 ? 6 : m == 7 ? -9 : 0) + (day * 37 % 11) - 5;
        if (!strcmp(kind, "more") && back < 8) w += 43;
        if (!strcmp(kind, "less") && back < 20) w -= 31;
        if (!strcmp(kind, "lasting")) w += 60 + (back < 24 ? 26 : 0);
        if (day < first || bat || (!strcmp(kind, "new") && back >= 12) || back == 13) w = NU_NONE;
        D.w[i] = (short)w;
    }
    find_oldest(&D);
}
#endif
