/* anim_fun.inc - the playful overlay effects, included by anim_overlay.c (they share its
 * particle pool and helpers, so this is not a file of its own):
 *   King's Day   orange crowns and Dutch flags falling
 *   Easter       bunnies that hop around and sit on the tiles
 *   Pixelcraft   blocky figures that walk on the tiles and jump up to the next tile
 *   Balls        balls that bounce on texts, buttons and the floor
 * Every figure is a plain asset or a few plain rectangles: nothing is rotated or
 * zoomed while drawing, so the cost stays low on a Toon 1. */

/* ---------- small helpers for rectangles and assets ---------- */

static uint32_t mc_dark(uint32_t c) {      /* 3/4 as bright: the leg and arm on the far side */
    return (((c >> 16) & 255) * 3 / 4) << 16 | (((c >> 8) & 255) * 3 / 4) << 8 | ((c & 255) * 3 / 4);
}

static void mc_box(lv_obj_t * o, uint32_t color, int x, int y, int w, int h) {
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_radius(o, 0, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_shadow_width(o, 0, 0);
}

/* Show an image asset in a particle, with a colour. */
static void spawn_asset(particle_t * p, const lv_img_dsc_t * src, uint32_t color) {
    lv_obj_clear_flag(p->img, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->gloss, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->body, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->tail, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->lbl, LV_OBJ_FLAG_HIDDEN);
    img_plain(p);
    lv_img_set_zoom(p->img, 256);
    lv_img_set_angle(p->img, 0);
    lv_img_set_src(p->img, src);
    lv_obj_set_style_img_recolor(p->img, lv_color_hex(color), 0);
    lv_obj_set_style_img_recolor_opa(p->img, 255, 0);
    p->color = color;
}

/* ---------- King's Day: orange crowns and Dutch flags ---------- */

static const uint32_t PALETTE_CROWNS[] = { 0xff6a00, 0xff8c1a, 0xff7a00, 0xffa040 };
#define NUM_CROWNS (sizeof(PALETTE_CROWNS)/sizeof(PALETTE_CROWNS[0]))
#define FLAG_RED   0xae1c28
#define FLAG_WHITE 0xffffff
#define FLAG_BLUE  0x21468b

/* A crown (a picture, rocked like a leaf) or a flag (three stripes that wave a little). */
static void spawn_kings(particle_t * p, int stagger) {
    p->active = 1;
    p->base_x = frand(SUNI(20), DISP_HOR - SUNI(80));
    p->amp = frand(SUNI(15), SUNI(40));
    p->freq = frand(0.02f, 0.05f);
    p->phase = frand(0, (float)(2 * M_PI));
    p->vy = frand(1.4f, 2.8f);
    p->x = p->base_x;
    p->y = stagger ? frand(-30, (float)DISP_VER) : -frand(20, 80);
    lv_obj_add_flag(p->lbl, LV_OBJ_FLAG_HIDDEN);
    img_plain(p);
    if (rand() & 1) {                                           /* crown */
        int zi = rand() % CROWN_ZOOMS;
        p->group = 0;
        lv_obj_clear_flag(p->img, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(p->body, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(p->tail, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(p->gloss, LV_OBJ_FLAG_HIDDEN);
        p->rot_kind = ROT_CROWN;
        p->sf_zi = zi;
        p->base_w = (64 * CROWN_ZOOM[zi]) / 256;
        p->base_h = p->base_w;
        rot_set_angle(p, 0);
        p->color = PALETTE_CROWNS[rand() % NUM_CROWNS];
        lv_obj_set_style_img_recolor(p->img, lv_color_hex(p->color), 0);
        lv_obj_set_style_img_recolor_opa(p->img, 255, 0);
        lv_obj_set_size(p->cont, p->base_w + 12, p->base_h + 12);
    } else {                                                    /* flag: red, white, blue */
        const int fw = (rand() & 1) ? 38 : 30, sh = fw * 2 / 9;
        p->group = 1;
        lv_obj_add_flag(p->img, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(p->body, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(p->tail, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(p->gloss, LV_OBJ_FLAG_HIDDEN);
        mc_box(p->body, FLAG_RED, 0, 0, fw, sh);
        mc_box(p->tail, FLAG_WHITE, 0, sh, fw, sh);
        mc_box(p->gloss, FLAG_BLUE, 0, 2 * sh, fw, sh);
        p->base_w = fw;
        p->base_h = 3 * sh;
        lv_obj_set_size(p->cont, fw + 8, 3 * sh + 8);
    }
    lv_obj_clear_flag(p->cont, LV_OBJ_FLAG_HIDDEN);
}

static void kings_step(particle_t * p) {
    p->y += p->vy * TSCALE;
    float sway = sinf(p->phase + (float)s_tick_counter * TSCALE * p->freq);
    p->x = p->base_x + p->amp * sway;
    if (p->group == 0) {
        rot_set_angle(p, (int)(sway * 350.0f));                 /* rocks up to 35 degrees */
    } else {
        int w = (int)(sway * 2.4f);                             /* the flag waves: red and blue slide the other way */
        lv_obj_set_x(p->body, w);
        lv_obj_set_x(p->gloss, -w);
    }
    if (p->y > DISP_VER + SUNI(20)) spawn_kings(p, 0);
    lv_obj_set_pos(p->cont, (lv_coord_t)p->x, (lv_coord_t)p->y);
}

/* ---------- walking on the tiles (Easter bunnies and Pixelcraft figures) ----------
 * The tiles of the screen are the ground: the top edge of every tile that is high
 * enough for a whole figure to be seen above it, and the bottom of the screen. A
 * figure either stands on one (state 0) or is in the air (state 1). In the air it
 * has gravity and lands on the first tile top it comes down on, also on a tile on
 * the other side of the 8 px gap between tiles. A jump to another tile is worked
 * out so that it really arrives there. x is the middle of the feet, y the feet. */
#define WG 0.5f                  /* gravity, pixels per step per step */
#define WALK_MAX_UP 150.0f       /* highest jump, pixels */
#define PLAT_MAX 16
#define PLAT_MIN_TOP 90          /* a tile lower than this has no room above it for a figure */
#define LAND_TOL 6.0f

typedef struct { int x1, x2, top; } plat_t;
static plat_t s_plats[PLAT_MAX];
static int s_nplats = 0;
static lv_obj_t * s_plat_scr = NULL;
static int s_walk_best_top = 100000, s_walk_jumps_up = 0;     /* for tests */

static void plats_collect(lv_obj_t * parent, int depth) {
    uint32_t n = lv_obj_get_child_cnt(parent);
    for (uint32_t i = 0; i < n && s_nplats < PLAT_MAX - 1; i++) {
        lv_obj_t * o = lv_obj_get_child(parent, i);
        if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) continue;
        lv_area_t a;
        lv_obj_get_coords(o, &a);
        int w = lv_area_get_width(&a), h = lv_area_get_height(&a);
        if (w < 60 || h < 30) continue;
        if (w > DISP_HOR * 8 / 10 && h > DISP_VER * 8 / 10) {      /* a full-screen holder: look inside */
            if (depth < 2) plats_collect(o, depth + 1);
            continue;
        }
        if (a.y1 < PLAT_MIN_TOP) continue;
        s_plats[s_nplats].x1 = a.x1; s_plats[s_nplats].x2 = a.x2; s_plats[s_nplats].top = a.y1;
        s_nplats++;
    }
}

static int plat_same(const particle_t * p, const plat_t * q) {
    return q->top == (int)p->ptop && q->x1 == (int)p->px1 && q->x2 == (int)p->px2;
}

static void walker_set_plat(particle_t * p, const plat_t * q) {
    p->px1 = (float)q->x1; p->px2 = (float)q->x2; p->ptop = (float)q->top;
}

/* Read the tiles again. A figure whose tile has gone (another screen) starts to fall. */
static void plats_refresh(void) {
    s_plat_scr = lv_scr_act();
    s_nplats = 0;
    plats_collect(s_plat_scr, 0);
    s_plats[s_nplats].x1 = 0; s_plats[s_nplats].x2 = DISP_HOR - 1; s_plats[s_nplats].top = DISP_VER;   /* the floor */
    s_nplats++;
    for (int i = 0; i < MAX_PARTICLES; i++) {
        particle_t * p = &s_particles[i];
        if (!p->active || p->state) continue;
        int found = 0;
        for (int k = 0; k < s_nplats; k++) if (plat_same(p, &s_plats[k])) { found = 1; break; }
        if (!found) { p->state = 1; p->vy = 0; }
    }
}

/* Once a second, and when another screen is shown. */
static void plats_update(void) {
    if (lv_scr_act() != s_plat_scr || s_tick_counter % (1000 / TICK_MS) == 1) plats_refresh();
}

/* Put a figure on a random tile. */
static void walker_start(particle_t * p, float hw) {
    if (s_nplats == 0) plats_refresh();
    const plat_t * q = &s_plats[rand() % s_nplats];
    float lo = q->x1 + hw + 8, hi = q->x2 - hw - 8;
    walker_set_plat(p, q);
    p->x = hi > lo ? frand(lo, hi) : (q->x1 + q->x2) * 0.5f;
    p->y = (float)q->top;
    p->state = 0;
    p->vx = p->vy = 0;
}

/* Jump to another tile: pick one that can be reached (prefer_up: a higher one, if there is),
 * and give the figure the speed that arrives there. Returns 1 if it jumped. */
static int walker_jump(particle_t * p, int prefer_up) {
    float xs[PLAT_MAX], vxs[PLAT_MAX], vys[PLAT_MAX];
    int ids[PLAT_MAX], up[PLAT_MAX], nc = 0, nup = 0;
    for (int k = 0; k < s_nplats; k++) {
        const plat_t * q = &s_plats[k];
        if (plat_same(p, q)) continue;
        float dy = p->ptop - (float)q->top;                      /* > 0: the tile is higher */
        if (dy > WALK_MAX_UP || dy < -260.0f) continue;
        const float m = 16.0f;
        if (q->x2 - q->x1 < 2 * m) continue;
        float t = p->x + frand(-80.0f, 80.0f);
        if (t < q->x1 + m) t = q->x1 + m;
        if (t > q->x2 - m) t = q->x2 - m;
        float apex = (dy > 0 ? dy : 0.0f) + 28.0f;                /* a little above the target */
        float vy0 = -anim_sqrt(2.0f * WG * apex);
        float T = -vy0 / WG + anim_sqrt(2.0f * (apex - dy) / WG); /* up, then down onto the tile */
        float vx = (t - p->x) / T;
        if (fabsf(vx) > 7.0f) continue;                          /* too far to reach */
        ids[nc] = k; xs[nc] = t; vxs[nc] = vx; vys[nc] = vy0; up[nc] = dy > 8.0f;
        if (up[nc]) nup++;
        nc++;
    }
    if (nc == 0) return 0;
    int want_up = prefer_up && nup > 0, pick = -1, seen = 0;
    int n = want_up ? nup : nc;
    int r = rand() % n;
    for (int i = 0; i < nc; i++) {
        if (want_up && !up[i]) continue;
        if (seen++ == r) { pick = i; break; }
    }
    if (pick < 0) return 0;
    p->vx = vxs[pick];
    p->vy = vys[pick];
    p->state = 1;
    if (up[pick]) s_walk_jumps_up++;
    (void)xs; (void)ids;
    return 1;
}

/* One step in the air: gravity, the side walls, and landing on the first tile top below. */
static void walker_air_step(particle_t * p, float hw) {
    float prev = p->y;
    p->vy += WG * TSCALE;
    if (p->vy > 14.0f) p->vy = 14.0f;
    p->x += p->vx * TSCALE;
    p->y += p->vy * TSCALE;
    if (p->x < hw)            { p->x = hw;            p->vx =  fabsf(p->vx); }
    if (p->x > DISP_HOR - hw) { p->x = DISP_HOR - hw; p->vx = -fabsf(p->vx); }
    if (p->vy <= 0) return;
    const plat_t * best = NULL;
    for (int k = 0; k < s_nplats; k++) {
        const plat_t * q = &s_plats[k];
        if (p->x >= q->x1 && p->x <= q->x2 && prev <= q->top + LAND_TOL && p->y >= q->top)
            if (!best || q->top < best->top) best = q;
    }
    if (!best) return;
    p->y = (float)best->top;
    p->state = 0;
    p->vy = 0;
    walker_set_plat(p, best);
    if (best->top < DISP_VER && best->top < s_walk_best_top) s_walk_best_top = best->top;
}

/* For tests: the highest tile any figure has landed on (smallest top), jumps to a higher tile,
 * and figures that are outside the screen right now. */
void anim_overlay_walk_stats(int * best_top, int * jumps_up, int * outside) {
    int out = 0;
    for (int i = 0; i < MAX_PARTICLES; i++) {
        particle_t * p = &s_particles[i];
        if (!p->active) continue;
        if (p->x < -10 || p->x > DISP_HOR + 10 || p->y < 0 || p->y > DISP_VER + 2) out++;
    }
    if (best_top) *best_top = s_walk_best_top;
    if (jumps_up) *jumps_up = s_walk_jumps_up;
    if (outside) *outside = out;
}

/* ---------- Easter: bunnies ---------- */

#define RABBIT_W 76
#define RABBIT_H 76
#define RABBIT_FEET 72           /* the picture's feet are on this row */

static const uint32_t PALETTE_BUNNIES[] = { 0xf4efe6, 0xd9b38c, 0xbdbdbd, 0xc08a5a, 0xf3d3dc };
#define NUM_BUNNIES (sizeof(PALETTE_BUNNIES)/sizeof(PALETTE_BUNNIES[0]))

static void rabbit_face(particle_t * p, int right) {
    lv_img_set_src(p->img, right ? &icon_anim_rabbit_r : &icon_anim_rabbit_l);
    p->sf_ai = right;
}

static void bunny_place(particle_t * p) {
    lv_obj_set_pos(p->cont, (lv_coord_t)(p->x - RABBIT_W / 2), (lv_coord_t)(p->y - RABBIT_FEET));
}

static void spawn_bunny(particle_t * p, int index) {
    p->active = 1;
    spawn_asset(p, &icon_anim_rabbit_r, PALETTE_BUNNIES[index % NUM_BUNNIES]);
    walker_start(p, 24.0f);
    p->walk_v = (rand() & 1) ? 1.0f : -1.0f;
    rabbit_face(p, p->walk_v > 0);
    p->tumble_speed = frand(5, 40);                             /* sits still this long first */
    lv_obj_set_size(p->cont, RABBIT_W + 4, RABBIT_H + 4);
    bunny_place(p);
    lv_obj_clear_flag(p->cont, LV_OBJ_FLAG_HIDDEN);
}

/* A bunny sits, then hops a little along its tile, or now and then makes a big hop to another
 * tile (up or down) and sits there. */
static void bunny_step(particle_t * p) {
    if (p->state) {
        walker_air_step(p, 24.0f);
        if (!p->state) { p->vx = 0; p->tumble_speed = frand(10, 40); }       /* landed: sit a while */
    } else if (p->tumble_speed > 0) {
        p->tumble_speed -= TSCALE;
    } else {
        int dir = p->walk_v > 0 ? 1 : -1;
        if (rand() % 4 == 0 && walker_jump(p, rand() % 3 != 0)) {
            p->walk_v = p->vx > 0 ? 1.0f : -1.0f;                          /* big hop to another tile */
        } else {
            if (rand() % 4 == 0) dir = -dir;
            if (p->x + dir * 80 > p->px2 - 16 || p->x + dir * 80 < p->px1 + 16) dir = -dir;   /* stay on the tile */
            p->walk_v = (float)dir;
            p->vx = dir * 3.0f;
            p->vy = -frand(5.5f, 7.5f);
            p->state = 1;                                                   /* a small hop */
        }
    }
    int right = p->walk_v > 0;
    if (right != p->sf_ai) rabbit_face(p, right);
    bunny_place(p);
}

/* ---------- Pixelcraft figures ----------
 * A Steve, a creeper, a pig, a zombie and a skeleton, each a handful of plain rectangles
 * (head, body, two legs, an arm or snout, an eye), in side view. They walk along their tile,
 * the legs and arm swinging in four steps, turn at the edge or step off it, and now and then
 * jump up to a higher tile. Sizes are in blocks `u` (3 px on a Toon 1, 4 px on a Toon 2):
 * a human is 32 blocks high. */
enum { MC_STEVE = 0, MC_CREEPER, MC_PIG, MC_ZOMBIE, MC_SKELETON, MC_KINDS };
static const uint8_t MC_ORDER[8] = { MC_STEVE, MC_CREEPER, MC_PIG, MC_ZOMBIE, MC_SKELETON, MC_STEVE, MC_PIG, MC_CREEPER };
static const float MC_SPEED[MC_KINDS] = { 2.0f, 1.4f, 1.2f, 1.1f, 1.7f };

/* Where the moving parts are, for walking frame 0..3 and the direction the figure faces. */
static void mc_layout(particle_t * p, int frame, int face) {
    static const int SWING[4] = { -1, 0, 1, 0 };
    const int u = p->base_w, kind = p->sf_zi, dir = face ? 1 : -1;
    const int s = SWING[frame] * u;
    if (kind == MC_PIG) {                                       /* four legs, two shown; head and snout in front */
        const int bx = dir > 0 ? u : 4 * u, hx = dir > 0 ? 10 * u : 0;
        lv_obj_set_pos(p->body, bx, 21 * u);
        lv_obj_set_pos(p->gloss, hx, 20 * u);
        lv_obj_set_pos(p->tail, bx + u + s, 28 * u);
        lv_obj_set_pos(p->extra[0], bx + 7 * u - s, 28 * u);
        lv_obj_set_pos(p->extra[1], dir > 0 ? 14 * u : 0, 22 * u);
        lv_obj_set_pos(p->extra[2], hx + (dir > 0 ? 3 * u : 2 * u), 21 * u);
    } else {
        const int leg_n = kind == MC_CREEPER ? 6 : 12;
        const int leg_h = leg_n * u;
        const int off = (32 - 20 - leg_n) * u;                  /* feet at the bottom of the box */
        const int cx = 8 * u;
        lv_obj_set_pos(p->tail, cx - 2 * u + s, off + 20 * u);                 /* near leg */
        lv_obj_set_height(p->tail, leg_h);
        lv_obj_set_pos(p->extra[0], cx - 2 * u - s, off + 20 * u);             /* far leg */
        lv_obj_set_height(p->extra[0], leg_h);
        if (kind == MC_ZOMBIE || kind == MC_SKELETON) {                        /* arm held out in front */
            lv_obj_set_size(p->extra[1], 10 * u, 4 * u);
            lv_obj_set_pos(p->extra[1], dir > 0 ? cx - 2 * u : cx + 2 * u - 10 * u, off + 9 * u);
        } else if (kind == MC_STEVE) {                                         /* arm swinging against the leg */
            lv_obj_set_pos(p->extra[1], cx - 2 * u - s, off + 8 * u);
        }
        lv_obj_set_pos(p->extra[2], cx - 4 * u + (dir > 0 ? 5 * u : u), off + 3 * u);   /* eye on the front of the head */
    }
    p->sf_ai = frame * 2 + (dir > 0);
}

static void spawn_blocks(particle_t * p, int index) {
    p->active = 1;
    const int kind = MC_ORDER[index % 8];
    const int u = DISP_HOR >= 1000 ? 4 : 3;
    for (int e = 0; e < 3; e++)
        if (!p->extra[e]) {
            p->extra[e] = lv_obj_create(p->cont);
            lv_obj_remove_style_all(p->extra[e]);
            lv_obj_clear_flag(p->extra[e], LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        }
    lv_obj_add_flag(p->lbl, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->img, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(p->body, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(p->tail, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(p->gloss, LV_OBJ_FLAG_HIDDEN);
    for (int e = 0; e < 3; e++) lv_obj_clear_flag(p->extra[e], LV_OBJ_FLAG_HIDDEN);
    if (kind == MC_CREEPER) lv_obj_add_flag(p->extra[1], LV_OBJ_FLAG_HIDDEN);   /* no arms */
    img_plain(p);

    p->base_w = u;
    p->sf_zi = kind;
    if (kind == MC_PIG) {
        mc_box(p->gloss, 0xf2aab2, 0, 0, 6 * u, 6 * u);                   /* head */
        mc_box(p->body, 0xf0a0a8, 0, 0, 11 * u, 7 * u);                   /* body */
        mc_box(p->tail, 0xe08c98, 0, 0, 3 * u, 4 * u);                    /* legs */
        mc_box(p->extra[0], mc_dark(0xe08c98), 0, 0, 3 * u, 4 * u);
        mc_box(p->extra[1], 0xd9808c, 0, 0, 2 * u, 3 * u);                /* snout */
        mc_box(p->extra[2], 0x222222, 0, 0, u, u);                        /* eye */
    } else {
        const int leg_h = (kind == MC_CREEPER ? 6 : 12) * u;
        uint32_t head, torso, leg, arm, eye;
        if (kind == MC_STEVE)         { head = 0xc99a73; torso = index >= 5 ? 0xb03a9a : 0x00a9a9; leg = 0x3b3fb0; arm = torso; eye = 0x3a2a8a; }
        else if (kind == MC_CREEPER)  { head = 0x4fb83a; torso = 0x45a533; leg = 0x3c8f2c; arm = 0;     eye = 0x1b3a14; }
        else if (kind == MC_ZOMBIE)   { head = 0x5f9a45; torso = 0x2a9a9a; leg = 0x35358f; arm = 0x5f9a45; eye = 0x1f3a14; }
        else                          { head = 0xdcdcdc; torso = 0xb8b8b8; leg = 0xa0a0a0; arm = 0xb8b8b8; eye = 0x202020; }
        mc_box(p->gloss, head, 0, 0, 8 * u, 8 * u);                       /* head */
        mc_box(p->body, torso, 0, 0, 4 * u, 12 * u);                      /* body */
        mc_box(p->tail, leg, 0, 0, 4 * u, leg_h);                         /* legs */
        mc_box(p->extra[0], mc_dark(leg), 0, 0, 4 * u, leg_h);
        mc_box(p->extra[1], arm ? mc_dark(arm) : 0, 0, 0, 4 * u, 12 * u);
        mc_box(p->extra[2], eye, 0, 0, 2 * u, 2 * u);
        const int cx = 8 * u, off = (32 - 20 - (kind == MC_CREEPER ? 6 : 12)) * u;
        lv_obj_set_pos(p->gloss, cx - 4 * u, off);                        /* these two do not move */
        lv_obj_set_pos(p->body, cx - 2 * u, off + 8 * u);
    }
    walker_start(p, 7.0f * u);
    p->walk_v = (rand() & 1) ? MC_SPEED[kind] : -MC_SPEED[kind];
    p->vx = p->walk_v;
    p->phase = frand(0, 16);
    mc_layout(p, 0, p->walk_v > 0);
    lv_obj_set_size(p->cont, 16 * u, 32 * u);
    lv_obj_set_pos(p->cont, (lv_coord_t)(p->x - 8 * u), (lv_coord_t)(p->y - 32 * u));
    lv_obj_clear_flag(p->cont, LV_OBJ_FLAG_HIDDEN);
}

/* On a tile: walk; at the edge turn round (or now and then step off); now and then jump. */
static void figure_ground(particle_t * p) {
    p->vx = p->walk_v;
    p->x += p->vx * TSCALE;
    if (p->x < p->px1 || p->x > p->px2) {
        if (p->ptop >= DISP_VER || rand() % 10 < 7) {
            p->walk_v = -p->walk_v;
            p->x = p->x < p->px1 ? p->px1 : p->px2;
        } else {
            p->state = 1;                                       /* walks off the edge and falls */
            p->vy = 0;
            return;
        }
    }
    if (rand() % 220 == 0 && walker_jump(p, rand() % 4 != 0)) {
        p->walk_v = p->vx > 0 ? fabsf(p->walk_v) : -fabsf(p->walk_v);
        return;
    }
    if (rand() % 700 == 0) p->walk_v = -p->walk_v;
}

static void figure_step(particle_t * p) {
    const int u = p->base_w;
    int frame = 2;
    if (p->state) {                                             /* in the air: legs held still (frame 2) */
        walker_air_step(p, 7.0f * u);
        if (!p->state) p->vx = p->walk_v;
    } else {
        figure_ground(p);
        p->phase += TSCALE;
        frame = ((int)(p->phase / 4.0f)) & 3;                   /* a new leg position every 4 steps */
    }
    int face = (p->state && fabsf(p->vx) > 0.3f) ? p->vx > 0 : p->walk_v > 0;
    int key = frame * 2 + face;
    if (key != p->sf_ai) mc_layout(p, frame, face);
    lv_obj_set_pos(p->cont, (lv_coord_t)(p->x - 8 * u), (lv_coord_t)(p->y - 32 * u));
}

/* ---------- Bouncing balls ----------
 * Balls fall, and bounce on the texts, buttons and images of the screen below, on the floor
 * and the side walls. The rectangles are read from the active screen once a second and when
 * the screen changes. Per ball per step: gravity, move, and one circle-against-rectangle
 * test per obstacle (about 30). Now and then a ball falls out of the bottom of the screen
 * and a new one drops in from the top, and now and then a ball bounces much higher, which
 * also gets one out of a place where it would stay. Nothing is drawn but a plain round box. */
#define BALL_RECTS 64
static lv_area_t s_rects[BALL_RECTS];
static int s_nrects = 0;
static lv_obj_t * s_rect_scr = NULL;
static int s_hits_tile = 0, s_hits_floor = 0, s_balls_dropped = 0, s_balls_heavy = 0;

/* The things a ball can bounce on: texts (as wide as the text really is, not the label
 * box), buttons, switches and images, found by looking inside the tiles. The tile
 * backgrounds are no obstacle: a ball flies over them. */
static void balls_collect(lv_obj_t * parent, int depth) {
    uint32_t n = lv_obj_get_child_cnt(parent);
    for (uint32_t i = 0; i < n && s_nrects < BALL_RECTS; i++) {
        lv_obj_t * o = lv_obj_get_child(parent, i);
        if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) continue;
        lv_area_t a;
        lv_obj_get_coords(o, &a);
        int w = lv_area_get_width(&a), h = lv_area_get_height(&a);
        if (lv_obj_check_type(o, &lv_label_class)) {
            const char * t = lv_label_get_text(o);
            if (!t || !t[0]) continue;
            lv_point_t sz;
            lv_txt_get_size(&sz, t, lv_obj_get_style_text_font(o, LV_PART_MAIN), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            if (sz.x < w) {                                       /* the text is narrower than its box */
                lv_text_align_t al = lv_obj_get_style_text_align(o, LV_PART_MAIN);
                if (al == LV_TEXT_ALIGN_CENTER)     a.x1 += (w - sz.x) / 2;
                else if (al == LV_TEXT_ALIGN_RIGHT) a.x1 += w - sz.x;
                a.x2 = a.x1 + sz.x - 1;
                w = sz.x;
            }
            if (w >= 14 && h >= 10) s_rects[s_nrects++] = a;
        } else if (lv_obj_check_type(o, &lv_btn_class) || lv_obj_check_type(o, &lv_switch_class) ||
                   lv_obj_check_type(o, &lv_img_class)) {
            if (w >= 14 && h >= 10 && w < DISP_HOR / 2) s_rects[s_nrects++] = a;
        } else if (depth < 4) {
            balls_collect(o, depth + 1);                          /* a tile or holder: look inside */
        }
    }
}

static void balls_refresh_rects(void) {
    s_rect_scr = lv_scr_act();
    s_nrects = 0;
    balls_collect(s_rect_scr, 0);
    /* A rectangle inside another (a button on a tile) is no obstacle of its own: a ball
     * between the two would be pushed back and forth for ever. */
    for (int i = 0; i < s_nrects; i++) {
        for (int j = 0; j < s_nrects; j++) {
            if (i == j) continue;
            if (s_rects[j].x1 <= s_rects[i].x1 && s_rects[j].y1 <= s_rects[i].y1 &&
                s_rects[j].x2 >= s_rects[i].x2 && s_rects[j].y2 >= s_rects[i].y2 &&
                (j < i || s_rects[j].x1 != s_rects[i].x1 || s_rects[j].x2 != s_rects[i].x2 ||
                 s_rects[j].y1 != s_rects[i].y1 || s_rects[j].y2 != s_rects[i].y2)) {
                s_rects[i] = s_rects[--s_nrects];
                i--;
                break;
            }
        }
    }
}

static void spawn_ball(particle_t * p, int stagger) {
    p->active = 1;
    p->base_w = SUNI(24) + rand() % SUNI(14);                    /* diameter */
    float r = p->base_w * 0.5f;
    p->color = PALETTE_BALLOONS[rand() % NUM_BALLOONS];
    p->x = frand(r, DISP_HOR - r);
    p->y = stagger ? -r - frand(0, 160) : -r - 4;                /* centre: above the screen, then they drop in */
    p->vx = frand(-3.0f, 3.0f);
    p->vy = frand(0.0f, 3.0f);
    p->amp = frand(0.72f, 0.9f);                                 /* how much of its speed it keeps */
    p->life = 0;                                                 /* steps spent nearly still */
    p->leave = 0;                                                /* 1: falling out of the screen */
    p->an = 0; p->ax = p->x; p->ay = p->y;                       /* where it was a while ago (stuck?) */

    lv_obj_clear_flag(p->body, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->tail, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->lbl, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->img, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(p->gloss, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_size(p->body, p->base_w, p->base_w);
    lv_obj_set_pos(p->body, 0, 0);
    lv_obj_set_style_radius(p->body, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(p->body, lv_color_hex(p->color), 0);
    lv_obj_set_style_bg_opa(p->body, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(p->body, 0, 0);
    lv_obj_set_size(p->cont, p->base_w + 2, p->base_w + 2);
    lv_obj_set_pos(p->cont, (lv_coord_t)(p->x - r), (lv_coord_t)(p->y - r));
    lv_obj_clear_flag(p->cont, LV_OBJ_FLAG_HIDDEN);
}

/* Push a ball out of a rectangle and bounce it. Returns 1 if it hit. */
static int ball_hit_rect(particle_t * p, float r, const lv_area_t * a) {
    float left = (float)a->x1, right = (float)a->x2 + 1, top = (float)a->y1, bottom = (float)a->y2 + 1;
    float cx = p->x < left ? left : (p->x > right ? right : p->x);
    float cy = p->y < top ? top : (p->y > bottom ? bottom : p->y);
    float dx = p->x - cx, dy = p->y - cy, d2 = dx * dx + dy * dy;
    float nx, ny, pen;
    if (d2 >= r * r) return 0;
    if (d2 > 0.0001f) {
        float d = anim_sqrt(d2);
        nx = dx / d; ny = dy / d; pen = r - d;
    } else {                                    /* the centre is inside: leave by the nearest side */
        float l = p->x - left, rr = right - p->x, t = p->y - top, b = bottom - p->y;
        float m = l; nx = -1; ny = 0;
        if (rr < m) { m = rr; nx = 1; ny = 0; }
        if (t < m)  { m = t;  nx = 0; ny = -1; }
        if (b < m)  { m = b;  nx = 0; ny = 1; }
        pen = m + r;
    }
    p->x += nx * pen;
    p->y += ny * pen;
    float vn = p->vx * nx + p->vy * ny;
    if (vn >= 0) return 0;                      /* already moving away */
    p->vx -= (1.0f + p->amp) * vn * nx;
    p->vy -= (1.0f + p->amp) * vn * ny;
    return 1;
}

/* A much higher bounce, to the side as well. */
static void ball_heavy(particle_t * p, float vy_min, float vy_max) {
    p->vy = -frand(vy_min, vy_max);
    p->vx += frand(-4.0f, 4.0f);
    s_balls_heavy++;
}

static void ball_step(particle_t * p) {
    const float r = p->base_w * 0.5f;
    p->vy += 0.55f * TSCALE;                    /* gravity */
    if (p->vy > 16.0f) p->vy = 16.0f;
    p->x += p->vx * TSCALE;
    p->y += p->vy * TSCALE;
    if (p->x < r)            { p->x = r;            p->vx =  fabsf(p->vx) * 0.9f; }
    if (p->x > DISP_HOR - r) { p->x = DISP_HOR - r; p->vx = -fabsf(p->vx) * 0.9f; }

    /* Now and then a ball falls out of the bottom of the screen; a new one drops in from the top. */
    if (!p->leave && rand() % 1800 == 0) p->leave = 1;
    if (p->leave) {
        if (p->y > DISP_VER + r + 4) { s_balls_dropped++; spawn_ball(p, 0); return; }
        lv_obj_set_pos(p->cont, (lv_coord_t)(p->x - r), (lv_coord_t)(p->y - r));
        return;
    }

    if (p->y > DISP_VER - r) {
        p->y = DISP_VER - r;
        if (p->vy > 0) {
            p->vy = -p->vy * p->amp; s_hits_floor++;
            if (rand() % 6 == 0) ball_heavy(p, 15.0f, 21.0f);
        }
        p->vx *= 0.98f;
    }
    for (int k = 0; k < s_nrects; k++)
        if (ball_hit_rect(p, r, &s_rects[k])) {
            s_hits_tile++;
            if (p->vy < -2.0f && rand() % 6 == 0) ball_heavy(p, 15.0f, 21.0f);
        }
    /* Squeezed between two tiles and still inside one: start again from the top. */
    for (int k = 0; k < s_nrects; k++)
        if (p->x > s_rects[k].x1 && p->x < s_rects[k].x2 + 1 && p->y > s_rects[k].y1 && p->y < s_rects[k].y2 + 1) {
            spawn_ball(p, 0);
            return;
        }
    /* A ball that has come to rest gets a kick, so it keeps bouncing. */
    if (fabsf(p->vx) + fabsf(p->vy) < 2.0f) {
        if (++p->life > 10) { p->vy = -frand(11.0f, 16.0f); p->vx = frand(-4.0f, 4.0f); p->life = 0; }
    } else {
        p->life = 0;
    }
    /* Still in about the same place after 40 steps (rolling to and fro on a text, in a corner)?
     * Then a heavy bounce gets it out. */
    if (++p->an >= 40) {
        if (fabsf(p->x - p->ax) + fabsf(p->y - p->ay) < 40.0f) ball_heavy(p, 17.0f, 23.0f);
        p->an = 0; p->ax = p->x; p->ay = p->y;
    }
    lv_obj_set_pos(p->cont, (lv_coord_t)(p->x - r), (lv_coord_t)(p->y - r));
}

/* For tests: bounces on tiles and on the floor so far, balls whose centre is inside a tile,
 * balls that fell out of the screen (and were replaced) and heavy bounces. */
void anim_overlay_ball_stats(int * tile_hits, int * floor_hits, int * stuck_inside, int * dropped, int * heavy) {
    int inside = 0;
    for (int i = 0; i < MAX_PARTICLES; i++) {
        particle_t * p = &s_particles[i];
        if (!p->active || p->leave || s_current_effect != ANIM_EFFECT_BALLS) continue;   /* a ball falling out passes through everything */
        for (int k = 0; k < s_nrects; k++)
            if (p->x > s_rects[k].x1 && p->x < s_rects[k].x2 + 1 && p->y > s_rects[k].y1 && p->y < s_rects[k].y2 + 1) { inside++; break; }
    }
    if (tile_hits) *tile_hits = s_hits_tile;
    if (floor_hits) *floor_hits = s_hits_floor;
    if (stuck_inside) *stuck_inside = inside;
    if (dropped) *dropped = s_balls_dropped;
    if (heavy) *heavy = s_balls_heavy;
}

