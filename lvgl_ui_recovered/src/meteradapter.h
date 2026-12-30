#ifndef TOON_METERADAPTER_H
#define TOON_METERADAPTER_H
#include <time.h>

/* Energy from the Toon's OWN built-in smart-meter — the official path.
 * The meter is a Z-Wave HAE_METER node; happ_pwrusage aggregates it and
 * publishes the live value on the BoxTalk ElectricityFlowMeter service
 * (CurrentElectricityFlow, W). We SUBSCRIBE to that notify rather than
 * polling — boxtalk.c calls meteradapter_on_flow() on each notify, and a
 * small watchdog thread marks the meter offline if notifies stop. */
typedef struct {
    volatile int   connected;    /* 1 while flow notifies are fresh (<MET_STALE_S) */
    volatile float power_w;      /* live electricity flow, W */
    volatile float avg_w;        /* average usage, W (if published) */
    volatile long  last_flow_s;  /* time() of the last flow notify, 0 = never */
    volatile float gas_today_m3; /* today's gas usage in m³, <0 = unavailable */
    volatile float gas_now_m3h;  /* current gas flow rate in m³/h (from gasUsage) */
    volatile float gas_m3;       /* cumulative total gas in m³ */
    volatile float elec_today_kwh; /* today's electricity in kWh, <0 = unavailable */
    /* The meter's own registers, as the stock "Meterstanden" pop-up shows
     * them: happ_pwrusage's powerUsage / gasUsage datasets (meterReading,
     * meterReadingLow, ...Produ in Wh; gas meterReading in litres). <0 =
     * not received. Doubles: ~47 000 000 Wh is beyond float precision. */
    volatile double reading_elec_normal_wh;
    volatile double reading_elec_low_wh;
    volatile double reading_prod_normal_wh;
    volatile double reading_prod_low_wh;
    volatile double reading_gas_l;
    /* Solar production from a solar meter on the adapter (analog S0 pulse
     * sensor): happ_pwrusage powerProduction, polled while an adapter
     * reports a "solar" usage. solar_at = time() of the last reading. */
    volatile float solar_w;
    volatile long  solar_at;
    /* The stock tiles' own values, from happ_pwrusage's powerUsage dataset:
     * "value" = what the house uses now incl. own solar (stock "Verbruik
     * nu"), "valueSolar" = solar now (stock "Zon nu"). The flow notify above
     * (power_w) is the grid draw: it drops while the panels produce.
     * ds_solar = 1 once valueSolar was > 0, i.e. there is a solar meter. */
    volatile float house_w;
    volatile long  house_at;
    volatile long  ds_solar_at;
    volatile int   ds_solar;
    /* FreeToon's own Z-Wave driver only (meteradapter_own.c): a water meter
     * and a heat meter on the adapter's input 2 (v2 / v3 / v4). water_at /
     * heat_at = time() of the last reading, 0 = none. Heat has no history
     * series in FreeToon yet: it is only kept here. */
    volatile double water_m3;
    volatile float  water_lpm;
    volatile long   water_at;
    volatile double heat_kwh;
    volatile float  heat_w;
    volatile long   heat_at;
    /* Stock only: happ_pwrusage's waterUsage dataset (boxtalk.c), Eneco's
     * own water reader (the stock "Water nu" / "Water vandaag" tiles):
     * installed, value = L/h now, dayUsage = litres today, meterReading =
     * the meter in litres (if the dataset has it). ds_water_at = time() of
     * the last dataset, 0 = none; day / reading < 0 = not known. */
    volatile int    ds_water_installed;
    volatile float  ds_water_lph;
    volatile double ds_water_day_l;
    volatile double ds_water_reading_l;
    volatile long   ds_water_at;
    /* NILM — step-change device detection */
    char   nilm_device[40];      /* matched device name + direction, e.g. "Fridge ON" */
    int    nilm_direction;       /* +1 = on, -1 = off */
    time_t nilm_event_ts;        /* epoch of last event, 0 = none yet */
} meter_state_t;

extern meter_state_t meter_state;

int  meteradapter_start(void);
/* The power of the house, in W. */
void meteradapter_on_flow(float watts);
/* BoxTalk: some device sent a flow (W) or a meter reading (NAN). Not the power of the house: see meteradapter.c. */
void meteradapter_on_notify(float watts);
/* 1 while a solar meter on the adapter delivers readings (master only). */
int  meteradapter_have_solar(void);
/* "Verbruik nu" as the stock tile: house use with a solar meter, else the grid draw. */
float meteradapter_power_w(void);
void  meteradapter_forget(void);     /* the adapter was removed: no value of it any more, as if it never answered */
/* meteradapter_own.c: with FreeToon's own Z-Wave driver (zwave.h), its
 * meter values into meter_state every 10 s. 1 = started, 0 = not in use. */
int  meteradapter_own_start(void);

/* ---- meteradapter_own.c internals, shared with ma_admin.c and the host
 * test (tests/zwave_own_test.c) ---- */
/* one reading of the driver's /meters; role / tariff only from a driver
 * that knows the adapter's model ("elec", "elec_analog", "solar", "gas",
 * "water", "heat"; "normal" / "low") */
typedef struct {
    int node, ep;
    char type[12], rate[8], unit[8], role[12], tariff[8];
    double value;
    long age_s;
} own_reading_t;
int  meteradapter_own_parse(const char * json, own_reading_t * out, int max);
int  meteradapter_own_apply(const own_reading_t * r, int n);
/* host test: the clock the pulse meter's power is worked out with (NULL = time()); also clears its history */
void meteradapter_own_set_clock(long (*fn)(void));

/* the driver's GET /ma_config: the meter adapter's model and settings */
typedef struct {
    int    node;                 /* 0 = no meter adapter */
    char   model[4];             /* "v2" / "v3" / "v4", "" = not known (read-only) */
    int    nsens, ncaps;
    char   sens[8][16];          /* FreeToon names: p1Elec, analogGas, ... */
    char   caps[12][16];
    double in1_divider;          /* input 1 (analog elec / solar), pulses per kWh; <0 = none */
    double gas_divider;          /* applied on the Toon, pulses per m3 */
    int    gas_divider_type;
    int    ok;                   /* after a change: 1 = set and read back, 0 = not, -1 = no change asked */
    char   err[160];
} own_ma_t;
int  meteradapter_own_parse_ma(const char * json, own_ma_t * out);
/* GET /ma_config[?query] now (blocking, up to timeout_s). 0 = answered. */
int  meteradapter_own_ma(const char * query, own_ma_t * out, int timeout_s);

#endif
