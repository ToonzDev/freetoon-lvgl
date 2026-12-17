/* stock_api: see stock_api.h (backlog #138) */
#include "stock_api.h"
#include "boxtalk.h"
#include "thermostat.h"
#include "canonical_state.h"
#include "energy.h"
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

/* path "/name?query": 1 when the part before '?' is name; *q = the query */
static int is_call(const char * path, const char * name, const char ** q) {
    size_t n = strlen(name);
    if (strncmp(path, name, n) || (path[n] != '?' && path[n] != 0)) return 0;
    *q = path[n] == '?' ? path + n + 1 : "";
    return 1;
}

int stock_api_path(const char * path) {
    const char * q;
    return is_call(path, "/happ_thermstat", &q) || is_call(path, "/hcb_config", &q) ||
           is_call(path, "/hdrv_zwave", &q) || is_call(path, "/hcb_rrd", &q) ||
           is_call(path, "/boilerstatus/boilervalues.txt", &q) ||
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
    if (!qint(q, "Setpoint", &c) || c < 500 || c > 3000) {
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

/* The meter adapter's sub-devices as hdrv_zwave lists them. Which
 * sub-address holds which register differs between Toon 1 and Toon 2; the
 * Domoticz plugin knows both layouts (its ToonVersion setting). */
#define P1_NODE "2"
#ifdef TOON1
enum { SUB_GAS = 1, SUB_ELEC = 2, SUB_DNT = 3, SUB_RNT = 4, SUB_DLT = 5, SUB_RLT = 6, SUB_MAX = 6 };
#else
enum { SUB_GAS = 1, SUB_ELEC = 2, SUB_DNT = 4, SUB_RNT = 5, SUB_DLT = 6, SUB_RLT = 7, SUB_MAX = 7 };
#endif

static void num(char * b, size_t sz, double v) {
    if (isnan(v) || v < 0) snprintf(b, sz, "NaN");
    else snprintf(b, sz, "%.0f", v);
}

static size_t zw_dev(char * out, size_t sz, int sub, const char * extra) {
    char ia[16];
    if (sub) snprintf(ia, sizeof ia, P1_NODE ".%d", sub);
    else     snprintf(ia, sizeof ia, P1_NODE);
    return (size_t)snprintf(out, sz,
        "%s\"dev_%s\": {\"uuid\": \"freetoon-p1-%s\", \"name\": \"HAE_METER_v2%s%s\", "
        "\"internalAddress\": \"%s\", \"type\": \"HAE_METER_v2%s%s\", \"nodeFlags\": [], %s"
        "\"DeviceName\": \"HAE_METER_v2%s%s\"}",
        sub ? ", " : "", ia, ia, sub ? "_" : "", sub ? ia + sizeof P1_NODE : "",
        ia, sub ? "_" : "", sub ? ia + sizeof P1_NODE : "", extra,
        sub ? "_" : "", sub ? ia + sizeof P1_NODE : "");
}

/* /hdrv_zwave?action=getDevices.json: the meter readings (Wh, litres of
 * gas, W) from FreeToon's energy source (meter adapter, P1 dongle, ...). */
static int zwave_devices(char * out, size_t sz) {
    energy_readings_t r;
    if (!energy_readings(&r)) r.elec_normal_wh = r.elec_low_wh = r.prod_normal_wh = r.prod_low_wh = r.gas_l = NAN;
    float p = energy_connected() ? energy_power_w() : NAN;
    double imp = isnan(p) ? NAN : (p > 0 ? p : 0), exp_ = isnan(p) ? NAN : (p < 0 ? -p : 0);
    size_t n = (size_t)snprintf(out, sz, "{");
    n += zw_dev(out + n, sz > n ? sz - n : 0, 0, "\"IsConnected\": \"1\", \"HealthValue\": \"10\", ");
    for (int sub = 1; sub <= SUB_MAX && n < sz; sub++) {
        char e[200], a[24], b[24];
        double q = NAN, f = 0;
        if (sub == SUB_GAS) {
            num(a, sizeof a, r.gas_l);
            snprintf(e, sizeof e, "\"CurrentGasFlow\": \"NaN\", \"CurrentGasQuantity\": \"%s\", ", a);
            n += zw_dev(out + n, sz - n, sub, e);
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
        n += zw_dev(out + n, sz - n, sub, e);
    }
    if (n < sz) snprintf(out + n, sz - n, "}");
    return 200;
}

/* /boilerstatus/boilervalues.txt (the ToonStore boilerstatus app's file):
 * the boiler values the Domoticz plugin reads from it, from FreeToon's own
 * boiler data. Values that are not known are left out. */
static int boiler_values(char * out, size_t sz) {
    toon_state_t s;
    boxtalk_get_snapshot(&s);
    size_t n = (size_t)snprintf(out, sz, "{");
    const char * sep = "";
    #define ADD(key, fmt, val) do { if (n < sz) n += (size_t)snprintf(out + n, sz - n, "%s\"" key "\":" fmt, sep, val); sep = ","; } while (0)
    if (s.water_pressure > 0.05f)    ADD("boilerPressure", "%.2f", (double)s.water_pressure);
    if (s.ch_setpoint > 0)           ADD("boilerSetpoint", "%.1f", (double)s.ch_setpoint);
    if (s.modulation_level >= 0)     ADD("boilerModulationLevel", "%d", iround(s.modulation_level));
    if (s.boiler_out_temp > 0)       ADD("boilerFlowTemp", "%.1f", (double)s.boiler_out_temp);
    if (s.boiler_in_temp > 0)        ADD("boilerReturnTemp", "%.1f", (double)s.boiler_in_temp);
    #undef ADD
    if (n < sz) snprintf(out + n, sz - n, "}");
    return 200;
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
    return STOCK_API_NONE;
}
