/*
 * energy.c: the one place that turns the chosen energy sources (and, on a
 * client Toon, the master's state frame) into live power, gas, electricity,
 * water and solar figures, plus the "today" counters for sources that only
 * give a meter reading. See energy.h for the source numbers.
 */
#include "energy.h"
#include "hist.h"
#include "settings.h"
#include "energy_loggers.h"   /* the source of each value */
#include "meteradapter.h"
#include "ma_admin.h"        /* is there a meter adapter at all */
#include "homewizard.h"
#include "p1esphome.h"
#include "homeassistant.h"
#include "solar_app.h"
#include "i18n.h"
#include "http.h"
#include "ui_math.h"
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

extern meter_state_t meter_state;
extern hw_state_t    hw_state;

/* ---- a client Toon's source: its master (client_link.c) ---------------- */
#define MASTER_STALE_S 300   /* master power older than this: fall back to own sources */
static struct {
    volatile float power_w;
    volatile long  power_at;          /* time() of the last power, 0 = never */
    volatile float gas_m3;            /* the master's gas counter, <0 = not known */
    volatile float gas_today_m3;      /* <0 = not known */
    volatile float elec_today_kwh;    /* <0 = not known */
} g_master = { 0, 0, -1.0f, -1.0f, -1.0f };

void energy_master_power(float w) { g_master.power_w = w; g_master.power_at = (long)time(NULL); }
void energy_master_gas(double total_m3, double today_m3) {
    if (total_m3 >= 0) g_master.gas_m3 = (float)total_m3;
    if (today_m3 >= 0) g_master.gas_today_m3 = (float)today_m3;
}
void energy_master_today(double elec_kwh, double gas_m3) {
    if (elec_kwh >= 0) g_master.elec_today_kwh = (float)elec_kwh;
    if (gas_m3 >= 0)   g_master.gas_today_m3 = (float)gas_m3;
}
static int master_fresh(void) {
    long at = g_master.power_at;
    return at > 0 && (long)time(NULL) - at < MASTER_STALE_S;
}

int energy_connected(void) {
    if (settings.client_mode) {
        return master_fresh() || meter_state.connected || hw_state.connected_p1 ||
               (settings.enable_ha && ha_state.have_power);
    }
    switch (ENERGY_SOURCE_OF(ENERGY_VAL_POWER)) {
        case 1:  return settings.enable_p1_elec && hw_state.connected_p1;
        case 2:  return p1esp_state.connected;
        case 3:  return settings.enable_ha && ha_state.have_power;
        default: return meter_state.connected;
    }
}

float energy_full_w(void) { return settings.elec_max_w >= 1000 ? (float)settings.elec_max_w : 8050.0f; }
float energy_bar_full_w(void) { return settings.dim_power_full_w >= 1000 ? (float)settings.dim_power_full_w : energy_full_w(); }

float energy_bar_ratio(float w) {
    if (!(w > 0.0f)) return 0.0f;
    float r = ui_sqrtf(w / energy_bar_full_w());      /* ui_sqrtf: no new libm import (ABI check) */
    return r > 1.0f ? 1.0f : r;
}

int energy_bar_zone(float w) {
    float f = w / energy_bar_full_w();
    return f < 0.60f ? 0 : (f < 0.85f ? 1 : 2);
}

int energy_bar_lit(float w, int nseg) {
    int lit = (int)(energy_bar_ratio(w) * nseg + 0.5f);
    if (lit < 1 && w >= 50.0f) lit = 1;
    return lit > nseg ? nseg : lit;
}

float energy_power_w(void) {
    if (settings.client_mode) {
        if (master_fresh()) return g_master.power_w;
        if (hw_state.connected_p1) return hw_state.power_w;
        if (meter_state.connected) return meter_state.power_w;
        if (settings.enable_ha && ha_state.have_power) return ha_state.energy_power_w;
    }
    switch (ENERGY_SOURCE_OF(ENERGY_VAL_POWER)) {
        case 1:  return hw_state.power_w;
        case 2:  return p1esp_state.power_w;
        case 3:  return ha_state.energy_power_w;
        default: return meteradapter_power_w();
    }
}

/* Cumulative gas (<0 means "no gas reading available"). */
float energy_gas_m3(void) {
    if (settings.client_mode) {
        if (g_master.gas_m3 > 0) return g_master.gas_m3;
        if (hw_state.connected_p1) return hw_state.gas_m3;
        if (meter_state.gas_m3 > 0) return meter_state.gas_m3;
        if (settings.enable_ha && ha_state.have_gas) return ha_state.energy_gas_m3;
    }
    switch (ENERGY_SOURCE_OF(ENERGY_VAL_GAS)) {
        case 1:  return hw_state.connected_p1 ? hw_state.gas_m3 : -1.0f;
        case 2:  return p1esp_state.connected ? p1esp_state.gas_m3 : -1.0f;
        case 3:  return ha_state.have_gas ? ha_state.energy_gas_m3 : -1.0f;
        default: return meter_state.gas_m3 > 0 ? meter_state.gas_m3 : -1.0f;
    }
}

/* Gas of the last hour, m3: the meter adapter's current rate (m3/h) or, with
 * no rate, today's gas so far; a client shows the master's day total. */
float energy_gas_hour_m3(void) {
    if (settings.client_mode) {
        /* the master sends no hourly rate: the day so far, as before */
        if (g_master.gas_today_m3 >= 0) return g_master.gas_today_m3;
        if (hw_state.connected_p1) return hw_state.gas_hour_m3;
        if (meter_state.gas_now_m3h > 0) return meter_state.gas_now_m3h;
        if (meter_state.gas_today_m3 >= 0) return meter_state.gas_today_m3;
    }
    /* Home Assistant picked for the gas: it has no rate, so the day so far (never the adapter's) */
    if (ENERGY_FIXED(ENERGY_VAL_GAS) && ENERGY_SOURCE_OF(ENERGY_VAL_GAS) == ENERGY_SRC_HA)
        return energy_gas_today_m3();
    switch (ENERGY_SOURCE_OF(ENERGY_VAL_GAS)) {
        case 1:  return hw_state.connected_p1 ? hw_state.gas_hour_m3 : -1.0f;
        case 2:  return p1esp_state.connected ? p1esp_state.gas_hour_m3 : -1.0f;
        default:
            if (meter_state.gas_now_m3h > 0) return meter_state.gas_now_m3h;
            return meter_state.gas_today_m3 >= 0 ? meter_state.gas_today_m3 : -1.0f;
    }
}

