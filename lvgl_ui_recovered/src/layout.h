#ifndef TOON_LAYOUT_H
#define TOON_LAYOUT_H
#include <stdio.h>

/* Customizable home-screen tile layout.
 *
 * Tiles are placed on a grid (LAYOUT_COLS × LAYOUT_ROWS) in *grid units*, not
 * pixels, so one layout scales to both Toon 2 (1024×600) and Toon 1 (800×480).
 * The renderer (screen_home) maps grid cells → pixels for the active screen.
 *
 * Persisted to /mnt/data/toonui_layout.cfg, one tile per line:
 *   tile=<type>,<page>,<col>,<row>,<w>,<h>,<visible>,<slot>
 * after a first line pages=<n> (files without it are from before the five pages),
 * and lines with what the tiles show (layout_content.h).
 * A missing/empty file seeds the built-in default arrangement, so behaviour is
 * unchanged until the user edits the layout in the "Indeling" editor. */

#define LAYOUT_PAGES     5    /* home page 1 + swipe pages 2..5 */
#define LAYOUT_MAX_TILES 80   /* all pages together */
#define LAYOUT_COLS      12      /* grid columns across the screen */
#define LAYOUT_ROWS       8      /* grid rows down the screen      */
#define LAYOUT_NAME_MAX  24      /* max preset-name length (incl. NUL) */
#define LAYOUT_MAX_PRESETS 12

/* Tile kinds the home screen can render. Keep LT_* stable — they're persisted
 * as integers in the layout file. Append new kinds at the end. */
typedef enum {
    LT_NONE = 0,
    LT_THERMOSTAT,      /* main setpoint/temperature block */
    LT_FORECAST,        /* weather forecast strip */
    LT_NEWS_TICKER,     /* scrolling RSS ticker */
    LT_NEWS_SUMMARY,    /* static multi-line headline summary */
    LT_CALENDAR,        /* next agenda event(s) */
    LT_ENERGY,          /* P1 electricity */
    LT_WATER,           /* HWE water */
    LT_VENT,            /* Itho ventilation */
    LT_FAMILY,          /* Life360 */
    LT_WASTE,           /* waste pickup */
    LT_LIGHTS,          /* lights shortcut */
    LT_SLOT,            /* assignable marketplace-integration slot (uses .slot) */
    LT_SONOS,           /* Sonos controller tile */
    LT_CLOCK,           /* standalone clock and date tile */
    LT_RAINFALL,        /* Buienradar rain forecast graph */
    LT_SMARTPLUG,       /* Z-Wave smart plug switch / monitor */
    LT_CLIMATE,         /* Binnenklimaat: humidity + CO2 + TVOC (Toon 2 sensor) */
    LT_CLOCKSTUDIO,     /* Klok Studio: configurable clock face (clock_studio.c, #55) */
    LT_HOMEY_FLOWS,     /* buttons that start Homey flows (tile_flows.c) */
    LT_THERMO_DIAL,     /* round thermostat: dial + knob (tile_dial.c) */
    LT_WIFIQR,          /* QR code of a (guest) WiFi network (tile_wifiqr.c) */
    LT_WEATHER_NOW,     /* "Weer nu": outside temperature + weather icon (as DB_WEATHER on the dim screen) */
    LT_RADAR,           /* Buienradar radar map, still or animated (radar_view.c) */
    LT_CAMERA,          /* camera 1: its picture (tile_camera.c); a tap opens it full screen */
    LT_PINNED,          /* "Vastgepind": HA devices flagged Home, as the old layout's strips (tile_pinned.c) */
    LT_ENERGYFLOW,      /* "Energiestroom": sun, grid, gas and EV around the house, moving dots (tile_eflow.c) */
    LT_CAMERA2,         /* cameras 2..4 (camera.h: cam_tile_type); camera 1, the doorbell's, is LT_CAMERA */
    LT_CAMERA3,
    LT_CAMERA4,
    LT_COUNT
} layout_tile_type_t;

typedef struct {
    int type;           /* layout_tile_type_t */
    int page;           /* swipe page index (0..) */
    int col, row;       /* top-left grid cell */
    int w, h;           /* span in grid cells */
    int visible;        /* 0 hides the tile */
    int slot;           /* for LT_SLOT: tile_slots.h slot id; else -1 */
} layout_tile_t;

typedef struct {
    int           count;
    layout_tile_t tiles[LAYOUT_MAX_TILES];
} layout_t;

extern layout_t g_layout;

/* ---- DIM-screen block layout -------------------------------------------------
 * The dim/ambient screen has a FIXED set of blocks (clock + date are movable boxes
 * on the same grid). Unlike the home grid (a dynamic tile list with reflow), each
 * dim block is just a cell on the same LAYOUT_COLS×LAYOUT_ROWS grid, indexed by id
 * — no insert/delete/reflow. Persisted to toonui_dim_layout.cfg
 * ("dim=<id>,<col>,<row>,<w>,<h>,<visible>"); a missing file seeds defaults that
 * reproduce the built-in dim arrangement. */
