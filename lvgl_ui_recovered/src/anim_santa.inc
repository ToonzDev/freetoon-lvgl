/* anim_santa.inc - Santa in his sleigh with four reindeer flying across the screen, included by
 * anim_overlay.c after anim_xmas.inc (it uses its little rasteriser, xcv_*, and xm_img_free).
 *
 * - The team: Santa with a sack of presents in a red sleigh, four reindeer in front of it, the
 *   first one with a red nose that glows. Drawn once at the start, in the screen's own size and
 *   colour depth: the sleigh, a reindeer and Rudolph, each reindeer with its legs stretched and
 *   tucked; the two are swapped every 170 ms, so the reindeer gallop.
 * - A pass: from just left of the screen to just past the right edge in 8 s, in a gentle wave
 *   that climbs a little, at a random height in the upper half. Each reindeer bobs up and down a
 *   bit later than the one in front of it, and pushes forward and back a little, so a wave runs
 *   along the team; the sleigh follows the last one. The reins are lines that follow them.
 * - Presents: while the sleigh is on the screen, one drops out of the sack every 1.4 to 2.2 s
 *   (up to four a pass, two on a Toon 1) and falls. It bounces on the top of the texts, buttons and pictures it
 *   lands on (the list of the bouncing balls, anim_fun.inc), each time lower, with a push to the
 *   side; when it hardly bounces any more it slides off the edge and falls on. After 12 s it no
 *   longer bounces, so none stays behind.
 * - Part of the effect "Kerst" (ANIM_EFFECT_CHRISTMAS). On a Toon 2 Santa flies over the
 *   decorations and the snow, the first time after 8 s, then a pass every 20 s. On a Toon 1 Kerst
 *   is the snow of Sneeuw and Santa taking turns (XMAS_LIGHT, anim_overlay.c; user, 24 Dec): it
 *   snows (6 s at the start, then 10 to 15 s), the snow stops and what still falls falls out (at
 *   most 20 s), the piles stay as they are, Santa flies by on an empty sky, and when he has gone it
 *   snows again. Never both moving at once: the Toon 1 draws one or the other.
 *
 * Designs are in half pixels of an 800 px screen (XP() in anim_xmas.inc scales them). */

#define SA_W        640                /* the whole team, design half pixels */
#define SA_H        172
#define SA_PASS_MS  8000u
#define SA_FRAME_MS 170u
#define SA_GIFTS    5
#define SA_BOXES    4
#define SA_DEER     4
#define SA_SLEIGH_W 232                /* the sleigh picture: x 0..232, the whole height */
#define SA_DEER_X   38                 /* a reindeer picture: the reindeer drawn at x 38 ... */
#define SA_DEER_Y   16                 /* ... from y 16 of the team ... */
#define SA_DEER_PW  136                /* ... 136 x 122 */
#define SA_DEER_PH  122
#define SA_WAVE_MS  1400               /* the up and down wave along the team */
#define SA_XMAS_EVERY_MS 20000u        /* Kerst on a Toon 2: a pass every 20 s (start to start) */
#define SA_SWAY_MS  2100               /* the forward and back push */
static const int SA_DX[SA_DEER] = { 250, 345, 440, 535 };    /* where each reindeer is in the team */

static lv_img_dsc_t * s_sa_sleigh_dsc = NULL;
static lv_img_dsc_t * s_sa_deer_dsc[2][2];                   /* [rudolph][legs tucked] */
static lv_img_dsc_t * s_sa_box[SA_BOXES];
static lv_obj_t * s_sa_sleigh = NULL;
static lv_obj_t * s_sa_deer[SA_DEER];
static lv_obj_t * s_sa_rein = NULL, * s_sa_trace = NULL;
/* All of the team in one see-through box: moving the box marks one area to redraw, and the pieces
 * that move inside it then cost no area of their own (LVGL skips an area inside one it has). The
 * pieces moved one by one took up to 16 of LVGL's 32 areas per frame; with the snow on top, frames
 * ran past 32 and LVGL redrew the whole screen (Kerst on a Toon 1). */
