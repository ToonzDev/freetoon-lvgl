#ifndef TOON_TILE_WASTE_H
#define TOON_TILE_WASTE_H
/* Afval home tile (LT_WASTE): the next waste pickups, up to four rows of icon, day and type, as many
 * as the tile is high. Today and tomorrow say so ("Vandaag", "Morgen") instead of a date. Moved out of screen_home.c
 * (#104, step 2); same build / update / forget pattern as tile_water.c. Not part of the slot
 * system (no app can take this tile over). */
#include "lvgl/lvgl.h"

void wst_tile_build(lv_obj_t * tile, lv_obj_t * title);   /* make_tile() result; the title is hidden */
void wst_tile_update(void);             /* from the home refresh */
void wst_tile_preview(lv_obj_t * t, lv_obj_t * title);   /* a picture of the tile for the add window; leaves the home tile alone */
void wst_tile_forget(void);             /* home screen torn down */

#endif
