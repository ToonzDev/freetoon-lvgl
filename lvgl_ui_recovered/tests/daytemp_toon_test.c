/* Host test of daytemp.c: choosing the station, fetching, checking and keeping the daily temperatures, with a
 * made-up server and clock (-Dtime=fake_time).
 *   make test-daytemp-toon        also with ThreadSanitizer: make test-daytemp-toon-tsan */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static long now_s = 1798455600L;                       /* 28 Dec 2026, 11:00 UTC */
time_t fake_time(time_t * t) { long v = __atomic_load_n(&now_s, __ATOMIC_RELAXED); if (t) *t = v; return v; }
#define SET_NOW(v) __atomic_store_n(&now_s, (v), __ATOMIC_RELAXED)

#include "../src/daytemp.c"

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---- stubs ---- */
static double my_lat = 52.09, my_lon = 5.12;           /* Utrecht: De Bilt */
void weather_get_lat_lon(double * lat, double * lon) { *lat = my_lat; *lon = my_lon; }
void bg_thread_begin(int prio) { (void)prio; }

static const char * LIST = "daytemp-stations 1 4\n215 52.140 4.436 Voorschoten\n260 52.099 5.180 De Bilt\n"
                           "280 53.125 6.585 Groningen Airport Eelde\n380 50.905 5.762 Maastricht Airport\nend\n";
static const char * list_now, * file_now;              /* NULL: down; file_now "" = a good file */
static int asked, asked_nr, newest, warmer;            /* newest: the last day on the server */
int http_fetch_to(const char * url, char * out, size_t max, int timeout_s) {
    (void)timeout_s;
    const char * f = strrchr(url, '/') + 1;
    asked++;
    if (!strcmp(f, "stations.txt")) {
        if (!list_now) return -1;
        snprintf(out, max, "%s", list_now);
        return 0;
    }
    asked_nr = atoi(f);
    if (!file_now) return -1;
    if (*file_now) { snprintf(out, max, "%s", file_now); return 0; }
    int first = dd_day(2016, 1, 1), n = newest - first + 1;
    size_t l = (size_t)snprintf(out, max, "daytemp 1 %d 20160101 %d\n", asked_nr, n);
    for (int i = 0; i < n && l < max; i++) l += (size_t)snprintf(out + l, max - l, "%d%c", (i + asked_nr) % 200 - 50 + warmer, i % 30 == 29 ? '\n' : ' ');
    if (l < max) snprintf(out + l, max - l, "\nend\n");
    return 0;
}

static short B[DD_MAX_DAYS];
static daytemp_t G;
/* Ask as a screen does, wait for the worker, and look. Returns the number of requests. */
static int want(void) {
    asked = 0;
    daytemp_want();
    do { usleep(500); daytemp_get(&G, B); } while (G.busy);
    return asked;
}
static void restart(void) { memset(&S, 0, sizeof S); }   /* toonui starts again; the copy on flash stays */
static char dir[] = "/tmp/daytemp_test_XXXXXX";
static long fsize(const char * name) {
    char p[300];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE * f = fopen(p, "r");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long l = ftell(f);
    fclose(f);
    return l;
}
#define COPY "freetoon_daytemp.txt"
#define TODAY ((int)(now_s / 86400))
#define HOUR 3600L

