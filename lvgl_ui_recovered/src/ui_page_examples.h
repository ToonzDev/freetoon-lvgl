#ifndef UI_PAGE_EXAMPLES_H
#define UI_PAGE_EXAMPLES_H
/* ui_page_examples: the window "Voorbeeldpagina's" of the layout editor. Each topic of page_examples.c that this Toon has
 * enough for, as a small picture of the whole page, drawn from the real tiles (tile_preview.c). A tap picks one. */
#include "lvgl/lvgl.h"

/* pick() is called after the window has closed. */
lv_obj_t * ui_page_examples_open(int page, int need_thermostat, void (*pick)(int topic));
void       ui_page_examples_close(void);
#ifdef SIM
int        ui_page_examples_sim_count(void);            /* -1: not open */
lv_obj_t * ui_page_examples_sim_card(int i, int * topic);
#endif
#endif
