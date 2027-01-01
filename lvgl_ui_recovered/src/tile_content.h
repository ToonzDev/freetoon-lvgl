#ifndef TILE_CONTENT_H
#define TILE_CONTENT_H
/* tile_content: what a tile shows, apart from the settings, and the panel where that is chosen.
 *
 * The layout editors (screen_layout_editor.c, screen_dim_layout_editor.c) work on a copy until Opslaan. This is the
 * content part of that copy: one tc_t per tile (its app or built-in content, its device with the colour, its
 * rotation). tc_load() fills it from a slot (tile_slots.h), tc_apply() writes it to one; a tile that gets another
 * slot because a tile before it went takes its content along that way.
 *
 * The panel (tc_panel_show) shows the choices for one tc_t and changes only that: nothing is saved here. */
#include "lvgl/lvgl.h"
#include "tile_slots.h"
#include "tile_ext.h"

/* What may be chosen depends on the tile: 0..3 = the tile Energie / Familie / Ventilatie / Water (its slot number; the
 * first choice is its own content, and it is the same tile on every page), TC_TILE = an Integratie tile,
 * TC_DIM = an Integratie block of the dim screen (no rotation). */
enum { TC_TILE = 4, TC_DIM = 5 };
int tc_kind(int slot);

typedef struct {
    char   bind[INTEG_ID_MAX + 8];         /* "" = nothing, or the tile's own content */
    char   ext[TILE_EXT_RAW_MAX];          /* the device of "local:ext": "ha:<entity>", "dz:<idx>", "hy:<id>" */
    char   name[64];                       /* its name, when known */
    int    color;                          /* TILE_EXT_COL_* */
    int    only_on;                        /* dim block: only while the device is on */
    char * rot;                            /* the rotation (tile_rot.h, as text); NULL = none */
} tc_t;

void tc_clear(tc_t * c);
void tc_move(tc_t * to, tc_t * from);      /* `from` is empty afterwards */
void tc_copy(tc_t * to, const tc_t * from);
void tc_load(tc_t * c, int slot);
int  tc_same(const tc_t * c, int slot);    /* the slot shows exactly this */
int  tc_equal(const tc_t * a, const tc_t * b);
/* Write to a slot, without saving the settings. Returns which devices have to be asked for their value (TC_ASK_*). */
enum { TC_ASK_HA = 1, TC_ASK_DZ = 2 };
int  tc_apply(const tc_t * c, int slot);
void tc_ask(int which);                    /* ... and this asks them */
int  tc_rotating(const tc_t * c);          /* two or more things in turn */
/* What it shows, for the map: the name of the app, the built-in content or the device; "" = nothing chosen. */
const char * tc_label(const tc_t * c);

/* The room of the Philips Hue tile (one setting for every Hue tile) is part of the same copy. */
void tc_hue_load(void);
int  tc_hue_changed(void);
void tc_hue_apply(void);

/* ---- the panel ---- */
typedef struct {
    const char * title;                    /* the kind of tile, shown while nothing is chosen; NULL = no tile is selected (title and note: static text) */
    const char * note;                     /* a line under the title, or the text when there is no title; may be NULL */
    tc_t * c;                              /* NULL = this tile's content cannot be chosen */
    int    kind;
    void (*changed)(void * ud);            /* something changed in *c */
    void (*other)(void * ud);              /* "Andere tegel": another type; NULL = no such button */
    void * ud;
} tc_panel_t;
void tc_panel_show(lv_obj_t * panel, const tc_panel_t * cfg);   /* (re)build it in `panel`, whose size is set */

#endif
