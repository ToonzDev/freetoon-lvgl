#ifndef TOON_ENERGY_H
#define TOON_ENERGY_H

/* One place that resolves settings.energy_source to a live reading, so the
 * screens don't each carry their own copy of the selector (they used to, and
 * adding a source meant editing five ternaries that had already drifted apart).
 *
 *   0 = meteradapter (the Toon's own meter, via happ_pwrusage)  — default
 *   1 = HomeWizard P1                                           — homewizard.c
 *   2 = ESPHome P1 reader (Zuidwijk SlimmeLezer)                — p1esphome.c
 *   3 = Home Assistant sensor entities                          — homeassistant.c
 */
int   energy_connected(void);
float energy_power_w(void);          /* watts; negative = exporting */
float energy_gas_m3(void);           /* cumulative m³, or <0 when unavailable */
float energy_gas_hour_m3(void);      /* trailing hour m³, or <0 when unavailable */
float energy_gas_today_m3(void);     /* today's gas in m³, or <0 when unavailable */
/* The water meter reading as shown: the meter's total + the user's
 * correction (settings.water_offset_m3). <0 when no reading. */
double water_meter_m3(void);
/* Water used since local midnight in m³, <0 when unavailable. */
float energy_water_today_m3(void);
float energy_elec_today_kwh(void);   /* today's electricity in kWh, or <0 when unavailable */
const char * energy_offline_label(void);   /* "P1 offline" / "Initializing..." etc */

/* The meter's own registers (what the stock "Meterstanden" pop-up shows),
 * from the energy source: a HomeWizard or ESPHome P1 (the telegram totals;
 * Dutch DSMR tariff 1 = low, tariff 2 = normal) or, otherwise, the Toon's
 * meter adapter (happ_pwrusage's powerUsage / gasUsage datasets). Wh and
 * litres; NAN = not known. Returns 1 when any register is known, 0 when
 * none (the caller may then fall back to the history store). A new source
 * (ReToon's meter, our own Z-Wave client) is one more branch in energy.c. */
typedef struct {
    double elec_normal_wh, elec_low_wh;   /* import */
    double prod_normal_wh, prod_low_wh;   /* export (production) */
    double gas_l;
    const char * source;                  /* for the log: "HomeWizard P1", ... */
} energy_readings_t;
int energy_readings(energy_readings_t * r);

/* A client Toon's source: its master's values, handed over by client_link.c
 * (they used to be written into the meter-adapter and HomeWizard state,
 * which made the client's own adapter look online). Values < 0 are ignored.
 * The master counts as connected while its power arrived in the last 5 min. */
void energy_master_power(float w);
void energy_master_gas(double total_m3, double today_m3);
void energy_master_today(double elec_kwh, double gas_m3);

/* Solar production (watts). Independent of energy_source — a meter can only see
 * net export, never gross production, so this always comes from the configured
 * HA production sensor. energy_have_solar() is 0 when it isn't set up. */
int   energy_have_solar(void);
float energy_solar_w(void);

#endif
