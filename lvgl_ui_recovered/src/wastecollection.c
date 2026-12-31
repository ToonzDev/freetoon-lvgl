/*
 * Waste-collection client. Fetches every 4 hours (6× per day) from, in order
 * of preference: a provider plugin (the wastefetch helper), a direct iCal URL,
 * or the legacy HVC Groep REST API. The HVC path takes postcode + huisnummer
 * from FreeToon's own settings, else from
 * /mnt/data/tsc/wastecollection.userSettings.json so the existing TSC plugin
 * config is reused without duplication.
 */
#include "wastecollection.h"
#include "waste_kinds.h"
#include "bgjob.h"
#include "shell_util.h"
#include "http.h"
#include "settings.h"
#include "i18n.h"
#include <time.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>

waste_state_t waste_state = {0};

static int waste_ev_cmp(const void * a, const void * b);
static void ymd_today(char * out, int sz);

/* Every pickup of this Toon's own calendar, sorted by date. waste_state is made from it with only the kinds that
 * are on (waste_kinds.c), when a calendar came in and when a switch changes. The fetch thread and the settings
 * window both do that, so under a lock. */
static pthread_mutex_t s_raw_mtx = PTHREAD_MUTEX_INITIALIZER;
static waste_event_t s_raw[WASTE_RAW_MAX];
static int s_raw_n = 0;
static volatile int s_kinds_gen = 0;
/* What a fetch is collecting; only the fetch thread uses it. */
static waste_event_t s_new[WASTE_RAW_MAX];
static int s_new_n = 0;

static void show_locked(void) {
    static waste_event_t ev[WASTE_MAX_EVENTS];
    waste_item_t it[WASTE_TYPES];
    char today[16]; ymd_today(today, sizeof today);
    int n = waste_filter(s_raw, s_raw_n, settings.waste_hidden, today, it, ev, WASTE_MAX_EVENTS);
    memcpy(waste_state.items, it, sizeof waste_state.items);
    if (n < waste_state.event_count) waste_state.event_count = n;      /* a screen may be reading the list */
    memcpy(waste_state.events, ev, (size_t)n * sizeof ev[0]);
    waste_state.event_count = n;
}

static void new_add(const char * date, const char * label) {
    waste_event_t e;
    snprintf(e.date, sizeof e.date, "%s", date);
    snprintf(e.label, sizeof e.label, "%s", label);
    waste_kind_clean(e.label);
    if (!e.date[0] || !e.label[0] || s_new_n >= WASTE_RAW_MAX) return;
    for (int i = 0; i < s_new_n; i++)
        if (!strcmp(s_new[i].date, e.date) && !strcmp(s_new[i].label, e.label)) return;
    s_new[s_new_n++] = e;
}

/* The fetch went well: its dates take the place of the ones from before. */
static void new_done(void) {
    if (s_new_n > 1) qsort(s_new, s_new_n, sizeof s_new[0], waste_ev_cmp);
    pthread_mutex_lock(&s_raw_mtx);
    memcpy(s_raw, s_new, (size_t)s_new_n * sizeof s_raw[0]);
    s_raw_n = s_new_n;
    show_locked();
    s_kinds_gen++;
    pthread_mutex_unlock(&s_raw_mtx);
}

int waste_kinds_gen(void) { return s_kinds_gen; }

int waste_kinds(waste_kind_row_t * out, int max) {
    char today[16]; ymd_today(today, sizeof today);
    pthread_mutex_lock(&s_raw_mtx);
    int n = waste_kinds_of(s_raw, s_raw_n, today, out, max);
    pthread_mutex_unlock(&s_raw_mtx);
    return n;
}

int waste_kind_on(const char * name) { return !waste_hidden_has(settings.waste_hidden, name); }

void waste_kind_set(const char * name, int on) {
    pthread_mutex_lock(&s_raw_mtx);
    waste_hidden_set(settings.waste_hidden, sizeof settings.waste_hidden, name, !on);
    if (s_raw_n) show_locked();                  /* without a calendar of its own the dates are the main Toon's */
    pthread_mutex_unlock(&s_raw_mtx);
}

#ifdef SIM
/* The simulator fills waste_state itself; this gives the settings window its kinds. */
void waste_sim_calendar(const waste_event_t * ev, int n) {
    s_new_n = 0;
    for (int i = 0; i < n; i++) new_add(ev[i].date, ev[i].label);
    if (s_new_n > 1) qsort(s_new, s_new_n, sizeof s_new[0], waste_ev_cmp);
    memcpy(s_raw, s_new, (size_t)s_new_n * sizeof s_raw[0]);
    s_raw_n = s_new_n;
    s_kinds_gen++;
}
#endif

#define CFG_PATH "/mnt/data/tsc/wastecollection.userSettings.json"

