/* Flame flicker of the heating glyphs: the radiator glyph (icon_radiator,
 * _1 .. _4) on the dim screens, the home thermostat tile and the thermostat
 * screen, and the plain flame (icon_flame, _1 .. _4) of the round thermostat
 * tile and of the dim screen's state line. */
#include "lvgl/lvgl.h"
#include "icons.h"
#include "ui_lazy.h"
#include "flame_anim.h"

/* ---- flame flicker ---------------------------------------------------------
 * Each glyph exists in 5 shapes (gen_icons.py): shape 0 is the still glyph,
 * 1 .. 4 have the flame a little different. A 200 ms timer per glyph plays
 * 8 steps of flame_seq while the glyph is shown (5 frames per second, nothing
 * runs for a hidden glyph). The fill copies inside the radiator glyph (see
 * dim_flame_apply in screen_dim.c) get the same frame, so the fill keeps
 * following the flame. Which set a glyph uses follows from the picture it
 * shows when it is attached. */
int flame_anim_enabled = 1;
#define FLAME_ANIM_MS   200
#define FLAME_ANIM_MAX  8       /* dim x2, home tile, thermostat screen, round tile/block */
static const lv_img_dsc_t * const radiator_shapes[] = { &icon_radiator, &icon_radiator_1, &icon_radiator_2, &icon_radiator_3, &icon_radiator_4 };
static const lv_img_dsc_t * const flame_shapes[]    = { &icon_flame, &icon_flame_1, &icon_flame_2, &icon_flame_3, &icon_flame_4 };
static const uint8_t flame_seq[] = { 0, 1, 2, 3, 2, 4, 1, 2 };      /* 8 steps of 200 ms: big swings, so it shows from a distance */
#define FLAME_SEQ_N ((int)sizeof flame_seq)
typedef struct { lv_obj_t * img; lv_timer_t * tm; const lv_img_dsc_t * const * shapes; } flame_slot_t;
static flame_slot_t flame_anim[FLAME_ANIM_MAX];

static void flame_set_frame(flame_slot_t * s, int f) {
    lv_obj_t * img = s->img;
    const lv_img_dsc_t * d = s->shapes[flame_seq[f % FLAME_SEQ_N]];
    if (lv_img_get_src(img) == d) return;
    /* lv_img_set_src() resets the pivot to the picture's centre; the home tile
     * zooms its glyph from the top-left (pivot 0,0), so keep the pivot or the
     * glyph jumps a few px to the right. */
    lv_point_t pv;
    lv_img_get_pivot(img, &pv);
    ui_img_set_src(img, d);
    lv_img_set_pivot(img, pv.x, pv.y);
    for (int i = 0; i < 2; i++) {                       /* the fill copies */
        lv_obj_t * clip = lv_obj_get_child(img, i);
        lv_obj_t * in = clip ? lv_obj_get_child(clip, 0) : NULL;
        if (in) lv_img_set_src(in, d);
    }
}

static void flame_anim_cb(lv_timer_t * t) {
    flame_slot_t * s = (flame_slot_t *)t->user_data;
    if (!s->img || lv_obj_has_flag(s->img, LV_OBJ_FLAG_HIDDEN)) return;
    flame_set_frame(s, (int)(lv_tick_get() / FLAME_ANIM_MS));
}

static void flame_anim_del_cb(lv_event_t * e) {
    lv_obj_t * img = lv_event_get_target(e);
    for (int i = 0; i < FLAME_ANIM_MAX; i++)
        if (flame_anim[i].img == img) {
            lv_timer_del(flame_anim[i].tm);
            flame_anim[i].img = NULL;
            flame_anim[i].tm = NULL;
            flame_anim[i].shapes = NULL;
        }
}

void flame_anim_attach(lv_obj_t * img) {
    if (!img || !flame_anim_enabled) return;
    const void * src = lv_img_get_src(img);
    const lv_img_dsc_t * const * shapes = NULL;
    for (int k = 0; k < 5; k++) {
        if (src == radiator_shapes[k]) shapes = radiator_shapes;
        if (src == flame_shapes[k])    shapes = flame_shapes;
    }
    if (!shapes) return;                                /* not a heating glyph */
    for (int i = 0; i < FLAME_ANIM_MAX; i++)
        if (flame_anim[i].img == img) return;
    for (int i = 0; i < FLAME_ANIM_MAX; i++)
        if (!flame_anim[i].img) {
            flame_anim[i].img = img;
            flame_anim[i].shapes = shapes;
            flame_anim[i].tm = lv_timer_create(flame_anim_cb, FLAME_ANIM_MS, &flame_anim[i]);
            lv_obj_add_event_cb(img, flame_anim_del_cb, LV_EVENT_DELETE, NULL);
            return;
        }
    LV_LOG_WARN("flame_anim: no free slot");
}