/* The rate itself, m3/h, for the Toon API: -1 when there is none (a client and
 * Home Assistant only know the day total), 0 when nothing flows. */
float energy_gas_rate_m3h(void) {
    if (settings.client_mode && g_master.gas_today_m3 >= 0) return -1.0f;
    if (!settings.client_mode) {
        int src = ENERGY_SOURCE_OF(ENERGY_VAL_GAS);
        if (src == ENERGY_SRC_HA) return -1.0f;
        if (src == 1 || src == 2) return energy_gas_hour_m3();
    } else if (hw_state.connected_p1) return hw_state.gas_hour_m3;
    if (meter_state.gas_now_m3h > 0) return meter_state.gas_now_m3h;
    return meter_state.gas_today_m3 >= 0 ? 0.0f : -1.0f;
}

/* Which source's registers to show for a value: ENERGY_SRC_*, or -1 for none.
 * On automatic a P1 that does not answer, and Home Assistant, give the meter
 * adapter's registers; a picked source is never replaced by another one. */
static int readings_source(int val) {
    int src = ENERGY_SOURCE_OF(val);
    int up = src == ENERGY_SRC_HOMEWIZARD ? hw_state.connected_p1 :
             src == ENERGY_SRC_ESPHOME    ? p1esp_state.connected :
             src == ENERGY_SRC_HA         ? settings.enable_ha && ENERGY_FIXED(val) : 1;
    return up ? src : ENERGY_FIXED(val) ? -1 : ENERGY_SRC_ADAPTER;
}

int energy_readings(energy_readings_t * r) {
    static const char * const names[] = { "happ_pwrusage dataset", "HomeWizard P1", "ESPHome P1", "Home Assistant" };
    if (!r) return 0;
    r->elec_normal_wh = r->elec_low_wh = r->prod_normal_wh = r->prod_low_wh = r->gas_l = NAN;
    #define POS_OR_NAN(x) ((x) > 0 ? (double)(x) : NAN)
    int se = readings_source(ENERGY_VAL_ELEC), sg = readings_source(ENERGY_VAL_GAS);
    switch (se) {
        case ENERGY_SRC_HOMEWIZARD:
            r->elec_normal_wh = POS_OR_NAN(hw_state.kwh_import_t2) * 1000.0;
            r->elec_low_wh    = POS_OR_NAN(hw_state.kwh_import_t1) * 1000.0;
            r->prod_normal_wh = POS_OR_NAN(hw_state.kwh_export_t2) * 1000.0;
            r->prod_low_wh    = POS_OR_NAN(hw_state.kwh_export_t1) * 1000.0;
            break;
        case ENERGY_SRC_ESPHOME:
            r->elec_normal_wh = POS_OR_NAN(p1esp_state.kwh_import_t2) * 1000.0;
            r->elec_low_wh    = POS_OR_NAN(p1esp_state.kwh_import_t1) * 1000.0;
            r->prod_normal_wh = POS_OR_NAN(p1esp_state.kwh_export_t2) * 1000.0;
            r->prod_low_wh    = POS_OR_NAN(p1esp_state.kwh_export_t1) * 1000.0;
            break;
        case ENERGY_SRC_HA:                     /* import only: no export sensors */
            if (ha_state.have_elec_t2) r->elec_normal_wh = POS_OR_NAN(ha_state.elec_t2_wh);
            if (ha_state.have_elec_t1) r->elec_low_wh    = POS_OR_NAN(ha_state.elec_t1_wh);
            break;
        case ENERGY_SRC_ADAPTER:
            /* only an export register: not a meter that reports yet */
            if (!(meter_state.reading_elec_normal_wh > 0 || meter_state.reading_elec_low_wh > 0 ||
                  meter_state.reading_gas_l > 0)) break;
            r->elec_normal_wh = POS_OR_NAN(meter_state.reading_elec_normal_wh);
            r->elec_low_wh    = POS_OR_NAN(meter_state.reading_elec_low_wh);
            r->prod_normal_wh = POS_OR_NAN(meter_state.reading_prod_normal_wh);
            r->prod_low_wh    = POS_OR_NAN(meter_state.reading_prod_low_wh);
            break;
        default: break;
    }
    switch (sg) {
        case ENERGY_SRC_HOMEWIZARD: r->gas_l = POS_OR_NAN(hw_state.gas_m3) * 1000.0; break;
        case ENERGY_SRC_ESPHOME:    r->gas_l = POS_OR_NAN(p1esp_state.gas_m3) * 1000.0; break;
        case ENERGY_SRC_HA:         if (ha_state.have_gas) r->gas_l = POS_OR_NAN(ha_state.energy_gas_m3) * 1000.0; break;
        case ENERGY_SRC_ADAPTER:    r->gas_l = POS_OR_NAN(meter_state.reading_gas_l); break;
        default: break;
    }
    #undef POS_OR_NAN
    int have = !isnan(r->elec_normal_wh) || !isnan(r->elec_low_wh) || !isnan(r->gas_l) ||
               !isnan(r->prod_normal_wh) || !isnan(r->prod_low_wh);
    r->source = !have ? NULL : se == sg ? names[se] : "a source per value";
    return have;
}