/* Find "key":"VALUE" in a JSON blob, copy VALUE into out. */
static int json_str(const char * json, const char * key,
                    char * out, size_t outsz) {
    char needle[40];
    snprintf(needle, sizeof(needle), "\"%s\":\"", key);
    const char * p = strstr(json, needle);
    if (!p) { if (outsz) out[0] = 0; return 0; }
    p += strlen(needle);
    const char * e = strchr(p, '"');
    if (!e) { if (outsz) out[0] = 0; return 0; }
    size_t n = (size_t)(e - p);
    if (n >= outsz) n = outsz - 1;
    memcpy(out, p, n);
    out[n] = 0;
    return 1;
}

static int read_config(char * postcode, int psz, char * huis, int hsz) {
    /* Prefer freetoon's own Settings (toonui.cfg) so the postcode/house-number
     * can be set in the UI without editing the stock TSC json. Fall back to the
     * TSC waste plugin's config when the freetoon fields are blank. */
    if (settings.waste_postcode[0] && settings.waste_housenr[0]) {
        /* Normalise the postcode regardless of how it was entered (PWA stores
         * verbatim): strip spaces, uppercase → "1671 ad" becomes "1671AD". */
        int o = 0;
        for (const char * q = settings.waste_postcode; *q && o < psz - 1; q++) {
            unsigned char c = (unsigned char)*q;
            if (c == ' ') continue;
            if (c >= 'a' && c <= 'z') c -= 32;
            postcode[o++] = (char)c;
        }
        postcode[o] = 0;
        snprintf(huis, hsz, "%s", settings.waste_housenr);
        return 0;
    }
    FILE * f = fopen(CFG_PATH, "r");
    if (!f) return -1;
    char body[1024];
    size_t n = fread(body, 1, sizeof(body) - 1, f);
    body[n] = 0;
    fclose(f);
    if (!json_str(body, "Postcode", postcode, psz)) return -1;
    if (!json_str(body, "Huisnummer", huis, hsz)) return -1;
    return 0;
}

static int fetch_bag_id(const char * pc, const char * huis) {
    char url[200];
    snprintf(url, sizeof(url),
        "https://inzamelkalender.hvcgroep.nl/rest/adressen/%s-%s", pc, huis);
    static char body[4096];
    if (http_fetch(url, body, sizeof(body)) != 0) return -1;
    /* The response is a JSON array; first object has bagId. */
    return json_str(body, "bagId", waste_state.bag_id, sizeof(waste_state.bag_id))
           ? 0 : -1;
}

/* Type IDs HVC uses. Order in the array == display order. */
static const struct { int id; const char * label; } HVC_TYPES[WASTE_TYPES] = {
    { 5, "GFT"       },
    { 6, "Plastic"   },
    { 3, "Papier"    },
    { 2, "Restafval" },
};

static int fetch_afvalstromen(void) {
    if (!waste_state.bag_id[0]) return -1;
    char url[200];
    snprintf(url, sizeof(url),
        "https://inzamelkalender.hvcgroep.nl/rest/adressen/%s/afvalstromen",
        waste_state.bag_id);
    /* The full response can be ~250 KB, so it gets a static 300 KB buffer
       (static: too big for the thread's stack). */
    static char body[300 * 1024];
    if (http_fetch(url, body, sizeof(body)) != 0) return -1;

    /* For each tracked id, find that "id":N entry's ophaaldatum. */
    s_new_n = 0;
    for (int i = 0; i < WASTE_TYPES; i++) {
        char date[16] = "";

        /* Walk every record looking for the matching id. */
        const char * p = body;
        while ((p = strstr(p, "\"id\":")) != NULL) {
            int id = atoi(p + 5);
            if (id == HVC_TYPES[i].id) {
                /* Find the next ophaaldatum within this record (before
                   the next record marker). */
                const char * end = strstr(p, "\"id\":");  /* search after current */
                if (end) end = strstr(end + 5, "\"id\":");
                const char * dt = strstr(p, "\"ophaaldatum\":\"");
                if (dt && (!end || dt < end)) {
                    dt += strlen("\"ophaaldatum\":\"");
                    const char * dtend = strchr(dt, '"');
                    if (dtend && dtend - dt < (long)sizeof date) {
                        size_t n = dtend - dt;
                        memcpy(date, dt, n);
                        date[n] = 0;
                    }
                }
                break;
            }
            p += 5;
        }
        if (date[0]) new_add(date, HVC_TYPES[i].label);
    }
    new_done();
    return 0;
}

void waste_next_pickup(char * out_date, int dsz, char * out_labels, int lsz) {
    out_date[0] = 0;
    out_labels[0] = 0;
    char min_date[16] = "9999-99-99";
    for (int i = 0; i < WASTE_TYPES; i++) {
        if (!waste_state.items[i].date[0]) continue;
        if (strcmp(waste_state.items[i].date, min_date) < 0)
            snprintf(min_date, sizeof(min_date), "%s", waste_state.items[i].date);
    }
    if (min_date[0] == '9') return;   /* none scheduled */
    snprintf(out_date, dsz, "%s", min_date);
    for (int i = 0; i < WASTE_TYPES; i++) {
        if (strcmp(waste_state.items[i].date, min_date) == 0) {
            if (out_labels[0]) strncat(out_labels, "+", lsz - strlen(out_labels) - 1);
            strncat(out_labels, waste_state.items[i].label,
                    lsz - strlen(out_labels) - 1);
        }
    }
}

