#ifndef UI_TILE_ADD_H
#define UI_TILE_ADD_H
/* ui_tile_add: the "Tegel toevoegen" window of the home layout editor (and "Type wijzigen": the same list for the
 * selected tile).
 *
 *   step 1  A map of the page with the free places (tap one), and the tiles for it in five tabs; what does not fit, or is on the page already, is shown grey
 *           (Tijd en weer, Huis, Info, Energie, Apps). Each tile is a small picture made by tile_preview.c, only for
 *           the tab that is shown. A tile with more than one size is drawn as a stack and says "2x2 tot 6x4".
 *   step 2  Only for such a tile: its sizes side by side (each one a picture), the map shows where it lands.
 *           "Andere tegel kiezen" goes back to step 1.
 *
 * The window knows nothing of the editor's working copy: the editor gives it the tiles of the page and a few
 * answers (may this type be offered?), and gets one call back when the user picks (the window is closed then). */
#include "lvgl/lvgl.h"
#include "layout.h"

typedef struct {
    int page;                    /* the home page being edited, 0..LAYOUT_PAGES-1 */
    int replace;                 /* 1: change the type of one tile of size cur_w x cur_h (no map, no sizes) */
    int cur_w, cur_h;
    const layout_tile_t * tiles; /* the working copy: every tile of every page */
    int n_tiles;
    const int * palette;         /* the types this page can show */
    int n_palette;
    /* May `type` be offered? 0 not at all, 1 yes, 2 yes, but it is hidden on this page now (picking it shows it again),
     * 3 it is on this page already (shown grey, not to be picked). */
    int (*offer)(int type, void * ud);
    int slot_ok;                 /* an Integratie tile, and the Marketplace apps as tiles, may be added */
    /* The user picked: type (and app_id for a Marketplace app, else NULL), the size, and the place (col, row; -1: the
     * editor chooses). The window is already closed. */
    void (*pick)(int type, int w, int h, int col, int row, const char * app_id, void * ud);
    void * ud;
    /* Two buttons under the map, for a new tile (NULL: not there). The window is already closed when they are called. */
    void (*fill)(void);          /* "Vul lege plekken" */
    void (*examples)(void);      /* "Voorbeeldpagina's..." */
} ui_tile_add_cfg_t;

lv_obj_t * ui_tile_add_open(const ui_tile_add_cfg_t * cfg);   /* NULL when it is open already */
void       ui_tile_add_close(void);
int        ui_tile_add_is_open(void);

#ifdef SIM
/* sim tests: where the free places are, the items of the shown tab and their pictures */
lv_obj_t * ui_tile_add_sim_extra(int which);              /* 0 Vul lege plekken, 1 Voorbeeldpagina's */
int        ui_tile_add_sim_spots(int * w0, int * h0);     /* count; size of the first (largest) */
int        ui_tile_add_sim_items(void);                   /* items in the shown tab */
lv_obj_t * ui_tile_add_sim_item(int i);                   /* the tappable item i */
int        ui_tile_add_sim_item_type(int i);
int        ui_tile_add_sim_item_grey(int i);              /* 0 can be picked, 1 does not fit the place, 2 is on the page already */
int        ui_tile_add_sim_sizes(int * fitting);          /* step 2: the sizes shown, and how many of them fit */
void       ui_tile_add_sim_tab(int i);                    /* as a tap on tab i */
int        ui_tile_add_pending_sim(void);                 /* pictures still being made */
int        ui_tile_add_sim_step(void);                    /* 1 or 2 */
lv_obj_t * ui_tile_add_sim_back(void);                    /* the button at the bottom left */
lv_obj_t * ui_tile_add_sim_add(void);                     /* the Toevoegen button of step 2 */
#endif

#endif
