/* Host test of stats_night.c: reading the nights from the history on its worker thread, and the message in the morning
 * (docs/BACKLOG.md 153). A made-up meter, history and clock.
 *   make test-stats-night          (and test-stats-night-tsan) */
#include "../src/stats_night.c"
#include <unistd.h>

settings_t settings;

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---- the clock, the timer, the messages ---- */
static long g_now;
time_t fake_time(time_t * t) { long n = __atomic_load_n(&g_now, __ATOMIC_SEQ_CST); if (t) *t = n; return n; }
static void at(int y, int m, int d, int hh, int mm) {
    struct tm tm;
    memset(&tm, 0, sizeof tm);
    tm.tm_year = y - 1900; tm.tm_mon = m - 1; tm.tm_mday = d; tm.tm_hour = hh; tm.tm_min = mm; tm.tm_isdst = -1;
    __atomic_store_n(&g_now, (long)mktime(&tm), __ATOMIC_SEQ_CST);
}
void bg_thread_begin(int prio) { (void)prio; }
static lv_timer_cb_t g_tick;
lv_timer_t * lv_timer_create(lv_timer_cb_t cb, uint32_t ms, void * ud) { (void)ms; (void)ud; g_tick = cb; return (lv_timer_t *)&g_tick; }
static int  n_shown, n_cleared, n_saved;
static char g_msg[200];
int  notify_show(const char * type, const char * sub, const char * text) { (void)type; (void)sub; n_shown++; snprintf(g_msg, sizeof g_msg, "%s", text); return 0; }
int  notify_clear(const char * type, const char * sub) { (void)type; (void)sub; n_cleared++; return 0; }
void settings_save(void) { n_saved++; }

/* ---- the meter: 104 W at 3 o'clock, more at other hours; the low tariff runs at night ---- */
static pthread_mutex_t h_mtx = PTHREAD_MUTEX_INITIALIZER;
static int  h_first, h_more_from, h_fail, h_battery, h_sun, h_one, h_reads, h_max, h_off;    /* under h_mtx */
static int hour_wh(long h) {
    time_t t = h * 3600L;
    struct tm tm;
    localtime_r(&t, &tm);
    int day = dd_day(tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday), base = 104 + (h_more_from && day >= h_more_from ? 42 : 0);
    if (h_battery && tm.tm_hour < 7) return 0;
    if (h_off == day) return 0;
    if (h_sun && tm.tm_hour == 5) return 12;                        /* the sun is up */
    return tm.tm_hour == 3 ? base : tm.tm_hour < 6 ? base + 15 + tm.tm_hour : 400;
}
static int is_low(long h) { time_t t = h * 3600L; struct tm tm; localtime_r(&t, &tm); return tm.tm_hour >= 23 || tm.tm_hour < 7; }
int hist_read(const char * series, const char * res, long from, long to, int max, hist_pt_t * out, int flags) {
    (void)flags;
    pthread_mutex_lock(&h_mtx);
    h_reads++;
    int low = !strcmp(series, "elec_quantity_lt"), n = 0;
    if (strcmp(res, "5yrhours") || (!low && strcmp(series, "elec_quantity_nt"))) { pthread_mutex_unlock(&h_mtx); return HIST_EERROR; }
    if (h_fail) { pthread_mutex_unlock(&h_mtx); return HIST_EUNREACH; }
    if (low && h_one) { pthread_mutex_unlock(&h_mtx); return HIST_ENOSERIES; }
    if (((to - from) / 3600 + 1) > h_max) h_max = (int)((to - from) / 3600 + 1);
    long now = fake_time(NULL);
    double v = 5000000;
    /* the reading at ts = everything used before it; the running hour is in there too, as on a Toon */
    for (long ts = from; ts <= to && n < max; ts += 3600) {
        int have = ts / 86400 >= h_first && ts <= now + 3600;
        out[n].ts = ts;
        out[n++].v = have ? v : NAN;
        if (h_one || is_low(ts / 3600) == low) v += hour_wh(ts / 3600);
    }
    pthread_mutex_unlock(&h_mtx);
    return n;
}
int hist_last(const char * series, const char * res, double * v, long * ts, int flags) {
    (void)res; (void)flags;
    pthread_mutex_lock(&h_mtx);
    int sun = h_sun;
    pthread_mutex_unlock(&h_mtx);
    *v = sun && !strcmp(series, "elec_quantity_nt_produ") ? 812000 : 0;
    *ts = fake_time(NULL);
    return 0;
}
static void set(int * what, int v) { pthread_mutex_lock(&h_mtx); *what = v; pthread_mutex_unlock(&h_mtx); }
static int  get(int * what) { pthread_mutex_lock(&h_mtx); int v = *what; pthread_mutex_unlock(&h_mtx); return v; }

