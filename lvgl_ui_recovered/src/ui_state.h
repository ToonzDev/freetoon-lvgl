#ifndef UI_STATE_H
#define UI_STATE_H

/* ui_state: the on / off marker of a function (docs/ui-polish/STYLEGUIDE.md, "On / off").
 *
 *   on  = the word "aan" / "on", small, in UI_OK (green)
 *   off = the word "uit" / "off", small, in THEME_TEXT_DIM (off is a normal state, not a fault: no
 *         warning colour)
 *
 * It is a child of `parent` (a tile, card or list row), placed with lv_obj_align() at `align` + the
 * offsets, and is not clickable: a tap goes to the parent. Use it wherever a thing can be switched
 * on or off and the list should show which. Things that have no on / off get no marker. */

#include "lvgl.h"

lv_obj_t * ui_state_marker(lv_obj_t * parent, int on, lv_align_t align, lv_coord_t x_off, lv_coord_t y_off);

/* Colours again after the light / dark mode changed. */
void ui_state_marker_retheme(lv_obj_t * marker);

#endif /* UI_STATE_H */
