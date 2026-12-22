/* Which meter loggers FreeToon takes over from the meter adapter
 * (energy_loggers.h). Run: make test-energy-loggers in src/. */
#include "../src/energy_loggers.h"
#include <stdio.h>

static int n, failed;
static void check(int ok, const char * what) {
    n++;
    if (!ok) { failed++; printf("FAIL %s\n", what); }
}

/* elec_flow, elec_quantity_nt, elec_quantity_lt, gas_quantity, gas_flow */
static int mask(int source, int ha_on, const char * pw, const char * gas, const char * t1, const char * t2) {
    static const char * const l[] = { "elec_flow", "elec_quantity_nt", "elec_quantity_lt", "gas_quantity", "gas_flow" };
    energy_loggers_cfg_t c = { source, ha_on, pw, gas, t1, t2, { 0, 0, 0 } };
    int m = 0;
    for (int i = 0; i < 5; i++) m = m * 2 + energy_logger_is_ours(&c, l[i]);
    return m;
}

/* with a source per value: fp power, fe counters, fg gas (0 = automatic, else 1 + source) */
static int mask_v(int source, int fp, int fe, int fg, const char * t2) {
    static const char * const l[] = { "elec_flow", "elec_quantity_nt", "elec_quantity_lt", "gas_quantity", "gas_flow" };
    energy_loggers_cfg_t c = { source, 1, "p", "g", "a", t2, { fp, fe, fg } };
    int m = 0;
    for (int i = 0; i < 5; i++) m = m * 2 + energy_logger_is_ours(&c, l[i]);
    return m;
}

int main(void) {
    enum { FLOW = 16, COUNTERS = 8 + 4, GAS = 2 + 1, ALL = 31 };
    check(mask(0, 1, "p", "g", "a", "b") == 0,   "meter adapter: all loggers stay bound");
    check(mask(1, 0, "", "", "", "") == ALL,     "HomeWizard P1: all ours");
    check(mask(2, 0, "", "", "", "") == ALL,     "ESPHome P1: all ours");
    check(mask(3, 1, "", "", "", "") == 0,       "HA, no sensors: loggers stay bound");
    check(mask(3, 1, "p", "", "", "") == FLOW,   "HA, power only: counters and gas stay bound");
    check(mask(3, 1, "p", "g", "", "") == (FLOW | GAS), "HA, no counter entities: elec counters stay bound");
    check(mask(3, 1, "p", "g", "a", "") == (FLOW | GAS), "HA, only the low counter: both counters stay bound");
    check(mask(3, 1, "p", "g", "", "b") == (FLOW | GAS), "HA, only the normal counter: both counters stay bound");
    check(mask(3, 1, "", "", "a", "b") == COUNTERS, "HA, counters only: gas and power stay bound");
    check(mask(3, 1, "p", "", "a", "b") == (FLOW | COUNTERS), "HA, no gas entity: gas stays bound");
    check(mask(3, 1, "p", "g", "a", "b") == ALL, "HA, everything set: all ours");
    check(mask(3, 0, "p", "g", "a", "b") == 0,   "HA switched off: loggers stay bound");
    check(mask(9, 1, "p", "g", "a", "b") == 0,   "unknown source: loggers stay bound");

    enum { AUTO = 0, ADAPTER = 1, HW = 2, ESP = 3, HA = 4 };
    int same = 1, own = 1;
    for (int s = 0; s < 4; s++) for (int v = 0; v < 3; v++) {
        energy_loggers_cfg_t c = { s, 1, "p", "g", "a", "b", { 0, 0, 0 } };
        if (energy_value_source(&c, v) != s || energy_value_fixed(&c, v) || !energy_value_hw_writes(&c, v)) same = 0;
        for (int f = 1; f <= 4; f++) {
            c.fixed[0] = c.fixed[1] = c.fixed[2] = 0; c.fixed[v] = f;
            for (int o = 0; o < 3; o++)
                if (energy_value_source(&c, o) != (o == v ? f - 1 : s)) own = 0;
            if (energy_value_hw_writes(&c, v) != (f == HW)) own = 0;
        }
    }
    check(same, "automatic: every value follows energy_source, for all four");
    check(own,  "a picked source changes its own value only");
    check(mask_v(0, HA, AUTO, AUTO, "b") == FLOW,         "adapter + HA for the power: only elec_flow is ours");
    check(mask_v(1, AUTO, ADAPTER, AUTO, "b") == (FLOW | GAS), "HomeWizard + adapter for the counters: counters stay bound");
    check(mask_v(1, AUTO, AUTO, ADAPTER, "b") == (FLOW | COUNTERS), "HomeWizard + adapter for the gas: gas stays bound");
    check(mask_v(0, ADAPTER, HW, HA, "b") == (COUNTERS | GAS), "three different sources");
    check(mask_v(0, AUTO, HA, AUTO, "") == 0,              "HA picked for the counters with one sensor: stay bound");
    check(mask_v(3, ADAPTER, ADAPTER, ADAPTER, "b") == 0,  "all three back on the adapter: all stay bound");
    energy_loggers_cfg_t bad = { 1, 0, "", "", "", "", { 9, -1, 0 } };
    check(energy_value_source(&bad, 0) == 1 && energy_value_source(&bad, 1) == 1, "a value out of range counts as automatic");

    energy_loggers_watch_t w = { 0, 0 };
    check(!energy_loggers_changed(&w, 0),        "watch: nothing changed");
    check(!energy_loggers_changed(&w, ALL),      "watch: a change waits for a second look");
    check(energy_loggers_changed(&w, ALL),       "watch: still there: sync");
    check(!energy_loggers_changed(&w, ALL),      "watch: one sync per change");
    check(!energy_loggers_changed(&w, FLOW) && energy_loggers_changed(&w, FLOW), "watch: the next change syncs too");
    check(!energy_loggers_changed(&w, 0) && !energy_loggers_changed(&w, FLOW) && !energy_loggers_changed(&w, FLOW),
          "watch: changed and put back: no sync");
    check(!energy_loggers_changed(&w, GAS) && !energy_loggers_changed(&w, ALL) && energy_loggers_changed(&w, ALL),
          "watch: only the final set syncs");
    printf("%d checks, %d failed\n", n, failed);
    return failed != 0;
}
