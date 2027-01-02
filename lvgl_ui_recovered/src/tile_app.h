#ifndef TOON_TILE_APP_H
#define TOON_TILE_APP_H
/* An app's own tile (#187): the loader, the data it may ask for, and the guard. The side of the apps: ft_tile_api.h.
 *
 * The guard: a tile runs inside toonui, so its crash is a crash of FreeToon. The id of the app that is running is kept
 * in a small shared file in RAM, which survives the crash. The next start finds it there, switches that tile off and
 * tells the user; else the crash guard of FreeToon would blame (and roll back) FreeToon itself. A tile that was
 * switched off stays off until the app is updated, or the user taps it to try again.
 *
 * UI thread only, except tile_app_rescan(). */
#include "lvgl/lvgl.h"

void tile_app_init(void);                       /* at the start, after the settings and the message store */
void tile_app_rescan(void);                     /* any thread: apps were installed, updated or removed */
int  tile_app_has(const char * id);             /* this app brings a tile of its own, or a block for the dim screen */
int  tile_app_dim_size(const char * id, int * w, int * h);      /* it has such a block: 1, and its smallest size in cells. Loads the library */
int  tile_app_cfg_file(const char * id, int remove_it);         /* any thread: the app kept settings (cfg_set): 1 */

/* The Integratie tile `tile` shows the app `id` (NULL or another kind of content: ""). 1 = the app draws it (or its text
 * why not), the caller hides its own labels. corner_w/h: what the settings button covers of it. */
int  tile_app_render(lv_obj_t * tile, const char * id, int corner_w, int corner_h);
/* The same for an Integratie block of the dim screen. has_values: the app has a value to show when it does not draw the
 * block. bg: the colour behind the block. */
int  tile_app_render_dim(lv_obj_t * box, const char * id, int has_values, uint32_t bg);
int  tile_app_tap(lv_obj_t * tile);             /* 1 = handled; 0: open the app's screen */
void tile_app_frame(void);                      /* after each refresh of the home and the dim screen, and when one comes or goes */

/* For the crash handler (async-signal-safe): an app was running, or this address is in the code of one? It is remembered. */
void tile_app_crashed_at(const void * pc, const void * lr);

#ifdef SIM
int  tile_app_sim_count(void);                  /* tiles drawn by an app now */
int  tile_app_sim_unpaired(void);               /* drawings whose start was missed: 0 */
#endif
#endif