int waste_next_2_pickups(waste_pickup_t * out1, waste_pickup_t * out2) {
    if (out1) { out1->date[0] = 0; out1->labels[0] = 0; }
    if (out2) { out2->date[0] = 0; out2->labels[0] = 0; }
    /* Step 1: find soonest date. */
    char d1[16] = "9999-99-99";
    for (int i = 0; i < WASTE_TYPES; i++) {
        if (!waste_state.items[i].date[0]) continue;
        if (strcmp(waste_state.items[i].date, d1) < 0)
            snprintf(d1, sizeof d1, "%s", waste_state.items[i].date);
    }
    if (d1[0] == '9') return 0;
    /* Step 2: find soonest date strictly greater than d1. */
    char d2[16] = "9999-99-99";
    for (int i = 0; i < WASTE_TYPES; i++) {
        const char *d = waste_state.items[i].date;
        if (!d[0]) continue;
        if (strcmp(d, d1) <= 0) continue;
        if (strcmp(d, d2) < 0) snprintf(d2, sizeof d2, "%s", d);
    }
    /* Populate out1. */
    if (out1) {
        snprintf(out1->date, sizeof out1->date, "%s", d1);
        for (int i = 0; i < WASTE_TYPES; i++) {
            if (strcmp(waste_state.items[i].date, d1) == 0) {
                if (out1->labels[0])
                    strncat(out1->labels, "+",
                            sizeof out1->labels - strlen(out1->labels) - 1);
                strncat(out1->labels, waste_state.items[i].label,
                        sizeof out1->labels - strlen(out1->labels) - 1);
            }
        }
    }
    if (d2[0] == '9') return 1;
    if (out2) {
        snprintf(out2->date, sizeof out2->date, "%s", d2);
        for (int i = 0; i < WASTE_TYPES; i++) {
            if (strcmp(waste_state.items[i].date, d2) == 0) {
                if (out2->labels[0])
                    strncat(out2->labels, "+",
                            sizeof out2->labels - strlen(out2->labels) - 1);
                strncat(out2->labels, waste_state.items[i].label,
                        sizeof out2->labels - strlen(out2->labels) - 1);
            }
        }
    }
    return 2;
}

/* Per-type collection-time cutoff (local hour) on the pickup day: a type stops
 * counting as "upcoming" once this hour passes on its pickup date. Plastic is
 * collected on the late/evening round (~21:00); the grey (Restafval), green
 * (GFT) and paper rounds wrap up in the afternoon (~16:00). */
static int waste_cutoff_hour(const char * label) {
    if (label && (strstr(label, "Plastic") || strstr(label, "plastic") ||
                  strstr(label, "PMD") || strstr(label, "pmd"))) return 21;
    return 16;
}

/* Seconds from now until <date> at the type's cutoff hour; <0 if already past. */
static long waste_secs_until(const char * date, const char * label) {
    if (!date || !date[0]) return -1;
    struct tm t = {0};
    t.tm_year = atoi(date)     - 1900;
    t.tm_mon  = atoi(date + 5) - 1;
    t.tm_mday = atoi(date + 8);
    t.tm_hour = waste_cutoff_hour(label);
    t.tm_isdst = -1;
    return (long)(mktime(&t) - time(NULL));
}

/* Whole days from today's local midnight to <date> (negative if in the past). */
long waste_days_until(const char * date) {
    if (!date || !date[0]) return -9999;
    struct tm t = {0};
    t.tm_year = atoi(date)     - 1900;
    t.tm_mon  = atoi(date + 5) - 1;
    t.tm_mday = atoi(date + 8);
    t.tm_isdst = -1;
    time_t pickup = mktime(&t);
    time_t now = time(NULL);
    struct tm nt; localtime_r(&now, &nt);
    nt.tm_hour = nt.tm_min = nt.tm_sec = 0; nt.tm_isdst = -1;
    /* Round, not truncate: across a DST change two midnights are 23 or 25 h
     * apart, so "overmorgen" over the spring change (47 h) would come out as 1. */
    long diff = (long)(pickup - mktime(&nt));
    return diff >= 0 ? (diff + 43200) / 86400 : -((-diff + 43200) / 86400);
}

/* "Vandaag" / "Morgen" for today and tomorrow, else the day the way the agenda tiles
 * show it ("wo 16 dec"). Today and tomorrow carry the meaning, so no date next to them. */
