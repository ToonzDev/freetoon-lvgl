/*
 * daytemp: daily outdoor temperatures for the gas figure, see daytemp.h.
 *
 * Threading: a short-lived worker does the file and the network; at most one at a time (S.busy). Everything
 * shared is in S, under g_mtx, which is never held during a fetch or a file write.
 *
 * In the browser there are no threads and no other servers: daytemp_want() asks the Toon that serves the page.
 *
 * The copy, <data dir>/freetoon_daytemp.txt:
 *   freetoon-daytemp 1 <station> <lat> <lon> <name>      the station, and the place it was picked for
 *   daytemp 1 260 20160101 4012 ... end                  the server's file as it came
 */
#include "daytemp.h"
#include "bgjob.h"
#include "http.h"
#include "weather.h"
#ifdef WASM_BUILD
#include "stats.h"            /* stats_web_get() */
#endif
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define BASE_URL    "http://158.178.156.110/freetoon/daytemp/"
#define LIST_MAX    8192
#define FILE_MAX    32768         /* DD_MAX_DAYS values of at most 5 characters, and the head */
#define TIMEOUT_S   20
#define KNMI_LAG    2             /* KNMI is two days behind: a copy up to then is up to date */
#define AGAIN_S     3600          /* nothing newer on the server: ask again after this */
#define RETRY_S     60            /* the try failed */
#define CLOCK_SET   1767225600L   /* 1 Jan 2026: before that the Toon's clock has not been set yet */

static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;
static struct {
    daytemp_state_t state;
    int    busy, loaded;          /* loaded: the copy on flash has been looked at */
    int    placed;                /* lat, lon: the place that `station` (or "too far") is for */
    double lat, lon;
    int    station, first, n;
    char   name[40];
    short  t[DD_MAX_DAYS];
    long   tried;                 /* the last fetch */
    int    ok;                    /* it went well */
    unsigned version, data;       /* data: only the temperatures themselves */
} S;

static const char * base_url = BASE_URL;
#ifdef SIM
static double sim_lat, sim_lon;
void daytemp_sim(const char * url, double lat, double lon) { base_url = url; sim_lat = lat; sim_lon = lon; }
#endif

static void place(double * lat, double * lon) {
#ifdef SIM
    if (sim_lat != 0) { *lat = sim_lat; *lon = sim_lon; return; }
#endif
    weather_get_lat_lon(lat, lon);
}

/* ---- picking the station ---- */
int daytemp_pick(const char * list, double lat, double lon, int keep, int * station, char * name, int namesz) {
    static const char MAGIC[] = "daytemp-stations 1 ";
    if (!list || strncmp(list, MAGIC, sizeof MAGIC - 1) != 0) return -1;
    const char * p = list + sizeof MAGIC - 1;
    char * e;
    long n = strtol(p, &e, 10);
    if (e == p || *e != '\n' || n < 1 || n > 1000) return -1;
    double best = (double)DAYTEMP_MAX_KM * DAYTEMP_MAX_KM;      /* km2: sqrt() is not in the Toons' symbol list */
    double kx = 111.3 * cos(lat * 0.017453293);                 /* km per degree of longitude, here */
    int found = 0, st = 0;
    const char * nm = NULL;
    for (p = e + 1; n > 0; n--) {
        const char * eol = strchr(p, '\n');
        if (!eol) return -1;
        long nr = strtol(p, &e, 10);
        if (e == p || nr < 1 || nr > 99999) return -1;
        double la = strtod(p = e, &e);
        if (e == p || !(la >= -90 && la <= 90)) return -1;
        double lo = strtod(p = e, &e);
        if (e == p || !(lo >= -180 && lo <= 180) || *e != ' ' || e + 1 >= eol) return -1;   /* no name: strtod went on */
        double dy = (la - lat) * 111.2, dx = (lo - lon) * kx, d2 = dx * dx + dy * dy;
        if (found < 2 && (nr == keep || d2 <= best)) {
            best = d2; st = (int)nr; nm = e + 1;
            found = nr == keep ? 2 : 1;
        }
        p = eol + 1;
    }
    if (strncmp(p, "end", 3) != 0) return -1;
    if (!found) return 0;
    *station = st;
    int k = 0;
    for (; k < namesz - 1 && (unsigned char)nm[k] >= ' '; k++) name[k] = nm[k];
    while (k > 0 && ((unsigned char)nm[k] & 0xC0) == 0x80) k--;  /* cut short: not in the middle of a character */
    name[k] = 0;
    return 1;
}

