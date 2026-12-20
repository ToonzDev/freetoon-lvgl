/*
 * calendar.c — upcoming-events agenda from Home Assistant (REST) and/or an
 * iCal (.ics) URL. Both sources are parsed into a common event list, merged,
 * de-duplicated, sorted by date+time, and trimmed to the next CAL_MAX events.
 *
 * Parsing is deliberately brittle/jq-free (string scanning), matching the rest
 * of the codebase — calendar payloads are regular enough.
 *
 * Times are normalised to the Toon's LOCAL wall-clock: a UTC value (trailing
 * 'Z', or an explicit +HH:MM/-HH:MM offset on the HA side) is converted to
 * local time before display. iCal recurrence is expanded: RRULE
 * (FREQ/INTERVAL/COUNT/UNTIL/BYDAY/BYMONTHDAY/BYMONTH/BYSETPOS) occurrences in
 * the next CAL_HORIZON_DAYS (~3 months) are generated, EXDATEs are removed, and a RECURRENCE-ID
 * override (a moved single occurrence) replaces its original slot.
 */
#define _GNU_SOURCE
#include "calendar.h"
#include "bgjob.h"
#include "fetchcache.h"
#include "strutil.h"
#include "settings.h"
#include "anim_overlay.h"
#include "http.h"
#include "homeassistant.h"
#include "notify.h"
#include "i18n.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>

calendar_state_t calendar_state = {0};

/* Thread model for calendar_state:
 *  - It is WRITTEN only on the LVGL/UI thread, in calendar_apply_pending()
 *    (called from ui_idle_tick), under cal_mtx.
 *  - UI-thread readers (home, dim, calendar screen) need no lock: they run on
 *    the writer's thread.
 *  - Readers on other threads (notifications here, the PWA server) hold
 *    cal_mtx via calendar_lock()/calendar_unlock().
 *  - Producers on other threads (the iCal/HA poller, client_link) hand new
 *    data over with calendar_publish().
 * Before, the poller copied straight into calendar_state while the UI ran
 * lv_label_set_text() on the same strings (torn/garbled text). */
static pthread_mutex_t cal_mtx = PTHREAD_MUTEX_INITIALIZER;
static calendar_event_t cal_pending_ev[CAL_MAX];
static int              cal_pending_n = 0;
static int              cal_pending_connected = 0;
static int              cal_pending = 0;   /* 0 none, 1 replace, 2 disconnected-if-empty */

void calendar_lock(void)   { pthread_mutex_lock(&cal_mtx); }
void calendar_unlock(void) { pthread_mutex_unlock(&cal_mtx); }

void calendar_publish(const calendar_event_t * ev, int n, int connected) {
    if (n < 0) n = 0;
    if (n > CAL_MAX) n = CAL_MAX;
    pthread_mutex_lock(&cal_mtx);
    if (ev && n) memcpy(cal_pending_ev, ev, (size_t)n * sizeof ev[0]);
    cal_pending_n = (ev ? n : 0);
    cal_pending_connected = connected;
    __atomic_store_n(&cal_pending, 1, __ATOMIC_RELAXED);
    pthread_mutex_unlock(&cal_mtx);
}

/* Fetch failed: keep the old events, but report "not connected" if there
 * are none (same rule as before). */
static void calendar_publish_failed(void) {
    pthread_mutex_lock(&cal_mtx);
    if (!cal_pending) __atomic_store_n(&cal_pending, 2, __ATOMIC_RELAXED);
    pthread_mutex_unlock(&cal_mtx);
}

void calendar_apply_pending(void) {
    /* Cheap lock-free peek every UI tick; the real check is under the lock. */
    if (!__atomic_load_n(&cal_pending, __ATOMIC_RELAXED)) return;
    pthread_mutex_lock(&cal_mtx);
    if (cal_pending == 1) {
        memcpy(calendar_state.ev, cal_pending_ev, (size_t)cal_pending_n * sizeof cal_pending_ev[0]);
        calendar_state.count = cal_pending_n;
        calendar_state.connected = cal_pending_connected;
    } else if (cal_pending == 2) {
        if (calendar_state.count == 0) calendar_state.connected = 0;
    }
    __atomic_store_n(&cal_pending, 0, __ATOMIC_RELAXED);
    pthread_mutex_unlock(&cal_mtx);
}

#define CAL_SCRATCH (4 * 1024 * 1024)  /* iCal feeds carry full history+recurrence — can be >1 MB */
#define CAL_TMP_MAX 256                 /* parse capacity before trim to CAL_MAX */
#define CAL_HORIZON_DAYS 92             /* how far ahead recurrences are expanded (3 months) */

/* ------------------------------------------------------------------ time math */

/* A wall-clock instant pulled from a feed, plus how to interpret it. */
typedef struct {
    int y, mo, d, h, mi;
    int has_time;       /* 0 = DATE (all-day), 1 = has HH:MM */
    int utc;            /* value carried a 'Z' suffix → it's UTC */
} ics_dt_t;

static int atoin(const char * s, int n) {
    int v = 0;
    for (int i = 0; i < n && isdigit((unsigned char)s[i]); i++) v = v * 10 + (s[i] - '0');
    return v;
}

/* Howard Hinnant's days<->civil (proleptic Gregorian, days since 1970-01-01). */
static long days_from_civil(int y, int m, int d) {
    y -= m <= 2;
    long era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097L + (long)doe - 719468;
}
static void civil_from_days(long z, int * y, int * m, int * d) {
    z += 719468;
    long era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int yy = (int)yoe + (int)era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    unsigned dd = doy - (153 * mp + 2) / 5 + 1;
    unsigned mm = mp + (mp < 10 ? 3 : -9);
    *y = yy + (mm <= 2);
    *m = (int)mm;
    *d = (int)dd;
}
/* 0=Sunday .. 6=Saturday */
static int weekday_from_days(long z) { return (int)(((z % 7) + 7 + 4) % 7); }
static int days_in_month(int y, int m) {
    int mm = m + 1, yy = y;
    if (mm > 12) { mm = 1; yy++; }
    return (int)(days_from_civil(yy, mm, 1) - days_from_civil(y, m, 1));
}

/* Parse "YYYYMMDD" or "YYYYMMDDThhmmss[Z]" (leading junk skipped). */
static int ics_parse_dt(const char * v, const char * end, ics_dt_t * o) {
    while (v < end && *v == ' ') v++;
    char buf[20]; int k = 0, started = 0;
    for (const char * r = v; r < end && *r != '\r' && *r != '\n' && *r != ',' && k < 19; r++) {
        if (isdigit((unsigned char)*r) || *r == 'T' || *r == 'Z') { buf[k++] = *r; started = 1; }
        else if (started) break;
    }
    buf[k] = 0;
    if (k < 8 || !isdigit((unsigned char)buf[0])) return -1;
    memset(o, 0, sizeof *o);
    o->y = atoin(buf, 4); o->mo = atoin(buf + 4, 2); o->d = atoin(buf + 6, 2);
    if (k >= 13 && buf[8] == 'T') {
        o->has_time = 1; o->h = atoin(buf + 9, 2); o->mi = atoin(buf + 11, 2);
        if (strchr(buf, 'Z')) o->utc = 1;
    }
    return 0;
}

/* UTC → local. timegm() builds the UTC instant; localtime_r() re-expresses it
 * in the Toon's timezone (so 04:00Z becomes 06:00 in CEST). No-op for all-day
 * dates and for values that were already local. */
static void ics_dt_to_local(ics_dt_t * d) {
    if (!d->utc || !d->has_time) return;
    struct tm tm; memset(&tm, 0, sizeof tm);
    tm.tm_year = d->y - 1900; tm.tm_mon = d->mo - 1; tm.tm_mday = d->d;
    tm.tm_hour = d->h; tm.tm_min = d->mi;
    time_t t = timegm(&tm);
    struct tm lo; localtime_r(&t, &lo);
    d->y = lo.tm_year + 1900; d->mo = lo.tm_mon + 1; d->d = lo.tm_mday;
    d->h = lo.tm_hour; d->mi = lo.tm_min; d->utc = 0;
}

/* ------------------------------------------------------------------ RRULE */

typedef struct {
    int freq;                       /* 0 none, 1 DAILY, 2 WEEKLY, 3 MONTHLY, 4 YEARLY */
    int interval;
    int count;                      /* 0 = unset */
    int has_until; ics_dt_t until;
    int byday_n;  int byday_ord[16]; int byday_wd[16];   /* ord 0 = no ordinal */
    int bymonthday_n; int bymonthday[16];                /* may be negative */
    int bymonth_n;    int bymonth[16];
    int bysetpos_n;   int bysetpos[8];
} rrule_t;

/* SU,MO,TU,WE,TH,FR,SA → 0..6 (Sun-based, matches weekday_from_days). */
static int wd_from_ics(const char * s) {
    static const char * nm[7] = { "SU", "MO", "TU", "WE", "TH", "FR", "SA" };
    for (int i = 0; i < 7; i++) if (!strncmp(s, nm[i], 2)) return i;
    return -1;
}
static void parse_int_list(char * val, int * arr, int * n, int cap) {
    char * p = val, * c;
    while (*p && *n < cap) {
        c = p; while (*c && *c != ',') c++;
        char save = *c; *c = 0;
        arr[(*n)++] = atoi(p);
        if (save) p = c + 1; else break;
    }
}
static void parse_rrule(const char * v, const char * end, rrule_t * o) {
    memset(o, 0, sizeof *o); o->interval = 1;
    char line[256]; int k = 0;
    while (v < end && *v != '\r' && *v != '\n' && k < 255) line[k++] = *v++;
    line[k] = 0;
    for (char * tok = strtok(line, ";"); tok; tok = strtok(NULL, ";")) {
        char * eq = strchr(tok, '='); if (!eq) continue;
        *eq = 0; char * key = tok, * val = eq + 1;
        if      (!strcmp(key, "FREQ")) {
            if      (!strcmp(val, "DAILY"))   o->freq = 1;
            else if (!strcmp(val, "WEEKLY"))  o->freq = 2;
            else if (!strcmp(val, "MONTHLY")) o->freq = 3;
            else if (!strcmp(val, "YEARLY"))  o->freq = 4;
        }
        else if (!strcmp(key, "INTERVAL")) { o->interval = atoi(val); if (o->interval < 1) o->interval = 1; }
        else if (!strcmp(key, "COUNT"))    { o->count = atoi(val); }
        else if (!strcmp(key, "UNTIL"))    { if (ics_parse_dt(val, val + strlen(val), &o->until) == 0) o->has_until = 1; }  /* reference frame */
        else if (!strcmp(key, "BYDAY")) {
            char * p = val, * c;
            while (*p && o->byday_n < 16) {
                c = p; while (*c && *c != ',') c++;
                char save = *c; *c = 0;
                int sign = 1, ord = 0; char * q = p;
                if (*q == '+') q++; else if (*q == '-') { sign = -1; q++; }
                while (isdigit((unsigned char)*q)) { ord = ord * 10 + (*q - '0'); q++; }
                int wd = wd_from_ics(q);
                if (wd >= 0) { o->byday_ord[o->byday_n] = sign * ord; o->byday_wd[o->byday_n] = wd; o->byday_n++; }
                if (save) p = c + 1; else break;
            }
        }
        else if (!strcmp(key, "BYMONTHDAY")) parse_int_list(val, o->bymonthday, &o->bymonthday_n, 16);
        else if (!strcmp(key, "BYMONTH"))    parse_int_list(val, o->bymonth,    &o->bymonth_n,    16);
        else if (!strcmp(key, "BYSETPOS"))   parse_int_list(val, o->bysetpos,   &o->bysetpos_n,   8);
    }
}

