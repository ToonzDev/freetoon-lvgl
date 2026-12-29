/*
 * meteradapter_own.c: the Eneco meter adapter's values from FreeToon's own
 * Z-Wave driver (freetoon_zwave --api, its /meters and /ma_config), for when
 * that driver replaces hdrv_zwave and happ_pwrusage no longer gets anything
 * (backlog #121). Every 10 s the readings go into meter_state, the same
 * place happ_pwrusage's datasets fill (boxtalk.c), so energy.h and every
 * energy screen work unchanged.
 *
 * A driver that knows the adapter's model (v2 / v3 / v4, freetoon_zwave/
 * zwave_ma.h) labels each reading with its role (smart meter electricity
 * with its tariff, analog electricity, solar, gas, water, heat), from the
 * model's endpoint layout and the report's rate type (import / export);
 * those labels are used as they are. Without them (an older driver, or the
 * model not known) the layout seen on .18 is assumed: 1 = gas, 4 = normal
 * tariff, 6 = low tariff, 5 / 7 their export, 2 = analog electricity, and a
 * counter only counts when its direction fits the endpoint.
 *
 * The same poll fills the Meetadapters screen's status (ma_own_set_info):
 * the node the driver marks as the meter adapter (type HAE_METER_v2 in
 * zwave.h), connected while its readings are fresh, and what it measures
 * (from /ma_config's sensors when the model is known).
 */
#include "meteradapter.h"
#include "ma_admin.h"
#include "zwave.h"
#include "http.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define OWN_API "http://127.0.0.1:10082"
#define READING_MAX_AGE_S 600     /* older power / flow values are not used */

/* A counter (kWh, m3) is the meter's last known reading however old: the
 * adapter only reports one when it changes, so the counter that does not
 * run (the low tariff in the day, gas in summer) can be hours old. Dropping
 * it left "Stroom laag" at 0 in Meterstanden and the low tariff out of the
 * own store after a start in the day (.18 on ReToon, 2026-12-17). Power and
 * flow (W, m3/h) older than READING_MAX_AGE_S are not used: they are "now". */
static int reading_too_old(const own_reading_t * x) {
    if (!strcmp(x->unit, "kWh") || !strcmp(x->unit, "m3")) return 0;
    return x->age_s > READING_MAX_AGE_S;
}

/* {"readings":[{"node":4,"ep":4,"type":"electric","rate":"import","unit":"kWh","value":1.0,"age_s":3
 *   [,"role":"elec","tariff":"normal","raw":1.0]}, ...], "meter_node":4, "model":"v3"} */
int meteradapter_own_parse(const char * json, own_reading_t * out, int max) {
    const char * p = json ? strstr(json, "\"readings\":[") : NULL;
    if (!p) return -1;
    const char * arr_end = strchr(p, ']');
    int n = 0;
    while (n < max && (p = strchr(p, '{')) != NULL && (!arr_end || p < arr_end)) {
        const char * end = strchr(p, '}');
        if (!end) break;
        own_reading_t * r = &out[n];
        memset(r, 0, sizeof *r);
        const char * v;
        if ((v = strstr(p, "\"node\":")) && v < end) r->node = atoi(v + 7);
        if ((v = strstr(p, "\"ep\":")) && v < end) r->ep = atoi(v + 5);
        if ((v = strstr(p, "\"value\":")) && v < end) r->value = atof(v + 8);
        if ((v = strstr(p, "\"age_s\":")) && v < end) r->age_s = atol(v + 8);
        if ((v = strstr(p, "\"type\":\"")) && v < end) sscanf(v + 8, "%11[^\"]", r->type);
        if ((v = strstr(p, "\"rate\":\"")) && v < end) sscanf(v + 8, "%7[^\"]", r->rate);
        if ((v = strstr(p, "\"unit\":\"")) && v < end) sscanf(v + 8, "%7[^\"]", r->unit);
        if ((v = strstr(p, "\"role\":\"")) && v < end) sscanf(v + 8, "%11[^\"]", r->role);
        if ((v = strstr(p, "\"tariff\":\"")) && v < end) sscanf(v + 10, "%7[^\"]", r->tariff);
        n++;
        p = end + 1;
    }
    return n;
}