/* --- today's baselines kept over a UI restart --------------------------------
 * "Today" = reading now - reading at 00:00. The 00:00 reading comes from
 * hcb_rrd when that holds this meter (the Toon's own meter adapter); with a
 * reading from elsewhere (Domoticz, HA, a HomeWizard P1, ...) it is the first
 * reading seen today - and a UI restart used to start "today" at 0 again
 * (user report: gas of the day reset). So each baseline is kept in a small
 * file: one line "<name> <day> <value> <exact>", written when a day starts,
 * when the exact 00:00 value is found and on a meter swap (a few writes a
 * day), read back once after a start. */
static pthread_mutex_t g_dbf_mtx = PTHREAD_MUTEX_INITIALIZER;

static const char * daybase_path(void) {
    static char buf[256];
    const char * d = getenv("TOONUI_DATA_DIR");
    if (d && *d) { snprintf(buf, sizeof buf, "%s/freetoon_daybase.txt", d); return buf; }
    return "/mnt/data/freetoon_daybase.txt";
}

/* 1 = found today's baseline for `name` */
static int daybase_load(const char * name, int day, double * val, int * exact) {
    pthread_mutex_lock(&g_dbf_mtx);
    FILE * f = fopen(daybase_path(), "r");
    int found = 0;
    if (f) {
        char n[16]; int d, ex; double v;
        while (!found && fscanf(f, "%15s %d %lf %d", n, &d, &v, &ex) == 4)
            if (!strcmp(n, name) && d == day && v > 0) { *val = v; *exact = ex; found = 1; }
        fclose(f);
    }
    pthread_mutex_unlock(&g_dbf_mtx);
    return found;
}

static void daybase_save(const char * name, int day, double val, int exact) {
    pthread_mutex_lock(&g_dbf_mtx);
    char lines[16][64]; int nl = 0;
    FILE * f = fopen(daybase_path(), "r");
    if (f) {                                   /* keep the other meters' lines */
        char n[16]; int d, ex; double v;
        while (nl < 15 && fscanf(f, "%15s %d %lf %d", n, &d, &v, &ex) == 4)
            if (strcmp(n, name)) snprintf(lines[nl++], sizeof lines[0], "%s %d %.4f %d", n, d, v, ex);
        fclose(f);
    }
    snprintf(lines[nl++], sizeof lines[0], "%s %d %.4f %d", name, day, val, exact ? 1 : 0);
    char tmp[280];
    snprintf(tmp, sizeof tmp, "%s.tmp", daybase_path());
    f = fopen(tmp, "w");
    if (f) {
        for (int i = 0; i < nl; i++) fprintf(f, "%s\n", lines[i]);
        if (fclose(f) == 0) rename(tmp, daybase_path());
    }
    pthread_mutex_unlock(&g_dbf_mtx);
}

/* Gas and electricity keep a baseline per source ("gas@1": the HomeWizard's),
 * as two meters can have different readings. The name without a source is a
 * client's (its master's values) or a file from before this. */
static const char * daybase_name(char * out, size_t n, const char * what, int src) {
    if (src < 0) snprintf(out, n, "%s", what);
    else snprintf(out, n, "%s@%d", what, src);
    return out;
}

/* 1 = today has a baseline of `what` for a source other than src: the source
 * was changed today, before a restart. */
static int daybase_other_source(const char * what, int src, int day) {
    char nm[16]; double v; int ex;
    for (int i = 0; i < 4; i++)
        if (i != src && daybase_load(daybase_name(nm, sizeof nm, what, i), day, &v, &ex)) return 1;
    return 0;
}

/* Start of a day (or the first reading after a start or a change of source):
 * today's baseline from the file when it is plausible for this reading, else
 * this reading. `switched`: another source was used today, so without a
 * baseline of its own this source counts from now (the 00:00 value in the
 * history is the other meter's). */
static void daybase_begin(const char * name, int first_call, int day, double cur, double max_day,
                          int rolled, int switched, double * base, int * exact) {
    double v; int ex;
    int found = first_call && daybase_load(name, day, &v, &ex);
    if (first_call && !found && !switched) {       /* a file from before the baselines per source */
        char old[16];
        snprintf(old, sizeof old, "%s", name);
        char * at = strchr(old, '@');
        if (at) { *at = 0; found = daybase_load(old, day, &v, &ex); }
    }
    if (found && v <= cur + 0.001 && cur - v <= max_day) {
        *base = v;
        *exact = ex;
        fprintf(stderr, "[energy] %s: today's baseline %.3f kept from before the restart\n", name, v);
        return;
    }
    *base = cur;
    *exact = rolled || switched;
    daybase_save(name, day, cur, *exact);
}

/* --- gas used since local midnight, for sources that only give a meter
 * reading (HomeWizard / ESPHome P1, a Home Assistant gas meter sensor) ---
 * today = reading now - reading at 00:00. The 00:00 reading comes from the
 * hourly gas_quantity sample in the history (hist.h; litres; FreeToon pushes
 * it for a HomeWizard/ESPHome P1, happ_pwrusage for the Toon's own meter),
 * looked up on a background thread so the UI never waits for the store.
 * Until that is known (or when it isn't there, e.g. the first day after
 * installing) the first reading seen today is the baseline, kept in the
 * daybase file over a UI restart. */
static pthread_mutex_t g_gb_mtx = PTHREAD_MUTEX_INITIALIZER;
static char   g_gb_name[16] = "gas";   /* its name in the daybase file */
static int    g_gb_day = -1;           /* year*1000 + yday of the baseline */
static double g_gb_m3 = -1;            /* cumulative m3 at 00:00 */
static int    g_gb_exact = 0;          /* 1 = from hcb_rrd at 00:00 */
static int    g_gb_busy = 0;
static long   g_gb_last_try = 0;
static double g_gb_cur = -1;           /* latest reading, for the thread's sanity check */
static long   g_gb_last_seen = 0;      /* time of the previous gas_since_midnight call */

