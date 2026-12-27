/* Host test of degday.c: gas use corrected for the weather (docs/DEGREE-DAYS-PLAN.md). Made-up house and weather.
 *   make test-degday
 *   degday_test <station file> <readings: "ts litres" per line>     the winters of a real house */
#include "../src/degday.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define NEAR(a, b, e) (fabs((a) - (b)) <= (e))

/* ---- a house: BASE m3 a day for hot water, and k m3 per weighted degree day; the heating is off from June to
 * August, also on a cool day (the baseload relies on that) ---- */
#define BASE 0.8
#define N    3700
static short     T[N];
static hist_pt_t R[N + 1];
static int       first;
static dd_temps_t temps;

static double k_of(int day) { return day < dd_day(2025, 7, 1) ? 0.40 : 0.34; }   /* 15 % better from 2025 on */
static void house(void) {
    first = dd_day(2016, 12, 1);
    double litres = 5000000;
    for (int i = 0; i < N; i++) {
        int y, m, d;
        dd_date(first + i, &y, &m, &d);
        /* cold in January, warm in July; every winter another average, and some scatter */
        T[i] = (short)(105 - 85 * cos((m * 30 + d - 45) / 365.0 * 6.2832) + (y * 7 % 5) * 6 + (i * 37 % 41) - 20);
        R[i] = (hist_pt_t){ (long)(first + i) * 86400L, litres };
        litres += 1000 * (BASE + (m >= 6 && m <= 8 ? 0 : k_of(first + i) * dd_weighted(T[i], m) / 100.0));
    }
    R[N] = (hist_pt_t){ (long)(first + N) * 86400L, litres };
    temps = (dd_temps_t){ first, N, T };
}
#define IDX(y, m, d) (dd_day(y, m, d) - first)

static void test_dates(void) {
    CHECK(dd_day(1970, 1, 1) == 0 && dd_day(2000, 3, 1) == 11017 && dd_day(2026, 12, 27) == 20814, "known days");
    int py = 0, pm = 0, pd = 0;
    for (int i = -1000; i < 60000; i++) {
        int y, m, d;
        dd_date(i, &y, &m, &d);
        int next = (d == pd + 1 && m == pm) || (d == 1 && m == pm % 12 + 1);
        if (dd_day(y, m, d) != i || (pd && !next)) { CHECK(0, "day %d", i); break; }
        py = y; pm = m; pd = d;
    }
    CHECK(py == 2134, "ends in %d", py);
    CHECK(dd_day(2027, 2, 29) == dd_day(2027, 3, 1), "29 Feb in a normal year");
}

static void test_weights(void) {
    CHECK(dd_weighted(180, 1) == 0 && dd_weighted(250, 7) == 0, "18 degrees and warmer");
    CHECK(dd_weighted(80, 1) == 1100 && dd_weighted(80, 11) == 1100 && dd_weighted(80, 12) == 1100 && dd_weighted(80, 2) == 1100, "winter 1.1");
    CHECK(dd_weighted(80, 3) == 1000 && dd_weighted(80, 10) == 1000, "March and October 1.0");
    CHECK(dd_weighted(80, 4) == 800 && dd_weighted(80, 9) == 800, "April to September 0.8");
    CHECK(dd_weighted(-50, 1) == 2530, "frost");
}

static void test_file(void) {
    short o[8];
    int f = -7, st = -7;
    CHECK(dd_parse_temps("daytemp 1 260 20261230 5\n12 -3 -\n400 -300\nend\n", o, 8, &f, &st) == 5, "good file");
    CHECK(f == dd_day(2026, 12, 30) && st == 260, "first day, station");
    CHECK(o[0] == 12 && o[1] == -3 && o[2] == DD_NO_TEMP && o[3] == 400 && o[4] == -300, "values");
    CHECK(dd_parse_temps("daytemp 1 260 20261230 2\r\n12 -\r\nend\r\n", o, 8, &f, &st) == 2 && o[1] == DD_NO_TEMP, "CR LF, last day missing");
    static const char * bad[] = {
        "", "daytemp", "<html>502 Bad Gateway</html>", "daytemp 2 260 20261230 1\n5\nend\n",
        "daytemp 1 260 20261230 3\n12 13\nend\n",            /* too few */
        "daytemp 1 260 20261230 2\n12 13 14\nend\n",         /* too many */
        "daytemp 1 260 20261230 3\n12 13 1",                 /* cut off in the last number */
        "daytemp 1 260 20261230 3\n12 13 14\n",              /* cut off before the end */
        "daytemp 1 260 20261230 2\n12 401\nend\n", "daytemp 1 260 20261230 2\n-301 5\nend\n",
        "daytemp 1 260 20261230 2\n12.5 3\nend\n", "daytemp 1 260 20261230 2\nnan 3\nend\n",
        "daytemp 1 260 20260231 1\n5\nend\n", "daytemp 1 260 20261330 1\n5\nend\n", "daytemp 1 0 20261230 1\n5\nend\n",
        "daytemp 1 260 20261230 0\nend\n", "daytemp 1 260 20261230 -4\nend\n",
        "daytemp 1 260 20261230 9\n1 2 3 4 5 6 7 8 9\nend\n", /* more than fit */
        "daytemp 1 260 20261230 99999999999999999999\n1\nend\n",
    };
    f = st = -7;
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++)
        CHECK(dd_parse_temps(bad[i], o, 8, &f, &st) == -1, "bad file %u accepted", i);
    CHECK(dd_parse_temps(NULL, o, 8, &f, &st) == -1 && f == -7 && st == -7, "a bad file touches nothing else");
}

