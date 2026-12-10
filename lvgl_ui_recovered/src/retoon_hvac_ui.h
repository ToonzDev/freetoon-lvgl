#ifndef TOON_RETOON_HVAC_UI_H
#define TOON_RETOON_HVAC_UI_H
/* ReToon's thermostat switch in FreeToon's screens (retoon_bridge.h,
 * retoon_hvac). After a fresh ReToon install the thermostat is off: the
 * boiler gets no heat request (only frost protection) while FreeToon shows a
 * normal setpoint. These screens then show "Verwarming staat uit in ReToon"
 * with "Verwarming aanzetten" (a confirm dialog, then the PIN gate, then
 * "hvac heat"). Nothing of this shows on the original software, nor in
 * client mode (the master's thermostat; the master decides). */
#include "lvgl/lvgl.h"

/* 1 = this Toon drives ReToon's thermostat (ReToon, not client mode). */
int  rt_hvac_ui_active(void);
/* 1 = warn now: active, and ReToon reports the thermostat off. */
int  rt_hvac_ui_warn(void);

/* The warning: a red, clickable block (hidden at first) of width w with the
 * text and an "Verwarming aanzetten" pill; the pill wraps under the text when
 * the block is narrow. font_px: the text size (design px, SF()). The caller
 * positions it and calls rt_hvac_banner_sync() from its refresh timer (the
 * first sync that shows it also brings it to the front). A tap opens the
 * confirm dialog. */
lv_obj_t * rt_hvac_banner_create(lv_obj_t * parent, lv_coord_t w, int font_px);
/* The same, but with fill = 1 it covers its whole parent (a tile); w is then
 * ignored. The title is font_px + 10, the button font_px + 4. */
lv_obj_t * rt_hvac_banner_create_ex(lv_obj_t * parent, lv_coord_t w, int font_px, int fill);
void       rt_hvac_banner_sync(lv_obj_t * banner);   /* show / hide (NULL ok) */

/* The confirm dialog (on the top layer) for on = 1 "aanzetten" / 0
 * "uitzetten". "Ja" goes through pin_gate, then retoon_set_hvac(on). done
 * (may be NULL) runs after the dialog closes, also on "Annuleren", so a
 * switch can show the real state again. */
void rt_hvac_confirm_open(int on, void (*done)(void));

#endif
