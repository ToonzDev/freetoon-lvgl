/* Stroom en gas (energy_mix.h) for every combination of settings, and the chart shift of rrd_repair.c
 * (rrd_shift_compute). Run: make test-energy-mix in src/.
 *
 * What must hold whatever the user picks:
 *   - each of the three values comes from exactly one meter, and storing a choice gives back the same choice;
 *   - after a choice nothing is "automatic": a HomeWizard that is added but not in use never writes history;
 *   - every history logger is written by one side only: FreeToon for a P1 / Home Assistant value, hcb_rrd's
 *     meter adapter sampling for an adapter value (energy_logger_is_ours);
 *   - removing a meter moves only its own values, to a meter that has them. */
#include "../src/energy_mix.h"
#include "../src/rrd_repair.h"
#include <math.h>
#include <stdio.h>

static int n, failed;
static void check(int ok, const char * what) {
    n++;
    if (!ok) { failed++; if (failed < 30) printf("FAIL %s\n", what); }
}

static const char * const LOGGERS[] = { "elec_flow", "elec_quantity_nt", "elec_quantity_lt", "gas_quantity", "gas_flow" };
static const int LOGGER_VAL[] = { ENERGY_VAL_POWER, ENERGY_VAL_ELEC, ENERGY_VAL_ELEC, ENERGY_VAL_GAS, ENERGY_VAL_GAS };

