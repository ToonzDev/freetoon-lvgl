/*
 * zwave_ma.c: the Eneco meter adapter's model, configuration and readings
 * (see zwave_ma.h for the map).
 */
#include "zwave_ma.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const zw_ma_params_t P_V2  = { 0, 1, 2, 3, -1, -1 };
static const zw_ma_params_t P_V34 = { 1, 2, 3, 4, 5, 6 };

int zw_ma_model_of(int mfr, int type, int id) {
    if ((mfr == 0x0122 || mfr == 0x0128) && type == 0 && id == 0) return ZW_MA_V2;
    if (mfr == 0x0130 && type == 0x0002 && id == 0x0000) return ZW_MA_V3;
    if (mfr == 0x0130 && type == 0x0002 && id == 0x0001) return ZW_MA_V4;
    return ZW_MA_UNKNOWN;
}

int zw_ma_model(const zw_node_t *nd) {
    return nd ? zw_ma_model_of(nd->mfr_id, nd->prod_type, nd->prod_id) : ZW_MA_UNKNOWN;
}

const char *zw_ma_model_name(int model) {
    return model == ZW_MA_V2 ? "v2" : model == ZW_MA_V3 ? "v3" : model == ZW_MA_V4 ? "v4" : "";
}

const zw_ma_params_t *zw_ma_params(int model) {
    return model == ZW_MA_V2 ? &P_V2 : (model == ZW_MA_V3 || model == ZW_MA_V4) ? &P_V34 : NULL;
}

const char *zw_ma_role_name(int role) {
    static const char *const R[] = { "", "elec", "elec_analog", "solar", "gas", "water", "heat" };
    return role >= 0 && role <= ZW_ROLE_HEAT ? R[role] : "";
}

/* a parameter's current value, -1 when not read */
static long cfg_val(const zw_node_t *nd, int param) {
    if (param < 0 || param >= ZW_NPARAM || !nd->cfg[param].valid) return -1;
    return (long)nd->cfg[param].value;
}

/* ---- reading the adapter ------------------------------------------------ */

int zw_ma_identify(zw_serial_t *ser, zw_controller_t *ctrl, uint8_t node_id) {
    if (node_id < 1 || node_id > ZW_MAX_NODES) return ZW_MA_UNKNOWN;
    zw_node_t *nd = &ctrl->nodes[node_id];
    if (nd->mfr_id < 0) {
        const uint8_t get[2] = { CC_MANUFACTURER_SPEC, 0x04 };
        if (zw_send_cmd(ser, ctrl, node_id, 0, 1, get, sizeof get) == 0) {
            long until = zw_now_ms() + 2000;
            while (nd->mfr_id < 0 && zw_now_ms() < until)
                if (zw_serial_poll(ser, 50) < 0) break;
        }
    }
    int model = zw_ma_model(nd);
    const zw_ma_params_t *pm = zw_ma_params(model);
    if (pm) {
        const int want[6] = { pm->in2_mode, pm->in2_div, pm->in1_mode, pm->in1_div, pm->digital, pm->laser_div };
        int got = 0;
        for (int i = 0; i < 6; i++) {
            if (want[i] < 0) continue;
            if (zw_config_get(ser, ctrl, node_id, want[i], 1500) == 0) got++;
            else if (!got) break;            /* it does not answer at all: do not wait for each */
        }
    }
    if (nd->mfr_id >= 0)
        fprintf(stderr, "[zw] meter adapter node %u: manufacturer 0x%04x type 0x%04x id 0x%04x = %s\n",
                node_id, nd->mfr_id, nd->prod_type, nd->prod_id, model ? zw_ma_model_name(model) : "unknown model");
    else
        fprintf(stderr, "[zw] meter adapter node %u: no Manufacturer Specific Report, model not known\n", node_id);
    return model;
}

/* ---- capabilities and the current sensors ------------------------------- */

int zw_ma_caps(const zw_node_t *nd, const char **out, int max) {
    int model = zw_ma_model(nd), n = 0;
    if (!model) return 0;
#define ADD(s) do { if (n < max) out[n++] = (s); } while (0)
    ADD("p1Elec"); ADD("analogElec");
    /* laser: the digital port parameter (5) must be there */
    if (model != ZW_MA_V2 && nd->cfg[5].valid) ADD("laserElec");
    ADD("p1Gas"); ADD("analogGas"); ADD("analogHeat"); ADD("analogSolar");
    if (model == ZW_MA_V4) ADD("analogWater");   /* a v3 (fw 0.25) does not store mode 3 */
#undef ADD
    return n;
}

