#ifndef TOON_PAGE_EXAMPLES_H
#define TOON_PAGE_EXAMPLES_H
/* page_examples: ready-made home pages by topic, and tiles for the free places of a page (#186).
 *
 * An example is a fixed arrangement of places. Each place has a list of tiles that suit the topic: the first one that
 * has something to show on this Toon (a source is set up, pe_works()) and is not on the page yet gets it. So every Toon
 * gets a full page, and no tile that says "not set up". Only data and rules: no LVGL, nothing is saved here. */
#include "layout.h"

int          pe_works(int type);          /* this kind of tile has something to show on this Toon */
int          pe_count(void);              /* topics, also those this Toon has too little for */
const char * pe_name(int topic);
/* The tiles of the example for page `page`; returns how many, 0 = too little for this topic on this Toon.
 * need_thermostat: no other page has one, so this one gets it (the home screen always has a thermostat). */
int          pe_make(int topic, int page, int need_thermostat, layout_tile_t * out, int max);
/* Tiles for the free places of page `page` of L: what goes with the tiles that are there first. shown: the kinds (1 << LT_x)
 * that an Integratie tile of the page shows already. */
int          pe_fill(const layout_t * L, int page, unsigned shown, layout_tile_t * out, int max);
int          pe_type_of(const char * binding);   /* "local:clock" -> LT_CLOCK; LT_NONE: no tile of its own */

#endif
