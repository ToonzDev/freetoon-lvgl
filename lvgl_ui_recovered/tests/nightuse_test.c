/* Host test of nightuse.c: what a house uses at night (docs/BACKLOG.md 153). A made-up house.
 *   make test-nightuse
 *   nightuse_test <readings: "ts normal low" per line, Wh> [hours]     the messages a real house would have had */
#include "../src/nightuse.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---- hours ---- */
static long midnight(int y, int m, int d) {
    struct tm tm;
    memset(&tm, 0, sizeof tm);
    tm.tm_year = y - 1900; tm.tm_mon = m - 1; tm.tm_mday = d; tm.tm_isdst = -1;
    return (long)mktime(&tm);
}

static void test_counter(void) {
    int use[8];
    double v[9] = { 1000, 1100, 1190, NAN, 1400, 1500, 900, 1010, 90000 };
    hist_pt_t r[9];
    for (int i = 0; i < 9; i++) r[i] = (hist_pt_t){ (500 + i) * 3600L, v[i] };
    for (int i = 0; i < 8; i++) use[i] = NU_NONE;
    nu_add_counter(r, 9, 500, 8, use);
    int want[8] = { 100, 90, NU_NONE, NU_NONE, 100, NU_NONE, 110, NU_NONE };      /* a gap, a new meter, a jump */
    for (int i = 0; i < 8; i++) CHECK(use[i] == want[i], "hour %d: %d, not %d", i, use[i], want[i]);
    /* the other tariff stands still, and has a reading where this one has none */
    for (int i = 0; i < 9; i++) r[i].v = i < 4 ? 50 : 57;
    nu_add_counter(r, 9, 500, 8, use);
    CHECK(use[0] == 100 && use[1] == 90 && use[2] == 0 && use[3] == 7, "two tariffs: %d %d %d %d", use[0], use[1], use[2], use[3]);
    /* readings outside the hours asked for */
    int one[1] = { NU_NONE };
    nu_add_counter(r, 9, 503, 1, one);
    CHECK(one[0] == 7, "one hour: %d", one[0]);
    nu_add_counter(r, 0, 503, 1, one);
    CHECK(one[0] == 7, "nothing to add");
}

static void test_night(void) {
    int use[48], day = dd_day(2026, 12, 10);
    long h0 = midnight(2026, 12, 10) / 3600 - 12;
    for (int i = 0; i < 48; i++) use[i] = 400;
    int * n = use + 12;                                             /* from 0:00 */
    n[0] = 180; n[1] = 120; n[2] = 130; n[3] = 104; n[4] = 119; n[5] = 90; n[6] = 20; n[-1] = 30;
    CHECK(nu_night(use, h0, 48, day, 6) == 90, "until six: %d", nu_night(use, h0, 48, day, 6));
    CHECK(nu_night(use, h0, 48, day, 5) == 104, "until five: %d", nu_night(use, h0, 48, day, 5));
    n[3] = 0;                                                       /* stands still: not read */
    CHECK(nu_night(use, h0, 48, day, 5) == 119, "one hour missing: %d", nu_night(use, h0, 48, day, 5));
    n[4] = NU_NONE;
    CHECK(nu_night(use, h0, 48, day, 5) == NU_NONE, "two hours missing");
    for (int i = 0; i < 6; i++) n[i] = 0;
    CHECK(nu_night(use, h0, 48, day, 6) == NU_NONE, "a battery: no reading, not 0 W");
    CHECK(nu_night(use, h0, 48, day + 5, 6) == NU_NONE, "a night outside the hours");

    /* the clock goes back on 25 Oct 2026 (7 hours until six) and forward on 28 March (5 hours) */
    struct { int m, d, hours; } dst[2] = { { 10, 25, 7 }, { 3, 28, 5 } };
    for (int k = 0; k < 2; k++) {
        int y = k ? 2027 : 2026;
        h0 = midnight(y, dst[k].m, dst[k].d) / 3600;
        for (int i = 0; i < 48; i++) use[i] = i < dst[k].hours ? 200 - i : 5;
        int w = nu_night(use, h0, 48, dd_day(y, dst[k].m, dst[k].d), 6);
        CHECK(w == 200 - dst[k].hours + 1, "the clock changes in month %d: %d", dst[k].m, w);
    }
}

