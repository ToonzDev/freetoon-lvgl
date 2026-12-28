/*
 * energy_rrd.c — fill hcb_rrd's stock energy loggers from an ESPHome P1 or
 * Home Assistant energy source, as homewizard.c's push_to_rrd does for a
 * HomeWizard P1.
 *
 * With the HomeWizard as source (energy_source 1) homewizard.c writes these
 * loggers itself (its poller runs only when a HomeWizard is configured, and it
 * has the meter's own gas stamps). With the Toon's meter adapter (0) hcb_rrd
 * samples them. For an ESPHome P1 (2) or Home Assistant (3) nothing wrote
 * them, so Statistics had no history from those sources. This thread does,
 * with the same archives, units and timing:
 *
 *   ESPHome P1 (full DSMR counters):
 *     elec_flow 5min (W, the average: flow_avg.h), elec_quantity_nt / _lt 5yrhours + 10yrdays (Wh),
 *     gas_quantity 5yrhours + 10yrdays (m³ x 1000, hourly bin written again
 *     after hcb_rrd's +60 s sample, gas_rewrite.h), gas_flow 5min (L/h)
 *   Home Assistant (power in W, gas counter in m³, and optionally the
 *     import counters ha_elec_t1_entity / _t2_entity in kWh / Wh / MWh):
 *     elec_flow, gas_quantity, gas_flow as above; elec_quantity_lt / _nt
 *     only when both counter entities are set
 *
 * Neither source gives the meter's gas stamp, so gas_flow uses the time a
 * changed reading is first seen (gas_flow_feed_polled). rrd_push.c points the
 * loggers written here at "placeholder", so the meter adapter does not
 * compete; energy_loggers.h decides which, for both. With Home Assistant the
 * others stay with the meter adapter. The power, the counters and the gas can
 * each have another source (energy_value_source): each is read from its own,
 * and starts over when that changes. Not on a client Toon (it reads its master's history).
 */
#include "energy_rrd.h"
#include "hist.h"
#include "settings.h"
#include "p1esphome.h"
#include "homeassistant.h"
#include "energy_loggers.h"
#include "flow_avg.h"
#include "gas_flow.h"
#include "gas_rewrite.h"
#include "hist_late.h"
#include "hist_retry.h"
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define TICK_S 2

static long bin_hour(long ts) { return ts - (ts % 3600); }
static long bin_day(long ts)  { return ts - (ts % 86400); }

/* What the sources give now; 0 / have_power 0 = not available. */
typedef struct {
    double power_w;        /* only used when have_power */
    int    have_power;
    double kwh_t1, kwh_t2; /* import counters */
    double gas_m3;
} reading_t;

/* Each value from its own source; a HomeWizard's or the adapter's stay empty
 * (homewizard.c and hcb_rrd write those). */
static void read_sources(const int src[3], reading_t * r) {
    r->have_power = 0;
    r->power_w = r->kwh_t1 = r->kwh_t2 = r->gas_m3 = 0;
    int esp = p1esp_state.connected, ha = settings.enable_ha;
    if (src[ENERGY_VAL_POWER] == ENERGY_SRC_ESPHOME && esp) {
        r->power_w = p1esp_state.power_w;
        r->have_power = 1;
    } else if (src[ENERGY_VAL_POWER] == ENERGY_SRC_HA && ha) {
        r->power_w = ha_state.energy_power_w;
        r->have_power = ha_state.have_power;
    }
    if (src[ENERGY_VAL_ELEC] == ENERGY_SRC_ESPHOME && esp) {
        r->kwh_t1 = p1esp_state.kwh_import_t1;
        r->kwh_t2 = p1esp_state.kwh_import_t2;
    } else if (src[ENERGY_VAL_ELEC] == ENERGY_SRC_HA && ha) {
        r->kwh_t1 = ha_state.have_elec_t1 ? ha_state.elec_t1_wh / 1000.0 : 0;
        r->kwh_t2 = ha_state.have_elec_t2 ? ha_state.elec_t2_wh / 1000.0 : 0;
    }
    if (src[ENERGY_VAL_GAS] == ENERGY_SRC_ESPHOME && esp)     r->gas_m3 = p1esp_state.gas_m3;
    else if (src[ENERGY_VAL_GAS] == ENERGY_SRC_HA && ha)      r->gas_m3 = ha_state.have_gas ? ha_state.energy_gas_m3 : 0;
}

/* A meter reading for the hour or day that ended at ts; a late one (after a
 * start) leaves a stored reading alone (hist_late.h). */
static void put_reading(hist_retry_t * q, long now, const char * series, const char * res, int day, long ts, double v) {
    if (!hist_late_keep(now, series, res, day, ts, v)) hist_put_retry(q, now, series, res, ts, v);
}

