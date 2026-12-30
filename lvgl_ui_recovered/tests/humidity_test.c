/* Host test of sensors.c: one humidity source at a time.  make test-humidity */
#include "../src/sensors.h"
#include "../src/boxtalk.h"
#include <stdio.h>
#include <string.h>
#include <time.h>
#undef fopen
toon_state_t toon_state;
static long g_now = 1000;
static int g_no_file;
static const char * g_xml;
/* the config file on the Toon */
FILE * fopen_test(const char * p, const char * m) { (void)p; (void)m; return g_no_file ? NULL : fmemopen((void *)g_xml, strlen(g_xml), "r"); }
int clock_gettime(clockid_t c, struct timespec * t) { (void)c; t->tv_sec = g_now; t->tv_nsec = 0; return 0; }
static int fails, checks;
#define CHECK(c, what) do { checks++; if (!(c)) { fails++; printf("FAIL line %d: %s (%.1f)\n", __LINE__, what, toon_state.humidity); } } while (0)
#define IS(v) (toon_state.humidity > (v) - 0.05f && toon_state.humidity < (v) + 0.05f)

static const char XML[] =
    "<Config><sysConfig><locale>nl_NL</locale></sysConfig>\n"
    "<device>\n <package>hdrv_sensory</package>\n <uuid>11111111-aaaa</uuid>\n <type>temperatureHumidityPrimary</type></device>\n"
    "<device>\n <package>hdrv_sensory</package>\n <uuid>22222222-bbbb</uuid>\n <type>temperatureHumidityAmbient</type></device>\n"
    "<device><type>vocSensor</type></device><device><uuid>33333333-cccc</uuid><type>other</type></device></Config>";

int main(void) {
    char u[64] = "";
    CHECK(sensors_device_uuid(XML, "temperatureHumidityAmbient", u, sizeof u) == 0 && !strcmp(u, "22222222-bbbb"), "ambient");
    CHECK(sensors_device_uuid(XML, "temperatureHumidityPrimary", u, sizeof u) == 0 && !strcmp(u, "11111111-aaaa"), "chip");
    CHECK(sensors_device_uuid(XML, "vocSensor", u, sizeof u) != 0, "a device without uuid does not take its neighbour's");
    CHECK(sensors_device_uuid(XML, "nothere", u, sizeof u) != 0 && sensors_device_uuid("", "x", u, sizeof u) != 0, "not there");
    CHECK(sensors_device_uuid(XML, "other", u, 8) != 0, "no room for it");

    /* the arithmetic: measured on .16 (chip 24.9 C and 45.2 %, room 21.5 C) */
    float h = sensors_restate_humidity(45.2f, 24.9f, 21.5f);
    CHECK(h > 55.0f && h < 56.0f, "restated for the room");
    CHECK(sensors_restate_humidity(45.0f, 21.0f, 21.0f) == 45.0f, "same temperature, same humidity");
    CHECK(sensors_restate_humidity(95.0f, 30.0f, 20.0f) == 100.0f, "never above 100");
    CHECK(sensors_restate_humidity(45.0f, 0.0f, 21.0f) == 0 && sensors_restate_humidity(45.0f, 25.0f, 0.0f) == 0
          && sensors_restate_humidity(45.0f, 45.0f, 20.0f) == 0, "temperatures not there or impossible");

    sensors_humidity(51.0f, HUM_OUTSIDE, "mqtt");      CHECK(IS(51.0f), "no sensor: the outside value");
    sensors_humidity(47.0f, HUM_CHIP, "chip");         CHECK(IS(47.0f), "only a chip so far");
    sensors_humidity(51.0f, HUM_OUTSIDE, "mqtt");      CHECK(IS(47.0f), "outside never replaces a sensor");
    sensors_humidity(58.0f, HUM_ROOM, "room");         CHECK(IS(58.0f), "the room estimate wins");
    for (int i = 0; i < 50; i++) {                     /* the report: all of them take turns */
        g_now += 10;
        sensors_humidity(47.0f, HUM_CHIP, "chip");           CHECK(IS(58.0f), "chip ignored");
        sensors_humidity(44.0f, HUM_CHIP, "chip2");          CHECK(IS(58.0f), "second chip ignored");
        sensors_humidity(50.0f, HUM_THERMOSTAT, "therm");    CHECK(IS(58.0f), "thermostat ignored");
        if (i % 5 == 0) sensors_humidity(58.0f, HUM_ROOM, "room");
    }
    sensors_humidity(0.0f, HUM_ROOM, "room"); sensors_humidity(120.0f, HUM_ROOM, "room"); CHECK(IS(58.0f), "nonsense ignored");
    g_now += HUM_GONE_S + 60;
    sensors_humidity(50.0f, HUM_THERMOSTAT, "therm");  CHECK(IS(50.0f), "room silent: the next best");
    sensors_humidity(47.0f, HUM_CHIP, "chip");         CHECK(IS(50.0f), "and not the chip");
    sensors_humidity(59.0f, HUM_ROOM, "room");         CHECK(IS(59.0f), "room back at once");

    /* hdrv_sensory's notifies, as recorded on .16 with the original firmware */
    g_xml = XML; g_now += HUM_GONE_S + 60;
    const char * prim = "11111111-aaaa", * comp = "44444444-dddd";
    toon_state.indoor_temp = 0;
    sensors_chip_humidity(comp, 35.7f); sensors_chip_humidity(prim, 45.2f);
    sensors_humidity(45.0f, HUM_THERMOSTAT, "therm");  CHECK(IS(45.0f), "no temperatures yet: Eneco's value");
    sensors_chip_temp(comp, 29.2f); sensors_chip_humidity(prim, 45.2f); CHECK(IS(45.0f), "the other chip's temperature does not count");
    toon_state.indoor_temp = 21.5f; sensors_chip_temp(prim, 24.9f);
    sensors_chip_humidity(prim, 45.2f);                CHECK(toon_state.humidity > 55.0f && toon_state.humidity < 56.0f, "for the room");
    float lo = 100, hi = 0;
    for (int i = 0; i < 200; i++) {
        g_now += 5;
        sensors_chip_temp(prim, 24.9f + (i % 3 - 1) * 0.02f); sensors_chip_temp(comp, 29.2f);
        sensors_chip_humidity(prim, 45.2f + (i % 2 ? 0.04f : -0.04f)); sensors_chip_humidity(comp, 35.7f);
        if (i % 12 == 0) sensors_humidity(45.0f, HUM_THERMOSTAT, "therm");
        if (toon_state.humidity < lo) lo = toon_state.humidity;
        if (toon_state.humidity > hi) hi = toon_state.humidity;
    }
    CHECK(hi - lo < 0.2f, "steady");
    printf("humidity: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
