/* Host test for stats_now.h: the number next to the Statistics "Nu" graph.
 *   make test-stats-now   (in src/) */
#include "../src/stats_now.h"
#include <stdio.h>

static int fails = 0, checks = 0;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define N(a) (int)(sizeof(a) / sizeof(a)[0])

int main(void) {
    /* an hour with the heating on for 20 minutes, L/h */
    const double hour[] = { 0, 0, 0, 240, 1490, 1330, 920, 0, 0, 0, 0, 0 };
    CHECK(fabs(stats_now_average(hour, N(hour)) - 3980.0 / 12) < 0.001, "average of the hour, zeros included");
    CHECK(stats_now_latest(hour, N(hour)) == 0, "heating off again: 0 now, not the hour's use");
    CHECK(stats_now_latest(hour, 6) == 1330, "heating on: the newest slot");

    /* the slot that is still open, and one just closed, have no value yet */
    const double open[] = { 0, 500, 700, NAN, NAN };
    CHECK(stats_now_latest(open, N(open)) == 700, "open slots skipped");
    CHECK(stats_now_average(open, N(open)) == 400, "empty slots do not count as 0");

    /* nothing written for a while: no old value passed off as now */
    const double old[] = { 900, NAN, NAN, NAN, NAN };
    CHECK(isnan(stats_now_latest(old, N(old))), "too old");
    const double none[] = { NAN, NAN };
    CHECK(isnan(stats_now_latest(none, N(none))) && isnan(stats_now_average(none, N(none))), "all empty");
    CHECK(isnan(stats_now_latest(none, 0)) && isnan(stats_now_average(none, 0)), "no samples");

    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