/* A smart meter that counted something: one of its two import counters is above 0. The driver asks the smart meter's
 * endpoints at its start, also on an adapter with only a pulse meter; those then read 0.000 kWh and 0 W, and that
 * zero hid the pulse meter: "0 W", and nothing any more after READING_MAX_AGE_S (user on ReToon, 29 Dec 2026). */
static int smart_counts(double normal, double low) {
    return (!isnan(normal) && normal > 0) || (!isnan(low) && low > 0);
}

/* the old layout (no roles from the driver) */
/* ---- a pulse meter: the power from how fast its counter rises ----
 * A meter adapter's analog input (a pulse / LED sensor on a kWh meter, P2 or P3 = 1) reports its counter
 * but, as far as seen, no power: Eneco's happ_pwrusage works the power out from the pulses itself
 * ("analog pulse avgValue"). Without it a Toon on ReToon showed no live power for such a meter (user,
 * 24 Dec, v3 on a Toon 1), only the gas. So: the counter's rise over a window that holds at least three
 * pulses (the smallest rise seen is one pulse) and at least 30 s (the adapter reports every ~10 s), at
 * most 10 minutes; no pulse in 10 minutes gives 0 W. Only when the adapter gives no power of its own. */
#define PULSE_SAMPLES 80
#define PULSE_MIN_S   30
#define PULSE_MAX_S   600
static struct { long t; double kwh; } s_pulse[PULSE_SAMPLES];
static int s_pulse_n = 0, s_pulse_head = 0;           /* samples kept, the next slot */
static double s_pulse_step = 0;                       /* the smallest rise seen: one pulse (kWh) */
static long (*s_pulse_clock)(void) = NULL;            /* the host test's clock */
void meteradapter_own_set_clock(long (*fn)(void)) { s_pulse_clock = fn; s_pulse_n = 0; s_pulse_step = 0; }

/* The power (W) for the counter now, or NAN while there is too little history. */
static double pulse_power(double kwh) {
    long now = s_pulse_clock ? s_pulse_clock() : (long)time(NULL);
    int last = (s_pulse_head + PULSE_SAMPLES - 1) % PULSE_SAMPLES;
    if (s_pulse_n && (kwh < s_pulse[last].kwh - 1e-9 || now < s_pulse[last].t)) s_pulse_n = 0;   /* reset or a new meter */
    if (s_pulse_n) {
        double d = kwh - s_pulse[last].kwh;
        if (d > 1e-9 && (s_pulse_step <= 0 || d < s_pulse_step)) s_pulse_step = d;
    }
    if (!s_pulse_n || now > s_pulse[last].t) {
        s_pulse[s_pulse_head].t = now;
        s_pulse[s_pulse_head].kwh = kwh;
        s_pulse_head = (s_pulse_head + 1) % PULSE_SAMPLES;
        if (s_pulse_n < PULSE_SAMPLES) s_pulse_n++;
    }
    double step = s_pulse_step > 0 ? s_pulse_step : 0.001;   /* 1000 pulses per kWh until a rise is seen */
    for (int k = 1; k < s_pulse_n; k++) {                    /* from the newest back */
        int j = (s_pulse_head + PULSE_SAMPLES - 1 - k) % PULSE_SAMPLES;
        long dt = now - s_pulse[j].t;
        double rise = kwh - s_pulse[j].kwh;
        if ((dt >= PULSE_MIN_S && rise >= 3 * step - 1e-9) || dt >= PULSE_MAX_S)
            return rise * 3600000.0 / (double)dt;
    }
    int oldest = (s_pulse_head + PULSE_SAMPLES - s_pulse_n) % PULSE_SAMPLES;
    long dt = now - s_pulse[oldest].t;
    if (dt >= PULSE_MIN_S) return (kwh - s_pulse[oldest].kwh) * 3600000.0 / (double)dt;   /* the history so far */
    return NAN;
}

static int s_pulse_logged = 0;
static void pulse_flow_log(double p) {
    if (s_pulse_logged) return;
    s_pulse_logged = 1;
    fprintf(stderr, "[meteradapter] pulse meter: the power from its counter (%.0f W; the adapter gives no power)\n", p);
}

static void pulse_flow(double kwh) {
    double p = pulse_power(kwh);
    if (isnan(p)) return;
    pulse_flow_log(p);
    meteradapter_on_flow((float)p);
}