/* Most gas a household burns in one day; a 00:00 value further below the
 * current reading than this is not ours. */
#define GAS_MAX_DAY_M3 150.0

static void * gas_baseline_thread(void * arg) {
    int day = (int)(intptr_t)arg;
    time_t now = time(NULL);
    struct tm lt;
    localtime_r(&now, &lt);
    lt.tm_hour = 0; lt.tm_min = 0; lt.tm_sec = 0; lt.tm_isdst = -1;
    long midnight = (long)mktime(&lt);
    double v = -1;   /* the 00:00 reading (hist.h), dm3 */
    if (hist_value_at("gas_quantity", "5yrhours", midnight, &v, HIST_LOCAL) != 1) v = -1;
    pthread_mutex_lock(&g_gb_mtx);
    /* gas_quantity is the stock happ_pwrusage logger: hcb_rrd keeps sampling
     * the meter adapter's (last known) counter into it next to our pushes.
     * After a switch from the Toon meter adapter to a P1 that frozen old
     * reading can be the 00:00 sample every day — "today" then shows the
     * whole gap between the two counters. Only accept a plausible value. */
    if (v > 0 && day == g_gb_day && !g_gb_exact) {   /* not after a rebase */
        double m3 = v / 1000.0;
        if (g_gb_cur > 0 && (m3 > g_gb_cur + 0.001 || g_gb_cur - m3 > GAS_MAX_DAY_M3)) {
            fprintf(stderr, "[energy] gas at 00:00 from hcb_rrd %.3f m3 does not fit current "
                            "reading %.3f m3 (old meter adapter data?): ignored\n", m3, g_gb_cur);
            g_gb_exact = 1;                    /* don't keep asking today */
            daybase_save(g_gb_name, day, g_gb_m3, 1);   /* (nor after a restart) */
        } else {
            g_gb_m3 = m3;
            g_gb_exact = 1;
            fprintf(stderr, "[energy] gas at 00:00 from hcb_rrd: %.3f m3\n", g_gb_m3);
            daybase_save(g_gb_name, day, g_gb_m3, 1);
        }
    }
    g_gb_busy = 0;
    pthread_mutex_unlock(&g_gb_mtx);
    return NULL;
}

static int    g_gb_src = -2;            /* the source of the baseline, -1 = a client, -2 = none yet */

/* The meter adapter gives "today" itself; remember that it was the source, so
 * a change to another one starts a baseline of its own. */
static void gas_today_from_adapter(void) {
    pthread_mutex_lock(&g_gb_mtx);
    g_gb_src = ENERGY_SRC_ADAPTER;
    pthread_mutex_unlock(&g_gb_mtx);
}

static float gas_since_midnight(float cum_m3, int src) {
    if (cum_m3 <= 0) return -1.0f;
    time_t now = time(NULL);
    struct tm lt;
    localtime_r(&now, &lt);
    int day = (lt.tm_year + 1900) * 1000 + lt.tm_yday;
    float out;
    pthread_mutex_lock(&g_gb_mtx);
    int changed = src != g_gb_src && g_gb_src != -2;    /* another source than the previous call */
    if (day != g_gb_day || changed) {            /* new day, first call or another source */
        /* Running across midnight with a fresh reading (the previous one
         * < 15 min ago): our own first value of the day IS the 00:00
         * reading — no need for hcb_rrd. */
        int rolled = !changed && g_gb_day >= 0 && g_gb_last_seen > 0 && (long)now - g_gb_last_seen < 900;
        int first = g_gb_day < 0 || changed;
        int switched = changed || (first && src >= 0 && daybase_other_source("gas", src, day));
        g_gb_src = src;
        daybase_name(g_gb_name, sizeof g_gb_name, "gas", src);
        g_gb_day = day;
        daybase_begin(g_gb_name, first, day, cum_m3, GAS_MAX_DAY_M3, rolled, switched, &g_gb_m3, &g_gb_exact);
        g_gb_last_try = 0;
    }
    g_gb_cur = cum_m3;
    g_gb_last_seen = (long)now;
    /* Baseline above the current reading: the meter was replaced (a new one
     * restarts near 0) and the 00:00 value, or the first one seen today, is
     * the old meter's. Count from the new meter's reading instead of
     * clamping "today" to 0 for the rest of the day. The usage between
     * 00:00 and the swap is lost — the two counters can't be joined. */
    if (cum_m3 < g_gb_m3 - 0.001) {
        fprintf(stderr, "[energy] gas reading %.3f below today's baseline %.3f m3 (new meter?): rebased\n",
                cum_m3, g_gb_m3);
        g_gb_m3 = cum_m3;
        g_gb_exact = 1;                        /* don't fetch the old 00:00 value again */
        daybase_save(g_gb_name, day, g_gb_m3, 1);
    }
    /* look the 00:00 reading up: at once, then every 10 min until found */
    if (!g_gb_exact && !g_gb_busy && !settings.client_mode && (long)now - g_gb_last_try >= 600) {
        g_gb_busy = 1;
        g_gb_last_try = (long)now;
        pthread_t t;
        if (pthread_create(&t, NULL, gas_baseline_thread, (void *)(intptr_t)day) == 0) pthread_detach(t);
        else g_gb_busy = 0;
    }
    out = (float)(cum_m3 - g_gb_m3);
    pthread_mutex_unlock(&g_gb_mtx);
    return out < 0 ? 0.0f : out;               /* meter swap / bad sample */
}

/* --- water used since local midnight ---------------------------------------
 * As gas_since_midnight: reading now - reading at 00:00. The 00:00 reading
 * is the hourly sample of water_quantity (litres; FreeToon pushes it for a
 * HomeWizard water meter / ToonWater; hcb_rrd keeps water only in
 * "10yrhours"). Until it is known, the first reading seen today is the
 * baseline. The user's offset cancels out, so the raw counter is used. */
