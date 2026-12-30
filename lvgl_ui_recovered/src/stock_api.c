/* stock_api: see stock_api.h (backlog #138) */
#include "stock_api.h"
#include "boxtalk.h"
#include "thermostat.h"
#include "canonical_state.h"
#include "energy.h"
#include "screen_zwave.h"   /* zwave_dev_at: the switches and plugs */
#include "zwave.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* The value of key in a query string ("a=1&b=2"), or 0 when it is not there. */
static int qget(const char * q, const char * key, char * out, size_t sz) {
    size_t kl = strlen(key);
    for (const char * p = q; p && *p; ) {
        if (!strncmp(p, key, kl) && p[kl] == '=') {
            p += kl + 1;
            size_t n = strcspn(p, "&");
            if (n >= sz) n = sz - 1;
            memcpy(out, p, n);
            out[n] = 0;
            return 1;
        }
        p = strchr(p, '&');
        if (p) p++;
    }
    return 0;
}

static int qint(const char * q, const char * key, int * v) {
    char b[24];
    if (!qget(q, key, b, sizeof b) || !b[0]) return 0;
    char * end;
    long l = strtol(b, &end, 10);
    if (*end) return 0;
    *v = (int)l;
    return 1;
}

/* A whole number that may carry decimals ("2010.0000000000002": a
 * JavaScript temperature * 100, as the Homey Open Toon app sends), rounded. */
static int qcenti(const char * q, const char * key, int * v) {
    char b[40];
    if (!qget(q, key, b, sizeof b) || !b[0]) return 0;
    const char * p = b;
    int neg = *p == '-';
    if (neg) p++;
    if (*p < '0' || *p > '9') return 0;
    long l = 0;
    while (*p >= '0' && *p <= '9' && l < 1000000) l = l * 10 + (*p++ - '0');
    if (*p == '.') {
        p++;
        if (*p >= '5' && *p <= '9') l++;
        while (*p >= '0' && *p <= '9') p++;
    }
    if (*p) return 0;
    *v = (int)(neg ? -l : l);
    return 1;
}

/* path "/name?query": 1 when the part before '?' is name; *q = the query */
static int is_call(const char * path, const char * name, const char ** q) {
    size_t n = strlen(name);
    if (strncmp(path, name, n) || (path[n] != '?' && path[n] != 0)) return 0;
    *q = path[n] == '?' ? path + n + 1 : "";
    return 1;
}

int stock_api_path(const char * path) {
    const char * q;
    return is_call(path, "/happ_thermstat", &q) || is_call(path, "/happ_pwrusage", &q) || is_call(path, "/hcb_config", &q) ||
           is_call(path, "/hdrv_zwave", &q) || is_call(path, "/hcb_rrd", &q) ||
           is_call(path, "/boilerstatus/boilervalues.txt", &q) ||
           is_call(path, "/tsc/sensors", &q) ||
           is_call(path, "/tsc/tscSettings.userSettings.json", &q);   /* 404, as on a stock Toon without it */
}

/* Own rounding: lroundf would be a new libm import for the ABI check. */
static int iround(float x) { return x < 0 ? (int)(x - 0.5f) : (int)(x + 0.5f); }

static int centi(float c) { return iround(c * 100.0f); }

/* The preset (0..3) whose temperature is c (centi-degrees), else -1. */
static int preset_of(int c) {
    for (int i = 0; i < 4; i++) {
        int v = boxtalk_get_state_value(i);
        if (v > 0 && abs(v - c) <= 5) return i;
    }
    return -1;
}

/* GET /happ_thermstat?action=getThermostatInfo, in happ_thermstat's own
 * shape: every value a string, temperatures in centi-degrees. */