static void test_house(void) {
    house();
    CHECK(NEAR(dd_baseload(R, N + 1, 2024), BASE, 0.05), "baseload %.3f", dd_baseload(R, N + 1, 2024));
    CHECK(NEAR(dd_baseload(R, N + 1, 2016), BASE, 0.05), "no summer before the first winter: the next one");

    dd_winter_t a, b;
    dd_winter(R, N + 1, &temps, 2024, 99999, &a);
    dd_winter(R, N + 1, &temps, 2025, 99999, &b);
    CHECK(a.total.span == 212 && a.total.days == 212 && a.upto == dd_day(2025, 5, 1), "a whole winter: %d of %d days", a.total.days, a.total.span);
    CHECK(NEAR(dd_figure(&a.total, a.base), 0.40, 0.005), "0.40, got %.4f", dd_figure(&a.total, a.base));
    CHECK(NEAR(dd_figure(&b.total, b.base), 0.34, 0.005), "0.34, got %.4f", dd_figure(&b.total, b.base));
    double g = 0; long gd = 0; int days = 0;
    for (int i = 0; i < DD_WINTER_MONTHS; i++) {
        g += a.month[i].gas; gd += a.month[i].gd; days += a.month[i].days;
        if (i < 6) CHECK(NEAR(dd_figure(&a.month[i], a.base), 0.40, 0.02), "month %d: %.4f", i, dd_figure(&a.month[i], a.base));
    }
    CHECK(NEAR(g, a.total.gas, 1e-6) && gd == a.total.gd && days == 212, "the months add up to the winter");
    static const int len[] = { 31, 30, 31, 31, 28, 31, 30 };
    for (int i = 0; i < DD_WINTER_MONTHS; i++) CHECK(a.month[i].span == len[i], "month %d has %d days", i, a.month[i].span);
    dd_winter(R, N + 1, &temps, 2023, 99999, &a);
    CHECK(a.month[4].span == 29 && a.total.days == 213, "a leap year");

    /* the weather is out: the winters differ in m3, not in the figure */
    dd_winter(R, N + 1, &temps, 2021, 99999, &a);
    dd_winter(R, N + 1, &temps, 2023, 99999, &b);
    CHECK(fabs(b.total.gas / a.total.gas - 1) > 0.05, "test winters too much alike: %.0f, %.0f m3", a.total.gas, b.total.gas);
    CHECK(NEAR(dd_figure(&a.total, a.base) / dd_figure(&b.total, b.base), 1, 0.01), "same house, other weather");
}

static void test_day_labels(void) {
    /* one very cold day, with a lot of gas: both must land on the same day */
    house();
    int i = IDX(2024, 1, 10);
    dd_sum_t s;
    T[i] = -150;
    for (int k = i + 1; k <= N; k++) R[k].v += 50000;                   /* burnt between 10 Jan 0 h and 11 Jan 0 h */
    dd_sum(R, N + 1, &temps, dd_day(2024, 1, 10), dd_day(2024, 1, 11), &s);
    CHECK(s.days == 1 && s.gd == 33 * 110 && s.gas > 50, "10 Jan: %d days, %ld, %.1f m3", s.days, s.gd, s.gas);
    dd_sum(R, N + 1, &temps, dd_day(2024, 1, 11), dd_day(2024, 1, 12), &s);
    CHECK(s.days == 1 && s.gd < 2600 && s.gas < 15, "11 Jan: %ld, %.1f m3", s.gd, s.gas);
}

