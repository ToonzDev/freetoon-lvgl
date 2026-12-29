#ifndef TOON_TILE_SMARTPLUG_H
#define TOON_TILE_SMARTPLUG_H
/* Slimme stekker home tile (LT_SMARTPLUG): the first Z-Wave plug's name, an on/off button and
 * its power. Tap = the devices hub. Moved out of screen_home.c (#104, step 2); build / update /
 * forget as tile_water.c. */
#include "lvgl/lvgl.h"

void sp_tile_tap(lv_event_t * e);                       /* make_tile() tap: the devices hub */
void sp_tile_build(lv_obj_t * tile, lv_obj_t * title);  /* make_tile() result */
void sp_tile_update(void);                              /* from the home refresh */
void sp_tile_preview(lv_obj_t * t, lv_obj_t * title);   /* a picture of the tile for the add window; leaves the home tile alone */
void sp_tile_forget(void);                              /* home screen torn down */

#endif
