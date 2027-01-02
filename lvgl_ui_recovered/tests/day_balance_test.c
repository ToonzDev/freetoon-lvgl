/* Host test for the house's own use of today: the sum (day_balance.h) and when the counters at 00:00 are taken, kept
 * and used (day_totals.c, on a fake clock with fake counters). Synthetic values. */
#define _GNU_SOURCE
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static time_t g_now;
static time_t fake_time(time_t * t) { if (t) *t = g_now; return g_now; }
#define time(x) fake_time(x)

#include "../src/day_totals.c"

/* ---- the world day_totals.c looks at ---- */
settings_t settings;
static double w_in_nt, w_in_lt, w_out_nt, w_out_lt, w_sun;      /* counters now, Wh */
static int    w_sun_own = 1, w_adapter_sun, w_meter = 1, w_battery;
static const char * w_src = "HomeWizard P1";
static double h_nt = NAN, h_lt = NAN, h_ont = NAN, h_olt = NAN, h_sun = NAN;   /* the history at 00:00 */
static int    h_calls;

int energy_readings(energy_readings_t * r) {
    r->elec_normal_wh = r->elec_low_wh = r->prod_normal_wh = r->prod_low_wh = r->gas_l = NAN;
    r->source = NULL;
    if (!w_meter) return 0;
    #define P(x) ((x) > 0 ? (x) : NAN)                          /* as energy.c: 0 is "not known" */
    r->elec_normal_wh = P(w_in_nt); r->elec_low_wh = P(w_in_lt);
    r->prod_normal_wh = P(w_out_nt); r->prod_low_wh = P(w_out_lt);
    r->source = w_src;
    return 1;
}
int solar_rrd_total_wh(double * wh) { if (!w_sun_own) return 0; if (wh) *wh = w_sun; return 1; }
int meteradapter_have_solar(void) { return w_adapter_sun; }
int tile_ext_kind(int slot) { return slot == TILE_EXT_EBAT && w_battery ? TEXT_HA : TEXT_NONE; }
int hist_value_at(const char * s, const char * res, long ts, double * v, int flags) {
    (void)res; (void)ts; (void)flags; h_calls++;
    double x = !strcmp(s, "elec_quantity_nt") ? h_nt : !strcmp(s, "elec_quantity_lt") ? h_lt :
               !strcmp(s, "elec_quantity_nt_produ") ? h_ont : !strcmp(s, "elec_quantity_lt_produ") ? h_olt : h_sun;
    if (isnan(x)) return 0;
    *v = x;
    return 1;
}
int hist_delta(const char * s, const char * res, long from, long to, double * d, double * latest, int flags) {
    (void)s; (void)res; (void)from; (void)to; (void)flags;
    if (isnan(h_sun)) return 0;
    *d = w_sun - h_sun; *latest = w_sun;
    return 2;
}

static int n_ok, n_bad;
#define CK(c, ...) do { if (c) n_ok++; else { n_bad++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define NEAR(a, b) (fabs((double)(a) - (double)(b)) < 0.002)

static time_t at(int d, int h, int m) {                        /* December 2026, local time */
    struct tm tm; memset(&tm, 0, sizeof tm);
    tm.tm_year = 126; tm.tm_mon = 11; tm.tm_mday = d; tm.tm_hour = h; tm.tm_min = m; tm.tm_isdst = -1;
    return mktime(&tm);
}
static void restart(void) {                                    /* the UI starts again: only the file is left */
    g_hold = (day_hold_t){ NAN, NAN }; g_day = -1; g_have = 0; g_src[0] = 0; g_hist_day = -1; g_hist_sun = -1; g_adapter_sun = NAN;
    memset(&g_tick, 0, sizeof g_tick); g_tick.seen = -1;
}
static day_totals_t got(void) { day_totals_t t; day_totals_get(&t); return t; }