static int thermostat_info(char * out, size_t sz) {
    toon_state_t s;
    boxtalk_get_snapshot(&s);
    int prog = s.program_state < 0 ? 0 : s.program_state;
    /* nextProgram: 0 = the program is off, 1 = a next block is known, -1 = none */
    int next_prog = prog == 0 ? 0 : (s.next_time > 0 ? 1 : -1);
    int next_c = s.next_setpoint > 0 ? centi(s.next_setpoint) : 0;
    int next_state = next_c > 0 ? preset_of(next_c) : -1;
    /* burnerInfo: 0 off, 1 heating, 2 hot water, 3 pre-heating */
    int burner = s.preheating_active ? 3 : s.burner_on ? 1 : s.dhw_on ? 2 : 0;
    int ch = s.ch_setpoint > 0 ? iround(s.ch_setpoint) : 0;
    int mod = s.modulation_level > 0 ? iround(s.modulation_level) : 0;
    snprintf(out, sz,
        "{\"result\":\"ok\", \"currentTemp\":\"%d\", \"currentSetpoint\":\"%d\", "
        "\"currentInternalBoilerSetpoint\":\"%d\", \"programState\":\"%d\", \"activeState\":\"%d\", "
        "\"nextProgram\":\"%d\", \"nextState\":\"%d\", \"nextTime\":\"%d\",\"nextSetpoint\":\"%d\","
        "\"randomConfigId\":\"1804289383\",\"errorFound\":\"255\",\"connection\":\"%d\","
        "\"burnerInfo\":\"%d\",\"otCommError\":\"%d\",\"currentModulationLevel\":\"%d\"}",
        centi(s.indoor_temp), centi(s.setpoint), ch, prog, s.active_state,
        next_prog, next_state, s.next_time > 0 ? s.next_time : 0, next_c,
        s.connected ? 1 : 0, burner, s.ot_comm_error ? 1 : 0, mod);
    return 200;
}

/* setSetpoint&Setpoint=<centi>: a temporary setpoint, as +/- on the Toon */
static int set_setpoint(const char * q, char * out, size_t sz) {
    int c;
    if (!qcenti(q, "Setpoint", &c) || c < 500 || c > 3000) {
        snprintf(out, sz, "{\"result\":\"error\"}");
        return 400;
    }
    int rc = canonical_state_set_setpoint(c / 100.0f);
    snprintf(out, sz, "{\"result\":\"%s\"}", rc == 0 ? "ok" : "error");
    return rc == 0 ? 200 : 502;
}

/* changeSchemeState&state=<s>[&temperatureState=<preset>]:
 *   0 program off (manual), 1 program on, 2 a preset until the next program
 *   block (as a preset button), 3 holiday (Away held until changed). */
static int change_scheme(const char * q, char * out, size_t sz) {
    int st, ts = -1, rc;
    if (!qint(q, "state", &st)) st = -1;
    qint(q, "temperatureState", &ts);
    switch (st) {
    case 0: rc = thermostat_set_manual(); break;
    case 1: rc = thermostat_resume_schedule(); break;
    case 2: {
        if (ts < 0 || ts > 3) { rc = -1; break; }
        /* the home tile's rule: on the program it switches until the next
         * block, in manual mode it takes the preset's temperature */
        toon_state_t s;
        boxtalk_get_snapshot(&s);
        int on_program = s.program_state > 0 || boxtalk_temp_override_origin() >= 0;
        rc = on_program ? thermostat_set_program(ts) : thermostat_set_manual_preset(ts);
        break;
    }
    case 3: rc = thermostat_hold_preset(3); break;
    default: rc = -1;
    }
    snprintf(out, sz, "{\"result\":\"%s\"}", rc == 0 ? "ok" : "error");
    return rc == 0 ? 200 : (st < 0 || st > 3 || (st == 2 && (ts < 0 || ts > 3)) ? 400 : 502);
}

/* /hcb_config?action=getObjectConfigTree&package=happ_thermstat&internalAddress=thermostatStates:
 * the preset temperatures. Only presets that have one are listed. */
static int thermostat_states(char * out, size_t sz) {
    size_t n = (size_t)snprintf(out, sz, "{\"states\":[{\"state\":[");
    int first = 1;
    for (int i = 0; i < 4 && n < sz; i++) {
        int v = boxtalk_get_state_value(i);
        if (v <= 0) continue;
        n += (size_t)snprintf(out + n, sz - n, "%s{\"id\":[\"%d\"],\"tempValue\":[\"%d\"],\"dhw\":[\"1\"]}",
                              first ? "" : ",", i, v);
        first = 0;
    }
    if (n < sz)
        snprintf(out + n, sz - n, "]}],\"package\":[\"happ_thermstat\"],\"type\":[\"states\"],"
                 "\"name\":[\"thermostatStates\"],\"internalAddress\":[\"thermostatStates\"],"
                 "\"visibility\":[\"0\"],\"statesSaved\":[\"1\"]}");
    return 200;
}