int waste_when_text(const char * date, char * out, size_t outsz) {
    if (!out || outsz == 0) return 2;
    long days = waste_days_until(date);
    if (days == 0)      snprintf(out, outsz, "%s", tr("Vandaag", "Today"));
    else if (days == 1) snprintf(out, outsz, "%s", tr("Morgen", "Tomorrow"));
    else {
        int y = 0, m = 0, d = 0;
        if (!date || sscanf(date, "%4d-%2d-%2d", &y, &m, &d) != 3) {
            snprintf(out, outsz, "--");
            return 2;
        }
        struct tm t = {0};
        t.tm_year = y - 1900; t.tm_mon = m - 1; t.tm_mday = d;
        t.tm_hour = 12; t.tm_isdst = -1;
        mktime(&t);                                  /* fills in the day of the week */
        i18n_date_short(out, (int)outsz, &t);
    }
    return days == 0 ? 0 : days == 1 ? 1 : 2;
}

static void shorten_single_stream(const char * in, char * out, size_t outsz) {
    if (!in || !out || outsz == 0) return;
    out[0] = 0;

    while (*in == ' ') in++;
    if (!strncasecmp(in, "Afval ", 6)) in += 6;
    while (*in == ' ') in++;

    char lower[80];
    size_t len = 0;
    while (in[len] && len < sizeof(lower) - 1) {
        lower[len] = (char)tolower((unsigned char)in[len]);
        len++;
    }
    lower[len] = 0;
    while (len > 0 && lower[len - 1] == ' ') {
        lower[--len] = 0;
    }

    if (strstr(lower, "groente") || strstr(lower, "gft") || strstr(lower, "tuin")) {
        snprintf(out, outsz, "GFT");
    } else if (strstr(lower, "pmd") || strstr(lower, "pbd") ||
               strstr(lower, "drank") || strstr(lower, "blik") ||
               strstr(lower, "metaal") || strstr(lower, "verpakk") ||
               !strcmp(lower, "plastic/metaal/drankpakken") ||
               strstr(lower, "plastic")) {         /* also "Plastic," when a long "A+B" label was cut */
        snprintf(out, outsz, "PMD");
    } else if (strstr(lower, "papier") || strstr(lower, "karton")) {
        snprintf(out, outsz, "%s", tr("Papier", "Paper"));
    } else if (strstr(lower, "rest")) {
        snprintf(out, outsz, "%s", tr("Restafval", "General waste"));
    } else if (strstr(lower, "textiel")) {
        snprintf(out, outsz, "%s", tr("Textiel", "Textile"));
    } else if (strstr(lower, "kerst")) {
        snprintf(out, outsz, "%s", tr("Kerstbomen", "Christmas trees"));
    } else if (strstr(lower, "glas")) {
        snprintf(out, outsz, "%s", tr("Glas", "Glass"));
    } else if (strstr(lower, "grof") || strstr(lower, "grote")) {
        snprintf(out, outsz, "%s", tr("Grof vuil", "Bulky waste"));
    } else if (strstr(lower, "chemi") || strstr(lower, "kca")) {
        snprintf(out, outsz, "%s", tr("Chemisch", "Chemical"));
    } else {
        snprintf(out, outsz, "%s", in);
        size_t n = strlen(out);
        while (n > 0 && out[n - 1] == ' ') out[--n] = 0;
    }
}

void waste_shorten_label(const char * in, char * out, size_t outsz) {
    if (!in || !out || outsz == 0) return;
    out[0] = 0;

    char copy[128];
    snprintf(copy, sizeof copy, "%s", in);

    char * plus = strchr(copy, '+');
    if (plus) {
        *plus = 0;
        char part1[40] = "", part2[40] = "";
        shorten_single_stream(copy, part1, sizeof part1);
        shorten_single_stream(plus + 1, part2, sizeof part2);
        snprintf(out, outsz, "%s + %s", part1, part2);
    } else {
        shorten_single_stream(copy, out, outsz);
    }
}

/* Up to max_n soonest UPCOMING pickup dates within `lead_days`, grouping the
 * still-upcoming types collected on each date (a type drops off once its
 * per-type cutoff time passes on the pickup day). Used by the home and waste
 * tiles and the web app (the dim screen has its own window:
 * waste_get_dim_pickup). Returns count filled. */
