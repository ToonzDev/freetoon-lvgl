#include "anim_overlay.h"
#include "anim_seasonal.h"
#include "settings.h"
#include "display.h"
#include "screens.h"
#include "i18n.h"
#include "icon_anim_balloon.h"
#include "icon_anim_heart.h"
#include "icon_anim_leaf.h"
#include "icon_anim_snowflake.h"
#include "icon_anim_present.h"
#include "icon_anim_crown.h"
#include "icon_anim_rabbit_r.h"
#include "icon_anim_rabbit_l.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

#define MAX_PARTICLES 24
#define SEASONAL_CHECK_MS (5 * 60 * 1000)   /* see anim_overlay_check_seasonal() */
#define TICK_MS ANIM_TICK_MS
/* Speeds and angles are per step. TSCALE makes a step as long as the 35 ms
 * the numbers were tuned for, so a slower tick (Toon 1) moves the same way. */
#define TSCALE ((float)TICK_MS / 35.0f)
#ifdef TOON1
#define DIM_STEPS 2      /* while dimmed: one frame per 2 steps (10 frames/s) */
#define FW_DRAG 0.9153f  /* sparks keep 0.94 of their speed per 35 ms: 0.94^(50/35) */
#else
#define DIM_STEPS 3      /* while dimmed: one frame per 3 steps (~10 frames/s) */
#define FW_DRAG 0.94f
#endif
#define FW_LIFE (32 * 35 / TICK_MS)      /* a spark lives about 1.1 s */
#define FW_RELAUNCH (25 * 35 / TICK_MS)  /* a new burst after about 0.9 s */
static void anim_step(void);

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

typedef struct {
    lv_obj_t * cont;
    lv_obj_t * body;
    lv_obj_t * tail;
    lv_obj_t * lbl;
    lv_obj_t * img;
    lv_obj_t * gloss;
    float x, y;
    float base_x;
    float vx, vy;
    float phase;
    float amp;
    float freq;
    float tumble_angle;
    float tumble_speed;
    int base_w, base_h;
    int life;
    int max_life;
    int group;
    uint32_t color;
    int active;
    int flake;          /* a snowflake: drawn from the pre-rotated frames below */
    int sf_zi, sf_ai;   /* its size and angle step; sf_ai -1 = no frame set yet */
    int rot_kind;       /* ROT_LEAF / ROT_HEART / ROT_PRESENT: pre-rotated frames, 0 = no */
    lv_obj_t * extra[3]; /* more parts of a block figure; made when first needed, hidden by every other effect */
    int state;           /* walkers (bunnies, block figures): 0 standing on a tile, 1 in the air */
    float walk_v;        /* walkers: signed walking speed; its sign is the way they face */
    float px1, px2, ptop;/* walkers: the left and right end and the top of the tile they stand on */
    int leave;           /* balls: 1 while falling out of the bottom of the screen */
    float ax, ay;        /* balls: where the ball was 40 steps ago ... */
    int an;              /* ... and how many steps ago, to see that it is stuck */
} particle_t;

/* Pre-rotated snowflakes. Rotating and zooming the snowflake while drawing
 * costs the CPU dearly (no GPU): 24 flakes at 28 frames/s took most of a
 * Toon 2's processor. Each size and angle step is rendered once, white, and a
 * flake then only gets its colour at draw time. The flake is 6-fold
 * symmetric, so 0..60 degrees covers every angle. Filled lazily, freed when
 * the effect stops. */
#define SF_SIZES   4
#define SF_ANGLES  20                      /* 3 degree steps */
#define SF_STEP    (600 / SF_ANGLES)       /* in 0.1 degree */
static const uint16_t SF_ZOOM[SF_SIZES] = { 150, 180, 210, 240 };
static lv_img_dsc_t * s_sf[SF_SIZES][SF_ANGLES];

static lv_img_dsc_t * snowflake_frame(int zi, int ai) {
    if (s_sf[zi][ai]) return s_sf[zi][ai];
    lv_obj_t * scr = lv_obj_create(NULL);           /* never shown */
    lv_obj_t * im = lv_img_create(scr);
    lv_img_set_src(im, &icon_anim_snowflake);
    lv_obj_set_style_img_recolor(im, lv_color_white(), 0);
    lv_obj_set_style_img_recolor_opa(im, LV_OPA_COVER, 0);
    lv_img_set_pivot(im, 32, 32);
    lv_img_set_zoom(im, SF_ZOOM[zi]);
    lv_img_set_angle(im, (int16_t)(ai * SF_STEP));
    lv_obj_update_layout(scr);
    s_sf[zi][ai] = lv_snapshot_take(im, LV_IMG_CF_TRUE_COLOR_ALPHA);
    lv_obj_del(scr);
    return s_sf[zi][ai];
}

/* Balloons the same way: three sizes, each scaled once (no rotation). */
static const uint16_t BAL_ZOOM[3] = { 236, 256, 276 };
static lv_img_dsc_t * s_bal[3];

static lv_img_dsc_t * balloon_frame(int bi) {
    if (s_bal[bi]) return s_bal[bi];
    lv_obj_t * scr = lv_obj_create(NULL);           /* never shown */
    lv_obj_t * im = lv_img_create(scr);
    lv_img_set_src(im, &icon_anim_balloon);
    lv_obj_set_style_img_recolor(im, lv_color_white(), 0);
    lv_obj_set_style_img_recolor_opa(im, LV_OPA_COVER, 0);
    lv_img_set_pivot(im, 27, 42);
    lv_img_set_zoom(im, BAL_ZOOM[bi]);
    lv_obj_update_layout(scr);
    s_bal[bi] = lv_snapshot_take(im, LV_IMG_CF_TRUE_COLOR_ALPHA);
    lv_obj_del(scr);
    return s_bal[bi];
}

/* Leaves, hearts and presents the same way. They rock back and forth by a
 * few degrees; drawing them rotated and zoomed cost 2-3 times more than the
 * other effects (toonui-sim animbench). Each size/angle step is rendered once,
 * white, and the colour is applied at draw time. Angles are in 0.1 degree.
 * Filled lazily, freed when the effect stops. */
enum { ROT_NONE = 0, ROT_LEAF, ROT_HEART, ROT_PRESENT, ROT_CROWN };
#define ROT_ZOOMS 2                         /* leaves and hearts: two sizes */
static const uint16_t ROT_ZOOM[ROT_ZOOMS] = { 240, 272 };
#define LEAF_ANGLES  15                     /* -35..+35 degrees in 5 degree steps */
#define LEAF_MIN     (-350)
#define LEAF_STEP    50
#define HEART_ANGLES 12                     /* -22..+22 degrees in 4 degree steps */
#define HEART_MIN    (-220)
#define HEART_STEP   40
#define PRES_ZOOMS 3                        /* presents: three sizes */
static const uint16_t PRES_ZOOM[PRES_ZOOMS] = { 190, 222, 254 };
#define PRES_ANGLES 10                      /* -18..+18 degrees in 4 degree steps */
#define PRES_MIN    (-180)
#define PRES_STEP   40
static lv_img_dsc_t * s_leaf[ROT_ZOOMS][LEAF_ANGLES];
static lv_img_dsc_t * s_heart[ROT_ZOOMS][HEART_ANGLES];
static lv_img_dsc_t * s_pres[PRES_ZOOMS][PRES_ANGLES];
#define CROWN_ZOOMS 2                       /* King's Day crowns: two sizes, rocked like leaves */
static const uint16_t CROWN_ZOOM[CROWN_ZOOMS] = { 190, 250 };
static lv_img_dsc_t * s_crown[CROWN_ZOOMS][LEAF_ANGLES];