int main(void) {
    int combos = 0, ok_one = 1, ok_round = 1, ok_fixed = 1, ok_hw = 1, ok_logger = 1, ok_count = 1;
    for (int s = 0; s < 4; s++)
    for (int f0 = 0; f0 <= 4; f0++) for (int f1 = 0; f1 <= 4; f1++) for (int f2 = 0; f2 <= 4; f2++)
    for (int ha = 0; ha < 8; ha++) for (int on = 0; on < 2; on++) {
        const char * pw = ha & 1 ? "sensor.p" : "", * gas = ha & 2 ? "sensor.g" : "", * t = ha & 4 ? "sensor.t" : "";
        energy_loggers_cfg_t c = { s, on, pw, gas, t, t, { f0, f1, f2 } };
        int has_ha = on ? ((ha & 1) << ENERGY_VAL_POWER | (ha & 4 ? 1 << ENERGY_VAL_ELEC : 0) | (ha & 2 ? 1 << ENERGY_VAL_GAS : 0)) : 0;
        int src[3];
        energy_mix_load(&c, has_ha, src);
        combos++;
        for (int v = 0; v < 3; v++) if (src[v] < 0 || src[v] >= ENERGY_N_METERS) ok_one = 0;
        int es, fx[3];
        energy_mix_store(src, &es, fx);
        energy_loggers_cfg_t d = { es, 1, "sensor.p", "sensor.g", "sensor.t", "sensor.t", { fx[0], fx[1], fx[2] } };
        int k = energy_mix_count(src);
        if (k < 1 || k > 3 || (k == 1) != energy_mix_single(src)) ok_count = 0;
        for (int v = 0; v < 3; v++) {
            if (energy_value_source(&d, v) != src[v]) ok_round = 0;
            if (!energy_value_fixed(&d, v)) ok_fixed = 0;
            if (energy_value_hw_writes(&d, v) != (src[v] == ENERGY_SRC_HOMEWIZARD)) ok_hw = 0;
        }
        for (int l = 0; l < 5; l++) {
            int ours = energy_logger_is_ours(&d, LOGGERS[l]);
            int m = src[LOGGER_VAL[l]];
            int want = m == ENERGY_SRC_HOMEWIZARD || m == ENERGY_SRC_ESPHOME || m == ENERGY_SRC_HA;   /* all sensors set in d */
            if (ours != want) ok_logger = 0;
        }
    }
    printf("%d combinations of energy_source, src_* and Home Assistant sensors\n", combos);
    check(ok_one,    "every value comes from one of the four meters");
    check(ok_round,  "storing a choice gives back the same choice for every value");
    check(ok_fixed,  "a stored choice is fixed for every value: nothing automatic");
    check(ok_hw,     "a HomeWizard P1 writes history only for the values it is chosen for");
    check(ok_logger, "every logger is written by one side: FreeToon for a P1 / HA value, the adapter for an adapter value");
    check(ok_count,  "the number of meters in use is 1 to 3");

    {   /* automatic with Home Assistant: a value without a sensor stays with the adapter */
        energy_loggers_cfg_t c = { ENERGY_SRC_HA, 1, "sensor.p", "", "", "", { 0, 0, 0 } };
        int src[3];
        energy_mix_load(&c, 1 << ENERGY_VAL_POWER, src);
        check(src[0] == ENERGY_SRC_HA && src[1] == ENERGY_SRC_ADAPTER && src[2] == ENERGY_SRC_ADAPTER,
              "automatic HA with only a power sensor: the counters come from the adapter");
    }
    {   /* energy_source is the meter of most values */
        int src[3] = { ENERGY_SRC_HA, ENERGY_SRC_ESPHOME, ENERGY_SRC_ESPHOME }, es, fx[3];
        energy_mix_store(src, &es, fx);
        check(es == ENERGY_SRC_ESPHOME, "energy_source: the meter of two values, not the power's");
        int one[3] = { 2, 2, 2 };
        energy_mix_store(one, &es, fx);
        check(es == 2 && fx[0] == 3 && fx[1] == 3 && fx[2] == 3, "voor alles: one meter, all three fixed to it");
    }

    /* removing a meter: every set of meters, every choice, every Home Assistant set */
    int ok_gone = 1, ok_kept = 1, ok_has = 1;
    for (unsigned pm = 0; pm < 16; pm++) for (int gone = 0; gone < 4; gone++) for (int hh = 0; hh < 8; hh++)
    for (int a = 0; a < 4; a++) for (int b = 0; b < 4; b++) for (int g = 0; g < 4; g++) {
        int has[4] = { ENERGY_HAS_ALL, ENERGY_HAS_ALL, ENERGY_HAS_ALL, hh };
        int src[3] = { a, b, g }, before[3] = { a, b, g };
        energy_mix_after_remove(src, gone, pm, has);
        unsigned left = pm & ~(1u << gone);
        for (int v = 0; v < 3; v++) {
            if (before[v] != gone && src[v] != before[v]) ok_kept = 0;
            if (before[v] == gone) {
                if (src[v] == gone && gone != ENERGY_SRC_ADAPTER) ok_gone = 0;
                int any = 0;
                for (int m = 0; m < 4; m++) if ((left & (1u << m)) && (has[m] & (1 << v))) any = 1;
                if (any && (!(left & (1u << src[v])) || !(has[src[v]] & (1 << v)))) ok_has = 0;
                if (!any && src[v] != ENERGY_SRC_ADAPTER) ok_has = 0;
            }
        }
    }
    check(ok_gone, "after the bin no value comes from the removed meter");
    check(ok_kept, "the bin moves only the values of the removed meter");
    check(ok_has,  "a moved value goes to a meter that is left and has it (else the adapter)");
    {
        int has[4] = { 7, 7, 7, 7 }, src[3] = { 1, 2, 2 };
        energy_mix_after_remove(src, 1, 0x7, has);
        check(src[0] == 2, "the power of a removed meter goes to the meter in use for most values");
    }

    /* a value of a meter that is not there: every set of meters, every choice, every Home Assistant set */
    int ok_ad = 1, ok_stay = 1, ok_cnt = 1;
    for (unsigned pm = 0; pm < 16; pm++) for (int hh = 0; hh < 8; hh++)
    for (int a = 0; a < 4; a++) for (int b = 0; b < 4; b++) for (int g = 0; g < 4; g++) {
        int has[4] = { ENERGY_HAS_ALL, ENERGY_HAS_ALL, ENERGY_HAS_ALL, hh };
        int src[3] = { a, b, g }, before[3] = { a, b, g }, moved = energy_mix_adopt(src, pm, has), m2 = 0;
        for (int v = 0; v < 3; v++) {
            m2 += src[v] != before[v];
            int any = 0;
            for (int m = 0; m < 4; m++) if ((pm & (1u << m)) && (has[m] & (1 << v))) any = 1;
            if ((pm & (1u << before[v])) || !any) { if (src[v] != before[v]) ok_stay = 0; }
            else if (!(pm & (1u << src[v])) || !(has[src[v]] & (1 << v))) ok_ad = 0;
        }
        if (moved != m2) ok_cnt = 0;
    }
    check(ok_ad,   "a value of a meter that is not there goes to one that is there and has it");
    check(ok_stay, "a value of a meter that is there stays, and so does one no meter has");
    check(ok_cnt,  "the number of moved values is right");
    {
        int has[4] = { 7, 7, 7, 1 << ENERGY_VAL_POWER | 1 << ENERGY_VAL_GAS }, src[3] = { 0, 0, 3 };
        check(energy_mix_adopt(src, 1u << ENERGY_SRC_HA, has) == 1 && src[0] == ENERGY_SRC_HA && src[1] == 0 && src[2] == ENERGY_SRC_HA,
              "adapter removed, Home Assistant with power and gas: the power goes to Home Assistant");
    }

    /* the compare at the change */
    check(energy_mix_jump(1094.1, 1284.5, 0.5) == 1,  "gas 1094,1 against 1284,5: the chart would jump");
    check(energy_mix_jump(1284.50, 1284.512, 0.5) == 0, "readings a few litres apart meet");
    check(energy_mix_jump(-1, 1284.5, 0.5) == -1,     "no reading of the old meter: can't tell");
    check(energy_mix_jump(1284.5, 0, 0.5) == -1,      "no reading of the new meter: can't tell");

    /* the shift: old readings get the difference, newer ones and empty slots stay */
    rrd_pt_t p[5] = { { 100, 1000.0 }, { 200, NAN }, { 300, 1010.0 }, { 400, 2200.0 }, { 500, 2210.0 } };
    double out[5];
    rrd_shift_compute(p, 5, 300, 1190.0, out);
    check(out[0] == 2190.0 && isnan(out[1]) && out[2] == 2200.0, "readings at or before the change move up by the difference");
    check(out[3] == 2200.0 && out[4] == 2210.0, "readings after the change stay");
    check(out[2] - out[0] == p[2].v - p[0].v, "the bars (differences) before the change stay as they were");
    check(out[3] - out[2] == 0.0, "no step at the change any more");

    printf("%d checks, %d failed\n", n, failed);
    return failed ? 1 : 0;
}
