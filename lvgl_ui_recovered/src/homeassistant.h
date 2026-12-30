#ifndef TOON_HOMEASSISTANT_H
#define TOON_HOMEASSISTANT_H

#include <stddef.h>   /* size_t (ha_fetch_calendar) */

/* Thin client for talking to Home Assistant: live state over the WebSocket
 * API (state_changed events), REST for actions, and REST polling every
 * HA_POLL_S (10 s) when the WebSocket is not available (always for an
 * https:// HA: the WebSocket client has no TLS). Host from settings.ha_host;
 * auth is a Long-Lived Access Token read from /mnt/data/ha.cfg
 * (single line: just the token).
 *
 * Only the entities the LVGL UI actually shows are followed; everything
 * else is on-demand through the action helpers below. */

typedef struct {
    volatile int   connected;          /* 0 until first successful poll  */
    /* Curtain cover group (settings.curtain_entity). */
    volatile int   curtain_pos;        /* 0..100 (current_position attr) */
    volatile int   curtain_is_closed;  /* 0/1 (is_closed attr)           */
    volatile int   curtain_battery;    /* % — min of the two child curtains */
    char           curtain_state[16];  /* "open" / "closed" / "opening" / "closing" / "unknown" */
    /* Life360 location for the tracked people A, B and C. "home" when at home,
     * else "<city/region> > <street> > <number>" formatted from the
     * device_tracker.life360_* address attribute. 128 chars to fit longer
     * Dutch city + street names without truncation. */
    char           loc_a[128];
    char           loc_b[128];
    char           loc_c[128];
    /* Raw GPS for the map view (0 = unknown). From the device_tracker's
     * latitude/longitude attributes. */
    volatile float lat_a, lon_a;
    volatile float lat_b, lon_b;
    volatile float lat_c, lon_c;
    /* A camera full screen (camera.c, doorbell.c): doorbell_seq is bumped by a
     * ring and by a tap on a Camera tile (opens the overlay). While the overlay
     * is up the UI sets doorbell_live=1, which makes camera.c's worker fetch
     * frames and bump doorbell_frame; the UI redraws the canvas on each new
     * frame. The UI clears doorbell_live when the overlay closes. */
    volatile int   doorbell_seq;
    volatile int   doorbell_frame;
    volatile int   doorbell_live;
    /* Blinds — second cover entity (settings.blinds_entity). Same shape as
     * the curtain fields above. */
    volatile int   blinds_pos;        /* 0..100 */
    volatile int   blinds_is_closed;  /* 0/1 */
    volatile int   blinds_battery;    /* % — min of the two child sensors */
    char           blinds_state[16];  /* "open" / "closed" / "opening" / "closing" / "unknown" */
    /* Energy sensors (settings.ha_power_entity / ha_gas_entity / ha_solar_entity).
     * have_* is 0 until the entity has actually returned a number, so the UI can
     * tell "not configured / not answering" from a genuine 0 W. have_power and
     * have_solar go back to 0 when HA is away, or the sensor "unavailable", for
     * two minutes; the counters keep their last reading. */
    volatile float energy_power_w;    /* grid power, watts (negative = export) */
    volatile float energy_gas_m3;     /* cumulative gas, m³ */
    volatile float solar_w;           /* gross solar production, watts */
    volatile int   have_power;
    volatile int   have_gas;
    volatile int   have_solar;
    /* settings.ha_solar_total_entity: lifetime production in Wh (unit taken
     * from unit_of_measurement: kWh / Wh / MWh). */
    volatile double solar_total_wh;
    volatile int    have_solar_total;
    /* settings.ha_elec_t1_entity / _t2_entity (energy_source == 3): import
     * counters in Wh, t1 = low, t2 = normal. */
    volatile double elec_t1_wh, elec_t2_wh;
    volatile int    have_elec_t1, have_elec_t2;
} ha_state_t;

/* Where camera.c writes the frame for the overlay (LVGL stdio drive 'S'). */

extern ha_state_t ha_state;


/* Opens the Life360/tracker location-map modal (defined in screen_home.c,
 * the map itself is in tile_family.c). Used by the native Family tile and
 * the stock-theme Trackers tile. */
void life360_map_open(void);

/* Per-light state. The list is loaded at runtime from
 * /mnt/data/ha_lights.conf (one "entity_id|Name|Area" per line) so no
 * personal entity ids ship in the binary. ha_light_count holds how many
 * rows were loaded (0 = none configured → the Lights screen is empty).
 * State is polled in the same ha_thread; toggles are fire-and-forget. */
typedef struct {
    char         entity_id[48];  /* "light.bank_lamp" */
    char         name[24];       /* "Bank lamp" (display) */
    char         area[20];       /* "Woonkamer" / "Keuken" / … (display group) */
    volatile int on;             /* 0/1 — 0 also covers unavailable */
    volatile int available;      /* 0 if HA says unavailable */
    volatile int brightness;     /* 0..255, -1 if not reported */
} ha_light_t;

#define HA_LIGHT_COUNT 32        /* array capacity (max rows from the conf) */
extern ha_light_t ha_lights[HA_LIGHT_COUNT];
extern int        ha_light_count;

/* ---- Unified dynamic device list ---------------------------------------
 * A single user-managed list of HA entities of mixed kinds, loaded from
 * /mnt/data/ha_devices.conf ("type|entity_id|Name|pin" per line). Replaces
 * the old fixed cover slots: covers, lights, switches, scripts and scenes
 * all live here. State for light/cover/switch is polled in ha_thread;
 * script/scene are stateless (a Run button). The Devices screen renders the
 * list; pin==1 devices also appear as quick-tiles on the home screen. */
