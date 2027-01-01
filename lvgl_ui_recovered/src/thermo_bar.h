#ifndef TOON_THERMO_BAR_H
#define TOON_THERMO_BAR_H
#include "lvgl/lvgl.h"
/* The bar a thermostat tile shows over its stands while a holiday runs (thermo_quick.c): [Weg 17.0°] Vakantie tot
 * 7 jan 17:00 [Stoppen...]. Low and wide: one line. Tall (h >= 80): a card, for the stands column of a wide tile.
 * A tap anywhere, also on Stoppen..., calls on_open (the thermostat screen, which has the Stop button). */
lv_obj_t * thermo_bar_create(lv_obj_t * parent, int x, int y, int w, int h, lv_event_cb_t on_open);
void thermo_bar_update(lv_obj_t * bar);      /* texts and what fits, from the holiday now */
#endif
