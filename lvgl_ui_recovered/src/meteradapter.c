/*
 * meteradapter.c — official energy source: the Toon's built-in smart-meter.
 * The meter is a Z-Wave HAE_METER node read by happ_pwrusage. The power comes
 * from its GetCurrentUsage over HTTP: the value the stock tile shows. The
 * ElectricityFlowMeter notifies on BoxTalk only say that there is something
 * new (meteradapter_on_notify): every channel of the adapter sends its own
 * (normal, low, the two for delivering back) and so does every smart plug, so
 * one of them is not what the house uses. The watchdog thread asks, and
 * it clears `connected` if no value comes for MET_STALE_S (meter unplugged /
 * not included in the Z-Wave network). With FreeToon's own Z-Wave driver
 * (always on ReToon) meteradapter_own.c feeds meter_state instead.
 */
#include "meteradapter.h"
#include "hist.h"
#include "settings.h"
#include "energy_loggers.h"   /* the source of each value */
#include "canonical_state.h"
#include "http.h"
#include "ma_admin.h"
#include "i18n.h"
#include "zwave.h"
#include <math.h>
#include <pthread.h>
#include <unistd.h>
#include <time.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define MET_STALE_S       60    /* no flow notify for this long → meter offline */
#define NILM_THRESHOLD_W  18.0f /* min |delta| W to trigger a NILM event */
#define NILM_DEBOUNCE_S   3     /* squelch repeated events within N seconds */

typedef struct { const char *name; float lo; float hi; } nilm_sig_t;
static const nilm_sig_t nilm_sigs[] = {
    /* no built-in signatures — every step goes to unknowns for user labelling */
};

meter_state_t    meter_state   = { .reading_elec_normal_wh = -1, .reading_elec_low_wh = -1,
                                   .reading_prod_normal_wh = -1, .reading_prod_low_wh = -1,
                                   .reading_gas_l = -1,
                                   .gas_today_m3 = -1.0f,
                                   .elec_today_kwh = -1.0f,
                                   .ds_water_day_l = -1, .ds_water_reading_l = -1 };

void meteradapter_on_flow(float watts) {
    static float  prev_w       = -1.0f;
    static time_t last_nilm_ts = 0;

    if (prev_w >= 0.0f) {
        float delta  = watts - prev_w;
        float adelta = delta < 0.0f ? -delta : delta;
        time_t now   = time(NULL);
        if (adelta >= NILM_THRESHOLD_W && (now - last_nilm_ts) > NILM_DEBOUNCE_S) {
            const char *dev = NULL;

            /* 1. Check built-in signatures. The table is empty on purpose (see nilm_sigs), so
             * the loop never runs and GCC warns that "i < 0" is always false: not a bug. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wtype-limits"
            for (size_t i = 0; i < sizeof nilm_sigs / sizeof nilm_sigs[0]; i++) {
                if (adelta >= nilm_sigs[i].lo && adelta <= nilm_sigs[i].hi) {
                    dev = nilm_sigs[i].name;
                    break;
                }
            }
#pragma GCC diagnostic pop

            /* 2. Check custom signatures from settings */
            if (!dev) {
                for (int i = 0; i < settings.nilm_sig_count && i < NILM_CUSTOM_MAX; i++) {
                    if (adelta >= settings.nilm_sig_lo[i] && adelta <= settings.nilm_sig_hi[i]) {
                        dev = settings.nilm_sig_name[i];
                        break;
                    }
                }
            }

            char fallback[24];
            if (!dev) {
                snprintf(fallback, sizeof fallback, "~%.0f W", adelta);
                dev = fallback;
            }

            meter_state.nilm_direction = (delta > 0.0f) ? +1 : -1;
            snprintf(meter_state.nilm_device, sizeof meter_state.nilm_device,
                     "%s %s", dev, delta > 0.0f ? tr("AAN", "ON") : tr("UIT", "OFF"));
            meter_state.nilm_event_ts = now;
            last_nilm_ts = now;
        }
    }
    prev_w = watts;
    meter_state.power_w      = watts;
    meter_state.last_flow_s  = (long)time(NULL);
    if (!meter_state.connected) {
        fprintf(stderr, "[meteradapter] connected! live power = %.1f W\n", (double)watts);
    }
    meter_state.connected    = 1;
    canonical_state_notify(CSTATE_EVT_ENERGY);
}