/* ---- the copy on flash ---- */
static void copy_path(char * out, size_t sz, const char * ext) {
    const char * d = getenv("TOONUI_DATA_DIR");
    if (!d || !*d) d = access("/mnt/data", W_OK) == 0 ? "/mnt/data" : ".";
    snprintf(out, sz, "%s/freetoon_daytemp.txt%s", d, ext);
}

static void copy_write(int station, double lat, double lon, const char * name, const char * text) {
    char path[256], tmp[256];
    copy_path(path, sizeof path, "");
    copy_path(tmp, sizeof tmp, ".tmp");
    FILE * f = fopen(tmp, "w");
    if (!f) { fprintf(stderr, "[daytemp] cannot write %s\n", tmp); return; }
    int bad = fprintf(f, "freetoon-daytemp 1 %d %.3f %.3f %s\n%s", station, lat, lon, name, text) < 0;
    bad |= fflush(f) != 0 || fsync(fileno(f)) != 0;
    bad |= fclose(f) != 0;
    if (bad || rename(tmp, path) != 0) {
        fprintf(stderr, "[daytemp] cannot write %s\n", path);
        unlink(tmp);
    }
}

/* Reads the copy into S. A copy that is not sound is as no copy: the next fetch replaces it. */
static void copy_read(char * buf, short * t) {
    char path[256], name[40] = "";
    copy_path(path, sizeof path, "");
    int n = -1, st = 0, st2 = 0, first = 0, at = 0;
    double lat = 0, lon = 0;
    FILE * f = fopen(path, "r");
    if (f) {
        buf[fread(buf, 1, FILE_MAX - 1, f)] = 0;
        fclose(f);
        char * nl = strchr(buf, '\n');
        if (nl && sscanf(buf, "freetoon-daytemp 1 %d %lf %lf %n", &st, &lat, &lon, &at) == 3 && at > 0 && buf + at < nl) {
            snprintf(name, sizeof name, "%.*s", (int)(nl - buf - at), buf + at);
            n = dd_parse_temps(nl + 1, t, DD_MAX_DAYS, &first, &st2);
            if (st2 != st) n = -1;
        }
        if (n < 0) fprintf(stderr, "[daytemp] %s is damaged: fetching it again\n", path);
    }
    pthread_mutex_lock(&g_mtx);
    S.loaded = 1;
    if (n > 0) {
        S.state = DAYTEMP_OK; S.placed = 1; S.lat = lat; S.lon = lon;
        S.station = st; S.first = first; S.n = n;
        memcpy(S.name, name, sizeof S.name);
        memcpy(S.t, t, (size_t)n * sizeof *t);
        S.version++; S.data++;
    }
    pthread_mutex_unlock(&g_mtx);
}

/* ---- the worker ---- */
/* The same place, give or take 2 km: the forecast's idea of a town differs a little from the user's Lat/Lon. */
static int same_place(double lat, double lon) {
    return S.placed && fabs(S.lat - lat) < 0.02 && fabs(S.lon - lon) < 0.03;
}

/* Is a fetch useful now? g_mtx held. */
static int due(double lat, double lon) {
    long now = (long)time(NULL);
    if (now < CLOCK_SET) return 0;
    long since = now - S.tried;
    int moved = !same_place(lat, lon);
    if (S.tried && since >= 0 && since < (S.ok && !moved ? AGAIN_S : RETRY_S)) return 0;
    return moved || !S.n || S.first + S.n - 1 < now / 86400 - KNMI_LAG;       /* first + n - 1: the newest day */
}

static void finish(daytemp_state_t st, int ok) {
    pthread_mutex_lock(&g_mtx);
    if (S.state != st) S.version++;
    S.state = st;
    S.ok = ok;
    pthread_mutex_unlock(&g_mtx);
}

