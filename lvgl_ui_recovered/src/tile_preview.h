#ifndef TOON_TILE_PREVIEW_H
#define TOON_TILE_PREVIEW_H
/* tile_preview: small pictures of home tiles, made when they are needed (no pictures in the binary).
 *
 * A picture is made in two steps by the tile's own build code: the tile is built off-screen at the size it
 * would have (tile_waste.c, tile_sonos.c, tile_water.c and tile_energy.c do it for real, with the real data;
 * the other types show their card and name until they have their own preview function), photographed with
 * lv_snapshot, and shrunk by averaging. Each step is one tick of an lv_timer (the shrinking, a few rows at a
 * time), so the screen keeps answering while the pictures appear. Only thumbnails that were created get
 * a picture: build the thumbnails of the tab that is shown, nothing else. Finished pictures are kept in a
 * cache (so going back to a tab is at once) until tile_thumb_cache_clear().
 *
 *   lv_obj_t * t = tile_thumb_create(parent, LT_WASTE, 3, 2, tile_thumb_zoom(60), NULL);   // 60 % of the real tile
 *   lv_obj_set_pos(t, x, y);
 *
 * The thumbnail is an object of the size of the shrunken tile; clicks go to its parent (not clickable itself). */
#include "lvgl/lvgl.h"
#include <stdint.h>

/* A real preview exists for this type (otherwise the thumbnail is the card with the name). */
int  tile_preview_real(int type);

/* The size in px of a tile of wc x hc grid cells on this screen (the margin between tiles taken off). */
void tile_preview_px(int wc, int hc, int * w, int * h);

/* The zoom (1/256) for a thumbnail that is `percent` % of the real tile on a Toon 1 screen, and about the same
 * share of the screen on a bigger one. */
int  tile_thumb_zoom(int percent);

/* The size in px of such a thumbnail. */
void tile_thumb_px(int wc, int hc, int zoom, int * w, int * h);

/* A thumbnail of a wc x hc tile of `type`; `title` is shown on the card for types without a preview of their own
 * (NULL: the type's name). type -1: a generic card (a Marketplace app: `title` is its name). */
lv_obj_t * tile_thumb_create(lv_obj_t * parent, int type, int wc, int hc, int zoom, const char * title);

/* Stop the pictures that are still waiting (a tab was left, the window closed). Thumbnails keep what they have. */
void tile_thumb_cancel_all(void);

/* Forget every finished picture (the window closed). One that is still shown is freed with its last thumbnail:
 * LVGL tells a window that it is being deleted before its children go. */
void tile_thumb_cache_clear(void);

/* How many pictures are waiting or in the making (sim test). */
int  tile_thumb_pending(void);

#ifdef SIM
/* sim test: build the tile of `type` at wc x hc cells on the top layer (not photographed); the test deletes it. */
lv_obj_t * tile_preview_sim_build(int type, int wc, int hc);
int  tile_thumb_cached(void);   /* finished pictures in memory */
#endif

#endif