static lv_obj_t * s_sa_team = NULL;
#define SA_M GLU(12)                   /* the box reaches this far above and below the team: the waves (9, sleigh 6) */
static lv_point_t s_sa_rein_pts[SA_DEER + 1], s_sa_trace_pts[2];
static lv_obj_t * s_sa_glow = NULL;                          /* Rudolph's nose */
static lv_obj_t * s_sa_gift[SA_GIFTS];
static int s_sa_gift_on[SA_GIFTS];
static float s_sa_gift_x[SA_GIFTS], s_sa_gift_y[SA_GIFTS], s_sa_gift_vx[SA_GIFTS], s_sa_gift_vy[SA_GIFTS];
static int s_sa_gift_w[SA_GIFTS], s_sa_gift_h[SA_GIFTS];
static uint32_t s_sa_gift_t0[SA_GIFTS];
#define SA_GIFT_BOUNCE_MS 12000u
static int s_sa_on = 0, s_sa_flying = 0;
static int s_sa_hold = 0;                                     /* a Toon 1: the snow stops for Santa */
static uint32_t s_sa_hold_t0 = 0;
#define SA_HOLD_MAX_MS 20000u                                 /* waiting for the snow to fall out, at most (the slowest dots take ~17 s) */
static void sn_pause(int on);                                 /* anim_snow.inc (included after this file) */
static int sn_dots_falling(void);
static uint32_t s_sa_parked = 0;                              /* flakes out of the screen while it does */
static int s_sa_deer_shown[SA_DEER];
static uint32_t s_sa_t0 = 0, s_sa_next = 0, s_sa_next_drop = 0;
static int s_sa_y0 = 0, s_sa_w = 0, s_sa_h = 0, s_sa_drops = 0, s_sa_x = 0;
static int s_sa_stat_passes = 0, s_sa_stat_gifts = 0, s_sa_stat_bounces = 0;

/* ---- drawing: design half pixels of the team, less the picture's own origin, to 1/16 pixel ---- */
static int s_sa_ox = 0, s_sa_oy = 0;
#define SA_AX(v) XP((v) - s_sa_ox)
#define SA_AY(v) XP((v) - s_sa_oy)
#define SA_PX(v) (XP(v) / 16)          /* a design length in whole pixels */

static int sa_isqrt(int v) {
    if (v <= 0) return 0;
    int x = v, y = (x + 1) / 2;
    while (y < x) { x = y; y = (x + v / x) / 2; }
    return x;
}

static void sa_disc(xcv_t * c, int cx, int cy, int r, uint32_t col) { xcv_disc(c, SA_AX(cx), SA_AY(cy), XP(r), col); }
static void sa_rect(xcv_t * c, int ax, int ay, int bx, int by, uint32_t col) { xcv_rect(c, SA_AX(ax), SA_AY(ay), SA_AX(bx), SA_AY(by), col); }
static void sa_tri(xcv_t * c, int ax, int ay, int bx, int by, int cx, int cy, uint32_t col) {
    xcv_tri(c, SA_AX(ax), SA_AY(ay), SA_AX(bx), SA_AY(by), SA_AX(cx), SA_AY(cy), col);
}

/* A thick line with round ends, w wide. */
static void sa_line(xcv_t * c, int x0, int y0, int x1, int y1, int w, uint32_t col) {
    int X0 = SA_AX(x0), Y0 = SA_AY(y0), X1 = SA_AX(x1), Y1 = SA_AY(y1), hw = XP(w) / 2;
    int dx = X1 - X0, dy = Y1 - Y0, L = sa_isqrt(dx * dx + dy * dy);
    if (L > 0) {
        int nx = -dy * hw / L, ny = dx * hw / L;
        xcv_tri(c, X0 + nx, Y0 + ny, X1 + nx, Y1 + ny, X1 - nx, Y1 - ny, col);
        xcv_tri(c, X0 + nx, Y0 + ny, X1 - nx, Y1 - ny, X0 - nx, Y0 - ny, col);
    }
    xcv_disc(c, X0, Y0, hw, col);
    xcv_disc(c, X1, Y1, hw, col);
}

#define SA_RED     0xd8262e
#define SA_RED_DK  0x9e1520
#define SA_GOLD    0xf0c040
#define SA_WHITE   0xf6f6f6
#define SA_SKIN    0xf6c9a4
#define SA_DEER_C  0xa0673a
#define SA_DEER_FAR 0x7e4f2a
#define SA_MUZZLE  0xd9b38c
#define SA_ANTLER  0x5e3b1e

