/* The history an ESPHome P1 / Home Assistant source gets (energy_rrd.c), with
 * a source per value: the real thread on a fake clock, writes caught instead
 * of sent to hcb_rrd. Run: make test-energy-rrd in src/. */
#include <time.h>
#include <unistd.h>
#include <pthread.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

static long g_now;
static time_t fake_time(time_t * t) { if (t) *t = (time_t)g_now; return (time_t)g_now; }
static unsigned fake_sleep(unsigned s);
#define time  fake_time
#define sleep fake_sleep
#include "../src/energy_rrd.c"
#undef time
#undef sleep

settings_t settings;
p1esp_state_t p1esp_state;
ha_state_t ha_state;

static int n, failed;
static void check(int ok, const char * what) {
    n++;
    if (!ok) { failed++; printf("FAIL %s\n", what); }
}

/* every write, summed up per series */
enum { FLOW, NT_H, LT_H, NT_D, LT_D, GAS_H, GAS_D, GFLOW, N_SERIES };
static struct { int n, at_hour; long bin; double v; } w[N_SERIES];   /* at_hour: writes to the bin of g_hour */
static long g_hour;
static int g_strict;            /* 1 = refuse as hcb_rrd: a bin is open until its step, 1 s after the mark (gas_quantity: 60 s) */
int hist_put(const char * logger, const char * rra, long ts, double value) {
    if (g_strict && g_now < ts + (strcmp(logger, "gas_quantity") ? 1 : 60)) return -1;
    static const char * const id[N_SERIES] = { "elec_flow 5min", "elec_quantity_nt 5yrhours", "elec_quantity_lt 5yrhours",
        "elec_quantity_nt 10yrdays", "elec_quantity_lt 10yrdays", "gas_quantity 5yrhours", "gas_quantity 10yrdays", "gas_flow 5min" };
    char k[64];
    snprintf(k, sizeof k, "%s %s", logger, rra);
    for (int i = 0; i < N_SERIES; i++)
        if (!strcmp(k, id[i])) { w[i].n++; w[i].at_hour += ts == g_hour; w[i].bin = ts; w[i].v = value; return 0; }
    check(0, "a write to an unknown series");
    return 0;
}

/* what is stored already, for a late write (hist_late.h): nothing, or g_stored */
static double g_stored;
int hist_read(const char * series, const char * res, long from, long to, int max, hist_pt_t * out, int flags) {
    (void)series; (void)from; (void)max; (void)flags;
    long bin = strstr(res, "days") ? 86400 : 3600;
    if (g_stored <= 0) return 0;
    out[0].ts = to - to % bin; out[0].v = g_stored;
    return 1;
}

/* fake_sleep() drives the scenario: it moves the clock and ends the thread's loop */
static long g_until;
static jmp_buf g_out;
static void (*g_at)(void);        /* called once at g_at_time */
static long g_at_time;
static unsigned fake_sleep(unsigned s) {
    g_now += s;
    if (g_at && g_now >= g_at_time) { void (*f)(void) = g_at; g_at = NULL; f(); }
    if (g_now >= g_until) longjmp(g_out, 1);
    return 0;
}
/* Run from 10 s before a whole hour for `secs`; `f` is called `at` seconds in. */
#define HOUR0 1798000000L
static long g_mark = 3600;     /* 86400: from 10 s before midnight UTC */
static void run(long secs, void (*f)(void), long at) {
    memset(w, 0, sizeof w);
    g_hour = HOUR0 - HOUR0 % g_mark + g_mark;
    g_now = g_hour - 10;
    g_until = g_now + secs;
    g_at = f; g_at_time = g_now + at;
    if (!setjmp(g_out)) energy_rrd_thread(NULL);
}
static void reset(int source) {
    memset(&settings, 0, sizeof settings);
    settings.energy_source = source;
    settings.enable_ha = 1;
    strcpy(settings.ha_power_entity, "p");   strcpy(settings.ha_gas_entity, "g");
    strcpy(settings.ha_elec_t1_entity, "a"); strcpy(settings.ha_elec_t2_entity, "b");
    memset(&p1esp_state, 0, sizeof p1esp_state);
    p1esp_state.connected = 1; p1esp_state.power_w = 100; p1esp_state.gas_m3 = 1000;
    p1esp_state.kwh_import_t1 = 10; p1esp_state.kwh_import_t2 = 20;
    memset(&ha_state, 0, sizeof ha_state);
    ha_state.have_power = ha_state.have_gas = ha_state.have_elec_t1 = ha_state.have_elec_t2 = 1;
    ha_state.energy_power_w = 300; ha_state.energy_gas_m3 = 5000;
    ha_state.elec_t1_wh = 71000; ha_state.elec_t2_wh = 82000;
}
static int total(void) { int t = 0; for (int i = 0; i < N_SERIES; i++) t += w[i].n; return t; }
static int near_(double a, double b) { return a > b - 0.01 && a < b + 0.01; }

