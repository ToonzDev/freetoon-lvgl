#ifndef TOON_SOLAR_APP_H
#define TOON_SOLAR_APP_H
/* Solar production posted by a marketplace app (solar_app.c). */
#include <stddef.h>
#include <time.h>

/* Solar production measured by a marketplace app (BACKLOG #60): the app's
 * daemon reads an inverter and POSTs every poll to 127.0.0.1:10081
 * /api/v1/solar/source
 *   {"app":"inverters","slot":1,"brand":"enphase","ok":1,"power_w":1024,
 *    "today_wh":21674,"total_wh":4111344,"msg":""}
 * (today_wh / total_wh -1 = not reported; ok 0 + msg = why there is no
 * reading). "slot" (1 or 2, default 1) is the system: an app can read two
 * inverters (e.g. SolarEdge + GoodWe, BACKLOG #113); their readings add up.
 * The core answers {"ok":true,"slots":2}, so an app knows it may send slot 2.
 * The core decides what to do with it (energy_solar_w()). */

#define SOLAR_APP_SLOTS 2

typedef struct {
    char   app[32];
    char   brand[24];
    int    ok;            /* last post had a reading */
    double power_w;
    double today_wh;      /* < 0 = unknown */
    double total_wh;      /* < 0 = unknown */
    char   msg[160];      /* last error from the app, "" when ok */
    time_t last_post;     /* any post */
    time_t last_ok;       /* last post with a reading */
} solar_app_state_t;

/* Parse and store one post. 0 = accepted, -1 = malformed. */
int  solar_app_post(const char * json);
/* Copy of the state of system `slot` (1..SOLAR_APP_SLOTS; thread-safe).
 * last_post 0 = that system never posted. */
void solar_app_get(int slot, solar_app_state_t * out);
/* 1 while system `slot` is a solar source: it posts (last post < 10 min),
 * has an inverter type set and gave a reading in the last 24 h (an inverter
 * or its WiFi stick sleeps at night, the source stays). */
int  solar_app_slot_active(int slot);
/* 1 while any system is a solar source. */
int  solar_app_active(void);
/* 1 while system `slot` posts (last post < 10 min), reading or not. */
int  solar_app_slot_posting(int slot);
/* Production now of system `slot`: the last reading while fresh (< 5 min), else 0. */
float solar_app_slot_power_w(int slot);
/* Production now, all active systems summed. */
float solar_app_power_w(void);

#endif
