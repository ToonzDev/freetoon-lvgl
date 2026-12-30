/* Host test of setpoint_hold.c with the real ReToon bridge (backlog #151): quick taps on + while the reports of
 * earlier taps still come in.   make test-setpoint-hold */
#include <math.h>
#include <stdio.h>
#include <string.h>
static long long now = 1000000;
#define SETPOINT_NOW_MS() now
#include "../src/setpoint_hold.c"
#include "../src/retoon_bridge.c"

toon_state_t toon_state;
void boxtalk_lock(void) {}
void boxtalk_unlock(void) {}
void boxtalk_set_water_pressure_live(float bar) { (void)bar; }
void canonical_state_notify(uint32_t mask) { (void)mask; }
void sensors_humidity(float pct, int rank, const char * src) { (void)pct; (void)rank; (void)src; }
void sensors_chip_temp(const char * uuid, float t) { (void)uuid; (void)t; }
void sensors_chip_humidity(const char * uuid, float pct) { (void)uuid; (void)pct; }

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define SHOWN(v, what) CHECK(fabsf(toon_state.setpoint - (v)) < 0.01f, "%s: %.2f, not %.2f", what, toon_state.setpoint, (double)(v))

/* what toon-boilerd reports */
static void report(double target, int hold) {
    char js[160];
    snprintf(js, sizeof js, "{\"hvac\":\"heat\",\"target\":%.1f,\"program\":1,\"program_enabled\":1,\"hold\":%d}", target, hold);
    retoon_bridge_feed("retoon/boiler", js);
}
static void tap(float step) {        /* thermostat_setpoint_increase / _decrease */
    g_qn = 0;                        /* the bridge sent the ones before */
    retoon_set_setpoint(toon_state.setpoint + step);
}
/* the last command sent; the queue is emptied as the bridge does */
static const char * sent(void) {
    static char last[200];
    snprintf(last, sizeof last, "%s", g_qn ? g_q[g_qn - 1] : "");
    g_qn = 0;
    return last;
}
static void later(int ms) { now += ms; setpoint_tick(); }

int main(void) {
    setenv("RETOON_THERMOSTAT_JSON", "/nonexistent", 1);
    report(21.0, 0);
    SHOWN(21.0f, "the first report shows at once");

    /* the log of 2026-12-29: seven taps in a second; the report of the second one came in after the fifth */
    for (int i = 0; i < 5; i++) { tap(0.5f); later(120); }
    report(21.5, 1); report(22.0, 1);
    SHOWN(23.5f, "an older report does not take steps back");
    tap(0.5f); tap(0.5f);
    const char * s = sent();
    CHECK(!strcmp(s, "@freetoon target 24.5"), "seven taps from 21.0 end at 24.5, sent \"%s\"", s);
    SHOWN(24.5f, "and the screen shows it");
    report(23.5, 1); report(24.5, 1);
    later(SETPOINT_HOLD_MS);
    SHOWN(24.5f, "it stays when the time is over");

    /* up, down, up: the report of the first tap has the value of the last one */
    tap(0.5f); tap(-0.5f); tap(0.5f);
    report(25.0, 1); report(24.5, 1);
    SHOWN(25.0f, "a report with the same value is not the end of it");
    report(25.0, 1);
    later(SETPOINT_HOLD_MS);
    SHOWN(25.0f, "up, down, up");

    /* changed elsewhere: at once when nothing was tapped, after the hold when something was */
    report(19.0, 1);
    SHOWN(19.0f, "changed on the web page");
    tap(0.5f); report(19.5, 1); report(17.0, 1);
    later(SETPOINT_HOLD_MS - 1);
    SHOWN(19.5f, "our own tap first");
    later(1);
    SHOWN(17.0f, "then the change made elsewhere, without a new report");

    /* the thermostat refuses, or says nothing */
    tap(0.5f); report(17.0, 1); later(SETPOINT_HOLD_MS);
    SHOWN(17.0f, "refused: back to what the thermostat has");
    tap(0.5f); later(SETPOINT_HOLD_MS + 1000);
    SHOWN(17.5f, "no report: our own value stays");
    report(17.0, 1);
    SHOWN(17.0f, "until the next report");

    /* back to the program: its temperature comes from the thermostat, straight away */
    tap(0.5f);
    CHECK(retoon_resume_schedule() == 0, "resume");
    report(20.0, 0);
    SHOWN(20.0f, "back to the program");

    /* a preset: its temperature counts as our own (thermostat.json) */
    g_pc[1] = 1950; g_pc_mtime = 0;
    tap(0.5f); toon_state.active_state = 0;
    CHECK(retoon_set_program(1) == 0, "preset");
    report(20.5, 1);
    SHOWN(19.5f, "a preset right after a tap");
    report(19.5, 1); later(SETPOINT_HOLD_MS);
    SHOWN(19.5f, "the preset's temperature");

    /* a preset whose temperature is not known: the thermostat tells */
    g_pc[2] = -1;
    tap(0.5f);
    CHECK(retoon_set_program(2) == 0, "preset without a temperature");
    report(15.0, 1);
    SHOWN(15.0f, "its temperature from the thermostat");

    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