/* A reindeer's legs at x = dx; tuck = under the body (else stretched); far = the pair behind the body. */
static void sa_legs(xcv_t * c, int dx, int tuck, int far) {
    uint32_t col = far ? SA_DEER_FAR : SA_DEER_C;
    int o = far ? 7 : 0;
    if (!tuck) {
        sa_line(c, dx + 2 + o, 102, dx - 14 + o, 116, 8, col);  sa_line(c, dx - 14 + o, 116, dx - 30 + o, 122, 5, col);
        sa_disc(c, dx - 31 + o, 122, 4, SA_ANTLER);
        sa_line(c, dx + 46 + o, 102, dx + 60 + o, 114, 7, col); sa_line(c, dx + 60 + o, 114, dx + 77 + o, 111, 5, col);
        sa_disc(c, dx + 78 + o, 111, 4, SA_ANTLER);
    } else {
        sa_line(c, dx + 2 + o, 102, dx + 12 + o, 117, 8, col);  sa_line(c, dx + 12 + o, 117, dx + 2 + o, 128, 5, col);
        sa_disc(c, dx + 1 + o, 129, 4, SA_ANTLER);
        sa_line(c, dx + 46 + o, 102, dx + 38 + o, 117, 7, col); sa_line(c, dx + 38 + o, 117, dx + 48 + o, 128, 5, col);
        sa_disc(c, dx + 49 + o, 129, 4, SA_ANTLER);
    }
}

static void sa_deer(xcv_t * c, int dx, int tuck, int rudolph) {
    sa_legs(c, dx, !tuck, 1);                                 /* the far legs move the other way */
    sa_disc(c, dx - 15, 86, 6, 0xf0e6d8);                     /* tail */
    sa_disc(c, dx + 4, 92, 15, SA_DEER_C);                    /* body */
    sa_disc(c, dx + 44, 90, 16, SA_DEER_C);
    sa_rect(c, dx + 4, 77, dx + 44, 106, SA_DEER_C);
    sa_rect(c, dx + 10, 100, dx + 40, 106, SA_MUZZLE);        /* belly */
    sa_line(c, dx + 50, 86, dx + 64, 62, 16, SA_DEER_C);      /* neck */
    sa_tri(c, dx + 62, 52, dx + 56, 42, dx + 52, 55, SA_DEER_C);   /* ear */
    sa_line(c, dx + 66, 50, dx + 60, 28, 4, SA_ANTLER);       /* antlers */
    sa_line(c, dx + 62, 37, dx + 51, 31, 3, SA_ANTLER);
    sa_line(c, dx + 61, 31, dx + 66, 21, 3, SA_ANTLER);
    sa_line(c, dx + 71, 50, dx + 78, 29, 4, SA_ANTLER);
    sa_line(c, dx + 75, 38, dx + 86, 32, 3, SA_ANTLER);
    sa_disc(c, dx + 68, 58, 11, SA_DEER_C);                   /* head */
    sa_line(c, dx + 70, 61, dx + 83, 67, 12, SA_DEER_C);      /* snout */
    sa_disc(c, dx + 85, 67, 6, SA_MUZZLE);
    if (rudolph) sa_disc(c, dx + 90, 66, 5, 0xff2a2a);
    else         sa_disc(c, dx + 90, 66, 3, 0x2a1a10);
    sa_disc(c, dx + 72, 54, 2, 0x1a1a1a);                     /* eye */
    sa_line(c, dx + 40, 77, dx + 43, 106, 6, SA_RED);         /* harness with a bell */
    sa_disc(c, dx + 43, 99, 4, SA_GOLD);
    sa_line(c, dx + 52, 78, dx + 60, 84, 5, SA_RED);          /* collar */
    sa_legs(c, dx, tuck, 0);
}

/* A picture w x h design units whose top left is (ox, oy) of the team. */
static int sa_canvas(xcv_t * c, int ox, int oy, int w, int h) {
    s_sa_ox = ox; s_sa_oy = oy;
    return xcv_new(c, XP(w) / 16 + 2, XP(h) / 16 + 2);
}

static lv_img_dsc_t * sa_draw_deer(int tuck, int rudolph) {
    xcv_t c;
    if (!sa_canvas(&c, 0, SA_DEER_Y, SA_DEER_PW, SA_DEER_PH)) return NULL;
    sa_deer(&c, SA_DEER_X, tuck, rudolph);
    return xcv_finish(&c);
}