typedef enum {
    DB_THERMO = 0,   /* indoor temp + setpoint + program + CH/air metrics */
    DB_WEATHER,      /* current weather: icon + outside temp + "Buiten" + moon */
    DB_FORECAST,     /* 5-day / hourly forecast strip */
    DB_WASTE,        /* next waste pickup */
    DB_FAMILY,       /* Life360 */
    DB_VENT,         /* Itho ventilation fan + mode/% */
    DB_ENERGY,       /* electricity power (W) value + mini-bar */
    DB_GAS,          /* gas (m³/h) value + mini-bar */
    DB_CLOCK,        /* Time (clock) */
    DB_DATE,         /* Date */
    DB_AGENDA,       /* Agenda / Calendar */
    DB_RAINFALL,     /* Buienradar 3h rain graph */
    DB_SOLAR,        /* solar power production (W) value + mini-bar */
    DB_EDAY,         /* electricity day total (kWh) value + mini-bar */
    DB_CLOCKSTUDIO,  /* Klok Studio clock face (clock_studio.c, #55) */
    DB_CLIMATE,      /* Binnenklimaat: humidity + air quality (Toon 2 sensor, #56) */
    DB_BOILER,       /* Ketel: flow + return temperature + CH pressure */
    DB_INTEG,        /* Integratie: a marketplace app's tile value (tile_slots TILE_SLOT_DIM) */
    DB_DIAL,         /* Thermostaat (rond): read-only dial like the home tile (tile_dial.c) */
    DB_RADAR,        /* Buienradar radar map, still or animated (radar_view.c) */
    DB_INTEG2,       /* Integratie blocks 2..4: as DB_INTEG, each with its own device (TILE_SLOT_DIM2..) */
    DB_INTEG3,
    DB_INTEG4,
    DB_SDAY,         /* solar production, day total (BACKLOG #189) */
    DB_WATER,        /* water, day total */
    DB_PRICES,       /* Stroomprijs: the coming hours of a dynamic contract (dim_prices.c, BACKLOG #199) */
    DB_COUNT
} dim_block_id_t;
/* Integratie block k (0..3) as a block id, and the k of a block id (-1: not an Integratie block). */
static inline int dim_integ_block(int k) { return k <= 0 ? DB_INTEG : DB_INTEG2 + k - 1; }
static inline int dim_integ_index(int id) {
    if (id == DB_INTEG) return 0;
    return (id >= DB_INTEG2 && id <= DB_INTEG4) ? id - DB_INTEG2 + 1 : -1;
}

typedef struct { int col, row, w, h, visible; } dim_block_t;
extern dim_block_t g_dim_blocks[DB_COUNT];

void dim_layout_load(void);          /* load toonui_dim_layout.cfg or seed defaults */
void dim_layout_save(void);
void dim_layout_reset_default(void);
const char * dim_block_name(int id); /* human label for the dim editor */

void layout_reset_default(void);   /* overwrite g_layout with the built-in default */
/* Once, for a Toon 2 that still showed the old fixed home layout (custom_layout_enabled=0,
 * removed in 1.0.37): the default layout made to look like it. The Agenda tile only stays
 * when the calendar is on; with pinned devices a Vastgepind tile takes the middle column
 * (or its lower part, under the Agenda). Does not save. */
void layout_migrate_legacy(int calendar_on, int have_pins);

/* Named presets — files at <data>/toonui_layout_<name>.cfg. An empty name maps
 * to the default toonui_layout.cfg. */
void layout_load_named(const char * name);
void layout_save_named(const char * name);                       /* without what the tiles show: see layout_content.h */
/* The same for any layout, with the lines of others in the file. other(ud, i, line): a line that is not a tile, after
 * the i-th tile line (-1: before the first, or after a bad one); from[j] (may be NULL, LAYOUT_MAX_TILES long) = which
 * tile line became tile j (-1: added here). 0 = no usable file, *L is the default layout.
 * after(f, i, ud): called after tile i is written, with -1 before the first and -2 after the last. 1 = written. */
int  layout_read(const char * name, layout_t * L, int * from, void (*other)(void * ud, int tile, const char * line), void * ud);
int  layout_write(const char * name, const layout_t * L, void (*after)(FILE * f, int tile, void * ud), void * ud);
int  layout_list_presets(char out[][LAYOUT_NAME_MAX], int max);  /* -> count, A to Z */
void layout_delete_preset(const char * name);

/* Map a grid rect → pixel rect for the active screen. */
void layout_cell_px(int col, int row, int w, int h,
                    int * x, int * y, int * pw, int * ph);

const char * layout_type_name(int type);   /* human label for the editor palette */

/* The tile_slots.h slot that tile i of L shows on the home screen, or -1 when its content
 * cannot be chosen. Energie/Familie/Ventilatie/Water -> slots 0..3, on every page. An
 * Integratie tile: the k-th of its page -> slot k of that page (tile_slot_page_first()); on
 * page 2 every visible tile counts for k, whatever its type (as it always was). */
int layout_tile_slot(const layout_t * L, int i);

/* Smallest grid span (in cells) a tile type's content renders sensibly at.
 * Multi-row data tiles (energy, agenda, …) report a min height > 2 so the editor
 * refuses to put them in a short "Half"/"Breed" tile; strip tiles (ticker,
 * forecast) report min height 1. Writes 0 to both for an unknown type. */
void layout_type_min(int type, int * min_w, int * min_h);

/* The placed tile of `type` (a visible one first), or NULL if none. A type can be on
 * several pages, each with its own place and size; once per page (Integratie tiles: more). */
const layout_tile_t * layout_find(int type);
void layout_set_page(int page);     /* the page on show: its tile goes first in layout_find() */

/* "Push & re-pack" reflow. `moved` is already at its desired col/row/w/h; shove
 * the other visible tiles on its page straight down to clear any collision with
 * it, then pull them back up to close the gaps (moved stays pinned where the user
 * dropped it). When that can't fit, a fill-any-hole re-pack is tried instead.
 * Mutates L only on success. Returns 1 on success, 0 if a tile can no longer fit
 * on the grid — L is then unchanged and the caller should revert the move. */
int layout_reflow_push(layout_t * L, int moved);

#endif
