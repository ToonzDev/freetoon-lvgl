#ifndef TOON_HUE_H
#define TOON_HUE_H

/* Philips Hue bridge client (hue.c): a background thread polls the bridge's
 * lights and groups (rooms / zones) every ~6 s into hue_state, which the UI
 * reads; switching and dimming run on short-lived worker threads (*_async). */

#include <stddef.h>

#define HUE_MAX_LIGHTS 32

typedef struct {
    char id[16];           /* Hue light id, e.g. "1", "2" */
    char name[48];         /* e.g. "Living Room" */
    char type[32];         /* e.g. "Dimmable light", "Extended color light" */
    volatile int on;       /* 0 = off, 1 = on */
    volatile int bri;      /* 1..254 */
    volatile int bri_pct;  /* 0..100% */
    volatile int reachable;/* 1 = reachable, 0 = unreachable */
    int is_dimmable;       /* 1 if brightness can be set */
} hue_light_t;

/* Rooms and zones as defined in the Hue app (bridge /groups, type "Room"
 * or "Zone"). A zone can hold any set of lamps, e.g. "living room without
 * the reading lamp" — that is how "everything on except ..." is done. */
#define HUE_MAX_GROUPS 24
typedef struct {
    char id[16];           /* Hue group id, e.g. "3" */
    char name[48];
    int  is_zone;          /* 1 = Zone, 0 = Room */
    int  n_lights;         /* lamps in the group */
    volatile int any_on;   /* at least one lamp on */
    volatile int all_on;
    volatile int bri_pct;  /* last group brightness 0..100 */
    char light_ids[96];    /* member lamp ids as ",1,2,5," (Devices hub room lookup) */
} hue_group_t;

typedef struct {
    volatile int connected;      /* 1 if connected, 0 if error */
    volatile int count;          /* number of lights */
    hue_light_t  lights[HUE_MAX_LIGHTS];
    volatile int group_count;    /* rooms + zones */
    hue_group_t  groups[HUE_MAX_GROUPS];
} hue_state_t;

extern hue_state_t hue_state;

int  hue_start(void);
void hue_stop(void);

/* Probe bridge connection: returns light count (>= 0), or:
 *   -1: unauthorized / invalid username
 *   -2: host unreachable / connection failed */
int  hue_probe(const char * host, const char * user);

/* Pair with Hue Bridge (press link button).
 * Returns:
 *   0: success, out_user filled with token
 *   1: link button not pressed
 *  -1: connection error */
int  hue_pair(const char * host, char * out_user, size_t out_sz, char * err_msg, size_t err_sz);

/* Asynchronous actions */
void hue_light_toggle_async(const char * id);
void hue_light_set_on_async(const char * id, int on);
void hue_light_set_bri_async(const char * id, int pct);
void hue_all_off_async(void);
void hue_all_on_async(void);
/* Rooms / zones */
void hue_group_set_on_async(const char * id, int on);
void hue_group_set_bri_async(const char * id, int pct);   /* 1..100, switches the group on */
/* Reading hue_state: the poll thread rewrites it every ~6 s, so UI code reads
 * a copy made under the lock instead of the shared arrays (a count and the
 * entries can otherwise belong to different polls). Never hold a pointer
 * into hue_state across LVGL calls.
 *   hue_snapshot:   the whole state (~10 KB: a static on the UI thread, or
 *                   heap / a big enough stack elsewhere)
 *   hue_light_get / hue_group_get: one lamp / group by Hue id; returns its
 *                   index in hue_state at the time of the copy, -1 = not found */
void hue_snapshot(hue_state_t * out);
int  hue_light_get(const char * id, hue_light_t * out);
int  hue_group_get(const char * id, hue_group_t * out);
/* Group shown on the home "Hue" tile (chosen in the layout editor: settings.hue_tile_group, "" = all
 * lamps): 1 and a copy in *out, or 0 = all lamps (or the group is gone). */
int  hue_tile_group_get(hue_group_t * out);
/* Name of the Hue *room* (not zone) that lamp `light_id` belongs to, or NULL.
 * Copied under the lock into a static buffer: UI thread only, valid until
 * the next call. */
const char * hue_light_room(const char * light_id);

#endif