static lv_img_dsc_t * rot_frame(lv_img_dsc_t ** slot, const lv_img_dsc_t * src, int zoom, int angle) {
    if (*slot) return *slot;
    lv_obj_t * scr = lv_obj_create(NULL);           /* never shown */
    lv_obj_t * im = lv_img_create(scr);
    lv_img_set_src(im, src);
    lv_obj_set_style_img_recolor(im, lv_color_white(), 0);
    lv_obj_set_style_img_recolor_opa(im, LV_OPA_COVER, 0);
    lv_img_set_pivot(im, 32, 32);
    lv_img_set_zoom(im, zoom);
    lv_img_set_angle(im, (int16_t)angle);
    lv_obj_update_layout(scr);
    *slot = lv_snapshot_take(im, LV_IMG_CF_TRUE_COLOR_ALPHA);
    lv_obj_del(scr);
    return *slot;
}

/* Show the leaf/heart/present at angle (0.1 degree), size index p->sf_zi.
 * Falls back to rotating while drawing if a frame could not be made (out of memory). */
static void rot_set_angle(particle_t * p, int angle) {
    int amin, step, n, zoom;
    const lv_img_dsc_t * src;
    lv_img_dsc_t ** row;
    if (p->rot_kind == ROT_LEAF) {
        amin = LEAF_MIN; step = LEAF_STEP; n = LEAF_ANGLES; src = &icon_anim_leaf;
        zoom = ROT_ZOOM[p->sf_zi]; row = s_leaf[p->sf_zi];
    } else if (p->rot_kind == ROT_CROWN) {
        amin = LEAF_MIN; step = LEAF_STEP; n = LEAF_ANGLES; src = &icon_anim_crown;
        zoom = CROWN_ZOOM[p->sf_zi]; row = s_crown[p->sf_zi];
    } else if (p->rot_kind == ROT_HEART) {
        amin = HEART_MIN; step = HEART_STEP; n = HEART_ANGLES; src = &icon_anim_heart;
        zoom = ROT_ZOOM[p->sf_zi]; row = s_heart[p->sf_zi];
    } else {
        amin = PRES_MIN; step = PRES_STEP; n = PRES_ANGLES; src = &icon_anim_present;
        zoom = PRES_ZOOM[p->sf_zi]; row = s_pres[p->sf_zi];
    }
    int ai = (angle < amin) ? 0 : (angle - amin + step / 2) / step;
    if (ai >= n) ai = n - 1;
    if (ai == p->sf_ai) return;
    lv_img_dsc_t * f = rot_frame(&row[ai], src, zoom, amin + ai * step);
    if (!f) {
        if (lv_img_get_src(p->img) != src) {
            lv_img_set_src(p->img, src);
            lv_img_set_pivot(p->img, 32, 32);
            lv_img_set_zoom(p->img, zoom);
            lv_obj_set_pos(p->img, 0, 0);
        }
        lv_img_set_angle(p->img, (int16_t)angle);
        p->sf_ai = -1;
        return;
    }
    /* A frame is drawn as it is: no zoom or angle left over from a fallback,
     * of this or an earlier effect (LVGL ignores an unchanged value). */
    lv_img_set_zoom(p->img, 256);
    lv_img_set_angle(p->img, 0);
    lv_img_set_src(p->img, f);
    /* centred where the rotated original's centre (32,32) was */
    lv_obj_set_pos(p->img, 32 - (lv_coord_t)f->header.w / 2, 32 - (lv_coord_t)f->header.h / 2);
    p->sf_ai = ai;
}

static void frame_free(lv_img_dsc_t ** f) {
    if (!*f) return;
    lv_img_cache_invalidate_src(*f);    /* the image cache keys on the pointer */
    lv_snapshot_free(*f);
    *f = NULL;
}

static void snowflake_frames_free(void) {
    for (int z = 0; z < SF_SIZES; z++)
        for (int a = 0; a < SF_ANGLES; a++) frame_free(&s_sf[z][a]);
    for (int b = 0; b < 3; b++) frame_free(&s_bal[b]);
    for (int z = 0; z < ROT_ZOOMS; z++) {
        for (int a = 0; a < LEAF_ANGLES; a++) frame_free(&s_leaf[z][a]);
        for (int a = 0; a < HEART_ANGLES; a++) frame_free(&s_heart[z][a]);
    }
    for (int z = 0; z < PRES_ZOOMS; z++)
        for (int a = 0; a < PRES_ANGLES; a++) frame_free(&s_pres[z][a]);
    for (int z = 0; z < CROWN_ZOOMS; z++)
        for (int a = 0; a < LEAF_ANGLES; a++) frame_free(&s_crown[z][a]);
}

/* Show the flake at angle (0.1 degree). Falls back to rotating while drawing
 * if a frame could not be made (out of memory). */
static void snowflake_set_angle(particle_t * p, int angle_tenth_deg) {
    int a = angle_tenth_deg % 600;
    if (a < 0) a += 600;
    int ai = ((a + SF_STEP / 2) / SF_STEP) % SF_ANGLES;
    if (ai == p->sf_ai) return;
    lv_img_dsc_t * f = snowflake_frame(p->sf_zi, ai);
    if (!f) {
        if (lv_img_get_src(p->img) != &icon_anim_snowflake) {
            lv_img_set_src(p->img, &icon_anim_snowflake);
            lv_img_set_pivot(p->img, 32, 32);
            lv_img_set_zoom(p->img, SF_ZOOM[p->sf_zi]);
            lv_obj_set_pos(p->img, 0, 0);
        }
        lv_img_set_angle(p->img, (int16_t)angle_tenth_deg);
        p->sf_ai = -1;
        return;
    }
    lv_img_set_zoom(p->img, 256);                           /* see rot_set_angle */
    lv_img_set_angle(p->img, 0);
    lv_img_set_src(p->img, f);
    /* centred where the rotated original's centre (32,32) was */
    lv_obj_set_pos(p->img, 32 - (lv_coord_t)f->header.w / 2, 32 - (lv_coord_t)f->header.h / 2);
    p->sf_ai = ai;
}

/* Every non-snowflake spawn: the image is the plain asset again. */
static void img_plain(particle_t * p) {
    p->flake = 0;
    p->rot_kind = ROT_NONE;
    p->sf_ai = -1;
    lv_obj_set_pos(p->img, 0, 0);
}

static lv_obj_t * s_overlay = NULL;
static lv_timer_t * s_timer = NULL;
static lv_timer_t * s_pending_timer = NULL;
static lv_timer_t * s_seasonal_timer = NULL;
static anim_effect_t s_current_effect = ANIM_EFFECT_NONE;
static uint32_t s_stop_tick = 0;
static int s_active_day = -1;

/* The clock the overlay reads. Tests swap it to walk through dates and hours. */
static time_t (*s_clock)(void) = NULL;
static time_t anim_now(void) { return s_clock ? s_clock() : time(NULL); }
void anim_overlay_set_clock(time_t (*clock_fn)(void)) { s_clock = clock_fn; }

static uint32_t s_tick_counter = 0;
static particle_t s_particles[MAX_PARTICLES];
static volatile int s_pending_effect = -1;
static volatile int s_pending_duration = 0;
static void anim_pending_cb(lv_timer_t * t);

/* Color palettes */
static const uint32_t PALETTE_BALLOONS[] = {
    0xe53935, /* Red */
    0x1e88e5, /* Royal Blue */
    0xfbc02d, /* Yellow Gold */
    0x43a047, /* Emerald Green */
    0x8e24aa, /* Purple */
    0xfb8c00, /* Vibrant Orange */
    0xd81b60, /* Deep Pink */
    0x00acc1  /* Cyan */
};
#define NUM_BALLOONS (sizeof(PALETTE_BALLOONS)/sizeof(PALETTE_BALLOONS[0]))