static int in_list(const char *csv, const char *name) {
    size_t l = strlen(name);
    for (const char *p = csv; p && *p; ) {
        if (!strncmp(p, name, l) && (p[l] == ',' || p[l] == 0)) return 1;
        p = strchr(p, ',');
        if (p) p++;
    }
    return 0;
}

static void add_name(char *out, size_t n, const char *name) {
    size_t o = strlen(out);
    if (o + strlen(name) + 2 < n) snprintf(out + o, n - o, "%s%s", o ? "," : "", name);
}

/* the highest import counter (kWh) of a role; 0 when it counts nothing or was never read */
static double counter_of(const zw_node_t *nd, int role) {
    double v = 0;
    for (int i = 0; i < nd->nrd; i++)
        if (nd->rd[i].role == role && nd->rd[i].scale == 0 && nd->rd[i].rate != 2 && nd->rd[i].value > v) v = nd->rd[i].value;
    return v;
}

void zw_ma_sensors(const zw_controller_t *ctrl, const zw_node_t *nd, char *out, size_t n) {
    if (!n) return;
    out[0] = 0;
    if (ctrl->ma_sensors[0]) { snprintf(out, n, "%s", ctrl->ma_sensors); return; }
    const zw_ma_params_t *pm = zw_ma_params(zw_ma_model(nd));
    if (!pm) return;
    long in1 = cfg_val(nd, pm->in1_mode), in2 = cfg_val(nd, pm->in2_mode), dig = cfg_val(nd, pm->digital);
    int p1e = 0, gas = 0;
    for (int i = 0; i < nd->nrd; i++) {
        if (nd->rd[i].role == ZW_ROLE_ELEC) p1e = 1;
        if (nd->rd[i].role == ZW_ROLE_GAS) gas = 1;
    }
    /* one electricity meter only. Input 1 in mode 1 may be left over too, with nothing connected (.18:
     * P3 = 1 next to a smart meter, endpoint 2 at 0.000 kWh; both were reported, and FreeToon showed
     * "Analoog"): it counts as the meter only when the smart meter's counters say nothing, or next to a
     * laser when it has counted something itself. */
    int an = in1 == 1 && (dig == 2 ? counter_of(nd, ZW_ROLE_ELEC_ANALOG) > 0 : counter_of(nd, ZW_ROLE_ELEC) <= 0);
    if (an) add_name(out, n, "analogElec");
    else if (dig == 2) add_name(out, n, "laserElec");
    else if (p1e) add_name(out, n, "p1Elec");
    /* gas readings win over input 2 in mode 1: that mode (P0 on a v2, P1 on
     * a v3/v4) may be left over from hdrv_p1 (it never turns it off), so
     * when gas readings arrive they count as the smart meter's; analogGas
     * only without them (or from ma_sensors, above) */
    if (gas) add_name(out, n, "p1Gas");
    else if (in2 == 1) add_name(out, n, "analogGas");
    if (in2 == 2) add_name(out, n, "analogHeat");
    if (in1 == 2) add_name(out, n, "analogSolar");
    if (in2 == 3) add_name(out, n, "analogWater");
}

/* ---- writing ------------------------------------------------------------ */

/* may_stay: a value that does no harm when the adapter keeps it instead (0 = none, see zw_ma_set_sensors) */
typedef struct { int param, size; long value; long may_stay; } wr_t;

static int fits(int size, long v) {
    return v >= 0 && (size == 1 ? v <= 0xFF : size == 2 ? v <= 0xFFFF : v <= 0x7FFFFFFFL);
}

/* the size to write a parameter with: v2 as hdrv_p1 (modes 1, dividers 2
 * bytes); v3 / v4 the size the adapter reported (modes 1 when not read);
 * 0 = not known (a divider not read back) */
static int param_size(const zw_node_t *nd, int model, int param, int is_div) {
    if (model == ZW_MA_V2) return is_div ? 2 : 1;
    if (param >= 0 && param < ZW_NPARAM && nd->cfg[param].valid) return nd->cfg[param].size;
    return is_div ? 0 : 1;
}

static void wait_ms(zw_serial_t *ser, long ms) {
    long until = zw_now_ms() + ms;
    while (zw_now_ms() < until)
        if (zw_serial_poll(ser, 50) < 0) break;
}

/* A v3 needs time to take a setting: on .18 (28 Dec) parameter 3 read back its old value within a second
 * of the Set, and had the new one at the next look. So: read back at once, then after 1, 2 and 3 more
 * seconds, the last time after a new Set. FreeToon waits 45 s for the answer. */
