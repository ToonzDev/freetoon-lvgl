#ifndef TOON_TILE_EFLOW_H
#define TOON_TILE_EFLOW_H
/* "Energiestroom" (LT_ENERGYFLOW): where the power in the house comes from and goes to.
 * The house in the middle, around it the sun (solar panels), the grid (net import /
 * export), gas (today) and an EV charger (a Home Assistant entity or Domoticz device,
 * chosen on the full page). Moving dots show where power flows now; the faster, the
 * more. A ring around the house shows how much of it comes from the sun and from the
 * grid. Tap the tile: the same picture on a full page, with names, today's figures and
 * the EV choice.
 *
 * Data: energy.h (grid, solar, gas today), the own history (solar today), tile_ext (the
 * EV value, entry TILE_EXT_EFLOW, setting eflow_ev). Nodes without data are left out. */
#include "lvgl/lvgl.h"

void eflow_tile_build(lv_obj_t * tile, lv_obj_t * title);   /* make_tile() result */
void eflow_tile_update(void);                               /* from the home refresh */
void eflow_tile_preview(lv_obj_t * tile, lv_obj_t * title);   /* a picture of the tile for the add window */
void eflow_tile_forget(void);                               /* home screen torn down */
void eflow_open_page(void);                                 /* the full page (tap) */

#ifdef SIM
/* Simulator: the page on its own, for screenshots. */
lv_obj_t * eflow_sim_page(void);
#endif

#endif
