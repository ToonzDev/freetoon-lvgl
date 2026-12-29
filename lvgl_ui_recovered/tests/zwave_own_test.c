/*
 * Host test for FreeToon's side of its own Z-Wave driver (#121): the
 * driver's answers as zwave_own.c and meteradapter_own.c read them. The
 * HTTP calls are stubbed with canned answers in the driver's format
 * (freetoon_zwave/zwave_api.c).
 *   make -C src test-zwave-own
 */
#include "../src/zwave.h"
#include "../src/zwave_impl.h"
#include "../src/meteradapter.h"
#include "../src/ma_admin.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

/* ---- stubs ---------------------------------------------------------------- */
meter_state_t meter_state;
static float g_flow = NAN;
void meteradapter_on_flow(float w) { g_flow = w; }
static long g_now;
static long pulse_clock(void) { return g_now; }
int zwave_own_driver(void) { return 1; }
int zwave_read_status(zwave_node_t * out, int max) { return zwave_own_read_status(out, max); }
static ma_info_t g_set;
static int g_set_calls;
void ma_own_set_info(const ma_info_t * in) { g_set = *in; g_set_calls++; }

static const char * NODES =
    "{\"nodes\":[{\"node\":4,\"uuid\":\"zw-d48b470e-004\",\"name\":\"Z-Wave Node 4\",\"generic\":49,"
    "\"specific\":1,\"listening\":1,\"state\":-1,\"power_w\":399.0,\"has_meter\":1,\"meter_adapter\":1},"
    "{\"node\":5,\"uuid\":\"zw-d48b470e-005\",\"name\":\"Qubino\",\"generic\":49,"
    "\"specific\":1,\"listening\":1,\"state\":-1,\"power_w\":null,\"has_meter\":0,\"meter_adapter\":0},"
    "{\"node\":10,\"uuid\":\"5150f4f8-d2bf-470f-b995-b5775f67fe65\",\"name\":\"Wasmachine\",\"generic\":16,"
    "\"specific\":1,\"listening\":1,\"state\":1,\"power_w\":0.0,\"has_meter\":1,\"meter_adapter\":0}]}";
static const char * METERS =
    "{\"readings\":[{\"node\":4,\"ep\":4,\"type\":\"electric\",\"rate\":\"import\",\"unit\":\"kWh\",\"value\":7587.046,\"age_s\":3},"
    "{\"node\":4,\"ep\":4,\"type\":\"electric\",\"rate\":\"import\",\"unit\":\"W\",\"value\":399.000,\"age_s\":3},"
    "{\"node\":4,\"ep\":6,\"type\":\"electric\",\"rate\":\"import\",\"unit\":\"kWh\",\"value\":7499.868,\"age_s\":3},"
    "{\"node\":4,\"ep\":1,\"type\":\"gas\",\"rate\":\"import\",\"unit\":\"m3\",\"value\":9482.591,\"age_s\":3},"
    "{\"node\":10,\"ep\":0,\"type\":\"electric\",\"rate\":\"import\",\"unit\":\"kWh\",\"value\":68.260,\"age_s\":30}]}";
static const char * MGMT = "{\"mode\":\"none\",\"result\":\"ok\",\"node\":4}";

/* a driver that knows the adapter (a v3 like .18, freetoon_zwave/zwave_api.c's
 * format): the readings labelled by role / tariff, solar and heat included */
