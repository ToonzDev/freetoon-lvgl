#ifndef TOON_HOME_INTERNAL_H
#define TOON_HOME_INTERNAL_H
/* home_internal.h - shared between screen_home.c and the tile_*.c files it hosts (#104).
 * Not for use outside the home screen. */
#include "lvgl/lvgl.h"

/* Shrink a label's font (never grow) so txt fits within max_w px without truncation; starts
 * at the label's design size base_px (screen_home.c). */
void fit_font(lv_obj_t * lbl, const char * txt, lv_coord_t max_w, int base_px);

/* Colour of an idle (not selected) button on a home tile for the current theme (screen_home.c). */
uint32_t home_idle_btn_bg(void);

#endif