static int apply_legacy(const own_reading_t * r, int n) {
    double kwh[8], w[8], gas_m3 = NAN, gas_m3h = NAN;   /* kwh / w indexed by endpoint 1..7; NAN = none */
    for (int i = 0; i < 8; i++) { kwh[i] = NAN; w[i] = NAN; }
    /* the meter adapter: the node with gas on endpoint 1 or a counter on
     * endpoint 2 / 4 / 6 (a plug with channels must not count) */
    int node = 0;
    for (int i = 0; i < n && !node; i++)
        if ((r[i].ep == 1 && !strcmp(r[i].type, "gas")) ||
            ((r[i].ep == 2 || r[i].ep == 4 || r[i].ep == 6) && !strcmp(r[i].unit, "kWh")))
            node = r[i].node;
    for (int i = 0; i < n; i++) {
        if (r[i].node != node || reading_too_old(&r[i]) || r[i].ep < 1 || r[i].ep > 7) continue;
        if (!strcmp(r[i].type, "electric")) {
            /* the endpoint's direction must match the report's: on .18 2 / 4 / 6
             * report import and 5 / 7 export, but the adapter on .24 reports
             * export on 4 / 6 (capture 2026-12-09); such a value is not used
             * rather than shown as the wrong counter */
            int exp_ep = r[i].ep == 5 || r[i].ep == 7;
            if (r[i].ep == 3 || (exp_ep ? strcmp(r[i].rate, "export") : strcmp(r[i].rate, "import"))) continue;
            if (!strcmp(r[i].unit, "kWh")) kwh[r[i].ep] = r[i].value;
            else if (!strcmp(r[i].unit, "W")) w[r[i].ep] = r[i].value;
        } else if (!strcmp(r[i].type, "gas") && r[i].ep == 1) {
            if (!strcmp(r[i].unit, "m3")) gas_m3 = r[i].value;
            else if (!strcmp(r[i].unit, "m3/h")) gas_m3h = r[i].value;
        }
    }
    /* analog electricity (hdrv_p1's analogElec, configuration P2 = 1) is
     * read on endpoint 2, one counter: as the normal tariff when the smart
     * meter endpoints give nothing (capture .24 2026-12-09) */
    int pulse = 0;
    if (!isnan(kwh[2]) && ((isnan(kwh[4]) && isnan(kwh[6])) || (kwh[2] > 0 && !smart_counts(kwh[4], kwh[6])))) {
        kwh[4] = kwh[2]; w[4] = w[2];
        kwh[5] = kwh[6] = kwh[7] = w[5] = w[6] = w[7] = NAN;
        pulse = 1;
    }
    int any = 0;
    if (!isnan(kwh[4])) { meter_state.reading_elec_normal_wh = kwh[4] * 1000.0; any = 1; }
    if (!isnan(kwh[6])) { meter_state.reading_elec_low_wh    = kwh[6] * 1000.0; any = 1; }
    if (!isnan(kwh[5])) meter_state.reading_prod_normal_wh = kwh[5] * 1000.0;
    if (!isnan(kwh[7])) meter_state.reading_prod_low_wh    = kwh[7] * 1000.0;
    if (!isnan(gas_m3)) {
        meter_state.reading_gas_l = gas_m3 * 1000.0;
        meter_state.gas_m3 = (float)gas_m3;
        any = 1;
    }
    if (!isnan(gas_m3h)) meter_state.gas_now_m3h = (float)gas_m3h;
    /* live power: import minus export, over both tariffs (the adapter reports
     * power on the endpoint of the tariff that runs) */
    int have_w = 0;
    double net = 0;
    if (!isnan(w[4])) { net += w[4]; have_w = 1; }
    if (!isnan(w[6])) { net += w[6]; have_w = 1; }
    if (!isnan(w[5])) { net -= w[5]; have_w = 1; }
    if (!isnan(w[7])) { net -= w[7]; have_w = 1; }
    if (have_w) { meteradapter_on_flow((float)net); any = 1; }
    else if (pulse) pulse_flow(kwh[4]);                     /* a pulse meter without power: from its counter */
    return any;
}

/* The readings of the meter adapter into meter_state. Returns 1 when it
 * delivered anything. Exposed for the host test. */
