/*
 * meteradapter_own.c: the Eneco meter adapter's values from FreeToon's own
 * Z-Wave driver (freetoon_zwave --api, its /meters), for when that driver
 * replaces hdrv_zwave and happ_pwrusage no longer gets anything (backlog
 * #121). Every 10 s the readings go into meter_state, the same place
 * happ_pwrusage's datasets fill (boxtalk.c), so energy.h and every energy
 * screen work unchanged.
 *
 * The adapter's endpoints (Meter Table Monitor; captured on .18, matching
 * its hcb_rrd counters): 1 = gas (m3, m3/h), 4 = electricity normal tariff,
 * 6 = low tariff (kWh, W), 5 / 7 = export for those two tariffs.
 *
 * The same poll fills the Meetadapters screen's status (ma_own_set_info):
 * the node the driver marks as the meter adapter (type HAE_METER_v2 in
 * zwave.h), connected while its readings are fresh, and what it measures.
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

#define OWN_METERS_URL "http://127.0.0.1:10082/meters"
#define READING_MAX_AGE_S 600     /* older values are not used */

typedef struct { int node, ep; char type[12], rate[8], unit[8]; double value; long age_s; } own_reading_t;

/* {"readings":[{"node":4,"ep":4,"type":"electric","rate":"import","unit":"kWh","value":1.0,"age_s":3}, ...]} */
int meteradapter_own_parse(const char * json, own_reading_t * out, int max) {
    const char * p = json ? strstr(json, "\"readings\":[") : NULL;
    if (!p) return -1;
    int n = 0;
    while (n < max && (p = strchr(p, '{')) != NULL) {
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
        n++;
        p = end + 1;
    }
    return n;
}

/* The readings of the meter adapter into meter_state. Returns 1 when it
 * delivered anything. Exposed for the host test. */
int meteradapter_own_apply(const own_reading_t * r, int n) {
    double kwh[8], w[8], gas_m3 = NAN, gas_m3h = NAN;
    for (int i = 0; i < 8; i++) { kwh[i] = NAN; w[i] = NAN; }
    /* the meter adapter: the node with gas on endpoint 1 or a counter on
     * endpoint 2 / 4 / 6 (a plug with channels must not count) */
    int node = 0;
    for (int i = 0; i < n && !node; i++)
        if ((r[i].ep == 1 && !strcmp(r[i].type, "gas")) ||
            ((r[i].ep == 2 || r[i].ep == 4 || r[i].ep == 6) && !strcmp(r[i].unit, "kWh")))
            node = r[i].node;
    for (int i = 0; i < n; i++) {
        if (r[i].node != node || r[i].age_s > READING_MAX_AGE_S || r[i].ep < 1 || r[i].ep > 7) continue;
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
     * meter endpoints give nothing (capture .24 2026-12-09; values not yet
     * seen non-zero) */
    if (isnan(kwh[4]) && isnan(kwh[6]) && !isnan(kwh[2])) { kwh[4] = kwh[2]; if (isnan(w[4])) w[4] = w[2]; }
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
    return any;
}

/* The Meetadapters screen's status from the driver's node list and the
 * readings. Exposed for the host test. */
void meteradapter_own_info(const zwave_node_t * nodes, int nn, const own_reading_t * r, int n, ma_info_t * out) {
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
        if (elec && d->n_usage < MA_MAX_USAGE) {
            ma_usage_t * u = &d->usage[d->n_usage++];
            snprintf(u->type, sizeof u->type, "elec");
            u->measure = -1; u->status = fresh; u->meter_type = u->divider_type = -1; u->divider = -1;
        }
        if (gas && d->n_usage < MA_MAX_USAGE) {
            ma_usage_t * u = &d->usage[d->n_usage++];
            snprintf(u->type, sizeof u->type, "gas");
            u->measure = -1; u->status = fresh; u->meter_type = u->divider_type = -1; u->divider = -1;
        }
    }
}

static void * own_thread(void * arg) {
    (void)arg;
    static char body[16384];
    static own_reading_t rd[64];
    static zwave_node_t nodes[ZWAVE_NODE_MAX];
    static ma_info_t info;
    int logged = 0;
    for (;;) {
        int n = -1;
        if (http_fetch_to(OWN_METERS_URL, body, sizeof body, 3) == 0) {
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
            meteradapter_own_info(nodes, nn, rd, n, &info);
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