static void test_gaps(void) {
    dd_winter_t w;
    /* the Toon was off for ten days: the next reading covers them */
    house();
    for (int i = IDX(2024, 1, 10); i < IDX(2024, 1, 20); i++) R[i].v = NAN;
    dd_winter(R, N + 1, &temps, 2023, 99999, &w);
    CHECK(w.total.days == 213 && NEAR(dd_figure(&w.total, w.base), 0.40, 0.005), "Toon off: %d days, %.4f", w.total.days, dd_figure(&w.total, w.base));
    /* ... over a month's end: those days count for neither month, but do for the winter */
    house();
    for (int i = IDX(2024, 1, 29); i < IDX(2024, 2, 4); i++) R[i].v = NAN;
    dd_winter(R, N + 1, &temps, 2023, 99999, &w);
    CHECK(w.month[3].days == 27 && w.month[4].days == 26 && w.total.days == 213, "gap over a month's end: %d, %d", w.month[3].days, w.month[4].days);
    CHECK(NEAR(dd_figure(&w.month[3], w.base), 0.40, 0.02), "January %.4f", dd_figure(&w.month[3], w.base));
    /* a day without a temperature: its gas does not count either */
    house();
    T[IDX(2024, 1, 10)] = DD_NO_TEMP;
    dd_winter(R, N + 1, &temps, 2023, 99999, &w);
    CHECK(w.total.days == 212 && NEAR(dd_figure(&w.total, w.base), 0.40, 0.005), "no temperature: %d", w.total.days);
    /* another meter: lower, higher, and the old one back */
    for (int sign = -1; sign <= 1; sign += 2) {
        house();
        for (int i = IDX(2024, 1, 10); i <= N; i++) R[i].v += sign * 3000000.0;
        dd_winter(R, N + 1, &temps, 2023, 99999, &w);
        CHECK(w.total.days == 212 && NEAR(dd_figure(&w.total, w.base), 0.40, 0.005), "meter jump %+d: %d days, %.4f", sign, w.total.days, dd_figure(&w.total, w.base));
    }
    /* half of January missing for good (no temperatures): no bar for January, the winter still counts */
    house();
    for (int i = IDX(2024, 1, 1); i < IDX(2024, 1, 16); i++) T[i] = DD_NO_TEMP;
    dd_winter(R, N + 1, &temps, 2023, 99999, &w);
    CHECK(isnan(dd_figure(&w.month[3], w.base)) && !isnan(dd_figure(&w.total, w.base)), "half a month");
    /* a summer in which the Toon was away: the nearest other summer */
    house();
    for (int i = IDX(2023, 6, 20); i < IDX(2023, 9, 20); i++) R[i].v = NAN;
    CHECK(NEAR(dd_baseload(R, N + 1, 2023), BASE, 0.05), "summer without readings: %.3f", dd_baseload(R, N + 1, 2023));
}

static void test_running_winter(void) {
    house();
    dd_winter_t a, b;
    double pct = 0;
    /* 25 Dec 2025: the readings go on for two days more than KNMI does */
    int today = IDX(2025, 12, 28);
    temps.n = IDX(2025, 12, 26);
    int upto = dd_known_upto(R, today, &temps);
    CHECK(upto == dd_day(2025, 12, 26), "known up to 25 Dec");
    dd_winter(R, today, &temps, 2025, upto, &a);
    dd_winter_before(R, today, &temps, &a, &b);
    CHECK(a.total.span == 86 && b.total.span == 86 && b.upto == dd_day(2024, 12, 26), "the same dates: %d, %d days", a.total.span, b.total.span);
    CHECK(a.month[3].span == 0 && isnan(dd_figure(&a.month[3], a.base)), "January is still to come");
    CHECK(dd_compare(&a, &b, &pct) == DD_CMP_LESS && NEAR(pct, -15, 1), "clearly less: %.1f %%", pct);
    CHECK(dd_compare(&b, &a, &pct) == DD_CMP_MORE && pct > 15, "and the other way round: %.1f %%", pct);
    dd_winter_before(R, today, &temps, &b, &a);
    CHECK(dd_compare(&b, &a, &pct) == DD_CMP_SAME && fabs(pct) < 2, "about the same: %.1f %%", pct);

    /* mid November: too short; the first days: too short as well, not "no data" */
    dd_winter(R, today, &temps, 2025, dd_day(2025, 11, 15), &a);
    dd_winter_before(R, today, &temps, &a, &b);
    CHECK(dd_compare(&a, &b, &pct) == DD_CMP_SHORT, "six weeks is too short");
    dd_winter(R, today, &temps, 2025, dd_day(2025, 10, 3), &a);
    dd_winter_before(R, today, &temps, &a, &b);
    CHECK(isnan(dd_figure(&a.total, a.base)) && dd_compare(&a, &b, &pct) == DD_CMP_SHORT, "two days");
    /* the first winter: nothing to compare with */
    dd_winter(R, today, &temps, 2016, dd_day(2017, 4, 1), &a);
    dd_winter_before(R, today, &temps, &a, &b);
    CHECK(dd_compare(&a, &b, &pct) == DD_CMP_NONE, "no winter before the first");
    /* 28 Feb of a leap year (up to the 29th) next to a normal year */
    dd_winter(R, today, &temps, 2023, dd_day(2024, 2, 29), &a);
    dd_winter_before(R, today, &temps, &a, &b);
    CHECK(b.upto == dd_day(2023, 3, 1), "29 Feb");
}

