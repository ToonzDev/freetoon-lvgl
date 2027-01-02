/*
 * ft_tile_api.h - an app's own tile on the home screen of FreeToon, and its own block on the dim screen (#187,
 * docs/TILE-PLUGIN-PLAN.md).
 *
 * An app from the Marktplaats can bring a small library that draws its tile: <id>_tile.toon2.so and <id>_tile.toon1.so
 * next to its manifest.json. FreeToon loads it when the app stands on an Integratie tile. How to make one:
 * plugin-sdk/README.md, with an example.
 *
 * The rules:
 *   - everything runs on the thread of the screen: no network, no waiting, no sleep() in any of these functions;
 *   - no lv_timer and no lv_anim of your own: tick() is called while the tile is on the screen, and only then;
 *   - draw inside ctx->parent only. FreeToon deletes your objects; destroy() only frees your own memory;
 *   - data comes from ctx->host. What this Toon does not know is NAN (numbers) or "" (texts).
 *
 * New things are only ever added at the end of the structs, and each struct says how big it is, so a library made for
 * an older FreeToon keeps working. That is also why you say how big yours is when you ask for data:
 *     ft_weather_t w; host->weather(&w, sizeof w);
 * This header needs nothing else of FreeToon than LVGL and its lv_conf.h.
 */
#ifndef FT_TILE_API_H
#define FT_TILE_API_H

#include <stdint.h>
#include <stddef.h>
#include "lvgl/lvgl.h"

#define FT_TILE_API_VERSION 1u

/* what changed, for update() */
#define FT_DATA_CLOCK      0x01u     /* a new minute */
#define FT_DATA_WEATHER    0x02u
#define FT_DATA_THERMOSTAT 0x04u
#define FT_DATA_ENERGY     0x08u
#define FT_DATA_WASTE      0x10u
#define FT_DATA_ALL        0xffffffffu   /* the first call, right after create() */

typedef struct {
    uint32_t size;
    int32_t  valid;              /* 0: no weather known (yet) */
    char     icon[8];            /* Buienradar's letter: a clear, b partly cloudy, d fog, f rain, g thunder, i snow ... */
    float    temp_c, feel_c;
    float    rain_mm_h;          /* now, from the rain radar */
    int32_t  wind_bft;           /* Beaufort, -1 not known */
    int32_t  wind_deg;           /* where it comes from, 0..360, -1 not known */
    char     sunrise[6], sunset[6];   /* today, "08:32" */
    int32_t  is_day;             /* between the two */
} ft_weather_t;

enum { FT_PROGRAM_COMFORT = 0, FT_PROGRAM_HOME, FT_PROGRAM_SLEEP, FT_PROGRAM_AWAY, FT_PROGRAM_MANUAL };
typedef struct {
    uint32_t size;
    int32_t  valid;
    float    room_c, setpoint_c;
    int32_t  burner_on;          /* the boiler burns for the heating */
    int32_t  hot_water_on;       /* the boiler burns for hot water */
    int32_t  program;            /* FT_PROGRAM_... */
} ft_thermostat_t;

typedef struct {
    uint32_t size;
    int32_t  valid;
    float    power_w;            /* from the grid now; negative: to the grid */
    float    solar_w;            /* from the panels now, NAN without panels */
    float    elec_today_kwh, gas_today_m3;
} ft_energy_t;

typedef struct {
    uint32_t size;
    int32_t  days;               /* to the next collection: 0 today, 1 tomorrow, -1 none known */
    char     kinds[64];          /* "GFT", "Papier": as in the user's calendar, more than one with " + " */
    uint32_t color;              /* 0xRRGGBB, as FreeToon colours that bin */
} ft_waste_t;

enum { FT_OPEN_THERMOSTAT = 1, FT_OPEN_WEATHER, FT_OPEN_WASTE, FT_OPEN_ENERGY, FT_OPEN_APP /* the app's own screen */ };
enum { FT_COLOR_TILE = 0, FT_COLOR_TEXT, FT_COLOR_TEXT_DIM, FT_COLOR_ACCENT, FT_COLOR_SCREEN };   /* of the user's theme */

