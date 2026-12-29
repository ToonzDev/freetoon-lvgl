#ifndef TOON_TILE_FAMILY_H
#define TOON_TILE_FAMILY_H
/* Familie home tile (the second tile of the right column, slot TILE_SLOT_FAMILY): the places
 * of up to three people from Home Assistant (Life360), and the location map a tap opens.
 * Moved out of screen_home.c (#104, step 2); same build / update / forget pattern as
 * tile_water.c. The labels of people A and B are also where an app bound to this slot shows
 * its value (screen_home.c's slot rendering), so fam_tile_build() hands them back. */
#include "lvgl/lvgl.h"

void fam_tile_build(lv_obj_t * tile, lv_obj_t ** a_out, lv_obj_t ** b_out);
/* From the home refresh. slot_active: an app or another tile type is bound to this slot. */
void fam_tile_update(int slot_active);
lv_obj_t * fam_tile_label_c(void);      /* person C (the "local:family" slot rendering sets it) */
void fam_tile_preview(lv_obj_t * t);   /* a picture of the tile for the add window; leaves the home tile alone */
void fam_tile_forget(void);             /* home screen torn down */

void fam_map_open(void);                /* the Life360 map (no-op when it is already open) */
void fam_map_close_all(void);
void fam_map_stop_timer(void);          /* screen_home_destroy(): stop the map's download timer (the map itself is closed by fam_map_close_all()) */

#endif