static int wd_in(const rrule_t * rr, int wd) {
    for (int i = 0; i < rr->byday_n; i++) if (rr->byday_wd[i] == wd) return 1;
    return 0;
}
static void sortl(long * a, int n) {
    for (int i = 1; i < n; i++) { long v = a[i]; int j = i - 1;
        while (j >= 0 && a[j] > v) { a[j + 1] = a[j]; j--; } a[j + 1] = v; }
}
static void apply_setpos(long * cand, int * cn, const rrule_t * rr) {
    if (!rr->bysetpos_n) return;
    long out[64]; int on = 0;
    for (int i = 0; i < rr->bysetpos_n; i++) {
        int p = rr->bysetpos[i];
        int idx = p > 0 ? p - 1 : *cn + p;       /* negatives count from the end */
        if (idx >= 0 && idx < *cn && on < 64) out[on++] = cand[idx];
    }
    sortl(out, on);
    for (int i = 0; i < on; i++) cand[i] = out[i];
    *cn = on;
}
/* Candidate day-numbers within one (yy,mm), before BYSETPOS. */
static int month_cands(const rrule_t * rr, int yy, int mm, const ics_dt_t * ds, long * cand) {
    int cn = 0, dim = days_in_month(yy, mm);
    if (rr->bymonthday_n) {
        for (int i = 0; i < rr->bymonthday_n; i++) {
            int d = rr->bymonthday[i]; if (d < 0) d = dim + d + 1;
            if (d >= 1 && d <= dim) cand[cn++] = days_from_civil(yy, mm, d);
        }
    } else if (rr->byday_n) {
        long first = days_from_civil(yy, mm, 1); int fw = weekday_from_days(first);
        for (int i = 0; i < rr->byday_n; i++) {
            int wd = rr->byday_wd[i], ord = rr->byday_ord[i];
            int firstdom = 1 + ((wd - fw) + 7) % 7;
            int occ[6], oc = 0;
            for (int dd = firstdom; dd <= dim; dd += 7) occ[oc++] = dd;
            if (ord == 0)              for (int j = 0; j < oc; j++) cand[cn++] = days_from_civil(yy, mm, occ[j]);
            else if (ord > 0 && ord <= oc)        cand[cn++] = days_from_civil(yy, mm, occ[ord - 1]);
            else if (ord < 0 && -ord <= oc)       cand[cn++] = days_from_civil(yy, mm, occ[oc + ord]);
        }
    } else {
        if (ds->d >= 1 && ds->d <= dim) cand[cn++] = days_from_civil(yy, mm, ds->d);
    }
    return cn;
}

/* ------------------------------------------------------------------ events */

/* time field for compare: empty (all-day) sorts to start of day. */
static const char * cmp_time(const char * t) { return t[0] ? t : "00:00"; }

static int ev_cmp(const void * a, const void * b) {
    const calendar_event_t * x = a, * y = b;
    int d = strcmp(x->date, y->date);
    if (d) return d;
    return strcmp(cmp_time(x->time), cmp_time(y->time));
}

/* Current local HH:MM (named to avoid shadowing the `time` parameter below). */
static void cal_now_hhmm(char * out, size_t n) {
    time_t t = time(NULL); struct tm lt; localtime_r(&t, &lt);
    strftime(out, n, "%H:%M", &lt);
}

/* The calendar being parsed (refresh thread only): stamped on each event. */
static int g_cur_feed = 0;

/* Append one event to tmp[] if it has not ended yet and is not a duplicate.
 * end_date ("YYYY-MM-DD", local; NULL or "" when unknown) is only used for an
 * event that ends on a later date than it starts: all-day events (DTEND is
 * exclusive, so a one-day event on the 5th ends on the 6th) and timed events
 * running past midnight or over several days. */
static void add_event(calendar_event_t * tmp, int * n, const char * today,
                      const char * date, const char * time, const char * end_date,
                      const char * end_time, const char * summary) {
    if (!date[0] || !summary[0]) return;
    if (end_date && end_date[0] && strcmp(end_date, date) > 0) {
        /* Ends on a later date: keep it until it has ended, also on the days
         * after its first day. */
        int allday = !time[0];
        int c = strcmp(end_date, today);
        if (c < 0 || (allday && c == 0)) return;     /* ended on an earlier day / at midnight */
        if (!allday && c == 0) {                     /* timed, ends today: ended yet? */
            char now[6]; cal_now_hhmm(now, sizeof now);
            if (!end_time || !end_time[0] || strcmp(end_time, now) <= 0) return;
        }
        if (strcmp(date, today) < 0) {
            /* Started on an earlier day and still running: list it under
             * today as an all-day item; keep the end time when it ends today
             * (clock_studio hides it once that has passed). */
            end_time = (!allday && c == 0) ? end_time : "";
            date = today;
            time = "";
        } else if (end_time && end_time[0] && strcmp(end_time, time) >= 0) {
            /* First day: an end time on a later date that is not "before"
             * the start would read as today's end time; drop it. An end
             * before the start already reads as "past midnight". */
            end_time = "";
        }
    } else {
        if (strcmp(date, today) < 0) return;            /* past day */
        if (time[0] && !strcmp(date, today)) {          /* timed event that already started earlier today */
            char now[6]; cal_now_hhmm(now, sizeof now);
            /* Keep it while it is still running: its end is later than now, or
             * the end is "before" the start because it runs past midnight. */
            int running = end_time && end_time[0] &&
                          (strcmp(end_time, now) > 0 || strcmp(end_time, time) < 0);
            if (strcmp(time, now) < 0 && !running) return;
        }
    }
    for (int i = 0; i < *n; i++)                     /* dedup (HA + iCal overlap) */
        if (!strcmp(tmp[i].date, date) && !strcmp(tmp[i].time, time) &&
            !strcmp(tmp[i].summary, summary)) return;
    if (*n >= CAL_TMP_MAX) return;
    calendar_event_t * e = &tmp[*n];
    snprintf(e->date, sizeof e->date, "%s", date);
    snprintf(e->time, sizeof e->time, "%s", time);
    snprintf(e->end_time, sizeof e->end_time, "%s", end_time ? end_time : "");
    snprintf(e->summary, sizeof e->summary, "%s", summary);
    e->feed = (unsigned char)g_cur_feed;
    (*n)++;
}

/* ---- which calendar: colours and names ------------------------------------ */
const unsigned int cal_palette[CAL_PALETTE_N] = {
    0x4a90d9,   /* blue   */
    0x2fb37a,   /* green  */
    0xe0a030,   /* amber  */
    0xd9534f,   /* red    */
    0x9b6ad6,   /* purple */
    0x20b2c8,   /* teal   */
    0xe0709a,   /* pink   */
    0x8a9aa8,   /* grey   */
    /* bright (user request): easier to tell apart, picked by hand only;
     * not every one shows well on both the dark and the light theme */
    0x1e6bff,   /* bright blue   */
    0x00d24f,   /* bright green  */
    0xffe100,   /* yellow        */
    0xff1f1f,   /* bright red    */
    0xb000ff,   /* bright purple */
    0x00e1ff,   /* cyan          */
    0xff7a00,   /* orange        */
    0xffffff,   /* white         */
};

static char g_feed_calname[CAL_FEEDS][32];   /* X-WR-CALNAME per feed, under cal_mtx */
static struct {
    int valid, count;
    unsigned int color[CAL_FEEDS];
    char name[CAL_FEEDS][32];
    unsigned char present[CAL_FEEDS];
} g_remote;                                   /* a client's copy of the master's, under cal_mtx */

/* Number of iCal links in the settings (the same tokens the refresh fetches). */
static int ics_feed_count(void) {
    char urls[sizeof settings.calendar_ics_url];
    snprintf(urls, sizeof urls, "%s", settings.calendar_ics_url);
    int k = 0;
    char * save = NULL;
    for (char * u = strtok_r(urls, "\r\n;,", &save); u; u = strtok_r(NULL, "\r\n;,", &save)) {
        while (*u == ' ' || *u == '\t') u++;
        if (!strncmp(u, "webcal://", 9) || !strncmp(u, "http://", 7) || !strncmp(u, "https://", 8)) k++;
    }
    return k < CAL_FEEDS - 1 ? k : CAL_FEEDS - 1;
}

int calendar_feed_exists(int feed) {
    if (feed < 0 || feed >= CAL_FEEDS) return 0;
    if (settings.client_mode && g_remote.valid) return g_remote.present[feed];
    if (feed == 0) return settings.calendar_ha_entity[0] != 0;
    return feed <= ics_feed_count();
}

int calendar_feed_count(void) {
    if (settings.client_mode && g_remote.valid) return g_remote.count;
    return ics_feed_count() + (settings.calendar_ha_entity[0] ? 1 : 0);
}

