#ifndef TOON_TILE_WXNOW_H
#define TOON_TILE_WXNOW_H
/* "Weer nu" home tile (LT_WEATHER_NOW): the dim screen's outside-temperature block on the
 * home screen (wxblock.c), the place from the weather settings as its title; tap = weather
 * screen. Moved out of screen_home.c (#104, step 2); build / update / forget as tile_water.c. */
#include "lvgl/lvgl.h"

const char * wxn_tile_title(void);                         /* the place, or "Buiten" */
void wxn_tile_build(lv_obj_t * tile, lv_obj_t * title);    /* make_tile() result */
void wxn_tile_update(void);                                /* from the home refresh */
void wxn_tile_preview(lv_obj_t * t, lv_obj_t * title);      /* a picture of the tile for the add window; leaves the home tile alone */
void wxn_tile_forget(void);                                /* home screen torn down */

#endif