static void power_up(void) { p1esp_state.power_w = -500; }
static void power_to_esp(void)  { settings.src_power = 1 + ENERGY_SRC_ESPHOME; }
static void gas_to_adapter(void) { settings.src_gas = 1 + ENERGY_SRC_ADAPTER; }
static void gas_reading(void) { p1esp_state.gas_m3 = 1000.125; }   /* the meter's reading of the hour, 8 s after it */
static void ha_up(void) { ha_state.have_elec_t1 = ha_state.have_elec_t2 = 1; }

int main(void) {
    reset(0); run(4000, NULL, 0);
    check(total() == 0, "meter adapter: nothing is written");
    reset(1); run(4000, NULL, 0);
    check(total() == 0, "HomeWizard: nothing is written here (homewizard.c does)");

    reset(2); run(200, NULL, 0);
    check(near_(w[FLOW].v, 100) && w[FLOW].bin == g_hour, "ESPHome: power in the 5-minute bin");
    check(near_(w[NT_H].v, 20000) && near_(w[LT_H].v, 10000) && w[NT_H].bin == g_hour, "ESPHome: both counters on the hour, t2 = normal");
    check(near_(w[GAS_H].v, 1000000) && w[GAS_H].bin == g_hour, "ESPHome: gas on the hour");
    check(w[NT_H].at_hour == 1 && w[GAS_H].at_hour == 2, "the hour is written once; gas again at +90 s (gas_rewrite.h)");
    check(w[NT_D].n == 1 && w[LT_D].n == 1 && w[GAS_D].n == 1, "the day is written once");

    reset(3); run(200, NULL, 0);
    check(near_(w[FLOW].v, 300) && near_(w[NT_H].v, 82000) && near_(w[LT_H].v, 71000) && near_(w[GAS_H].v, 5000000),
          "Home Assistant with all sensors: every value");
    reset(3); settings.ha_elec_t2_entity[0] = 0; ha_state.have_elec_t2 = 0; run(200, NULL, 0);
    check(w[FLOW].n > 0 && w[GAS_H].n > 0 && w[NT_H].n + w[LT_H].n + w[NT_D].n + w[LT_D].n == 0,
          "Home Assistant with one counter: no electricity counters");

    /* the power is the average of the five minutes: 100 W up to 150 s after the mark, -500 W after it */
    reset(2); run(320, power_up, 160);
    check(w[FLOW].bin == g_hour + 300 && w[FLOW].v > -204 && w[FLOW].v < -196, "ESPHome: half 100 W, half -500 W is -200 W");

    /* a source per value */
    reset(0); settings.src_power = 1 + ENERGY_SRC_HA; run(4000, NULL, 0);
    check(near_(w[FLOW].v, 300) && total() == w[FLOW].n, "adapter + HA for the power: only the power is written");
    reset(1); settings.src_gas = 1 + ENERGY_SRC_ESPHOME; run(4000, NULL, 0);
    check(near_(w[GAS_H].v, 1000000) && w[FLOW].n + w[NT_H].n + w[LT_H].n + w[NT_D].n + w[LT_D].n == 0,
          "HomeWizard + ESPHome for the gas: only the gas is written");
    reset(2); settings.src_elec = 1 + ENERGY_SRC_HA; run(200, NULL, 0);
    check(near_(w[FLOW].v, 100) && near_(w[NT_H].v, 82000) && near_(w[GAS_H].v, 1000000), "ESPHome + HA for the counters: each from its own source");
    reset(3); settings.src_elec = 1 + ENERGY_SRC_ADAPTER; run(200, NULL, 0);
    check(w[NT_H].n + w[LT_H].n + w[NT_D].n + w[LT_D].n == 0 && w[FLOW].n > 0 && w[GAS_H].n > 0,
          "HA + adapter for the counters: the counters are left to the adapter");

    /* a picked source that is off is not replaced */
    reset(2); settings.src_power = 1 + ENERGY_SRC_HA; settings.enable_ha = 0; run(4000, NULL, 0);
    check(w[FLOW].n == 0 && w[GAS_H].n > 0, "HA picked for the power but switched off: no power from another source");

    /* changes while running */
    reset(3); run(700, power_to_esp, 100);
    check(near_(w[FLOW].v, 100) && w[NT_H].at_hour == 1 && w[NT_D].n == 1, "another source for the power: the counters do not start over");
    reset(3); run(200, gas_to_adapter, 40);
    check(w[GAS_H].at_hour == 1, "gas back to the adapter before +90 s: the second write is dropped");
    reset(3); ha_state.have_elec_t1 = ha_state.have_elec_t2 = 0; run(200, ha_up, 60);
    check(near_(w[NT_H].v, 82000) && w[NT_H].bin == g_hour, "counters that arrive after the hour still get their bin");

    /* a start 10 s before the hour: the hour before and the day are stored already */
    g_stored = 9000;
    reset(2); p1esp_state.kwh_import_t1 = 10; p1esp_state.kwh_import_t2 = 10; p1esp_state.gas_m3 = 9.5; run(200, NULL, 0);
    check(w[NT_D].n + w[LT_D].n + w[GAS_D].n == 0, "a start later in the day: the day's readings stay");
    check(w[NT_H].n == 1 && w[NT_H].at_hour == 1 && w[GAS_H].at_hour == w[GAS_H].n, "only the new hour is written");
    g_stored = 18615330;
    reset(2); run(200, NULL, 0);
    check(w[NT_D].n == 1 && w[GAS_D].n == 1, "a stopped adapter's number is replaced");
    g_stored = 0;

    /* the thread ticks on the mark itself: hcb_rrd refuses, the retry gets them in */
    g_strict = 1;
    reset(2); run(200, NULL, 0);
    check(near_(w[FLOW].v, 100) && w[FLOW].bin == g_hour, "refused on the mark: the power is written after all");
    check(near_(w[NT_H].v, 20000) && w[NT_H].bin == g_hour && near_(w[LT_H].v, 10000) && w[LT_H].bin == g_hour, "refused on the mark: both counters too");
    check(near_(w[GAS_H].v, 1000000) && w[GAS_H].bin == g_hour, "refused until +60 s: the hour of the gas");
    reset(2); run(200, gas_reading, 18);
    check(near_(w[GAS_H].v, 1000125) && w[GAS_H].bin == g_hour, "the reading that arrives just after the hour is the hour's");
    g_mark = 86400;
    reset(2); run(200, gas_reading, 18);
    check(near_(w[GAS_H].v, 1000125) && near_(w[GAS_D].v, 1000125) && w[GAS_D].bin == g_hour, "at midnight UTC: the same reading for the day");
    reset(2); run(400, gas_reading, 18);
    check(near_(w[GAS_D].v, 1000125), "and no retry puts the older one back");
    g_mark = 3600;
    g_strict = 0;

    printf("%d checks, %d failed\n", n, failed);
    return failed != 0;
}
