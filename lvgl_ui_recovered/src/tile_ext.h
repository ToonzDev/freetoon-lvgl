#ifndef TOON_TILE_EXT_H
#define TOON_TILE_EXT_H
/* tile_ext — a Home Assistant entity, a Domoticz device or a Homey device on
 * an Integratie tile (the home pages, the dim Integratie blocks).
 *
 * The tile's slot binding is "local:ext"; what it shows is in
 * settings.tile_slot_ext[slot]: "ha:<entity_id>", "dz:<idx>" or
 * "hy:<device id>" (a separate field: entity ids do not fit the 48-char
 * binding). HA and Domoticz values are filled by their threads (seed + live
 * events / pushes) into a per-slot cache guarded by a mutex; the UI reads
 * copies. Homey values are taken from the Homey poller's device list
 * (homey_state) each time the tile is drawn (tile_ext_get). */
#include <time.h>
#include <stddef.h>

#define TILE_EXT_SLOTS 60          /* = TILE_SLOT_COUNT; settings.tile_slot_ext (0..32), tile_slot_ext_more (33..35), tile_slot_ext_p45 (36..59) */
/* More entries, not tile slots: the values of the Energiestroom tile (tile_eflow.c), the EV
 * charger's power (settings.eflow_ev), the home battery's power (eflow_bat) and its charge level
 * (eflow_soc). Fetched and updated like the tiles' values. */
#define TILE_EXT_EFLOW TILE_EXT_SLOTS
#define TILE_EXT_EBAT  (TILE_EXT_SLOTS + 1)
#define TILE_EXT_ESOC  (TILE_EXT_SLOTS + 2)
#define TILE_EXT_ALL   (TILE_EXT_SLOTS + 3)
#define TILE_EXT_LEVELS 12         /* selector switch levels kept per tile */
enum { TEXT_NONE = 0, TEXT_HA = 1, TEXT_DZ = 2, TEXT_HY = 3 };

typedef struct {
    int    kind;                   /* TEXT_* */
    char   id[96];                 /* entity_id, the Domoticz idx, or the Homey device id */
    char   name[64];               /* friendly name / device name */
    char   value[64];              /* display value incl. unit ("58 %", "Aan") */
    time_t changed;                /* last change (0 = unknown) */
    int    switchable;             /* tap toggles it */
    int    on;                     /* switchable: current state */
    int    have;                   /* a value arrived */
    int    error;                  /* last fetch failed / not found */
    /* Domoticz selector switch: named levels, set with "Set Level" 0/10/20.. */
    int    selector;               /* 1 = a selector switch */
    int    level;                  /* current level (0, 10, 20, ...) */
    int    nlevels;                /* names in levels[] (index i = level i*10) */
    int    off_hidden;             /* Domoticz "LevelOffHidden": no "Off" (level 0) to choose */
    char   levels[TILE_EXT_LEVELS][24];
    /* The device as on / off, whatever its kind: a switch or light (on), a door or window
     * sensor (open), a motion sensor (motion), a lock (unlocked), a cover (open). -1 = not an
     * on/off kind of value (a temperature, power) or not known yet. Drives the tile colour. */
    int    state;
} tile_ext_t;

/* Binding (UI thread). kind TEXT_NONE clears. Saves settings, asks the
 * backend for the value at once. */
void tile_ext_bind(int slot, int kind, const char * id, const char * name);
int  tile_ext_kind(int slot);                      /* TEXT_* of a slot (from settings) */
/* A slot's device and colour as they are stored ("ha:..", or ""), for the layout editor: an Integratie
 * tile that gets another slot takes them along. tile_ext_raw_set() does not save. */
#define TILE_EXT_RAW_MAX 96
void tile_ext_raw(int slot, char * out, size_t n, int * color);
void tile_ext_raw_set(int slot, const char * v, int color);
int  tile_ext_get(int slot, tile_ext_t * out);     /* 1 = bound (out filled) */
/* "Home Assistant: sensor.x" / "Domoticz: apparaat 12" / "Homey: Lamp" for the assign dialog. */
void tile_ext_describe(int slot, char * out, size_t n);
/* Tap on the tile: toggles a switchable entity/device (a Homey scene or
 * button: presses it). 1 = handled;
 * 2 = a Domoticz selector switch: the caller shows the levels to choose
 * from (tile_ext_get) and calls tile_ext_set_level. */
int  tile_ext_tap(int slot);
/* The colour by state (settings.tile_ext_color): TILE_EXT_COL_NONE, _ON_RED (on is red, off is
 * green: a garage door that is open) or _ON_GREEN. Setting it saves the settings. */
enum { TILE_EXT_COL_NONE = 0, TILE_EXT_COL_ON_RED = 1, TILE_EXT_COL_ON_GREEN = 2 };
int  tile_ext_color_mode(int slot);
void tile_ext_set_color_mode(int slot, int mode);
/* The colour a tile shows its value in now: 1 and *rgb when the slot has a colour mode and the
 * device's state is known; 0 = no colour (draw as before). */
int  tile_ext_state_rgb(int slot, const tile_ext_t * x, unsigned int * rgb);

/* The "alleen tonen als hij aan / open is" setting of a dim Integratie block's slot (dim_integ_only_on,
 * dim_integ_only_on_more); NULL for a slot that is no dim block. */
int * tile_ext_dim_only_on(int slot);

/* Set a selector switch to a level (0, 10, 20, ...). */
void tile_ext_set_level(int slot, int level);
/* Age text of a value for a tile ("zojuist", "5 min geleden"); "" when
 * changed is 0 (unknown). */
void tile_ext_age(time_t changed, char * out, size_t n);

/* Backends (their threads). Iterate the bound ids of `kind`: returns the
 * next slot >= *it with that kind and copies its id; -1 at the end.
 * only_dirty: only those not fetched since they were bound. */
int  tile_ext_next(int kind, int * it, char * id, size_t n, int only_dirty);
int  tile_ext_wants_ha(const char * entity_id);    /* any tile shows it */
/* HA: a /api/states/<id> body or a state_changed new_state slice. ok=0: failed. */
void tile_ext_apply_ha(const char * entity_id, const char * json, int ok);
/* Domoticz: one device object of getdevices (p..end). ok=0: failed. */
void tile_ext_apply_dz(int idx, const char * obj, const char * end, int ok);

/* Homey: the short value a tile shows for a device ("Aan 40%", "21.5 °C",
 * "Dicht"); also the picker's detail line. *on / *sw (may be NULL): the
 * device is on / a tap does something (toggle, or press a scene/button).
 * `dev` is a const hy_dev_t *; the caller holds homey_lock() or owns a copy. */
void tile_ext_homey_value(const void * dev, char * out, size_t n, int * on, int * sw);

#endif