static pthread_mutex_t g_wb_mtx = PTHREAD_MUTEX_INITIALIZER;
static int    g_wb_day = -1, g_wb_exact = 0, g_wb_busy = 0;
static double g_wb_m3 = -1, g_wb_cur = -1;
static long   g_wb_last_try = 0, g_wb_last_seen = 0;
#define WATER_MAX_DAY_M3 30.0   /* most water in a day: a 00:00 value further below is not ours */

static void * water_baseline_thread(void * arg) {
    int day = (int)(intptr_t)arg;
    time_t now = time(NULL);
    struct tm lt;
    localtime_r(&now, &lt);
    lt.tm_hour = 0; lt.tm_min = 0; lt.tm_sec = 0; lt.tm_isdst = -1;
    long midnight = (long)mktime(&lt);
    double v = -1;   /* the 00:00 reading (hist.h), litres */
    if (hist_value_at("water_quantity", "10yrhours", midnight, &v, HIST_LOCAL) != 1) v = -1;
    pthread_mutex_lock(&g_wb_mtx);
    if (v > 0 && day == g_wb_day && !g_wb_exact) {
        double m3 = v / 1000.0;
        if (g_wb_cur > 0 && (m3 > g_wb_cur + 0.001 || g_wb_cur - m3 > WATER_MAX_DAY_M3)) {
            fprintf(stderr, "[energy] water at 00:00 from hcb_rrd %.3f m3 does not fit current "
                            "reading %.3f m3: ignored\n", m3, g_wb_cur);
        } else {
            g_wb_m3 = m3;
            fprintf(stderr, "[energy] water at 00:00 from hcb_rrd: %.3f m3\n", g_wb_m3);
        }
        g_wb_exact = 1;
        daybase_save("water", day, g_wb_m3, 1);
    }
    g_wb_busy = 0;
    pthread_mutex_unlock(&g_wb_mtx);
    return NULL;
}

static float water_since_midnight(double cum_m3) {
    if (cum_m3 <= 0) return -1.0f;
    time_t now = time(NULL);
    struct tm lt;
    localtime_r(&now, &lt);
    int day = (lt.tm_year + 1900) * 1000 + lt.tm_yday;
    float out;
    pthread_mutex_lock(&g_wb_mtx);
    if (day != g_wb_day) {
        int rolled = g_wb_day >= 0 && g_wb_last_seen > 0 && (long)now - g_wb_last_seen < 900;
        int first = g_wb_day < 0;
        g_wb_day = day;
        daybase_begin("water", first, day, cum_m3, WATER_MAX_DAY_M3, rolled, 0, &g_wb_m3, &g_wb_exact);
        g_wb_last_try = 0;
    }
    g_wb_cur = cum_m3;
    g_wb_last_seen = (long)now;
    if (cum_m3 < g_wb_m3 - 0.001) {            /* new meter / counter reset */
        fprintf(stderr, "[energy] water reading %.3f below today's baseline %.3f m3: rebased\n",
                cum_m3, g_wb_m3);
        g_wb_m3 = cum_m3;
        g_wb_exact = 1;
        daybase_save("water", day, g_wb_m3, 1);
    }
    if (!g_wb_exact && !g_wb_busy && !settings.client_mode && (long)now - g_wb_last_try >= 600) {
        g_wb_busy = 1;
        g_wb_last_try = (long)now;
        pthread_t t;
        if (pthread_create(&t, NULL, water_baseline_thread, (void *)(intptr_t)day) == 0) pthread_detach(t);
        else g_wb_busy = 0;
    }
    out = (float)(cum_m3 - g_wb_m3);
    pthread_mutex_unlock(&g_wb_mtx);
    return out < 0 ? 0.0f : out;
}

/* --- water: the one source (energy.h) ------------------------------------ */
#define WATER_ADAPTER_STALE_S 600     /* the own driver reports every ~10 s */
#define WATER_ENECO_STALE_S   3600    /* the dataset may only come on a change */
#define WATER_ENECO_FLOW_S    600     /* its flow counts this long */

/* A client Toon: the master's water (state frame, client_link.c). */
static struct {
    volatile int    connected;
    volatile double total_m3;         /* raw, <=0 = not known */
    volatile float  lpm, session_l;
    volatile int    session_active, session_age_s;
    volatile double today_m3;         /* <0 = not sent */
    volatile long   at;               /* time() of the last frame, 0 = never */
} g_mw = { 0, 0, 0, 0, 0, 0, -1, 0 };

void energy_master_water(int connected, double total_m3, float lpm, float session_l,
                         int session_active, int session_age_s, double today_m3) {
    g_mw.connected = connected;
    g_mw.total_m3 = total_m3;
    g_mw.lpm = lpm;
    g_mw.session_l = session_l;
    g_mw.session_active = session_active;
    g_mw.session_age_s = session_age_s;
    g_mw.today_m3 = today_m3;
    g_mw.at = (long)time(NULL);
}

static int hw_water(void) {
    return water_enabled() && hw_state.connected_water;
}

/* A water meter on the meter adapter (own Z-Wave driver, a v4 adapter's
 * input 2; meteradapter_own.c). */
static int adapter_water(double * m3) {
    if (!meter_state.water_at || (long)time(NULL) - meter_state.water_at > WATER_ADAPTER_STALE_S ||
        meter_state.water_m3 <= 0) return 0;
    if (m3) *m3 = meter_state.water_m3;
    return 1;
}

/* Eneco's water reader (happ_pwrusage waterUsage dataset, stock only). */
static int eneco_water(void) {
    return meter_state.ds_water_installed && meter_state.ds_water_at &&
           (long)time(NULL) - meter_state.ds_water_at < WATER_ENECO_STALE_S;
}