/* The meter as a meter adapter's sub-devices, as hdrv_zwave lists them.
 * Which sub-address holds which register depends on the adapter version;
 * tools take it from the address (the Domoticz plugin's ToonVersion setting:
 * v1 = 1/3/5/4/6, v2 = 1/4/6/5/7) or from the type name (Home Assistant's
 * toon_smartmeter: HAE_METER_v2_<n> = 3/4/5/6, v3/v4 = 4/5/6/7). Toon 1
 * gets the v2 layout and names, Toon 2 the v4 ones, so both agree. */
#ifdef TOON1
#define METER_TYPE "HAE_METER_v2"
enum { SUB_GAS = 1, SUB_ELEC = 2, SUB_DNT = 3, SUB_RNT = 4, SUB_DLT = 5, SUB_RLT = 6, SUB_MAX = 6 };
#else
#define METER_TYPE "HAE_METER_v4"
enum { SUB_GAS = 1, SUB_ELEC = 2, SUB_DNT = 4, SUB_RNT = 5, SUB_DLT = 6, SUB_RLT = 7, SUB_MAX = 7 };
#endif

static void num(char * b, size_t sz, double v) {
    if (isnan(v) || v < 0) snprintf(b, sz, "NaN");
    else snprintf(b, sz, "%.0f", v);
}

/* s as the inside of a JSON string (names are typed by the user) */
static void esc(char * o, size_t sz, const char * s) {
    size_t k = 0;
    for (; s && *s && k + 7 < sz; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { o[k++] = '\\'; o[k++] = (char)c; }
        else if (c < 0x20) k += (size_t)snprintf(o + k, sz - k, "\\u%04x", c);
        else o[k++] = (char)c;
    }
    o[k] = 0;
}

/* The meter's node number: the real adapter's when the Z-Wave list has it,
 * else the lowest from 2 up that no plug uses. */
static int meter_node(void) {
    zwave_dev_t z;
    for (int i = 0; zwave_dev_at(i, &z); i++)
        if (!z.remote && !strncmp(z.type, "HAE_METER", 9) && z.node_id > 0) return z.node_id;
    for (int node = 2; node < 256; node++) {
        int used = 0;
        for (int i = 0; !used && zwave_dev_at(i, &z); i++) used = !z.remote && z.node_id == node;
        if (!used) return node;
    }
    return 2;
}

static size_t zw_meter(char * out, size_t sz, int node, int sub, const char * extra) {
    char ia[24], suf[16] = "";
    if (sub) { snprintf(ia, sizeof ia, "%d.%d", node, sub); snprintf(suf, sizeof suf, "_%d", sub); }
    else     snprintf(ia, sizeof ia, "%d", node);
    return (size_t)snprintf(out, sz,
        "%s\"dev_%s\": {\"uuid\": \"freetoon-meter-%s\", \"name\": \"" METER_TYPE "%s\", "
        "\"internalAddress\": \"%s\", \"type\": \"" METER_TYPE "%s\", \"nodeFlags\": [], %s"
        "\"DeviceName\": \"" METER_TYPE "%s\"}",
        sub ? ", " : "", ia, ia, suf, ia, suf, extra, suf);
}

/* /hdrv_zwave?action=getDevices.json: the meter readings (Wh, litres of gas,
 * W) from FreeToon's energy source (meter adapter, P1 dongle, ...) and this
 * Toon's Z-Wave switches and plugs (TargetStatus, watts). */
