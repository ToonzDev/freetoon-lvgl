#ifndef UI_STATE_H
#define UI_STATE_H

/* ui_state: the on / off marker of a function (docs/ui-polish/STYLEGUIDE.md, "On / off").
 *
 *   on  = the word "aan" / "on", small, in UI_OK (green)
 *   off = the word "uit" / "off", small, in THEME_TEXT_DIM (off is a normal state, not a fault: no
 *         warning colour)
 *
 * Besides on / off there are two condition words (see ui_state_marker_text()): amber (WARN) and red (BAD).
 *
 * It is a child of `parent` (a tile, card or list row), placed with lv_obj_align() at `align` + the
 * offsets, and is not clickable: a tap goes to the parent. Use it wherever a thing can be switched
 * on or off and the list should show which. Things that have no on / off get no marker. */

#include "lvgl.h"

lv_obj_t * ui_state_marker(lv_obj_t * parent, int on, lv_align_t align, lv_coord_t x_off, lv_coord_t y_off);

/* A function that is always there but can be well or not (WiFi) has no on / off: it shows a word for its
 * condition instead, in the colour of the state. UI_STATE_OFF / UI_STATE_ON are the plain on / off markers. */
enum { UI_STATE_OFF = 0, UI_STATE_ON = 1, UI_STATE_WARN = 2, UI_STATE_BAD = 3 };
lv_obj_t * ui_state_marker_text(lv_obj_t * parent, int state, const char * text, lv_align_t align, lv_coord_t x_off, lv_coord_t y_off);
void ui_state_marker_set(lv_obj_t * marker, int state, const char * text);   /* change the word and colour later */

/* The red number in the corner of a button or a tile: something is waiting there (messages, updates). Made hidden;
 * the caller places it. 0 hides it, more than 9 reads "9+". A tap goes to what is under it. */
lv_obj_t * ui_count_badge(lv_obj_t * parent);
void ui_count_badge_set(lv_obj_t * badge, int n);

/* Colours again after the light / dark mode changed. */
void ui_state_marker_retheme(lv_obj_t * marker);

#endif /* UI_STATE_H */
