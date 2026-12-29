#ifndef TOON_CAM_PIC_H
#define TOON_CAM_PIC_H
/* A camera picture (JPEG) made to fit a home tile: decoded, scaled and with round corners, all in one go so that drawing
 * it costs no more than any other picture. No LVGL objects and no floats: runs on the thread of tile_camera.c. */
#include "lvgl/lvgl.h"

typedef struct { lv_color_t * px; int w, h; } cam_pic_t;     /* px: malloc'ed */

/* How a sw x sh picture goes into a room of w x h: it fills the room when that cuts off at most a third of it, else it
 * is shown whole (a doorbell's upright picture in a wide tile). ow x oh: its size in the room; cx, cy, cw, ch: the part
 * of the picture that is shown. */
void cam_pic_fit(int sw, int sh, int w, int h, int * ow, int * oh, int * cx, int * cy, int * cw, int * ch);

/* 0 = ok. The caller frees out->px. A progressive JPEG or a damaged file gives -1. */
int cam_pic_load(const char * path, int w, int h, cam_pic_t * out);

/* Round the corners: outside them the colour of the tile, which goes from `top` to `bottom` over `full` rows, with the
 * picture's first row at row y0. */
void cam_pic_round(cam_pic_t * p, int radius, uint32_t top, uint32_t bottom, int y0, int full);
#endif