static int zwave_devices(char * out, size_t sz) {
    energy_readings_t r;
    if (!energy_readings(&r)) r.elec_normal_wh = r.elec_low_wh = r.prod_normal_wh = r.prod_low_wh = r.gas_l = NAN;
    float p = energy_connected() ? energy_power_w() : NAN;
    double imp = isnan(p) ? NAN : (p > 0 ? p : 0), exp_ = isnan(p) ? NAN : (p < 0 ? -p : 0);
    int node = meter_node();
    size_t n = (size_t)snprintf(out, sz, "{");
    n += zw_meter(out + n, sz > n ? sz - n : 0, node, 0, "\"IsConnected\": \"1\", \"HealthValue\": \"10\", ");
    for (int sub = 1; sub <= SUB_MAX && n < sz; sub++) {
        char e[200], a[24], b[24];
        double q = NAN, f = 0;
        if (sub == SUB_GAS) {
            num(a, sizeof a, r.gas_l);
            snprintf(e, sizeof e, "\"CurrentGasFlow\": \"NaN\", \"CurrentGasQuantity\": \"%s\", ", a);
            n += zw_meter(out + n, sz - n, node, sub, e);
            continue;
        }
        if (sub == SUB_DNT)      { q = r.elec_normal_wh; f = imp; }
        else if (sub == SUB_DLT) { q = r.elec_low_wh; }
        else if (sub == SUB_RNT) { q = r.prod_normal_wh; f = exp_; }
        else if (sub == SUB_RLT) { q = r.prod_low_wh; }
        else f = NAN;                                   /* the other registers: not known */
        num(a, sizeof a, f);
        num(b, sizeof b, q);
        snprintf(e, sizeof e, "\"CurrentElectricityFlow\": \"%s\", \"CurrentElectricityQuantity\": \"%s\", ", a, b);
        n += zw_meter(out + n, sz - n, node, sub, e);
    }
    /* switches and plugs: Home Assistant's toon_smartmeter lists and switches
     * them (TargetStatus + CurrentElectricityFlow, a type not HAE_METER) */
    zwave_dev_t z;
    for (int i = 0; n < sz && zwave_dev_at(i, &z); i++) {
        if (z.remote || !z.is_switch || z.node_id <= 0 || z.node_id == node) continue;
        char nm[140], ty[100], w[24], cn[64];
        /* the name given in FreeToon, else the driver's, else the type */
        if (!zwave_get_custom_name(z.uuid, z.node_id, cn, sizeof cn) || !cn[0])
            snprintf(cn, sizeof cn, "%s", z.name[0] ? z.name : z.type);
        esc(nm, sizeof nm, cn);
        esc(ty, sizeof ty, z.type);
        num(w, sizeof w, z.power_w);
        n += (size_t)snprintf(out + n, sz - n,
            ", \"dev_%d\": {\"uuid\": \"%s\", \"name\": \"%s\", \"internalAddress\": \"%d\", \"type\": \"%s\", "
            "\"nodeFlags\": [], \"IsConnected\": \"1\", \"TargetStatus\": \"%s\", "
            "\"CurrentElectricityFlow\": \"%s\", \"CurrentElectricityQuantity\": \"NaN\", \"DeviceName\": \"%s\"}",
            z.node_id, z.uuid, nm, z.node_id, ty, z.state == 1 ? "1" : z.state == 0 ? "0" : "NaN", w, nm);
    }
    if (n < sz) snprintf(out + n, sz - n, "}");
    return 200;
}

/* POST /hdrv_zwave with action=basicCommand&nodeID=<n>&state=0|1 (switch a
 * plug, Home Assistant's toon_smartmeter) or action=GetBasic&nodeID=<n>
 * (refresh: the list is kept up to date anyway). */
static int zwave_post(const char * body, char * out, size_t sz) {
    char act[40] = "";
    int node = -1, st = -1;
    qget(body, "action", act, sizeof act);
    qint(body, "nodeID", &node);
    zwave_dev_t z;
    int found = 0;
    for (int i = 0; !found && zwave_dev_at(i, &z); i++)
        found = !z.remote && z.is_switch && z.node_id == node;
    int code = 200;
    if (!found) code = 404;
    else if (!strcmp(act, "basicCommand")) {
        if (!qint(body, "state", &st) || (st != 0 && st != 1)) code = 400;
        else if (zwave_switch(z.uuid, z.node_id, st) != 0) code = 502;
    } else if (strcmp(act, "GetBasic")) code = 400;
    snprintf(out, sz, "{\"result\":\"%s\"}", code == 200 ? "ok" : "error");
    return code;
}