int waste_next_n_windowed(int lead_days, waste_pickup_t * out, int max_n) {
    for (int i = 0; i < max_n; i++) { out[i].date[0] = 0; out[i].labels[0] = 0; }
    int filled = 0;
    char prev[16] = "0000-00-00";
    while (filled < max_n) {
        /* soonest date strictly after `prev` with a still-upcoming type in window */
        char best[16] = "9999-99-99"; int have = 0;
        for (int i = 0; i < WASTE_TYPES; i++) {
            const char * d  = waste_state.items[i].date;
            const char * lb = waste_state.items[i].label;
            if (!d[0] || strcmp(d, prev) <= 0) continue;
            if (waste_secs_until(d, lb) < 0)        continue;  /* past its cutoff */
            if (waste_days_until(d) > lead_days)    continue;  /* beyond window   */
            if (strcmp(d, best) < 0) { snprintf(best, sizeof best, "%s", d); have = 1; }
        }
        if (!have) break;
        snprintf(out[filled].date, sizeof out[filled].date, "%s", best);
        for (int i = 0; i < WASTE_TYPES; i++) {
            const char * d  = waste_state.items[i].date;
            const char * lb = waste_state.items[i].label;
            if (strcmp(d, best) != 0) continue;
            if (waste_secs_until(d, lb) < 0) continue;        /* skip already-past types */
            if (out[filled].labels[0])
                strncat(out[filled].labels, "+",
                        sizeof out[filled].labels - strlen(out[filled].labels) - 1);
            strncat(out[filled].labels, lb,
                    sizeof out[filled].labels - strlen(out[filled].labels) - 1);
        }
        snprintf(prev, sizeof prev, "%s", best);
        filled++;
    }
    return filled;
}

int waste_dim_window_status(const char * date, int lead_days, int alert_hour) {
    if (!date || !date[0]) return -1;
    if (alert_hour < 0) alert_hour = 0;
    if (alert_hour > 23) alert_hour = 23;

    struct tm t_end = {0};
    t_end.tm_year = atoi(date)     - 1900;
    t_end.tm_mon  = atoi(date + 5) - 1;
    t_end.tm_mday = atoi(date + 8);
    t_end.tm_hour = alert_hour;
    t_end.tm_min  = 0;
    t_end.tm_sec  = 0;
    t_end.tm_isdst = -1;
    time_t end_time = mktime(&t_end);
    if (end_time == (time_t)-1) return -1;

    time_t now = time(NULL);
    if (now >= end_time) return -1; /* expired */

    if (lead_days <= 0) return 1; /* filter off: active until cutoff hour on pickup day */

    struct tm t_start = t_end;
    t_start.tm_mday -= lead_days;
    t_start.tm_isdst = -1;
    time_t start_time = mktime(&t_start);
    if (start_time == (time_t)-1) return -1;

    if (now >= start_time) return 1; /* within window */

    return 0; /* too early */
}

int waste_get_dim_pickup(waste_pickup_t * out, int lead_days, int alert_hour) {
    if (out) { out->date[0] = 0; out->labels[0] = 0; }
    if (!out) return 0;

    char best[16] = "9999-99-99";
    int found = 0;

    for (int i = 0; i < WASTE_TYPES; i++) {
        const char * d = waste_state.items[i].date;
        if (!d[0]) continue;
        int st = waste_dim_window_status(d, lead_days, alert_hour);
        if (st == -1) continue; /* past its cutoff hour */
        if (strcmp(d, best) < 0) {
            snprintf(best, sizeof best, "%s", d);
            found = 1;
        }
    }

    if (!found) return 0;

    if (waste_dim_window_status(best, lead_days, alert_hour) != 1) {
        return 0;
    }

    snprintf(out->date, sizeof out->date, "%s", best);
    for (int i = 0; i < WASTE_TYPES; i++) {
        if (strcmp(waste_state.items[i].date, best) == 0) {
            if (out->labels[0]) {
                strncat(out->labels, "+", sizeof out->labels - strlen(out->labels) - 1);
            }
            strncat(out->labels, waste_state.items[i].label,
                    sizeof out->labels - strlen(out->labels) - 1);
        }
    }
    return 1;
}

/* ---- generic ICS provider (prezero / cyclus / dar / cranendonck / katwijk /
 * any provider that exposes a downloadable .ics calendar). One parser handles
 * them all: walk VEVENTs, take DTSTART (date) + SUMMARY (waste type); new_done()
 * then shows the kinds that are on. ---- */
static void ymd_today(char * out, int sz) {
    time_t now = time(NULL);
    struct tm tm; localtime_r(&now, &tm);
    strftime(out, sz, "%Y-%m-%d", &tm);
}

static void ics_label_from_uid(const char * uid, char * out, size_t outsz) {
    if (outsz) out[0] = 0;
    if (!uid || !uid[0] || !out || outsz == 0) return;

    const char * type = strrchr(uid, '-');
    type = type ? type + 1 : uid;

    char t[32];
    size_t n = 0;
    while (type[n] && type[n] != '\r' && type[n] != '\n' &&
           type[n] != '@' && n < sizeof(t) - 1) {
        unsigned char c = (unsigned char)type[n];
        t[n] = (char)tolower(c);
        n++;
    }
    t[n] = 0;

    if (strcmp(t, "pmd") == 0) {
        snprintf(out, outsz, "PMD");
    } else if (strcmp(t, "gft") == 0) {
        snprintf(out, outsz, "GFT");
    } else if (strcmp(t, "restafval") == 0 || strcmp(t, "rest") == 0) {
        snprintf(out, outsz, "Restafval");
    } else if (strcmp(t, "papier") == 0 || strcmp(t, "paper") == 0) {
        snprintf(out, outsz, "Papier");
    }
}

