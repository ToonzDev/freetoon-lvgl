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

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

/* ---- stubs ---------------------------------------------------------------- */
meter_state_t meter_state;
static float g_flow = NAN;
void meteradapter_on_flow(float w) { g_flow = w; }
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

static char g_last_url[256];
int http_fetch_to(const char * url, char * out, size_t n, int timeout_s) {
    (void)timeout_s;
    if (!strstr(url, "/nodes")) snprintf(g_last_url, sizeof g_last_url, "%s", url);
    const char * body = strstr(url, "/nodes") ? NODES : strstr(url, "/meters") ? METERS :
                        strstr(url, "/mgmt") ? MGMT : (strstr(url, "/include") || strstr(url, "/rename")) ? "{\"ok\":1}" : NULL;
    if (!body) return -1;
    snprintf(out, n, "%s", body);
    return 0;
}

/* meteradapter_own.c's own types and helpers (not in a header) */
typedef struct { int node, ep; char type[12], rate[8], unit[8]; double value; long age_s; } own_reading_t;
int meteradapter_own_parse(const char * json, own_reading_t * out, int max);
int meteradapter_own_apply(const own_reading_t * r, int n);
void meteradapter_own_info(const zwave_node_t * nodes, int nn, const own_reading_t * r, int n, ma_info_t * out);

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
    meteradapter_own_info(st, nn, rd, n, &inf);
    CHECK(inf.n == 1 && !strcmp(inf.dev[0].uuid, "zw-d48b470e-004"));
    CHECK(inf.dev[0].ident[0] == 0);                         /* default name: the screen says "Meetadapter" */
    CHECK(inf.dev[0].dev_status == 2 && inf.dev[0].n_usage == 2);
    CHECK(!strcmp(inf.dev[0].usage[0].type, "elec") && inf.dev[0].usage[0].measure == -1);
    CHECK(!strcmp(inf.dev[0].usage[1].type, "gas"));
    rd[0].age_s = rd[1].age_s = rd[2].age_s = rd[3].age_s = 4000;   /* stale: not connected */
    meteradapter_own_info(st, nn, rd, n, &inf);
    CHECK(inf.dev[0].dev_status == 1);
    meteradapter_own_info(st, 2, rd, 0, &inf);               /* no readings at all */
    CHECK(inf.n == 1 && inf.dev[0].dev_status == 1 && inf.dev[0].n_usage == 0);
    meteradapter_own_info(st + 2, 1, rd, n, &inf);           /* only a plug: no adapter */
    CHECK(inf.n == 0);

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

    printf("zwave_own_test: %s (%d failures)\n", fails ? "FAILED" : "ALL OK", fails);
    return fails != 0;
}