/* /boilerstatus/boilervalues.txt (the ToonStore boilerstatus app's file):
 * FreeToon's own boiler values under the names the tools read, the
 * boilerstatus app's (boilerInTemp / boilerOutTemp, Home Assistant's
 * toon_boilerstatus) and the Domoticz plugin's (boilerFlowTemp /
 * boilerReturnTemp). Values that are not known are left out. */
static int boiler_values(char * out, size_t sz) {
    toon_state_t s;
    boxtalk_get_snapshot(&s);
    time_t now = time(NULL);
    struct tm tm;
    char ts[24];
    localtime_r(&now, &tm);
    strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S", &tm);
    size_t n = (size_t)snprintf(out, sz, "{\"sampleTime\":\"%s\"", ts);
    #define ADD(key, fmt, val) do { if (n < sz) n += (size_t)snprintf(out + n, sz - n, ",\"" key "\":" fmt, val); } while (0)
    if (s.water_pressure > 0.05f)    ADD("boilerPressure", "%.2f", (double)s.water_pressure);
    if (s.ch_setpoint > 0)           ADD("boilerSetpoint", "%.1f", (double)s.ch_setpoint);
    if (s.modulation_level >= 0)     ADD("boilerModulationLevel", "%d", iround(s.modulation_level));
    if (s.boiler_out_temp > 0)     { ADD("boilerOutTemp", "%.1f", (double)s.boiler_out_temp);
                                     ADD("boilerFlowTemp", "%.1f", (double)s.boiler_out_temp); }
    if (s.boiler_in_temp > 0)      { ADD("boilerInTemp", "%.1f", (double)s.boiler_in_temp);
                                     ADD("boilerReturnTemp", "%.1f", (double)s.boiler_in_temp); }
    #undef ADD
    if (n < sz) snprintf(out + n, sz - n, "}");
    return 200;
}

/* A JSON number, or null when v is not known (v < 0 or NaN). */
static void jnum(char * b, size_t sz, double v) {
    if (isnan(v) || v < 0) snprintf(b, sz, "null");
    else snprintf(b, sz, "%.0f", v);
}

/* /happ_pwrusage?action=GetCurrentUsage: power now (W) and the meter (Wh,
 * litres), as happ_pwrusage gives them (the Homey Open Toon app reads
 * powerUsage.value and dayUsage + dayLowUsage). Today's usage is not kept
 * per tariff: all of it is in dayUsage, dayLowUsage is 0. */
static int current_usage(char * out, size_t sz) {
    energy_readings_t r;
    if (!energy_readings(&r)) r.elec_normal_wh = r.elec_low_wh = r.prod_normal_wh = r.prod_low_wh = r.gas_l = NAN;
    int conn = energy_connected();
    float p = conn ? energy_power_w() : NAN;
    float day = energy_elec_today_kwh();
    float gh = energy_gas_rate_m3h();
    char use[24], prod[24], mr[24], mrl[24], mp[24], mpl[24], du[24], dl[24], g[24], gm[24];
    jnum(use, sizeof use, isnan(p) ? NAN : (p > 0 ? p : 0));
    jnum(prod, sizeof prod, isnan(p) ? NAN : (p < 0 ? -p : 0));
    jnum(mr, sizeof mr, r.elec_normal_wh);
    jnum(mrl, sizeof mrl, r.elec_low_wh);
    jnum(mp, sizeof mp, r.prod_normal_wh);
    jnum(mpl, sizeof mpl, r.prod_low_wh);
    jnum(du, sizeof du, day >= 0 ? day * 1000.0 : NAN);
    jnum(dl, sizeof dl, day >= 0 ? 0 : NAN);
    jnum(g, sizeof g, gh >= 0 ? gh * 1000.0 : NAN);     /* L/h; null: only the day total is known */
    jnum(gm, sizeof gm, r.gas_l);
    snprintf(out, sz,
        "{\"result\":\"ok\",\n"
        "\"powerUsage\": {\"value\":%s,\"avgValue\":%s,\"meterReading\":%s,\"meterReadingLow\":%s,"
        "\"dayUsage\":%s,\"dayLowUsage\":%s,\"isSmart\":1},\n"
        "\"powerProduction\": {\"value\":%s,\"avgValue\":%s,\"meterReading\":%s,\"meterReadingLow\":%s},\n"
        "\"gasUsage\": {\"value\":%s,\"avgValue\":%s,\"meterReading\":%s,\"isSmart\":1}\n}",
        use, use, mr, mrl, du, dl, prod, prod, mp, mpl, g, g, gm);
    return 200;
}

