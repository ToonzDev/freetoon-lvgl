/* Host test for gas_flow.h: 5-minute gas flow from the P1's readings and the
 * meter's own stamps. Synthetic readings only.
 *   make test-gas-flow   (in src/) */
#include "../src/gas_flow.h"
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

static int fails = 0, checks = 0;
#define NEAR(a, b) (fabs((a) - (b)) < 0.01)
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

int main(void) {
    setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);   /* the Toon's Europe/Amsterdam */
    tzset();

    /* stamp parsing: local time, DST followed */
    long t0 = gas_flow_meter_ts(261221144506.0);         /* 21-12-2026 14:45:06 CET */
    CHECK(t0 == 1797860706L, "winter stamp: %ld", t0);
    CHECK(gas_flow_meter_ts(260701120000.0) - gas_flow_meter_ts(260701110000.0) == 3600, "summer hour");
    CHECK(gas_flow_meter_ts(0) == 0, "no stamp");
    CHECK(gas_flow_meter_ts(-1) == 0, "missing stamp");
    CHECK(gas_flow_meter_ts(261321144506.0) == 0, "month 13");
    CHECK(gas_flow_meter_ts(2612211445.0) == 0, "too few digits");

    gas_flow_t g = {0};
    long bin; double lph;

    /* first reading: only a baseline */
    gas_flow_feed(&g, 175.196, t0);
    CHECK(!gas_flow_take(&g, t0 + 60, &bin, &lph), "baseline writes nothing");

    /* polled again with the same stamp: nothing new */
    gas_flow_feed(&g, 175.196, t0);
    CHECK(!gas_flow_take(&g, t0 + 70, &bin, &lph), "same stamp ignored");

    /* next reading 5 min later, 0.050 m3 used -> 600 L/h in the 14:50 bin */
    long t1 = t0 + 300;                                   /* 14:50:06 */
    gas_flow_feed(&g, 175.246, t1);
    CHECK(gas_flow_take(&g, t1 + 4, &bin, &lph), "new reading writes");
    CHECK(bin == 1797861000L, "bin 14:50: %ld", bin);
    CHECK(NEAR(lph, 600.0), "600 L/h: %.2f", lph);
    CHECK(!gas_flow_take(&g, t1 + 10, &bin, &lph), "written once");

    /* meter clock a few seconds early: 14:54:58 still goes to 14:55, and only
     * once that bin has closed */
    long t2 = 1797861298L;                                /* 14:54:58 */
    gas_flow_feed(&g, 175.271, t2);
    CHECK(!gas_flow_take(&g, t2 + 1, &bin, &lph), "open bin waits");
    CHECK(gas_flow_take(&g, 1797861300L + GAS_FLOW_WRITE_LAG, &bin, &lph), "closed bin writes");
    CHECK(bin == 1797861300L, "bin 14:55: %ld", bin);
    CHECK(NEAR(lph, 0.025 * 1000 * 3600 / 292), "flow over the real 292 s: %.2f", lph);

    /* a missed reading: 10 min, 0.040 m3 -> 240 L/h average, one bin (15:05) */
    long t3 = t2 + 600;
    gas_flow_feed(&g, 175.311, t3);
    CHECK(gas_flow_take(&g, t3 + 10, &bin, &lph), "after a gap");
    CHECK(bin == 1797861900L && NEAR(lph, 240.0), "gap average: bin %ld %.2f", bin, lph);

    /* no gas used: a 0 bin, not a missing one */
    long t4 = t3 + 300;
    gas_flow_feed(&g, 175.311, t4);
    CHECK(gas_flow_take(&g, t4 + 10, &bin, &lph) && NEAR(lph, 0.0), "zero use: %.2f", lph);

    /* counter drops (new meter): re-base, no negative flow */
    long t5 = t4 + 300;
    gas_flow_feed(&g, 12.000, t5);
    CHECK(!gas_flow_take(&g, t5 + 10, &bin, &lph), "drop re-bases");
    gas_flow_feed(&g, 12.010, t5 + 300);
    CHECK(gas_flow_take(&g, t5 + 310, &bin, &lph) && NEAR(lph, 120.0), "new meter flows: %.2f", lph);

    /* stamp going back, and a gap over an hour: re-base only */
    gas_flow_feed(&g, 12.020, t5 - 600);
    CHECK(!gas_flow_take(&g, t5 + 400, &bin, &lph), "stamp back re-bases");
    gas_flow_feed(&g, 12.500, t5 - 600 + GAS_FLOW_MAX_GAP_S + 300);
    CHECK(!gas_flow_take(&g, t5 + 9999, &bin, &lph), "long gap re-bases");

    /* no reading or no stamp: ignored */
    gas_flow_t h = {0};
    gas_flow_feed(&h, 0, t0);
    gas_flow_feed(&h, 175.0, 0);
    CHECK(h.last_ts == 0 && h.last_m3 == 0, "no reading / no stamp ignored");

    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