static int waste_ev_cmp(const void * a, const void * b) {
    const waste_event_t * ea = (const waste_event_t *)a;
    const waste_event_t * eb = (const waste_event_t *)b;
    int c = strcmp(ea->date, eb->date);
    if (c != 0) return c;
    return strcmp(ea->label, eb->label);
}

/* Generic ICS parse: the calendar's own SUMMARY text is the waste-type label,
 * so it works for any municipality (HVC, mijnafvalwijzer, Ximmio, …) regardless
 * of how they name their streams. Without an upcoming date in it the dates from
 * before stay. */
static int parse_ics(const char * body) {
    char today[16]; ymd_today(today, sizeof today);
    s_new_n = 0;
    const char * p = body;
    while ((p = strstr(p, "BEGIN:VEVENT")) != NULL) {
        const char * end = strstr(p, "END:VEVENT");
        const char * evend = end ? end : p + strlen(p);

        /* DTSTART → first run of 8 digits (YYYYMMDD), even inside
         * "DTSTART;VALUE=DATE:20260521" or "DTSTART:20260521T070000Z". */
        char date[16] = "";
        const char * d = strstr(p, "DTSTART");
        if (d && d < evend) {
            for (const char * q = d; *q && q < evend; q++) {
                if (isdigit((unsigned char)*q)) {
                    int n = 0; char buf[9];
                    for (const char * r = q; n < 8 && isdigit((unsigned char)*r); r++) buf[n++] = *r;
                    if (n == 8)
                        snprintf(date, sizeof date, "%.4s-%.2s-%.2s", buf, buf + 4, buf + 6);
                    break;
                }
            }
        }

        /* SUMMARY → label (raw text, trimmed of trailing CR/LF). */
        char label[40] = "";
        const char * s = strstr(p, "SUMMARY");
        if (s && s < evend) {
            const char * c = strchr(s, ':');
            if (c) {
                int n = 0; c++;
                /* Unescape ICS text: "\," → "," , "\;" → ";" , "\\" → "\" , "\n" → space. */
                while (*c && *c != '\r' && *c != '\n' && n < (int)sizeof(label) - 1) {
                    if (*c == '\\' && c[1]) {
                        c++;
                        label[n++] = (*c == 'n' || *c == 'N') ? ' ' : *c;
                        c++;
                    } else {
                        label[n++] = *c++;
                    }
                }
                label[n] = 0;
            }
        }

        /* Prefer short type names from UID when present, e.g.
         * UID:2026-34-pmd -> PMD. Some ICS feeds have very long SUMMARY
         * strings that are poor UI labels but stable, compact UIDs. */
        {
            char uid[80] = "";
            char uid_label[40] = "";
            const char * u = strstr(p, "UID");
            if (u && u < evend) {
                const char * c = strchr(u, ':');
                if (c) {
                    int n = 0; c++;
                    while (*c && *c != '\r' && *c != '\n' &&
                           n < (int)sizeof(uid) - 1)
                        uid[n++] = *c++;
                    uid[n] = 0;
                    ics_label_from_uid(uid, uid_label, sizeof uid_label);
                    if (uid_label[0])
                        snprintf(label, sizeof label, "%s", uid_label);
                }
            }
        }

        if (strcmp(date, today) >= 0) new_add(date, label);
        p = evend + 1;
    }
    if (!s_new_n) return -1;
    new_done();
    return 0;
}

static int fetch_ics(void) {
    if (!settings.waste_ics_url[0]) return -1;
    static char body[300 * 1024];
    /* file:///path → read directly (e.g. a Python/cron job writes the ICS) */
    if (strncmp(settings.waste_ics_url, "file://", 7) == 0) {
        FILE * f = fopen(settings.waste_ics_url + 7, "r");
        if (!f) return -1;
        size_t n = fread(body, 1, sizeof body - 1, f);
        body[n] = 0; fclose(f);
    } else {
        if (http_fetch(settings.waste_ics_url, body, sizeof body) != 0) return -1;
    }
    if (!strstr(body, "VEVENT")) return -1;
    return parse_ics(body);
}

/* 1 once this Toon has dates of its own (the saved answer or its own fetch). A client Toon
 * with its own address then keeps them: the master's short list must not replace them. */
static volatile int g_own_dates = 0;
int waste_own_dates(void) { return g_own_dates; }

/* The plugin's answer. It is written next to the final file and only renamed
 * over it after it parsed, so a failed fetch no longer destroys the last good
 * dates (they are shown again at the next start: waste_show_saved). */
#define WASTE_ICS      "/mnt/data/wastedates.ics"
#define WASTE_ICS_NEW  "/mnt/data/wastedates.ics.new"
static char g_ics_body[300 * 1024];

/* Provider-plugin path: run the wastefetch helper (embedded QuickJS runs the
 * real ToonSoftwareCollective provider script) → normalized ICS → parse_ics.
 * This is the full stock-app mimic; covers all ~42 providers. */