static void sums(void) {
    day_regs_t a = { 10000000, 9000000, 3000000, 1000000, 500000 }, b = a;
    CK(day_house_wh(&b, &a) == 0, "nothing moved: 0");
    b.in_nt += 2000; b.in_lt += 1500; b.sun += 9000; b.out_nt += 4000;
    CK(NEAR(day_house_wh(&b, &a), 8500), "3.5 bought + 9 made - 4 delivered = 8.5 kWh");
    b.out_nt = b.out_lt = NAN;
    CK(isnan(day_house_wh(&b, &a)), "no export counter now: not known, not 12.5");
    b = a; b.sun = NAN;
    CK(isnan(day_house_wh(&b, &a)), "no solar counter: not known");
    b = a; b.in_nt = b.in_lt = NAN;
    CK(isnan(day_house_wh(&b, &a)), "no import counter: not known");
    b = a; b.in_lt = NAN;
    CK(isnan(day_house_wh(&b, &a)), "one tariff that was there at 00:00 is gone: not known");
    a.in_lt = b.in_lt = NAN; b.in_nt += 700;
    CK(NEAR(day_house_wh(&b, &a), 700), "a meter with one tariff");
    a = (day_regs_t){ 10000000, 9000000, 3000000, NAN, 500000 }; b = a; b.out_lt = 300; b.in_nt += 1000;
    CK(NEAR(day_house_wh(&b, &a), 700), "the first export in the low hours ever: counts from 0");
    a = (day_regs_t){ 10000000, 9000000, NAN, NAN, 500000 }; b = a; b.out_nt = 3000000; b.sun += 5000;
    CK(isnan(day_house_wh(&b, &a)), "an export counter of 3000 kWh without a value at 00:00: not known");
    a = (day_regs_t){ 10000000, 9000000, 3000000, 1000000, 500000 }; b = a; b.in_nt = 12000;
    CK(isnan(day_house_wh(&b, &a)), "the meter was replaced: not known");
    b = a; b.in_nt += 400000;
    CK(isnan(day_house_wh(&b, &a)), "400 kWh in a day: another meter");
    b = a; b.out_nt += 100;
    CK(day_house_wh(&b, &a) == 0, "a little below 0 (meters read at another second): 0");
    b.out_nt += 2000;
    CK(isnan(day_house_wh(&b, &a)), "2 kWh below 0: not known");

    /* a solar counter that stands still for some minutes while the panels deliver */
    day_hold_t k = { NAN, NAN };
    a = (day_regs_t){ 10000000, 9000000, 3000000, 1000000, 500000 }; b = a;
    b.sun += 5000; b.out_nt += 3000; b.in_nt += 1000;
    CK(NEAR(day_house_hold(&k, &b, &a), 3000), "3 kWh");
    b.out_nt += 700;
    CK(NEAR(day_house_hold(&k, &b, &a), 3000), "0.7 kWh delivered, no new solar reading: still 3 kWh, not 2.3");
    b.out_nt += 4000;
    CK(NEAR(day_house_hold(&k, &b, &a), 3000), "... also when the sum is far below 0 by now");
    b.sun += 4900;
    CK(NEAR(day_house_hold(&k, &b, &a), 3200), "the solar reading comes: 3.2 kWh");
    b.in_nt += 300;
    CK(NEAR(day_house_hold(&k, &b, &a), 3500), "bought from the grid: counts at once");
    b.sun += 1; b.out_nt += 101;
    CK(NEAR(day_house_hold(&k, &b, &a), 3400), "a new solar reading may correct it down");
    b.in_nt = NAN;
    CK(isnan(day_house_hold(&k, &b, &a)), "the meter is away: not known, whatever was held");
}

