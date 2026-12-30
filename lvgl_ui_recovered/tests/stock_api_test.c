/* stock_api_test: stock_api.c (#138) against stub thermostat / energy
 * functions: the answers keep the stock shape and the write calls reach
 * the right thermostat action. Synthetic values only. */
#include "../src/stock_api.h"
#include "../src/boxtalk.h"
#include "../src/thermostat.h"
#include "../src/canonical_state.h"
#include "../src/energy.h"
#include "../src/screen_zwave.h"
#include "../src/zwave.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---- stubs ---- */
static toon_state_t g_s;
static int g_presets[4] = { 2150, 2000, 1500, 1200 };
static int g_override = -1;
static char g_last[64];
static float g_sp;
static int g_rc;
void boxtalk_get_snapshot(toon_state_t * out) { *out = g_s; }
int  boxtalk_get_state_value(int i) { return i >= 0 && i < 4 ? g_presets[i] : -1; }
int  boxtalk_temp_override_origin(void) { return g_override; }
int  canonical_state_set_setpoint(float c) { g_sp = c; snprintf(g_last, sizeof g_last, "setpoint"); return g_rc; }
int  thermostat_set_manual(void) { snprintf(g_last, sizeof g_last, "manual"); return g_rc; }
int  thermostat_resume_schedule(void) { snprintf(g_last, sizeof g_last, "resume"); return g_rc; }
int  thermostat_set_program(int p) { snprintf(g_last, sizeof g_last, "program %d", p); return g_rc; }
int  thermostat_set_manual_preset(int p) { snprintf(g_last, sizeof g_last, "manual_preset %d", p); return g_rc; }
int  thermostat_hold_preset(int p) { snprintf(g_last, sizeof g_last, "hold %d", p); return g_rc; }
static energy_readings_t g_r;
static int g_have_r, g_conn;
static float g_p;
int   energy_readings(energy_readings_t * r) { *r = g_r; return g_have_r; }
int   energy_connected(void) { return g_conn; }
float energy_power_w(void) { return g_p; }
static float g_day = -1, g_gash = -1;
float energy_elec_today_kwh(void) { return g_day; }
float energy_gas_rate_m3h(void) { return g_gash; }
/* Z-Wave: plug "Tuin" on node 2 (so the meter takes node 3), a master's
 * plug (client mode, not listed) and a non-switch */
static zwave_dev_t g_dev[] = {
    { "uuid-tuin", "NAS_WR01Z", "NAS_WR01Z", 2, 1, 1, 12.6f, 0 },
    { "uuid-master", "Kerst", "NAS_WR01Z", 9, 1, 0, 3.0f, 1 },
    { "uuid-sensor", "Deur", "SENSOR", 4, 0, -1, NAN, 0 },
};
static int g_sw_node = -1, g_sw_on = -1;
int zwave_dev_at(int i, zwave_dev_t * out) {
    if (i < 0 || i >= (int)(sizeof g_dev / sizeof g_dev[0])) return 0;
    *out = g_dev[i];
    return 1;
}
int zwave_get_custom_name(const char * uuid, int node, char * out, size_t sz) {
    (void)node;
    if (strcmp(uuid, "uuid-tuin")) { out[0] = 0; return 0; }
    snprintf(out, sz, "Tuin \"achter\"");
    return 1;
}
int zwave_switch(const char * uuid, int node, int on) { (void)uuid; g_sw_node = node; g_sw_on = on; return 0; }

static int ask(const char * path, char * out, int * code) {
    g_last[0] = 0;
    return stock_api_answer(path, out, 4096, code);
}