static lv_img_dsc_t * sa_draw_sleigh(void) {
    xcv_t c;
    if (!sa_canvas(&c, 0, 0, SA_SLEIGH_W, SA_H)) return NULL;
    /* the sack with presents, behind Santa */
    sa_rect(&c, 28, 34, 50, 56, 0x2e9e4f);  sa_rect(&c, 37, 34, 41, 56, SA_GOLD);
    sa_rect(&c, 56, 28, 76, 50, 0x3f7fe0);  sa_rect(&c, 64, 28, 68, 50, SA_GOLD);
    sa_disc(&c, 54, 80, 34, 0x8a5a2e);
    sa_rect(&c, 40, 46, 66, 52, SA_GOLD);
    /* Santa */
    sa_disc(&c, 122, 92, 30, SA_RED);                         /* coat */
    sa_rect(&c, 96, 98, 150, 106, 0x222222);                  /* belt */
    sa_rect(&c, 118, 97, 128, 107, SA_GOLD);                  /* buckle */
    sa_disc(&c, 132, 46, 15, SA_SKIN);                        /* head */
    sa_disc(&c, 136, 62, 15, SA_WHITE);                       /* beard */
    sa_tri(&c, 122, 60, 150, 60, 138, 88, SA_WHITE);
    sa_disc(&c, 141, 55, 6, SA_WHITE);                        /* moustache */
    sa_disc(&c, 146, 48, 4, 0xe8968a);                        /* nose */
    sa_disc(&c, 139, 42, 2, 0x222222);                        /* eye */
    sa_tri(&c, 116, 36, 152, 34, 102, 8, SA_RED);             /* hat */
    sa_rect(&c, 113, 30, 153, 40, SA_WHITE);
    sa_disc(&c, 102, 10, 7, SA_WHITE);
    sa_line(&c, 128, 80, 168, 86, 14, SA_RED);                /* arm with the reins */
    sa_disc(&c, 172, 86, 8, 0x2a2a2a);
    /* the sleigh, over Santa's legs */
    sa_disc(&c, 26, 106, 22, SA_RED);
    sa_rect(&c, 12, 96, 182, 138, SA_RED);
    sa_tri(&c, 172, 138, 206, 92, 172, 96, SA_RED);
    sa_disc(&c, 204, 92, 8, SA_RED);
    sa_rect(&c, 12, 132, 182, 138, SA_RED_DK);
    sa_rect(&c, 10, 95, 186, 102, SA_GOLD);
    sa_rect(&c, 16, 126, 178, 131, SA_GOLD);
    sa_disc(&c, 62, 114, 6, SA_GOLD);
    sa_disc(&c, 112, 114, 6, SA_GOLD);
    sa_disc(&c, 160, 114, 6, SA_GOLD);
    sa_line(&c, 42, 138, 42, 152, 5, SA_GOLD);                /* runners */
    sa_line(&c, 150, 138, 150, 152, 5, SA_GOLD);
    sa_line(&c, 12, 152, 198, 152, 6, SA_GOLD);
    sa_line(&c, 198, 152, 214, 138, 6, SA_GOLD);
    sa_disc(&c, 216, 134, 5, SA_GOLD);
    return xcv_finish(&c);
}

/* A present, 40 x 42 design units: a box with a ribbon both ways and a bow on top. */
static lv_img_dsc_t * sa_draw_box(uint32_t box, uint32_t ribbon) {
    xcv_t c;
    if (!sa_canvas(&c, 0, 0, 40, 42)) return NULL;
    sa_rect(&c, 3, 13, 37, 41, box);
    sa_rect(&c, 3, 13, 37, 17, ((box & 0xfefefe) >> 1) + 0x404040);   /* a lighter lid edge */
    sa_rect(&c, 17, 13, 23, 41, ribbon);
    sa_rect(&c, 3, 24, 37, 30, ribbon);
    sa_disc(&c, 13, 9, 6, ribbon);
    sa_disc(&c, 27, 9, 6, ribbon);
    sa_disc(&c, 20, 12, 3, ribbon);
    return xcv_finish(&c);
}

static lv_obj_t * sa_img_obj(lv_obj_t * parent) {
    lv_obj_t * o = lv_img_create(parent);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
    if (parent == s_overlay) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);   /* the team's pieces: the box hides them */
    return o;
}

static lv_obj_t * sa_line_obj(lv_obj_t * parent) {
    lv_obj_t * o = lv_line_create(parent);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_line_width(o, SA_PX(3) > 1 ? SA_PX(3) : 2, 0);
    lv_obj_set_style_line_color(o, lv_color_hex(0x6b4422), 0);
    lv_obj_set_style_line_rounded(o, true, 0);
    return o;
}

