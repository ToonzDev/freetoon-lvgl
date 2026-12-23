#ifndef TOON_HOMEWIZARD_H
#define TOON_HOMEWIZARD_H
#include <stddef.h>

/* Live state from the HomeWizard devices (P1 meter, water meter or ToonWater,
   kWh meters, Energy Sockets). Updated by homewizard.c's poller thread: a 2 s
   loop that polls water every tick and each ESP device (P1, kWh, sockets)
   only every 5th tick (~10 s), so their small TCP stacks are not exhausted. */
typedef struct {
    volatile int    connected_p1;
    /* 1 once a poll has been attempted (success or fail) — lets the UI show
     * "Initializing" before the first poll vs "offline" after one fails. */
    volatile int    polled_p1;
    volatile int    polled_water;
    volatile float  power_w;          /* active_power_w (signed; negative = export) */
    volatile float  kwh_import_t1;    /* total_power_import_t1_kwh */
    volatile float  kwh_import_t2;    /* total_power_import_t2_kwh */
    volatile float  kwh_import_total; /* total_power_import_kwh */
    volatile float  kwh_export_total; /* total_power_export_kwh */
    volatile float  kwh_export_t1;    /* total_power_export_t1_kwh (NL: low tariff) */
    volatile float  kwh_export_t2;    /* total_power_export_t2_kwh (NL: normal tariff) */
    volatile int    tariff;           /* active_tariff: 1 or 2 */
    volatile float  gas_m3;           /* total_gas_m3 (cumulative) */
    volatile float  gas_hour_m3;      /* consumption over the trailing ~60 min,
                                         derived from the cumulative counter */
    volatile float  voltage_l1_v;
    volatile float  current_l1_a;

    volatile int    connected_water;
    volatile float  water_total_m3;   /* total_liter_m3 (cumulative m³) */
    volatile float  water_lpm;        /* active_liter_lpm */
    /* Per-pour session — set by the poller when L/min rises from 0 to >0,
     * finalised when it returns to 0 and stays there for ~20 s. Lets the
     * UI show "+12.3 L" so the user gets immediate feedback after using
     * water, without waiting for the next billing-cycle aggregate. */
    volatile float  water_session_l;       /* litres in the current/last pour */
    volatile int    water_session_active;  /* 1 while pouring, 0 between */
    volatile int    water_session_age_s;   /* seconds since session ended (for fade) */

    /* kWh meter(s) on the PV inverter(s) (settings.hw_kwh_host, hw_kwh2_host) */
    volatile int    connected_kwh;    /* at least one meter answers */
    volatile int    polled_kwh;
    volatile float  kwh_power_w;      /* total production, always >= 0 */
    volatile float  kwh1_power_w;     /* per meter (0 when not answering) */
    volatile float  kwh2_power_w;
    /* Lifetime production counter per meter in Wh (the larger of its import
     * and export totals: which one counts the panels depends on how the meter
     * is wired; the other only sees the inverter's standby), -1 = unknown.
     * Read by solar_rrd.c for the Zon statistics. */
    volatile double kwh1_total_wh;
    volatile double kwh2_total_wh;
} hw_state_t;

extern hw_state_t hw_state;

/* HomeWizard Energy Sockets (settings.hw_socket_host[]). */
typedef struct {
    volatile int   polled;      /* a poll was attempted for the current host */
    volatile int   connected;
    volatile int   on;          /* power_on */
    volatile float power_w;     /* active_power_w */
    /* kWh history (Statistics > Stekkers): lifetime counter + serial, the
     * serial names the socket's hcb_rrd logger (hw_socket_qtty_<serial>). */
    volatile double total_kwh;  /* total_power_import_kwh */
    volatile int   have_total;
    char           serial[24];  /* from GET /api ("" until known) */
    int            serial_tries;
    char           host_seen[24];   /* host the serial belongs to */
    /* Client mode: mirrored from the master's state ("hws"), see client_link.c */
    volatile int   remote_present;
    char           remote_name[24];
} hw_socket_t;
extern hw_socket_t hw_sockets[];   /* HW_SOCKET_MAX entries (settings.h) */

/* hcb_rrd logger name of socket i ("hw_socket_qtty_<serial or ip>"); 0 when
 * the socket is not set up / not identified yet. */
int homewizard_socket_logger(int i, char * out, size_t outsz);

/* Switch socket i on/off in the background (PUT /api/v1/state). The new
 * state is shown at once; the next poll confirms it. */
void homewizard_socket_set_async(int i, int on);

/* Number of sockets with a host configured (client mode: on the master). */
int  homewizard_socket_count(void);
/* Slot i in use / its display name (name, else IP) — works on a master and
 * on a client Toon that mirrors the master's sockets. */
int  homewizard_socket_present(int i);
const char * homewizard_socket_name(int i);

/* Start the poller if anything HomeWizard is configured and it isn't running
 * yet. Safe to call repeatedly (Settings calls it after a change, so a newly
 * enabled meter works without a UI restart). */
void homewizard_ensure_started(void);
/* The water meter is on: the HomeWizard water switch, or a ToonWater
 * (oepi-loepi) sensor address filled in (that row has no switch of its own). */
int  water_enabled(void);
/* The water meter that is read: 0 none of these (automatic: the meter adapter or Eneco), 1 HomeWizard,
 * 2 ToonWater (settings.water_src, or from the older fields while it is -1). */
int  water_choice(void);
/* 1 when a HomeWizard device answers at ip (GET /api). Blocking: call it on a thread. */
int  homewizard_probe(const char * ip);

/* Thread safety primitives */
void homewizard_lock(void);
void homewizard_unlock(void);

int homewizard_start(void);

#endif