static void test_nothing(void) {
    dd_temps_t none = { 0, 0, NULL };
    dd_winter_t w;
    house();
    CHECK(dd_known_upto(NULL, 0, &temps) == 0 && dd_known_upto(R, N, &none) == 0, "no data");
    dd_winter(NULL, 0, &temps, 2024, 0, &w);
    CHECK(isnan(dd_figure(&w.total, w.base)) && w.base < 0, "no gas");
    for (int i = 0; i <= N; i++) R[i].v = NAN;
    dd_winter(R, N + 1, &temps, 2024, 99999, &w);
    CHECK(isnan(dd_figure(&w.total, w.base)) && dd_known_upto(R, N + 1, &temps) == 0, "only empty bins");
    for (int i = 0; i <= N; i++) R[i].v = 1234567;
    dd_winter(R, N + 1, &temps, 2024, 99999, &w);
    CHECK(dd_figure(&w.total, w.base) == 0 && w.base == 0, "a house without gas use");
    dd_winter_t v;
    dd_winter_before(R, N + 1, &temps, &w, &v);
    CHECK(dd_compare(&w, &v, NULL) == DD_CMP_NONE, "0 against 0");
}

/* the winters of a real house */
static int report(const char * tf, const char * rf) {
    static char buf[65536];
    static short t[DD_MAX_DAYS];
    static hist_pt_t r[8000];
    FILE * f = fopen(tf, "r");
    if (!f) return 2;
    buf[fread(buf, 1, sizeof buf - 1, f)] = 0;
    fclose(f);
    dd_temps_t tt = { 0, 0, t };
    int st = 0, n = 0;
    tt.n = dd_parse_temps(buf, t, DD_MAX_DAYS, &tt.first, &st);
    if (tt.n < 0) { printf("bad station file\n"); return 1; }
    if (!(f = fopen(rf, "r"))) return 2;
    while (n < 8000 && fscanf(f, "%ld %lf", &r[n].ts, &r[n].v) == 2) n++;
    fclose(f);
    int upto = dd_known_upto(r, n, &tt), y, m, d;
    dd_date(upto - 1, &y, &m, &d);
    printf("station %d, %d days of temperature, %d readings, up to %d-%02d-%02d\n", st, tt.n, n, y, m, d);
    int last = m >= 10 ? y : y - 1;
    double f0 = 0;
    for (int w = last - 9; w <= last; w++) {
        dd_winter_t a, b;
        double pct = 0;
        dd_winter(r, n, &tt, w, upto, &a);
        double fg = dd_figure(&a.total, a.base);
        if (isnan(fg)) continue;
        if (f0 == 0) f0 = fg;
        dd_winter_before(r, n, &tt, &a, &b);
        dd_cmp_t c = dd_compare(&a, &b, &pct);
        static const char * says[] = { "-", "too short", "about the same", "LESS", "MORE" };
        printf("%d/%d  %3d of %3d days  index %4.0f  ", w, w + 1, a.total.days, a.total.span, fg / f0 * 100);
        if (c >= DD_CMP_SAME) printf("%+5.1f%% ", pct);
        printf("%s\n", says[c]);
    }
    return 0;
}

int main(int argc, char ** argv) {
    if (argc == 3) return report(argv[1], argv[2]);
    test_dates();
    test_weights();
    test_file();
    test_house();
    test_day_labels();
    test_gaps();
    test_running_winter();
    test_nothing();
    printf("degday_test: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
