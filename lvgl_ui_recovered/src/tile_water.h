#ifndef TOON_TILE_WATER_H
#define TOON_TILE_WATER_H
/* Water home tile (the fourth tile of the right column, slot TILE_SLOT_WATER): the meter
 * reading or today's use as the big number, the flow below it, and a spinner while water
 * runs. Sources: every water source behind energy.h (HomeWizard, meter adapter, Eneco).
 * Moved out of screen_home.c (#104, step 2); same build / update / forget pattern as
 * tile_wifiqr.c and tile_flows.c.
 *
 * The two value labels are also where an app bound to this slot shows its value
 * (screen_home.c's slot rendering), so wt_tile_build() hands them back. */
#include "lvgl/lvgl.h"

/* Builds the big number, the flow line and the spinner on the tile (make_tile() result). */
void wt_tile_build(lv_obj_t * tile, lv_obj_t ** main_out, lv_obj_t ** sub_out);
/* From the home refresh. slot_active: an app or another tile type is bound to this slot,
 * then the value labels are left alone (the spinner still follows the flow, as before). */
void wt_tile_update(int slot_active);
void wt_tile_preview(lv_obj_t * tile);   /* a picture of the tile for the add window; leaves the home tile alone */
void wt_tile_forget(void);      /* home screen torn down */

#endif
