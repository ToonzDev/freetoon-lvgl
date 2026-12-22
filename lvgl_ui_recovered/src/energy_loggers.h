/*
 * energy_loggers.h - which of hcb_rrd's stock meter loggers FreeToon fills
 * itself, for the chosen energy source.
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
} energy_loggers_cfg_t;

/* The configuration from settings (the including file has settings.h). */
#define ENERGY_LOGGERS_CFG() ((energy_loggers_cfg_t){ settings.energy_source, settings.enable_ha, \
        settings.ha_power_entity, settings.ha_gas_entity, \
        settings.ha_elec_t1_entity, settings.ha_elec_t2_entity })

/* 1 = FreeToon writes this logger, 0 = leave it to the meter adapter. */
static inline int energy_logger_is_ours(const energy_loggers_cfg_t * c, const char * logger) {
    if (c->source == 1 || c->source == 2) return 1;
    if (c->source != 3 || !c->ha_on) return 0;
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