#define CHECK_TRIES 4
int zw_ma_retry_ms = 1000;       /* the bench waits less */

/* write all, then read every one back; 0 / -1 / -3 */
static int write_and_check(zw_serial_t *ser, zw_controller_t *ctrl, uint8_t node, const wr_t *w, int nw,
                           char *err, size_t en) {
    for (int i = 0; i < nw; i++)
        if (zw_meter_adapter_config(ser, ctrl, node, w[i].param, w[i].size, w[i].value) != 0) {
            snprintf(err, en, "parameter %d not delivered", w[i].param);
            return -1;
        }
    zw_node_t *nd = &ctrl->nodes[node];
    for (int i = 0; i < nw; i++) {
        long got = -1;
        for (int t = 0; t < CHECK_TRIES && got != w[i].value; t++) {
            if (t == CHECK_TRIES - 1) zw_meter_adapter_config(ser, ctrl, node, w[i].param, w[i].size, w[i].value);
            if (t) wait_ms(ser, (long)t * zw_ma_retry_ms);
            if (zw_config_get(ser, ctrl, node, w[i].param, 2000) != 0) {
                snprintf(err, en, "parameter %d: no read-back", w[i].param);
                return -3;
            }
            got = (long)nd->cfg[w[i].param].value;
            if (t && got == w[i].value)
                fprintf(stderr, "[zw] meter adapter node %u: parameter %d reads back %ld at look %d of %d\n",
                        node, w[i].param, got, t + 1, CHECK_TRIES);
        }
        if (got == w[i].value) continue;
        if (w[i].may_stay && got == w[i].may_stay) {
            fprintf(stderr, "[zw] meter adapter node %u: parameter %d still reads back %ld, not %ld; "
                    "not used, the smart meter is read\n", node, w[i].param, got, w[i].value);
            continue;
        }
        snprintf(err, en, "parameter %d reads back %ld, not %ld", w[i].param, got, w[i].value);
        return -3;
    }
    return 0;
}

static const char *const KNOWN[] = { "p1Elec", "analogElec", "laserElec", "p1Gas", "analogGas",
                                     "analogHeat", "analogSolar", "analogWater", NULL };