static void refresh(char * buf, short * t) {
    pthread_mutex_lock(&g_mtx);
    int loaded = S.loaded;
    pthread_mutex_unlock(&g_mtx);
    if (!loaded) copy_read(buf, t);

    double lat = 0, lon = 0;
    place(&lat, &lon);
    if (lat == 0 && lon == 0) {                                  /* the weather has not answered yet: next time */
        pthread_mutex_lock(&g_mtx);
        int have = S.n > 0;
        pthread_mutex_unlock(&g_mtx);
        if (!have) finish(DAYTEMP_NO_PLACE, 0);
        return;
    }
    pthread_mutex_lock(&g_mtx);
    int go = due(lat, lon), keep = same_place(lat, lon) ? S.station : 0;
    if (go) S.tried = (long)time(NULL);
    pthread_mutex_unlock(&g_mtx);
    if (!go) return;

    char url[160], name[40];
    int st = 0, st2 = 0, first = 0;
    snprintf(url, sizeof url, "%sstations.txt", base_url);
    int r = http_fetch_to(url, buf, LIST_MAX, TIMEOUT_S) == 0 ? daytemp_pick(buf, lat, lon, keep, &st, name, sizeof name) : -1;
    if (r < 0) { fprintf(stderr, "[daytemp] no station list\n"); finish(DAYTEMP_FAILED, 0); return; }
    if (r == 0) {
        pthread_mutex_lock(&g_mtx);
        S.placed = 1; S.lat = lat; S.lon = lon;
        S.station = S.n = 0; S.name[0] = 0;
        S.version++; S.data++;
        pthread_mutex_unlock(&g_mtx);
        finish(DAYTEMP_TOO_FAR, 1);
        return;
    }
    snprintf(url, sizeof url, "%s%d.txt", base_url, st);
    int n = http_fetch_to(url, buf, FILE_MAX, TIMEOUT_S) == 0 ? dd_parse_temps(buf, t, DD_MAX_DAYS, &first, &st2) : -1;
    if (n < 0 || st2 != st || first + n > (long)time(NULL) / 86400 + 1) {     /* or days that are still to come */
        fprintf(stderr, "[daytemp] station %d: no sound file\n", st);
        finish(DAYTEMP_FAILED, 0);
        return;
    }
    pthread_mutex_lock(&g_mtx);
    int moved = !same_place(lat, lon);
    int older = S.station == st && first + n < S.first + S.n;                 /* the server went back: keep ours */
    int news = !older && (S.station != st || S.first != first || S.n != n || memcmp(S.t, t, (size_t)n * sizeof *t) != 0);
    if (moved) { S.placed = 1; S.lat = lat; S.lon = lon; }
    if (news) {
        S.station = st; S.first = first; S.n = n;
        memcpy(S.name, name, sizeof S.name);
        memcpy(S.t, t, (size_t)n * sizeof *t);
        S.version++; S.data++;
    }
    lat = S.lat; lon = S.lon;
    pthread_mutex_unlock(&g_mtx);
    if (news || (moved && !older)) copy_write(st, lat, lon, name, buf);
    if (news) fprintf(stderr, "[daytemp] station %d (%s): %d days\n", st, name, n);
    finish(DAYTEMP_OK, 1);
}

static void * worker(void * arg) {
    (void)arg;
    bg_thread_begin(BG_PRIO_USER);                               /* a screen is waiting for it */
    char * buf = malloc(FILE_MAX);
    short * t = malloc(DD_MAX_DAYS * sizeof *t);
    if (buf && t) refresh(buf, t);
    free(buf);
    free(t);
    pthread_mutex_lock(&g_mtx);
    S.busy = 0;
    S.version++;
    pthread_mutex_unlock(&g_mtx);
    return NULL;
}

/* ---- for the web version ---- */
int daytemp_text(char * out, size_t sz) {
    pthread_mutex_lock(&g_mtx);
    size_t l = (size_t)snprintf(out, sz, "daytemp-toon 1 %d %d %d %s\n", (int)S.state, S.busy, S.station, S.name[0] ? S.name : "-");
    if (S.n) {
        int y, m, d;
        dd_date(S.first, &y, &m, &d);
        if (l < sz) l += (size_t)snprintf(out + l, sz - l, "daytemp 1 %d %04d%02d%02d %d\n", S.station, y, m, d, S.n);
        for (int i = 0; i < S.n && l < sz; i++) {
            char sep = i % 30 == 29 || i == S.n - 1 ? '\n' : ' ';
            if (S.t[i] == DD_NO_TEMP) l += (size_t)snprintf(out + l, sz - l, "-%c", sep);
            else                      l += (size_t)snprintf(out + l, sz - l, "%d%c", S.t[i], sep);
        }
        if (l < sz) l += (size_t)snprintf(out + l, sz - l, "end\n");
    }
    pthread_mutex_unlock(&g_mtx);
    return l < sz ? (int)l : -1;
}

