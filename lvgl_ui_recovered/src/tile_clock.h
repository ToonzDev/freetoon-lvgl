#ifndef TOON_TILE_CLOCK_H
#define TOON_TILE_CLOCK_H
/* Clock / date home tile (LT_CLOCK): hours : minutes around a fixed colon, with a
 * localised date below ("Woensdag 30 december", or "wo 30 dec" on a narrow tile).
 * The time is as big as the tile allows with a line left for the date; when no date
 * fits the width, the time gets the whole tile. Placed from the layout; hidden when
 * it is not in the layout (e.g. replaced by a Klok Studio tile). No tap. Moved out
 * of screen_home.c (#104, step 2); build / update / forget as tile_smartplug.c. */
#include "lvgl/lvgl.h"

lv_obj_t * ck_tile_build(lv_obj_t * parent);  /* creates and places the tile on the home screen root */
void ck_tile_update(void);              /* from the home refresh: time and date */
lv_obj_t * ck_tile_preview(lv_obj_t * parent, int w, int h);   /* a picture of the tile for the add window; leaves the home tile alone */
void ck_tile_forget(void);              /* home screen torn down */

#endif