/* A notify with a flow or a meter reading, from any device on the bus. The
 * watchdog thread asks happ_pwrusage within a second or two. Only while that
 * does not answer at all is the notify's own value better than nothing. */
static volatile int g_poke, g_silent;
static long g_asked_at;             /* watchdog thread */
void meteradapter_on_notify(float watts) {
    g_poke = 1;
    if (g_silent && !isnan(watts) && ENERGY_SOURCE_OF(ENERGY_VAL_POWER) == ENERGY_SRC_ADAPTER) meteradapter_on_flow(watts);
}

/* Probe happ_pwrusage on 127.0.0.1:10080 for live meter wattage and diagnostics.
 * Supports both smart meters (instantaneous 'value') and analog pulse meters
 * (where 'value' is often null, but 'avgValue' holds the calculated wattage).
 * Also subtracts powerProduction if solar power is being generated. */
static void probe_happ_pwrusage(void) {
    char buf[512] = {0};
    static int log_budget = 5;
    static int last_status = -1; /* 1 = got usage, 0 = null, -2 = fetch error */

    /* FreeToon's own Z-Wave driver (always on ReToon): meteradapter_own.c
     * feeds meter_state; there is no happ_pwrusage to ask (#121) */
    if (zwave_own_driver()) return;
    if (http_fetch_to("http://127.0.0.1:10080/happ_pwrusage?action=GetCurrentUsage", buf, sizeof(buf), 2) == 0) {
        g_silent = 0;
        float usage_w = 0.0f;
        int got_usage = 0;
        int is_avg = 0;
        const char * p_pu = strstr(buf, "\"powerUsage\"");
        if (p_pu) {
            const char * p_val = strstr(p_pu, "\"value\"");
            if (p_val) {
                p_val += 7;
                while (*p_val == ' ' || *p_val == ':' || *p_val == '\t') p_val++;
                if (*p_val != 'n' && *p_val != 'N') {
                    if (sscanf(p_val, "%f", &usage_w) == 1) {
                        got_usage = 1;
                    }
                }
            }
            if (!got_usage) {
                /* Analog pulse meter fallback: between pulses 'value' is null,
                 * but 'avgValue' carries the calculated average wattage */
                const char * p_avg = strstr(p_pu, "\"avgValue\"");
                if (p_avg) {
                    p_avg += 10;
                    while (*p_avg == ' ' || *p_avg == ':' || *p_avg == '\t') p_avg++;
                    if (*p_avg != 'n' && *p_avg != 'N') {
                        if (sscanf(p_avg, "%f", &usage_w) == 1) {
                            got_usage = 1;
                            is_avg = 1;
                        }
                    }
                }
            }
        }

        /* Check solar production to calculate net flow */
        float prod_w = 0.0f;
        const char * p_pp = strstr(buf, "\"powerProduction\"");
        if (p_pp) {
            const char * p_pval = strstr(p_pp, "\"value\"");
            if (p_pval) {
                p_pval += 7;
                while (*p_pval == ' ' || *p_pval == ':' || *p_pval == '\t') p_pval++;
                if (*p_pval != 'n' && *p_pval != 'N') {
                    float v = 0.0f;
                    if (sscanf(p_pval, "%f", &v) == 1) prod_w = v;
                }
            }
        }

        /* Check gas usage (supports both smart meters and analog pulse meters) */
        const char * p_gu = strstr(buf, "\"gasUsage\"");
        if (p_gu) {
            float g_val = 0.0f;
            int got_g = 0;
            const char * p_val = strstr(p_gu, "\"value\"");
            if (p_val) {
                p_val += 7;
                while (*p_val == ' ' || *p_val == ':' || *p_val == '\t') p_val++;
                if (*p_val != 'n' && *p_val != 'N') {
                    if (sscanf(p_val, "%f", &g_val) == 1) got_g = 1;
                }
            }
            if (!got_g) {
                const char * p_avg = strstr(p_gu, "\"avgValue\"");
                if (p_avg) {
                    p_avg += 10;
                    while (*p_avg == ' ' || *p_avg == ':' || *p_avg == '\t') p_avg++;
                    if (*p_avg != 'n' && *p_avg != 'N') {
                        if (sscanf(p_avg, "%f", &g_val) == 1) got_g = 1;
                    }
                }
            }
            if (got_g && g_val >= 0.0f) {
                meter_state.gas_now_m3h = g_val / 1000.0f; /* L/h to m³/h */
            }
        }

        if (got_usage) {
            float net_w = usage_w - prod_w;
            if (log_budget > 0 || last_status != 1) {
                if (log_budget > 0) log_budget--;
                fprintf(stderr, "[meteradapter] GetCurrentUsage: live power = %.1f W%s\n",
                        (double)net_w, is_avg ? " (analog pulse avgValue)" : "");
            }
            last_status = 1;
            /* fetched for the gas only, with the power from another source: leave the power alone */
            if (ENERGY_SOURCE_OF(ENERGY_VAL_POWER) == ENERGY_SRC_ADAPTER) meteradapter_on_flow(net_w);
        } else {
            if (log_budget > 0 || last_status != 0) {
                if (log_budget > 0) log_budget--;
                fprintf(stderr, "[meteradapter] GetCurrentUsage: powerUsage value/avgValue are null (waiting for pulses)\n");
            }
            last_status = 0;
        }
    } else {
        g_silent = 1;
        if (log_budget > 0 || last_status != -2) {
            if (log_budget > 0) log_budget--;
            fprintf(stderr, "[meteradapter] GetCurrentUsage: HTTP fetch to 127.0.0.1:10080 failed\n");
        }
        last_status = -2;
    }
}