/* This feed's "<feed>=<RRGGBB>|<name>" entry in settings.calendar_feed_style. */
static int style_lookup(int feed, unsigned int * color, char * name, size_t nn) {
    char key[8];
    snprintf(key, sizeof key, "%d=", feed);
    const char * s = settings.calendar_feed_style;
    while (s && *s) {
        if (!strncmp(s, key, strlen(key))) {
            s += strlen(key);
            char hex[8] = "";
            size_t k = 0;
            while (s[k] && s[k] != '|' && s[k] != ';' && k < 6) { hex[k] = s[k]; k++; }
            hex[k] = 0;
            int have_col = (k == 6);
            if (color && have_col) *color = (unsigned int)strtoul(hex, NULL, 16);
            s += k;
            if (name && nn) {
                name[0] = 0;
                if (*s == '|') {
                    s++;
                    size_t j = 0;
                    while (s[j] && s[j] != ';' && j < nn - 1) { name[j] = s[j]; j++; }
                    name[j] = 0;
                }
            }
            return have_col;
        }
        s = strchr(s, ';');
        if (s) s++;
    }
    return 0;
}

int calendar_feed_color_index(int feed) {
    unsigned int c;
    if (style_lookup(feed, &c, NULL, 0)) {
        for (int i = 0; i < CAL_PALETTE_N; i++) if (cal_palette[i] == c) return i;
        return -1;
    }
    /* automatic: the iCal links in list order, then the HA calendar, each
     * the next palette colour not chosen by hand for another calendar */
    unsigned used = 0;                                     /* calm colours picked by hand */
    for (int f = 0; f < CAL_FEEDS; f++)
        if (style_lookup(f, &c, NULL, 0))
            for (int i = 0; i < CAL_PALETTE_AUTO; i++) if (cal_palette[i] == c) used |= 1u << i;
    if (used == (1u << CAL_PALETTE_AUTO) - 1) used = 0;   /* all taken by hand: just cycle */
    int nics = ics_feed_count(), next = 0;
    for (int k = 0; k <= nics; k++) {
        int f = k < nics ? k + 1 : 0;                     /* 1..n, then HA */
        if (f != feed && style_lookup(f, &c, NULL, 0)) continue;
        int tries = 0;
        while ((used >> next) & 1 && tries++ < CAL_PALETTE_AUTO) next = (next + 1) % CAL_PALETTE_AUTO;
        if (f == feed) return next;
        next = (next + 1) % CAL_PALETTE_AUTO;
    }
    return (feed >= 1 ? feed - 1 : nics) % CAL_PALETTE_AUTO;  /* not set up: as before */
}

unsigned int calendar_feed_color(int feed) {
    if (feed < 0 || feed >= CAL_FEEDS) feed = 0;
    if (settings.client_mode && g_remote.valid) return g_remote.color[feed];
    unsigned int c;
    if (style_lookup(feed, &c, NULL, 0)) return c;
    return cal_palette[calendar_feed_color_index(feed)];
}

void calendar_feed_name(int feed, char * out, size_t n) {
    if (!out || !n) return;
    out[0] = 0;
    if (feed < 0 || feed >= CAL_FEEDS) return;
    pthread_mutex_lock(&cal_mtx);
    if (settings.client_mode && g_remote.valid) {
        snprintf(out, n, "%s", g_remote.name[feed]);
    } else {
        char nm[32] = "";
        style_lookup(feed, NULL, nm, sizeof nm);
        snprintf(out, n, "%s", nm[0] ? nm : g_feed_calname[feed]);
    }
    pthread_mutex_unlock(&cal_mtx);
}

/* All entries of settings.calendar_feed_style: colour as "rrggbb" ("" = Automatisch, "000000" = Geen) and name. */
static void style_load(char col[CAL_FEEDS][8], char nm[CAL_FEEDS][32]) {
    memset(col, 0, (size_t)CAL_FEEDS * 8);
    memset(nm, 0, (size_t)CAL_FEEDS * 32);
    for (int f = 0; f < CAL_FEEDS; f++) {
        unsigned int c;
        if (style_lookup(f, &c, nm[f], 32)) snprintf(col[f], 8, "%06x", c);
    }
}

/* Write them back; a calendar with neither a colour nor a name has no entry. */
static void style_store(char col[CAL_FEEDS][8], char nm[CAL_FEEDS][32]) {
    char out[sizeof settings.calendar_feed_style] = "";
    size_t sp = 0;
    for (int f = 0; f < CAL_FEEDS; f++) {
        if (!col[f][0] && !nm[f][0]) continue;
        int r = snprintf(out + sp, sizeof out - sp, "%s%d=%s|%s", sp ? ";" : "", f, col[f], nm[f]);
        if (r > 0 && (size_t)r < sizeof out - sp) sp += (size_t)r;
    }
    snprintf(settings.calendar_feed_style, sizeof settings.calendar_feed_style, "%s", out);
}

/* Set one calendar's colour in settings.calendar_feed_style (palette index,
 * -1 = automatic, CAL_COLOR_NONE = no bar), keeping its name and the other
 * calendars' entries. The caller saves the settings. */
void calendar_set_feed_color(int feed, int pal) {
    if (feed < 0 || feed >= CAL_FEEDS) return;
    char col[CAL_FEEDS][8], nm[CAL_FEEDS][32];
    style_load(col, nm);
    if (pal >= 0 && pal < CAL_PALETTE_N) snprintf(col[feed], sizeof col[feed], "%06x", cal_palette[pal]);
    else if (pal == CAL_COLOR_NONE)      snprintf(col[feed], sizeof col[feed], "000000");
    else col[feed][0] = 0;
    style_store(col, nm);
}

/* 1 = this calendar has no bar ("Geen"): its colour is stored as 000000, which no palette colour is. */
int calendar_feed_none(int feed) {
    unsigned int c;
    if (feed < 0 || feed >= CAL_FEEDS) return 0;
    if (settings.client_mode && g_remote.valid) return g_remote.color[feed] == 0;
    return style_lookup(feed, &c, NULL, 0) && c == 0;
}

/* The name of one calendar ("" = the feed's own X-WR-CALNAME). The caller saves the settings. */
void calendar_set_feed_name(int feed, const char * name) {
    if (feed < 0 || feed >= CAL_FEEDS) return;
    char col[CAL_FEEDS][8], nm[CAL_FEEDS][32];
    style_load(col, nm);
    size_t j = 0;
    for (const char * p = name ? name : ""; *p && j < 24; p++)      /* the same limit as the web page */
        nm[feed][j++] = (*p == ';' || *p == '|' || *p == '=' || *p == '\n' || *p == '\r') ? ' ' : *p;
    nm[feed][j] = 0;
    while (j > 0 && nm[feed][j - 1] == ' ') nm[feed][--j] = 0;
    style_store(col, nm);
}

/* ---- the iCal links: settings.calendar_ics_url, one calendar each (feed = position + 1) ---- */

/* The valid links, in order (the same tokens as ics_feed_count() and the refresh), at most CAL_FEEDS - 1. */
static int ics_list(char out[][320]) {
    char urls[sizeof settings.calendar_ics_url];
    snprintf(urls, sizeof urls, "%s", settings.calendar_ics_url);
    int k = 0;
    char * save = NULL;
    for (char * u = strtok_r(urls, "\r\n;,", &save); u && k < CAL_FEEDS - 1; u = strtok_r(NULL, "\r\n;,", &save)) {
        while (*u == ' ' || *u == '\t') u++;
        if (strncmp(u, "webcal://", 9) && strncmp(u, "http://", 7) && strncmp(u, "https://", 8)) continue;
        size_t n = strlen(u);
        while (n > 0 && (u[n - 1] == ' ' || u[n - 1] == '\t')) n--;
        if (n >= 320) n = 319;
        memcpy(out[k], u, n);
        out[k][n] = 0;
        k++;
    }
    return k;
}

static void ics_store(char list[][320], int n) {
    settings.calendar_ics_url[0] = 0;
    size_t sp = 0;
    for (int i = 0; i < n; i++) {
        int r = snprintf(settings.calendar_ics_url + sp, sizeof settings.calendar_ics_url - sp, "%s%s", i ? "\n" : "", list[i]);
        if (r > 0 && (size_t)r < sizeof settings.calendar_ics_url - sp) sp += (size_t)r; else break;
    }
}

int calendar_ics_count(void) { return ics_feed_count(); }

int calendar_ics_get(int feed, char * out, size_t n) {
    if (out && n) out[0] = 0;
    if (feed < 1 || feed >= CAL_FEEDS || !out || !n) return -1;
    char list[CAL_FEEDS][320];
    int k = ics_list(list);
    if (feed > k) return -1;
    snprintf(out, n, "%s", list[feed - 1]);
    return 0;
}

int calendar_ics_normalize(const char * in, char * out, size_t n) {
    if (!out || !n) return CAL_ICS_BAD;
    out[0] = 0;
    if (!in) return CAL_ICS_EMPTY;
    while (*in == ' ' || *in == '\t' || *in == '\r' || *in == '\n') in++;
    size_t len = strlen(in);
    while (len > 0 && (in[len - 1] == ' ' || in[len - 1] == '\t' || in[len - 1] == '\r' || in[len - 1] == '\n')) len--;
    if (!len) return CAL_ICS_EMPTY;
    char u[300];
    if (len >= sizeof u) return CAL_ICS_BAD;   /* cut off, it would be stored as a broken link */
    memcpy(u, in, len);
    u[len] = 0;
    if (strchr(u, ' ') || strchr(u, ';') || strchr(u, ',')) return CAL_ICS_BAD;   /* the refresh splits on these */
    if (!strncmp(u, "webcal://", 9)) snprintf(out, n, "https://%s", u + 9);
    else if (!strncmp(u, "http://", 7) || !strncmp(u, "https://", 8)) snprintf(out, n, "%s", u);
    else if (strchr(u, '.')) snprintf(out, n, "https://%s", u);
    else return CAL_ICS_BAD;
    return CAL_ICS_OK;
}

int calendar_ics_add(const char * url) {
    char u[320];
    int r = calendar_ics_normalize(url, u, sizeof u);
    if (r != CAL_ICS_OK) return r;
    char list[CAL_FEEDS][320];
    int k = ics_list(list);
    for (int i = 0; i < k; i++) if (!strcmp(list[i], u)) return CAL_ICS_DUP;
    if (k >= CAL_FEEDS - 1) return CAL_ICS_FULL;
    snprintf(list[k], sizeof list[k], "%s", u);
    ics_store(list, k + 1);
    return k + 1;
}