enum { HADEV_LIGHT = 0, HADEV_COVER, HADEV_SWITCH, HADEV_SCRIPT, HADEV_SCENE };

typedef struct {
    int          type;           /* HADEV_* */
    char         entity_id[64];  /* "light.bank_lamp" / "cover.blind" / … */
    char         name[32];       /* display name */
    int          pin_home;       /* 0/1 — also show as a home quick-tile */
    /* live state (light/switch use on+brightness; cover uses position+state) */
    volatile int available;      /* 0 if HA says unavailable / unreachable */
    volatile int on;             /* 0/1 (light/switch) */
    volatile int brightness;     /* 0..255, -1 if not reported (light) */
    volatile int position;       /* 0..100 (cover) */
    char         state[16];      /* raw HA state ("open"/"closing"/…) (cover) */
    char         area[32];       /* HA area (area_name()), "" if none — fetched by the HA thread */
    volatile int dimmable;       /* light: supported_color_modes has more than "onoff", or a brightness was seen */
} ha_device_t;

#define HA_DEVICE_MAX 32
extern ha_device_t ha_devices[HA_DEVICE_MAX];
extern int         ha_device_count;

/* "light"/"cover"/"switch"/"script"/"scene" <-> HADEV_*. */
const char * hadev_type_str(int type);
int          hadev_type_from_str(const char * s);

/* (Re)load the device list from ha_devices.conf (migrating the legacy
 * ha_lights.conf + curtain/blinds slots on first run). Safe to call from the
 * settings UI after an edit; the poller picks up the new list on its next
 * pass. */
void ha_devices_load(void);

/* ha_devices[] is shared with the HA threads. The list layout is only
 * changed on the UI thread (add/remove/load), so UI code may read entity_id,
 * name, type and the int state fields directly; the state[] string is
 * written by the HA threads — read it with ha_device_get_state(). Code on
 * other threads (all inside homeassistant.c) hold its g_dev_mtx. */
void ha_device_get_state(int idx, char * out, size_t outsz);
/* Same for the area (Devices hub rooms). ha_device_area_gen bumps whenever
 * the HA thread has (re)filled the areas, so the hub knows to regroup. */
void ha_device_get_area(int idx, char * out, size_t outsz);
extern volatile int ha_device_area_gen;

/* Device control (async, fire-and-forget). `type` selects the HA domain. */
void ha_device_toggle_async(int type, const char * entity_id);      /* light/switch */
void ha_device_set_on_async(int type, const char * entity_id, int on); /* light/switch: turn_on / turn_off */
void ha_device_cover_async(const char * entity_id, const char * cmd); /* "open"/"stop"/"close" */
void ha_device_run_async(int type, const char * entity_id);          /* script/scene */
/* For the cameras (camera.c): run an entity once (async), and fetch a camera's picture (blocks, see the .c). */
void ha_run_entity(const char * entity_id);
int  ha_camera_picture(const char * entity, int w, int h, const char * path);

/* List editing for the settings device manager (each persists ha_devices.conf).
 * ha_device_add returns the new index, or -1 if rejected (list full / unsafe
 * entity id). */
int  ha_device_add(int type, const char * entity_id, const char * name, int pin);
void ha_device_remove(int idx);
void ha_device_set_pin(int idx, int pin);

/* Start the HA thread (WebSocket, or a 10 s REST poll without it). Returns 0 on success. */
int ha_start(void);
void ha_get_token(char * out, size_t n);
int  ha_set_token(const char * tok);
/* Test an address and token (NULL / "" = the stored token) before saving:
 * GET /api/. 0 = ok; *msg says why not (Dutch). */
int  ha_check_login(const char * host, const char * token, char * msg, size_t n);

/* Fire-and-forget actions on the configured curtain cover. Async — the HTTP
 * POST runs on a detached thread so LVGL stays responsive. */
void ha_curtain_open_async(void);
void ha_curtain_close_async(void);
void ha_curtain_stop_async(void);

/* Per-light + group actions. */
void ha_light_set_brightness_async(const char * entity_id, int brightness_pct);

/* Cover position setter (generic — works for curtains and blinds). */
void ha_cover_set_position_async(const char * entity_id, int position_pct);

/* GET /api/calendars/<entity>?start=&end= (Bearer auth) → HA event-array JSON
 * into `out`. Returns 0 on success. Used by calendar.c. */
int ha_fetch_calendar(const char * entity, const char * start_iso,
                      const char * end_iso, char * out, size_t out_max);

/* Entity discovery — GET /api/states and return all entities whose entity_id
 * starts with `domain_prefix` (e.g. "cover", "light", "sensor"). Fills out[]
 * up to max entries. *count is set to the number written. Returns 0 on success,
 * -1 on failure (HA unreachable, no token, etc.). */
#define HA_DISCOVERED_MAX 128
typedef struct {
    char entity_id[64];
    char friendly_name[64];
} ha_discovered_t;

int ha_discover_entities(const char * domain_prefix,
                          ha_discovered_t * out, int * count, int max);

/* Integratie tiles showing an HA entity (tile_ext.c): fetch the ones bound
 * since the last fetch now (async), and toggle a switch / light /
 * input_boolean. */
void ha_tiles_refresh_async(void);
void ha_entity_toggle_async(const char * entity_id);

#endif