static const char * METERS_V3 =
    "{\"readings\":[{\"node\":4,\"ep\":4,\"type\":\"electric\",\"rate\":\"import\",\"unit\":\"kWh\",\"value\":7587.046,\"age_s\":3,\"role\":\"elec\",\"tariff\":\"normal\",\"raw\":7587.046},"
    "{\"node\":4,\"ep\":4,\"type\":\"electric\",\"rate\":\"import\",\"unit\":\"W\",\"value\":399.000,\"age_s\":3,\"role\":\"elec\",\"tariff\":\"normal\",\"raw\":399.000},"
    "{\"node\":4,\"ep\":6,\"type\":\"electric\",\"rate\":\"import\",\"unit\":\"kWh\",\"value\":7499.868,\"age_s\":3,\"role\":\"elec\",\"tariff\":\"low\",\"raw\":7499.868},"
    "{\"node\":4,\"ep\":5,\"type\":\"electric\",\"rate\":\"export\",\"unit\":\"kWh\",\"value\":12.500,\"age_s\":3,\"role\":\"elec\",\"tariff\":\"normal\",\"raw\":12.500},"
    "{\"node\":4,\"ep\":7,\"type\":\"electric\",\"rate\":\"export\",\"unit\":\"W\",\"value\":0.000,\"age_s\":3,\"role\":\"elec\",\"tariff\":\"low\",\"raw\":0.000},"
    "{\"node\":4,\"ep\":3,\"type\":\"electric\",\"rate\":\"export\",\"unit\":\"W\",\"value\":850.000,\"age_s\":3,\"role\":\"solar\",\"tariff\":\"\",\"raw\":850.000},"
    "{\"node\":4,\"ep\":1,\"type\":\"gas\",\"rate\":\"import\",\"unit\":\"m3\",\"value\":7902.159,\"age_s\":3,\"role\":\"gas\",\"tariff\":\"\",\"raw\":9482.591},"
    "{\"node\":4,\"ep\":8,\"type\":\"heat\",\"rate\":\"import\",\"unit\":\"kWh\",\"value\":321.000,\"age_s\":3,\"role\":\"heat\",\"tariff\":\"\",\"raw\":321.000}"
    "],\"meter_node\":4,\"model\":\"v3\"}";
static const char * MA_CONFIG =
    "{\"node\":4,\"model\":\"v3\",\"mfr_id\":304,\"prod_type\":2,\"prod_id\":0,"
    "\"params\":[{\"param\":1,\"size\":1,\"value\":1},{\"param\":2,\"size\":4,\"value\":400},{\"param\":3,\"size\":1,\"value\":2},"
    "{\"param\":4,\"size\":4,\"value\":4000},{\"param\":5,\"size\":1,\"value\":1}],"
    "\"sensors\":[\"p1Elec\",\"analogGas\",\"analogSolar\"],"
    "\"caps\":[\"p1Elec\",\"analogElec\",\"laserElec\",\"p1Gas\",\"analogGas\",\"analogHeat\",\"analogSolar\"],"
    "\"in1_divider\":1000,\"gas_divider\":120,\"gas_divider_type\":11,\"gas_factor\":0.833333}";
static const char * MA_SET =
    "{\"ok\":0,\"err\":\"laser and the smart meter share the digital port\",\"node\":4,\"model\":\"v3\",\"mfr_id\":304,"
    "\"prod_type\":2,\"prod_id\":0,\"params\":[],\"sensors\":[],\"caps\":[],\"in1_divider\":null,"
    "\"gas_divider\":100,\"gas_divider_type\":10,\"gas_factor\":1}";

static char g_last_url[256];
int http_fetch_to(const char * url, char * out, size_t n, int timeout_s) {
    (void)timeout_s;
    if (!strstr(url, "/nodes")) snprintf(g_last_url, sizeof g_last_url, "%s", url);
    const char * body = strstr(url, "/nodes") ? NODES : strstr(url, "/meters") ? METERS :
                        strstr(url, "/ma_config?") ? MA_SET : strstr(url, "/ma_config") ? MA_CONFIG :
                        strstr(url, "/mgmt") ? MGMT : (strstr(url, "/include") || strstr(url, "/rename")) ? "{\"ok\":1}" : NULL;
    if (!body) return -1;
    snprintf(out, n, "%s", body);
    return 0;
}

/* meteradapter_own.c's screen status (not in a header) */
void meteradapter_own_info(const zwave_node_t * nodes, int nn, const own_reading_t * r, int n,
                           const own_ma_t * ma, ma_info_t * out);