typedef struct ft_host_s ft_host_t;
struct ft_host_s {
    uint32_t size;
    uint32_t api_version;
    void (*weather)(ft_weather_t * out, uint32_t size);         /* size: sizeof *out */
    void (*thermostat)(ft_thermostat_t * out, uint32_t size);
    void (*energy)(ft_energy_t * out, uint32_t size);
    void (*waste)(ft_waste_t * out, uint32_t size);
    int  (*light_mode)(void);                                   /* 1: the light theme */
    uint32_t (*color)(int which);                               /* FT_COLOR_..., 0xRRGGBB */
    const lv_font_t * (*font)(int px);                          /* the nearest font of FreeToon; px as on a Toon 2, smaller on a Toon 1 */
    const char * (*tr)(const char * nl, const char * en);       /* the text in the user's language */
    /* `app`: the id of your app */
    void (*open)(const char * app, int screen);                 /* FT_OPEN_... */
    /* the app's own settings (small texts; `key`: letters, digits, _). get: the length, 0 when it is not there */
    int  (*cfg_get)(const char * app, const char * key, char * out, int n);
    int  (*cfg_set)(const char * app, const char * key, const char * value);   /* 1 = kept */
};

typedef struct {
    uint32_t          size;
    lv_obj_t *        parent;            /* the whole tile, in the theme's colour, with round corners; paint over it as you like */
    int32_t           w, h;              /* in pixels */
    int32_t           cells_w, cells_h;  /* on the 12 x 8 grid of the home screen; 12 x 8 is a whole page */
    int32_t           toon;              /* 1 (800 x 480) or 2 (1024 x 600) */
    int32_t           corner_w, corner_h;   /* the settings button lies over this much of the top right corner, 0: not */
    const ft_host_t * host;
} ft_tile_ctx_t;

typedef struct {
    /* filled in by FT_TILE_PLUGIN_HEAD */
    uint32_t magic, size, api_version, lvgl_version;
    uint16_t sz_obj, sz_style, sz_color, sz_font;
    /* yours */
    const char * id;                                    /* the app's id, as in manifest.json */
    int32_t min_w, min_h;                               /* the smallest size in cells (at least 2 x 2) */
    void * (*create)(const ft_tile_ctx_t * ctx);        /* make your objects; returns your data, NULL: it did not work */
    void (*update)(void * self, uint32_t changed);      /* FT_DATA_... bits; only while the tile is on the screen */
    void (*tick)(void * self, uint32_t ms);             /* an animation step, at most 20 a second, `ms` after the last; may be NULL */
    void (*show)(void * self, int on);                  /* the tile came on the screen, or went; may be NULL */
    void (*tap)(void * self);                           /* NULL: a tap opens the app's own screen, when it has one */
    void (*destroy)(void * self);                       /* the tile goes: free your data */
} ft_tile_plugin_t;

#define FT_TILE_MAGIC        0x46545431u                /* "FTT1" */
#define FT_TILE_SYMBOL       "freetoon_tile_plugin"
#define FT_TILE_LVGL_VERSION ((uint32_t)((LVGL_VERSION_MAJOR << 8) | LVGL_VERSION_MINOR))
#define FT_TILE_PLUGIN_HEAD                                                                                   \
    .magic = FT_TILE_MAGIC, .size = sizeof(ft_tile_plugin_t), .api_version = FT_TILE_API_VERSION,             \
    .lvgl_version = FT_TILE_LVGL_VERSION, .sz_obj = sizeof(lv_obj_t), .sz_style = sizeof(lv_style_t),         \
    .sz_color = sizeof(lv_color_t), .sz_font = sizeof(lv_font_t)

/* Once, in one .c file:  FT_TILE_PLUGIN = { FT_TILE_PLUGIN_HEAD, .id = "myapp", .create = ..., }; */
#define FT_TILE_PLUGIN __attribute__((visibility("default"), used)) const ft_tile_plugin_t freetoon_tile_plugin

/* The same for a block on the dim screen (FreeToon 1.0.56; an older one ignores it), next to the tile or instead of it:
 *     FT_DIM_PLUGIN = { FT_TILE_PLUGIN_HEAD, .id = "myapp", .create = dim_create, ... };
 * What is different there:
 *   - there is nothing behind your objects: black, or the user's photo or theme. So light things on dark, and no
 *     background of your own; ctx->host->color() and light_mode() answer for the dim screen;
 *   - tick() comes at most 5 times a second. The dim screen is on day and night: move little, or leave tick out;
 *   - tap is not used: a tap wakes the Toon;
 *   - while the screen is off, and while the home screen is on it, you are not called. */
#define FT_DIM_SYMBOL "freetoon_dim_plugin"
#define FT_DIM_PLUGIN __attribute__((visibility("default"), used)) const ft_tile_plugin_t freetoon_dim_plugin

#endif