/* ---- helpers ---- */
static snight_t S;
static void idle(void) {
    for (int i = 0; i < 6000; i++) {
        pthread_mutex_lock(&g_mtx);
        int busy = g_busy;
        pthread_mutex_unlock(&g_mtx);
        if (!busy) return;
        usleep(5000);
    }
    CHECK(0, "the worker does not end");
}
static void want(int all) { snight_want(all); idle(); snight_get(&S); }
static void fresh(void) { idle(); pthread_mutex_lock(&g_mtx); memset(&D, 0, sizeof D); g_done_at = 0; pthread_mutex_unlock(&g_mtx); }
static int  night(int y, int m, int d) { nu_nights_t t = snight_nights(&S); return nu_get(&t, dd_day(y, m, d)); }

static void test_reading(void) {
    at(2026, 12, 29, 6, 3);
    set(&h_first, dd_day(2024, 10, 9));
    want(0);
    CHECK(S.done && !S.all && !S.failed && S.until == 6, "the last months first");
    CHECK(S.last == dd_day(2026, 12, 28), "three past six: last night is not in the history yet");
    at(2026, 12, 29, 6, 5);
    want(0);
    CHECK(S.last == dd_day(2026, 12, 29) && night(2026, 12, 29) == 104, "five past: it is: %d", night(2026, 12, 29));
    CHECK(night(2026, 10, 25) == 104 && night(2026, 10, 24) == 104, "the night the clock went back");
    CHECK(night(2026, 6, 1) == NU_NONE, "not that far yet");
    int reads = get(&h_reads);
    want(0);
    CHECK(get(&h_reads) == reads, "nothing new: nothing asked");

    unsigned v = snight_version();
    want(1);
    CHECK(S.all && snight_version() != v, "then the years before them");
    CHECK(S.oldest == dd_day(2024, 10, 10) || S.oldest == dd_day(2024, 10, 9), "the first night: day %d", S.oldest - dd_day(2024, 10, 9));
    int bad = 0, n = 0;
    for (int d = S.oldest; d <= S.last; d++, n++) { nu_nights_t t = snight_nights(&S); bad += nu_get(&t, d) != 104; }
    CHECK(n > 800 && !bad, "%d nights, %d wrong (a seam between two pieces?)", n, bad);
    CHECK(get(&h_reads) - reads < 2 * 14, "it stops before the first reading: %d questions", get(&h_reads) - reads);
    CHECK(get(&h_max) <= 2500, "small questions: %d hours", get(&h_max));

    fresh(); want(1);                           /* in one go */
    bad = 0;
    for (int d = S.oldest; d <= S.last; d++) { nu_nights_t t = snight_nights(&S); bad += nu_get(&t, d) != 104; }
    CHECK(S.all && S.last - S.oldest > 800 && !bad, "in one go: %d wrong", bad);

    /* the next day: only the last few nights */
    reads = get(&h_reads);
    at(2026, 12, 30, 9, 0);
    want(1);
    CHECK(S.last == dd_day(2026, 12, 30) && night(2026, 12, 30) == 104 && night(2024, 11, 1) == 104 && S.all, "a day later");
    CHECK(get(&h_reads) - reads == 2, "one question per tariff: %d", get(&h_reads) - reads);
    at(2027, 1, 14, 9, 0);
    want(1);
    CHECK(S.last == dd_day(2027, 1, 14) && night(2027, 1, 3) == 104 && night(2024, 11, 1) == 104, "two weeks later");
    at(2027, 6, 1, 9, 0);
    want(1);
    CHECK(S.last == dd_day(2027, 6, 1) && night(2027, 3, 28) == 104 && night(2025, 11, 1) == 104 && S.all, "half a year later: everything again");
}

static void test_houses(void) {
    at(2026, 12, 29, 9, 0);
    fresh(); set(&h_one, 1); want(0);
    CHECK(night(2026, 12, 29) == 104, "one tariff: %d", night(2026, 12, 29));
    set(&h_one, 0);
    fresh(); set(&h_sun, 1); want(0);
    CHECK(S.until == 5 && night(2026, 12, 29) == 104, "solar panels: until five, %d", night(2026, 12, 29));
    set(&h_sun, 0);
    fresh(); set(&h_battery, 1); want(1);
    CHECK(S.done && !S.oldest && S.still > 10, "a home battery: no nights, %d stood still", S.still);
    set(&h_battery, 0);
    fresh(); set(&h_first, dd_day(2027, 1, 1)); want(1);
    CHECK(S.done && S.all && !S.oldest && !S.still, "a new Toon: nothing yet");
    set(&h_first, dd_day(2024, 10, 9));
}