static void days(void) {
    w_in_nt = 10000000; w_in_lt = 9000000; w_out_nt = 3000000; w_out_lt = 1000000; w_sun = 500000;
    /* the first day, started at noon: a P1 meter has no export in the history */
    g_now = at(20, 12, 0); h_nt = 9998000; h_lt = 8999000; h_sun = 497000;
    day_tick();
    CK(got().house_kwh < 0, "first day without the export of 00:00: the house is not known");
    CK(NEAR(got().sun_kwh, 3.0), "... the panels are, from the history: %.3f", (double)got().sun_kwh);
    int c = h_calls;
    for (int k = 0; k < 19; k++) { g_now += 30; day_tick(); }
    CK(h_calls == c, "the history is not asked again within 10 minutes (%d calls)", h_calls - c);
    /* midnight passes */
    g_now = at(20, 23, 59) + 45; w_in_lt += 5000; day_tick();
    g_now = at(21, 0, 0) + 15;
    CK(got().house_kwh < 0 && got().sun_kwh < 0, "just after midnight: nothing of yesterday");
    day_tick();
    CK(got().house_kwh == 0 && got().sun_kwh == 0, "the counters are taken: 0 and 0");
    g_now = at(21, 7, 30); w_in_lt += 1800; day_tick();
    CK(NEAR(got().house_kwh, 1.8) && got().sun_kwh == 0, "07:30, before the sun: what was bought");
    g_now = at(21, 14, 0); w_in_nt += 700; w_sun += 6200; w_out_nt += 3100; day_tick();
    CK(NEAR(got().house_kwh, 1.8 + 0.7 + 6.2 - 3.1) && NEAR(got().sun_kwh, 6.2), "14:00: house %.3f sun %.3f",
       (double)got().house_kwh, (double)got().sun_kwh);
    CK(NEAR(got().in_kwh, 2.5) && NEAR(got().out_kwh, 3.1), "bought %.3f delivered %.3f", (double)got().in_kwh, (double)got().out_kwh);
    /* a restart keeps the day, without the history */
    restart(); h_nt = h_lt = h_sun = NAN; c = h_calls;
    CK(got().house_kwh < 0, "right after a restart: not known yet");
    w_sun_own = 0; day_tick(); w_sun_own = 1;              /* the solar thread is not up yet */
    day_tick();
    CK(NEAR(got().house_kwh, 5.6) && NEAR(got().sun_kwh, 6.2) && h_calls == c, "after a restart: the same totals, from the file");
    /* the meter is away for a moment, another meter answers */
    w_meter = 0;
    CK(got().house_kwh < 0 && NEAR(got().sun_kwh, 6.2), "the P1 is away: only the panels");
    w_meter = 1; w_src = "happ_pwrusage dataset";
    CK(got().house_kwh < 0 && got().in_kwh < 0 && got().out_kwh < 0, "another meter than at 00:00: not known");
    w_src = "HomeWizard P1";
    CK(NEAR(got().house_kwh, 5.6), "the P1 is back");
    w_battery = 1;
    CK(got().house_kwh < 0 && NEAR(got().sun_kwh, 6.2), "a home battery: only the panels");
    CK(NEAR(got().in_kwh, 2.5) && NEAR(got().out_kwh, 3.1), "a home battery: the grid is known");
    w_battery = 0;
    /* a restart on the next day: yesterday's file is not used */
    g_now = at(22, 9, 0); restart(); day_tick();
    CK(got().house_kwh < 0 && got().sun_kwh < 0, "off over midnight, nothing in the history: not known");
    /* the meter adapter: the history has every counter */
    h_nt = w_in_nt - 500; h_lt = w_in_lt - 900; h_ont = w_out_nt - 200; h_olt = w_out_lt; h_sun = w_sun - 1000;
    g_now += 601; day_tick();
    CK(NEAR(got().house_kwh, 0.5 + 0.9 + 1.0 - 0.2), "off over midnight, all in the history: %.3f", (double)got().house_kwh);
    /* the source is away at midnight, back at 00:09; and only at 00:40 */
    h_nt = h_lt = h_ont = h_olt = h_sun = NAN;
    g_now = at(22, 23, 59) + 45; day_tick();
    w_meter = 0; g_now = at(23, 0, 0) + 15; day_tick(); w_meter = 1;
    CK(got().house_kwh < 0, "the P1 is away at midnight");
    g_now = at(23, 0, 9); day_tick();
    CK(got().house_kwh == 0, "back at 00:09: from then on");
    g_now = at(23, 23, 59) + 45; day_tick();
    w_meter = 0; g_now = at(24, 0, 0) + 15; day_tick(); w_meter = 1; g_now = at(24, 0, 40); day_tick();
    CK(got().house_kwh < 0, "back at 00:40: that day is not known");
}

static void other(void) {
    /* no panels: no totals, nothing asked */
    restart(); w_sun_own = 0; w_adapter_sun = 0; g_now = at(25, 12, 0); int c = h_calls; day_tick();
    CK(got().house_kwh < 0 && got().sun_kwh < 0 && h_calls == c, "no panels: nothing");
    /* only a solar meter on the meter adapter: its counter comes from the history */
    w_adapter_sun = 1; w_src = "happ_pwrusage dataset"; w_sun = 800000; h_sun = 795000;
    h_nt = w_in_nt - 1000; h_lt = w_in_lt; h_ont = w_out_nt - 1500; h_olt = w_out_lt;
    day_tick();
    CK(NEAR(got().sun_kwh, 5.0) && NEAR(got().house_kwh, 1.0 + 5.0 - 1.5), "the adapter's solar meter: house %.3f sun %.3f",
       (double)got().house_kwh, (double)got().sun_kwh);
    w_sun += 600; g_now += 61; day_tick();
    CK(NEAR(got().sun_kwh, 5.6) && NEAR(got().house_kwh, 5.1), "... and follows it every minute");
    /* a client */
    settings.client_mode = 1;
    CK(got().house_kwh < 0, "a client before its master's first frame");
    day_totals_master(&(day_totals_t){ 5.1f, 8.4f, 4.4f, 1.1f }, 0);
    CK(NEAR(got().sun_kwh, 5.1) && NEAR(got().house_kwh, 8.4), "a client shows its master's totals");
    g_now += 301;
    CK(got().house_kwh < 0, "the master is silent for 5 minutes: nothing");
    CK(!day_totals_battery(), "the master has no battery");
    day_totals_master(&(day_totals_t){ -1, -1, -1, -1 }, 1);
    CK(day_totals_battery(), "the master has a home battery: the client knows");
    CK(got().sun_kwh < 0 && got().house_kwh < 0, "a master without panels");
    settings.client_mode = 0;
    CK(!day_totals_battery(), "no client any more: its own setting");
}

int main(void) {
    char dir[] = "/tmp/daybalXXXXXX";
    if (!mkdtemp(dir)) return 1;
    setenv("TOONUI_DATA_DIR", dir, 1);
    setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1); tzset();
    sums(); days(); other();
    char f[64]; snprintf(f, sizeof f, "%s/freetoon_daytotals.txt", dir); remove(f); rmdir(dir);
    printf("day_balance_test: %d ok, %d failed\n", n_ok, n_bad);
    return n_bad ? 1 : 0;
}