int calendar_ics_set(int feed, const char * url) {
    char u[320];
    int r = calendar_ics_normalize(url, u, sizeof u);
    if (r != CAL_ICS_OK) return r;
    char list[CAL_FEEDS][320];
    int k = ics_list(list);
    if (feed < 1 || feed > k) return CAL_ICS_BAD;
    for (int i = 0; i < k; i++) if (i != feed - 1 && !strcmp(list[i], u)) return CAL_ICS_DUP;
    snprintf(list[feed - 1], sizeof list[feed - 1], "%s", u);
    ics_store(list, k);
    return CAL_ICS_OK;
}

/* Remove link `feed`; the calendars behind it move one place up, with their colour and name. */
int calendar_ics_remove(int feed) {
    char list[CAL_FEEDS][320];
    int k = ics_list(list);
    if (feed < 1 || feed > k) return -1;
    for (int i = feed - 1; i + 1 < k; i++) snprintf(list[i], sizeof list[i], "%s", list[i + 1]);
    ics_store(list, k - 1);
    char col[CAL_FEEDS][8], nm[CAL_FEEDS][32];
    style_load(col, nm);
    for (int f = feed; f + 1 < CAL_FEEDS; f++) {
        memcpy(col[f], col[f + 1], sizeof col[f]);
        memcpy(nm[f], nm[f + 1], sizeof nm[f]);
    }
    col[CAL_FEEDS - 1][0] = 0;
    nm[CAL_FEEDS - 1][0] = 0;
    style_store(col, nm);
    return 0;
}

int calendar_colors_on(void) {
    return settings.calendar_colors && calendar_feed_count() > 1;
}

int calendar_configured(void) {
    int own = settings.calendar_enabled && (settings.calendar_ha_entity[0] || settings.calendar_ics_url[0]);
    if (own) return 1;
    /* a client without its own agenda shows the master's */
    return settings.client_mode && (calendar_state.connected || calendar_state.count > 0 || g_remote.valid);
}

void calendar_set_remote_feeds(int count, const int * feed, const unsigned int * color,
                               const char names[][32]) {
    pthread_mutex_lock(&cal_mtx);
    memset(&g_remote, 0, sizeof g_remote);
    for (int i = 0; i < count; i++) {
        int f = feed[i];
        if (f < 0 || f >= CAL_FEEDS) continue;
        g_remote.present[f] = 1;
        g_remote.color[f] = color[i];
        snprintf(g_remote.name[f], sizeof g_remote.name[f], "%s", names[i]);
        g_remote.count++;
    }
    g_remote.valid = 1;
    pthread_mutex_unlock(&cal_mtx);
}

/* X-WR-CALNAME of a fetched feed, for its default name (accents folded to
 * what the font has, as for event titles). */
static void copy_text(const char * src, char * out, size_t osz);
static void note_calname(int feed, const char * ics) {
    if (feed < 0 || feed >= CAL_FEEDS) return;
    char nm[32] = "";
    const char * p = strstr(ics, "X-WR-CALNAME:");
    if (p) copy_text(p + 13, nm, sizeof nm);
    pthread_mutex_lock(&cal_mtx);
    snprintf(g_feed_calname[feed], sizeof g_feed_calname[feed], "%s", nm);
    pthread_mutex_unlock(&cal_mtx);
}

/* UTF-8 C3-xx (Latin-1 supplement) trail byte → base ASCII letter, or 0.
 * LVGL's built-in Montserrat fonts only include ASCII 0x20-0x7E (+ ° and •),
 * so unmapped Latin-1 glyphs would otherwise render as empty missing-glyph boxes. */