static int fetch_plugin(void) {
    if (!settings.waste_plugin[0] || strcmp(settings.waste_plugin, "0") == 0) return -1;
    if (access("/mnt/data/wastefetch", X_OK) != 0) {
        fprintf(stderr, "[waste] error: /mnt/data/wastefetch is missing or not executable\n");
        return -1;
    }
    unlink(WASTE_ICS_NEW);
    /* Every argument is shell-quoted: street/city legitimately contain a '
     * ('s-Hertogenbosch, 's-Gravenhage) and all of them come from settings. */
    const char * argv_src[7] = {
        settings.waste_plugin, settings.waste_postcode, settings.waste_housenr,
        settings.waste_icsid, settings.waste_street, settings.waste_city,
        settings.waste_ics_url };
    char q[7][300];
    for (int i = 0; i < 7; i++)
        if (!sh_quote(q[i], sizeof q[i], argv_src[i])) return -1;
    char cmd[2400];
    snprintf(cmd, sizeof cmd,
        "/mnt/data/wastefetch %s %s %s %s %s %s %s "
        WASTE_ICS_NEW " >/tmp/wastefetch.log 2>&1",
        q[0], q[1], q[2], q[3], q[4], q[5], q[6]);
    int rc = bg_system(cmd);
    /* Log the output so the one-shot fetch can be debugged on-device without recompiling */
    FILE * f = fopen("/tmp/wastefetch.log", "r");
    if (f) {
        char line[256];
        if (fgets(line, sizeof line, f))
            fprintf(stderr, "[waste] wastefetch (rc=%d): %s", rc, line);
        fclose(f);
    }
    if (rc != 0) return -1;
    f = fopen(WASTE_ICS_NEW, "r");
    if (!f) return -1;
    char * body = g_ics_body;
    size_t n = fread(body, 1, sizeof g_ics_body - 1, f);
    body[n] = 0; fclose(f);
    if (!strstr(body, "VEVENT")) { unlink(WASTE_ICS_NEW); return -1; }
    int pr = parse_ics(body);
    if (pr == 0) rename(WASTE_ICS_NEW, WASTE_ICS);       /* now it is the saved answer */
    else unlink(WASTE_ICS_NEW);
    return pr;
}

/* A start of toonui: show the dates of the last good fetch at once. Only the
 * provider-plugin path writes that file. Past dates are skipped by parse_ics. */
static int waste_has_address(void);
waste_fetch_status_t waste_fetch_status;
int waste_has_source(void) { return waste_has_address(); }
static void waste_show_saved(void) {
    if (!settings.waste_plugin[0] || strcmp(settings.waste_plugin, "0") == 0) return;
    if (!waste_has_address()) return;
    FILE * f = fopen(WASTE_ICS, "r");
    if (!f) return;
    size_t n = fread(g_ics_body, 1, sizeof g_ics_body - 1, f);
    g_ics_body[n] = 0; fclose(f);
    if (strstr(g_ics_body, "VEVENT") && parse_ics(g_ics_body) == 0) {
        waste_state.connected = 1;
        g_own_dates = 1;
        fprintf(stderr, "[waste] dates from the saved answer\n");
    }
}

/* An address (or calendar) to fetch for. The provider plugin has a default
 * (waste_plugin=33), so "a plugin is set" alone says nothing: without a
 * postcode, ICS id, street or iCal URL every provider fails, and the old
 * loop then retried every 10 s forever (JS errors in the log each round). */
static int waste_has_address(void) {
    return settings.waste_postcode[0] || settings.waste_icsid[0] ||
           settings.waste_street[0] || settings.waste_ics_url[0];
}

static int is_waste_configured(void) {
    if (settings.waste_plugin[0] && strcmp(settings.waste_plugin, "0") != 0) return 1;
    if (settings.waste_ics_url[0]) return 1;
    if (settings.waste_postcode[0] && settings.waste_housenr[0]) return 1;
    if (access(CFG_PATH, R_OK) == 0) return 1;
    return 0;
}