static void test_failing(void) {
    fresh();
    at(2026, 12, 29, 9, 0);
    set(&h_fail, 1);
    want(1);
    CHECK(!S.done && S.failed, "the master is off");
    set(&h_fail, 0);
    int reads = get(&h_reads);
    want(1);
    CHECK(!S.done && get(&h_reads) == reads, "not again at once");
    at(2026, 12, 29, 9, 2);
    want(1);
    CHECK(S.done && !S.failed && S.all, "but after a minute");
    /* later on: what was read stays */
    set(&h_fail, 1);
    at(2026, 12, 30, 9, 0);
    want(1);
    CHECK(S.failed && S.done && night(2026, 12, 29) == 104, "off the next day: the old nights are still there");
    set(&h_fail, 0);
    at(2026, 12, 30, 9, 2);
    want(1);
    CHECK(!S.failed && night(2026, 12, 30) == 104, "and on again");
    /* the Toon was off last night: look again after an hour */
    set(&h_off, dd_day(2026, 12, 31));
    at(2026, 12, 31, 9, 0); want(1);
    CHECK(night(2026, 12, 31) == NU_NONE, "no reading");
    set(&h_off, 0);
    at(2026, 12, 31, 9, 30); want(1);
    CHECK(night(2026, 12, 31) == NU_NONE, "within the hour: not asked");
    at(2026, 12, 31, 10, 5); want(1);
    CHECK(night(2026, 12, 31) == 104, "after it: %d", night(2026, 12, 31));
}

/* a minute on the Toon: the timer, twice, as the first one only starts the reading */
static void minute(void) { g_tick(NULL); idle(); g_tick(NULL); }

static void test_message(void) {
    fresh();
    settings.night_check = 1;
    snight_start();
    at(2026, 12, 23, 6, 59);
    set(&h_more_from, dd_day(2026, 12, 22));
    int reads = get(&h_reads);
    for (int i = 0; i < 8; i++) minute();
    CHECK(get(&h_reads) == reads, "before seven: nothing");
    for (int d = 23; d <= 24; d++) { at(2026, 12, d, 7, 1); minute(); }
    CHECK(n_shown == 0 && get(&h_reads) > reads, "two and three nights: nothing yet");
    at(2026, 12, 25, 7, 1); minute();
    CHECK(n_shown == 1 && strstr(g_msg, "40 W meer") && strstr(g_msg, "sinds 22 december"), "the fourth morning: %s", g_msg);
    CHECK(settings.night_told_day == dd_day(2026, 12, 25) && settings.night_told_w == 104 && n_saved == 1, "and it is remembered: %d", settings.night_told_w);
    for (int i = 0; i < 5; i++) minute();
    for (int d = 26; d <= 31; d++) { at(2026, 12, d, 8, 0); minute(); }
    CHECK(n_shown == 1 && n_cleared == 0, "once");
    /* it is switched off on the 31st: good nights from 1 January */
    set(&h_more_from, 0);
    fresh();                                    /* the made-up meter forgets the nights that were too high */
    at(2027, 1, 4, 8, 0); minute();
    CHECK(n_cleared == 1 && settings.night_told_w == 0 && settings.night_told_day == dd_day(2026, 12, 25), "back to normal: it goes");
    at(2027, 1, 5, 8, 0); minute();
    CHECK(n_cleared == 1 && n_shown == 1, "once too");

    /* the switch off, or a client */
    settings.night_told_day = 0;
    set(&h_more_from, dd_day(2027, 1, 10));
    settings.night_check = 0;
    for (int d = 10; d <= 14; d++) { at(2027, 1, d, 8, 0); minute(); }
    settings.night_check = 1; settings.client_mode = 1;
    at(2027, 1, 14, 9, 0); minute();
    CHECK(n_shown == 1, "off, or a client: no message");
    settings.client_mode = 0;
    /* the history cannot be read in the morning: later that day */
    set(&h_fail, 1); minute();
    CHECK(n_shown == 1, "not readable");
    set(&h_fail, 0);
    at(2027, 1, 14, 11, 0); minute();
    CHECK(n_shown == 2 && strstr(g_msg, "sinds 10 januari"), "later: %s", g_msg);
    /* English, and the text of the slow one */
    nu_state_t s = { .alarm = NU_SLOW, .more = 38 };
    char m[200];
    snight_message(&s, m, sizeof m);
    CHECK(strstr(m, "al een paar weken 40 W"), "%s", m);
    settings.language = LANG_EN;
    snight_message(&s, m, sizeof m);
    CHECK(strstr(m, "40 W more for a few weeks"), "%s", m);
}

int main(void) {
    setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
    tzset();
    test_reading();
    test_houses();
    test_failing();
    test_message();
    printf("stats_night_test: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