static const uint32_t PALETTE_CONFETTI[] = {
    0xffeb3b, /* Bright Yellow */
    0xff4081, /* Hot Pink */
    0x00e5ff, /* Cyan */
    0x76ff03, /* Neon Lime */
    0xff6e40, /* Orange */
    0xd500f9, /* Magenta */
    0xffffff  /* White */
};
#define NUM_CONFETTI (sizeof(PALETTE_CONFETTI)/sizeof(PALETTE_CONFETTI[0]))

static const uint32_t PALETTE_SNOW[] = {
    0xffffff,
    0xf0f9ff,
    0xe0f2fe,
    0xbae6fd
};
#define NUM_SNOW (sizeof(PALETTE_SNOW)/sizeof(PALETTE_SNOW[0]))

static const uint32_t PALETTE_LEAVES[] = {
    0xd97706, /* Amber */
    0xb91c1c, /* Crimson */
    0xeab308, /* Gold */
    0x9a3412, /* Russet / copper */
    0x78350f  /* Deep chestnut */
};
#define NUM_LEAVES (sizeof(PALETTE_LEAVES)/sizeof(PALETTE_LEAVES[0]))

static const uint32_t PALETTE_FIREWORKS[] = {
    0xffeb3b, /* Gold */
    0xff1744, /* Ruby */
    0x00e676, /* Spring Green */
    0x00e5ff, /* Cyan */
    0xe040fb, /* Violet */
    0xff9100  /* Amber Orange */
};
#define NUM_FIREWORKS (sizeof(PALETTE_FIREWORKS)/sizeof(PALETTE_FIREWORKS[0]))

static const uint32_t PALETTE_PRESENTS[] = {
    0xd32f2f, /* Festive Sinterklaas Red */
    0x1976d2, /* Royal Blue */
    0x388e3c, /* Pine Green */
    0x7b1fa2, /* Imperial Purple */
    0xf57c00, /* Dutch Orange */
    0xc2185b, /* Ruby Pink */
    0xfbc02d  /* Festive Gold */
};
#define NUM_PRESENTS (sizeof(PALETTE_PRESENTS)/sizeof(PALETTE_PRESENTS[0]))


/* Square root through pow(): sqrtf would be a new import on the Toon 1 (its ABI baseline
 * has pow but not sqrtf). Used a few times per frame at most. */
static float anim_sqrt(float x) { return x > 0 ? (float)pow((double)x, 0.5) : 0.0f; }

/* Helper random float in range [min, max] */
static float frand(float min, float max) {
    float r = (float)rand() / (float)RAND_MAX;
    return min + r * (max - min);
}