static void test_pick(void) {
    int st = -7;
    char nm[40] = "x";
    CHECK(daytemp_pick(LIST, 52.09, 5.12, 0, &st, nm, sizeof nm) == 1 && st == 260 && !strcmp(nm, "De Bilt"), "Utrecht: %d %s", st, nm);
    CHECK(daytemp_pick(LIST, 52.07, 4.30, 0, &st, nm, sizeof nm) == 1 && st == 215, "Den Haag: %d", st);
    CHECK(daytemp_pick(LIST, 53.22, 6.57, 0, &st, nm, sizeof nm) == 1 && st == 280, "Groningen: %d", st);
    CHECK(daytemp_pick(LIST, 50.85, 5.69, 0, &st, nm, sizeof nm) == 1 && st == 380, "Maastricht: %d", st);
    CHECK(daytemp_pick(LIST, 52.12, 4.82, 0, &st, nm, sizeof nm) == 1 && st == 260, "Woerden, De Bilt is 25 km, Voorschoten 26: %d", st);
    CHECK(daytemp_pick(LIST, 52.12, 4.82, 215, &st, nm, sizeof nm) == 1 && st == 215, "keep the station we have: %d", st);
    CHECK(daytemp_pick(LIST, 52.12, 4.82, 391, &st, nm, sizeof nm) == 1 && st == 260, "ours is gone: the nearest");
    CHECK(daytemp_pick(LIST, 51.05, 3.72, 0, &st, nm, sizeof nm) == 0, "Gent is too far from these four");
    CHECK(daytemp_pick(LIST, 53.12, 5.52, 0, &st, nm, sizeof nm) == 1 && st == 280, "71 km");
    CHECK(daytemp_pick(LIST, 53.12, 5.42, 0, &st, nm, sizeof nm) == 0, "78 km");
    CHECK(daytemp_pick("daytemp-stations 1 1\n280 53.1 6.5 Gr\xc3\xb6ningen\nend\n", 53.1, 6.5, 0, &st, nm, 4) == 1 && !strcmp(nm, "Gr"), "a name cut inside a character: '%s'", nm);
    static const char * bad[] = { "", "<html>404</html>", "daytemp-stations 2 1\n260 52 5 A\nend\n", "daytemp-stations 1 0\nend\n",
        "daytemp-stations 1 2\n260 52.1 5.2 De Bilt\nend\n", "daytemp-stations 1 1\n260 52.1 5.2 De Bilt\n215 52.1 4.4 B\nend\n",
        "daytemp-stations 1 1\n260 52.1 5.2 De Bilt\n", "daytemp-stations 1 1\n260 52.1 5.2 De", "daytemp-stations 1 1\n260 52.1 5.2\nend\n",
        "daytemp-stations 1 1\n260 52.1 5.2 \nend\n", "daytemp-stations 1 1\n260 152.1 5.2 A\nend\n", "daytemp-stations 1 1\n260 nan 5.2 A\nend\n",
        "daytemp-stations 1 1\n-3 52.1 5.2 A\nend\n", "daytemp-stations 1 1\nDe Bilt\nend\n", "daytemp-stations 1 2\n260 52.1\n5.2 De Bilt\nend\n" };
    st = -7;
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) CHECK(daytemp_pick(bad[i], 52.09, 5.12, 0, &st, nm, sizeof nm) == -1 && st == -7, "bad list %u", i);
}

static void test_normal(void) {
    list_now = LIST; file_now = ""; newest = TODAY - 2;
    daytemp_get(&G, B);
    CHECK(G.state == DAYTEMP_NONE && G.temps.n == 0 && fsize(COPY) < 0, "nothing before a screen asks");
    unsigned v = daytemp_version();
    CHECK(want() == 2 && G.state == DAYTEMP_OK && G.station == 260 && !strcmp(G.name, "De Bilt"), "first time: %d %d %s", G.state, G.station, G.name);
    CHECK(G.temps.n == newest - dd_day(2016, 1, 1) + 1 && G.temps.first == dd_day(2016, 1, 1) && B[0] == 10, "%d days", G.temps.n);
    CHECK(v != daytemp_version(), "the screen hears of it");
    CHECK(fsize(COPY) > 10000 && fsize(COPY ".tmp") < 0, "the copy is there");
    v = daytemp_version();
    CHECK(want() == 0 && v == daytemp_version(), "up to date: no request");
    restart();
    CHECK(want() == 0 && G.state == DAYTEMP_OK && G.station == 260 && G.temps.n > 4000 && B[0] == 10 && !strcmp(G.name, "De Bilt"), "after a restart: from the copy, no request");

    /* the next day: the copy is a day behind. First the server has nothing newer, later it has */
    SET_NOW(now_s + 24 * HOUR);
    int n0 = G.temps.n;
    CHECK(want() == 2 && G.temps.n == n0 && G.state == DAYTEMP_OK, "asks, nothing newer");
    CHECK(want() == 0, "and does not ask again at once");
    SET_NOW(now_s + HOUR);
    newest = TODAY - 2; warmer = 3;                    /* KNMI corrected the lot */
    CHECK(want() == 2 && G.temps.n == n0 + 1 && B[0] == 13, "an hour later: one day more, corrections taken over");
    restart();
    CHECK(want() == 0 && G.temps.n == n0 + 1 && B[0] == 13, "and kept");
    warmer = 0;
}

