#ifndef TOON_RADAR_PLAYER_H
#define TOON_RADAR_PLAYER_H

#include "lvgl/lvgl.h"
#include "display.h"
#include "radar_math.h"

/* The radar's frame builder: converts the Buienradar GIF (WEATHER_RADAR_FILE) into
 * a set of ready-to-draw w x h images, a little at a time so the screen stays
 * usable. Shared by the rain screen (screen_forecast.c) and the home tile / dim
 * block (radar_view.c).
 *
 * The GIF is decoded in a thread (gifdec is plain C) into two hand-over
 * buffers. The UI thread scales each decoded frame in strips through an
 * off-screen box and lv_snapshot, one strip per timer step, never while a
 * finger is on the screen and only while the owner's screen is on show. The
 * result is a plain TRUE_COLOR image per frame: playing is only an image swap.
 *
 * A builder is created with rp_build_start(), runs on its own timer, tells the
 * owner about each finished frame (on_frame) and about the end (on_done), and
 * is freed by the owner with rp_build_free(). The owner decides what to show,
 * when to play, and what to do with the finished set (rp_build_take()). */

#define RP_MAX_FRAMES RADAR_FRAMES

typedef struct {
    lv_img_dsc_t * img;         /* lv_snapshot: LV_IMG_CF_TRUE_COLOR, w x h */
    uint32_t       delay_ms;    /* how long this frame stays on screen */
} rp_frame_t;

typedef struct {
    rp_frame_t f[RP_MAX_FRAMES];
    int        n;
} rp_set_t;

/* Free the images of a set (the set itself is the owner's). */
void rp_set_free(rp_set_t * set);

typedef enum {
    RP_ANCHOR_TOP_LEFT,         /* zoomed from the top-left: the crop takes the bottom / right
                                 * (a tile: the frame's time stamp, top-left, stays in view) */
    RP_ANCHOR_LEFT_VCENTER,     /* crop only on the right, centred vertically (the rain screen) */
} rp_anchor_t;

typedef struct rp_builder rp_builder_t;

typedef struct {
    const char * path;          /* the GIF as lv_fs knows it ("S:/tmp/..."), also readable by stdio */
    lv_obj_t *   parent;        /* the off-screen scaling box lives here */
    int          w, h;          /* size of the converted frames */
    int          first, last;   /* hand over GIF frames first..last; the ones before `first` are
                                 * only decoded (a later frame is drawn on them) */
    uint32_t     bg;            /* colour behind the rounded corners */
    int          radius;        /* corner radius of the picture */
    int          frame_look;    /* 1: the corners also show the frame as the rain screen draws it
                                 * (card colour, 1 px border) behind the picture */
    rp_anchor_t  anchor;
    int          delay_min_ms;  /* a frame delay below this ... */
    int          delay_fallback_ms;   /* ... is replaced by this */
    int          one_go;        /* scale the first frame in one go (nothing on show yet) */

    int  (*on_show)(void * ctx);                         /* the owner's screen is on show: only then it runs */
    void (*on_frame)(void * ctx, const rp_frame_t * f);  /* a frame is finished (already in the set) */
    void (*on_done)(void * ctx);                         /* the end: all frames, or the GIF ended / failed.
                                                          * Take the frames and rp_build_free() here. */
    void * ctx;
} rp_cfg_t;

/* Start converting. NULL: could not start (out of memory; in the web build, without a
 * decode thread, also a GIF that does not open). With the thread a GIF that does not
 * open ends in on_done with no frames. */
rp_builder_t * rp_build_start(const rp_cfg_t * cfg);

/* The frames finished so far (valid until the builder is freed or the set taken). */
const rp_set_t * rp_build_frames(const rp_builder_t * b);

/* The file the frames come from, as it was when it was read (it may have been
 * replaced since). 0: not read yet (or it did not open). Also in on_done. */
int rp_build_source(rp_builder_t * b, rp_file_id_t * id);

/* Move the finished frames to `out` (the builder keeps none). */
void rp_build_take(rp_builder_t * b, rp_set_t * out);

/* Stop and free everything, also the frames not taken. Safe in on_done. */
void rp_build_free(rp_builder_t * b);

/* A finger is on the screen. */
int rp_touch_down(void);

#endif