static void * waste_thread(void * arg) {
    (void)arg;
    bg_thread_begin(BG_PRIO_WASTE);                   /* fetches one at a time, niced (bgjob.h) */
    waste_show_saved();                  /* the dates from the last fetch, at once */
    sleep(20);                           /* WiFi settles; rain, weather and calendar go first */
    int idle_logged = 0;
    while (1) {
        int ok = 0;
        if (!waste_has_address()) {
            /* Nothing to look up: wait for a settings save (wake_fetch). */
            if (!idle_logged) {
                fprintf(stderr, "[waste] no postcode / address set — not fetching until it is\n");
                idle_logged = 1;
            }
            waste_state.connected = 0;
            g_own_dates = 0;                 /* address cleared: a client shows the master's dates again */
            if (s_raw_n) {
                pthread_mutex_lock(&s_raw_mtx);
                s_raw_n = 0; s_kinds_gen++;
                pthread_mutex_unlock(&s_raw_mtx);
            }
            for (int s = 0; s < 60 && !waste_state.wake_fetch; s++) sleep(1);
            waste_state.wake_fetch = 0;
            continue;
        }
        idle_logged = 0;
        waste_fetch_status.fetching = 1;
        /* Provider plugin (full stock-app mimic) wins when configured; then a
         * direct iCal URL; then the legacy HVC postcode lookup. */
        if (settings.waste_plugin[0] && strcmp(settings.waste_plugin, "0") != 0) {
            ok = (fetch_plugin() == 0);
        } else if (settings.waste_ics_url[0]) {
            ok = (fetch_ics() == 0);
        } else {
            char pc[16], huis[8];
            if (read_config(pc, sizeof(pc), huis, sizeof(huis)) == 0 &&
                fetch_bag_id(pc, huis) == 0 &&
                fetch_afvalstromen() == 0)
                ok = 1;
        }
        /* A failed fetch (provider down, network not up yet) keeps the dates this Toon already
         * has (the saved answer, or the last fetch): the tile went to "..." while the dates were
         * still good and the waste screen still listed them (field report on 1.0.42). */
        waste_kind_row_t kr[1];
        int have = waste_kinds(kr, 1) > 0;       /* also with every kind switched off */
        if (!ok && s_raw_n) {                    /* the days that went by drop out, the later ones come up */
            pthread_mutex_lock(&s_raw_mtx);
            show_locked();
            pthread_mutex_unlock(&s_raw_mtx);
        }
        waste_state.connected = ok || (g_own_dates && have);
        if (ok) g_own_dates = 1;
        waste_fetch_status.last_result = ok ? 1 : 2;
        if (ok) waste_fetch_status.last_ok_epoch = (long)time(NULL);
        waste_fetch_status.fetching = 0;
        if (!ok) fprintf(stderr, "[waste] fetch failed%s\n", waste_state.connected ? ": the dates from before stay" : "");
        if (ok)
            fprintf(stderr, "[waste] %s=%s %s=%s %s=%s %s=%s\n",
                    waste_state.items[0].label, waste_state.items[0].date,
                    waste_state.items[1].label, waste_state.items[1].date,
                    waste_state.items[2].label, waste_state.items[2].date,
                    waste_state.items[3].label, waste_state.items[3].date);

        /* If waste fetch failed (e.g. WiFi still connecting on boot), retry
         * soon rather than sleeping 4 hours - but back off (10 s, 20 s, 40 s,
         * ... up to 30 min) so a fetch that keeps failing does not hit the
         * provider every 10 s (e.g. a wrong address, or a data partition
         * the helper cannot write to). A settings save resets it. */
        static int fail_wait = 0;
        if (!ok && is_waste_configured()) {             /* retry on the fetch itself, also with old dates shown */
            fail_wait = fail_wait ? fail_wait * 2 : 10;
            if (fail_wait > 30 * 60) fail_wait = 30 * 60;
            for (int s = 0; s < fail_wait && !waste_state.wake_fetch; s++)
                sleep(1);
            if (waste_state.wake_fetch) fail_wait = 0;
            waste_state.wake_fetch = 0;
            continue;
        }
        fail_wait = 0;

        /* Sleep in 10 s steps so a settings-save wake_fetch arrives quickly. */
        for (int s = 0; s < 4 * 60 * 60 && !waste_state.wake_fetch; s += 10)
            sleep(10);
        waste_state.wake_fetch = 0;
    }
    return NULL;
}

/* Something to fetch for: dim-waste on or any address/ICS source. (Not
 * is_waste_configured(): waste_plugin has a default, so that is always true
 * and an unconfigured Toon would retry every 10 s.) */
static int waste_wanted(void) {
    return settings.show_dim_waste || settings.waste_postcode[0] || settings.waste_icsid[0] ||
           settings.waste_street[0] || settings.waste_ics_url[0];
}

static pthread_mutex_t s_waste_start_mtx = PTHREAD_MUTEX_INITIALIZER;
static int s_waste_started = 0;

int waste_start(void) {
    pthread_mutex_lock(&s_waste_start_mtx);
    int rc = 0;
    if (!s_waste_started) {
        pthread_t th;
        if (pthread_create(&th, NULL, waste_thread, NULL) != 0) rc = -1;
        else { pthread_detach(th); s_waste_started = 1; }
    }
    pthread_mutex_unlock(&s_waste_start_mtx);
    return rc;
}

/* Start the fetcher once something is configured, or wake it to re-fetch
 * now. Called from the waste settings (device + web) after a save. */
void waste_ensure_started(void) {
    if (!waste_wanted()) return;
    if (waste_has_address()) waste_fetch_status.fetching = 1;     /* the Afval window shows "Ophalen..." at once */
    if (s_waste_started) waste_state.wake_fetch = 1;
    else waste_start();
}
