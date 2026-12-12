#ifndef TOON_TILE_WASTE_H
#define TOON_TILE_WASTE_H
/* Afval home tile (LT_WASTE): the next waste pickups, one to three rows of date and type with
 * a type icon (no icons on a Toon 1), stacked on a short tile. Moved out of screen_home.c
 * (#104, step 2); same build / update / forget pattern as tile_water.c. Not part of the slot
 * system (no app can take this tile over). */
#include "lvgl/lvgl.h"

void wst_tile_build(lv_obj_t * tile);   /* make_tile() result */
void wst_tile_update(void);             /* from the home refresh */
void wst_tile_forget(void);             /* home screen torn down */

#endif
