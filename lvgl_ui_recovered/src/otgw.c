/*
 * otgw.c — OpenTherm Gateway telemetry poller.
 *
 * In "off" OT-bridge mode happ_thermstat talks directly to the keteladapter
 * and publishes CH pressure + setpoint over BoxTalk, but NOT the boiler
 * flow/return temps (those came from the quby_bridge proxy's frame-sniffing,
 * which is fragile and breaks happ's serial timing). The OTGW reads the same
 * boiler over OpenTherm and exposes everything reliably over HTTP, so we fill
 * the remaining boiler-card fields straight from it — read-only, robust, and
 * without the proxy. Water pressure is written too, as a second live source
 * next to happ's (same OT data). Callers don't start it in client mode, and
 * it never starts on ReToon (toon-boilerd owns the boiler there).
 */
#define _GNU_SOURCE
#include "boxtalk.h"          /* toon_state */
#include "settings.h"
#include "otgw_api.h"
#include "platform.h"         /* platform_is_retoon */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void poll_otgw(void) {
    if (!settings.otgw_host[0]) return;
    static otgw_snap_t snap;                       /* v2, v1 or v0: otgw_api.c reads whichever the firmware speaks */
    static int logged_api = -1;
    int rc = otgw_fetch(settings.otgw_host, &snap);
    static int logged_noapi = 0;                   /* once, not every 20 s */
    if (rc != OTGW_OK) {
        if (rc == OTGW_NO_API && !logged_noapi++) fprintf(stderr, "[otgw] %s answers, but not with an otmonitor (API v2, v1 and v0 tried)\n", settings.otgw_host);
        return;
    }
    logged_noapi = 0;
    if (snap.api != logged_api) { logged_api = snap.api; fprintf(stderr, "[otgw] using API v%d (%d fields)\n", snap.api, snap.n); }

    float f;
    /* Boiler flow (supply) water temp — OT ID 25. happ doesn't surface this in
     * off mode; OTGW does. (boxtalk.h: boiler_out_temp = flow, boiler_in_temp = return) */
    if (otgw_num(&snap, "boilertemperature", &f) && f > 0) toon_state.boiler_out_temp = f;
    /* Return water temp — OT ID 28 (often 0: many boilers don't report it). */
    if (otgw_num(&snap, "returnwatertemperature", &f) && f > 0) toon_state.boiler_in_temp = f;
    /* Modulation + flame come from the boiler too ("On" in v0/v1, "ON" in v2). */
    if (otgw_num(&snap, "relmodlevel", &f) && f >= 0) toon_state.modulation_level = f;
    int flame = otgw_on(&snap, "flamestatus");
    if (flame >= 0) toon_state.burner_on = flame;
    /* Pressure: this is the same OpenTherm value happ_thermstat reports over
     * BoxTalk, so both simply write it (last one wins; they agree). It fills
     * the gap when happ reports nothing, and a live OTGW reading also keeps the
     * value from aging out (boxtalk.c). Implausible values are dropped there. */
    if (otgw_num(&snap, "chwaterpressure", &f) && f > 0.05f) boxtalk_set_water_pressure_live(f);   /* same OT data as happ's */
}

static void * otgw_thread(void * arg) {
    (void)arg;
    for (;;) {
        poll_otgw();
        sleep(20);   /* boiler telemetry changes slowly; OTGW is local + cheap */
    }
    return NULL;
}

/* At boot, from Settings > OT Bridge "Apply" and from a web-app save of
 * otgw_host: starts the poller once a host is set (poll_otgw() re-reads the
 * host every round, so a changed host needs no restart). */
int otgw_start(void) {
    static volatile int started = 0;
    /* ReToon: toon-boilerd owns the boiler and retoon_bridge fills these
     * fields. Checked here too, as the web settings save starts it as well. */
    if (platform_is_retoon()) return 0;
    if (!settings.otgw_host[0]) {
        fprintf(stderr, "[otgw] no host configured — telemetry poller off\n");
        return 0;
    }
    if (!__sync_bool_compare_and_swap(&started, 0, 1)) return 0;
    pthread_t t;
    if (pthread_create(&t, NULL, otgw_thread, NULL) != 0) { started = 0; return -1; }
    pthread_detach(t);
    fprintf(stderr, "[otgw] telemetry poller started (host=%s)\n", settings.otgw_host);
    return 0;
}