int daytemp_from_text(const char * text) {
    int state = -1, busy = 0, st = 0, st2 = 0, first = 0, at = 0, n = 0;
    const char * nl = strchr(text, '\n');
    if (!nl || sscanf(text, "daytemp-toon 1 %d %d %d %n", &state, &busy, &st, &at) != 3 || at <= 0 || text + at >= nl ||
        state < DAYTEMP_NONE || state > DAYTEMP_FAILED) return -1;
    short * t = malloc(DD_MAX_DAYS * sizeof *t);
    if (!t) return -1;
    if (nl[1]) {
        n = dd_parse_temps(nl + 1, t, DD_MAX_DAYS, &first, &st2);
        if (n < 0 || st2 != st) { free(t); return -1; }
    }
    pthread_mutex_lock(&g_mtx);
    if (S.station != st || S.first != first || S.n != n || (n && memcmp(S.t, t, (size_t)n * sizeof *t) != 0)) S.data++;
    S.version++;
    S.state = (daytemp_state_t)state;
    S.busy = busy != 0;
    S.station = st; S.first = first; S.n = n;
    snprintf(S.name, sizeof S.name, "%.*s", (int)(nl - text - at), text + at);
    memcpy(S.t, t, (size_t)n * sizeof *t);
    pthread_mutex_unlock(&g_mtx);
    free(t);
    return 0;
}

#ifdef WASM_BUILD
#define POLL_S 2                  /* the Toon is still fetching them */
static void want_web(void) {
    long now = (long)time(NULL), since = now - S.tried;
    int wait = S.busy || S.state == DAYTEMP_NONE ? POLL_S : S.state == DAYTEMP_OK || S.state == DAYTEMP_TOO_FAR ? AGAIN_S : RETRY_S;
    if (S.tried && since >= 0 && since < wait) return;
    S.tried = now;
    char * buf = malloc(DAYTEMP_TEXT_MAX);
    if (!buf) return;
    if (stats_web_get("/api/daytemp", buf, DAYTEMP_TEXT_MAX) != 0 || daytemp_from_text(buf) != 0) {
        S.busy = 0;
        finish(DAYTEMP_FAILED, 0);                 /* a Toon with an older FreeToon, or switched off */
    }
    free(buf);
}
#endif

void daytemp_want(void) {
#ifdef WASM_BUILD
    want_web();
#else
    double lat = 0, lon = 0;
    place(&lat, &lon);
    pthread_mutex_lock(&g_mtx);
    int go = !S.busy && (!S.loaded || ((lat != 0 || lon != 0) && due(lat, lon)));
    if (go) { S.busy = 1; S.version++; }
    pthread_mutex_unlock(&g_mtx);
    if (!go) return;
    pthread_t th;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&at, 256 * 1024);
    if (pthread_create(&th, &at, worker, NULL) != 0) {
        fprintf(stderr, "[daytemp] worker thread failed\n");
        pthread_mutex_lock(&g_mtx);
        S.busy = 0;
        pthread_mutex_unlock(&g_mtx);
    }
    pthread_attr_destroy(&at);
#endif
}

void daytemp_get(daytemp_t * out, short * buf) {
    pthread_mutex_lock(&g_mtx);
    out->state = S.state;
    out->busy = S.busy;
    out->station = S.station;
    memcpy(out->name, S.name, sizeof out->name);
    out->data = S.data;
    if (buf) memcpy(buf, S.t, (size_t)S.n * sizeof *buf);
    out->temps = (dd_temps_t){ S.first, S.n, buf };
    pthread_mutex_unlock(&g_mtx);
}

unsigned daytemp_version(void) {
    pthread_mutex_lock(&g_mtx);
    unsigned v = S.version;
    pthread_mutex_unlock(&g_mtx);
    return v;
}