static void test_trouble(void) {
    SET_NOW(now_s + 24 * HOUR);
    int n0 = G.temps.n;
    list_now = NULL;
    CHECK(want() == 1 && G.state == DAYTEMP_FAILED && G.temps.n == n0 && G.station == 260, "server down: the copy stays");
    CHECK(want() == 0, "no second try at once");
    SET_NOW(now_s + 61);
    list_now = LIST;
    static const char * bad[] = { "", "<html>502 Bad Gateway</html>", "daytemp 1 260 20160101 3\n1 2 3\n",
                                  "daytemp 1 215 20160101 3\n1 2 3\nend\n", "daytemp 1 260 20270501 3\n1 2 3\nend\n" };
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        file_now = i ? bad[i] : NULL;                  /* down, HTML, cut off, another station, days to come */
        CHECK(want() == 2 && G.state == DAYTEMP_FAILED && G.temps.n == n0, "bad file %u: state %d", i, G.state);
        SET_NOW(now_s + 61);
    }
    file_now = "";
    newest = TODAY - 40;
    CHECK(want() == 2 && G.state == DAYTEMP_OK && G.temps.n == n0, "a server that went back in time: ours stays");
    newest = TODAY - 2;
    SET_NOW(now_s + HOUR);
    CHECK(want() == 2 && G.temps.n == n0 + 1, "well again");

    /* a damaged copy */
    char p[300];
    snprintf(p, sizeof p, "%s/%s", dir, COPY);
    CHECK(truncate(p, 9000) == 0, "truncate");
    restart();
    CHECK(want() == 2 && G.state == DAYTEMP_OK && G.temps.n == n0 + 1 && fsize(COPY) > 10000, "a damaged copy is fetched again");
    /* no room to write: it works, only without a copy */
    CHECK(unlink(p) == 0, "unlink");
    setenv("TOONUI_DATA_DIR", "/nowhere", 1);
    restart();
    CHECK(want() == 2 && G.state == DAYTEMP_OK && G.temps.n == n0 + 1, "cannot write");
    setenv("TOONUI_DATA_DIR", dir, 1);
}

static void test_place(void) {
    restart();
    want();
    my_lat = 52.10; my_lon = 5.11;                     /* the forecast's idea of the same town */
    CHECK(want() == 0 && G.station == 260, "a little move is no move");
    my_lat = 53.22; my_lon = 6.57;
    SET_NOW(now_s + 61);
    CHECK(want() == 2 && G.station == 280 && asked_nr == 280 && !strcmp(G.name, "Groningen Airport Eelde"), "moved: %d", G.station);
    restart();
    CHECK(want() == 0 && G.station == 280, "and kept");
    /* another place, and no network: what we have stays, and it tries again */
    my_lat = 50.85; my_lon = 5.69; list_now = NULL;
    SET_NOW(now_s + 61);
    CHECK(want() == 1 && G.station == 280 && G.state == DAYTEMP_FAILED, "moved without a network");
    list_now = LIST;
    SET_NOW(now_s + 61);
    CHECK(want() == 2 && G.station == 380, "and with it again");
    my_lat = 41.39; my_lon = 2.17;
    SET_NOW(now_s + 61);
    CHECK(want() == 1 && G.state == DAYTEMP_TOO_FAR && G.temps.n == 0 && G.station == 0, "Barcelona");
    CHECK(want() == 0, "no need to ask that again at once");
    my_lat = 52.09; my_lon = 5.12;
    SET_NOW(now_s + 61);
    CHECK(want() == 2 && G.station == 260 && G.state == DAYTEMP_OK, "back home");

    /* the weather does not know the place yet */
    unlink(strcat(strcpy((char[300]){0}, dir), "/" COPY));
    restart();
    my_lat = my_lon = 0;
    CHECK(want() == 0 && G.state == DAYTEMP_NO_PLACE, "no place: state %d", G.state);
    my_lat = 52.09; my_lon = 5.12;
    CHECK(want() == 2 && G.state == DAYTEMP_OK, "as soon as it does");
    restart();
    my_lat = my_lon = 0;
    CHECK(want() == 0 && G.state == DAYTEMP_OK && G.station == 260, "no place yet, but there is a copy");
    my_lat = 52.09; my_lon = 5.12;
    /* the Toon's clock is not set yet */
    unlink(strcat(strcpy((char[300]){0}, dir), "/" COPY));
    restart();
    long keep = now_s;
    SET_NOW(1000);
    CHECK(want() == 0 && G.temps.n == 0, "clock not set");
    SET_NOW(keep);
    CHECK(want() == 2 && G.state == DAYTEMP_OK, "clock set");
}

