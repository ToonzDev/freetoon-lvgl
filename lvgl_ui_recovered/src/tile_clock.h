#ifndef TOON_TILE_CLOCK_H
#define TOON_TILE_CLOCK_H
/* Clock / date home tile (LT_CLOCK): hours : minutes around a fixed colon, the localised
 * short date below. Placed from the layout; hidden when it is not in the layout (e.g.
 * replaced by a Klok Studio tile). No tap. Moved out of screen_home.c (#104, step 2);
 * build / update / forget as tile_smartplug.c. */
#include "lvgl/lvgl.h"

void ck_tile_build(lv_obj_t * parent);  /* creates and places the tile on the home screen root */
void ck_tile_update(void);              /* from the home refresh: time and date */
void ck_tile_forget(void);              /* home screen torn down */

#endif