/* ---- nights ---- */
#define N 900
static short W[N];
static nu_nights_t T;
static int day0;
static int noise(int i) { return (i * 37 % 11) - 5; }               /* -5 .. +5 W */
static void house(int level) {
    day0 = dd_day(2024, 7, 1);
    for (int i = 0; i < N; i++) W[i] = (short)(level + noise(i));
    T = (nu_nights_t){ day0, N, W };
}
static void add(int from, int to, int w) { for (int i = from; i < to && i < N; i++) if (W[i] != NU_NONE) W[i] = (short)(W[i] + w); }
static void gone(int from, int to) { for (int i = from; i < to && i < N; i++) W[i] = NU_NONE; }

/* Every morning from night `from`: the messages, as the Toon gives them. Returns how many; the first in *f. */
typedef struct { int i, more, normal; nu_alarm_t kind; } told_t;
static int mornings(int from, told_t * out, int max) {
    int told = 0, n = 0;
    for (int i = from; i < N; i++) {
        nu_state_t s;
        nu_judge(&T, day0 + i, &s);
        if (!nu_tell(&s, day0 + i, told)) continue;
        told = day0 + i;
        if (n < max) out[n] = (told_t){ i, s.more, s.normal, s.alarm };
        n++;
    }
    return n;
}

static void test_medians(void) {
    short v[10] = { 5, 1, 9, NU_NONE, 7, 3, 100, NU_NONE, 2, 8 };
    nu_nights_t t = { 1000, 10, v };
    int n;
    CHECK(nu_median(&t, 1000, 1005, 1, &n) == 6 && n == 4, "median of 5 1 9 7");
    CHECK(nu_median(&t, 990, 1100, 8, &n) == 6 && n == 8, "outside the nights");
    CHECK(nu_median(&t, 1000, 1010, 9, &n) == NU_NONE && n == 8, "too few");
    CHECK(nu_median(&t, 1007, 1008, 0, &n) == NU_NONE && n == 0, "none");
    CHECK(nu_get(&t, 999) == NU_NONE && nu_get(&t, 1010) == NU_NONE && nu_get(&t, 1006) == 100, "one night");
    CHECK(nu_pct(146, 104) == 40 && nu_pct(98, 104) == -6 && nu_pct(104, 104) == 0 && nu_pct(264, 240) == 10, "percent %d %d",
          nu_pct(98, 104), nu_pct(264, 240));
}

static void test_quiet(void) {
    told_t f[4];
    nu_state_t s;
    house(104);
    CHECK(mornings(0, f, 4) == 0, "nothing happens: no message");
    nu_judge(&T, day0 + 300, &s);
    CHECK(s.kind == NU_SAME && s.alarm == NU_QUIET && abs(s.normal - 104) <= 2 && s.now == W[300], "as usual: %d, normal %d", s.kind, s.normal);
    /* a new house: normal is known after two weeks and the four nights that are judged */
    nu_judge(&T, day0 + 16, &s);
    CHECK(s.kind == NU_NEW && s.normal == NU_NONE && s.now == W[16], "too new");
    nu_judge(&T, day0 + 17, &s);
    CHECK(s.kind == NU_SAME, "known after 18 nights: %d", s.kind);
    /* one evening with guests, or three */
    add(300, 303, 90);
    CHECK(mornings(0, f, 4) == 0, "three nights are not enough");
    nu_judge(&T, day0 + 300, &s);
    CHECK(s.kind == NU_MORE && s.since == day0 + 300 && s.alarm == NU_QUIET && s.pct > 75, "but the view shows the night");
    /* two weeks away, everything off; and home again: that is normal, not more */
    house(104);
    add(400, 414, -60);
    CHECK(mornings(0, f, 4) == 0, "a holiday: no message");
    nu_judge(&T, day0 + 410, &s);
    CHECK(s.kind == NU_LESS && s.pct < -50, "less: %d %d", s.kind, s.pct);
    house(104);
    add(400, 450, -60);
    CHECK(mornings(0, f, 4) == 0, "seven weeks away: no message");
    /* a small house: 15 % is nothing there */
    house(60);
    add(300, N, 20);
    CHECK(mornings(0, f, 4) == 0, "20 W is too little to tell");
}