/* what the browser gets from its Toon, and back again */
static void test_text(void) {
    static char x[DAYTEMP_TEXT_MAX], y[DAYTEMP_TEXT_MAX];
    static short b2[DD_MAX_DAYS];
    want();
    S.t[7] = DD_NO_TEMP;
    daytemp_get(&G, B);
    int l = daytemp_text(x, sizeof x);
    CHECK(l > 10000 && l == (int)strlen(x), "text of %d", l);
    CHECK(daytemp_text(y, 5000) == -1, "does not fit");
    restart();
    CHECK(daytemp_from_text(x) == 0, "taken over");
    daytemp_t g;
    daytemp_get(&g, b2);
    CHECK(g.state == DAYTEMP_OK && g.station == 260 && !strcmp(g.name, "De Bilt") && g.temps.n == G.temps.n &&
          g.temps.first == G.temps.first && !memcmp(b2, B, (size_t)g.temps.n * sizeof *B), "the same");
    CHECK(daytemp_text(y, sizeof y) == l && !strcmp(x, y), "and the same text again");
    unsigned d = g.data;
    CHECK(daytemp_from_text(x) == 0 && (daytemp_get(&g, NULL), g.data == d), "nothing new: no new calculation");
    static const char * bad[] = { "", "<html>", "daytemp-toon 1 9 0 260 De Bilt\n", "daytemp-toon 1 1 0 260\n", "daytemp-toon 1 1 0 260 De Bilt",
        "daytemp-toon 1 1 0 260 De Bilt\ndaytemp 1 215 20260101 1\n5\nend\n", "daytemp-toon 1 1 0 260 De Bilt\ndaytemp 1 260 20260101 2\n5\nend\n" };
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) CHECK(daytemp_from_text(bad[i]) == -1, "bad text %u", i);
    daytemp_get(&g, b2);
    CHECK(g.temps.n == G.temps.n, "a bad text changes nothing");
    restart();
    CHECK(daytemp_text(x, sizeof x) > 0 && daytemp_from_text(x) == 0 && (daytemp_get(&g, b2), g.state == DAYTEMP_NONE && !g.temps.n), "nothing yet: '%s'", x);
    restart();
}

/* a screen that asks and looks all the time while the worker is busy (for ThreadSanitizer) */
static void test_busy(void) {
    unsigned v = 0;
    int seen = 0;
    for (int i = 0; i < 400; i++) {
        if (i % 40 == 0) {                             /* a new day on the server; between two fetches, it is not locked */
            while (daytemp_get(&G, B), G.busy) usleep(500);
            SET_NOW(now_s + 24 * HOUR); newest = TODAY - 2; warmer = i / 40;
        }
        daytemp_want();
        if (daytemp_version() != v) { v = daytemp_version(); seen++; }
        daytemp_get(&G, B);
        for (int k = 1; k < G.temps.n; k += 199) if (B[k] - B[0] != (k + 260) % 200 - 60 % 200) { CHECK(0, "half a file at %d", k); return; }
        usleep(300);
    }
    while (daytemp_get(&G, B), G.busy) usleep(500);
    CHECK(seen >= 10, "changes seen: %d", seen);
}

int main(void) {
    if (!mkdtemp(dir)) return 2;
    setenv("TOONUI_DATA_DIR", dir, 1);
    test_pick();
    test_normal();
    test_trouble();
    test_place();
    test_text();
    test_busy();
    char cmd[64];
    snprintf(cmd, sizeof cmd, "rm -r %s", dir);
    if (system(cmd)) fails++;
    printf("daytemp_toon_test: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