static void spawn_balloon(particle_t * p, int stagger) {
    p->active = 1;
    /* Full restored size: 54x84 native asset in three sizes (-8%, 100%, +8%),
     * each scaled once (balloon_frame), not while drawing */
    int bi = rand() % 3;
    int zoom = BAL_ZOOM[bi];

    p->base_w = (54 * zoom) / 256;
    p->base_h = (84 * zoom) / 256;
    p->color = PALETTE_BALLOONS[rand() % NUM_BALLOONS];
    p->base_x = frand(SUNI(15), DISP_HOR - SUNI(65));
    p->amp = frand(SUNI(14), SUNI(30));
    p->freq = frand(0.030f, 0.055f);
    p->phase = frand(0, (float)(2 * M_PI));
    p->vy = -frand(1.8f, 3.2f);
    p->x = p->base_x;

    if (stagger) {
        /* Distribute across the screen height on initial trigger so screen is immediately festive */
        p->y = frand(0, (float)(DISP_VER + 100));
    } else {
        /* Respawn below bottom */
        p->y = (float)(DISP_VER + frand(10, 100));
    }

    lv_obj_clear_flag(p->img, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(p->gloss, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->body, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->tail, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->lbl, LV_OBJ_FLAG_HIDDEN);

    /* Balloon image (teardrop dome, tapered neck, flared knot, wavy ribbon) */
    img_plain(p);
    lv_img_set_angle(p->img, 0);
    lv_obj_set_style_img_recolor(p->img, lv_color_hex(p->color), 0);
    lv_obj_set_style_img_recolor_opa(p->img, 255, 0);
    lv_img_dsc_t * bf = balloon_frame(bi);
    if (bf) {
        lv_img_set_src(p->img, bf);
        lv_img_set_zoom(p->img, 256);
        /* the scaled picture's centre where the zoomed original's pivot was */
        lv_obj_set_pos(p->img, 27 - (lv_coord_t)bf->header.w / 2, 42 - (lv_coord_t)bf->header.h / 2);
    } else {
        lv_img_set_src(p->img, &icon_anim_balloon);
        lv_img_set_pivot(p->img, 27, 42);
        lv_img_set_zoom(p->img, zoom);
        lv_obj_set_pos(p->img, 0, 0);
    }

    /* Specular gloss highlight (curved white reflection oval near top-left of dome) */
    int gw = (12 * zoom) / 256; if (gw < 4) gw = 4;
    int gh = (18 * zoom) / 256; if (gh < 6) gh = 6;
    int gx = (13 * zoom) / 256;
    int gy = (10 * zoom) / 256;
    lv_obj_set_size(p->gloss, gw, gh);
    lv_obj_set_pos(p->gloss, gx, gy);
    lv_obj_set_style_radius(p->gloss, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(p->gloss, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_bg_opa(p->gloss, LV_OPA_60, 0);

    lv_obj_set_size(p->cont, p->base_w + 4, p->base_h + 4);
    lv_obj_clear_flag(p->cont, LV_OBJ_FLAG_HIDDEN);
}

static void spawn_confetti(particle_t * p, int stagger) {
    p->active = 1;
    p->base_w = SUNI(10) + (rand() % SUNI(8));
    p->base_h = SUNI(12) + (rand() % SUNI(8));
    p->color = PALETTE_CONFETTI[rand() % NUM_CONFETTI];
    p->base_x = frand(SUNI(10), DISP_HOR - SUNI(30));
    p->amp = frand(SUNI(12), SUNI(28));
    p->freq = frand(0.04f, 0.08f);
    p->phase = frand(0, (float)(2 * M_PI));
    p->tumble_angle = frand(0, (float)(2 * M_PI));
    p->tumble_speed = frand(0.12f, 0.28f);
    p->vy = frand(3.0f, 5.5f);
    p->x = p->base_x;

    if (stagger) {
        p->y = frand(-50, (float)DISP_VER);
    } else {
        p->y = -frand(15, 80);
    }

    lv_obj_clear_flag(p->body, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->tail, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->lbl, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->img, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->gloss, LV_OBJ_FLAG_HIDDEN);

    lv_obj_set_size(p->body, p->base_w, p->base_h);
    lv_obj_set_pos(p->body, 0, 0);
    lv_obj_set_style_radius(p->body, 3, 0);
    lv_obj_set_style_bg_color(p->body, lv_color_hex(p->color), 0);
    lv_obj_set_style_bg_opa(p->body, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(p->body, 0, 0);

    lv_obj_set_size(p->cont, p->base_w + 4, p->base_h + 4);
    lv_obj_clear_flag(p->cont, LV_OBJ_FLAG_HIDDEN);
}

static void spawn_snow(particle_t * p, int stagger) {
    p->active = 1;
    /* Crystalline 6-fold snowflake asset: 64x64 native, in four sizes (35px to 60px) */
    p->flake = 1;
    p->sf_zi = rand() % SF_SIZES;
    p->sf_ai = -1;
    int zoom = SF_ZOOM[p->sf_zi];
    p->base_w = (64 * zoom) / 256;
    p->base_h = (64 * zoom) / 256;
    p->color = PALETTE_SNOW[rand() % NUM_SNOW];
    p->base_x = frand(SUNI(15), DISP_HOR - SUNI(60));
    p->amp = frand(SUNI(12), SUNI(30));
    p->freq = frand(0.020f, 0.045f);
    p->phase = frand(0, (float)(2 * M_PI));
    p->tumble_angle = frand(-0.35f, 0.35f);
    p->tumble_speed = frand(0.02f, 0.06f);
    p->vy = frand(1.2f, 2.4f);
    p->x = p->base_x;

    if (stagger) {
        p->y = frand(-40, (float)DISP_VER);
    } else {
        p->y = -frand(20, 70);
    }

    lv_obj_clear_flag(p->img, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->tail, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->lbl, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->body, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->gloss, LV_OBJ_FLAG_HIDDEN);

    lv_obj_set_style_img_recolor(p->img, lv_color_hex(p->color), 0);
    lv_obj_set_style_img_recolor_opa(p->img, LV_OPA_COVER, 0);
    lv_img_set_zoom(p->img, 256);
    lv_img_set_angle(p->img, 0);
    snowflake_set_angle(p, (int)(p->tumble_angle * (1800.0f / (float)M_PI)));

    lv_obj_set_size(p->cont, p->base_w + 10, p->base_h + 10);
    lv_obj_clear_flag(p->cont, LV_OBJ_FLAG_HIDDEN);
}

static void spawn_present(particle_t * p, int stagger) {
    p->active = 1;
    /* Festive wrapped gift box asset: 64x64 native with organic size variation */
    int zi = rand() % PRES_ZOOMS;
    int zoom = PRES_ZOOM[zi];                    /* ~48 to 63 px */
    p->base_w = (64 * zoom) / 256;
    p->base_h = (64 * zoom) / 256;
    p->color = PALETTE_PRESENTS[rand() % NUM_PRESENTS];
    p->base_x = frand(SUNI(15), DISP_HOR - SUNI(70));
    p->amp = frand(SUNI(15), SUNI(35));
    p->freq = frand(0.025f, 0.050f);
    p->phase = frand(0, (float)(2 * M_PI));
    p->tumble_angle = frand(-0.25f, 0.25f);
    p->tumble_speed = frand(0.04f, 0.09f);
    p->vy = frand(1.6f, 2.8f);
    p->x = p->base_x;

    if (stagger) {
        p->y = frand(-40, (float)DISP_VER);
    } else {
        p->y = -frand(20, 80);
    }

    lv_obj_clear_flag(p->img, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->tail, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->lbl, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->body, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->gloss, LV_OBJ_FLAG_HIDDEN);

    img_plain(p);
    p->rot_kind = ROT_PRESENT;
    p->sf_zi = zi;
    rot_set_angle(p, 0);
    lv_obj_set_style_img_recolor(p->img, lv_color_hex(p->color), 0);
    lv_obj_set_style_img_recolor_opa(p->img, LV_OPA_COVER, 0);

    lv_obj_set_size(p->cont, p->base_w + 12, p->base_h + 12);
    lv_obj_clear_flag(p->cont, LV_OBJ_FLAG_HIDDEN);
}

/* Christmas: only snowflakes. The lights, ornaments and toppers (anim_xmas.inc) carry the rest. */
static void spawn_christmas(particle_t * p, int stagger) {
    spawn_snow(p, stagger);
}

static void spawn_leaf(particle_t * p, int stagger) {
    p->active = 1;
    /* Full bold 64x64 autumn oak/maple leaf asset with gentle size variation */
    int zi = rand() % ROT_ZOOMS;
    int zoom = ROT_ZOOM[zi];

    p->base_w = (64 * zoom) / 256;
    p->base_h = (64 * zoom) / 256;
    p->color = PALETTE_LEAVES[rand() % NUM_LEAVES];
    p->base_x = frand(SUNI(20), DISP_HOR - SUNI(70));
    p->amp = frand(SUNI(20), SUNI(45));
    p->freq = frand(0.025f, 0.055f);
    p->phase = frand(0, (float)(2 * M_PI));
    p->tumble_angle = frand(-0.35f, 0.35f);
    p->tumble_speed = frand(0.05f, 0.12f);
    p->vy = frand(1.6f, 3.0f);
    p->x = p->base_x;

    if (stagger) {
        p->y = frand(-40, (float)DISP_VER);
    } else {
        p->y = -frand(20, 80);
    }

    lv_obj_clear_flag(p->img, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->gloss, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->body, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->tail, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->lbl, LV_OBJ_FLAG_HIDDEN);

    /* Leaf image descriptor (broad full-face oak/maple leaf, 64x64 native) */
    img_plain(p);
    p->rot_kind = ROT_LEAF;
    p->sf_zi = zi;
    rot_set_angle(p, 0);
    lv_obj_set_style_img_recolor(p->img, lv_color_hex(p->color), 0);
    lv_obj_set_style_img_recolor_opa(p->img, 255, 0);

    lv_obj_set_size(p->cont, p->base_w + 12, p->base_h + 12);
    lv_obj_clear_flag(p->cont, LV_OBJ_FLAG_HIDDEN);
}

#include "anim_fun.inc"
#include "anim_garland.inc"
#include "anim_xmas.inc"

static void spawn_heart(particle_t * p, int stagger) {
    p->active = 1;
    /* Bold 64x64 Valentine heart asset with gentle organic size variation */
    int zi = rand() % ROT_ZOOMS;
    int zoom = ROT_ZOOM[zi];

    p->base_w = (64 * zoom) / 256;
    p->base_h = (64 * zoom) / 256;
    static const uint32_t HEART_COLORS[] = { 0xe11d48, 0xf43f5e, 0xff2d55, 0xec4899 };
    p->color = HEART_COLORS[rand() % 4];
    p->base_x = frand(SUNI(15), DISP_HOR - SUNI(60));
    p->amp = frand(SUNI(12), SUNI(28));
    p->freq = frand(0.035f, 0.065f);
    p->phase = frand(0, (float)(2 * M_PI));
    p->vy = -frand(1.8f, 3.2f);
    p->x = p->base_x;

    if (stagger) {
        p->y = frand(0, (float)(DISP_VER + 60));
    } else {
        p->y = (float)(DISP_VER + frand(10, 80));
    }

    lv_obj_clear_flag(p->img, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->gloss, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->body, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->tail, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->lbl, LV_OBJ_FLAG_HIDDEN);

    /* Heart anti-aliased image descriptor (64x64 native) */
    img_plain(p);
    p->rot_kind = ROT_HEART;
    p->sf_zi = zi;
    rot_set_angle(p, 0);
    lv_obj_set_style_img_recolor(p->img, lv_color_hex(p->color), 0);
    lv_obj_set_style_img_recolor_opa(p->img, 255, 0);

    lv_obj_set_size(p->cont, p->base_w + 10, p->base_h + 10);
    lv_obj_clear_flag(p->cont, LV_OBJ_FLAG_HIDDEN);
}

/* Firework burst group: 12 sparks radiating from (cx, cy) */
static void spawn_firework_burst(int group) {
    int start_idx = group * (MAX_PARTICLES / 2);
    int count = MAX_PARTICLES / 2;
#ifdef TOON1
    count /= 2;   /* Toon 1: 6 sparks per burst (see the active_limit note) */
#endif

    float cx = frand(DISP_HOR * 0.18f, DISP_HOR * 0.82f);
    float cy = frand(DISP_VER * 0.18f, DISP_VER * 0.52f);
    uint32_t color = PALETTE_FIREWORKS[rand() % NUM_FIREWORKS];

    for (int i = 0; i < count; i++) {
        particle_t * p = &s_particles[start_idx + i];
        p->active = 1;
        p->group = group;
        p->x = cx;
        p->y = cy;
        p->color = color;
        p->life = FW_LIFE;
        p->max_life = FW_LIFE;

        float angle = (float)((i * 2 * M_PI) / count) + frand(-0.25f, 0.25f);
        float spd = frand(4.0f, 7.5f);
        p->vx = cosf(angle) * spd;
        p->vy = sinf(angle) * spd;

        int sz = SUNI(5) + (rand() % SUNI(4));
        p->base_w = sz;
        p->base_h = sz;

        lv_obj_clear_flag(p->body, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(p->tail, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(p->lbl, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(p->img, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(p->gloss, LV_OBJ_FLAG_HIDDEN);

        lv_obj_set_size(p->body, sz, sz);
        lv_obj_set_pos(p->body, 0, 0);
        lv_obj_set_style_radius(p->body, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(p->body, lv_color_hex(p->color), 0);
        lv_obj_set_style_bg_opa(p->body, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(p->body, 0, 0);

        lv_obj_set_size(p->cont, sz + 2, sz + 2);
        lv_obj_clear_flag(p->cont, LV_OBJ_FLAG_HIDDEN);
    }
}

static void anim_timer_tick(lv_timer_t * timer) {
    (void)timer;
    if (s_current_effect == ANIM_EFFECT_NONE) return;

    uint32_t now = lv_tick_get();
    if (s_stop_tick > 0) {
        if (now >= s_stop_tick) {
            anim_overlay_stop();
            return;
        }
    } else {
        /* Continuous mode: check every ~3.5s (100 ticks) if day rolled over past midnight */
        if (s_tick_counter % 100 == 0 && s_active_day >= 0) {
            time_t now_sec = anim_now();
            struct tm tm_now;
            if (localtime_r(&now_sec, &tm_now) && tm_now.tm_yday != s_active_day) {
                /* A seasonal window that runs on past midnight (fireworks into 1 Jan,
                 * Christmas, Easter Monday): carry on into the new day instead of a gap
                 * until the next seasonal check. */
                if (settings.anim_seasonal_enabled && anim_seasonal_effect(&tm_now) == s_current_effect) {
                    s_active_day = tm_now.tm_yday;
                } else {
                    anim_overlay_stop();
                    return;
                }
            }
        }
    }

    /* Respect dim setting: if dimmed and user hasn't opted into dim animations, hide overlay */
    if (ui_is_dimmed() && !settings.anim_dim_enabled) {
        if (!lv_obj_has_flag(s_overlay, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
        }
        return;
    } else {
        if (lv_obj_has_flag(s_overlay, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_clear_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
        }
    }

    /* Dimmed ("Animaties ook gedimd"): draw a third as often and take three
     * steps per tick, so the particles keep their speed. Every frame redraws
     * the moving (often rotated) pictures in software: on a Toon 2 under
     * ReToon that was ~38% CPU at the full rate, all night long. */
    int steps = ui_is_dimmed() ? DIM_STEPS : 1;
    uint32_t period = (uint32_t)(TICK_MS * steps);
    if (s_timer && s_timer->period != period) lv_timer_set_period(s_timer, period);
    for (int k = 0; k < steps && s_current_effect != ANIM_EFFECT_NONE; k++) anim_step();
}

static void anim_step(void) {
    s_tick_counter++;

    if (s_current_effect == ANIM_EFFECT_BALLOONS) {
        for (int i = 0; i < MAX_PARTICLES; i++) {
            particle_t * p = &s_particles[i];
            if (!p->active) continue;
            p->y += p->vy * TSCALE;
            p->x = p->base_x + p->amp * sinf(p->phase + (float)s_tick_counter * TSCALE * p->freq);

            if (p->y < -SUNI(80)) {
                spawn_balloon(p, 0);
            }
            lv_obj_set_pos(p->cont, (lv_coord_t)p->x, (lv_coord_t)p->y);
        }
        garland_step();
    }
    else if (s_current_effect == ANIM_EFFECT_CONFETTI) {
        for (int i = 0; i < MAX_PARTICLES; i++) {
            particle_t * p = &s_particles[i];
            if (!p->active) continue;
            p->y += p->vy * TSCALE;
            p->x = p->base_x + p->amp * sinf(p->phase + (float)s_tick_counter * TSCALE * p->freq);

            /* 3D tumble flutter */
            p->tumble_angle += p->tumble_speed * TSCALE;
            int cur_w = (int)(fabsf(cosf(p->tumble_angle)) * (float)p->base_w);
            if (cur_w < 2) cur_w = 2;
            lv_obj_set_width(p->body, cur_w);

            if (p->y > DISP_VER + SUNI(20)) {
                spawn_confetti(p, 0);
            }
            lv_obj_set_pos(p->cont, (lv_coord_t)p->x, (lv_coord_t)p->y);
        }
    }
    else if (s_current_effect == ANIM_EFFECT_SNOW) {
        for (int i = 0; i < MAX_PARTICLES; i++) {
            particle_t * p = &s_particles[i];
            if (!p->active) continue;
            p->y += p->vy * TSCALE;
            float sway = sinf(p->phase + (float)s_tick_counter * TSCALE * p->freq);
            p->x = p->base_x + p->amp * sway;

            /* Slow drifting spin for realistic hexagonal snowflake tumbling */
            p->tumble_angle += p->tumble_speed * TSCALE;
            int angle_tenth_deg = (int)(p->tumble_angle * (1800.0f / (float)M_PI));
            while (angle_tenth_deg >= 3600) angle_tenth_deg -= 3600;
            while (angle_tenth_deg < 0) angle_tenth_deg += 3600;
            snowflake_set_angle(p, angle_tenth_deg);

            if (p->y > DISP_VER + SUNI(10)) {
                spawn_snow(p, 0);
            }
            lv_obj_set_pos(p->cont, (lv_coord_t)p->x, (lv_coord_t)p->y);
        }
    }
    else if (s_current_effect == ANIM_EFFECT_SINT) {
        for (int i = 0; i < MAX_PARTICLES; i++) {
            particle_t * p = &s_particles[i];
            if (!p->active) continue;
            p->y += p->vy * TSCALE;
            float sway = sinf(p->phase + (float)s_tick_counter * TSCALE * p->freq);
            p->x = p->base_x + p->amp * sway;

            /* Gentle pendulum tilt for falling Sinterklaas packages */
            int angle_tenth_deg = (int)(sway * 180.0f);
            if (angle_tenth_deg > 300) angle_tenth_deg = 300;
            if (angle_tenth_deg < -300) angle_tenth_deg = -300;
            rot_set_angle(p, angle_tenth_deg);

            if (p->y > DISP_VER + SUNI(20)) {
                spawn_present(p, 0);
            }
            lv_obj_set_pos(p->cont, (lv_coord_t)p->x, (lv_coord_t)p->y);
        }
    }
    else if (s_current_effect == ANIM_EFFECT_CHRISTMAS) {
        for (int i = 0; i < MAX_PARTICLES; i++) {
            particle_t * p = &s_particles[i];
            if (!p->active) continue;
            p->y += p->vy * TSCALE;
            float sway = sinf(p->phase + (float)s_tick_counter * TSCALE * p->freq);
            p->x = p->base_x + p->amp * sway;

            if (p->flake) {
                p->tumble_angle += p->tumble_speed * TSCALE;
                int angle_tenth_deg = (int)(p->tumble_angle * (1800.0f / (float)M_PI));
                while (angle_tenth_deg >= 3600) angle_tenth_deg -= 3600;
                while (angle_tenth_deg < 0) angle_tenth_deg += 3600;
                snowflake_set_angle(p, angle_tenth_deg);
            } else {
                int angle_tenth_deg = (int)(sway * 160.0f);
                rot_set_angle(p, angle_tenth_deg);
            }

            if (p->y > DISP_VER + SUNI(20)) {
                spawn_christmas(p, 0);
            }
            lv_obj_set_pos(p->cont, (lv_coord_t)p->x, (lv_coord_t)p->y);
        }
        xmas_step();
    }
    else if (s_current_effect == ANIM_EFFECT_LEAVES) {
        for (int i = 0; i < MAX_PARTICLES; i++) {
            particle_t * p = &s_particles[i];
            if (!p->active) continue;
            p->y += p->vy * TSCALE;
            float sway = sinf(p->phase + (float)s_tick_counter * TSCALE * p->freq);
            p->x = p->base_x + p->amp * sway;

            /* Gentle aerodynamic rocking angle strictly max +-45 degrees from front view */
            int angle_tenth_deg = (int)(sway * 350.0f); /* -35.0 to +35.0 deg, strictly max 45 deg */
            if (angle_tenth_deg > 450) angle_tenth_deg = 450;
            if (angle_tenth_deg < -450) angle_tenth_deg = -450;
            rot_set_angle(p, angle_tenth_deg);

            if (p->y > DISP_VER + SUNI(20)) {
                spawn_leaf(p, 0);
            }
            lv_obj_set_pos(p->cont, (lv_coord_t)p->x, (lv_coord_t)p->y);
        }
    }
    else if (s_current_effect == ANIM_EFFECT_KINGSDAY) {
        for (int i = 0; i < MAX_PARTICLES; i++)
            if (s_particles[i].active) kings_step(&s_particles[i]);
    }
    else if (s_current_effect == ANIM_EFFECT_EASTER) {
        plats_update();
        for (int i = 0; i < MAX_PARTICLES; i++)
            if (s_particles[i].active) bunny_step(&s_particles[i]);
    }
    else if (s_current_effect == ANIM_EFFECT_BLOCKS) {
        plats_update();
        for (int i = 0; i < MAX_PARTICLES; i++)
            if (s_particles[i].active) figure_step(&s_particles[i]);
    }
    else if (s_current_effect == ANIM_EFFECT_BALLS) {
        /* the tiles move when the screen changes: read them again then, and once a second */
        if (lv_scr_act() != s_rect_scr || s_tick_counter % (1000 / TICK_MS) == 1) balls_refresh_rects();
        for (int i = 0; i < MAX_PARTICLES; i++) {
            particle_t * p = &s_particles[i];
            if (p->active) ball_step(p);
        }
    }
    else if (s_current_effect == ANIM_EFFECT_HEARTS) {
        for (int i = 0; i < MAX_PARTICLES; i++) {
            particle_t * p = &s_particles[i];
            if (!p->active) continue;
            p->y += p->vy * TSCALE;
            float sway = sinf(p->phase + (float)s_tick_counter * TSCALE * p->freq);
            p->x = p->base_x + p->amp * sway;

            /* Gentle floating tilt strictly max +-25 degrees from front view */
            int angle_tenth_deg = (int)(sway * 220.0f); /* -22.0 to +22.0 deg, strictly max 45 deg */
            if (angle_tenth_deg > 450) angle_tenth_deg = 450;
            if (angle_tenth_deg < -450) angle_tenth_deg = -450;
            rot_set_angle(p, angle_tenth_deg);

            if (p->y < -SUNI(50)) {
                spawn_heart(p, 0);
            }
            lv_obj_set_pos(p->cont, (lv_coord_t)p->x, (lv_coord_t)p->y);
        }
    }
    else if (s_current_effect == ANIM_EFFECT_FIREWORKS) {
        int group0_done = 1;
        int group1_done = 1;
        int half = MAX_PARTICLES / 2;

        for (int i = 0; i < MAX_PARTICLES; i++) {
            particle_t * p = &s_particles[i];
            if (!p->active) continue;

            p->x += p->vx * TSCALE;
            p->y += p->vy * TSCALE;
            p->vx *= FW_DRAG;
            p->vy = p->vy * FW_DRAG + 0.22f * TSCALE; /* gravity */

            p->life--;
            if (p->life <= 0) {
                p->active = 0;
                lv_obj_add_flag(p->cont, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_opa_t opa = (lv_opa_t)((p->life * 255) / p->max_life);
                lv_obj_set_style_bg_opa(p->body, opa, 0);
                lv_obj_set_pos(p->cont, (lv_coord_t)p->x, (lv_coord_t)p->y);
                if (i < half) group0_done = 0;
                else group1_done = 0;
            }
        }

        /* If a firework burst has burnt out, launch another */
        if (group0_done && (s_tick_counter % FW_RELAUNCH == 0)) {
            spawn_firework_burst(0);
        }
        if (group1_done && ((s_tick_counter + FW_RELAUNCH / 2) % FW_RELAUNCH == 0)) {
            spawn_firework_burst(1);
        }
    }
}

void anim_overlay_init(void) {
    if (s_overlay) return;

    /* Transparent layer on top of all screens */
    s_overlay = lv_obj_create(lv_layer_sys());
    lv_obj_remove_style_all(s_overlay);
    lv_obj_set_size(s_overlay, DISP_HOR, DISP_VER);
    lv_obj_set_pos(s_overlay, 0, 0);
    lv_obj_clear_flag(s_overlay, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(s_overlay, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);

    /* Allocate static object pool */
    for (int i = 0; i < MAX_PARTICLES; i++) {
        particle_t * p = &s_particles[i];
        memset(p, 0, sizeof(*p));

        p->cont = lv_obj_create(s_overlay);
        lv_obj_remove_style_all(p->cont);
        lv_obj_clear_flag(p->cont, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_style_bg_opa(p->cont, LV_OPA_TRANSP, 0);

        p->body = lv_obj_create(p->cont);
        lv_obj_remove_style_all(p->body);
        lv_obj_clear_flag(p->body, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

        p->tail = lv_obj_create(p->cont);
        lv_obj_remove_style_all(p->tail);
        lv_obj_clear_flag(p->tail, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

        p->lbl = lv_label_create(p->cont);
        lv_obj_clear_flag(p->lbl, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

        p->img = lv_img_create(p->cont);
        lv_obj_clear_flag(p->img, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

        p->gloss = lv_obj_create(p->cont);
        lv_obj_remove_style_all(p->gloss);
        lv_obj_clear_flag(p->gloss, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_add_flag(p->cont, LV_OBJ_FLAG_HIDDEN);
    }

    s_timer = lv_timer_create(anim_timer_tick, TICK_MS, NULL);
    lv_timer_pause(s_timer);

    /* Picks up a trigger from another thread (HA, Telegram, ui_cmd). 200 ms
     * is soon enough to start an animation; at 50 ms it was a fifth of the
     * UI loop's wake-ups on an idle screen. */
    s_pending_timer = lv_timer_create(anim_pending_cb, 200, NULL);

    /* Check seasonal auto-triggers on boot and every 5 minutes */
    anim_overlay_check_seasonal();
    s_seasonal_timer = lv_timer_create((lv_timer_cb_t)anim_overlay_check_seasonal, SEASONAL_CHECK_MS, NULL);
}

/* Free all pre-made frames. No image may point at one (snowflake, balloon,
 * leaf, heart, present) when they are freed, hidden particles included. */
static void release_frames(void) {
    for (int i = 0; i < MAX_PARTICLES; i++)
        if (s_particles[i].img) {
            lv_img_set_src(s_particles[i].img, &icon_anim_snowflake);
            img_plain(&s_particles[i]);
        }
    snowflake_frames_free();
    garland_stop();
    xmas_stop();
}

static void anim_overlay_apply_stop(void) {
    s_current_effect = ANIM_EFFECT_NONE;
    s_stop_tick = 0;
    if (s_timer) lv_timer_pause(s_timer);

    for (int i = 0; i < MAX_PARTICLES; i++) {
        s_particles[i].active = 0;
        if (s_particles[i].cont) {
            lv_obj_add_flag(s_particles[i].cont, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (s_overlay) {
        lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
    }
    release_frames();
    ui_dim_timers_update();   /* dimmed: back to the slow timer rates */
}

static void anim_overlay_apply_trigger(anim_effect_t effect, int duration_sec) {
    if (!settings.anim_enabled || effect == ANIM_EFFECT_NONE || effect >= ANIM_EFFECT_COUNT) {
        anim_overlay_apply_stop();
        return;
    }
    if (!s_overlay) anim_overlay_init();

    /* Another effect: drop the previous one's frames, or switching effects
     * without a stop (HA / Telegram triggers) keeps them all (~2.9 MB on Toon 1). */
    if (s_current_effect != ANIM_EFFECT_NONE && s_current_effect != effect) release_frames();
    for (int i = 0; i < MAX_PARTICLES; i++)
        for (int e = 0; e < 3; e++)
            if (s_particles[i].extra[e]) lv_obj_add_flag(s_particles[i].extra[e], LV_OBJ_FLAG_HIDDEN);
    s_current_effect = effect;
    if (effect == ANIM_EFFECT_BALLOONS) garland_start(); else if (s_gl_on) garland_stop();
    if (effect == ANIM_EFFECT_CHRISTMAS) xmas_start(); else if (s_xm_on) xmas_stop();
    if (effect == ANIM_EFFECT_BALLS) { balls_refresh_rects(); s_hits_tile = s_hits_floor = s_balls_dropped = s_balls_heavy = 0; }
    if (effect == ANIM_EFFECT_EASTER || effect == ANIM_EFFECT_BLOCKS) { plats_refresh(); s_walk_best_top = 100000; s_walk_jumps_up = 0; }
    if (duration_sec < 0) duration_sec = settings.anim_duration_sec > 0 ? settings.anim_duration_sec : 25;
    if (duration_sec == 0) {
        s_stop_tick = 0; /* Continuous mode: runs all day (24h) until stopped or date changes */
    } else {
        s_stop_tick = lv_tick_get() + (uint32_t)duration_sec * 1000u;
    }
    s_tick_counter = 0;

    time_t now_sec = anim_now();
    struct tm tm_now;
    if (localtime_r(&now_sec, &tm_now)) {
        s_active_day = tm_now.tm_yday;
    } else {
        s_active_day = -1;
    }

    /* Particle count limits:
     * - Balloons: reduced by a third (14 for test burst, 7 for continuous 24h mode; half of it on a Toon 1)
     * - Continuous mode for other effects: moderate counts so screen stays clear
     * - Short burst mode: MAX_PARTICLES (24) */
    int active_limit = MAX_PARTICLES;
    if (effect == ANIM_EFFECT_BALLOONS) {
        active_limit = (s_stop_tick == 0) ? 7 : 14;   /* 7 (3 on a Toon 1) with the garland: it costs about one balloon */
    } else if (effect == ANIM_EFFECT_SINT) {
        active_limit = (s_stop_tick == 0) ? 10 : 16;
    } else if (effect == ANIM_EFFECT_BLOCKS) {
        active_limit = 8;                 /* 4 on a Toon 1 */
    } else if (effect == ANIM_EFFECT_KINGSDAY) {
        active_limit = (s_stop_tick == 0) ? 10 : 14;
    } else if (effect == ANIM_EFFECT_BALLS) {
        active_limit = 8;                 /* 4 on a Toon 1 */
    } else if (effect == ANIM_EFFECT_EASTER) {
        active_limit = 6;                 /* six bunnies (4 on a Toon 1: halved, at least 4) */
    } else if (effect == ANIM_EFFECT_CHRISTMAS) {
        active_limit = (s_stop_tick == 0) ? 8 : 20;     /* all day: 8 flakes (4 on a Toon 1); the decorations cost about one more */
    } else if (s_stop_tick == 0) {
        if (effect == ANIM_EFFECT_HEARTS) active_limit = 12;
        else if (effect == ANIM_EFFECT_LEAVES) active_limit = 12;
        else if (effect == ANIM_EFFECT_SNOW || effect == ANIM_EFFECT_CONFETTI) active_limit = 14;
    }
#ifdef TOON1
    /* Toon 1: half the sprites (user request) — smaller 800x480 panel and a
     * much slower CPU (ARM926) than the Toon 2. */
    active_limit /= 2;
    if (active_limit < 4 && effect != ANIM_EFFECT_BALLOONS) active_limit = 4;   /* balloons: 3 on a Toon 1, the garland pays for the 4th */
#endif

    /* Initialize particles for chosen effect */
    for (int i = 0; i < active_limit; i++) {
        if (effect == ANIM_EFFECT_BALLOONS)        spawn_balloon(&s_particles[i], 1);
        else if (effect == ANIM_EFFECT_CONFETTI)    spawn_confetti(&s_particles[i], 1);
        else if (effect == ANIM_EFFECT_KINGSDAY)    spawn_kings(&s_particles[i], 1);
        else if (effect == ANIM_EFFECT_EASTER)      spawn_bunny(&s_particles[i], i);
        else if (effect == ANIM_EFFECT_BALLS)       spawn_ball(&s_particles[i], 1);
        else if (effect == ANIM_EFFECT_BLOCKS)      spawn_blocks(&s_particles[i], i);
        else if (effect == ANIM_EFFECT_SNOW)        spawn_snow(&s_particles[i], 1);
        else if (effect == ANIM_EFFECT_LEAVES)      spawn_leaf(&s_particles[i], 1);
        else if (effect == ANIM_EFFECT_HEARTS)      spawn_heart(&s_particles[i], 1);
        else if (effect == ANIM_EFFECT_SINT)        spawn_present(&s_particles[i], 1);
        else if (effect == ANIM_EFFECT_CHRISTMAS)   spawn_christmas(&s_particles[i], 1);
    }
    for (int i = active_limit; i < MAX_PARTICLES; i++) {
        s_particles[i].active = 0;
        if (s_particles[i].cont) lv_obj_add_flag(s_particles[i].cont, LV_OBJ_FLAG_HIDDEN);
    }

    if (effect == ANIM_EFFECT_FIREWORKS) {
        for (int i = 0; i < MAX_PARTICLES; i++) {
            s_particles[i].active = 0;
            lv_obj_add_flag(s_particles[i].cont, LV_OBJ_FLAG_HIDDEN);
        }
        spawn_firework_burst(0);
        spawn_firework_burst(1);
    }

    lv_obj_clear_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
    lv_timer_resume(s_timer);
    ui_dim_timers_update();   /* dimmed: the normal frame rate while it plays */
}

static void anim_pending_cb(lv_timer_t * t) {
    (void)t;
    if (s_pending_effect >= 0) {
        int eff = s_pending_effect;
        int dur = s_pending_duration;
        s_pending_effect = -1;
        if (eff == 0) anim_overlay_apply_stop();
        else anim_overlay_apply_trigger((anim_effect_t)eff, dur);
    }
}

void anim_overlay_trigger(anim_effect_t effect, int duration_sec) {
    s_pending_duration = duration_sec;
    s_pending_effect = (int)effect;
}

void anim_overlay_trigger_by_name(const char * name, int duration_sec) {
    anim_effect_t eff = anim_effect_from_name(name);
    anim_overlay_trigger(eff, duration_sec);
}

void anim_overlay_stop(void) {
    s_pending_effect = 0;
}

int anim_overlay_is_active(void) {
    return (s_current_effect != ANIM_EFFECT_NONE);
}

anim_effect_t anim_overlay_get_current(void) {
    return s_current_effect;
}

const char * anim_effect_name(anim_effect_t effect) {
    switch (effect) {
        case ANIM_EFFECT_BALLOONS:  return "balloons";
        case ANIM_EFFECT_CONFETTI:  return "confetti";
        case ANIM_EFFECT_SNOW:      return "snow";
        case ANIM_EFFECT_FIREWORKS: return "fireworks";
        case ANIM_EFFECT_LEAVES:    return "leaves";
        case ANIM_EFFECT_HEARTS:    return "hearts";
        case ANIM_EFFECT_SINT:      return "sint";
        case ANIM_EFFECT_CHRISTMAS: return "christmas";
        case ANIM_EFFECT_EASTER:    return "easter";
        case ANIM_EFFECT_KINGSDAY:  return "kingsday";
        case ANIM_EFFECT_BALLS:     return "balls";
        case ANIM_EFFECT_BLOCKS:    return "blocks";
        default:                    return "none";
    }
}

const char * anim_effect_title(anim_effect_t effect) {
    switch (effect) {
        case ANIM_EFFECT_BALLOONS:  return tr("Ballonnen", "Balloons");
        case ANIM_EFFECT_CONFETTI:  return tr("Confetti", "Confetti");
        case ANIM_EFFECT_SNOW:      return tr("Sneeuw", "Snow");
        case ANIM_EFFECT_FIREWORKS: return tr("Vuurwerk", "Fireworks");
        case ANIM_EFFECT_LEAVES:    return tr("Herfstbladeren", "Autumn leaves");
        case ANIM_EFFECT_HEARTS:    return tr("Hartjes", "Hearts");
        case ANIM_EFFECT_SINT:      return tr("Sinterklaas", "St. Nicholas");
        case ANIM_EFFECT_CHRISTMAS: return tr("Kerst", "Christmas");
        case ANIM_EFFECT_EASTER:    return tr("Pasen", "Easter");
        case ANIM_EFFECT_KINGSDAY:  return tr("Koningsdag", "King's Day");
        case ANIM_EFFECT_BALLS:     return tr("Stuiterballen", "Bouncing balls");
        case ANIM_EFFECT_BLOCKS:    return tr("Pixelcraft", "Pixelcraft");
        default:                    return tr("Geen", "None");
    }
}

anim_effect_t anim_effect_from_name(const char * name) {
    if (!name || !name[0]) return ANIM_EFFECT_NONE;
    if (strcasecmp(name, "balloons") == 0 || strcasecmp(name, "balloon") == 0 || strcasecmp(name, "ballonnen") == 0)
        return ANIM_EFFECT_BALLOONS;
    if (strcasecmp(name, "confetti") == 0)
        return ANIM_EFFECT_CONFETTI;
    if (strcasecmp(name, "snow") == 0 || strcasecmp(name, "sneeuw") == 0)
        return ANIM_EFFECT_SNOW;
    if (strcasecmp(name, "fireworks") == 0 || strcasecmp(name, "firework") == 0 || strcasecmp(name, "vuurwerk") == 0)
        return ANIM_EFFECT_FIREWORKS;
    if (strcasecmp(name, "leaves") == 0 || strcasecmp(name, "leaf") == 0 || strcasecmp(name, "herfst") == 0)
        return ANIM_EFFECT_LEAVES;
    if (strcasecmp(name, "hearts") == 0 || strcasecmp(name, "heart") == 0 || strcasecmp(name, "hartjes") == 0)
        return ANIM_EFFECT_HEARTS;
    if (strcasecmp(name, "sint") == 0 || strcasecmp(name, "sinterklaas") == 0 || strcasecmp(name, "present") == 0 || strcasecmp(name, "presents") == 0 || strcasecmp(name, "pakjes") == 0)
        return ANIM_EFFECT_SINT;
    if (strcasecmp(name, "christmas") == 0 || strcasecmp(name, "kerst") == 0 || strcasecmp(name, "santa") == 0 || strcasecmp(name, "xmas") == 0)
        return ANIM_EFFECT_CHRISTMAS;
    if (strcasecmp(name, "easter") == 0 || strcasecmp(name, "pasen") == 0)
        return ANIM_EFFECT_EASTER;
    if (strcasecmp(name, "kingsday") == 0 || strcasecmp(name, "koningsdag") == 0 || strcasecmp(name, "king") == 0)
        return ANIM_EFFECT_KINGSDAY;
    if (strcasecmp(name, "balls") == 0 || strcasecmp(name, "ball") == 0 || strcasecmp(name, "bounce") == 0 ||
        strcasecmp(name, "ballen") == 0 || strcasecmp(name, "stuiter") == 0)
        return ANIM_EFFECT_BALLS;
    if (strcasecmp(name, "blocks") == 0 || strcasecmp(name, "pixelcraft") == 0 || strcasecmp(name, "blokjes") == 0)
        return ANIM_EFFECT_BLOCKS;
    return ANIM_EFFECT_NONE;
}

/* How often the date is looked at. It used to be hourly from boot, which on a
 * Toon that runs for days meant one look per day at a fixed odd hour, e.g.
 * 00:30. The 35 s effect played then, nobody saw it, and the day was marked
 * done: Sint on 5 Dec only showed after a restart. Now it is looked at every
 * 5 minutes and the effect runs all day (until midnight). */
void anim_overlay_check_seasonal(void) {
    if (!settings.anim_enabled || !settings.anim_seasonal_enabled) return;

    time_t now = anim_now();
    struct tm tm;
    localtime_r(&now, &tm);

    anim_effect_t eff = anim_seasonal_effect(&tm);

    /* The window of a seasonal effect that began inside a day has closed (fireworks
     * stop at 06:00 on 1 Jan): end it, unless the user has started something else. */
    static anim_effect_t s_seasonal_running = ANIM_EFFECT_NONE;
    if (s_seasonal_running != ANIM_EFFECT_NONE) {
        if (s_current_effect == s_seasonal_running && eff != s_seasonal_running) anim_overlay_stop();
        if (s_current_effect != s_seasonal_running || eff != s_seasonal_running) s_seasonal_running = ANIM_EFFECT_NONE;
    }
    if (eff == ANIM_EFFECT_NONE) return;

    /* Once per effect and day: if the user stops it, it stays stopped. */
    static int s_done_year = -1, s_done_yday = -1, s_done_effect = -1;
    if (tm.tm_year == s_done_year && tm.tm_yday == s_done_yday && (int)eff == s_done_effect) return;

    /* Already playing (carried on past midnight): today's turn is this one. */
    if (s_current_effect == eff) {
        s_done_year = tm.tm_year; s_done_yday = tm.tm_yday; s_done_effect = (int)eff;
        s_seasonal_running = eff;
        return;
    }

    /* A manual or birthday effect is playing: leave it alone and look again later. */
    if (s_current_effect != ANIM_EFFECT_NONE || s_pending_effect > 0) return;

    s_done_year = tm.tm_year; s_done_yday = tm.tm_yday; s_done_effect = (int)eff;
    anim_overlay_trigger(eff, 0);   /* 0 = all day, ends at midnight */
    s_seasonal_running = eff;
}

int anim_overlay_visible_count(void) {
    int n = 0;
    if (!s_overlay || lv_obj_has_flag(s_overlay, LV_OBJ_FLAG_HIDDEN)) return 0;
    for (int i = 0; i < MAX_PARTICLES; i++)
        if (s_particles[i].active && s_particles[i].cont && !lv_obj_has_flag(s_particles[i].cont, LV_OBJ_FLAG_HIDDEN)) n++;
    return n;
}
