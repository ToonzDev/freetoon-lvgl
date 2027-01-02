# Tile plugins: your own tiles and dim-screen blocks for FreeToon

Status: steps 1 and 2 built for 1.0.55, steps 3 and 4 for 1.0.56 (2 Jan 2027), step 5 not yet. How to make a tile:
`plugin-sdk/README.md`; the contract as built: `lvgl_ui_recovered/src/ft_tile_api.h`. What became different from the
design below:

- No new tile type: an Integratie tile whose app brings `<id>_tile.<toon1|toon2>.so` is drawn by the app. So saved
  layouts stay valid, and an older FreeToon shows the normal tile of the app.
- No `where`, `max_w` / `max_h` or `style`: the dim block has its own descriptor in the same library (`FT_DIM_PLUGIN`, no `DB_PLUGIN`: it is an Integratie block), and a tile is made again
  after a change of the theme.
- `tap` is new. The library declares no `settings_t` ABI: it is checked on the LVGL version and the sizes of LVGL's
  structs instead.
- The guard keeps its marker in RAM, not in a file on the flash, and only believes it when FreeToon's crash handler ran
  (a kill or an update says nothing about the app). An app that crashed stays off until it is updated or tapped.
- Settings are per app, not per tile (`cfg_get` / `cfg_set`).
- The manifest needs no `"tile_plugin": true`: the library next to it says enough. The catalog has `own_tile` for the label in the
  Marktplaats.

For FreeToon developers and for anyone who wants to make
their own tile or a whole "scene" home page, as people now do by changing FreeToon's source.

## Why

People build their own home screens for FreeToon, often with Claude: a calm scene with a house whose
chimney smokes while the boiler burns, live rain / snow / fog / sun, a background that follows the time
of day, a waste bin that shows the next collection. Today that means changing FreeToon's C code and
building your own `toonui`. Every FreeToon update then either undoes the work or is skipped (the example
above runs on 1.0.43, four releases back).

A tile plugin is a separate file that FreeToon loads. It survives updates, can be shared through the
Marketplace, and FreeToon keeps doing the hard parts around it: pages and swiping, the dim screen,
light / dark, the layout editor, memory and CPU limits on a Toon 1.

## What a tile plugin is

- One `.so` file per Toon type, installed like a Marketplace app in `/mnt/data/integrations/<id>/`.
- It provides **a tile type** for the home screen, **a block type** for the dim screen, or both.
- A tile can have any size on the home screen's 12 x 8 grid, **including the whole page** (12 x 8): a
  scene home page is a plugin tile that fills page 1 (pages 2 and 3 keep their normal tiles).
- The user places it with the existing layout editor ("+ Tegel" / "+ Blok"), like any built-in tile.

What it is **not** (yet): a replacement for FreeToon's whole home screen with its own navigation. A
full-page tile covers the scene case; swiping, the settings button and the dim transition stay FreeToon's.

## The contract

A plugin exports one descriptor, `freetoon_tile_plugin`, next to the existing ABI declaration
(`plugin_abi.h`, which refuses a plugin built for another `settings_t` layout):

```c
#include "ft_tile_api.h"

FT_PLUGIN_DECLARE_ABI_NO_SETTINGS();          /* it reads data through the host API, not settings */

static const ft_tile_plugin_t plugin = {
    .api_version = FT_TILE_API_VERSION,
    .id          = "scene_house",             /* = the Marketplace id */
    .name        = { "Huis met weer", "House with weather" },
    .where       = FT_TILE_HOME | FT_TILE_DIM,
    .min_w = 4, .min_h = 4, .max_w = 12, .max_h = 8,   /* grid cells (home); a dim block is sized by FreeToon */
    .create  = scene_create,    /* build your objects in `parent`; return your instance */
    .update  = scene_update,    /* data changed (bits say what) */
    .tick    = scene_tick,      /* animation step; only while visible */
    .show    = scene_show,      /* visible 1 / hidden 0 */
    .style   = scene_style,     /* light / dark, dimmed */
    .destroy = scene_destroy,   /* delete your objects, free your memory */
};
FT_TILE_PLUGIN(plugin);
```