/* "<obj>": {"value":N, "avgValue":M} — value, or avgValue between pulses
 * (analog meters report null there). Returns 1 when a number was found. */
static int usage_val(const char * buf, const char * obj, float * out) {
    char key[40]; snprintf(key, sizeof key, "\"%s\"", obj);
    const char * o = strstr(buf, key);
    if (!o) return 0;
    const char * close = strchr(o, '}');
    static const char * const fields[] = { "\"value\"", "\"avgValue\"" };
    for (int i = 0; i < 2; i++) {
        const char * p = strstr(o, fields[i]);
        if (!p || (close && p > close)) continue;
        p += strlen(fields[i]);
        while (*p == ' ' || *p == ':' || *p == '\t') p++;
        if (*p == 'n' || *p == 'N') continue;
        if (sscanf(p, "%f", out) == 1) return 1;
    }
    return 0;
}

/* Solar meter on the adapter: happ_pwrusage powerProduction (W). Only polled
 * while an adapter reports a "solar" usage, so P1-only setups (where
 * powerProduction is the export) don't show it as solar. */
static void poll_solar(void) {
    /* The powerUsage dataset's valueSolar (what the stock "Zon nu" tile
     * shows) wins; this HTTP field is only the fallback without it. */
    if (meter_state.ds_solar_at && (long)time(NULL) - meter_state.ds_solar_at < 60) return;
    if (zwave_own_driver()) return;     /* no happ_pwrusage with the own driver (#121) */
    char buf[512];
    if (http_fetch_to("http://127.0.0.1:10080/happ_pwrusage?action=GetCurrentUsage", buf, sizeof buf, 2) != 0) return;
    float w;
    if (usage_val(buf, "powerProduction", &w) && w >= 0) {
        if (!meter_state.solar_at) fprintf(stderr, "[meteradapter] solar meter: %.0f W\n", (double)w);
        meter_state.solar_w  = w;
        meter_state.solar_at = (long)time(NULL);
    }
}

int meteradapter_have_solar(void) {
    return !settings.client_mode && meter_state.solar_at &&
           (long)time(NULL) - meter_state.solar_at < 60 &&
           (ma_has_usage("solar") || meter_state.ds_solar);
}

/* "Verbruik nu" as the stock tile shows it. With a solar meter that is the
 * house's use (powerUsage dataset "value"), not the grid draw, which drops
 * while the panels produce (user report: the energy tile went down with
 * production). Without a solar meter both are the same: the grid draw. */
float meteradapter_power_w(void) {
    if (meteradapter_have_solar() && meter_state.house_at &&
        (long)time(NULL) - meter_state.house_at < 60)
        return meter_state.house_w;
    return meter_state.power_w;
}

void meteradapter_forget(void) {
    meter_state.connected   = 0;
    meter_state.last_flow_s = 0;
    meter_state.power_w     = 0;
}

/* 1 = a notify came in, the power is taken from this adapter, and the last question was not just now */
static int poke_due(long now) {
    if (!g_poke || settings.client_mode || ENERGY_SOURCE_OF(ENERGY_VAL_POWER) != ENERGY_SRC_ADAPTER) return 0;
    if (now >= g_asked_at && now - g_asked_at < 2) return 0;
    g_poke = 0;
    g_asked_at = now;
    return 1;
}