static void sa_team_show(int on) {
    if (!s_sa_team) return;
    if (on) lv_obj_clear_flag(s_sa_team, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(s_sa_team, LV_OBJ_FLAG_HIDDEN);
}

/* LVGL areas Santa marks per frame now (anim_snow.inc leaves them free): the box's old and new
 * place while flying, and two per falling present. */
static int sa_dirty_areas(void) {
    if (!s_sa_on) return 0;
    int n = s_sa_flying ? 2 : 0;
    for (int i = 0; i < SA_GIFTS; i++) n += s_sa_gift_on[i] ? 2 : 0;
    return n;
}

static void sa_hide_all(void) {
    sa_team_show(0);
    for (int i = 0; i < SA_GIFTS; i++) { s_sa_gift_on[i] = 0; if (s_sa_gift[i]) lv_obj_add_flag(s_sa_gift[i], LV_OBJ_FLAG_HIDDEN); }
}

static void santa_stop(void) {
    s_sa_on = 0;
    s_sa_flying = 0;
    s_sa_hold = 0;
    s_sa_parked = 0;
    sa_hide_all();
    /* no picture may point at a frame that is freed */
    if (s_sa_sleigh) lv_img_set_src(s_sa_sleigh, &icon_anim_snowflake);
    for (int i = 0; i < SA_DEER; i++) if (s_sa_deer[i]) lv_img_set_src(s_sa_deer[i], &icon_anim_snowflake);
    for (int i = 0; i < SA_GIFTS; i++) if (s_sa_gift[i]) lv_img_set_src(s_sa_gift[i], &icon_anim_snowflake);
    xm_img_free(&s_sa_sleigh_dsc);
    for (int r = 0; r < 2; r++) for (int t = 0; t < 2; t++) xm_img_free(&s_sa_deer_dsc[r][t]);
    for (int f = 0; f < SA_BOXES; f++) xm_img_free(&s_sa_box[f]);
}

static void santa_start(void) {
    if (s_sa_on) santa_stop();
    s_sa_sleigh_dsc = sa_draw_sleigh();
    int ok = s_sa_sleigh_dsc != NULL;
    for (int r = 0; r < 2; r++) for (int t = 0; t < 2; t++) ok = (s_sa_deer_dsc[r][t] = sa_draw_deer(t, r)) != NULL && ok;
    if (!ok) { santa_stop(); return; }                       /* no memory: no Santa, the rest plays */
    static const uint32_t BOX[SA_BOXES][2] = {
        { 0x2e9e4f, 0xd8262e }, { 0xd8262e, SA_GOLD }, { 0x3f7fe0, 0xf4f4f4 }, { 0x8e44c8, SA_GOLD } };
    for (int i = 0; i < SA_BOXES; i++) s_sa_box[i] = sa_draw_box(BOX[i][0], BOX[i][1]);
    /* made once, in this order: the reins under the sleigh and the reindeer, the presents on top */
    if (!s_sa_team) {
        s_sa_team = lv_obj_create(s_overlay);
        lv_obj_remove_style_all(s_sa_team);
        lv_obj_clear_flag(s_sa_team, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(s_sa_team, LV_OBJ_FLAG_HIDDEN);
        s_sa_rein = sa_line_obj(s_sa_team);
        s_sa_trace = sa_line_obj(s_sa_team);
        s_sa_sleigh = sa_img_obj(s_sa_team);
        for (int i = 0; i < SA_DEER; i++) s_sa_deer[i] = sa_img_obj(s_sa_team);
        s_sa_glow = lv_obj_create(s_sa_team);
        lv_obj_remove_style_all(s_sa_glow);
        lv_obj_clear_flag(s_sa_glow, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_style_radius(s_sa_glow, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(s_sa_glow, lv_color_hex(0xff3030), 0);
        for (int i = 0; i < SA_GIFTS; i++) s_sa_gift[i] = sa_img_obj(s_overlay);
    }
    lv_obj_set_size(s_sa_glow, SA_PX(18), SA_PX(18));
    lv_img_set_src(s_sa_sleigh, s_sa_sleigh_dsc);
    for (int i = 0; i < SA_DEER; i++) s_sa_deer_shown[i] = -1;
    s_sa_w = SA_PX(SA_W);
    s_sa_h = SA_PX(SA_H);
    lv_obj_set_size(s_sa_team, s_sa_w + GLU(20), s_sa_h + 2 * SA_M);
    sa_hide_all();
    s_sa_on = 1;
    s_sa_flying = 0;
    s_sa_hold = 0;
    s_sa_parked = 0;
    s_sa_next = XMAS_LIGHT ? 6000u : 8000u;   /* the tick counter starts again at 0 right after this */
    s_sa_stat_passes = 0;
    s_sa_stat_gifts = 0;
    s_sa_stat_bounces = 0;
}

static void sa_pass_begin(uint32_t ms) {
    s_sa_flying = 1;
    s_sa_t0 = ms;
    int top = DISP_VER / 14 + GLU(50), span = DISP_VER * 2 / 5;   /* + the climb (40) and the waves (14 + 6): never above the top */
    s_sa_y0 = top + (int)((uint32_t)rand() % (uint32_t)(span > 1 ? span : 1));
    s_sa_next_drop = ms + SA_PASS_MS / 8;
    s_sa_drops = 0;
    sa_team_show(1);
    s_sa_stat_passes++;
}

static void sa_drop_gift(int sx, int sy) {
    for (int i = 0; i < SA_GIFTS; i++)
        if (!s_sa_gift_on[i]) {
            lv_img_dsc_t * d = s_sa_box[rand() % SA_BOXES];
            if (!d) return;
            s_sa_gift_on[i] = 1;
            s_sa_gift_x[i] = (float)(sx + SA_PX(34));
            s_sa_gift_y[i] = (float)(sy + SA_PX(60));
            s_sa_gift_vx[i] = 0.8f;                          /* a little of the sleigh's speed */
            s_sa_gift_vy[i] = 0.3f;
            s_sa_gift_w[i] = (int)d->header.w;
            s_sa_gift_h[i] = (int)d->header.h;
            s_sa_gift_t0[i] = xm_ms();
            lv_img_set_src(s_sa_gift[i], d);
            lv_obj_set_pos(s_sa_gift[i], (lv_coord_t)s_sa_gift_x[i], (lv_coord_t)s_sa_gift_y[i]);
            lv_obj_clear_flag(s_sa_gift[i], LV_OBJ_FLAG_HIDDEN);
            s_sa_stat_gifts++;
            return;
        }
}

/* One frame of the team at time t of the pass. */
static void sa_team_place(uint32_t t) {
    int x = -s_sa_w + (DISP_HOR + s_sa_w + GLU(10)) * (int)t / (int)SA_PASS_MS;   /* < 2^31: ~1500 * 8000 */
    int y = s_sa_y0 - GLU(40) * (int)t / (int)SA_PASS_MS
          + (int)((float)GLU(14) * sinf((float)t * (float)(2.0 * M_PI) / 2600.0f));
    s_sa_x = x;
    float wave = (float)t * (float)(2.0 * M_PI) / (float)SA_WAVE_MS;
    float sway = (float)t * (float)(2.0 * M_PI) / (float)SA_SWAY_MS;
    int ox[SA_DEER + 1], oy[SA_DEER + 1];                    /* [0] the sleigh, [1..4] the reindeer */
    for (int k = 0; k <= SA_DEER; k++) {
        float ph = (float)(SA_DEER - k) * 0.9f;              /* Rudolph leads, the sleigh comes last */
        oy[k] = (int)((float)(k ? GLU(9) : GLU(6)) * sinf(wave - ph));
        ox[k] = k ? (int)((float)GLU(5) * sinf(sway - (float)k * 1.4f)) : 0;
    }
    lv_obj_set_pos(s_sa_team, x, y - SA_M);                  /* first the box, then the pieces inside it */
    lv_obj_set_pos(s_sa_sleigh, 0, SA_M + oy[0]);
    for (int d = 0; d < SA_DEER; d++) {
        int f = (int)(((t / SA_FRAME_MS) + (uint32_t)d) & 1u);
        int rud = d == SA_DEER - 1;
        if (f != s_sa_deer_shown[d]) { lv_img_set_src(s_sa_deer[d], s_sa_deer_dsc[rud][f]); s_sa_deer_shown[d] = f; }
        lv_obj_set_pos(s_sa_deer[d], SA_PX(SA_DX[d] - SA_DEER_X) + ox[d + 1], SA_M + SA_PX(SA_DEER_Y) + oy[d + 1]);
    }
    /* the reins from Santa's hand along the harnesses, and the traces from the sleigh to the first
     * reindeer; the lines sit at the top of the box, SA_M above the team, so no point is above them */
    int m = SA_M;
    s_sa_rein_pts[0].x = (lv_coord_t)SA_PX(172);
    s_sa_rein_pts[0].y = (lv_coord_t)(SA_PX(86) + oy[0] + m);
    for (int d = 0; d < SA_DEER; d++) {
        s_sa_rein_pts[d + 1].x = (lv_coord_t)(SA_PX(SA_DX[d] + 46) + ox[d + 1]);
        s_sa_rein_pts[d + 1].y = (lv_coord_t)(SA_PX(84) + oy[d + 1] + m);
    }
    s_sa_trace_pts[0].x = (lv_coord_t)SA_PX(204);
    s_sa_trace_pts[0].y = (lv_coord_t)(SA_PX(104) + oy[0] + m);
    s_sa_trace_pts[1].x = (lv_coord_t)(SA_PX(SA_DX[0] + 8) + ox[1]);
    s_sa_trace_pts[1].y = (lv_coord_t)(SA_PX(92) + oy[1] + m);
    lv_obj_set_pos(s_sa_rein, 0, 0);
    lv_obj_set_pos(s_sa_trace, 0, 0);
    lv_line_set_points(s_sa_rein, s_sa_rein_pts, SA_DEER + 1);
    lv_line_set_points(s_sa_trace, s_sa_trace_pts, 2);
    /* Rudolph's nose glows */
    int gs = lv_obj_get_width(s_sa_glow);
    lv_obj_set_pos(s_sa_glow, SA_PX(SA_DX[SA_DEER - 1] + 90) + ox[SA_DEER] - gs / 2, SA_M + SA_PX(66) + oy[SA_DEER] - gs / 2);
    int pulse = (int)((t / 60u) % 20u);
    lv_obj_set_style_bg_opa(s_sa_glow, (lv_opa_t)(40 + (pulse < 10 ? pulse : 20 - pulse) * 9), 0);
    /* presents out of the sack while the sleigh is on the screen, up to four a pass */
    uint32_t ms = s_sa_t0 + t;
#ifdef TOON1
    const int max_drops = 2;                                 /* a Toon 1: two a pass (each falling one is drawn) */
#else
    const int max_drops = 4;
#endif
    if (s_sa_drops < max_drops && ms >= s_sa_next_drop && x > 0 && x + SA_PX(80) < DISP_HOR) {
        sa_drop_gift(x, y + oy[0]);
        s_sa_drops++;
        s_sa_next_drop = ms + 1400u + (uint32_t)rand() % 800u;
    }
}

/* A Toon 1 while the snow stops for Santa: a flake that falls out of the screen stays out (the
 * snow step asks this instead of starting it again at the top). 1 = parked. */
static int sa_snow_park(int i) {
    if (!XMAS_LIGHT || !s_sa_on || !s_sa_hold || i < 0 || i >= 32) return 0;
    s_particles[i].active = 0;
    if (s_particles[i].cont) lv_obj_add_flag(s_particles[i].cont, LV_OBJ_FLAG_HIDDEN);
    s_sa_parked |= 1u << i;
    return 1;
}

static void santa_step(void) {
    if (!s_sa_on) return;
    uint32_t ms = xm_ms();
    if (XMAS_LIGHT) {                                        /* the snow stops first; Santa on an empty sky */
        if (!s_sa_flying && !s_sa_hold && ms >= s_sa_next) { s_sa_hold = 1; s_sa_hold_t0 = ms; sn_pause(1); }
        if (s_sa_hold && !s_sa_flying) {
            int flakes = sn_dots_falling();
            for (int i = 0; i < MAX_PARTICLES; i++) flakes += s_particles[i].active;
            if (!flakes || ms - s_sa_hold_t0 >= SA_HOLD_MAX_MS) sa_pass_begin(ms);
        }
    } else if (!s_sa_flying && ms >= s_sa_next) sa_pass_begin(ms);
    if (s_sa_flying) {
        uint32_t t = ms - s_sa_t0;
        if (t >= SA_PASS_MS) {
            s_sa_flying = 0;
            sa_team_show(0);
            if (XMAS_LIGHT) {                                /* Santa has gone: it snows again, from the top */
                s_sa_hold = 0;
                sn_pause(0);
                for (int i = 0; i < MAX_PARTICLES && i < 32; i++)
                    if (s_sa_parked & (1u << i)) {               /* spread out above the screen, as the dots */
                        spawn_snow(&s_particles[i], 0);
                        s_particles[i].y = -frand(20, (float)DISP_VER);
                    }
                s_sa_parked = 0;
                s_sa_next = ms + 10000u + (uint32_t)rand() % 5000u;
            } else {
                s_sa_next = s_sa_t0 + SA_XMAS_EVERY_MS;
            }
        } else {
            sa_team_place(t);
        }
    }
    /* presents: fall faster and faster and bounce on what they land on. The decorations read the
     * texts, buttons and pictures once a second (xmas_step); without them (a Toon 1) it is done here
     * while a present falls. */
    int any = 0;
    for (int i = 0; i < SA_GIFTS; i++) any |= s_sa_gift_on[i];
    if (any && XMAS_LIGHT &&
        (lv_scr_act() != s_rect_scr || s_tick_counter % (1000 / TICK_MS) == 2)) balls_refresh_rects();
    for (int i = 0; i < SA_GIFTS; i++) {
        if (!s_sa_gift_on[i]) continue;
        float oy = s_sa_gift_y[i];
        s_sa_gift_vy[i] += 0.22f * TSCALE;
        if (s_sa_gift_vy[i] > 7.0f) s_sa_gift_vy[i] = 7.0f;
        s_sa_gift_y[i] += s_sa_gift_vy[i] * TSCALE;
        s_sa_gift_x[i] += s_sa_gift_vx[i] * TSCALE;
        if (s_sa_gift_y[i] > (float)DISP_VER || s_sa_gift_x[i] > (float)DISP_HOR || s_sa_gift_x[i] < -(float)s_sa_gift_w[i]) {
            s_sa_gift_on[i] = 0; lv_obj_add_flag(s_sa_gift[i], LV_OBJ_FLAG_HIDDEN); continue;
        }
        if (s_sa_gift_vy[i] > 0 && ms - s_sa_gift_t0[i] < SA_GIFT_BOUNCE_MS) {
            float h = (float)s_sa_gift_h[i], cx = s_sa_gift_x[i] + (float)s_sa_gift_w[i] * 0.5f;
            for (int k = 0; k < s_nrects; k++) {
                const lv_area_t * a = &s_rects[k];
                if (cx < (float)a->x1 || cx > (float)a->x2) continue;          /* not over this one */
                float top = (float)a->y1;
                if (oy + h > top + 1.0f || s_sa_gift_y[i] + h < top) continue;  /* not crossing its top now */
                s_sa_gift_y[i] = top - h;
                s_sa_gift_vy[i] = -s_sa_gift_vy[i] * 0.45f;
                if (s_sa_gift_vy[i] > -1.2f) s_sa_gift_vy[i] = 0;               /* hardly: it rests, and slides */
                else s_sa_stat_bounces++;
                if (fabsf(s_sa_gift_vx[i]) < 1.0f)                             /* a push to one side */
                    s_sa_gift_vx[i] = (rand() & 1 ? 1.0f : -1.0f) * frand(1.2f, 2.2f);
                break;
            }
        }
        lv_obj_set_pos(s_sa_gift[i], (lv_coord_t)s_sa_gift_x[i], (lv_coord_t)s_sa_gift_y[i]);
    }
}

/* For tests: passes started, presents dropped, whether the team is on screen now, and its box. */
int anim_overlay_santa_bounces(void) { return s_sa_on ? s_sa_stat_bounces : 0; }
void anim_overlay_santa_stats(int * passes, int * gifts, int * flying, int box[4]) {
    if (passes) *passes = s_sa_on ? s_sa_stat_passes : 0;
    if (gifts) *gifts = s_sa_on ? s_sa_stat_gifts : 0;
    if (flying) *flying = s_sa_on && s_sa_flying;
    if (box) {
        box[0] = box[1] = box[2] = box[3] = 0;
        if (s_sa_on && s_sa_flying && s_sa_sleigh) {
            box[0] = s_sa_x; box[1] = lv_obj_get_y(s_sa_team) + SA_M;
            box[2] = box[0] + s_sa_w; box[3] = box[1] + s_sa_h;
        }
    }
}