```c
typedef struct {
    lv_obj_t *          parent;     /* your area; size it with lv_obj_get_width / height */
    int                 cells_w, cells_h;   /* grid size (home), 0 on the dim screen */
    int                 where;      /* FT_TILE_HOME or FT_TILE_DIM */
    int                 toon;       /* 1 or 2 (screen 800 x 480 or 1024 x 600) */
    const ft_host_t *   host;       /* the data API below; valid until destroy */
} ft_tile_ctx_t;
```

Rules the host enforces:

- **`tick` runs only while the tile is visible**, at a rate FreeToon chooses: about 20 frames per second
  on the home screen, 5 to 10 while dimmed, none when another page or screen covers it. A plugin never
  creates its own LVGL timers for animation. That keeps the CPU low; FreeToon will measure each plugin's
  share (loopstat) and show it in the plugin's info.
- **`update` gets bits** for what changed (`FT_DATA_WEATHER`, `FT_DATA_THERMOSTAT`, `FT_DATA_ENERGY`,
  `FT_DATA_WASTE`, `FT_DATA_CLOCK` once a minute), so a plugin redraws only when needed.
- Calls come on the LVGL thread only; a plugin must not block (no network, no sleep). Data comes from the
  host API, which reads FreeToon's own copies.
- On a layout change the tile is destroyed and created again (no resize call).

## The data API (version 1)

Read-only snapshots, filled by FreeToon from what it already has. The first version holds exactly what
a simple scene needs; more is added at the end of the structs (a `size` field first, so an
older plugin keeps working with a newer FreeToon and the other way round).

```c
typedef struct {
    uint32_t size;
    int      valid;
    char     icon[8];         /* Buienradar's condition code (wxicon.c: a clear, b partly cloudy, d fog, f rain, i snow, g thunder) */
    float    temp_c, feel_c;
    float    wind_ms; int wind_dir_deg;
    float    rain_mm_h;       /* now, from the rain forecast */
    char     sunrise[6], sunset[6];   /* "08:32" */
    int      is_day;          /* between sunrise and sunset */
} ft_weather_t;

typedef struct {
    uint32_t size;
    float    room_c, setpoint_c;
    int      burner_on;       /* boiler firing for heating: the chimney smokes */
    int      hot_water_on;    /* firing for hot water */
    int      program;         /* comfort / home / sleep / away / manual */
} ft_thermostat_t;

typedef struct {
    uint32_t size;
    float    power_w;         /* net, negative while exporting */
    float    gas_today_m3, elec_today_kwh, solar_w;
} ft_energy_t;

typedef struct {
    uint32_t size;
    int      days;            /* until the next collection: 0 today, 1 tomorrow, -1 none known */
    char     kinds[48];       /* "GFT", "PMD", "Papier", "Restafval" (comma-separated) */
    uint32_t color;           /* the bin colour FreeToon uses for it */
} ft_waste_t;

typedef struct {
    uint32_t size;
    int  (*weather)(ft_weather_t * out);       /* 0 = ok */
    int  (*thermostat)(ft_thermostat_t * out);
    int  (*energy)(ft_energy_t * out);
    int  (*waste)(ft_waste_t * out);
    int  (*light_mode)(void);                  /* 1 light theme */
    const char * (*tr)(const char * nl, const char * en);   /* the user's language */
    void (*open)(int screen);                  /* FT_OPEN_THERMOSTAT, _WEATHER, _WASTE, _ENERGY, _SETTINGS */
    int  (*cfg_get)(const char * key, char * out, int n);    /* the plugin's own settings, per tile */
    int  (*cfg_set)(const char * key, const char * value);
} ft_host_t;
```

