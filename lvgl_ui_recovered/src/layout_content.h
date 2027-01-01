#ifndef TOON_LAYOUT_CONTENT_H
#define TOON_LAYOUT_CONTENT_H
/* layout_content: a layout file with what its tiles show (#155).
 *
 * What a tile shows lives in the settings, by slot number (tile_slots.h). That stays so for the layout in use: the
 * settings are always right for it, whoever changes them (the editor, the web page, an app that goes). A layout file
 * has a copy, made when the layout is saved and when another layout takes its place; lc_switch() puts the copy of the
 * layout that comes back into the settings. So nothing is converted at an update, and an older FreeToon can read the
 * files (it skips the lines it does not know).
 *
 * In the file, after the lines of layout.h:
 *   content=1                 the file knows what its tiles show (without it: a file from before, nothing is changed)
 *   tile=12,0,...             an Integratie tile, followed by what it shows; no line = nothing chosen:
 *   c.bind=local:ext            the app or the built-in content
 *   c.ext=ha:light.hall         the device of local:ext, c.name= its name, c.color= the colour (TILE_EXT_COL_*)
 *   c.rot.on=1                  the rotation, a line per field of tile_rot.h
 *   slot=0                    the same for what has no tile of its own: 0..3 = Energie, Familie, Ventilatie, Water
 *                             (one content each, on whatever page), 4..7 = the fixed places of a page 2 without tiles
 * A bad line is skipped. */
#include "layout.h"
#include "tile_content.h"

typedef struct {
    tc_t tile[LAYOUT_MAX_TILES];   /* by tile index; only used for Integratie tiles */
    tc_t own[4];                   /* Energie, Familie, Ventilatie, Water */
    tc_t place[4];                 /* the fixed places of page 2, used while it has no tiles */
} lc_t;

void lc_clear(lc_t * c);
void lc_copy(lc_t * to, const lc_t * from);
void lc_from_slots(lc_t * c, const layout_t * L);          /* what the tiles of L show now */
int  lc_same_slots(const lc_t * c, const layout_t * L);    /* the slots show exactly this */
int  lc_same(const lc_t * a, const lc_t * b, const layout_t * L);
/* Into the slots L will show; the slots that have no tile any more are cleared. The settings are not saved. */
void lc_to_slots(const lc_t * c, const layout_t * L);

/* A layout file: 1 when it has content. Without (a file from before, or no file): c = what the slots show now at those
 * places. An app that is not installed any more is left out. */
int  lc_read(const char * name, layout_t * L, lc_t * c);
int  lc_write(const char * name, const layout_t * L, const lc_t * c);   /* 1 = written */
void lc_store_active(void);                                /* the layout in use (g_layout), with what its tiles show now */
/* Another saved layout in use, with what its tiles show; the one that goes is stored first. The settings are saved; the
 * home screen has to be built again. 0 = it was in use already. */
int  lc_switch(const char * name);

#endif
