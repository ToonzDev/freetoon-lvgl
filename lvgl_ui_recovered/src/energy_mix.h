/*
 * energy_mix.h - the meters of Settings > Stroom en gas (settings_meters.c), without the screen.
 *
 * A "meter" is one of the four energy sources (ENERGY_SRC_*, energy_loggers.h): the Toon adapter, a HomeWizard
 * P1, an ESPHome P1 and Home Assistant. Every meter that is added is read; three values each come from one of
 * them: the power now, the electricity counters and the gas counter (ENERGY_VAL_*).
 *
 *   energy_mix_store()   a choice per value -> energy_source + src_*. Always fixed (1 + source), never
 *                        "automatic": on automatic a HomeWizard that answers writes history whatever
 *                        energy_source says (energy_value_hw_writes), and an added meter that is not in use
 *                        must not write anything.
 *   energy_mix_after_remove()  where each value goes when a meter is removed.
 *   energy_mix_adopt()   a value that comes from a meter that is not there goes to one that is there and has it.
 *   energy_mix_jump()    did a counter value move to a meter with another reading (the chart would jump)?
 *
 * Header-only, no I/O. Tested by tests/energy_mix_test.c (make test-energy-mix in src/).
 */
#ifndef ENERGY_MIX_H
#define ENERGY_MIX_H

#include "energy_loggers.h"

#define ENERGY_N_METERS 4

/* What a meter has: one bit per value (1 << ENERGY_VAL_*). */
#define ENERGY_HAS_ALL 7

/* The source of each value as the settings say: src[v] = ENERGY_SRC_*. Automatic with Home Assistant: a value
 * without a sensor stays with the adapter (as energy.c reads it). */
static inline void energy_mix_load(const energy_loggers_cfg_t * c, int has_ha, int src[3]) {
    for (int v = 0; v < 3; v++) {
        int s = energy_value_source(c, v);
        if (!energy_value_fixed(c, v) && s == ENERGY_SRC_HA && !(has_ha & (1 << v))) s = ENERGY_SRC_ADAPTER;
        if (s < 0 || s >= ENERGY_N_METERS) s = ENERGY_SRC_ADAPTER;
        src[v] = s;
    }
}

/* 1 = all three values come from one meter. */
static inline int energy_mix_single(const int src[3]) { return src[0] == src[1] && src[1] == src[2]; }

/* The number of meters in use (1..3). */
static inline int energy_mix_count(const int src[3]) {
    int n = 1;
    if (src[1] != src[0]) n++;
    if (src[2] != src[0] && src[2] != src[1]) n++;
    return n;
}

/* A choice per value into the settings: energy_source is the meter of most values (the power's on a tie), and
 * every value is fixed to its meter. */
static inline void energy_mix_store(const int src[3], int * energy_source, int fixed[3]) {
    int most = src[ENERGY_VAL_POWER];
    if (src[ENERGY_VAL_ELEC] == src[ENERGY_VAL_GAS] && src[ENERGY_VAL_ELEC] != most) most = src[ENERGY_VAL_ELEC];
    *energy_source = most;
    for (int v = 0; v < 3; v++) fixed[v] = 1 + src[v];
}

/* Meter `gone` is removed. Each of its values goes to the meter in use for most other values that has it, else to
 * the first present meter that has it (the adapter first), else to the adapter (which then shows nothing).
 * present: bit per meter; has[m]: bits per value. */
static inline void energy_mix_after_remove(int src[3], int gone, unsigned present, const int has[ENERGY_N_METERS]) {
    present &= ~(1u << gone);
    for (int v = 0; v < 3; v++) {
        if (src[v] != gone) continue;
        int best = -1, best_n = 0;
        for (int m = 0; m < ENERGY_N_METERS; m++) {
            if (!(present & (1u << m)) || !(has[m] & (1 << v))) continue;
            int n = 0;
            for (int o = 0; o < 3; o++) n += src[o] == m;
            if (best < 0 || n > best_n) { best = m; best_n = n; }
        }
        src[v] = best >= 0 ? best : ENERGY_SRC_ADAPTER;
    }
}

/* Every value of a meter that is not there goes to a meter that is there and has it, as energy_mix_after_remove()
 * picks it; without such a meter the value stays where it was. Returns how many values moved. */
static inline int energy_mix_adopt(int src[3], unsigned present, const int has[ENERGY_N_METERS]) {
    int moved = 0;
    for (int v = 0; v < 3; v++) {
        int was = src[v], t[3] = { src[0], src[1], src[2] };
        if (present & (1u << was)) continue;
        energy_mix_after_remove(t, was, present, has);
        if (!(present & (1u << t[v]))) continue;
        src[v] = t[v];
        moved++;
    }
    return moved;
}

/* A counter value moved from one meter to another: does its reading differ enough to make a jump in the chart?
 * old/new < 0 = no reading. Returns 1 = differs, 0 = the same (within tol), -1 = can't tell. */
static inline int energy_mix_jump(double old_v, double new_v, double tol) {
    if (!(old_v > 0) || !(new_v > 0)) return -1;
    double d = new_v - old_v;
    return (d > tol || d < -tol) ? 1 : 0;
}

#endif /* ENERGY_MIX_H */
