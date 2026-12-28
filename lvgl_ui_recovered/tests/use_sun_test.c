/* Host test for use_sun.h (the house's own use from five-minute power, #146) and flow_avg.h. Synthetic values. */
#include <stdio.h>
#include <string.h>
#include "../src/use_sun.h"
#include "../src/flow_avg.h"

static int n_ok, n_bad;
#define CK(c, ...) do { if (c) n_ok++; else { n_bad++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define NEAR(a, b) (fabs((double)(a) - (double)(b)) < 0.01)
#define N 288

static float in[N], out[N], sun[N], house[N];
static use_sun_t s;
/* the house uses 400 W all day, the panels make 2000 W from slot 96 up to 192 (8 to 16 h) */
static void day(void) {
    for (int i = 0; i < N; i++) {
        sun[i] = i >= 96 && i < 192 ? 2000 : 0;
        float net = 400 - sun[i];
        in[i] = net > 0 ? net : 0;
        out[i] = net < 0 ? -net : 0;
    }
}
static int run(void) { return use_sun(in, out, sun, N, house, &s); }
static int all_house(float w) { for (int i = 0; i < N; i++) if (!NEAR(house[i], w)) return 0; return 1; }

static void test_house(void) {
    day();
    CK(run() == 1 && all_house(400), "400 W all day, whatever the sun does");
    CK(NEAR(s.house_kwh, 9.6) && NEAR(s.sun_kwh, 16.0) && NEAR(s.own_kwh, 3.2) && s.known, "9.6 used, 16 made, 3.2 of it used at home: %.2f %.2f %.2f",
       (double)s.house_kwh, (double)s.sun_kwh, (double)s.own_kwh);

    day(); for (int i = 0; i < N; i++) if (out[i] == 0) out[i] = NAN;
    CK(run() == 1 && all_house(400), "no value for the export while nothing goes back: 0");

    /* clouds within five minutes: both import and export are above 0 */
    day(); in[120] = 150; out[120] = 750; sun[120] = 1000;
    CK(run() == 1 && NEAR(house[120], 400), "import and export in the same five minutes");
    day(); in[120] = 0; out[120] = 2050;
    CK(run() == 1 && house[120] == 0, "a little below 0: 0");

    day(); in[50] = NAN;
    CK(run() == 1 && isnan(house[50]) && NEAR(house[51], 400) && s.known, "a missing meter value: no house value there, the totals stay");
    day(); for (int i = 100; i < 116; i++) in[i] = NAN;
    CK(run() == 1 && !s.known, "more than an hour missing: no totals");
}

static void test_gaps(void) {
    day(); for (int i = 0; i < N; i++) if (sun[i] == 0) sun[i] = NAN;
    sun[95] = sun[192] = 0;
    CK(run() == 1 && all_house(400) && s.known, "an inverter that reports nothing at night: 0");
    day(); for (int i = 0; i < 96; i++) sun[i] = NAN;
    CK(run() == 1 && isnan(house[95]) && isnan(house[0]), "no solar values up to a value of 2000 W: that was not the night");
    day(); for (int i = 200; i < N; i++) sun[i] = NAN;
    CK(run() == 1 && all_house(400), "nothing more after sunset");
    day(); for (int i = 200; i < N; i++) sun[i] = NAN;
    out[240] = 300;
    CK(run() == 1 && isnan(house[210]) && NEAR(house[199], 400), "no solar values while power goes back: not the night");
    day(); sun[130] = sun[131] = NAN;
    CK(run() == 1 && all_house(400), "ten minutes without solar values: a straight line");
    day(); sun[130] = sun[131] = sun[132] = NAN;
    CK(run() == 1 && isnan(house[131]) && NEAR(house[133], 400), "a quarter of an hour: not known");
}

static void test_no(void) {
    day(); for (int i = 0; i < N; i++) sun[i] = NAN;
    CK(run() == 0, "no solar values at all");
    day(); for (int i = 0; i < N; i++) sun[i] = 0;
    CK(run() == 0, "panels that made nothing: the chart as before");
    day(); for (int i = 0; i < N; i++) out[i] = NAN;
    CK(run() == 0, "a meter without export: at 0 while the sun shines, the use is not known");
    day(); for (int i = 0; i < N; i++) out[i] = 0;
    CK(run() == 0, "... also when it says 0");
    day(); in[120] = 0; out[120] = 0;
    CK(run() == 1, "once exactly 0: chance");
    day(); for (int i = 0; i < N; i++) in[i] = NAN;
    CK(run() == 0, "no meter values");
    /* a dark winter day: nothing goes back, that is no reason to doubt the meter */
    day(); for (int i = 0; i < N; i++) { sun[i] = i >= 110 && i < 180 ? 150 : 0; in[i] = 400 - sun[i]; out[i] = NAN; }
    CK(run() == 1 && all_house(400) && NEAR(s.own_kwh, s.sun_kwh), "a winter day without export: all the sun is used at home");
}

static void test_avg(void) {
    flow_avg_t a; memset(&a, 0, sizeof a);
    long ts = 0; double v = 0;
    const long t0 = 1798000200L - 1798000200L % 300;
    int r = 0;
    for (long t = t0 + 100; t < t0 + 300; t += 2) r += flow_avg_feed(&a, t, 1, 500, &ts, &v);
    CK(r == 0, "nothing before the five minutes are over, nor for the period before the start");
    CK(flow_avg_feed(&a, t0 + 300, 1, -900, &ts, &v) == 1 && ts == t0 + 300 && NEAR(v, 500), "the first period: from the start on");
    for (long t = t0 + 302; t < t0 + 600; t += 2) r += flow_avg_feed(&a, t, 1, t < t0 + 450 ? -900 : 300, &ts, &v);
    CK(r == 0 && flow_avg_feed(&a, t0 + 601, 1, 0, &ts, &v) == 1 && ts == t0 + 600 && NEAR(v, -300), "half -900, half 300: -300 (%.1f)", v);
    for (long t = t0 + 603; t < t0 + 900; t += 2) r += flow_avg_feed(&a, t, 0, 0, &ts, &v);
    memset(&a, 0, sizeof a);
    flow_avg_feed(&a, t0 + 700, 0, 0, &ts, &v);
    CK(flow_avg_feed(&a, t0 + 900, 0, 0, &ts, &v) == 0, "no reading in the whole period: nothing to write");
    flow_avg_feed(&a, t0 + 901, 1, 100, &ts, &v);
    CK(flow_avg_feed(&a, t0 + 3000, 1, 100, &ts, &v) == 1 && ts == t0 + 1200, "a long stall: the value belongs to its own period");
    CK(flow_avg_feed(&a, t0 + 300, 1, 100, &ts, &v) == 0, "the clock set back: nothing");
}

int main(void) {
    test_house(); test_gaps(); test_no(); test_avg();
    printf("use_sun_test: %d ok, %d failed\n", n_ok, n_bad);
    return n_bad ? 1 : 0;
}
