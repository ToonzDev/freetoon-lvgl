#ifndef TOON_LAYOUT_PICK_H
#define TOON_LAYOUT_PICK_H
/* layout_pick: another saved layout on the screen, without a restart (#155).
 *
 * layout_use() stores the layout that goes, loads the other one with what its tiles show (lc_switch()) and builds the
 * home screen again (ui_refresh_home()). The window "Indeling kiezen" is the quick way to it: hold the page dots of the
 * home screen. UI thread only. */
#include "lvgl/lvgl.h"

int  layout_use(const char * name);      /* "" = Standaard. Not from an event of an object of the home screen: that one is
                                          * deleted here. 0 = it was in use already, nothing happened */
void layout_pick_open(lv_obj_t * home);  /* the window, over the home screen */
void layout_pick_close(void);
#ifdef SIM
lv_obj_t * layout_pick_sim_obj(int which);   /* -1 the card, -2 Tegelindeling..., -3 Sluiten, 0.. the layouts; NULL = not there */
#endif
#endif