int meteradapter_own_apply(const own_reading_t * r, int n) {
    int roles = 0;
    for (int i = 0; i < n; i++) if (r[i].role[0]) roles = 1;
    if (!roles) return apply_legacy(r, n);

    /* by the driver's labels: [import/export][normal/low] for the smart
     * meter, the analog input, solar, gas, water, heat */
    double kwh[2][2] = { { NAN, NAN }, { NAN, NAN } }, w[2][2] = { { NAN, NAN }, { NAN, NAN } };
    double a_kwh = NAN, a_w = NAN, s_w = NAN, gas_m3 = NAN, gas_m3h = NAN;
    double wat_m3 = NAN, wat_m3h = NAN, heat_kwh = NAN, heat_w = NAN;
    long wat_age = 0, heat_age = 0;
    for (int i = 0; i < n; i++) {
        const own_reading_t * x = &r[i];
        if (!x->role[0] || reading_too_old(x)) continue;
        int kwh_u = !strcmp(x->unit, "kWh"), w_u = !strcmp(x->unit, "W");
        int m3 = !strcmp(x->unit, "m3"), m3h = !strcmp(x->unit, "m3/h");
        int ex = !strcmp(x->rate, "export");
        if (!strcmp(x->role, "elec")) {
            int t = !strcmp(x->tariff, "low") ? 1 : 0;
            if (kwh_u) kwh[ex][t] = x->value;
            else if (w_u) w[ex][t] = x->value;
        } else if (!strcmp(x->role, "elec_analog")) {
            if (kwh_u) a_kwh = x->value; else if (w_u) a_w = x->value;
        } else if (!strcmp(x->role, "solar")) {
            if (w_u) s_w = x->value;
        } else if (!strcmp(x->role, "gas")) {
            if (m3) gas_m3 = x->value; else if (m3h) gas_m3h = x->value;
        } else if (!strcmp(x->role, "water")) {
            if (m3) { wat_m3 = x->value; wat_age = x->age_s; } else if (m3h) wat_m3h = x->value;
        } else if (!strcmp(x->role, "heat")) {
            if (kwh_u) { heat_kwh = x->value; heat_age = x->age_s; } else if (w_u) heat_w = x->value;
        }
    }
    /* an analog electricity meter: one counter, shown as the normal tariff
     * when there is no smart meter (or its counters are at 0: nothing
     * connected there, see smart_counts). Not while it is at 0 itself: an input that is on
     * with nothing connected (.18) reads 0.000, and when it is heard before the
     * smart meter that is not the meter's reading. */
    int pulse = 0;
    if (!smart_counts(kwh[0][0], kwh[0][1]) && !isnan(a_kwh) && a_kwh > 0) {
        kwh[0][0] = a_kwh;
        w[0][0] = a_w;
        kwh[0][1] = kwh[1][0] = kwh[1][1] = w[0][1] = w[1][0] = w[1][1] = NAN;
        pulse = 1;
    }
    long now = (long)time(NULL);
    int any = 0;
    if (!isnan(kwh[0][0])) { meter_state.reading_elec_normal_wh = kwh[0][0] * 1000.0; any = 1; }
    if (!isnan(kwh[0][1])) { meter_state.reading_elec_low_wh    = kwh[0][1] * 1000.0; any = 1; }
    if (!isnan(kwh[1][0])) meter_state.reading_prod_normal_wh = kwh[1][0] * 1000.0;
    if (!isnan(kwh[1][1])) meter_state.reading_prod_low_wh    = kwh[1][1] * 1000.0;
    if (!isnan(gas_m3)) {
        meter_state.reading_gas_l = gas_m3 * 1000.0;
        meter_state.gas_m3 = (float)gas_m3;
        any = 1;
    }
    if (!isnan(gas_m3h)) meter_state.gas_now_m3h = (float)gas_m3h;
    /* when the reading was taken (a counter can be old, see reading_too_old) */
    if (!isnan(wat_m3)) { meter_state.water_m3 = wat_m3; meter_state.water_at = now - wat_age; any = 1; }
    if (!isnan(wat_m3h)) meter_state.water_lpm = (float)(wat_m3h * 1000.0 / 60.0);
    if (!isnan(heat_kwh)) { meter_state.heat_kwh = heat_kwh; meter_state.heat_at = now - heat_age; any = 1; }
    if (!isnan(heat_w)) meter_state.heat_w = (float)heat_w;
    /* live power: import minus export over both tariffs */
    int have_w = 0;
    double net = 0;
    for (int t = 0; t < 2; t++) {
        if (!isnan(w[0][t])) { net += w[0][t]; have_w = 1; }
        if (!isnan(w[1][t])) { net -= w[1][t]; have_w = 1; }
    }
    if (have_w) { meteradapter_on_flow((float)net); any = 1; }
    else if (pulse) {                                       /* a pulse meter without power: from its counter */
        double p = pulse_power(kwh[0][0]);
        if (!isnan(p)) { pulse_flow_log(p); meteradapter_on_flow((float)p); net = p; have_w = 1; }
    }
    /* an analog solar meter (S0): "Zon nu", and the house's use = grid + solar
     * (as happ_pwrusage's powerUsage value / valueSolar) */
    if (!isnan(s_w)) {
        meter_state.solar_w = (float)s_w;
        meter_state.solar_at = now;
        if (have_w) { meter_state.house_w = (float)(net + s_w); meter_state.house_at = now; }
        any = 1;
    }
    return any;
}