int main(void) {
    /* the node list: the meter adapter under hdrv_zwave's type name */
    zwave_node_t st[ZWAVE_NODE_MAX];
    int nn = zwave_read_status(st, ZWAVE_NODE_MAX);
    CHECK(nn == 3);
    CHECK(st[0].node_id == 4 && !strcmp(st[0].type, "HAE_METER_v2") && fabsf(st[0].power_w - 399.0f) < 0.01f);
    CHECK(!strcmp(st[1].type, "METER"));                      /* another meter: not the adapter */
    CHECK(!strcmp(st[2].type, "SWITCH_BINARY") && !strcmp(st[2].cc, "25") && st[2].state == 1);
    CHECK(!strcmp(st[2].name, "Wasmachine"));

    /* the readings into meter_state */
    own_reading_t rd[16];
    int n = meteradapter_own_parse(METERS, rd, 16);
    CHECK(n == 5);
    CHECK(meteradapter_own_apply(rd, n) == 1);
    CHECK(fabs(meter_state.reading_elec_normal_wh - 7587046.0) < 0.5);
    CHECK(fabs(meter_state.reading_elec_low_wh - 7499868.0) < 0.5);
    CHECK(fabs(meter_state.reading_gas_l - 9482591.0) < 0.5);
    CHECK(fabsf(g_flow - 399.0f) < 0.01f);

    /* an adapter like .24's (2026-12-09): export on 4 / 6 - not taken as the
     * tariff counters; analog electricity on endpoint 2 */
    {
        own_reading_t r24[3];
        memset(r24, 0, sizeof r24);
        r24[0].node = 6; r24[0].ep = 4; snprintf(r24[0].type, sizeof r24[0].type, "electric");
        snprintf(r24[0].rate, sizeof r24[0].rate, "export"); snprintf(r24[0].unit, sizeof r24[0].unit, "kWh");
        r24[0].value = 12.0;
        r24[1] = r24[0]; r24[1].ep = 2; snprintf(r24[1].rate, sizeof r24[1].rate, "import"); r24[1].value = 345.678;
        r24[2] = r24[1]; snprintf(r24[2].unit, sizeof r24[2].unit, "W"); r24[2].value = 250.0;
        meter_state.reading_elec_normal_wh = -1;
        g_flow = NAN;
        CHECK(meteradapter_own_apply(r24, 1) == 0 && meter_state.reading_elec_normal_wh < 0);
        CHECK(meteradapter_own_apply(r24, 3) == 1);
        CHECK(fabs(meter_state.reading_elec_normal_wh - 345678.0) < 0.5 && fabsf(g_flow - 250.0f) < 0.01f);
    }

    /* the Meetadapters screen's status */
    ma_info_t inf;
    meteradapter_own_info(st, nn, rd, n, NULL, &inf);
    CHECK(inf.n == 1 && !strcmp(inf.dev[0].uuid, "zw-d48b470e-004"));
    CHECK(inf.dev[0].ident[0] == 0);                         /* default name: the screen says "Meetadapter" */
    CHECK(inf.dev[0].dev_status == 2 && inf.dev[0].n_usage == 2);
    CHECK(!strcmp(inf.dev[0].usage[0].type, "elec") && inf.dev[0].usage[0].measure == -1);
    CHECK(!strcmp(inf.dev[0].usage[1].type, "gas"));
    rd[0].age_s = rd[1].age_s = rd[2].age_s = rd[3].age_s = 4000;   /* stale: not connected */
    meteradapter_own_info(st, nn, rd, n, NULL, &inf);
    CHECK(inf.dev[0].dev_status == 1);
    meteradapter_own_info(st, 2, rd, 0, NULL, &inf);         /* no readings at all */
    CHECK(inf.n == 1 && inf.dev[0].dev_status == 1 && inf.dev[0].n_usage == 0);
    meteradapter_own_info(st + 2, 1, rd, n, NULL, &inf);     /* only a plug: no adapter */
    CHECK(inf.n == 0);

    /* a driver that knows the model: readings by role (import / export by the
     * rate, the tariff from the layout), solar, heat, gas already divided */
    {
        own_reading_t r3[16];
        int n3 = meteradapter_own_parse(METERS_V3, r3, 16);
        CHECK(n3 == 8);
        CHECK(!strcmp(r3[0].role, "elec") && !strcmp(r3[0].tariff, "normal") && !strcmp(r3[5].role, "solar"));
        CHECK(!strcmp(r3[7].type, "heat") && !strcmp(r3[7].role, "heat"));
        memset(&meter_state, 0, sizeof meter_state);
        g_flow = NAN;
        CHECK(meteradapter_own_apply(r3, n3) == 1);
        CHECK(fabs(meter_state.reading_elec_normal_wh - 7587046.0) < 0.5);
        CHECK(fabs(meter_state.reading_elec_low_wh - 7499868.0) < 0.5);
        CHECK(fabs(meter_state.reading_prod_normal_wh - 12500.0) < 0.5);
        CHECK(fabs(meter_state.reading_gas_l - 7902159.0) < 0.5);       /* the driver's divided m3 */
        CHECK(fabsf(g_flow - 399.0f) < 0.01f);                            /* 399 import - 0 export */
        CHECK(fabsf(meter_state.solar_w - 850.0f) < 0.01f && meter_state.solar_at > 0);
        CHECK(fabsf(meter_state.house_w - 1249.0f) < 0.01f && meter_state.house_at > 0);
        CHECK(fabs(meter_state.heat_kwh - 321.0) < 1e-9 && meter_state.heat_at > 0);
        /* old readings: a counter is still the last meter reading (the low
         * tariff in the day, .18 2026-12-17), a power value is not "now" */
        {
            own_reading_t r4[16];
            memcpy(r4, r3, sizeof r4);
            r4[2].age_s = 7000;                          /* low tariff kWh, hours old */
            r4[1].age_s = 7000;                          /* normal tariff W, hours old */
            r4[7].age_s = 7000;                          /* heat kWh */
            memset(&meter_state, 0, sizeof meter_state);
            g_flow = NAN;
            CHECK(meteradapter_own_apply(r4, n3) == 1);
            CHECK(fabs(meter_state.reading_elec_low_wh - 7499868.0) < 0.5);
            CHECK(fabsf(g_flow - 0.0f) < 0.01f);                         /* the old 399 W left out */
            CHECK(fabs(meter_state.heat_kwh - 321.0) < 1e-9 &&
                  meter_state.heat_at > 0 && meter_state.heat_at <= (long)time(NULL) - 6999);
        }
        /* a v2 like .24: export on 4 / 6 is production, not consumption */
        own_reading_t r2[2];
        memset(r2, 0, sizeof r2);
        r2[0].node = 6; r2[0].ep = 4;
        snprintf(r2[0].type, sizeof r2[0].type, "electric"); snprintf(r2[0].rate, sizeof r2[0].rate, "export");
        snprintf(r2[0].unit, sizeof r2[0].unit, "kWh"); snprintf(r2[0].role, sizeof r2[0].role, "elec");
        snprintf(r2[0].tariff, sizeof r2[0].tariff, "normal");
        r2[0].value = 12.0;
        r2[1] = r2[0]; r2[1].ep = 1; r2[1].value = 3.5;
        snprintf(r2[1].type, sizeof r2[1].type, "water"); snprintf(r2[1].rate, sizeof r2[1].rate, "import");
        snprintf(r2[1].unit, sizeof r2[1].unit, "m3"); snprintf(r2[1].role, sizeof r2[1].role, "water");
        memset(&meter_state, 0, sizeof meter_state);
        meter_state.reading_elec_normal_wh = -1;
        CHECK(meteradapter_own_apply(r2, 2) == 1);
        CHECK(meter_state.reading_elec_normal_wh < 0 && fabs(meter_state.reading_prod_normal_wh - 12000.0) < 0.5);
        CHECK(fabs(meter_state.water_m3 - 3.5) < 1e-9 && meter_state.water_at > 0);

        /* /ma_config: the model's capabilities and the sensors set */
        own_ma_t ma;
        CHECK(meteradapter_own_ma(NULL, &ma, 3) == 0);
        CHECK(!strcmp(g_last_url, "http://127.0.0.1:10082/ma_config"));
        CHECK(ma.node == 4 && !strcmp(ma.model, "v3") && ma.ok == -1);
        CHECK(ma.nsens == 3 && !strcmp(ma.sens[1], "analogGas") && ma.ncaps == 7 && !strcmp(ma.caps[2], "laserElec"));
        CHECK(ma.in1_divider == 1000 && ma.gas_divider == 120 && ma.gas_divider_type == 11);
        /* the screen's status from it: what is measured how, the pulse settings */
        meteradapter_own_info(st, nn, r3, n3, &ma, &inf);
        CHECK(inf.n == 1 && inf.dev[0].n_usage == 3);
        CHECK(!strcmp(inf.dev[0].usage[0].type, "elec") && inf.dev[0].usage[0].measure == 1);
        CHECK(!strcmp(inf.dev[0].usage[1].type, "gas") && inf.dev[0].usage[1].measure == 0 &&
              inf.dev[0].usage[1].divider == 120 && inf.dev[0].usage[1].divider_type == 11);
        CHECK(!strcmp(inf.dev[0].usage[2].type, "solar") && inf.dev[0].usage[2].measure == 0 &&
              inf.dev[0].usage[2].divider == 1000 && inf.dev[0].usage[2].divider_type == 0);
        /* a set the driver refused: ok 0 with its reason */
        CHECK(meteradapter_own_ma("sensors=laserElec,p1Gas", &ma, 3) == 0);
        CHECK(strstr(g_last_url, "/ma_config?sensors=laserElec,p1Gas") != NULL);
        CHECK(ma.ok == 0 && strstr(ma.err, "digital port") && ma.nsens == 0 && ma.in1_divider < 0);
        /* the model not known: no capabilities, the status as before */
        CHECK(meteradapter_own_parse_ma("{\"node\":4,\"model\":\"\",\"params\":[],\"sensors\":[],\"caps\":[]}", &ma) == 0);
        CHECK(ma.model[0] == 0 && ma.ncaps == 0);
        meteradapter_own_info(st, nn, rd, n, &ma, &inf);
        CHECK(inf.dev[0].n_usage == 2 && inf.dev[0].usage[0].measure == -1);
        CHECK(meteradapter_own_parse_ma("garbage", &ma) == -1);
    }

    /* add through the driver: "added", with the adapter's uuid and type */
    CHECK(zwave_own_mgmt(1, 1) == 0);
    char s[24], u[48], t[48];
    CHECK(zwave_own_mgmt_result(s, sizeof s, u, sizeof u, t, sizeof t) == 1);
    CHECK(!strcmp(s, "added") && !strcmp(u, "zw-d48b470e-004") && !strcmp(t, "HAE_METER_v2"));

    /* a plug taken over from hdrv_zwave keeps hdrv_zwave's uuid: the node
     * comes from the list, not from the uuid's last part */
    CHECK(!strcmp(st[2].uuid, "5150f4f8-d2bf-470f-b995-b5775f67fe65"));
    CHECK(zwave_own_rename("5150f4f8-d2bf-470f-b995-b5775f67fe65", "Kerstboom") == 0);
    CHECK(strstr(g_last_url, "/rename?node=10&name=Kerstboom") != NULL);
    CHECK(zwave_own_rename("c8802e2c-832d-4739-b6be-000000000012", "x") == -1);   /* unknown: no guess */
    CHECK(zwave_own_rename("zw-d48b470e-004", "Meter") == 0 && strstr(g_last_url, "node=4&"));

    /* a pulse meter on the analog input (v3, input 1 = elec): only a counter, no power. The power comes
     * from the counter's rise: 500 W at 1000 pulses per kWh is a pulse every 7.2 s, the adapter reports
     * every 10 s. With no pulses for 10 minutes: 0 W. An adapter that does give W wins. */
    {
        meteradapter_own_set_clock(pulse_clock);
        own_reading_t pr[2];
        memset(pr, 0, sizeof pr);
        pr[0].node = 4; pr[0].ep = 2;
        snprintf(pr[0].type, sizeof pr[0].type, "electric"); snprintf(pr[0].rate, sizeof pr[0].rate, "import");
        snprintf(pr[0].unit, sizeof pr[0].unit, "kWh"); snprintf(pr[0].role, sizeof pr[0].role, "elec_analog");
        g_flow = NAN;
        for (g_now = 1000; g_now <= 1300; g_now += 10) {
            pr[0].value = 4321.0 + floor((double)(g_now - 1000) / 7.2) * 0.001;
            memset(&meter_state, 0, sizeof meter_state);
            CHECK(meteradapter_own_apply(pr, 1) == 1);
            if (g_now == 1020) CHECK(isnan(g_flow));         /* 20 s of history: not yet */
        }
        CHECK(!isnan(g_flow) && fabs(g_flow - 500.0) < 60.0);
        CHECK(fabs(meter_state.reading_elec_normal_wh - pr[0].value * 1000.0) < 0.5);
        double last = pr[0].value;
        for (; g_now <= 2000; g_now += 10) { pr[0].value = last; meteradapter_own_apply(pr, 1); }
        CHECK(fabs(g_flow) < 0.5);                            /* no pulse for over 10 minutes */
        /* the same with power from the adapter: that one is used */
        pr[1] = pr[0]; snprintf(pr[1].unit, sizeof pr[1].unit, "W"); pr[1].value = 777.0;
        g_now += 10;
        meteradapter_own_apply(pr, 2);
        CHECK(fabs(g_flow - 777.0) < 0.5);
        /* an input that is on with nothing connected (.18, next to a smart meter): 0.000 kWh and 0 W. Heard
         * before the smart meter's first report it must not become the meter's reading. */
        pr[0].value = 0.0; pr[1].value = 0.0;
        g_flow = NAN;
        meter_state.reading_elec_normal_wh = 7733164.0;
        g_now += 10;
        CHECK(meteradapter_own_apply(pr, 2) == 0);
        CHECK(isnan(g_flow) && fabs(meter_state.reading_elec_normal_wh - 7733164.0) < 0.5);
        /* the user's v3 with only a pulse meter (750.896 kWh, 385 W; capture 24 Dec): the smart meter's endpoints, asked at
         * the driver's start, read 0. Just after the start and 11 minutes later, with and without the driver's labels. */
        for (int k = 0; k < 4; k++) {
            static const struct { int ep; const char * unit, * role, * tariff; double v; } Z[] = {
                { 4, "kWh", "elec", "normal", 0 }, { 4, "W", "elec", "normal", 0 }, { 6, "kWh", "elec", "low", 0 }, { 6, "W", "elec", "low", 0 },
                { 2, "kWh", "elec_analog", "", 750.896 }, { 2, "W", "elec_analog", "", 385 } };
            own_reading_t z[6];
            memset(z, 0, sizeof z);
            for (int i = 0; i < 6; i++) {
                z[i].node = 3; z[i].ep = Z[i].ep; z[i].value = Z[i].v; z[i].age_s = i < 4 && (k & 1) ? 660 : 3;
                snprintf(z[i].type, sizeof z[i].type, "electric"); snprintf(z[i].rate, sizeof z[i].rate, "import");
                snprintf(z[i].unit, sizeof z[i].unit, "%s", Z[i].unit);
                if (k < 2) { snprintf(z[i].role, sizeof z[i].role, "%s", Z[i].role); snprintf(z[i].tariff, sizeof z[i].tariff, "%s", Z[i].tariff); }
            }
            memset(&meter_state, 0, sizeof meter_state);
            g_flow = NAN;
            CHECK(meteradapter_own_apply(z, 6) == 1);
            CHECK(fabs(g_flow - 385.0) < 0.5 && fabs(meter_state.reading_elec_normal_wh - 750896.0) < 0.5);
            /* a smart meter that counts wins over what is left on the analog input */
            z[2].value = 7499.868; z[3].value = 612; z[3].age_s = 3;
            CHECK(meteradapter_own_apply(z, 6) == 1);
            CHECK(fabs(g_flow - 612.0) < 0.5 && fabs(meter_state.reading_elec_low_wh - 7499868.0) < 0.5);
        }
        meteradapter_own_set_clock(NULL);
    }

    printf("zwave_own_test: %s (%d failures)\n", fails ? "FAILED" : "ALL OK", fails);
    return fails != 0;
}