static char cal_latin1_to_ascii(unsigned char n) {
    if (n >= 0xA0 && n <= 0xA5) return 'a';
    if (n == 0xA7) return 'c';
    if (n >= 0xA8 && n <= 0xAB) return 'e';
    if (n >= 0xAC && n <= 0xAF) return 'i';
    if (n == 0xB0) return 'd';
    if (n == 0xB1) return 'n';
    if ((n >= 0xB2 && n <= 0xB6) || n == 0xB8) return 'o';
    if (n >= 0xB9 && n <= 0xBC) return 'u';
    if (n == 0xBD || n == 0xBF) return 'y';
    if (n >= 0x80 && n <= 0x85) return 'A';
    if (n == 0x87) return 'C';
    if (n >= 0x88 && n <= 0x8B) return 'E';
    if (n >= 0x8C && n <= 0x8F) return 'I';
    if (n == 0x90) return 'D';
    if (n == 0x91) return 'N';
    if ((n >= 0x92 && n <= 0x96) || n == 0x98) return 'O';
    if (n >= 0x99 && n <= 0x9C) return 'U';
    if (n == 0x9D) return 'Y';
    return 0;
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Copy a JSON/ICS string value, unescaping common ICS/JSON escapes and folding
 * accented UTF-8 characters into ASCII glyphs supported by the LVGL font. */
static void copy_text(const char * src, char * out, size_t osz) {
    size_t n = 0;
    while (*src && *src != '"' && *src != '\r' && *src != '\n' && n + 1 < osz) {
        unsigned char c = (unsigned char)*src;
        if (c == '\\' && src[1]) {
            src++;
            if (*src == 'n' || *src == 'N') {
                out[n++] = ' ';
                src++;
            } else if (*src == 'u' &&
                       hex_val(src[1]) >= 0 && hex_val(src[2]) >= 0 &&
                       hex_val(src[3]) >= 0 && hex_val(src[4]) >= 0) {
                unsigned int cp = (unsigned int)((hex_val(src[1]) << 12) |
                                                 (hex_val(src[2]) << 8)  |
                                                 (hex_val(src[3]) << 4)  |
                                                  hex_val(src[4]));
                src += 5;
                if (cp >= 0x20 && cp < 0x7F) {
                    out[n++] = (char)cp;
                } else if (cp >= 0xC0 && cp <= 0xFF) {
                    char a = cal_latin1_to_ascii((unsigned char)(cp - 0x40));
                    if (a) out[n++] = a;
                } else if (cp == 0x2018 || cp == 0x2019) {
                    out[n++] = '\'';
                } else if (cp == 0x201C || cp == 0x201D) {
                    out[n++] = '"';
                } else if (cp == 0x2013 || cp == 0x2014) {
                    out[n++] = '-';
                }
            } else {
                out[n++] = *src++;
            }
        } else if (c >= 0xC0) {
            char a = 0;
            if (c == 0xC3 && src[1]) {
                a = cal_latin1_to_ascii((unsigned char)src[1]);
            } else if (c == 0xC2 && (unsigned char)src[1] == 0xA0) {
                a = ' ';
            } else if (c == 0xE2 && (unsigned char)src[1] == 0x80 && src[2]) {
                unsigned char t = (unsigned char)src[2];
                if (t == 0x98 || t == 0x99) a = '\'';      /* ' ' */
                else if (t == 0x9C || t == 0x9D) a = '"';  /* " " */
                else if (t == 0x93 || t == 0x94) a = '-';  /* – — */
                else if (t == 0xA6) a = '.';               /* … */
            }
            if (a) out[n++] = a;
            src++;
            while (((unsigned char)*src & 0xC0) == 0x80) src++;
        } else {
            out[n++] = *src++;
        }
    }
    out[n] = 0;
}

/* ---- Home Assistant: array of {"start":{"dateTime"|"date":..},"end":...,"summary":..} */
static void parse_ha(const char * body, calendar_event_t * tmp, int * n, const char * today) {
    const char * p = body;
    const char * s;
    while ((s = strstr(p, "\"start\"")) != NULL) {
        const char * next = strstr(s + 7, "\"start\"");
        const char * wend = next ? next : s + strlen(s);

        char date[12] = "", tm[8] = "", end_tm[8] = "", end_date[12] = "";
        const char * dt = strstr(s, "\"dateTime\"");
        if (dt && dt < wend) {
            const char * c = strchr(dt, ':');
            if (c) { c++; while (*c == ' ' || *c == '"') c++;
                if (strlen(c) >= 16 && c[4] == '-' && c[10] == 'T') {
                    /* Parse wall-clock fields, then apply any zone (Z / ±HH:MM). */
                    ics_dt_t d; memset(&d, 0, sizeof d);
                    d.y = atoin(c, 4); d.mo = atoin(c + 5, 2); d.d = atoin(c + 8, 2);
                    d.h = atoin(c + 11, 2); d.mi = atoin(c + 14, 2); d.has_time = 1;
                    const char * z = c + 16;                 /* past HH:MM[:SS] region */
                    while (*z && *z != 'Z' && *z != '+' && *z != '-' &&
                           *z != '"' && *z != '\r' && *z != '\n') z++;
                    if (*z == 'Z') { d.utc = 1; ics_dt_to_local(&d); }
                    else if (*z == '+' || *z == '-') {
                        int sgn = (*z == '-') ? -1 : 1;
                        int oh = atoin(z + 1, 2), om = atoin(z + 4, 2);
                        /* shift wall-clock by -offset to get UTC, then to local */
                        struct tm tm0; memset(&tm0, 0, sizeof tm0);
                        tm0.tm_year = d.y - 1900; tm0.tm_mon = d.mo - 1; tm0.tm_mday = d.d;
                        tm0.tm_hour = d.h; tm0.tm_min = d.mi - sgn * (oh * 60 + om);
                        time_t t = timegm(&tm0); struct tm lo; localtime_r(&t, &lo);
                        d.y = lo.tm_year + 1900; d.mo = lo.tm_mon + 1; d.d = lo.tm_mday;
                        d.h = lo.tm_hour; d.mi = lo.tm_min;
                    }
                    snprintf(date, sizeof date, "%04d-%02d-%02d", d.y, d.mo, d.d);
                    snprintf(tm, sizeof tm, "%02d:%02d", d.h, d.mi);
                } }
        } else {
            const char * d = strstr(s, "\"date\"");
            if (d && d < wend) {
                const char * c = strchr(d, ':');
                if (c) { c++; while (*c == ' ' || *c == '"') c++;
                    if (strlen(c) >= 10 && c[4] == '-') snprintf(date, sizeof date, "%.10s", c); }
            }
        }
        /* Parse end time if available */
        const char * ed = strstr(s, "\"end\"");
        if (ed && ed < wend) {
            const char * dt_e = strstr(ed, "\"dateTime\"");
            if (dt_e && dt_e < wend) {
                const char * c = strchr(dt_e, ':');
                if (c) { c++; while (*c == ' ' || *c == '"') c++;
                    if (strlen(c) >= 16 && c[4] == '-' && c[10] == 'T') {
                        ics_dt_t de; memset(&de, 0, sizeof de);
                        de.y = atoin(c, 4); de.mo = atoin(c + 5, 2); de.d = atoin(c + 8, 2);
                        de.h = atoin(c + 11, 2); de.mi = atoin(c + 14, 2); de.has_time = 1;
                        const char * z = c + 16;
                        while (*z && *z != 'Z' && *z != '+' && *z != '-' &&
                               *z != '"' && *z != '\r' && *z != '\n') z++;
                        if (*z == 'Z') { de.utc = 1; ics_dt_to_local(&de); }
                        else if (*z == '+' || *z == '-') {
                            int sgn = (*z == '-') ? -1 : 1;
                            int oh = atoin(z + 1, 2), om = atoin(z + 4, 2);
                            struct tm tm0; memset(&tm0, 0, sizeof tm0);
                            tm0.tm_year = de.y - 1900; tm0.tm_mon = de.mo - 1; tm0.tm_mday = de.d;
                            tm0.tm_hour = de.h; tm0.tm_min = de.mi - sgn * (oh * 60 + om);
                            time_t t = timegm(&tm0); struct tm lo; localtime_r(&t, &lo);
                            de.y = lo.tm_year + 1900; de.mo = lo.tm_mon + 1; de.d = lo.tm_mday;
                            de.h = lo.tm_hour; de.mi = lo.tm_min;
                        }
                        snprintf(end_tm, sizeof end_tm, "%02d:%02d", de.h, de.mi);
                        str_printf(end_date, sizeof end_date, "%04d-%02d-%02d", de.y, de.mo, de.d);
                    } }
            } else {
                /* all-day: "end":{"date":"YYYY-MM-DD"} (exclusive) */
                const char * d_e = strstr(ed, "\"date\"");
                if (d_e && d_e < wend) {
                    const char * c = strchr(d_e, ':');
                    if (c) { c++; while (*c == ' ' || *c == '"') c++;
                        if (strlen(c) >= 10 && c[4] == '-') snprintf(end_date, sizeof end_date, "%.10s", c); }
                }
            }
        }
        char summary[80] = "";
        const char * sm = strstr(s, "\"summary\"");
        if (sm && sm < wend) {
            const char * c = strchr(sm, ':');
            if (c) { c++; while (*c == ' ') c++; if (*c == '"') c++; copy_text(c, summary, sizeof summary); }
        }
        add_event(tmp, n, today, date, tm, end_date, end_tm, summary);
        p = wend;
    }
}

/* ---- iCal: one parsed VEVENT */
typedef struct {
    ics_dt_t ds;   int has_ds;
    ics_dt_t de;   int has_de;
    rrule_t  rr;
    char     summary[80];
    char     uid[96];
    ics_dt_t recid; int has_recid;     /* RECURRENCE-ID → this is an override */
    char     ex[64][24]; int exn;      /* EXDATE keys "YYYY-MM-DD HH:MM" */
} vevent_t;

static int line_is(const char * q, const char * le, const char * name) {
    size_t nl = strlen(name);
    return (size_t)(le - q) > nl && !strncmp(q, name, nl) && (q[nl] == ':' || q[nl] == ';');
}

static void gather_event(const char * p, const char * evend, vevent_t * ev) {
    memset(ev, 0, sizeof *ev); ev->rr.interval = 1;
    const char * q = p;
    while (q < evend) {
        const char * eol = q; while (eol < evend && *eol != '\n') eol++;
        const char * le = eol; if (le > q && le[-1] == '\r') le--;        /* logical end */
        const char * val; { const char * c = q; while (c < le && *c != ':') c++; val = (c < le) ? c + 1 : le; }

        /* NOTE: times are kept in their ORIGINAL (reference) frame here — NOT
         * converted to local. Recurrence math, EXDATE matching and
         * RECURRENCE-ID matching all happen in that frame so they line up
         * exactly regardless of DST; conversion to local is done per-occurrence
         * at display time (see occ_local / dt_local_str). */
        if      (line_is(q, le, "DTSTART"))       { if (ics_parse_dt(val, le, &ev->ds) == 0)    ev->has_ds = 1; }
        else if (line_is(q, le, "DTEND"))         { if (ics_parse_dt(val, le, &ev->de) == 0)    ev->has_de = 1; }
        else if (line_is(q, le, "SUMMARY"))       { copy_text(val, ev->summary, sizeof ev->summary); }
        else if (line_is(q, le, "UID"))           { copy_text(val, ev->uid, sizeof ev->uid); }
        else if (line_is(q, le, "RRULE"))         { parse_rrule(val, le, &ev->rr); }
        else if (line_is(q, le, "RECURRENCE-ID")) { if (ics_parse_dt(val, le, &ev->recid) == 0) ev->has_recid = 1; }
        else if (line_is(q, le, "EXDATE")) {
            const char * c = val;
            while (c < le && ev->exn < 64) {
                ics_dt_t e;
                if (ics_parse_dt(c, le, &e) == 0) {
                    char t2[8] = "";
                    if (e.has_time) snprintf(t2, sizeof t2, "%02d:%02d", e.h, e.mi);   /* reference time */
                    snprintf(ev->ex[ev->exn], sizeof ev->ex[ev->exn], "%04d-%02d-%02d %s", e.y, e.mo, e.d, t2);
                    ev->exn++;
                }
                while (c < le && *c != ',') c++;
                if (c < le) c++;
            }
        }
        q = (eol < evend) ? eol + 1 : evend;
    }
}

/* Format a single instant in LOCAL time for display (point events/overrides). */
static void dt_local_str(const ics_dt_t * src, char * date, size_t dz, char * tm, size_t tz) {
    ics_dt_t d = *src; ics_dt_to_local(&d);
    snprintf(date, dz, "%04d-%02d-%02d", d.y, d.mo, d.d);
    if (d.has_time) snprintf(tm, tz, "%02d:%02d", d.h, d.mi); else tm[0] = 0;
}

/* Convert a recurrence occurrence (reference-frame day `dn` + the series'
 * reference time) to a LOCAL display date+time. A UTC-anchored series shifts
 * with DST (10:00Z → 11:00 in winter, 12:00 in summer); a floating/all-day
 * series is shown verbatim. */
static void occ_local(long dn, const ics_dt_t * ds, char * date, size_t dz, char * tm, size_t tz) {
    int y, mo, d; civil_from_days(dn, &y, &mo, &d);
    if (ds->has_time && ds->utc) {
        struct tm t0; memset(&t0, 0, sizeof t0);
        t0.tm_year = y - 1900; t0.tm_mon = mo - 1; t0.tm_mday = d;
        t0.tm_hour = ds->h; t0.tm_min = ds->mi;
        time_t tt = timegm(&t0); struct tm lo; localtime_r(&tt, &lo);
        str_printf(date, dz, "%04d-%02d-%02d", lo.tm_year + 1900, lo.tm_mon + 1, lo.tm_mday);
        snprintf(tm, tz, "%02d:%02d", lo.tm_hour, lo.tm_min);
    } else {
        snprintf(date, dz, "%04d-%02d-%02d", y, mo, d);
        if (ds->has_time) snprintf(tm, tz, "%02d:%02d", ds->h, ds->mi); else tm[0] = 0;
    }
}

/* Record one expanded occurrence (reference-frame day-number `dn`), unless
 * excluded by EXDATE or superseded by a RECURRENCE-ID override for the same
 * UID. Exclusion keys are built in the REFERENCE frame (so they match the raw
 * EXDATE/RECURRENCE-ID values exactly); the event itself is stored in LOCAL
 * time. `horizon` bounds the window after the tz shift. */
static void rec_occ(long dn, const vevent_t * ev, calendar_event_t * tmp, int * n,
                    const char * today, const char * horizon, char ovr[][128], int ovrn) {
    int ry, rmo, rd; civil_from_days(dn, &ry, &rmo, &rd);
    char rtm[8] = "";
    if (ev->ds.has_time) snprintf(rtm, sizeof rtm, "%02d:%02d", ev->ds.h, ev->ds.mi);

    char k1[24]; snprintf(k1, sizeof k1, "%04d-%02d-%02d %s", ry, rmo, rd, rtm);   /* reference-frame */
    for (int i = 0; i < ev->exn; i++) if (!strcmp(ev->ex[i], k1)) return;
    char k2[160]; snprintf(k2, sizeof k2, "%s\t%s", ev->uid, k1);
    for (int i = 0; i < ovrn; i++) if (!strcmp(ovr[i], k2)) return;

    char date[12], tm[8], end_tm[8] = "", end_date[12] = "";
    occ_local(dn, &ev->ds, date, sizeof date, tm, sizeof tm);
    if (horizon[0] && strcmp(date, horizon) > 0) return;     /* fell past the window after tz shift */
    long days_diff = ev->has_de ? days_from_civil(ev->de.y, ev->de.mo, ev->de.d) -
                                  days_from_civil(ev->ds.y, ev->ds.mo, ev->ds.d) : 0;
    if (ev->has_de && ev->de.has_time && ev->ds.has_time) {
        int dur_m = (ev->de.h * 60 + ev->de.mi) - (ev->ds.h * 60 + ev->ds.mi);
        if (days_diff > 0) dur_m += (int)(days_diff * 1440);
        if (dur_m > 0 && tm[0]) {
            int sh = atoin(tm, 2), sm = atoin(tm + 3, 2);
            int total_m = (sh * 60 + sm + dur_m) % 1440;
            snprintf(end_tm, sizeof end_tm, "%02d:%02d", total_m / 60, total_m % 60);
            /* End date of this occurrence (local), so add_event keeps an
             * occurrence that runs past midnight until it has ended. */
            long edn = days_from_civil(atoin(date, 4), atoin(date + 5, 2), atoin(date + 8, 2)) +
                       (sh * 60 + sm + dur_m) / 1440;
            int ey, emo, ed; civil_from_days(edn, &ey, &emo, &ed);
            str_printf(end_date, sizeof end_date, "%04d-%02d-%02d", ey, emo, ed);
        }
    } else if (ev->has_de && !ev->de.has_time && !ev->ds.has_time && days_diff > 0) {
        /* all-day: DTEND date is exclusive; all-day dates are not tz-shifted */
        int ey, emo, ed; civil_from_days(dn + days_diff, &ey, &emo, &ed);
        str_printf(end_date, sizeof end_date, "%04d-%02d-%02d", ey, emo, ed);
    }
    add_event(tmp, n, today, date, tm, end_date, end_tm, ev->summary);
}

/* Expand a recurring VEVENT over [today, today+CAL_HORIZON_DAYS]. */
static void expand_rrule(const vevent_t * ev, calendar_event_t * tmp, int * n,
                         const char * today, char ovr[][128], int ovrn) {
    const rrule_t * rr = &ev->rr;
    const ics_dt_t * ds = &ev->ds;
    time_t t = time(NULL); struct tm lt; localtime_r(&t, &lt);
    long today_dn   = days_from_civil(lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday);
    long horizon_dn = today_dn + CAL_HORIZON_DAYS;
    long ds_dn      = days_from_civil(ds->y, ds->mo, ds->d);
    long until_dn   = rr->has_until ? days_from_civil(rr->until.y, rr->until.mo, rr->until.d) : 0;
    int emitted = 0, done = 0, iter = 0;
    /* exact local upper bound for rec_occ; the dn gates below are widened ±1 day
     * because a reference-frame date can shift a calendar day once converted. */
    char horizon[12]; { int hy, hmo, hd; civil_from_days(horizon_dn, &hy, &hmo, &hd);
                        snprintf(horizon, sizeof horizon, "%04d-%02d-%02d", hy, hmo, hd); }

    if (rr->freq == 1) {                            /* DAILY */
        long k = 0;
        if (!rr->count) { long kk = (today_dn - ds_dn) / rr->interval - 1; if (kk > 0) k = kk; }
        for (; iter < 40000 && !done; k++, iter++) {
            long dn = ds_dn + k * (long)rr->interval;
            if (dn < ds_dn) continue;
            if (dn > horizon_dn && !rr->count) break;
            if (rr->has_until && dn > until_dn) break;
            if (rr->byday_n && !wd_in(rr, weekday_from_days(dn))) continue;
            if (rr->count && emitted >= rr->count) break;
            emitted++;
            if (dn >= today_dn - 1 && dn <= horizon_dn + 1) rec_occ(dn, ev, tmp, n, today, horizon, ovr, ovrn);
        }
    } else if (rr->freq == 2) {                     /* WEEKLY */
        int dsw = weekday_from_days(ds_dn);
        long ds_week0 = ds_dn - ((dsw + 6) % 7);    /* Monday of DTSTART's week */
        int wlist[8], wn = 0;
        if (rr->byday_n) { for (int i = 0; i < rr->byday_n && i < 8; i++) wlist[wn++] = rr->byday_wd[i]; }
        else wlist[wn++] = dsw;
        long w = 0;
        if (!rr->count) { long weeks = (today_dn - ds_week0) / 7; long w0 = weeks / rr->interval - 1; if (w0 > 0) w = w0; }
        for (; iter < 40000 && !done; w++, iter++) {
            long wk0 = ds_week0 + w * (long)rr->interval * 7;
            if (wk0 > horizon_dn && !rr->count) break;
            long cand[8]; int cn = 0;
            for (int i = 0; i < wn; i++) cand[cn++] = wk0 + ((wlist[i] + 6) % 7);
            sortl(cand, cn); apply_setpos(cand, &cn, rr);
            for (int i = 0; i < cn; i++) {
                long dn = cand[i];
                if (dn < ds_dn) continue;
                if (rr->has_until && dn > until_dn) { done = 1; break; }
                if (rr->count && emitted >= rr->count) { done = 1; break; }
                emitted++;
                if (dn >= today_dn - 1 && dn <= horizon_dn + 1) rec_occ(dn, ev, tmp, n, today, horizon, ovr, ovrn);
            }
        }
    } else if (rr->freq == 3) {                     /* MONTHLY */
        int basem = ds->y * 12 + (ds->mo - 1);
        long m = 0;
        if (!rr->count) { int months = (lt.tm_year + 1900) * 12 + lt.tm_mon - basem; long m0 = months / rr->interval - 1; if (m0 > 0) m = m0; }
        for (; iter < 6000 && !done; m++, iter++) {
            int total = basem + (int)(m * rr->interval);
            int yy = total / 12, mm = total % 12 + 1;
            if (days_from_civil(yy, mm, 1) > horizon_dn && !rr->count) break;
            long cand[64]; int cn = month_cands(rr, yy, mm, ds, cand);
            sortl(cand, cn); apply_setpos(cand, &cn, rr);
            for (int i = 0; i < cn; i++) {
                long dn = cand[i];
                if (dn < ds_dn) continue;
                if (rr->has_until && dn > until_dn) { done = 1; break; }
                if (rr->count && emitted >= rr->count) { done = 1; break; }
                emitted++;
                if (dn >= today_dn - 1 && dn <= horizon_dn + 1) rec_occ(dn, ev, tmp, n, today, horizon, ovr, ovrn);
            }
        }
    } else if (rr->freq == 4) {                     /* YEARLY */
        long yidx = 0;
        if (!rr->count) { long yrs = (lt.tm_year + 1900) - ds->y; long y0 = yrs / rr->interval - 1; if (y0 > 0) yidx = y0; }
        for (; iter < 2000 && !done; yidx++, iter++) {
            int yy = ds->y + (int)(yidx * rr->interval);
            if (days_from_civil(yy, 1, 1) > horizon_dn && !rr->count) break;
            int months[16], mn = 0;
            if (rr->bymonth_n) { for (int i = 0; i < rr->bymonth_n; i++) months[mn++] = rr->bymonth[i]; }
            else months[mn++] = ds->mo;
            long cand[128]; int cn = 0;
            for (int mi = 0; mi < mn; mi++) {
                long tc[64]; int tn = month_cands(rr, yy, months[mi], ds, tc);
                for (int j = 0; j < tn && cn < 128; j++) cand[cn++] = tc[j];
            }
            sortl(cand, cn); apply_setpos(cand, &cn, rr);
            for (int i = 0; i < cn; i++) {
                long dn = cand[i];
                if (dn < ds_dn) continue;
                if (rr->has_until && dn > until_dn) { done = 1; break; }
                if (rr->count && emitted >= rr->count) { done = 1; break; }
                emitted++;
                if (dn >= today_dn - 1 && dn <= horizon_dn + 1) rec_occ(dn, ev, tmp, n, today, horizon, ovr, ovrn);
            }
        }
    }
}

/* ---- iCal: walk VEVENTs. Two passes: collect RECURRENCE-ID overrides first
 * (so the master series can suppress the moved occurrence), then emit. */
static void parse_ics_cal(const char * body, calendar_event_t * tmp, int * n, const char * today) {
    static char ovr[32][128]; int ovrn = 0;

    const char * p = body;
    while ((p = strstr(p, "BEGIN:VEVENT")) != NULL) {
        const char * evend = strstr(p, "END:VEVENT"); if (!evend) evend = p + strlen(p);
        vevent_t ev; gather_event(p, evend, &ev);
        if (ev.has_recid && ovrn < 32) {
            char t2[8] = "";
            if (ev.recid.has_time) snprintf(t2, sizeof t2, "%02d:%02d", ev.recid.h, ev.recid.mi);
            snprintf(ovr[ovrn], sizeof ovr[ovrn], "%s\t%04d-%02d-%02d %s",
                     ev.uid, ev.recid.y, ev.recid.mo, ev.recid.d, t2);
            ovrn++;
        }
        p = evend;
    }

    p = body;
    while ((p = strstr(p, "BEGIN:VEVENT")) != NULL) {
        const char * evend = strstr(p, "END:VEVENT"); if (!evend) evend = p + strlen(p);
        vevent_t ev; gather_event(p, evend, &ev);
        if (ev.has_ds && ev.summary[0]) {
            if (ev.rr.freq && !ev.has_recid) {
                expand_rrule(&ev, tmp, n, today, ovr, ovrn);
            } else {
                /* point event or moved single occurrence — convert to local for display */
                char date[12], tm[8], end_tm[8] = "", edate[12] = "";
                dt_local_str(&ev.ds, date, sizeof date, tm, sizeof tm);
                if (ev.has_de)      /* all-day DTEND too: its date keeps a multi-day event */
                    dt_local_str(&ev.de, edate, sizeof edate, end_tm, sizeof end_tm);
                add_event(tmp, n, today, date, tm, edate, end_tm, ev.summary);
            }
        }
        p = evend;
    }
}

static void today_str(char * out, size_t n)   { time_t t=time(NULL); struct tm tm; localtime_r(&t,&tm);
    strftime(out, n, "%Y-%m-%d", &tm); }
/* Local midnight `days_from_now` days ahead, as a UTC "Z" time for the HA
 * calendar API. The local date with a bare "T00:00:00Z" would shift the
 * window by the UTC offset (1-2 h). */
static void iso_at(char * out, size_t n, int days_from_now) {
    time_t t = time(NULL);
    struct tm tm; localtime_r(&t, &tm);
    tm.tm_mday += days_from_now;
    tm.tm_hour = 0; tm.tm_min = 0; tm.tm_sec = 0;
    tm.tm_isdst = -1;                        /* mktime picks DST for that day */
    t = mktime(&tm);
    struct tm ut; gmtime_r(&t, &ut);
    strftime(out, n, "%Y-%m-%dT%H:%M:%SZ", &ut);
}

/* Runs on the poller thread on the freshly fetched events (evs/n), not on
 * calendar_state, which only the UI thread writes. */
static void calendar_check_birthday(const calendar_event_t * evs, int n, const char * today) {
    if (!settings.anim_enabled || !settings.anim_birthday_enabled) {
        if (anim_overlay_get_current() == ANIM_EFFECT_BALLOONS) {
            anim_overlay_stop();
        }
        return;
    }
    static char s_last_bday_date[12] = "";
    static int s_bday_active_today = 0;

    int found_birthday = 0;
    const char * found_summary = "";

    for (int i = 0; i < n; i++) {
        const calendar_event_t * ev = &evs[i];
        if (strcmp(ev->date, today) != 0) continue;

        char lower[128];
        snprintf(lower, sizeof lower, "%s", ev->summary);
        for (char * p = lower; *p; p++) *p = (char)tolower((unsigned char)*p);

        if (strstr(lower, "jarig") ||
            strstr(lower, "verjaardag") ||
            strstr(lower, "birthday") ||
            strstr(lower, "bday") ||
            strstr(lower, "gefeliciteerd") ||
            strstr(lower, "feest")) {
            found_birthday = 1;
            found_summary = ev->summary;
            break;
        }
    }

    if (found_birthday) {
        if (!s_bday_active_today || strcmp(s_last_bday_date, today) != 0) {
            snprintf(s_last_bday_date, sizeof s_last_bday_date, "%s", today);
            s_bday_active_today = 1;
            fprintf(stderr, "[calendar] Verjaardag/feest vandaag ontdekt ('%s') -> 24h ballonnen actief!\n", found_summary);
            anim_overlay_trigger(ANIM_EFFECT_BALLOONS, 0); /* 0 = continuous 24h mode */
        }
    } else {
        if (s_bday_active_today) {
            fprintf(stderr, "[calendar] Verjaardag voorbij -> animatie gestopt\n");
            s_bday_active_today = 0;
            s_last_bday_date[0] = '\0';
            if (anim_overlay_get_current() == ANIM_EFFECT_BALLOONS) {
                anim_overlay_stop();
            }
        }
    }
}

/* Only one refresh at a time: the poller and calendar_refresh_async() can
 * both get here, and they share the static parse buffer below. */
static pthread_mutex_t cal_refresh_mtx = PTHREAD_MUTEX_INITIALIZER;
static volatile int    g_cal_last_ok = 0;   /* result of the last refresh */

static int calendar_refresh_locked(void);

static int g_cal_last_n = 0;               /* events in the last good refresh */
static volatile int g_cal_partial = 0;     /* last refresh missed some sources */
static int g_cal_have_complete = 0;        /* a refresh with every source has been published */

int calendar_refresh_now(void) {
    static int fail_logged = 0;
    pthread_mutex_lock(&cal_refresh_mtx);
    int ok = calendar_refresh_locked();
    g_cal_last_ok = ok;
    /* One line per successful refresh (every 30 min); a failure is logged
     * once, not on every 10 s retry while offline. */
    if (ok) {
        fprintf(stderr, "[calendar] refreshed%s: %d upcoming events shown\n",
                g_cal_partial ? " (incomplete, retry in 1 min)" : "", g_cal_last_n);
        fail_logged = 0;
    } else if (settings.calendar_enabled && !fail_logged) {
        fprintf(stderr, "[calendar] refresh failed (retrying) - keeping previous events\n");
        fail_logged = 1;
    }
    pthread_mutex_unlock(&cal_refresh_mtx);
    return ok;
}

/* ---- Saved events (fetchcache.h) ----
 * The list that was last published, kept in RAM: a start of toonui shows the
 * agenda at once and fetches again a few seconds later. One event per line as
 * text; the key is a hash of the sources, so other sources are ignored. */
#define CAL_CACHE_AGE_S  (6 * 3600)

static unsigned cal_sig_hash(const char * s) {
    unsigned h = 5381;
    while (*s) h = h * 33u + (unsigned char)*s++;
    return h;
}

/* The key of the saved answer: a hash of the sources (not the URLs
 * themselves, which can hold a secret and must not land in a file). */
static void cal_cache_key(char * out, size_t n, const char * sig) {
    snprintf(out, n, "sources:%08x", cal_sig_hash(sig));
}

/* One event per line, fields split by a tab: date, time, end, feed, summary.
 * Written field by field (not a dump of the struct), so a later release that
 * changes calendar_event_t can still read, or cleanly reject, the file. */
static void cal_cache_save(const calendar_event_t * ev, int n, const char * sig) {
    if (n < 0 || n > CAL_MAX) return;
    size_t cap = (size_t)(n ? n : 1) * (sizeof ev[0] + 16);
    char * buf = malloc(cap);
    if (!buf) return;
    size_t len = 0;
    if (n == 0) len = (size_t)snprintf(buf, cap, "#\n");   /* no events: say so, so old ones are not shown */
    for (int i = 0; i < n; i++) {
        char sum[sizeof ev[0].summary];
        snprintf(sum, sizeof sum, "%s", ev[i].summary);
        for (char * c = sum; *c; c++) if (*c == '\t' || *c == '\n' || *c == '\r') *c = ' ';
        len += (size_t)snprintf(buf + len, cap - len, "%s\t%s\t%s\t%u\t%s\n",
                                ev[i].date, ev[i].time, ev[i].end_time, (unsigned)ev[i].feed, sum);
    }
    char key[32];
    cal_cache_key(key, sizeof key, sig);
    fc_save("calendar", key, buf, len);
    free(buf);
}

/* Parse the saved events (the text of cal_cache_save) into ev; returns the
 * number of events. A line that does not have all five fields is skipped. */
static int cal_cache_parse(char * text, calendar_event_t * ev, int max, const char * today) {
    int m = 0;
    char * save = NULL;
    for (char * line = strtok_r(text, "\n", &save); line && m < max; line = strtok_r(NULL, "\n", &save)) {
        char * f[5];
        char * p = line;
        int k = 0;
        for (; k < 5; k++) {
            f[k] = p;
            char * t = (k < 4) ? strchr(p, '\t') : NULL;
            if (k < 4) { if (!t) break; *t = 0; p = t + 1; }
        }
        if (k < 4 || strlen(f[0]) != 10) continue;
        int feed = atoi(f[3]);
        if (feed < 0 || feed >= CAL_FEEDS) continue;
        if (strcmp(f[0], today) < 0) continue;            /* days that are over are dropped */
        calendar_event_t e;
        memset(&e, 0, sizeof e);
        snprintf(e.date, sizeof e.date, "%s", f[0]);
        snprintf(e.time, sizeof e.time, "%s", f[1]);
        snprintf(e.end_time, sizeof e.end_time, "%s", f[2]);
        snprintf(e.summary, sizeof e.summary, "%s", f[4]);
        e.feed = (unsigned char)feed;
        ev[m++] = e;
    }
    return m;
}

static void cal_cache_show(void) {
    if (!settings.calendar_enabled ||
        !(settings.calendar_ha_entity[0] || settings.calendar_ics_url[0])) return;
    char sig[sizeof settings.calendar_ics_url + sizeof settings.calendar_ha_entity + 2];
    snprintf(sig, sizeof sig, "%s|%s", settings.calendar_ha_entity, settings.calendar_ics_url);
    size_t max = (size_t)CAL_MAX * (sizeof(calendar_event_t) + 16) + 2;
    char * buf = malloc(max);
    if (!buf) return;
    char key[32];
    cal_cache_key(key, sizeof key, sig);
    long len = fc_load("calendar", key, buf, max, CAL_CACHE_AGE_S, NULL);
    if (len <= 0) { free(buf); return; }
    static calendar_event_t ev[CAL_MAX];
    char today[12];
    today_str(today, sizeof today);
    int m = cal_cache_parse(buf, ev, CAL_MAX, today);
    free(buf);
    if (m > 0) {
        calendar_publish(ev, m, 1);
        fprintf(stderr, "[calendar] %d events from the saved answer\n", m);
    }
}

static int calendar_refresh_locked(void) {
    if (!settings.calendar_enabled) { calendar_publish(NULL, 0, 0); return 0; }
    /* Heap, not BSS — the iCal scratch is multi-MB now (full feeds). Allocated
     * per refresh (every 30 min) and freed at the end. */
    char * buf = malloc(CAL_SCRATCH);
    if (!buf) return 0;
    static calendar_event_t tmp[CAL_TMP_MAX];
    int n = 0, ok = 0;
    int failed = 0;              /* sources that could not be fetched this round */
    char today[12]; today_str(today, sizeof today);

    /* "Keep the previous complete events" only holds for the same sources:
     * after the user edits the calendar URLs/entity, start over. */
    static char s_src_sig[sizeof settings.calendar_ics_url + sizeof settings.calendar_ha_entity + 2];
    char sig[sizeof s_src_sig];
    snprintf(sig, sizeof sig, "%s|%s", settings.calendar_ha_entity, settings.calendar_ics_url);
    if (strcmp(sig, s_src_sig) != 0) {
        memcpy(s_src_sig, sig, sizeof sig);
        g_cal_have_complete = 0;
    }

    if (settings.calendar_ha_entity[0]) {
        char start[24], end[24];
        iso_at(start, sizeof start, 0);
        iso_at(end, sizeof end, 92);             /* = CAL_HORIZON_DAYS, as the iCal expansion */
        if (ha_fetch_calendar(settings.calendar_ha_entity, start, end, buf, CAL_SCRATCH) == 0) {
            g_cur_feed = 0;                      /* the HA calendar */
            parse_ha(buf, tmp, &n, today); ok = 1;
        } else {
            failed++;
            fprintf(stderr, "[calendar] HA calendar: fetch failed\n");
        }
    }
    if (settings.calendar_ics_url[0]) {
        char urls[sizeof settings.calendar_ics_url];
        snprintf(urls, sizeof urls, "%s", settings.calendar_ics_url);
        char * saveptr = NULL;
        int feed_no = 0;
        for (char * u = strtok_r(urls, "\r\n;,", &saveptr); u; u = strtok_r(NULL, "\r\n;,", &saveptr)) {
            while (*u == ' ' || *u == '\t') u++;
            size_t ulen = strlen(u);
            while (ulen > 0 && (u[ulen - 1] == ' ' || u[ulen - 1] == '\t')) u[--ulen] = 0;
            char fetch_url[350];
            const char * target_url = u;
            if (strncmp(u, "webcal://", 9) == 0) {
                snprintf(fetch_url, sizeof fetch_url, "https://%s", u + 9);
                target_url = fetch_url;
            } else if (strncmp(u, "http://", 7) != 0 && strncmp(u, "https://", 8) != 0) {
                continue;
            }

            buf[0] = 0;
            feed_no++;
            /* 45 s: a big feed over TLS on a Toon 1 (400 MHz) that is also
             * starting the UI and other fetches timed out at 20 s (curl exit
             * 28), dropping that whole feed. */
            int frc = http_fetch_to(target_url, buf, CAL_SCRATCH, 45);
            /* A valid calendar without events (empty / only past events
             * exported) is a success with 0 events, not a failed feed — it
             * used to make every refresh "incomplete" and retry each minute. */
            if (frc == 0 && !strstr(buf, "VEVENT") && strstr(buf, "BEGIN:VCALENDAR")) {
                fprintf(stderr, "[calendar] feed %d: %u bytes, no events\n", feed_no, (unsigned)strlen(buf));
                ok = 1;
            } else if (frc != 0 || !strstr(buf, "VEVENT")) {
                failed++;
                /* Never log the URL: private iCal links carry a secret token. */
                fprintf(stderr, "[calendar] feed %d: %s (%u bytes)\n", feed_no,
                        frc != 0 ? "fetch failed" : "no VEVENT in response",
                        (unsigned)strlen(buf));
            } else {
                int before = n;
                /* RFC 5545: unfold lines broken with CRLF/LF followed by space or tab */
                char * r = buf, * w = buf;
                while (*r) {
                    if (r[0] == '\r' && r[1] == '\n' && (r[2] == ' ' || r[2] == '\t')) {
                        r += 3;
                    } else if (r[0] == '\n' && (r[1] == ' ' || r[1] == '\t')) {
                        r += 2;
                    } else {
                        *w++ = *r++;
                    }
                }
                *w = 0;
                g_cur_feed = feed_no < CAL_FEEDS ? feed_no : CAL_FEEDS - 1;
                note_calname(g_cur_feed, buf);
                parse_ics_cal(buf, tmp, &n, today);
                fprintf(stderr, "[calendar] feed %d: %u bytes, %d upcoming events\n",
                        feed_no, (unsigned)strlen(buf), n - before);
                ok = 1;
            }
        }
    }

    /* Some sources fetched, some not (typically a timeout on one feed):
     * that used to count as success, so the missing feed's events stayed
     * gone until the next refresh 30 min later. Now a partial result never
     * replaces an earlier complete one, and the poller retries in a minute.
     * With nothing complete yet (boot), the partial set is shown meanwhile. */
    g_cal_partial = (ok && failed > 0);
    if (ok && (!g_cal_partial || !g_cal_have_complete)) {
        qsort(tmp, n, sizeof tmp[0], ev_cmp);
        if (n > CAL_MAX) n = CAL_MAX;
        calendar_publish(tmp, n, 1);            /* applied on the UI thread */
        if (!g_cal_partial) cal_cache_save(tmp, n, sig);
        g_cal_last_n = n;
        if (!g_cal_partial) g_cal_have_complete = 1;
        calendar_check_birthday(tmp, n, today);
    } else if (ok) {
        fprintf(stderr, "[calendar] %d source(s) failed - keeping the previous complete events\n", failed);
    } else {
        calendar_publish_failed();
    }
    free(buf);
    return ok;
}

static volatile int g_cal_wake = 0;

/* One-shot refresh on a detached thread — safe to call from the LVGL/UI thread
 * (the fetch does blocking curl I/O and must never run on the UI thread). */
static void * kick_thread(void * arg) {
    (void)arg;
    bg_thread_begin(BG_PRIO_USER);       /* the user asked for this: not behind the background fetches */
    calendar_refresh_now();
    return NULL;
}
int calendar_start(void);
static volatile int g_cal_started = 0;

void calendar_refresh_async(void) {
    /* Enabled/added a source after start-up: the periodic thread (30-min
     * refresh + pre-event notifications) wasn't running yet — start it now
     * instead of only doing a one-shot fetch. */
    if (!g_cal_started && settings.calendar_enabled &&
        (settings.calendar_ha_entity[0] || settings.calendar_ics_url[0]))
        calendar_start();
    g_cal_wake = 1;
    pthread_t t;
    if (pthread_create(&t, NULL, kick_thread, NULL) == 0) pthread_detach(t);
}

/* ---- pre-event notifications ---------------------------------------------
 * Pop a Toon notification N minutes before a timed event starts. Checked on a
 * ~30 s tick (the event list itself only refreshes every 30 min). Each event is
 * notified at most once; fired keys are remembered until their start time has
 * passed so a weekly series re-notifies next week (different date = new key). */
#define CAL_NOTIFIED_MAX 32
static struct { char key[100]; time_t when; } g_notified[CAL_NOTIFIED_MAX];
static int g_notified_n = 0;

static time_t event_epoch(const char * date, const char * tm) {
    struct tm t; memset(&t, 0, sizeof t);
    t.tm_year = atoin(date, 4) - 1900; t.tm_mon = atoin(date + 5, 2) - 1; t.tm_mday = atoin(date + 8, 2);
    t.tm_hour = atoin(tm, 2);          t.tm_min = atoin(tm + 3, 2);        t.tm_isdst = -1;
    return mktime(&t);                  /* local wall-clock → epoch */
}

static void calendar_check_notifications(void) {
    if (!settings.calendar_enabled || !settings.calendar_notify_enabled) return;
    int lead = settings.calendar_notify_lead_min; if (lead <= 0) lead = 15;
    time_t now = time(NULL);

    /* drop remembered keys whose event has already started (minus a 60 s grace) */
    int w = 0;
    for (int i = 0; i < g_notified_n; i++)
        if (g_notified[i].when > now - 60) g_notified[w++] = g_notified[i];
    g_notified_n = w;

    /* Poller thread: take a consistent copy (calendar_state is written on the
     * UI thread). Static: only this thread runs here, and it is 14 KB. */
    static calendar_event_t snap[CAL_MAX];
    calendar_lock();
    int n = calendar_state.count;
    if (n > CAL_MAX) n = CAL_MAX;
    if (n > 0) memcpy(snap, calendar_state.ev, (size_t)n * sizeof snap[0]);
    calendar_unlock();

    for (int i = 0; i < n; i++) {
        const calendar_event_t * ev = &snap[i];
        if (!ev->time[0]) continue;                          /* timed events only */
        time_t st = event_epoch(ev->date, ev->time);
        if (st == (time_t)-1) continue;
        long secs = (long)(st - now);
        if (secs < 0 || secs > (long)lead * 60) continue;    /* already started, or outside window */
        long mins = (secs + 59) / 60;                        /* round up: 9m30s reads "10 min" */

        char key[100];
        snprintf(key, sizeof key, "%s %s %s", ev->date, ev->time, ev->summary);
        int seen = 0;
        for (int j = 0; j < g_notified_n; j++) if (!strcmp(g_notified[j].key, key)) { seen = 1; break; }
        if (seen) continue;

        char text[180];
        if (secs <= 60) snprintf(text, sizeof text, "%s %s", ev->summary, tr("begint zo", "starts now"));
        else snprintf(text, sizeof text, "%s %s %ld %s (%s)",
                      ev->summary, tr("over", "in"), mins, tr("min", "min"), ev->time);
        notify_show("calendar", key, text);

        if (g_notified_n < CAL_NOTIFIED_MAX) {
            snprintf(g_notified[g_notified_n].key, sizeof g_notified[0].key, "%s", key);
            g_notified[g_notified_n].when = st;
            g_notified_n++;
        }
    }
}

static void * cal_thread(void * arg) {
    (void)arg;
    bg_thread_begin(BG_PRIO_CALENDAR);   /* fetches one at a time, niced (bgjob.h) */
    cal_cache_show();                    /* the saved events first (fetchcache.h) */
    sleep(15);                           /* WiFi settles; rain and weather go first */
    int since_refresh = 100000;          /* force a full fetch on the first tick */
    int partial_streak = 0;              /* quick retries for a missing feed */
    int fail_streak = 0;                 /* refreshes in a row with nothing fetched */
    for (;;) {
        int has_source = settings.calendar_enabled &&
                         (settings.calendar_ha_entity[0] || settings.calendar_ics_url[0]);
        /* g_cal_last_ok, not calendar_state.connected: the latter is only
         * updated once the UI thread applies the published result. */
        if (since_refresh >= 1800 || (has_source && !g_cal_last_ok) || g_cal_wake) {
            int asked = g_cal_wake;            /* the user (settings, refresh) woke us */
            if (asked) fail_streak = 0;        /* settings changed: fast retries again */
            g_cal_wake = 0;
            bg_set_prio(asked ? BG_PRIO_USER : BG_PRIO_CALENDAR);
            calendar_refresh_now();
            bg_set_prio(BG_PRIO_CALENDAR);
            since_refresh = 0;
            /* Retry a missing feed in a minute — but only 3 times in a row: a
             * feed that keeps failing (dead link) otherwise re-downloaded every
             * feed every minute, forever. Then back to the 30-min cycle. */
            if (g_cal_partial && ++partial_streak <= 3) since_refresh = 1800 - 60;
            else if (!g_cal_partial) partial_streak = 0;
            if (has_source && !g_cal_last_ok) {
                /* WiFi still connecting or a network hiccup at boot: retry
                 * every 10 s for the first minute, then back off (1, 2, 5,
                 * 10 min, then the normal 30 min). A dead link used to be
                 * retried every 10 s forever (field log full of "fetch failed"). */
                static const int backoff[] = { 10, 10, 10, 10, 10, 10, 60, 120, 300, 600 };
                int n_bo = (int)(sizeof backoff / sizeof backoff[0]);
                int wait = fail_streak < n_bo ? backoff[fail_streak] : 1800;
                fail_streak++;
                for (int s = 0; s < wait && !g_cal_wake; s++)
                    sleep(1);
                continue;
            }
            fail_streak = 0;
        }
        calendar_check_notifications();  /* minute-resolution pre-event alerts */
        sleep(30);
        since_refresh += 30;
    }
    return NULL;
}

int calendar_start(void) {
    /* Once: main.c at boot, or calendar_refresh_async() when enabled later
     * (UI thread or the web API thread — hence the atomic claim). */
    if (!__sync_bool_compare_and_swap(&g_cal_started, 0, 1)) return 0;
    pthread_t t;
    if (pthread_create(&t, NULL, cal_thread, NULL) != 0) { g_cal_started = 0; return -1; }
    pthread_detach(t);
    return 0;
}