/* GET /tsc/sensors — room sensor JSON as served by TSC on a stock Toon 2. */
static int tsc_sensors(char * out, size_t sz) {
    toon_state_t s;
    boxtalk_get_snapshot(&s);
    snprintf(out, sz,
             "{\"temperature\":%.1f, \"humidity\":%.1f, \"tvoc\":%d, \"eco2\":%d, \"intensity\":0}",
             s.indoor_temp, s.humidity, s.tvoc, s.eco2);
    return 200;
}

const char * stock_api_ctype(const char * path) {
    const char * q;
    /* lighttpd on a stock Toon: the programs' answers as JavaScript, a .txt as text */
    return is_call(path, "/boilerstatus/boilervalues.txt", &q) ? "text/plain"
         : is_call(path, "/tsc/sensors", &q)                   ? "application/json"
                                                                : "text/javascript; charset=utf-8";
}

int stock_api_post(const char * path, const char * body, char * out, size_t sz, int * code) {
    const char * q;
    if (sz) out[0] = 0;
    if (!is_call(path, "/hdrv_zwave", &q)) { *code = 404; return STOCK_API_NONE; }
    *code = zwave_post(body ? body : "", out, sz);
    return STOCK_API_JSON;
}

int stock_api_answer(const char * path, char * out, size_t sz, int * code) {
    const char * q;
    char act[40] = "";
    *code = 404;
    if (sz) out[0] = 0;
    if (is_call(path, "/happ_thermstat", &q)) {
        qget(q, "action", act, sizeof act);
        if (!strcmp(act, "getThermostatInfo")) *code = thermostat_info(out, sz);
        else if (!strcmp(act, "setSetpoint"))  *code = set_setpoint(q, out, sz);
        else if (!strcmp(act, "changeSchemeState")) *code = change_scheme(q, out, sz);
        else return STOCK_API_NONE;
        return STOCK_API_JSON;
    }
    if (is_call(path, "/happ_pwrusage", &q)) {
        qget(q, "action", act, sizeof act);
        if (strcmp(act, "GetCurrentUsage")) return STOCK_API_NONE;
        *code = current_usage(out, sz);
        return STOCK_API_JSON;
    }
    if (is_call(path, "/hcb_config", &q)) {
        char ia[40] = "";
        qget(q, "action", act, sizeof act);
        qget(q, "internalAddress", ia, sizeof ia);
        if (strcmp(act, "getObjectConfigTree") || strcmp(ia, "thermostatStates")) return STOCK_API_NONE;
        *code = thermostat_states(out, sz);
        return STOCK_API_JSON;
    }
    if (is_call(path, "/hdrv_zwave", &q)) {
        qget(q, "action", act, sizeof act);
        if (strcmp(act, "getDevices.json")) return STOCK_API_NONE;
        *code = zwave_devices(out, sz);
        return STOCK_API_JSON;
    }
    if (is_call(path, "/hcb_rrd", &q)) return STOCK_API_RRD;
    if (is_call(path, "/boilerstatus/boilervalues.txt", &q)) {
        *code = boiler_values(out, sz);
        return STOCK_API_JSON;
    }
    if (is_call(path, "/tsc/sensors", &q)) {
        *code = tsc_sensors(out, sz);
        return STOCK_API_JSON;
    }
    return STOCK_API_NONE;
}