/* ---- /ma_config ----------------------------------------------------------- */

/* a JSON array of strings: "key":["a","b"] */
static int str_array(const char * js, const char * key, char (*out)[16], int max) {
    char k[32];
    snprintf(k, sizeof k, "\"%s\":[", key);
    const char * p = strstr(js, k);
    if (!p) return 0;
    p += strlen(k);
    int n = 0;
    while (*p && *p != ']' && n < max) {
        if (*p == '"') {
            const char * e = strchr(p + 1, '"');
            if (!e) break;
            size_t l = (size_t)(e - p - 1);
            if (l < 16) { memcpy(out[n], p + 1, l); out[n][l] = 0; n++; }
            p = e + 1;
        } else p++;
    }
    return n;
}

static int num(const char * js, const char * key, double * out) {
    char k[32];
    snprintf(k, sizeof k, "\"%s\":", key);
    const char * p = strstr(js, k);
    if (!p) return 0;
    p += strlen(k);
    if (!strncmp(p, "null", 4)) return 0;
    *out = atof(p);
    return 1;
}

int meteradapter_own_parse_ma(const char * js, own_ma_t * out) {
    memset(out, 0, sizeof *out);
    out->ok = -1;
    out->in1_divider = -1;
    if (!js || !strstr(js, "\"model\":")) return -1;
    double v;
    if (num(js, "node", &v)) out->node = (int)v;
    if (num(js, "ok", &v)) out->ok = (int)v;
    const char * m = strstr(js, "\"model\":\"");
    if (m) sscanf(m + 9, "%3[^\"]", out->model);
    if (m && m[9] == '"') out->model[0] = 0;
    const char * e = strstr(js, "\"err\":\"");
    if (e) sscanf(e + 7, "%159[^\"]", out->err);
    if (e && e[7] == '"') out->err[0] = 0;
    out->nsens = str_array(js, "sensors", out->sens, 8);
    out->ncaps = str_array(js, "caps", out->caps, 12);
    if (num(js, "in1_divider", &v)) out->in1_divider = v;
    if (num(js, "gas_divider", &v)) out->gas_divider = v;
    if (num(js, "gas_divider_type", &v)) out->gas_divider_type = (int)v;
    return 0;
}

int meteradapter_own_ma(const char * query, own_ma_t * out, int timeout_s) {
    enum { BODY = 4096 };          /* own buffer: the poll thread and ma_admin.c's workers call this */
    char url[384];
    snprintf(url, sizeof url, OWN_API "/ma_config%s%s", query && *query ? "?" : "", query ? query : "");
    char * buf = malloc(BODY);
    if (!buf) return -1;
    int rc = http_fetch_to(url, buf, BODY, timeout_s);
    if (rc == 0) rc = meteradapter_own_parse_ma(buf, out);
    free(buf);
    return rc;
}

/* ---- the screen's status -------------------------------------------------- */

static void add_usage(ma_dev_t * d, const char * type, int measure, int fresh, double divider, int dtype) {
    for (int u = 0; u < d->n_usage; u++) if (!strcmp(d->usage[u].type, type)) return;
    if (d->n_usage >= MA_MAX_USAGE) return;
    ma_usage_t * u = &d->usage[d->n_usage++];
    memset(u, 0, sizeof *u);
    snprintf(u->type, sizeof u->type, "%s", type);
    u->measure = measure;
    u->status = fresh;
    u->meter_type = measure == 0 && strcmp(type, "solar") ? 0 : -1;
    u->divider_type = divider > 0 ? dtype : -1;
    u->divider = divider > 0 ? divider : -1;
}