static void * energy_rrd_thread(void * arg) {
    (void)arg;
    /* the last bin written, per value */
    flow_avg_t power = {0};
    long elec_hour = 0, elec_day = 0, gas_hour = 0, gas_day = 0;
    int last[3] = { -1, -1, -1 };
    gas_flow_t flow = {0};
    gas_rewrite_t rewrite = {0};
    hist_retry_t again = {0};             /* refused writes, tried again */
    double seen_m3 = 0; long seen_at = 0;

    for (;;) {
        sleep(TICK_S);
        const energy_loggers_cfg_t own = ENERGY_LOGGERS_CFG();
        int src[3];
        for (int v = 0; v < 3; v++) src[v] = energy_value_source(&own, v);
        /* source switched: that value starts over */
        if (src[ENERGY_VAL_POWER] != last[ENERGY_VAL_POWER]) {
            flow_avg_t z = {0}; power = z;
            hist_retry_drop(&again, "elec_flow");
        }
        if (src[ENERGY_VAL_ELEC]  != last[ENERGY_VAL_ELEC]) {
            elec_hour = elec_day = 0;
            hist_retry_drop(&again, "elec_quantity_nt");
            hist_retry_drop(&again, "elec_quantity_lt");
        }
        if (src[ENERGY_VAL_GAS]   != last[ENERGY_VAL_GAS]) {
            gas_hour = gas_day = 0;
            gas_flow_t z = {0}; flow = z;
            gas_rewrite_done(&rewrite);
            hist_retry_drop(&again, "gas_quantity");
            hist_retry_drop(&again, "gas_flow");
            seen_m3 = 0; seen_at = 0;
        }
        memcpy(last, src, sizeof last);

        reading_t r;
        read_sources(src, &r);
        /* only the loggers rrd_push.c takes away from the meter adapter */
        if (!energy_logger_is_ours(&own, "elec_flow")) r.have_power = 0;
        if (!energy_logger_is_ours(&own, "elec_quantity_nt")) r.kwh_t1 = r.kwh_t2 = 0;
        if (!energy_logger_is_ours(&own, "gas_quantity")) r.gas_m3 = 0;

        long now = (long)time(NULL);
        long bh = bin_hour(now), bd = bin_day(now);
        int have_elec = r.kwh_t1 > 0 || r.kwh_t2 > 0;
        hist_retry_run(&again, now);

        long fts; double favg;
        if (flow_avg_feed(&power, now, r.have_power, r.power_w, &fts, &favg))
            hist_put_retry(&again, now, "elec_flow", "5min", fts, favg);

        if (have_elec && bh != elec_hour) {
            elec_hour = bh;
            if (r.kwh_t2 > 0) put_reading(&again, now, "elec_quantity_nt", "5yrhours", 0, bh, r.kwh_t2 * 1000.0); /* t2 = normal */
            if (r.kwh_t1 > 0) put_reading(&again, now, "elec_quantity_lt", "5yrhours", 0, bh, r.kwh_t1 * 1000.0); /* t1 = low */
        }
        if (have_elec && bd != elec_day) {
            elec_day = bd;
            if (r.kwh_t2 > 0) put_reading(&again, now, "elec_quantity_nt", "10yrdays", 1, bd, r.kwh_t2 * 1000.0);
            if (r.kwh_t1 > 0) put_reading(&again, now, "elec_quantity_lt", "10yrdays", 1, bd, r.kwh_t1 * 1000.0);
        }

        if (r.gas_m3 > 0) {
            gas_flow_feed_polled(&flow, r.gas_m3, now, &seen_m3, &seen_at);
            long gbin; double lph;
            if (gas_flow_take(&flow, now, &gbin, &lph))
                hist_put_retry(&again, now, "gas_flow", "5min", gbin, lph);
            if (bh != gas_hour) {
                gas_hour = bh;
                double gas = r.gas_m3 * 1000.0;
                if (!hist_late_keep(now, "gas_quantity", "5yrhours", 0, bh, gas)) {
                    hist_put("gas_quantity", "5yrhours", bh, gas);
                    gas_rewrite_arm(&rewrite, bh, gas);
                }
            }
            if (bd != gas_day) {
                gas_day = bd;
                /* no retry: at midnight gas_rewrite.h writes it, with the newer reading */
                if (!hist_late_keep(now, "gas_quantity", "10yrdays", 1, bd, r.gas_m3 * 1000.0))
                    hist_put("gas_quantity", "10yrdays", bd, r.gas_m3 * 1000.0);
            }
        }
        if (gas_rewrite_due(&rewrite, now)) {
            double v = gas_rewrite_value(&rewrite, now, r.gas_m3 * 1000.0);
            hist_put_retry(&again, now, "gas_quantity", "5yrhours", rewrite.bin, v);
            if (gas_rewrite_day(&rewrite)) hist_put_retry(&again, now, "gas_quantity", "10yrdays", rewrite.bin, v);
            gas_rewrite_done(&rewrite);
        }
    }
    return NULL;
}

int energy_rrd_start(void) {
    if (settings.client_mode) return 0;
    pthread_t th;
    if (pthread_create(&th, NULL, energy_rrd_thread, NULL) != 0) return -1;
    pthread_detach(th);
    return 0;
}
