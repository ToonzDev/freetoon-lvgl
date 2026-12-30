#ifndef TOON_HOME_INTERNAL_H
#define TOON_HOME_INTERNAL_H
/* home_internal.h - shared between screen_home.c and the tile_*.c files it hosts (#104).
 * Not for use outside the home screen. */
#include "lvgl/lvgl.h"

/* Shrink a label's font (never grow) so txt fits within max_w px without truncation; starts
 * at the label's design size base_px (screen_home.c). */
void fit_font(lv_obj_t * lbl, const char * txt, lv_coord_t max_w, int base_px);
/* The same in the screen's SF() font steps (use this for text that was SF(design_px) before). */
void fit_font_sf(lv_obj_t * lbl, const char * txt, lv_coord_t max_w, int design_px);

/* Colour of an idle (not selected) button on a home tile for the current theme (screen_home.c). */
uint32_t home_idle_btn_bg(void);

/* The card of a home tile (screen_home.c): same size, colour, corners, padding, hidden bar and title as
 * make_tile() gives. For previews of a tile (tile_preview.c). Returns the card; *title_out the title label. */
lv_obj_t * home_tile_card(lv_obj_t * parent, int w, int h, uint32_t accent, const char * title, lv_obj_t ** title_out);

/* Previews of tiles that are built in screen_home.c itself (tile_preview.c). */
void home_agenda_preview(lv_obj_t * tile, lv_obj_t * title);
void home_camera_preview(lv_obj_t * tile, lv_obj_t * title);
void home_lights_preview(lv_obj_t * tile, lv_obj_t * title);
void home_radar_preview(lv_obj_t * tile, lv_obj_t * title);
lv_obj_t * home_forecast_preview(lv_obj_t * parent, int w, int h);   /* a whole card (its own look) */
lv_obj_t * home_thermostat_preview(lv_obj_t * parent, int w, int h);
lv_obj_t * home_rain_preview(lv_obj_t * parent, int w, int h);

#endif
