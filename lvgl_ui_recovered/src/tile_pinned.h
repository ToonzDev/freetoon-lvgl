#ifndef TOON_TILE_PINNED_H
#define TOON_TILE_PINNED_H
/* "Vastgepind" home tile (LT_PINNED): the Home Assistant devices flagged "Home" in the device
 * manager (ha_devices[].pin_home), one row each, as the strips of the old fixed home layout had
 * them: covers Open / Stop / Dicht + a position bar, lights and switches an on/off button (lights
 * a brightness bar), scripts Start and scenes Activeer. As many rows as fit the tile; a wide tile
 * puts each device on one line, a narrow one on two. Tap on the tile = the devices hub.
 * Build / update / forget as tile_smartplug.c. */
#include "lvgl/lvgl.h"

void pn_tile_tap(lv_event_t * e);                       /* make_tile() tap: the devices hub */
void pn_tile_build(lv_obj_t * tile, lv_obj_t * title);  /* make_tile() result */
void pn_tile_update(void);                              /* from the home refresh */
void pn_tile_preview(lv_obj_t * tile, lv_obj_t * title);   /* a picture of the tile for the add window; leaves the home tile alone */
void pn_tile_forget(void);                              /* home screen torn down */
int  pn_pinned_count(void);                             /* HA devices flagged "Home" now */

#endif
