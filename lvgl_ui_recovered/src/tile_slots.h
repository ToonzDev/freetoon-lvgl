#ifndef TOON_TILE_SLOTS_H
#define TOON_TILE_SLOTS_H

/* Tile-reassignment registry. Phase-2 of the marketplace work.
 *
 * The four right-column home tiles (Energy / Family / Vent / Water)
 * each have a "slot id" that the user can bind to any installed
 * marketplace integration. When bound:
 *   - the tile's title + colour + icon come from the integration's
 *     manifest.json
 *   - the big number is whatever the integration last published in the
 *     manifest's `tile.value_field` over BoxTalk
 *   - the subtitle is the `tile.subtitle_field`
 *
 * Storage path: /mnt/data/toonui.cfg keys
 *   tile_slot_energy=<integration-id>
 *   tile_slot_family=<integration-id>
 *   tile_slot_vent=<integration-id>
 *   tile_slot_water=<integration-id>
 * Empty value → built-in behaviour for that slot (HomeWizard P1, Life360,
 * Itho, HWE-WTR respectively). The later slots (below) are stored as
 * tile_slot_p1_<n>, tile_slot_home_<n>, tile_slot_dim and tile_slot_p3_<n> .. _p5_<n>.
 *
 * BoxTalk dispatch — when toonui starts, tile_slots_init() scans
 * /mnt/data/integrations/<id>/manifest.json, registers each integration,
 * and subscribes to its serviceId. Notify frames update the runtime
 * value cache so refresh_cb can paint them. */

#include <stddef.h>

#define TILE_SLOT_ENERGY  0
#define TILE_SLOT_FAMILY  1
#define TILE_SLOT_VENT    2
#define TILE_SLOT_WATER   3
/* Page-2 (swipe) slots — independent assignable positions. Page-2 slots are
 * TILE_SLOT_P1_0 .. TILE_SLOT_P1_0 + TILE_SLOT_P1_N - 1. Expanded from 4 so a
 * fully customized page 2 (copied from page 0) can bind an integration per tile. */
#define TILE_SLOT_P1_0    4
#define TILE_SLOT_P1_1    5
#define TILE_SLOT_P1_2    6
#define TILE_SLOT_P1_3    7
#define TILE_SLOT_P1_N    12                          /* assignable page-2 slots */
#define TILE_SLOT_P1_END  (TILE_SLOT_P1_0 + TILE_SLOT_P1_N)   /* = 16 */
/* "Integratie" tiles on the home page of a custom layout (LT_SLOT on page 0),
 * bound by their order in the layout, and the dim screen's Integratie block. */
#define TILE_SLOT_HOME_0  16
#define TILE_SLOT_HOME_N  4
#define TILE_SLOT_DIM     20
/* Page-3 (second swipe page) slots, custom layout only: the k-th visible
 * LT_SLOT on page 3 in layout order shows TILE_SLOT_P3_0 + k. */
#define TILE_SLOT_P3_0    21
#define TILE_SLOT_P3_N    12
/* The dim screen's Integratie blocks 2..4 (block 1 is TILE_SLOT_DIM): after the others, so the slot
 * numbers above (and the settings that store them by number) stay as they were. */
#define TILE_SLOT_DIM2    33
#define TILE_SLOT_DIM_N   4                           /* Integratie blocks on the dim screen */
/* Pages 4 and 5: as page 3. */
#define TILE_SLOT_P4_0    36
#define TILE_SLOT_P4_N    12
#define TILE_SLOT_P5_0    48
#define TILE_SLOT_P5_N    12
#define TILE_SLOT_COUNT   60
/* The Integratie tiles of a home page (0..4): the slot of the first, and how many there can be. */
static inline int tile_slot_page_first(int page) {
    return page == 0 ? TILE_SLOT_HOME_0 : page == 1 ? TILE_SLOT_P1_0 : page == 2 ? TILE_SLOT_P3_0
         : page == 3 ? TILE_SLOT_P4_0 : TILE_SLOT_P5_0;
}
static inline int tile_slot_page_n(int page) {
    return page == 0 ? TILE_SLOT_HOME_N : page == 1 ? TILE_SLOT_P1_N : page == 2 ? TILE_SLOT_P3_N
         : page == 3 ? TILE_SLOT_P4_N : page == 4 ? TILE_SLOT_P5_N : 0;
}
/* The slot of dim Integratie block k (0..TILE_SLOT_DIM_N-1), and the block of a slot (-1: not one). */
static inline int tile_slot_dim_k(int k) { return k <= 0 ? TILE_SLOT_DIM : TILE_SLOT_DIM2 + k - 1; }
static inline int tile_slot_dim_index(int slot) {
    if (slot == TILE_SLOT_DIM) return 0;
    return (slot >= TILE_SLOT_DIM2 && slot < TILE_SLOT_DIM2 + TILE_SLOT_DIM_N - 1) ? slot - TILE_SLOT_DIM2 + 1 : -1;
}

