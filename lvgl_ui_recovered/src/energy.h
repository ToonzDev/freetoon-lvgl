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
/* Scale of the power bars and gauges: the most the electricity connection can deliver (settings.elec_max_w,
 * 8050 W = 1x35 A while nothing is chosen). The bar is not linear: its length is the square root of
 * power / full scale, so 100 or 250 W still colours a visible piece. The colour follows the real
 * power: below 60 % of full scale normal, 60..85 % orange, from 85 % red. */
#define EBAR_ORANGE 0xFF9628
#define EBAR_RED    0xEB3737
float energy_full_w(void);          /* the connection (Elektra aansluiting) */
/* The power at a full bar: "Volle balk stroom nu" when chosen, else the connection. The bars'
 * length, colour zones and lit segments below use this one. */
float energy_bar_full_w(void);
float energy_bar_ratio(float w);     /* 0..1, 0 for w <= 0 */
int   energy_bar_zone(float w);      /* 0 normal, 1 orange, 2 red (by w / full scale) */
int   energy_bar_lit(float w, int nseg);   /* lit segments of nseg; at least 1 from 50 W */
float energy_power_w(void);          /* watts; negative = exporting */
float energy_gas_m3(void);           /* cumulative m³, or <0 when unavailable */
float energy_gas_hour_m3(void);      /* trailing hour m³, or <0 when unavailable; the meter
                                      * adapter and a client fall back to today's gas when
                                      * there is no hourly rate */
float energy_gas_rate_m3h(void);      /* the rate itself, or <0 when only the day total is known */
float energy_gas_today_m3(void);     /* today's gas in m³, or <0 when unavailable */
/* ---- water: one source for every consumer ---------------------------------
 * The water tiles, the dim-screen tap, the thermostat screen, Stats' live
 * value, the state frame (PWA / client Toons), /api/v1/energy and the own
 * history store all ask here, never hw_state / meter_state directly.
 * Preference, the first with a live reading wins:
 *   1. a HomeWizard water meter (HWE-WTR) or ToonWater sensor (homewizard.c,
 *      hw_state), while switched on (water_enabled());
 *   2. a water meter on the meter adapter through FreeToon's own Z-Wave
 *      driver (a v4's input 2; meteradapter_own.c), reading < 10 min old;
 *   3. Eneco's own stack on stock: happ_pwrusage's waterUsage dataset
 *      (Eneco's water reader on the meter adapter, e.g. Belgium's "Engie
 *      Boxx"; boxtalk.c), while it says installed and was seen < 1 h ago.
 * A client Toon shows its master's water (energy_master_water(), from the
 * state frame), which is this same choice made on the master.
 * A HomeWizard user sees exactly what he saw before: source 1 wins. */
enum { WATER_SRC_NONE = 0, WATER_SRC_HOMEWIZARD, WATER_SRC_ADAPTER, WATER_SRC_ENECO, WATER_SRC_MASTER };
int    water_source(void);            /* WATER_SRC_*, NONE = no live reading */
const char * water_source_name(void); /* for logs / the web API: "HomeWizard", ... */
int    water_available(void);         /* water_source() != WATER_SRC_NONE */
/* The water tile is on offer (tile pickers): a water meter switched on, or
 * any source reading now. */
int    water_configured(void);
float  water_now_lpm(void);           /* L/min now, 0 when none */
/* The current / last pour (HomeWizard and a client of a HomeWizard master
 * only; 0 for the other sources, which report too seldom for it). */
float  water_session_l(void);
int    water_session_active(void);
int    water_session_age_s(void);
/* The meter's own total in m³ without the user's correction, <0 = unknown
 * (the Eneco source may give only a flow and today's use). */
double water_raw_m3(void);
/* The water meter reading as shown: the meter's total + the user's
 * correction (settings.water_offset_m3). <0 when no reading. */
double water_meter_m3(void);
/* Water used since local midnight in m³, <0 when unavailable. */
float energy_water_today_m3(void);
float energy_elec_today_kwh(void);   /* today's electricity in kWh, or <0 when unavailable */
int energy_adapter_absent(void);     /* 1 = this Toon has no meter adapter (not linked, never a value, up for a minute) */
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
/* The master's water as its state frame carries it (water_connected,
 * water_total_m3 = its raw total, water_lpm, the pour, day_water; today_m3
 * < 0 = not sent, by a master from before this change). */
void energy_master_water(int connected, double total_m3, float lpm, float session_l,
                         int session_active, int session_age_s, double today_m3);

/* Solar production (watts). Independent of energy_source — a meter can only see
 * net export, never gross production, so this always comes from the configured
 * HA production sensor. energy_have_solar() is 0 when it isn't set up. */
int   energy_have_solar(void);
int   energy_solar_set(void);             /* a source that counts is set up, also while it gives no value */
float energy_solar_w(void);
/* The solar sources, one bit each in settings.solar_off (Settings > Zon, the switch 'Telt mee'). A source that does
 * not count is still read, but stays out of energy_solar_w(), energy_have_solar() and the Zon statistics.
 * One exception: the meter adapter as the only source. Then hcb_rrd itself samples the adapter for the statistics
 * (solar_rrd.c), and that goes on. */
enum { SOLAR_SRC_KWH1, SOLAR_SRC_KWH2, SOLAR_SRC_HA, SOLAR_SRC_ADAPTER, SOLAR_SRC_APP1, SOLAR_SRC_APP2, SOLAR_SRC_N };
int   solar_counts(int src);              /* 1 = it counts for the Zon tile */

#endif
