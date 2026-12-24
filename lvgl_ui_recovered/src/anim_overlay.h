#ifndef ANIM_OVERLAY_H
#define ANIM_OVERLAY_H

#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Time between two animation steps. A Toon 1 (slow ARM926) draws 20 frames
 * per second; the speeds in anim_overlay.c are scaled so things move as fast as before. */
#ifdef TOON1
#define ANIM_TICK_MS 50
#else
#define ANIM_TICK_MS 35
#endif

typedef enum {
    ANIM_EFFECT_NONE = 0,
    ANIM_EFFECT_BALLOONS,
    ANIM_EFFECT_CONFETTI,
    ANIM_EFFECT_SNOW,
    ANIM_EFFECT_FIREWORKS,
    ANIM_EFFECT_LEAVES,
    ANIM_EFFECT_HEARTS,
    ANIM_EFFECT_SINT,
    ANIM_EFFECT_CHRISTMAS,
    ANIM_EFFECT_EASTER,      /* Easter bunnies hopping over the tiles */
    ANIM_EFFECT_KINGSDAY,    /* orange crowns and Dutch flags falling */
    ANIM_EFFECT_BALLS,       /* balls that bounce on texts, buttons, images and the floor */
    ANIM_EFFECT_BLOCKS,      /* blocky pixel figures walking around */
    ANIM_EFFECT_COUNT
} anim_effect_t;

/* Initialize the animation overlay subsystem and transparent sys-layer container */
void anim_overlay_init(void);

/* Trigger an animation effect for duration_sec seconds */
void anim_overlay_trigger(anim_effect_t effect, int duration_sec);

/* Trigger an animation effect by name ("balloons", "confetti", "snow", ...: anim_effect_name()) */
void anim_overlay_trigger_by_name(const char * name, int duration_sec);

/* Stop any currently running animation immediately */
void anim_overlay_stop(void);

/* Query active state and current effect */
int anim_overlay_is_active(void);
anim_effect_t anim_overlay_get_current(void);

/* Names and UI titles */
const char * anim_effect_name(anim_effect_t effect);
const char * anim_effect_title(anim_effect_t effect);
anim_effect_t anim_effect_from_name(const char * name);

/* For tests: replace the clock the overlay reads (NULL = the real one), and
 * count the pieces that are actually on screen (0 when nothing plays). */
void anim_overlay_set_clock(time_t (*clock_fn)(void));
int anim_overlay_visible_count(void);

/* For tests: bounces on tiles and on the floor so far, balls whose centre is inside a tile,
 * balls that fell out of the screen (and were replaced) and heavy bounces. */
void anim_overlay_ball_stats(int * tile_hits, int * floor_hits, int * stuck_inside, int * dropped, int * heavy);

/* For tests: the highest tile (smallest top, in pixels) a bunny or block figure has stood on,
 * how often one jumped up to a higher tile, and how many are outside the screen now. */
void anim_overlay_walk_stats(int * best_top, int * jumps_up, int * outside);

/* For tests: paper garland flags on screen now (the balloons / birthday effect only, 0 otherwise). */
int anim_overlay_garland_count(void);

/* Tests: fireworks in the air now; keep n bursts going at once. */
int anim_overlay_fw_active(void);
void anim_overlay_fw_load(int n);
/* Tests: the snow that lies on the screen. */
void anim_overlay_snow_stats(int * cells, int * maxh, int * slides, int * drops, int * pieces);
void anim_overlay_snow_stick(int one_in);
int anim_overlay_snow_hmax(void);
/* For tests: small snow dots falling now (0 while the snow is paused for Santa and has fallen out). */
int anim_overlay_snow_falling(void);
int anim_overlay_snow_surface(int i, int box[4]);
/* For tests: the Christmas decorations shown now (0 when another effect plays), and
 * how often the lights changed so far. */
void anim_overlay_xmas_stats(int * ornaments, int * toppers, int * bulbs, int * light_steps);
/* For tests: ornament i's box, and obstacle i (a text, button or picture) of the screen,
 * as x1, y1, x2, y2. 0 = none. */
int anim_overlay_xmas_orn_box(int i, int box[4]);
int anim_overlay_xmas_obstacle(int i, int box[4]);
/* For tests: Santa passes started and presents dropped so far, whether the team flies now, and its box
 * (x1, y1, x2, y2; 0 when not flying). The Christmas effect only, 0 otherwise. */
void anim_overlay_santa_stats(int * passes, int * gifts, int * flying, int box[4]);
/* For tests: how often a present bounced on a text, button or picture so far. */
int anim_overlay_santa_bounces(void);

/* Periodic check for seasonal dates (Sinterklaas, New Year, winter snow, etc.) */
void anim_overlay_check_seasonal(void);

#ifdef __cplusplus
}
#endif

#endif /* ANIM_OVERLAY_H */