Version 1 is read-only except `open` (a tap on the house opens the thermostat, a tap on the bin the waste
screen). Changing the setpoint or switching devices from a plugin comes later, if wanted.

## Installing and finding plugins

- A Marketplace app that ships `<id>_tile.toon1.so` and `<id>_tile.toon2.so` (and, for testing,
  `<id>_tile.sim.so`). The app's manifest says `"tile_plugin": true`. Install and update go through the
  Marketplace as today; FreeToon picks the file for its Toon type.
- In the layout editor the plugin's tile appears under "Apps" with its name; on the dim screen under
  "+ Blok". A tile with no plugin (removed, or refused) shows "App ontbreekt" instead of crashing.
- Its own settings (a city, a colour) are an ordinary plugin settings screen (the existing
  `screen_create` plugin mechanism), stored through `cfg_get` / `cfg_set`.

## Safety

A plugin runs inside `toonui`, so a crash in it stops FreeToon. Two guards:

- **Plugin guard:** before calling a plugin, FreeToon writes its id to a marker file and removes it
  afterwards. A start that finds the marker (the previous run died inside that plugin) skips the plugin,
  shows "App ontbreekt (vastgelopen)" on its tile and puts a message in the inbox. So a bad plugin cannot
  push FreeToon into the crash guard's rollback, which would undo a good FreeToon update for nothing.
- **ABI checks:** the existing `plugin_abi.h` check (settings layout, LVGL version), plus
  `FT_TILE_API_VERSION`: a plugin that needs a newer API than this FreeToon is refused with a clear text
  ("needs FreeToon 1.0.5x").

Memory: a plugin keeps its pictures small and pre-rendered (an LVGL image in its `.so`, in the screen's
colour format); decoding PNG while drawing is too slow on a Toon 1. FreeToon checks free memory before
loading and refuses a plugin over a limit on a Toon 1.

## Building a plugin: the SDK

A folder `plugin-sdk/` in the FreeToon repo:

- the headers (`ft_tile_api.h`, `plugin_abi.h`, `plugin_ui.h`, LVGL's headers at FreeToon's version);
- a `Makefile` with three targets: `toon2` (Linaro armhf), `toon1` (the Toon 1 toolchain, soft-float),
  `sim` (the PC, for the FreeToon simulator);
- an example tile (a small animated weather scene) and an example dim block;
- the simulator loads a plugin from a folder (`toonui-sim --plugin <dir>`), so a plugin can be built and
  tried on a PC, with fake weather to cycle through all conditions, before it goes onto a Toon;
- a checklist: no own timers, nothing blocking, CPU measured in the simulator and on a Toon 1.

The SDK compiles nothing of FreeToon's own; a plugin only needs those headers. A FreeToon update that
keeps the API version keeps every plugin working.

## Steps

1. **API and loader** (`ft_tile_api.h`, `tile_plugin.c`): the descriptor, the host API v1, loading with the
   ABI and API checks, the plugin guard. A tile type `LT_PLUGIN` (appended, so old layouts stay valid)
   with the plugin id, placeable by the layout editor at any size. Home screen only.
2. **SDK and example**, the simulator's `--plugin`, a first plugin built for both Toons and tested on .16
   and .24 (CPU, memory, a crash caught by the guard).
3. **Dim screen:** a block type `DB_PLUGIN`, the lower tick rate, and the dim screen's own rules (no tile
   backgrounds).
4. **Marketplace:** `tile_plugin` apps, install / update / remove, "App ontbreekt".
5. Later, on request: more data (agenda, Home Assistant devices, rain graph), actions (setpoint,
   switching), a plugin-wide settings screen.

## Open questions for plugin authors

- Is a full-page tile on page 1 enough for a scene home page, or do you need to replace more (for
  example the thermostat buttons, or the settings button)?
- Which data is missing for what you want to build?
- Is about 20 frames per second (home) and 5 to 10 (dim) enough for your animations?
