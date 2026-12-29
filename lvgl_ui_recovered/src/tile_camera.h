#ifndef TOON_TILE_CAMERA_H
#define TOON_TILE_CAMERA_H
/* The Camera tiles of the home screen (LT_CAMERA, LT_CAMERA2..4; BACKLOG 154): the picture of a camera, a new one every
 * settings.cam_tile_secs[k] seconds. Only while the tile is on show: its page is up, the screen is not dimmed and no
 * camera is full screen. An old picture (more than a minute) gets its time, one of more than an hour old goes. Without
 * a picture: an icon and the camera's name, as before. */
#include "lvgl/lvgl.h"

void camtile_build(int k, lv_obj_t * tile, uint32_t accent);   /* fill the empty tile of camera k */
void camtile_forget(void);                                     /* the home screen was deleted; the pictures stay */
void camtile_reset(int k);                                     /* its settings changed: start again */
#ifdef SIM
void camtile_sim_put(int k, const char * jpg, int age_s);      /* this picture, taken age_s seconds ago */
void camtile_sim_fails(int k, int n);
int  camtile_sim_state(int k);                                 /* -1 no tile, 0 the icon, 1 a picture */
const char * camtile_sim_text(int k, int which);               /* 0 the line on the picture, 1 the name, 2 the line under it */
int  camtile_sim_wants(int k);                                 /* 1 = the worker would fetch for it now */
#endif
#endif
