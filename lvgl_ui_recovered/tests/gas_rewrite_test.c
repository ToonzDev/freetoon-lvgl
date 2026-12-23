/* Host test for gas_rewrite.h: the closed hour's gas reading is written a
 * second time after hcb_rrd's sample at +60 s. Synthetic times only.
 *   make test-gas-rewrite   (in src/) */
#include "../src/gas_rewrite.h"
#include <stdio.h>

static int fails = 0, checks = 0;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

int main(void) {
    const long bh = 1797850800;          /* an hour boundary */
    gas_rewrite_t g = {0};

    /* nothing armed: never due */
    CHECK(!gas_rewrite_due(&g, bh + 100), "not armed");

    /* armed on the hour: not before +90 s (hcb_rrd samples at +60) */
    gas_rewrite_arm(&g, bh, 175196.0);
    CHECK(!gas_rewrite_due(&g, bh), "on the hour");
    CHECK(!gas_rewrite_due(&g, bh + 60), "at hcb_rrd's sample");
    CHECK(!gas_rewrite_due(&g, bh + GAS_REWRITE_DELAY_S - 1), "just before the delay");

    /* due at +90 s, with the bin and value written on the hour */
    CHECK(gas_rewrite_due(&g, bh + GAS_REWRITE_DELAY_S), "due at the delay");
    CHECK(g.bin == bh && g.value == 175196.0, "bin %ld value %.0f", g.bin, g.value);

    /* once written, not again */
    gas_rewrite_done(&g);
    CHECK(!gas_rewrite_due(&g, bh + 200), "only once");

    /* the poller stalled past the next hour: dropped, no write into an old bin */
    gas_rewrite_arm(&g, bh, 175196.0);
    CHECK(!gas_rewrite_due(&g, bh + 3600), "stale rewrite dropped");
    CHECK(g.bin == 0, "stale rewrite cleared");

    /* a late tick inside the hour still writes */
    gas_rewrite_arm(&g, bh, 175300.0);
    CHECK(gas_rewrite_due(&g, bh + 1800), "late tick in the same hour");

    /* a new hour re-arms with its own bin */
    gas_rewrite_arm(&g, bh + 3600, 175400.0);
    CHECK(!gas_rewrite_due(&g, bh + 3600 + 30), "new hour not yet due");
    CHECK(gas_rewrite_due(&g, bh + 3600 + 95) && g.bin == bh + 3600, "new hour due");

    /* the reading of the hour arrives just after it: that one is written */
    gas_rewrite_arm(&g, bh, 175196.0);
    CHECK(gas_rewrite_value(&g, bh + 90, 175343.0) == 175343.0, "the newer reading");
    CHECK(gas_rewrite_value(&g, bh + 90, 175196.0) == 175196.0, "no newer reading");
    CHECK(gas_rewrite_value(&g, bh + 90, 0) == 175196.0, "no reading now");
    CHECK(gas_rewrite_value(&g, bh + 1800, 175999.0) == 175196.0, "a late tick: not half an hour's use of the next hour");
    CHECK(!gas_rewrite_day(&g), "an hour that is not a day's end");
    gas_rewrite_arm(&g, bh - bh % 86400, 175196.0);
    CHECK(gas_rewrite_day(&g), "midnight UTC closes the day too");

    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
