#ifndef TOON_TILE_SONOS_H
#define TOON_TILE_SONOS_H
/* Sonos home tile (LT_SONOS): what the Sonos marketplace app reports (latest_value as the
 * main line, latest_subtitle below it). Tap = the app's own screen. Moved out of
 * screen_home.c (#104, step 2); build / update / forget as tile_smartplug.c. */
#include "lvgl/lvgl.h"

void so_tile_tap(lv_event_t * e);   /* make_tile() tap: the Sonos app's screen */
void so_tile_build(lv_obj_t * tile); /* make_tile() result */
void so_tile_update(void);          /* from the home refresh */
void so_tile_preview(lv_obj_t * t); /* a picture of the tile for the add window; leaves the home tile alone */
void so_tile_forget(void);          /* home screen torn down */

#endif