int water_source(void) {
    if (settings.client_mode)
        return g_mw.connected && g_mw.at && (long)time(NULL) - g_mw.at < MASTER_STALE_S
               ? WATER_SRC_MASTER : WATER_SRC_NONE;
    if (hw_water())          return WATER_SRC_HOMEWIZARD;
    if (adapter_water(NULL)) return WATER_SRC_ADAPTER;
    if (eneco_water())       return WATER_SRC_ENECO;
    return WATER_SRC_NONE;
}

const char * water_source_name(void) {
    switch (water_source()) {
        case WATER_SRC_HOMEWIZARD: return water_choice() == 2 ? "ToonWater" : "HomeWizard";
        case WATER_SRC_ADAPTER:    return "meter adapter";
        case WATER_SRC_ENECO:      return "Eneco";
        case WATER_SRC_MASTER:     return "master";
        default:                   return "";
    }
}

int water_available(void) { return water_source() != WATER_SRC_NONE; }

int water_configured(void) { return water_enabled() || water_available(); }

float water_now_lpm(void) {
    float v = 0;
    switch (water_source()) {
        case WATER_SRC_HOMEWIZARD: v = hw_state.water_lpm; break;
        case WATER_SRC_ADAPTER:    v = meter_state.water_lpm; break;
        case WATER_SRC_ENECO:
            if ((long)time(NULL) - meter_state.ds_water_at < WATER_ENECO_FLOW_S)
                v = meter_state.ds_water_lph / 60.0f;
            break;
        case WATER_SRC_MASTER:     v = g_mw.lpm; break;
        default: break;
    }
    return isfinite(v) && v > 0 ? v : 0.0f;
}

float water_session_l(void) {
    switch (water_source()) {
        case WATER_SRC_HOMEWIZARD: return hw_state.water_session_l;
        case WATER_SRC_MASTER:     return g_mw.session_l;
        default:                   return 0.0f;
    }
}

int water_session_active(void) {
    switch (water_source()) {
        case WATER_SRC_HOMEWIZARD: return hw_state.water_session_active;
        case WATER_SRC_MASTER:     return g_mw.session_active;
        default:                   return 0;
    }
}

int water_session_age_s(void) {
    switch (water_source()) {
        case WATER_SRC_HOMEWIZARD: return hw_state.water_session_age_s;
        case WATER_SRC_MASTER:     return g_mw.session_age_s;
        default:                   return 0;
    }
}

double water_raw_m3(void) {
    double a;
    switch (water_source()) {
        case WATER_SRC_HOMEWIZARD:
            if (hw_state.water_total_m3 > 0) return (double)hw_state.water_total_m3;
            /* a HomeWizard without its starting reading set: the adapter's, as before */
            return adapter_water(&a) ? a : -1.0;
        case WATER_SRC_ADAPTER:
            return adapter_water(&a) ? a : -1.0;
        case WATER_SRC_ENECO:
            return meter_state.ds_water_reading_l > 0 ? meter_state.ds_water_reading_l / 1000.0 : -1.0;
        case WATER_SRC_MASTER:
            return g_mw.total_m3 > 0 ? g_mw.total_m3 : -1.0;
        default:
            return -1.0;
    }
}

double water_meter_m3(void) {
    double m = water_raw_m3();
    return m > 0 ? m + settings.water_offset_m3 : -1.0;
}

float energy_water_today_m3(void) {
    int src = water_source();
    if (src == WATER_SRC_NONE) return -1.0f;
    if (src == WATER_SRC_MASTER && g_mw.today_m3 >= 0) return (float)g_mw.today_m3;
    /* Eneco's own count of today (the stock "Water vandaag" tile) */
    if (src == WATER_SRC_ENECO && meter_state.ds_water_day_l >= 0)
        return (float)(meter_state.ds_water_day_l / 1000.0);
    if (src == WATER_SRC_HOMEWIZARD) /* the counter as is, also while it reads 0 (as before) */
        return water_since_midnight((double)hw_state.water_total_m3);
    double m = water_raw_m3();
    return m > 0 ? water_since_midnight(m) : -1.0f;
}

/* Today's total gas in m³ (<0 when unavailable). Was the trailing hour for a
 * HomeWizard/ESPHome P1 and the meter total for Home Assistant. */
float energy_gas_today_m3(void) {
    if (settings.client_mode) {
        if (g_master.gas_today_m3 >= 0) return g_master.gas_today_m3;
        if (meter_state.gas_today_m3 >= 0) return meter_state.gas_today_m3;
        if (hw_state.connected_p1 && hw_state.gas_m3 > 0) return gas_since_midnight(hw_state.gas_m3, -1);
        if (settings.enable_ha && ha_state.have_gas) return gas_since_midnight(ha_state.energy_gas_m3, -1);
    }
    int src = settings.client_mode ? -1 : ENERGY_SOURCE_OF(ENERGY_VAL_GAS);
    switch (ENERGY_SOURCE_OF(ENERGY_VAL_GAS)) {
        case 1:  return hw_state.connected_p1 ? gas_since_midnight(hw_state.gas_m3, src) : -1.0f;
        case 2:  return p1esp_state.connected ? gas_since_midnight(p1esp_state.gas_m3, src) : -1.0f;
        case 3:  return ha_state.have_gas ? gas_since_midnight(ha_state.energy_gas_m3, src) : -1.0f;
        default:
            if (!settings.client_mode) gas_today_from_adapter();
            return meter_state.gas_today_m3 >= 0 ? meter_state.gas_today_m3 : -1.0f;
    }
}

/* --- electricity used since local midnight (kWh) --- */
static pthread_mutex_t g_eb_mtx = PTHREAD_MUTEX_INITIALIZER;
static char   g_eb_name[16] = "elec";   /* its name in the daybase file */
static int    g_eb_day = -1;
static double g_eb_kwh = -1;
static int    g_eb_exact = 0;
static int    g_eb_busy = 0;
static long   g_eb_last_try = 0;
static double g_eb_cur = -1;
static long   g_eb_last_seen = 0;
#define ELEC_MAX_DAY_KWH 300.0  /* most electricity in a day, as GAS_MAX_DAY_M3 */

