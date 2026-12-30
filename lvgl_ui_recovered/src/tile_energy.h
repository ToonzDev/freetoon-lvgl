#ifndef TOON_TILE_ENERGY_H
#define TOON_TILE_ENERGY_H
/* Energy home tile (the first tile of the right column, slot TILE_SLOT_ENERGY): live power,
 * the dynamic electricity price with the cheapest hour (#44), today's totals of the house and the
 * panels when switched on and when there is room (#147), gas used today, and the NILM device label
 * for 10 s after a step change. Moved out of screen_home.c (#104, step 2);
 * same build / update / forget pattern as tile_water.c.
 *
 * The watts and gas labels are also where an app bound to this slot shows its value
 * (screen_home.c's slot rendering), so et_tile_build() hands them back. */
#include "lvgl/lvgl.h"

/* Builds the labels on the tile (make_tile() result, with its title); w x h is the tile's size,
 * which picks the size of the watts. */
void et_tile_build(lv_obj_t * tile, lv_obj_t * title, int w, int h, lv_obj_t ** main_out, lv_obj_t ** sub_out);
/* From the home refresh. slot_active: an app or another tile type is bound to this slot,
 * then the energy values are left alone (the NILM label still follows its events). */
void et_tile_update(int slot_active);
/* The slot shows the energy values again / an app took it over: show or hide this tile's own
 * extra labels and place the shared ones. */
void et_slot_own(void);
void et_slot_app(void);
void et_tile_preview(lv_obj_t * t, lv_obj_t * title, int w, int h);   /* a picture of the tile for the add window */
void et_tile_forget(void);      /* home screen torn down */

#endif
