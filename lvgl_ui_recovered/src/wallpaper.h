#ifndef TOON_WALLPAPER_H
#define TOON_WALLPAPER_H
/* wallpaper.h - the photo behind the dim screen (#165).
 *
 * There can be a second one for after sunset (settings.dim_wall_eve_on, dim_wall_eve); it swaps by itself, both are kept
 * on the Toon. The choice is settings.dim_wall: "" none, "own" the user's own photo (sent from the web page /foto), else the id of a
 * photo in the gallery (freetoon-integrations/wallpapers). One background job at a time fetches the photo when it is not on
 * the Toon yet, decodes and darkens it; the UI thread takes the result with wallpaper_poll(). A new choice is only stored
 * once its photo is there, so a failed download leaves the old one in place. */
#include "lvgl/lvgl.h"
#include "cam_pic.h"
#include <stddef.h>

#define WALL_OWN     "own"
#define WALL_MAX     200            /* photos in the gallery (FreeToon 1.0.54 takes the first 40) */
#define WALL_CATS    16             /* categories in the gallery; a photo of another one goes under "Overig" */
#define WALL_ROT_MAX 10             /* photos that take turns */
#define WALL_OWN_MAX (2 * 1024 * 1024)   /* bytes of an own photo; the web page sends about 150 KB */

/* A name that may go into a path or an address: "", or a-z, 0-9 and '-', at most 31. */
int wallpaper_id_ok(const char * id);
int wallpaper_list_ok(const char * list);   /* such names with commas, at most WALL_ROT_MAX */

/* ---- UI thread ---- */
void wallpaper_poll(void);          /* every second or so: starts what is needed, takes what is ready */
const lv_img_dsc_t * wallpaper_img(void);   /* the photo, as large as the screen; NULL = none */
void wallpaper_on_change(void (*fn)(void));  /* called when wallpaper_img() changes, before the old pixels are freed */
enum { WALL_DAY = 0, WALL_EVE };    /* which choice: the photo by day (or always), the one after sunset */
void wallpaper_choose(int slot, const char * id, const char * name);   /* "", "own" or an id: see above; name: for the settings window */
void wallpaper_start(void);         /* once: polls every second, from 10 s after the start */
enum { WALL_IDLE = 0, WALL_BUSY, WALL_FAILED };
int  wallpaper_state(int slot);         /* of the last wallpaper_choose() */
const char * wallpaper_shown_id(int slot);      /* the choice being fetched, else the stored one */

/* Several photos in turn (settings.dim_wall_rot[slot], dim_wall_list[slot], dim_wall_every). They are all kept on the Toon. */
void wallpaper_rot_set(int slot, int on);   /* on: starts with the present photo; off: goes on with one of them */
int  wallpaper_rot_tap(int slot, const char * id);        /* in or out of the list ("": empty it); 0: the list is full */
int  wallpaper_rot_has(int slot, const char * id);
int  wallpaper_rot_count(int slot);
void wallpaper_rot_tidy(void);               /* the gallery is there: photos it no longer has leave the lists */
int  wallpaper_any(int slot);       /* 1: a photo is chosen */
void wallpaper_own_for(int slot);   /* a new own photo becomes this choice */

/* ---- the gallery (the window of settings_wallpaper.c) ---- */
typedef struct { char id[32], nl[40], en[40]; int v, cat; cam_pic_t thumb; } wall_photo_t;   /* v: version of the picture; cat: its category or -1;
                                                                                              * thumb.px NULL: no preview (yet) */
typedef struct { char id[16], nl[24], en[24]; } wall_cat_t;
/* The list: at once when it is in RAM from the last time, and then a look whether it changed (wallpaper_gallery_newer); else
 * fetched. Previews come only for the photos asked for (wallpaper_thumbs_want), thumb_w x thumb_h px. */
void wallpaper_gallery_open(int thumb_w, int thumb_h, int radius, uint32_t bg);
int  wallpaper_gallery_newer(void);                       /* 1: a newer list waits */
void wallpaper_gallery_take_newer(void);                  /* use it; takes the old previews off the screen first */
int  wallpaper_gallery_state(void);                       /* WALL_BUSY; WALL_IDLE: it is there; WALL_FAILED */
int  wallpaper_gallery_count(void);                       /* 0 while busy */
const wall_photo_t * wallpaper_gallery_get(int i);
int  wallpaper_gallery_cats(void);
const wall_cat_t * wallpaper_gallery_cat(int i);
/* The previews of these photos (indices), and no others: those of other photos are freed, take them off the screen first. They
 * come one by one, each from RAM or else from the internet; wallpaper_thumbs_take() gives them to the photos. */
void wallpaper_thumbs_want(const int * idx, int n);
int  wallpaper_thumbs_take(void);                         /* how many came */
int  wallpaper_thumbs_state(void);                        /* WALL_BUSY; WALL_IDLE; WALL_FAILED: those that were not in RAM could not be fetched */
const cam_pic_t * wallpaper_gallery_own(void);            /* the preview of the own photo; px NULL: there is none */
void wallpaper_gallery_own_again(void);                   /* read it again, after a new one; takes it off the screen first */
void wallpaper_gallery_close(void);                       /* free the previews; take them off the screen first */

/* ---- the own photo (any thread) ---- */
int  wallpaper_own_path(char * out, size_t n);            /* 1 when there is one */
int  wallpaper_own_save(const char * tmp);                /* a JPEG file, removed afterwards. 0 ok and chosen, -1 not a photo the Toon can read, -2 not stored */
void wallpaper_own_delete(void);
unsigned wallpaper_own_ver(void);                         /* goes up with every new own photo and when it is removed */
#endif