static void * elec_baseline_thread(void * arg) {
    int day = (int)(intptr_t)arg;
    time_t now = time(NULL);
    struct tm lt;
    localtime_r(&now, &lt);
    lt.tm_hour = 0; lt.tm_min = 0; lt.tm_sec = 0; lt.tm_isdst = -1;
    long midnight = (long)mktime(&lt);
    double v_nt = -1, v_lt = -1;   /* the 00:00 readings (hist.h), Wh */
    if (hist_value_at("elec_quantity_nt", "5yrhours", midnight, &v_nt, HIST_LOCAL) != 1) v_nt = -1;
    if (hist_value_at("elec_quantity_lt", "5yrhours", midnight, &v_lt, HIST_LOCAL) != 1) v_lt = -1;
    pthread_mutex_lock(&g_eb_mtx);
    if ((v_nt > 0 || v_lt > 0) && day == g_eb_day && !g_eb_exact) {
        double kwh = ((v_nt > 0 ? v_nt : 0) + (v_lt > 0 ? v_lt : 0)) / 1000.0;
        /* Same stale-meter-adapter guard as the gas baseline. */
        if (g_eb_cur > 0 && (kwh > g_eb_cur + 0.001 || g_eb_cur - kwh > ELEC_MAX_DAY_KWH)) {
            fprintf(stderr, "[energy] elec at 00:00 from hcb_rrd %.3f kWh does not fit current "
                            "reading %.3f kWh (old meter adapter data?): ignored\n", kwh, g_eb_cur);
        } else {
            g_eb_kwh = kwh;
            fprintf(stderr, "[energy] elec at 00:00 from hcb_rrd: %.3f kWh\n", g_eb_kwh);
        }
        g_eb_exact = 1;
        daybase_save(g_eb_name, day, g_eb_kwh, 1);
    }
    g_eb_busy = 0;
    pthread_mutex_unlock(&g_eb_mtx);
    return NULL;
}

static int    g_eb_src = -2;            /* the source of the baseline, -1 = a client, -2 = none yet */

/* The meter adapter gives "today" itself; remember that it was the source, so
 * a change to another one starts a baseline of its own. */
static void elec_today_from_adapter(void) {
    pthread_mutex_lock(&g_eb_mtx);
    g_eb_src = ENERGY_SRC_ADAPTER;
    pthread_mutex_unlock(&g_eb_mtx);
}

static float elec_since_midnight(double cum_kwh, int src) {
    if (cum_kwh <= 0) return -1.0f;
    time_t now = time(NULL);
    struct tm lt;
    localtime_r(&now, &lt);
    int day = (lt.tm_year + 1900) * 1000 + lt.tm_yday;
    float out;
    pthread_mutex_lock(&g_eb_mtx);
    int changed = src != g_eb_src && g_eb_src != -2;    /* another source than the previous call */
    if (day != g_eb_day || changed) {            /* new day, first call or another source */
        int rolled = !changed && g_eb_day >= 0 && g_eb_last_seen > 0 && (long)now - g_eb_last_seen < 900;
        int first = g_eb_day < 0 || changed;
        int switched = changed || (first && src >= 0 && daybase_other_source("elec", src, day));
        g_eb_src = src;
        daybase_name(g_eb_name, sizeof g_eb_name, "elec", src);
        g_eb_day = day;                    /* see gas_since_midnight */
        daybase_begin(g_eb_name, first, day, cum_kwh, ELEC_MAX_DAY_KWH, rolled, switched, &g_eb_kwh, &g_eb_exact);
        g_eb_last_try = 0;
    }
    g_eb_cur = cum_kwh;
    g_eb_last_seen = (long)now;
    /* New meter (reading below the baseline): rebase, see gas_since_midnight. */
    if (cum_kwh < g_eb_kwh - 0.001) {
        fprintf(stderr, "[energy] elec reading %.3f below today's baseline %.3f kWh (new meter?): rebased\n",
                cum_kwh, g_eb_kwh);
        g_eb_kwh = cum_kwh;
        g_eb_exact = 1;
        daybase_save(g_eb_name, day, g_eb_kwh, 1);
    }
    if (!g_eb_exact && !g_eb_busy && !settings.client_mode && (long)now - g_eb_last_try >= 600) {
        g_eb_busy = 1;
        g_eb_last_try = (long)now;
        pthread_t t;
        if (pthread_create(&t, NULL, elec_baseline_thread, (void *)(intptr_t)day) == 0) pthread_detach(t);
        else g_eb_busy = 0;
    }
    out = (float)(cum_kwh - g_eb_kwh);
    pthread_mutex_unlock(&g_eb_mtx);
    return out < 0 ? 0.0f : out;
}

