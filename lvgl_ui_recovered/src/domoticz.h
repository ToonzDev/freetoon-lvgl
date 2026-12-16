#ifndef TOON_DOMOTICZ_H
#define TOON_DOMOTICZ_H
#include <stddef.h>   /* size_t */

/* Domoticz JSON-API client — an alternative to Home Assistant for users who
 * run Domoticz for their lights + blinds. Talks to the device's HTTP JSON API
 * (/json.htm). Config (settings): domoticz_host ("ip:port" or full URL),
 * optional domoticz_user/domoticz_pass (used for the DMZSID login session
 * and for HTTP Basic, which "Basic Authentication" mode needs; domoticz.c).
 *
 *   list:   /json.htm?type=command&param=getdevices&filter=light&used=true
 *   switch: /json.htm?type=command&param=switchlight&idx=N&switchcmd=On|Off|Toggle
 *   dim:    ...&switchcmd=Set%20Level&level=NN
 *   blind:  ...&switchcmd=Open|Close|Stop
 */

#define DOMOTICZ_MAX_DEV 24

enum { DZ_SWITCH = 0, DZ_DIMMER = 1, DZ_BLIND = 2 };

typedef struct {
    int  idx;                 /* Domoticz device idx */
    int  kind;                /* DZ_SWITCH / DZ_DIMMER / DZ_BLIND */
    char name[40];
    volatile int on;          /* 0/1 (for blinds: 1 = open) */
    volatile int level;       /* 0..100 dimmer/blind level, -1 if n/a */
    int  hidden;              /* hidden in Domoticz ('$' name; listed with domoticz_show_hidden) */
} domoticz_dev_t;

typedef struct {
    volatile int   connected;
    volatile int   count;
    domoticz_dev_t dev[DOMOTICZ_MAX_DEV];
} domoticz_state_t;

extern domoticz_state_t domoticz_state;

int  domoticz_start(void);

/* Synchronous connection test for the Settings screen. Runs the same auth
 * ladder as the live client (session cookie → re-login → HTTP Basic). Returns
 * the light/blind device count (>=0) on success, or:
 *   DZ_PROBE_AUTH   (-1) reached Domoticz but auth failed (bad user/pass)
 *   DZ_PROBE_NOCONN (-2) could not reach the host at all */
#define DZ_PROBE_AUTH   (-1)
#define DZ_PROBE_NOCONN (-2)
int  domoticz_probe(void);

/* Fire-and-forget control (async; HTTP runs on a detached thread). */
void domoticz_switch_async(int idx, const char * cmd);   /* "On"/"Off"/"Toggle"/"Open"/"Close"/"Stop" */
/* Dimmer level 0..100 ("Set Level"; Domoticz switches the light on with it).
 * Updates domoticz_state at once so the UI does not jump back until the next poll. */
void domoticz_set_level_async(int idx, int pct);
/* Selector switch: "Set Level" to one of its levels (0, 10, 20, ...; not a
 * percentage, can be above 100). */
void domoticz_set_selector_async(int idx, int level);

/* Every used device (sensors too), for the Integratie-tile picker. Blocking
 * (one HTTP call per Domoticz filter); returns the count, or -1 when Domoticz
 * did not answer. */
typedef struct { int idx; char name[48]; char type[40]; char data[40]; } dz_item_t;
int  domoticz_list_all(dz_item_t * out, int max);
/* One device's raw getdevices JSON with FreeToon's Domoticz login (hidden
 * devices included); 0 = body filled. For /api/v1/domoticz/device. */
int  domoticz_get_device(int idx, char * body, size_t n);
/* 0 when the last domoticz_list_all() answer was cut off (slow Domoticz,
 * curl time limit), so the list misses devices at the end. */
int  domoticz_list_complete(void);
/* Host / user / password changed in the settings: drop the session cookie so
 * the next request logs in with the new values. */
void domoticz_reset_session(void);
/* Integratie tiles showing a Domoticz device (tile_ext.c): fetch them now (async). */
void domoticz_tiles_refresh_async(void);
void domoticz_refresh_soon(void);   /* fetch the device list again within ~5 s (a setting changed) */

#endif
