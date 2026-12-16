/* wasteicon: the waste icon - a grey kliko behind, the waste type in front, in the style of the
 * weather icons (see gen_waste_icons.py). Two tinted layers inside one plain object, so it can be
 * placed, hidden and deleted like any other widget. */
#ifndef WASTEICON_H
#define WASTEICON_H

#include "lvgl/lvgl.h"
#include "wastekind.h"

/* A transparent square object of `sz` px with the two layers inside. Not clickable, so a tap goes to the tile. */
lv_obj_t * wasteicon_create(lv_obj_t * parent, int sz);
/* Show the icon of the waste `label` ("Papier", "GFT + PMD", ...) at `sz` px (any size; the largest
 * native size that fits is shown 1:1 and centred, only below the smallest one it is scaled down).
 * `dim` (0..255) fades it, 255 = full. */
void wasteicon_set(lv_obj_t * icon, const char * label, int sz, unsigned dim);
/* The same, with the colours for a light (1) or dark (0) background given by the caller: the dim
 * screen is always dark (black, or a dark theme tile with settings.dim_theme), so it asks for the
 * dark colours also when the tiles are in light mode. */
void wasteicon_set_on(lv_obj_t * icon, const char * label, int sz, unsigned dim, int light);

#endif