int main(void) {
    char out[4096];
    int code;

    CHECK(stock_api_path("/happ_thermstat?action=getThermostatInfo"), "thermstat path");
    CHECK(stock_api_path("/hcb_rrd?action=getRrdData&loggerName=x"), "rrd path");
    CHECK(stock_api_path("/tsc/tscSettings.userSettings.json"), "tsc path");
    CHECK(!stock_api_path("/happ_thermstatx?action=a"), "no prefix match");
    CHECK(!stock_api_path("/api/v1/state"), "own api is not stock");

    /* getThermostatInfo: the stock fields, as strings, centi-degrees */
    g_s.indoor_temp = 20.61f; g_s.setpoint = 20.5f; g_s.ch_setpoint = 28.4f;
    g_s.program_state = 1; g_s.active_state = 0; g_s.next_time = 1797546600;
    g_s.next_setpoint = 15.0f; g_s.burner_on = 1; g_s.modulation_level = 37.6f; g_s.connected = 1;
    CHECK(ask("/happ_thermstat?action=getThermostatInfo", out, &code) == STOCK_API_JSON && code == 200, "info %d", code);
    CHECK(strstr(out, "\"result\":\"ok\"") && strstr(out, "\"currentTemp\":\"2061\"") &&
          strstr(out, "\"currentSetpoint\":\"2050\"") && strstr(out, "\"currentInternalBoilerSetpoint\":\"28\"") &&
          strstr(out, "\"programState\":\"1\"") && strstr(out, "\"activeState\":\"0\"") &&
          strstr(out, "\"nextProgram\":\"1\"") && strstr(out, "\"nextState\":\"2\"") &&
          strstr(out, "\"nextTime\":\"1797546600\"") && strstr(out, "\"nextSetpoint\":\"1500\"") &&
          strstr(out, "\"burnerInfo\":\"1\"") && strstr(out, "\"currentModulationLevel\":\"38\""), "info: %s", out);
    g_s.program_state = 0; g_s.burner_on = 0; g_s.dhw_on = 1;
    ask("/happ_thermstat?action=getThermostatInfo", out, &code);
    CHECK(strstr(out, "\"nextProgram\":\"0\"") && strstr(out, "\"burnerInfo\":\"2\""), "program off, hot water: %s", out);
    g_s.preheating_active = 1;
    ask("/happ_thermstat?action=getThermostatInfo", out, &code);
    CHECK(strstr(out, "\"burnerInfo\":\"3\""), "pre-heating: %s", out);

    /* setSetpoint */
    CHECK(ask("/happ_thermstat?action=setSetpoint&Setpoint=1950", out, &code) == STOCK_API_JSON && code == 200 &&
          !strcmp(g_last, "setpoint") && fabsf(g_sp - 19.5f) < 0.001f && !strcmp(out, "{\"result\":\"ok\"}"), "setpoint %d %s %f", code, out, g_sp);
    /* JavaScript: 20.1 * 100 = 2010.0000000000002 (Homey Open Toon) */
    CHECK(ask("/happ_thermstat?action=setSetpoint&Setpoint=2010.0000000000002", out, &code) && code == 200 &&
          fabsf(g_sp - 20.1f) < 0.001f, "decimals %d %f", code, g_sp);
    CHECK(ask("/happ_thermstat?action=setSetpoint&Setpoint=2049.6", out, &code) && code == 200 &&
          fabsf(g_sp - 20.5f) < 0.001f, "rounded %d %f", code, g_sp);
    CHECK(ask("/happ_thermstat?action=setSetpoint&Setpoint=abc", out, &code) && code == 400 && !g_last[0], "bad setpoint %d", code);
    CHECK(ask("/happ_thermstat?action=setSetpoint&Setpoint=20x0", out, &code) && code == 400 && !g_last[0], "junk setpoint %d", code);
    CHECK(ask("/happ_thermstat?action=setSetpoint", out, &code) && code == 400 && !g_last[0], "no setpoint %d", code);
    g_rc = -1;
    CHECK(ask("/happ_thermstat?action=setSetpoint&Setpoint=2000", out, &code) && code == 502 && strstr(out, "error"), "failed setpoint %d", code);
    g_rc = 0;

    /* changeSchemeState */
    ask("/happ_thermstat?action=changeSchemeState&state=0", out, &code);
    CHECK(code == 200 && !strcmp(g_last, "manual"), "state 0: %s", g_last);
    ask("/happ_thermstat?action=changeSchemeState&state=1", out, &code);
    CHECK(code == 200 && !strcmp(g_last, "resume"), "state 1: %s", g_last);
    g_s.program_state = 1;
    ask("/happ_thermstat?action=changeSchemeState&state=2&temperatureState=3", out, &code);
    CHECK(code == 200 && !strcmp(g_last, "program 3"), "scene on program: %s", g_last);
    g_s.program_state = 0;
    ask("/happ_thermstat?action=changeSchemeState&state=2&temperatureState=1", out, &code);
    CHECK(code == 200 && !strcmp(g_last, "manual_preset 1"), "scene in manual: %s", g_last);
    g_override = 2;
    ask("/happ_thermstat?action=changeSchemeState&state=2&temperatureState=0", out, &code);
    CHECK(code == 200 && !strcmp(g_last, "program 0"), "scene during an override: %s", g_last);
    g_override = -1;
    ask("/happ_thermstat?action=changeSchemeState&state=3", out, &code);
    CHECK(code == 200 && !strcmp(g_last, "hold 3"), "holiday: %s", g_last);
    ask("/happ_thermstat?action=changeSchemeState&state=2", out, &code);
    CHECK(code == 400 && !g_last[0], "state 2 needs a preset: %d %s", code, g_last);
    ask("/happ_thermstat?action=changeSchemeState&state=7", out, &code);
    CHECK(code == 400 && !g_last[0], "unknown state: %d", code);
    CHECK(ask("/happ_thermstat?action=other", out, &code) == STOCK_API_NONE, "unknown action");

    /* the preset temperatures */
    g_presets[3] = -1;
    CHECK(ask("/hcb_config?action=getObjectConfigTree&package=happ_thermstat&internalAddress=thermostatStates", out, &code) == STOCK_API_JSON, "states");
    CHECK(strstr(out, "{\"states\":[{\"state\":[{\"id\":[\"0\"],\"tempValue\":[\"2150\"],\"dhw\":[\"1\"]}") &&
          strstr(out, "{\"id\":[\"2\"],\"tempValue\":[\"1500\"]") && !strstr(out, "\"id\":[\"3\"]"), "states: %s", out);
    CHECK(ask("/hcb_config?action=getObjectConfigTree&package=happ_thermstat&internalAddress=other", out, &code) == STOCK_API_NONE, "other config");

    /* the meter: Wh, litres, the flow on the delivering register */
    g_have_r = 1; g_conn = 1; g_p = -850.4f;
    g_r.elec_normal_wh = 1234567; g_r.elec_low_wh = 2345678; g_r.prod_normal_wh = 345; g_r.prod_low_wh = NAN; g_r.gas_l = 4567890;
    CHECK(ask("/hdrv_zwave?action=getDevices.json", out, &code) == STOCK_API_JSON && code == 200, "zwave");
    /* the meter on node 3 (node 2 is a plug); the layout and type names of
     * the Toon (Toon 1: HAE_METER_v2, 3/4/5/6; Toon 2: v4, 4/5/6/7) */
#ifdef TOON1
    const char * dnt = "\"dev_3.3\"", * rnt = "\"dev_3.4\"", * rlt = "\"dev_3.6\"", * gasname = "\"type\": \"HAE_METER_v2_1\"";
#else
    const char * dnt = "\"dev_3.4\"", * rnt = "\"dev_3.5\"", * rlt = "\"dev_3.7\"", * gasname = "\"type\": \"HAE_METER_v4_1\"";
#endif
    const char * d;
    CHECK((d = strstr(out, "\"dev_3.1\"")) && strstr(d, "\"CurrentGasQuantity\": \"4567890\""), "gas: %s", out);
    CHECK((d = strstr(out, dnt)) && strstr(d, "\"CurrentElectricityFlow\": \"0\", \"CurrentElectricityQuantity\": \"1234567\""), "delivered normal: %s", out);
    CHECK((d = strstr(out, rnt)) && strstr(d, "\"CurrentElectricityFlow\": \"850\", \"CurrentElectricityQuantity\": \"345\""), "received normal: %s", out);
    CHECK((d = strstr(out, rlt)) && strstr(d, "\"CurrentElectricityQuantity\": \"NaN\""), "unknown register: %s", out);
    CHECK(strstr(out, "\"internalAddress\": \"3.1\"") && strstr(out, gasname), "names: %s", out);
    /* the plug: FreeToon's name (escaped), switch state, watts; not the
     * master's plug, not the sensor */
    CHECK((d = strstr(out, "\"dev_2\": {")) && strstr(d, "\"name\": \"Tuin \\\"achter\\\"\"") &&
          strstr(d, "\"internalAddress\": \"2\"") && strstr(d, "\"type\": \"NAS_WR01Z\"") &&
          strstr(d, "\"TargetStatus\": \"1\"") && strstr(d, "\"CurrentElectricityFlow\": \"13\""), "plug: %s", out);
    CHECK(!strstr(out, "\"dev_9\"") && !strstr(out, "\"dev_4\""), "only own switches: %s", out);
    CHECK(out[strlen(out) - 1] == '}', "closed: %s", out + strlen(out) - 20);
    CHECK(!strcmp(stock_api_ctype("/hdrv_zwave?action=getDevices.json"), "text/javascript; charset=utf-8"), "ctype");
    CHECK(!strcmp(stock_api_ctype("/boilerstatus/boilervalues.txt"), "text/plain"), "txt ctype");

    /* GetCurrentUsage (Homey Open Toon): import now, the day in dayUsage */
    g_day = 7.158f; g_gash = 0.25f; g_p = 443.0f;
    CHECK(ask("/happ_pwrusage?action=GetCurrentUsage", out, &code) == STOCK_API_JSON && code == 200, "usage");
    CHECK(strstr(out, "\"powerUsage\": {\"value\":443,\"avgValue\":443,\"meterReading\":1234567,\"meterReadingLow\":2345678,"
                      "\"dayUsage\":7158,\"dayLowUsage\":0") &&
          strstr(out, "\"powerProduction\": {\"value\":0,") && strstr(out, "\"meterReadingLow\":null}") &&
          strstr(out, "\"gasUsage\": {\"value\":250,\"avgValue\":250,\"meterReading\":4567890"), "usage: %s", out);
    g_conn = 0; g_day = -1;
    ask("/happ_pwrusage?action=GetCurrentUsage", out, &code);
    CHECK(strstr(out, "\"powerUsage\": {\"value\":null,") && strstr(out, "\"dayUsage\":null,\"dayLowUsage\":null"), "no meter: %s", out);
    g_conn = 1; g_p = -850.4f;
    CHECK(ask("/happ_pwrusage?action=other", out, &code) == STOCK_API_NONE, "other pwrusage");

    /* switching a plug (Home Assistant's toon_smartmeter) */
    CHECK(stock_api_post("/hdrv_zwave?", "action=basicCommand&nodeID=2&state=0", out, sizeof out, &code) == STOCK_API_JSON &&
          code == 200 && g_sw_node == 2 && g_sw_on == 0, "switch off: %d %d %d", code, g_sw_node, g_sw_on);
    g_sw_node = -1;
    stock_api_post("/hdrv_zwave?", "action=basicCommand&nodeID=9&state=1", out, sizeof out, &code);
    CHECK(code == 404 && g_sw_node == -1, "the master's plug is not switched here: %d", code);
    stock_api_post("/hdrv_zwave?", "action=basicCommand&nodeID=2&state=5", out, sizeof out, &code);
    CHECK(code == 400 && g_sw_node == -1, "bad state: %d", code);
    stock_api_post("/hdrv_zwave?", "action=GetBasic&nodeID=2", out, sizeof out, &code);
    CHECK(code == 200 && g_sw_node == -1, "GetBasic: %d", code);
    CHECK(stock_api_post("/happ_thermstat?action=x", "", out, sizeof out, &code) == STOCK_API_NONE, "other POST");

    /* the boiler values file: only known values, both tools' names */
    memset(&g_s, 0, sizeof g_s);
    g_s.water_pressure = 1.5f; g_s.boiler_out_temp = 45.2f;
    CHECK(ask("/boilerstatus/boilervalues.txt", out, &code) == STOCK_API_JSON, "boiler");
    CHECK(strstr(out, "\"sampleTime\":\"") && strstr(out, "\"boilerPressure\":1.50") &&
          strstr(out, "\"boilerFlowTemp\":45.2") && strstr(out, "\"boilerOutTemp\":45.2") &&
          !strstr(out, "boilerReturnTemp") && !strstr(out, "boilerInTemp") && !strstr(out, "boilerSetpoint"), "boiler: %s", out);

    CHECK(ask("/hcb_rrd?action=getRrdData&loggerName=x&rra=30days", out, &code) == STOCK_API_RRD, "rrd handed on");
    CHECK(ask("/tsc/tscSettings.userSettings.json", out, &code) == STOCK_API_NONE, "tsc: 404");

    printf(fails ? "%d FAILED\n" : "stock_api_test: all checks passed\n", fails);
    return fails != 0;
}
