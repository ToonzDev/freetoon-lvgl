#ifndef TOON_TILE_CLIMATE_H
#define TOON_TILE_CLIMATE_H
/* Binnenklimaat home tile (LT_CLIMATE, #56): the Toon 2's own humidity and CO2 / TVOC sensor
 * (toon_state), the humidity big, the air quality as a coloured word. Moved out of
 * screen_home.c (#104, step 2); build / update / forget as tile_water.c. */
#include "lvgl/lvgl.h"

void cl_tile_build(lv_obj_t * tile);    /* make_tile() result */
void cl_tile_update(void);              /* from the home refresh */
void cl_tile_preview(lv_obj_t * tile);   /* a picture of the tile for the add window; leaves the home tile alone */
void cl_tile_forget(void);              /* home screen torn down */

#endif
