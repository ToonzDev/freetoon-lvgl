/*
 * Round thermostat home tile (LT_THERMO_DIAL): the ring of the thermostat screen (thermo_ring.h) with the setpoint big
 * and the room temperature under it, and, where they fit, the four stands (Comfort / Thuis / Slapen / Weg).
 * A tap in the middle opens the thermostat screen.
 *
 * What is where follows the size of the tile:
 *   wide       the ring at the left, the four stands in a column at the right (with their temperatures when there is room)
 *   wide, low  the ring at the left, the boiler and the program in words at the right
 *   tall       the ring with the stands under it: four in a row, or two rows of two
 *   otherwise  the ring alone; the stand that runs is between the - and + buttons
 */
#ifndef TILE_DIAL_H
#define TILE_DIAL_H

#include "lvgl.h"

/* Fill a tile made by the home screen (make_tile). on_open: tap in the
 * middle (the thermostat screen). Update once a second. */
void td_tile_build(lv_obj_t * tile, lv_obj_t * title, lv_event_cb_t on_open,
                   int keep_bottom);   /* > 0: above this line of the screen the top right corner is taken (the gear): no stand there */
void td_tile_update(void);
void td_tile_preview(lv_obj_t * tile, lv_obj_t * title);   /* a picture of the tile for the add window; leaves the home tile alone */

#endif