static void test_quick(void) {
    told_t f[4];
    nu_state_t s;
    house(104);
    add(300, N, 42);
    int n = mornings(0, f, 4);
    CHECK(n == 1, "stays: one message, not %d", n);
    CHECK(f[0].i == 303 && f[0].kind == NU_QUICK && abs(f[0].more - 42) < 6, "on the fourth morning: night %d, %d W", f[0].i, f[0].more);
    nu_judge(&T, day0 + 303, &s);
    CHECK(s.kind == NU_MORE && s.since == day0 + 300 && s.alarm == NU_QUICK, "since night 300");
    nu_judge(&T, day0 + 310, &s);
    CHECK(s.kind == NU_MORE && s.since == day0 + 300, "still since night 300: %d", s.since - day0);
    nu_judge(&T, day0 + 325, &s);
    CHECK(s.kind == NU_LASTING && abs(s.normal - 104) <= 3 && s.pct > 30, "after three weeks: %d, normal %d, %d %%", s.kind, s.normal, s.pct);
    nu_judge(&T, day0 + 360, &s);
    CHECK(s.kind == NU_SAME && abs(s.normal - 146) <= 3, "after two months it is normal: %d, %d", s.kind, s.normal);
    CHECK(!nu_over(&T, day0 + 305, f[0].normal) && !nu_over(&T, day0 + 350, f[0].normal), "the message stays while it lasts");

    /* found and switched off */
    house(104);
    add(300, 308, 42);
    CHECK(mornings(0, f, 4) == 1, "one message");
    CHECK(!nu_over(&T, day0 + 308, f[0].normal) && nu_over(&T, day0 + 311, f[0].normal), "goes after three good nights");

    /* a night without a reading in between; and a week without any */
    house(104);
    add(300, N, 42);
    gone(301, 302);
    CHECK(mornings(0, f, 4) == 1 && f[0].i == 303, "one night missing: %d", f[0].i);
    nu_judge(&T, day0 + 303, &s);
    CHECK(s.since == day0 + 300, "since looks past it");
    nu_judge(&T, day0 + 301, &s);
    CHECK(s.now == NU_NONE && s.kind == NU_SAME, "the missing night itself: %d", s.kind);
    gone(298, 306);
    CHECK(mornings(0, f, 4) == 1 && f[0].i == 308, "a week missing: %d", f[0].i);

    /* again after a month: told again; within a month: not */
    house(104);
    add(300, 306, 50); add(320, 326, 50); add(420, 426, 50);
    n = mornings(0, f, 4);
    CHECK(n == 2 && f[0].i == 303 && f[1].i == 423, "%d messages: %d, %d", n, f[0].i, f[1].i);
}

static void test_slow(void) {
    told_t f[4];
    nu_state_t s;
    house(240);
    add(300, N, 32);                                                /* 13 %: the quick check does not see it */
    int n = mornings(0, f, 4);
    CHECK(n == 1 && f[0].kind == NU_SLOW, "%d messages, kind %d", n, f[0].kind);
    CHECK(f[0].i >= 312 && f[0].i <= 330, "two to four weeks later: %d", f[0].i - 300);
    CHECK(abs(f[0].more - 32) <= 6 && abs(f[0].normal - 240) <= 4, "%d W above %d", f[0].more, f[0].normal);
    nu_judge(&T, day0 + 325, &s);
    CHECK(s.kind == NU_LASTING && s.pct >= 12 && s.pct <= 14, "%d %d %%", s.kind, s.pct);
    CHECK(!nu_over(&T, day0 + 330, f[0].normal), "not over");
    /* it was on for two weeks and is off again: too late to tell */
    house(240);
    add(300, 316, 32);
    n = mornings(0, f, 4);
    CHECK(n == 0 || f[0].i < 316, "told when it was over: night %d", n ? f[0].i : 0);
    nu_judge(&T, day0 + 327, &s);
    CHECK(s.kind == NU_SAME && s.alarm == NU_QUIET, "over since twelve nights: %d", s.kind);
    /* slowly up and down again with the seasons: 4 W a week */
    house(240);
    for (int i = 100; i < N; i++) W[i] = (short)(W[i] + 25 * sin((i - 100) / 365.0 * 6.2832));
    CHECK(mornings(0, f, 4) == 0, "the seasons: no message");
    /* two blocks are needed: a house that was measured for six weeks */
    house(240);
    gone(0, 280);
    add(300, N, 32);
    n = mornings(0, f, 4);
    CHECK(n == 0, "too little to compare with: %d (night %d)", n, n ? f[0].i : 0);
}

static void test_tell(void) {
    nu_state_t s = { 0 };
    CHECK(!nu_tell(&s, 20000, 0), "quiet");
    s.alarm = NU_QUICK;
    CHECK(nu_tell(&s, 20000, 0) && !nu_tell(&s, 20000, 20000) && !nu_tell(&s, 20028, 20000) && nu_tell(&s, 20029, 20000), "quick: once in 28 days");
    s.alarm = NU_SLOW;
    CHECK(!nu_tell(&s, 20056, 20000) && nu_tell(&s, 20057, 20000), "slow: once in 56 days");
    CHECK(nu_tell(&s, 20000, 25000), "told in the future: the clock was wrong");
}