/* The Meetadapters screen's status from the driver's node list, the
 * readings and (when the model is known) its /ma_config. Exposed for the
 * host test; ma may be NULL. */
void meteradapter_own_info(const zwave_node_t * nodes, int nn, const own_reading_t * r, int n,
                           const own_ma_t * ma, ma_info_t * out) {
    memset(out, 0, sizeof *out);
    for (int i = 0; i < nn && out->n < MA_MAX_DEV; i++) {
        if (!strstr(nodes[i].type, "HAE_METER")) continue;
        ma_dev_t * d = &out->dev[out->n++];
        snprintf(d->uuid, sizeof d->uuid, "%s", nodes[i].uuid);
        if (strncmp(nodes[i].name, "Z-Wave Node", 11) != 0)      /* the driver's default name: none */
            snprintf(d->ident, sizeof d->ident, "%.47s", nodes[i].name);
        int fresh = 0, elec = 0, gas = 0;
        for (int k = 0; k < n; k++) {
            if (r[k].node != nodes[i].node_id) continue;
            if (r[k].age_s <= READING_MAX_AGE_S) fresh = 1;
            if (!strcmp(r[k].type, "electric") && !strcmp(r[k].unit, "kWh") && (r[k].ep == 2 || r[k].ep == 4 || r[k].ep == 6)) elec = 1;
            if (!strcmp(r[k].type, "gas") && r[k].ep == 1) gas = 1;
        }
        d->dev_status = fresh ? 2 : 1;          /* 2 connected, 1 not (no readings) */
        if (ma && ma->node == nodes[i].node_id && ma->model[0]) {
            snprintf(d->model, sizeof d->model, "%s", ma->model);
            /* what the adapter is set to read (stock usage types and measure
             * types: 0 analog, 1 smart meter, 2 laser) */
            for (int s = 0; s < ma->nsens; s++) {
                const char * x = ma->sens[s];
                int measure = !strncmp(x, "p1", 2) ? 1 : !strncmp(x, "laser", 5) ? 2 : 0;
                const char * type = strstr(x, "Elec") ? "elec" : strstr(x, "Gas") ? "gas" : strstr(x, "Heat") ? "heat" :
                                    strstr(x, "Solar") ? "solar" : strstr(x, "Water") ? "water" : NULL;
                if (!type) continue;
                double div = -1;
                int dtype = 0;
                if (measure == 0 && (!strcmp(type, "elec") || !strcmp(type, "solar"))) div = ma->in1_divider;
                if (measure == 0 && !strcmp(type, "gas")) { div = ma->gas_divider; dtype = ma->gas_divider_type; }
                add_usage(d, type, measure, fresh, div, dtype);
            }
            continue;
        }
        if (elec) add_usage(d, "elec", -1, fresh, -1, 0);
        if (gas)  add_usage(d, "gas", -1, fresh, -1, 0);
    }
}

static void * own_thread(void * arg) {
    (void)arg;
    /* static: one poll thread, and these are too big for a thread stack */
    static char body[16384];
    static own_reading_t rd[64];
    static zwave_node_t nodes[ZWAVE_NODE_MAX];
    static ma_info_t info;
    static own_ma_t ma;
    int logged = 0;
    for (;;) {
        int n = -1;
        if (http_fetch_to(OWN_API "/meters", body, sizeof body, 3) == 0) {
            n = meteradapter_own_parse(body, rd, 64);
            if (n > 0 && meteradapter_own_apply(rd, n) && !logged) {
                fprintf(stderr, "[meteradapter] values from FreeToon's own Z-Wave driver (%d readings)\n", n);
                logged = 1;
            }
        }
        /* the screen's status; while the driver does not answer it stays
         * as it was (seq 0 at first: "waiting for the driver") */
        int nn = n >= 0 ? zwave_read_status(nodes, ZWAVE_NODE_MAX) : -1;
        if (nn >= 0) {
            int have_ma = meteradapter_own_ma(NULL, &ma, 5) == 0;
            meteradapter_own_info(nodes, nn, rd, n, have_ma ? &ma : NULL, &info);
            ma_own_set_info(&info);
        }
        sleep(10);
    }
    return NULL;
}

int meteradapter_own_start(void) {
    if (!zwave_own_driver()) return 0;
    pthread_t t;
    if (pthread_create(&t, NULL, own_thread, NULL) != 0) return -1;
    pthread_detach(t);
    return 1;
}
