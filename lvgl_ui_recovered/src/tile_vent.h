#ifndef TOON_TILE_VENT_H
#define TOON_TILE_VENT_H
/* Ventilatie home tile (slot TILE_SLOT_VENT): the Itho mode, a fan that spins with the real
 * rpm, Laag / Hoog / Auto / Timer buttons (virtual-remote commands, or relays via Homey),
 * and % / rpm / who sent the last command. Moved out of screen_home.c (#104, step 2); same
 * build / update / forget pattern as tile_water.c. The mode line and the % / rpm line are
 * also where an app bound to this slot shows its value, so vt_tile_build() hands them back. */
#include "lvgl/lvgl.h"

/* tile, its title label (make_tile() result) */
void vt_tile_build(lv_obj_t * tile, lv_obj_t * title, lv_obj_t ** state_out, lv_obj_t ** line_out);
/* From the home refresh. slot_active: an app or another tile type is bound to this slot. */
void vt_tile_update(int slot_active);
/* The slot shows the ventilation again / an app took it over. */
void vt_slot_own(void);
void vt_slot_app(void);
void vt_tile_preview(lv_obj_t * t, lv_obj_t * title);   /* a picture of the tile for the add window; leaves the home tile alone */
void vt_tile_forget(void);      /* home screen torn down */

#endif
