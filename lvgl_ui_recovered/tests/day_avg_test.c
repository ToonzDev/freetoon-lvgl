/* Host test of day_avg.c: what is normal for a day, on a made-up history.  make test-day-avg */
#include "../src/day_avg.c"
#include <string.h>

settings_t settings;
static int fails, checks;
#define CK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define NEAR(a, b) (fabs((double)(a) - (b)) < 0.001)

#define NOW (20700L * 86400 + 50000)
static int h_lt, h_water, h_fail;
/* a day: 4000 + 3000 Wh, 2500 l gas, 1200 Wh sun, 240 l water; day 20695 (the newest but four) ten times as much gas */
int hist_read(const char * s, const char * res, long from, long to, int max, hist_pt_t * out, int flags) {
    (void)flags;
    if (h_fail) return HIST_EUNREACH;
    int water = !strcmp(s, "water_quantity"), n = 0;
    if ((water && !h_water) || (!strcmp(s, "elec_quantity_lt") && !h_lt)) return HIST_ENOSERIES;
    CK(!strcmp(res, water ? "10yrhours" : "10yrdays"), "%s in %s", s, res);
    CK(from == 20686L * 86400 && to == 20700L * 86400, "%s: %ld .. %ld", s, from, to);
    double per = !strcmp(s, "elec_quantity_nt") ? 4000 : !strcmp(s, "elec_quantity_lt") ? 3000 : !strcmp(s, "gas_quantity") ? 2500 : water ? 240 : 1200;
    long step = water ? 3600 : 86400;
    for (long t = from; t <= to; t += step) {
        CK(n < max, "%s: no room", s);
        if (n == max) break;
        out[n].ts = t;
        out[n].v = 5e6 + per * (double)(t - 20000L * 86400) / 86400 + (!strcmp(s, "gas_quantity") && t > 20695L * 86400 ? 22500 : 0);
        n++;
    }
    return n;
}

int main(void) {
    hist_pt_t r[6];
    for (int i = 0; i < 6; i++) r[i] = (hist_pt_t){ (100 + i) * 86400L, 1000.0 * i };
    CK(NEAR(day_avg_calc(r, 6), 1000), "1000 a day: %f", day_avg_calc(r, 6));
    CK(isnan(day_avg_calc(r, 3)) && NEAR(day_avg_calc(r, 4), 1000), "two days say nothing, three do");
    CK(isnan(day_avg_calc(r, 0)), "nothing");
    r[2].v = r[3].v = NAN;
    CK(NEAR(day_avg_calc(r, 6), 1000), "days without a reading: spread");
    r[2].v = 2000; r[3].v = 10; r[4].v = 1010; r[5].v = 2010;
    CK(NEAR(day_avg_calc(r, 6), 1000), "a new meter: %f", day_avg_calc(r, 6));
    r[3].v = 2000; r[4].v = 9e6; r[5].v = 9e6 + 4000;
    CK(NEAR(day_avg_calc(r, 6), 1500), "an impossible jump: %f", day_avg_calc(r, 6));
    for (int i = 0; i < 6; i++) r[i].v = 700;
    CK(day_avg_calc(r, 6) == 0, "nothing used: 0");

    CK(day_avg_get(DAVG_GAS) < 0 && day_avg_get(-1) < 0 && day_avg_get(DAVG_N) < 0, "not read yet");
    h_lt = h_water = 1;
    CK(day_avg_read(NOW) == 1, "read");
    CK(NEAR(day_avg_get(DAVG_ELEC), 7), "electricity %.3f", (double)day_avg_get(DAVG_ELEC));
    CK(NEAR(day_avg_get(DAVG_GAS), 2.5 + 22.5 / 14), "gas %.3f", (double)day_avg_get(DAVG_GAS));
    CK(NEAR(day_avg_get(DAVG_SUN), 1.2), "sun %.3f", (double)day_avg_get(DAVG_SUN));
    CK(NEAR(day_avg_get(DAVG_WATER), 0.24), "water %.3f", (double)day_avg_get(DAVG_WATER));
    h_lt = h_water = 0;
    CK(day_avg_read(NOW) == 1 && NEAR(day_avg_get(DAVG_ELEC), 4) && day_avg_get(DAVG_WATER) < 0, "one tariff, no water meter");
    h_fail = 1;
    CK(day_avg_read(NOW) == 0 && day_avg_get(DAVG_ELEC) < 0, "the history cannot be reached: not known");
    printf("day_avg: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