#define INTEG_NAME_MAX        48
#define INTEG_ID_MAX          48
#define INTEG_SERVICE_MAX     48
#define INTEG_FIELD_MAX       32
#define INTEG_UNIT_MAX        16
#define INTEG_VALUE_MAX       64

#define INTEG_MAX_SERIES      4

typedef struct {
    char name[INTEG_NAME_MAX];
    char color[16];                   /* "0xRRGGBB" */
    char live_field[INTEG_FIELD_MAX]; /* BoxTalk field name or empty */
    char data_file[64];               /* file path or filename */
} integ_series_meta_t;

typedef struct integration_meta_s {
    char id[INTEG_ID_MAX];
    char name[INTEG_NAME_MAX];
    char version[24];                  /* version string from manifest.json, e.g. "1.0.1" */
    char service_id[INTEG_SERVICE_MAX];
    char tile_type[24];                /* "media_player", "agenda_list", "switch_grid", "chart_24h", or "" */
    char tile_title[INTEG_NAME_MAX];
    char tile_color[12];               /* "0xRRGGBB" string from manifest */
    char tile_icon[16];                /* "sun" / "drop" / etc., maps via icons.h */
    char value_field[INTEG_FIELD_MAX];
    char value_unit[INTEG_UNIT_MAX];
    char subtitle_field[INTEG_FIELD_MAX];
    char subtitle_unit[INTEG_UNIT_MAX];
    /* Optional alert channel — a generic way for any integration to raise an
     * Inbox/banner notification. When the notify frame's <alert_field> element
     * is non-empty, toonui posts it via notify_show() (keyed on the service);
     * when it goes empty again the notification is cleared. The integration
     * owns the decision (threshold logic etc.); toonui owns the UUIDs/path. */
    char alert_field[INTEG_FIELD_MAX];

    /* Generic detail screen (optional, from manifest "detail_screen") */
    char detail_type[24];              /* e.g. "chart_24h" */
    char detail_title[INTEG_NAME_MAX];
    char detail_y_unit[INTEG_UNIT_MAX];
    int  series_count;
    integ_series_meta_t series[INTEG_MAX_SERIES];

    /* Last value seen on BoxTalk for this integration's service. Updated
     * by tile_slots_on_notify() from a non-UI thread; refresh_cb reads
     * these straight (single-writer / single-reader on home-tile fields). */
    volatile char latest_value[INTEG_VALUE_MAX];
    volatile char latest_subtitle[INTEG_VALUE_MAX];
    volatile char latest_alert[INTEG_VALUE_MAX];   /* last alert text posted */
    volatile long  latest_epoch;
} integration_meta_t;

#define MAX_INSTALLED_INTEGRATIONS 32

/* Scan /mnt/data/integrations/<id>/manifest.json at boot; subscribe to each
 * service via BoxTalk. Idempotent — safe to call again to pick up new
 * installs without restarting. */
int  tile_slots_init(void);

/* How many integrations are installed right now. */
int  tile_slots_integration_count(void);

/* Read-only access to the i-th integration's metadata (0..count-1). */
const integration_meta_t * tile_slots_integration_at(int i);

/* Look up an integration by id. Returns NULL if not installed. */
const integration_meta_t * tile_slots_integration_by_id(const char * id);

/* Localized display title for an integration (e.g. "Weer" for "Weather" in Dutch). */
const char * tile_slots_integration_title(const integration_meta_t * m);
/* The app's own name (manifest "name"), for pickers: the tile title may be what the app posted. */
const char * tile_slots_integration_name(const integration_meta_t * m);
/* Registry indices sorted by tile_slots_integration_name() (case-insensitive); returns the count. */
int tile_slots_integration_sorted(int * order, int max);