int zw_ma_set_sensors(zw_serial_t *ser, zw_controller_t *ctrl, const char *csv, char *err, size_t en) {
    uint8_t node = ctrl->meter_node;
    if (!node || !ctrl->nodes[node].present) { snprintf(err, en, "no meter adapter"); return -2; }
    zw_node_t *nd = &ctrl->nodes[node];
    int model = zw_ma_model(nd);
    const zw_ma_params_t *pm = zw_ma_params(model);
    if (!pm) { snprintf(err, en, "meter adapter model not known"); return -2; }

    /* every name known and within the model's capabilities */
    const char *caps[12];
    int nc = zw_ma_caps(nd, caps, 12);
    char clean[128] = "";
    for (const char *p = csv ? csv : ""; *p; ) {
        const char *e = strchr(p, ',');
        size_t l = e ? (size_t)(e - p) : strlen(p);
        char name[24];
        if (l >= sizeof name) { snprintf(err, en, "unknown sensor"); return -2; }
        memcpy(name, p, l);
        name[l] = 0;
        if (name[0]) {
            int known = 0, can = 0;
            for (int k = 0; KNOWN[k]; k++) if (!strcmp(KNOWN[k], name)) known = 1;
            for (int k = 0; k < nc; k++) if (!strcmp(caps[k], name)) can = 1;
            if (!known) { snprintf(err, en, "unknown sensor %s", name); return -2; }
            if (!can) { snprintf(err, en, "%s: not on a %s adapter", name, zw_ma_model_name(model)); return -2; }
            if (!in_list(clean, name)) add_name(clean, sizeof clean, name);
        }
        p += l;
        if (*p == ',') p++;
    }
    int ae = in_list(clean, "analogElec"), as = in_list(clean, "analogSolar");
    int ag = in_list(clean, "analogGas"), ah = in_list(clean, "analogHeat"), aw = in_list(clean, "analogWater");
    int pe = in_list(clean, "p1Elec"), le = in_list(clean, "laserElec"), pg = in_list(clean, "p1Gas");
    if (ae + as > 1) { snprintf(err, en, "analogElec and analogSolar share input 1"); return -2; }
    if (ag + ah + aw > 1) { snprintf(err, en, "analogGas, analogHeat and analogWater share input 2"); return -2; }
    if (pe + ae + le > 1) { snprintf(err, en, "one electricity meter only"); return -2; }
    if (pg + ag > 1) { snprintf(err, en, "one gas meter only"); return -2; }
    if (le && pg) { snprintf(err, en, "laser and the smart meter share the digital port"); return -2; }

    wr_t w[6];
    int nw = 0;
    /* input 1 (as hdrv_p1: mode, then divider); the divider the adapter has
     * stays (as hdrv_p1 resends its stored one), 4000 = 1000 imp/kWh if none */
    /* an input not chosen: mode 0 (off), unless it reads back 0 already. Mode 1 (electricity; gas on
     * input 2) that still reads back is no error next to the same meter on the P1 port: that one is the
     * meter then (zw_ma_sensors, zw_ma_gas_factor and FreeToon's meteradapter_own.c all take the smart
     * meter first). */
    int m1 = ae ? 1 : as ? 2 : 0;
    if (m1 || cfg_val(nd, pm->in1_mode) != 0)
        w[nw++] = (wr_t){ pm->in1_mode, param_size(nd, model, pm->in1_mode, 0), m1, !m1 && pe };
    if (m1) {
        int sz = param_size(nd, model, pm->in1_div, 1);
        if (!sz) { snprintf(err, en, "size of parameter %d not known", pm->in1_div); return -2; }
        long cur = cfg_val(nd, pm->in1_div);
        w[nw++] = (wr_t){ pm->in1_div, sz, cur > 0 ? cur : 4000, 0 };
    }
    /* input 2: gas always 400 (hdrv_p1; the real divider is applied on the
     * Toon); heat / water keep the adapter's divider, 400 if none */
    int m2 = ag ? 1 : ah ? 2 : aw ? 3 : 0;
    if (m2 || cfg_val(nd, pm->in2_mode) != 0)
        w[nw++] = (wr_t){ pm->in2_mode, param_size(nd, model, pm->in2_mode, 0), m2, !m2 && pg };
    if (m2) {
        int sz = param_size(nd, model, pm->in2_div, 1);
        if (!sz) { snprintf(err, en, "size of parameter %d not known", pm->in2_div); return -2; }
        long cur = cfg_val(nd, pm->in2_div);
        w[nw++] = (wr_t){ pm->in2_div, sz, m2 == 1 ? 400 : cur > 0 ? cur : 400, 0 };
    }
    /* the digital port: 2 laser, 1 a P1 smart meter (its electricity or its gas), else 0 (off), as
     * hdrv_zwave sets it from its configuration (a pulse meter only: 0, a user's capture 24 Dec). 1 for
     * every choice switched a pulse meter's power off. */
    if (pm->digital >= 0 && nd->cfg[pm->digital].valid)
        w[nw++] = (wr_t){ pm->digital, param_size(nd, model, pm->digital, 0), le ? 2 : (pe || pg) ? 1 : 0, 0 };
    for (int i = 0; i < nw; i++)
        if (!fits(w[i].size, w[i].value)) { snprintf(err, en, "parameter %d: value does not fit", w[i].param); return -2; }

    int rc = write_and_check(ser, ctrl, node, w, nw, err, en);
    if (rc == 0) {
        snprintf(ctrl->ma_sensors, sizeof ctrl->ma_sensors, "%s", clean);
        ctrl->store_dirty = 1;
    }
    fprintf(stderr, "[zw] meter adapter node %u: sensors \"%s\" (%s): %s\n", node, clean,
            zw_ma_model_name(model), rc == 0 ? "set, read back" : err);
    return rc;
}

