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

/* CO2 and TVOC as one text, only what there is: "CO2 650  TVOC 120", "" when nothing measures them (ReToon, #149).
 * The formats have one %d each, e.g. "CO2 %d ppm"; sep stands between the two. Also for the dim screen. */
void cl_air_text(char * out, size_t n, const char * co2_fmt, const char * sep, const char * voc_fmt);

#endif