static void test_year(void) {
    house(120);
    int before;
    for (int i = 0; i < N; i++) { int y, m, d; dd_date(day0 + i, &y, &m, &d); W[i] = (short)(noise(i) + (y == 2024 ? 140 : y == 2025 ? 113 : 106) + (m == 7 ? -20 : 0)); }
    int last = dd_day(2026, 12, 17);
    CHECK(abs(nu_year(&T, 2026, last, &before) - 106) <= 2 && abs(before - 113) <= 2, "2026 and 2025: %d", before);
    CHECK(abs(nu_year(&T, 2025, last, &before) - 113) <= 2 && before == NU_NONE, "2024 has only half a year: %d", before);
    CHECK(nu_year(&T, 2023, last, &before) == NU_NONE && before == NU_NONE, "2023 has nothing");
    CHECK(abs(nu_month(&T, 2026, 7, last) - 86) <= 2, "July: %d", nu_month(&T, 2026, 7, last));
    CHECK(nu_month(&T, 2026, 12, last) != NU_NONE && nu_month(&T, 2024, 6, last) == NU_NONE, "the running month; one before the first");
    CHECK(nu_month(&T, 2026, 12, dd_day(2026, 12, 4)) != NU_NONE, "asked early in the month");
    gone(dd_day(2026, 3, 1) - day0, dd_day(2026, 3, 23) - day0);
    CHECK(nu_month(&T, 2026, 3, last) == NU_NONE, "9 nights are not a month");
    /* early in January there is a year before it, over the same few days */
    CHECK(nu_year(&T, 2026, dd_day(2026, 1, 3), &before) == NU_NONE, "three days are not a year");
    CHECK(nu_year(&T, 2026, dd_day(2026, 1, 8), &before) != NU_NONE && before != NU_NONE, "eight are");
}

/* ---- a real house: "ts normal low" per line ---- */
static int real(const char * file, int until) {
    FILE * f = fopen(file, "r");
    if (!f) { perror(file); return 1; }
    static hist_pt_t a[50000], b[50000];
    static int use[50000];
    static short w[2000];
    int n = 0;
    while (n < 50000 && fscanf(f, "%ld %lf %lf", &a[n].ts, &a[n].v, &b[n].v) == 3) { b[n].ts = a[n].ts; n++; }
    fclose(f);
    long h0 = a[0].ts / 3600;
    int nh = (int)(a[n - 1].ts / 3600 - h0), first = (int)(a[0].ts / 86400) + 1, days = nh / 24;
    for (int i = 0; i < nh; i++) use[i] = NU_NONE;
    nu_add_counter(a, n, h0, nh, use);
    nu_add_counter(b, n, h0, nh, use);
    int have = 0, told = 0;
    for (int d = 0; d < days; d++) have += (w[d] = (short)nu_night(use, h0, nh, first + d, until)) != NU_NONE;
    nu_nights_t t = { first, days, w };
    printf("%d readings, %d nights, %d with a reading\n", n, days, have);
    for (int d = 0; d < days; d++) {
        nu_state_t s;
        nu_judge(&t, first + d, &s);
        if (!nu_tell(&s, first + d, told)) continue;
        told = first + d;
        int y, m, md;
        dd_date(told, &y, &m, &md);
        printf("%s %02d-%02d-%d  normal %d W, %d W more\n", s.alarm == NU_QUICK ? "quick" : "slow ", md, m, y, s.normal, s.more);
    }
    int before, y, m, md;
    dd_date(first + days - 1, &y, &m, &md);
    for (int k = y - 4; k <= y; k++) {
        int v = nu_year(&t, k, first + days - 1, &before);
        printf("%d: %d W, the year before %d W |", k, v, before);
        for (int j = 1; j <= 12; j++) printf(" %d", nu_month(&t, k, j, first + days - 1));
        printf("\n");
    }
    return 0;
}

int main(int argc, char ** argv) {
    setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
    tzset();
    if (argc > 1) return real(argv[1], argc > 2 ? atoi(argv[2]) : 6);
    test_counter();
    test_night();
    test_medians();
    test_quiet();
    test_quick();
    test_slow();
    test_tell();
    test_year();
    printf("nightuse_test: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