static void *watchdog_thread(void *arg) {
    (void)arg;
    int rrd_tick = 11; /* trigger RRD gas query on first loop after 5s */
    for (;;) {
        /* a round every 5 s; in between, a notify asks for the power, at most every 2 s */
        for (int s = 0; s < 5; s++) {
            sleep(1);
            if (poke_due((long)time(NULL))) probe_happ_pwrusage();
        }
        time_t now = time(NULL);

        /* Solar meter on the adapter (any energy source: the S0 sensor can sit
         * next to a HomeWizard P1). Every 10 s. */
        static int solar_tick = 0;
        if (!settings.client_mode && (++solar_tick & 1) == 0 && ma_has_usage("solar"))
            poll_solar();

        /* On standalone/master with native meteradapter:
         * no value in the last 4 seconds (no notifies: an analog pulse meter
         * between pulses): ask happ_pwrusage. */
        int from_power = ENERGY_SOURCE_OF(ENERGY_VAL_POWER) == ENERGY_SRC_ADAPTER;
        int from_elec  = ENERGY_SOURCE_OF(ENERGY_VAL_ELEC)  == ENERGY_SRC_ADAPTER;
        int from_gas   = ENERGY_SOURCE_OF(ENERGY_VAL_GAS)   == ENERGY_SRC_ADAPTER;
        if (!settings.client_mode && (from_power || from_elec || from_gas)) {
            static int gas_tick = 0;       /* only the gas from the adapter: its rate every 30 s */
            if (from_power ? meter_state.last_flow_s == 0 || (now - meter_state.last_flow_s) >= 4
                           : from_gas && ++gas_tick % 6 == 0) {
                probe_happ_pwrusage();
                now = time(NULL);
            }

            /* Every ~60 s (12 rounds of 5 s): today's gas and electricity from the
             * hourly counters in the history */
            if (++rrd_tick >= 12) {
                rrd_tick = 0;
                struct tm ltm;
                localtime_r(&now, &ltm);
                ltm.tm_hour = 0; ltm.tm_min = 0; ltm.tm_sec = 0;
                time_t midnight = mktime(&ltm);
                /* today's use from the hourly counters (hist.h): dm3 -> m3, Wh -> kWh */
                double d, tot;
                if (hist_delta("gas_quantity", "5yrhours", (long)midnight, (long)now, &d, &tot,
                               HIST_LOCAL | HIST_QUICK) > 0) {
                    meter_state.gas_today_m3 = (float)(d / 1000.0);
                    meter_state.gas_m3 = (float)(tot / 1000.0);
                }

                /* electricity import today: normal + low tariff, else the single counter */
                float e_tot = 0.0f;
                int have_e = 0;
                if (hist_delta("elec_quantity_nt", "5yrhours", (long)midnight, (long)now, &d, NULL,
                               HIST_LOCAL | HIST_QUICK) > 0) { e_tot += (float)(d / 1000.0); have_e = 1; }
                if (hist_delta("elec_quantity_lt", "5yrhours", (long)midnight, (long)now, &d, NULL,
                               HIST_LOCAL | HIST_QUICK) > 0) { e_tot += (float)(d / 1000.0); have_e = 1; }
                if (!have_e &&
                    hist_delta("elec_quantity", "5yrhours", (long)midnight, (long)now, &d, NULL,
                               HIST_LOCAL | HIST_QUICK) > 0) { e_tot = (float)(d / 1000.0); have_e = 1; }
                if (have_e) meter_state.elec_today_kwh = e_tot;
            }
        }

        if (meter_state.last_flow_s == 0 ||
            now - meter_state.last_flow_s > MET_STALE_S) {
            if (meter_state.connected) {
                fprintf(stderr, "[meteradapter] watchdog: marked offline (no flow notify for %ld s)\n",
                        meter_state.last_flow_s ? (long)(now - meter_state.last_flow_s) : -1L);
            }
            meter_state.connected = 0;
        }
    }
    return NULL;
}

int meteradapter_start(void) {
    meter_state.gas_today_m3 = -1.0f;
    meter_state.elec_today_kwh = -1.0f;
    pthread_t t;
    if (pthread_create(&t, NULL, watchdog_thread, NULL) != 0) return -1;
    pthread_detach(t);
    meteradapter_own_start();   /* only with FreeToon's own Z-Wave driver */
    return 0;
}
