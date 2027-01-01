#ifndef TOON_TILE_NEWS_H
#define TOON_TILE_NEWS_H
/* News on the home screen: the RSS ticker (LT_NEWS_TICKER: its own box in a layout cell, or the
 * full-width strip), the custom-layout headline summary tile (LT_NEWS_SUMMARY) and the news
 * reader (headline list per feed + reading pane, on the top layer). Tap on either = the reader.
 * screen_home_set_ticker_speed() and screen_home_open_news() (screens.h) live here too.
 * Moved out of screen_home.c (#104, step 2); build / update / forget as tile_smartplug.c. */
#include "lvgl/lvgl.h"

void nw_tap(lv_event_t * e);                  /* ticker / summary tap: open the news reader */
void nw_sum_build(lv_obj_t * tile);
void nw_sum_preview(lv_obj_t * tile);
lv_obj_t * nw_ticker_preview(lv_obj_t * parent, int w, int h);   /* a whole card (its own look) for the add window */   /* a picture of the summary tile for the add window; leaves the home tile alone */           /* LT_NEWS_SUMMARY make_tile() result */
void nw_sum_update(void);                     /* from the home refresh */
lv_obj_t * nw_ticker_build(lv_obj_t * root);  /* the ticker, on a page; returns the tile */
void nw_ticker_update(int on_show);           /* from the home refresh and at a page change: text + visibility; on_show: its page is */
void nw_ticker_anim_sync(lv_obj_t * home_root); /* scroll only while the ticker can be seen */
void nw_modal_update(void);                   /* from the home refresh: rebuild an open reader */
void nw_modal_dismiss(void);                  /* screen_home_dismiss_modals() */
void nw_sum_forget(void);                     /* the tile is deleted */
void nw_ticker_forget(void);

#ifdef SIM
lv_obj_t * nw_sim_obj(int which);              /* sim test: the buttons, the QR popup and the title of the article page */
void nw_sim_article(int i, int qr);           /* sim: the article page, with its QR popup when qr */
#endif

#endif