int zw_ma_set_divider(zw_serial_t *ser, zw_controller_t *ctrl, const char *res, double divider,
                      int type, char *err, size_t en) {
    uint8_t node = ctrl->meter_node;
    if (!node || !ctrl->nodes[node].present) { snprintf(err, en, "no meter adapter"); return -2; }
    if (!res) res = "";
    if (!strcmp(res, "gas")) {
        /* on the Toon, as hdrv_p1 (config_hdrv_p1.xml) */
        if (!(divider > 0 && divider <= 100000)) { snprintf(err, en, "divider out of range"); return -2; }
        ctrl->gas_divider = divider;
        ctrl->gas_divider_type = type;
        ctrl->store_dirty = 1;
        fprintf(stderr, "[zw] meter adapter: gas divider %.6g (type %d), applied on the Toon\n", divider, type);
        return 0;
    }
    zw_node_t *nd = &ctrl->nodes[node];
    int model = zw_ma_model(nd);
    const zw_ma_params_t *pm = zw_ma_params(model);
    if (!pm) { snprintf(err, en, "meter adapter model not known"); return -2; }
    int want = !strcmp(res, "elec") ? 1 : !strcmp(res, "solar") ? 2 : 0;
    if (!want) { snprintf(err, en, "no divider for %s", res); return -2; }
    if (cfg_val(nd, pm->in1_mode) != want) { snprintf(err, en, "input 1 does not read %s", res); return -2; }
    if (!(divider >= 30 && divider <= 10000)) { snprintf(err, en, "divider out of range"); return -2; }
    int sz = param_size(nd, model, pm->in1_div, 1);
    if (!sz) { snprintf(err, en, "size of parameter %d not known", pm->in1_div); return -2; }
    wr_t w = { pm->in1_div, sz, (long)(4.0 * divider), 0 };     /* truncated, as hdrv_p1: 5999.997 -> 5999 */
    if (!fits(w.size, w.value)) { snprintf(err, en, "value does not fit"); return -2; }
    int rc = write_and_check(ser, ctrl, node, &w, 1, err, en);
    fprintf(stderr, "[zw] meter adapter node %u: %s divider %.6g -> parameter %d = %ld: %s\n", node, res,
            divider, w.param, w.value, rc == 0 ? "read back" : err);
    return rc;
}

/* ---- readings ----------------------------------------------------------- */

void zw_ma_classify(const zw_controller_t *ctrl, const zw_node_t *nd, zw_reading_t *rd) {
    rd->role = ZW_ROLE_NONE;
    rd->tariff = 0;
    if (nd->node_id != ctrl->meter_node) return;
    int model = zw_ma_model(nd);
    const zw_ma_params_t *pm = zw_ma_params(model);
    if (!pm) return;                              /* unknown: FreeToon's own fallback */
    long in1 = cfg_val(nd, pm->in1_mode), in2 = cfg_val(nd, pm->in2_mode);
    int ep = rd->ep, export_ = rd->rate == 2;
    if (model == ZW_MA_V2) {
        if (ep == 1)      rd->role = in2 == 2 ? ZW_ROLE_HEAT : in2 == 3 ? ZW_ROLE_WATER : ZW_ROLE_GAS;
        else if (ep == 2) rd->role = export_ || in1 == 2 ? ZW_ROLE_SOLAR : ZW_ROLE_ELEC_ANALOG;
        else if (ep >= 3 && ep <= 6) { rd->role = ZW_ROLE_ELEC; rd->tariff = ep <= 4 ? 1 : 2; }
    } else {
        if (ep == 1)      rd->role = ZW_ROLE_GAS;
        else if (ep == 2) rd->role = export_ ? ZW_ROLE_SOLAR : ZW_ROLE_ELEC_ANALOG;
        else if (ep == 3) rd->role = ZW_ROLE_SOLAR;
        else if (ep >= 4 && ep <= 7) { rd->role = ZW_ROLE_ELEC; rd->tariff = ep <= 5 ? 1 : 2; }
        else if (ep == 8) rd->role = ZW_ROLE_HEAT;
        else if (ep == 9) rd->role = ZW_ROLE_WATER;
    }
    switch (rd->role) {
    case ZW_ROLE_GAS:   rd->meter_type = METER_GAS; break;
    case ZW_ROLE_WATER: rd->meter_type = METER_WATER; break;
    case ZW_ROLE_HEAT:  rd->meter_type = METER_HEAT; break;
    case ZW_ROLE_NONE:  break;
    default:            rd->meter_type = METER_ELECTRIC; break;
    }
}

double zw_ma_gas_factor(const zw_controller_t *ctrl, const zw_node_t *nd) {
    /* only after an explicit save with analogGas from FreeToon (ma_sensors,
     * kept in the store): hdrv_p1 never turns P0 off, so P0 = 1 read back,
     * or a divider in config_hdrv_p1.xml, can be left over while the gas
     * comes from the smart meter (.24). Without it: the meter's own m3. */
    const zw_ma_params_t *pm = zw_ma_params(zw_ma_model(nd));
    if (!pm || !in_list(ctrl->ma_sensors, "analogGas") || cfg_val(nd, pm->in2_mode) != 1) return 1.0;
    long div = cfg_val(nd, pm->in2_div);
    double adapter_ppm3 = (div > 0 ? div : 400) / 4.0;            /* pulses per m3 it counts with */
    double real_ppm3 = ctrl->gas_divider > 0 ? ctrl->gas_divider : 100.0;
    return adapter_ppm3 / real_ppm3;
}