/* Today's total electricity import in kWh (<0 when unavailable). */
float energy_elec_today_kwh(void) {
    if (settings.client_mode) {
        if (g_master.elec_today_kwh >= 0) return g_master.elec_today_kwh;
        if (meter_state.elec_today_kwh >= 0) return meter_state.elec_today_kwh;
        if (hw_state.connected_p1) {
            double c = hw_state.kwh_import_total > 0 ? hw_state.kwh_import_total
                                                     : (hw_state.kwh_import_t1 + hw_state.kwh_import_t2);
            if (c > 0) return elec_since_midnight(c, -1);
        }
    }
    int src = settings.client_mode ? -1 : ENERGY_SOURCE_OF(ENERGY_VAL_ELEC);
    switch (ENERGY_SOURCE_OF(ENERGY_VAL_ELEC)) {
        case 1: { /* HomeWizard P1 */
            if (!hw_state.connected_p1) return -1.0f;
            double c = hw_state.kwh_import_total > 0 ? hw_state.kwh_import_total
                                                     : (hw_state.kwh_import_t1 + hw_state.kwh_import_t2);
            return elec_since_midnight(c, src);
        }
        case 2: { /* ESPHome P1 */
            if (!p1esp_state.connected) return -1.0f;
            double c = p1esp_state.kwh_import_t1 + p1esp_state.kwh_import_t2;
            return elec_since_midnight(c, src);
        }
        case 3: { /* Home Assistant: its import counters when picked for this value */
            if (ENERGY_FIXED(ENERGY_VAL_ELEC)) {
                if (!settings.enable_ha || !ha_state.have_elec_t1 || !ha_state.have_elec_t2) return -1.0f;
                return elec_since_midnight((ha_state.elec_t1_wh + ha_state.elec_t2_wh) / 1000.0, src);
            }
            if (meter_state.elec_today_kwh >= 0) return meter_state.elec_today_kwh;
            return -1.0f;
        }
        default: { /* meteradapter / Toon smart meter */
            if (meter_state.elec_today_kwh >= 0 && !settings.client_mode) elec_today_from_adapter();
            if (meter_state.elec_today_kwh >= 0) return meter_state.elec_today_kwh;
            if (meter_state.reading_elec_normal_wh > 0 || meter_state.reading_elec_low_wh > 0) {
                double c = ((meter_state.reading_elec_normal_wh > 0 ? meter_state.reading_elec_normal_wh : 0) +
                            (meter_state.reading_elec_low_wh > 0 ? meter_state.reading_elec_low_wh : 0)) / 1000.0;
                return elec_since_midnight(c, src);
            }
            return -1.0f;
        }
    }
}

#define ADAPTER_WAIT_S 60            /* after a start: the list of adapters and the first value may still come */
int energy_adapter_absent(void) {
    static volatile long t0 = 0;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    if (!t0) t0 = (long)ts.tv_sec + 1;
    long up = (long)ts.tv_sec + 1 - t0;
#ifdef SIM
    if (getenv("SIM_UP_S")) up = atol(getenv("SIM_UP_S"));
#endif
    if (up < ADAPTER_WAIT_S || meter_state.connected || meter_state.last_flow_s) return 0;
    ma_info_t in;
    ma_get_info(&in);
    return in.n == 0;
}

const char * energy_offline_label(void) {
    if (settings.client_mode)
        return tr("Master offline", "Master offline");
    switch (ENERGY_SOURCE_OF(ENERGY_VAL_POWER)) {
        case 1:
            return hw_state.polled_p1 ? tr("P1 offline", "P1 offline")
                                      : tr("Initialiseren...", "Initializing...");
        case 2:
            return p1esp_state.polled ? tr("P1 offline", "P1 offline")
                                      : tr("Initialiseren...", "Initializing...");
        case 3:
            if (!settings.ha_power_entity[0])
                return tr("Geen sensor gekozen", "No sensor selected");
            return ha_state.connected ? tr("Geen waarde", "No value")      /* the sensor is "unavailable" */
                                      : tr("HA offline", "HA offline");
        default:
            if (energy_adapter_absent())      /* it was removed, or there never was one */
                return tr("Geen meter gekozen", "No meter selected");
            /* meteradapter: last_flow_s == 0 means no notify has arrived yet */
            return meter_state.last_flow_s ? tr("meter offline", "meter offline")
                                           : tr("Initialiseren...", "Initializing...");
    }
}

/* Solar: the SUM of every source that reports (decision 2026-11-23: all
 * reported production adds up, as several systems each have their own
 * meter): an inverter read by a marketplace app (solar_app.c), the
 * HomeWizard kWh meters (both summed already), the HA production sensor and
 * a solar meter (S0 pulse sensor) on the Toon's own meter adapter. The Zon
 * statistics use the same sum (solar_rrd.c). Two sources measuring the same
 * panels count twice: the user sets up one of them. */
int solar_counts(int src) { return src < 0 || src >= SOLAR_SRC_N || !(settings.solar_off & (1 << src)); }
static int kwh_counts(void) {
    return (settings.hw_kwh_host[0] && solar_counts(SOLAR_SRC_KWH1)) || (settings.hw_kwh2_host[0] && solar_counts(SOLAR_SRC_KWH2));
}
static int app_counts(void) {
    for (int slot = 1; slot <= SOLAR_APP_SLOTS; slot++)
        if (solar_app_slot_active(slot) && solar_counts(SOLAR_SRC_APP1 + slot - 1)) return 1;
    return 0;
}
int   energy_have_solar(void) {
    return app_counts() ||
           (kwh_counts() && hw_state.connected_kwh) ||
           (settings.enable_ha && ha_state.have_solar && solar_counts(SOLAR_SRC_HA)) ||
           (meteradapter_have_solar() && solar_counts(SOLAR_SRC_ADAPTER));
}
int   energy_solar_set(void) {
    return energy_have_solar() || kwh_counts() ||
           (settings.enable_ha && settings.ha_solar_entity[0] && solar_counts(SOLAR_SRC_HA));
}
float energy_solar_w(void) {
    float w = 0.0f;
    for (int slot = 1; slot <= SOLAR_APP_SLOTS; slot++)
        if (solar_app_slot_active(slot) && solar_counts(SOLAR_SRC_APP1 + slot - 1)) w += solar_app_slot_power_w(slot);
    if (hw_state.connected_kwh) {
        if (settings.hw_kwh_host[0] && solar_counts(SOLAR_SRC_KWH1)) w += hw_state.kwh1_power_w;
        if (settings.hw_kwh2_host[0] && solar_counts(SOLAR_SRC_KWH2)) w += hw_state.kwh2_power_w;
    }
    if (settings.enable_ha && ha_state.have_solar && ha_state.solar_w > 0 && solar_counts(SOLAR_SRC_HA)) w += ha_state.solar_w;
    if (meteradapter_have_solar() && meter_state.solar_w > 0 && solar_counts(SOLAR_SRC_ADAPTER)) w += meter_state.solar_w;
    return w;
}