/* Built-in ("local") integrations the auto-rotate tile can also cycle. These
 * aren't marketplace daemons — toonui renders them from its own live state
 * (energy/water/vent/family/air). The picker lists the enabled ones; their ids
 * are "local:<name>". */
int          tile_slots_local_count(void);
const char * tile_slots_local_id(int i);
const char * tile_slots_local_label(int i);
int          tile_slots_local_enabled(int i);   /* 1 if its integration is on */

/* Look up by serviceId (what BoxTalk notify frames carry). */
integration_meta_t * tile_slots_integration_by_service(const char * service_id);

/* Get the integration id the given slot shows RIGHT NOW. NULL if the slot is empty
 * (built-in behaviour active). A slot that auto-rotates (tile_slots_rotating) returns the
 * member whose turn it is, so rendering and tapping need no special case.
 * UI THREAD ONLY: it works through a per-slot cache without a lock and returns a pointer
 * into it. Other threads use tile_slots_binding_raw() and tile_rot_has() (both safe). */
const char * tile_slots_binding(int slot);

/* The slot's own (fixed) binding, whatever it rotates: for the editors. */
const char * tile_slots_binding_raw(int slot);

/* Auto-rotate (per slot). Rotating = switched on and at least one member. The member in
 * turn follows the clock (seconds / interval), so all rotating tiles stay in step and no
 * timer is needed. Members are a comma-separated list of binding ids; "-" is the tile's
 * built-in content. */
int  tile_slots_rotating(int slot);
int  tile_slots_rot_seconds(int slot);                 /* 3..120, default 10 */
int  tile_slots_rot_has(int slot, const char * id);    /* 1 if id is a member */
int  tile_slots_rot_set(int slot, const char * id, int on);   /* 0 if the list is full */
void tile_slots_rot_clear(int slot);                   /* off, no members, default interval */
void tile_slots_rot_touch(void);                       /* every rotation stands still for 20 s, at what was shown */
/* A press at x,y (the touch drivers): pauses only when it lands on a tile that rotates, on the
 * home screen (the hit test is set by screen_home.c), so a tap to wake the screen or in another
 * screen does not stop the rotation. */
void tile_slots_rot_touch_at(int x, int y);
void tile_slots_rot_set_hit(int (*hit)(int x, int y));
void tile_slots_rot_frame(void);                       /* the home screen refreshes: rotation turns follow this */
int  tile_slots_rot_paused(void);
int  tile_slots_rot_pos(int slot, int * n);            /* which usable member is shown (0-based, -1 none) and how many */

/* Resolve a slot to its bound integration's metadata, or NULL. */
const integration_meta_t * tile_slots_meta_for(int slot);

/* Bind/unbind. Empty id (or NULL) unbinds. Persists via settings_save. */
void tile_slots_bind(int slot, const char * integration_id);
void tile_slots_set(int slot, const char * integration_id);   /* the same, without saving */

/* Called by boxtalk.c when a notify frame arrives for any service we
 * subscribed to. Looks up the matching integration and updates its
 * latest_value / latest_subtitle from the manifest's field names. */
void tile_slots_on_notify(const char * service_id, const char * xml);

/* Client mode: replace the entire integration registry with a copy
 * of `n` entries from `src`. Used by client_link_apply_state to mirror the
 * master Toon's installed-integrations list (manifest + latest values) so
 * any plug-and-play install on the master shows up on every client Toon
 * within a few seconds — no rebuild needed. */
void tile_slots_set_from_remote(int n, const integration_meta_t * src);
int  tile_slots_own_app_count(void);  /* apps installed on this Toon (at start-up) */

/* Update an integration's live values directly (e.g. from REST API) */
void tile_slots_set_value(const char * integration_id, const char * val, const char * sub, const char * alert);
void tile_slots_set_title(const char * integration_id, const char * title);

/* Issue a BoxTalk subscribe for every registered integration's serviceId.
 * Called by boxtalk.c right after the handshake completes — also on every
 * reconnect, since subscriptions don't survive a broker socket drop. */
void tile_slots_subscribe_all(void);

/* Human-readable slot name for the Settings modal. */
const char * tile_slot_label(int slot);

#endif
