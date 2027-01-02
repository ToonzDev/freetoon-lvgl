/* month_note.c - see month_note.h. */
#define _GNU_SOURCE
#include "month_note.h"
#include "month_report.h"
#include "bgjob.h"
#include "i18n.h"
#include "notify.h"
#include "settings.h"
#include "settings_internal.h"
#include "lvgl/lvgl.h"
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define LAST_DAY   7                    /* a Toon that was off on the 1st still tells it in the first week */
#define FROM_HOUR  8
#define MIN_DAYS   10                   /* days with a reading: less is no report to look at */
#define AGAIN_MIN  10                   /* the history gives no answer: again after this many minutes */

void month_note_text(int year, int month, const char * ip, char * out, size_t n) {
    char m[64], j[64] = "";
    const char * host = ip && ip[0] ? ip : "<toon>";
    const char * name = i18n_month_long(month - 1);
    snprintf(m, sizeof m, "http://%s:10081/maand", host);
    if (month == 12) snprintf(j, sizeof j, "http://%s:10081/jaar", host);
    if (settings.language == LANG_EN) {
        if (j[0]) snprintf(out, n, "Your monthly report of %s and your yearly report of %d are ready. Tap here for the QR codes, or open %s or %s in a browser.", name, year, m, j);
        else      snprintf(out, n, "Your monthly report of %s is ready. Tap here for the QR code, or open %s in a browser.", name, m);
    } else {
        if (j[0]) snprintf(out, n, "Je maandoverzicht van %s en je jaaroverzicht van %d staan klaar. Tik hier voor de QR-codes, of open %s of %s in een browser.", name, year, m, j);
        else      snprintf(out, n, "Je maandoverzicht van %s staat klaar. Tik hier voor de QR-code, of open %s in een browser.", name, m);
    }
}

int month_note_urls(const char * text, char url[2][80]) {
    int k = 0;
    for (const char * p = text; p && k < 2 && (p = strstr(p, "http://")); ) {
        size_t l = strcspn(p, " ,");
        if (l < sizeof url[0] && !memchr(p, '<', l)) { memcpy(url[k], p, l); url[k++][l] = 0; }
        p += l;
    }
    return k;
}

void month_note_clear(void) { notify_clear("energy", "month_report"); }

/* ---- the history is read on a thread of its own; g_mtx ---- */
static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;
static int g_busy, g_ym, g_days;        /* g_ym: the month (yyyymm) g_days is about, 0 = nothing read */

static void * worker(void * arg) {
    int ym = (int)(intptr_t)arg;
    bg_thread_begin(BG_PRIO_NEWS);
    int days = month_report_days(ym / 100, ym % 100);
    pthread_mutex_lock(&g_mtx);
    g_ym = ym; g_days = days; g_busy = 0;
    pthread_mutex_unlock(&g_mtx);
    return NULL;
}

static void tick(lv_timer_t * t) {
    static int waited = 0, pause = 0;
    (void)t;
    if (waited < 5) { waited++; return; }                           /* the Toon is starting: there is other work */
    if (pause > 0) { pause--; return; }
    if (settings.client_mode || !settings.month_note) return;
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    if (tm.tm_year < 126 || tm.tm_mday > LAST_DAY || tm.tm_hour < FROM_HOUR) return;        /* before 2026: the clock is not set yet */
    int y = tm.tm_mon ? tm.tm_year + 1900 : tm.tm_year + 1899, m = tm.tm_mon ? tm.tm_mon : 12, ym = y * 100 + m;
    if (settings.month_told == ym) return;

    pthread_mutex_lock(&g_mtx);
    int busy = g_busy, have = g_ym == ym, days = g_days;
    if (!busy && !have) g_busy = 1;
    else if (have) g_ym = 0;
    pthread_mutex_unlock(&g_mtx);
    if (have) {
        if (days < 0) { pause = AGAIN_MIN - 1; return; }
        fprintf(stderr, "[month] %d-%02d: %d days in the history%s\n", y, m, days, days < MIN_DAYS ? ", no message" : "");
        if (days >= MIN_DAYS) {
            char ip[40] = "", msg[256];
            ft_lan_ip(ip, sizeof ip);
            if (!ip[0]) { pause = AGAIN_MIN - 1; return; }           /* no network yet: an address it cannot be opened at helps nobody */
            month_note_text(y, m, ip, msg, sizeof msg);
            if (notify_show("energy", "month_report", msg) != 0) { pause = AGAIN_MIN - 1; return; }
        }
        settings.month_told = ym;
        settings_save();
        return;
    }
    if (busy) return;
    pthread_t th;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&at, 256 * 1024);
    if (pthread_create(&th, &at, worker, (void *)(intptr_t)ym) != 0) {
        pthread_mutex_lock(&g_mtx);
        g_busy = 0;
        pthread_mutex_unlock(&g_mtx);
    }
    pthread_attr_destroy(&at);
}

void month_note_start(void) {
    static lv_timer_t * tm = NULL;
    if (!tm) tm = lv_timer_create(tick, 60000, NULL);
}
