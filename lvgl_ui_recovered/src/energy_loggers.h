/*
 * energy_loggers.h - which source each energy value comes from, and which of
 * hcb_rrd's stock meter loggers FreeToon therefore fills itself.
 *
 * Three values have a source of their own: the power now, the electricity
 * counters and the gas counter. Each follows energy_source ("automatic")
 * unless the user picked a fixed source for it (settings.src_*). Everything
 * asks energy_value_source(): the live getters (energy.c), the HA client, the
 * history writers and the logger unbinding, so they can't disagree.
 *
 * One rule for both sides: rrd_push.c points these loggers at "placeholder"
 * so the meter adapter is no longer sampled into them, and energy_rrd.c
 * writes exactly these. A logger must never be unbound with nothing writing
 * it (its history would stop), nor written while the adapter still fills it.
 *
 *   0 meter adapter:             none
 *   1 HomeWizard, 2 ESPHome P1:  all (full DSMR counters)
 *   3 Home Assistant:            only what its configured sensors provide;
 *     a common setup has HA for the live power and the meter adapter for the
 *     counters. elec_flow needs the power sensor, elec_quantity_nt / _lt both
 *     import counters, gas_quantity / gas_flow the gas sensor.
 *
 * It looks at the configuration, not at whether the source answers right now:
 * a Home Assistant restart must not re-bind the loggers.
 *
 * Header-only, no I/O. Tested by tests/energy_loggers_test.c
 * (make test-energy-loggers in src/).
 */
#ifndef ENERGY_LOGGERS_H
#define ENERGY_LOGGERS_H

#include <string.h>

typedef struct {
    int source;                        /* settings.energy_source */
    int ha_on;                         /* settings.enable_ha */
    const char * ha_power;             /* the HA entity ids, "" = not set */
    const char * ha_gas;
    const char * ha_elec_t1;
    const char * ha_elec_t2;
    int fixed[3];                      /* settings.src_*, by ENERGY_VAL_*: 0 = automatic, else 1 + source */
} energy_loggers_cfg_t;

enum { ENERGY_VAL_POWER, ENERGY_VAL_ELEC, ENERGY_VAL_GAS };   /* the values with a source of their own */
enum { ENERGY_SRC_ADAPTER, ENERGY_SRC_HOMEWIZARD, ENERGY_SRC_ESPHOME, ENERGY_SRC_HA };  /* as energy_source */

/* The configuration from settings (the including file has settings.h). */
#define ENERGY_LOGGERS_CFG() ((energy_loggers_cfg_t){ settings.energy_source, settings.enable_ha, \
        settings.ha_power_entity, settings.ha_gas_entity, \
        settings.ha_elec_t1_entity, settings.ha_elec_t2_entity, \
        { settings.src_power, settings.src_elec, settings.src_gas } })

/* 1 = the user picked a source for this value, 0 = it follows energy_source. */
static inline int energy_value_fixed(const energy_loggers_cfg_t * c, int val) {
    return c->fixed[val] >= 1 && c->fixed[val] <= 4;
}

/* The source of a value: ENERGY_SRC_*. */
static inline int energy_value_source(const energy_loggers_cfg_t * c, int val) {
    return energy_value_fixed(c, val) ? c->fixed[val] - 1 : c->source;
}

/* May the HomeWizard poller write this value's 5-minute power and daily
 * counters? On automatic it does so whenever a P1 answers, whatever
 * energy_source says (as before); a fixed source elsewhere stops it. */
static inline int energy_value_hw_writes(const energy_loggers_cfg_t * c, int val) {
    return !energy_value_fixed(c, val) || energy_value_source(c, val) == ENERGY_SRC_HOMEWIZARD;
}

/* The same with the current settings. */
#define ENERGY_SOURCE_OF(val)  energy_value_source(&ENERGY_LOGGERS_CFG(), (val))
#define ENERGY_FIXED(val)      energy_value_fixed(&ENERGY_LOGGERS_CFG(), (val))
#define ENERGY_HW_WRITES(val)  energy_value_hw_writes(&ENERGY_LOGGERS_CFG(), (val))

/* 1 = FreeToon writes this logger, 0 = leave it to the meter adapter. */
static inline int energy_logger_is_ours(const energy_loggers_cfg_t * c, const char * logger) {
    int val = !strncmp(logger, "gas_", 4) ? ENERGY_VAL_GAS :
              !strncmp(logger, "elec_quantity_", 14) ? ENERGY_VAL_ELEC : ENERGY_VAL_POWER;
    int src = energy_value_source(c, val);
    if (src == ENERGY_SRC_HOMEWIZARD || src == ENERGY_SRC_ESPHOME) return 1;
    if (src != ENERGY_SRC_HA || !c->ha_on) return 0;
    if (!strcmp(logger, "elec_flow")) return c->ha_power[0] != 0;
    if (!strncmp(logger, "elec_quantity_", 14)) return c->ha_elec_t1[0] && c->ha_elec_t2[0];
    if (!strncmp(logger, "gas_", 4)) return c->ha_gas[0] != 0;
    return 0;
}

/* Sees a change of the loggers FreeToon fills (one bit per logger), so
 * rrd_push.c can re-point them soon after a settings change instead of at its
 * next 10-minute round. Call it every few seconds with the current set: 1 =
 * the set differs from the synced one and is the same as at the previous
 * call. That second look skips a half-filled settings form and a source
 * picked by mistake. */
typedef struct {
    unsigned synced;                   /* the set at the last sync */
    unsigned seen;                     /* the set at the previous call */
} energy_loggers_watch_t;

static inline int energy_loggers_changed(energy_loggers_watch_t * w, unsigned now) {
    int stable = now == w->seen;
    w->seen = now;
    if (!stable || now == w->synced) return 0;
    w->synced = now;
    return 1;
}

#endif /* ENERGY_LOGGERS_H */
