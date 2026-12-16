/* anim_fw.inc - fireworks, included by anim_overlay.c after anim_xmas.inc.
 *
 * A rocket climbs on a slant with a short tail, then bursts as a ring, a heart, a star or a
 * falling rain of sparks. The shapes are loose: every spark has its own angle and reach. Each
 * burst has two colours, and no colour of the burst before it comes back.
 *
 * A spark is a small plain square (no rounded corners, no fading). It shrinks in three steps
 * (big, small, smaller), then hangs and glitters (white, own colour or gone) before it is over.
 *
 * Cost: everything moves in "frames" of 100 ms (10 per second), not every tick. The sparks are not
 * objects: one see-through object over the screen draws them all, and only the places that
 * changed are marked dirty. That matters: LVGL keeps 32 dirty areas and past that it redraws the
 * WHOLE screen, which is what 24 moving objects (two areas each, three with a size or colour
 * change) used to do. A burst marks at most 6 areas, or 4 when more sparks changed, and all
 * bursts together stay under 24. Whole numbers only while it runs: a Toon 1 has no floating
 * point unit. The few tables are made once at the start. */

#define FW_FRAME_MS   100
#define FW_RISE       9                 /* frames the rocket climbs */
#define FW_SP         22                /* sparks in a burst, at most */
#define FW_TAIL       4                 /* the rocket head and 3 tail dots */
#define FW_OBJ        (FW_SP + FW_TAIL)
#define FW_SLOTS      4                 /* bursts at the same time, at most */
#define FW_DEFAULT_MAX 4                /* in the air at once, both Toons */
#define FW_LIFE_N     17                /* frames a ring, heart or star burns */
#define FW_LIFE_RAIN  24

enum { FWK_CIRCLE = 0, FWK_HEART, FWK_STAR, FWK_RAIN, FWK_KINDS };

typedef struct {
    int active, kind, n, lastf;
    uint32_t t0;
    int bx, by, rx, R;                  /* burst centre, rocket start x, reach in pixels */
    lv_color_t col[2];                  /* the two colours of the burst */
    int16_t dx[FW_SP], dy[FW_SP];       /* Q8: where each spark ends up, as a share of the reach */
    uint8_t sc[FW_SP];                  /* which of the two colours */
    uint8_t keep[FW_SP];                /* hanging: what the spark glitters as now (0, 1 own colour; 2 white; 3 gone) */
    int16_t cx[FW_OBJ], cy[FW_OBJ];     /* what is on screen now: top left */
    uint8_t csz[FW_OBJ], ccol[FW_OBJ];  /* size, colour (0,1 = burst colours, 2 = white, 3 = hidden, 4 = rocket) */
    lv_area_t dirty[2 * FW_OBJ];
    int ndirty;
} fwb_t;

static fwb_t s_fwb[FW_SLOTS];
static lv_obj_t * s_fw_cv = NULL;       /* the one object that draws every spark */
static int s_frame_areas = 0;           /* dirty areas marked in this frame (fireworks, snow); reset per timer call */
static int s_fw_on = 0, s_fw_tables = 0;
static int s_fw_max = FW_SLOTS;         /* set at the start */
static int s_fw_full = 0;               /* tests: launch as soon as a place is free */
static uint32_t s_fw_next = 0, s_fw_seed = 7;
static int s_fw_volley = 0;             /* rockets still to go up in this volley */
static uint32_t s_fw_last[2] = { 0, 0 };
static int s_fw_lastkind = -1;
static int16_t s_fw_sin[256];           /* Q8 */
static int16_t s_fw_heart[20][2];       /* Q8, unit heart */
/* Made once with a calculator, so no maths library is needed on the Toon 1. */
static const uint16_t s_fw_ease[FW_LIFE_RAIN + 1] = {          /* Q8: 1 - e^(-0.32 f) */
    0, 70, 121, 158, 185, 204, 218, 229, 236, 242, 246, 248, 250, 252, 253, 254, 254, 255, 255, 255, 256, 256, 256, 256, 256 };
static const uint16_t s_fw_grav[FW_LIFE_RAIN + 1] = {          /* rain: pixels fallen, on an 800 px screen: 95 (f/10 - 0.5)^2 */
    0, 0, 0, 0, 0, 0, 1, 4, 9, 15, 24, 34, 47, 61, 77, 95, 115, 137, 161, 186, 214, 243, 275, 308, 343 };
static const uint16_t s_fw_climb[FW_RISE + 1] = { 0, 44, 77, 106, 134, 160, 185, 209, 233, 256 };   /* Q8: (f/9)^0.8, quick at first */

static const uint32_t FW_COL[9] = {
    0xff503c, 0xffd23c, 0x50aaff, 0xffffff, 0x78ff78, 0xff5ac8, 0xffa028, 0x50dcff, 0xbe78ff
};

static uint32_t fw_rand(void) {
    s_fw_seed = s_fw_seed * 1664525u + 1013904223u;
    return s_fw_seed >> 8;
}

static void fw_tables(void) {
    if (s_fw_tables) return;
    s_fw_tables = 1;
    for (int i = 0; i < 256; i++) s_fw_sin[i] = (int16_t)GL_RND(256.0f * sinf(2.0f * (float)M_PI * (float)i / 256.0f));
    for (int i = 0; i < 20; i++) {
        float t = 2.0f * (float)M_PI * (float)i / 20.0f;
        float x = 16.0f * sinf(t) * sinf(t) * sinf(t);
        float y = -(13.0f * cosf(t) - 5.0f * cosf(2 * t) - 2.0f * cosf(3 * t) - cosf(4 * t));
        s_fw_heart[i][0] = (int16_t)GL_RND(x / 16.0f * 256.0f);
        s_fw_heart[i][1] = (int16_t)GL_RND(y / 16.0f * 256.0f);
    }
}

#define FW_COS(a) s_fw_sin[((a) + 64) & 255]
#define FW_SIN(a) s_fw_sin[(a) & 255]

static void fw_dirty_add(fwb_t * b, int x, int y, int sz) {
    lv_area_t * a = &b->dirty[b->ndirty++];
    a->x1 = (lv_coord_t)x; a->y1 = (lv_coord_t)y;
    a->x2 = (lv_coord_t)(x + sz - 1); a->y2 = (lv_coord_t)(y + sz - 1);
}

/* Spark i: middle (x, y), size s, colour index c. Only a difference marks anything dirty. */
static void fw_put(fwb_t * b, int i, int x, int y, int s, int c) {
    int nx = x - s / 2, ny = y - s / 2;
    if (c != 3 && (x < 0 || y < 0 || x >= DISP_HOR || y >= DISP_VER)) c = 3;
    if (c == 3) {
        if (b->ccol[i] != 3) { fw_dirty_add(b, b->cx[i], b->cy[i], b->csz[i]); b->ccol[i] = 3; }
        return;
    }
    if (b->ccol[i] == c && b->csz[i] == s && b->cx[i] == nx && b->cy[i] == ny) return;
    if (b->ccol[i] != 3) fw_dirty_add(b, b->cx[i], b->cy[i], b->csz[i]);
    fw_dirty_add(b, nx, ny, s);
    b->cx[i] = (int16_t)nx; b->cy[i] = (int16_t)ny; b->csz[i] = (uint8_t)s; b->ccol[i] = (uint8_t)c;
}

static void fw_hide(fwb_t * b) {
    for (int i = 0; i < FW_OBJ; i++)
        if (b->ccol[i] != 3) fw_dirty_add(b, b->cx[i], b->cy[i], b->csz[i]), b->ccol[i] = 3;
}

/* Mark what changed in this burst: the pieces one by one when they are few (at most 6, and the
 * frame stays at 20 areas or less), else a box per quarter around the burst (while the frame
 * stays at 24 or less), else (the tick is full) one box. The margin to LVGL's 32
 * (LV_INV_BUF_SIZE) leaves room for the other bursts and the rest of the screen. */
static void fw_flush(fwb_t * b) {
    int n = b->ndirty;
    if (n == 0) return;
    b->ndirty = 0;
    if (!s_fw_cv) return;
    if (n <= 6 && s_frame_areas + n <= 20) {
        for (int i = 0; i < n; i++) lv_obj_invalidate_area(s_fw_cv, &b->dirty[i]);
        s_frame_areas += n;
        return;
    }
    lv_area_t q[4];
    int has[4] = { 0, 0, 0, 0 };
    int mode4 = s_frame_areas + 4 <= 24;
    for (int i = 0; i < n; i++) {
        lv_area_t * a = &b->dirty[i];
        int k = mode4 ? (((a->x1 + a->x2) / 2 >= b->bx) ? 1 : 0) + (((a->y1 + a->y2) / 2 >= b->by) ? 2 : 0) : 0;
        if (!has[k]) { q[k] = *a; has[k] = 1; continue; }
        if (a->x1 < q[k].x1) q[k].x1 = a->x1;
        if (a->y1 < q[k].y1) q[k].y1 = a->y1;
        if (a->x2 > q[k].x2) q[k].x2 = a->x2;
        if (a->y2 > q[k].y2) q[k].y2 = a->y2;
    }
    for (int k = 0; k < 4; k++) if (has[k]) { lv_obj_invalidate_area(s_fw_cv, &q[k]); s_frame_areas++; }
}

/* The one object: draws every spark that falls in the area being redrawn. */
static void fw_draw_cb(lv_event_t * e) {
    lv_draw_ctx_t * ctx = lv_event_get_draw_ctx(e);
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_opa = LV_OPA_COVER;
    d.border_width = 0;
    d.radius = 0;
    const lv_area_t * clip = ctx->clip_area;
    for (int s = 0; s < FW_SLOTS; s++) {
        fwb_t * b = &s_fwb[s];
        if (!b->active) continue;
        for (int i = 0; i < FW_OBJ; i++) {
            int c = b->ccol[i];
            if (c == 3) continue;
            int sz = b->csz[i];
            if (b->cx[i] > clip->x2 || b->cx[i] + sz - 1 < clip->x1 || b->cy[i] > clip->y2 || b->cy[i] + sz - 1 < clip->y1) continue;
            d.bg_color = c < 2 ? b->col[c] : c == 2 ? lv_color_hex(0xffffff) : lv_color_hex(0xfff0c8);
            lv_area_t a = { b->cx[i], b->cy[i], (lv_coord_t)(b->cx[i] + sz - 1), (lv_coord_t)(b->cy[i] + sz - 1) };
            lv_draw_rect(ctx, &d, &a);
        }
    }
}

static uint32_t fw_pick_colour(uint32_t not1, uint32_t not2, uint32_t not3) {
    for (;;) {
        uint32_t c = FW_COL[fw_rand() % 9u];
        if (c != not1 && c != not2 && c != not3) return c;
    }
}

/* Where each spark ends up: a loose ring, heart, star or rain. */
static void fw_shape(fwb_t * b) {
    int n = 0;
    switch (b->kind) {
    case FWK_CIRCLE:
        n = 18;
        for (int i = 0; i < n; i++) {
            int a = i * 256 / n + (int)(fw_rand() % 21u) - 10;
            int m = 184 + (int)(fw_rand() % 100u);
            b->dx[i] = (int16_t)(FW_COS(a) * m / 256 + (int)(fw_rand() % 41u) - 20);
            b->dy[i] = (int16_t)(FW_SIN(a) * m / 256 + (int)(fw_rand() % 41u) - 20);
        }
        break;
    case FWK_HEART:
        n = 20;
        for (int i = 0; i < n; i++) {
            int m = 190 + (int)(fw_rand() % 90u);
            b->dx[i] = (int16_t)(s_fw_heart[i][0] * m / 256 + (int)(fw_rand() % 41u) - 20);
            b->dy[i] = (int16_t)(s_fw_heart[i][1] * m / 256 + (int)(fw_rand() % 41u) - 20);
        }
        break;
    case FWK_STAR: {
        static const uint16_t RAD[4] = { 80, 140, 200, 256 };
        n = 20;
        for (int i = 0; i < n; i++) {
            int a = -64 + (i / 4) * 51 + (int)(fw_rand() % 9u) - 4;      /* five spokes */
            int r = RAD[i % 4] * (int)(215u + fw_rand() % 60u) / 256;
            b->dx[i] = (int16_t)(FW_COS(a) * r / 256 + (int)(fw_rand() % 31u) - 15);
            b->dy[i] = (int16_t)(FW_SIN(a) * r / 256 + (int)(fw_rand() % 31u) - 15);
        }
        break; }
    default:
        n = 22;
        for (int i = 0; i < n; i++) {
            int a = -64 + (int)(fw_rand() % 99u) - 49;
            int m1 = 100 + (int)(fw_rand() % 156u), m2 = 100 + (int)(fw_rand() % 156u);
            b->dx[i] = (int16_t)(FW_COS(a) * m1 / 256);
            b->dy[i] = (int16_t)(FW_SIN(a) * m2 / 256);
        }
        break;
    }
    for (int i = 0; i < n; i++) b->sc[i] = (uint8_t)(i & 1);
    b->n = n;
}

static int fw_launch(uint32_t ms) {
    int s = -1;
    for (int i = 0; i < s_fw_max && i < FW_SLOTS; i++) if (!s_fwb[i].active) { s = i; break; }
    if (s < 0) return 0;
    fwb_t * b = &s_fwb[s];
    int k;
    do { k = (int)(fw_rand() % (uint32_t)FWK_KINDS); } while (k == s_fw_lastkind);
    s_fw_lastkind = k;
    b->kind = k;
    uint32_t c1 = fw_pick_colour(s_fw_last[0], s_fw_last[1], 0);
    uint32_t c2 = fw_pick_colour(s_fw_last[0], s_fw_last[1], c1);
    s_fw_last[0] = c1; s_fw_last[1] = c2;
    b->col[0] = lv_color_hex(c1); b->col[1] = lv_color_hex(c2);
    b->bx = DISP_HOR * 2 / 10 + (int)(fw_rand() % (uint32_t)(DISP_HOR * 6 / 10));
    b->by = DISP_VER * 2 / 10 + (int)(fw_rand() % (uint32_t)(DISP_VER * 2 / 10));
    int lean = GLU(110) + (int)(fw_rand() % (uint32_t)GLU(90));          /* the rocket climbs on a slant */
    b->rx = b->bx + ((fw_rand() & 1u) ? lean : -lean);
    b->R = GLU(105) + (int)(fw_rand() % (uint32_t)GLU(25));
    fw_shape(b);
    for (int i = 0; i < FW_OBJ; i++) { b->csz[i] = 0; b->ccol[i] = 3; b->cx[i] = b->cy[i] = 0; }
    for (int i = 0; i < FW_SP; i++) b->keep[i] = b->sc[i];
    b->ndirty = 0;
    b->t0 = ms;
    b->lastf = -1;
    b->active = 1;
    return 1;
}

static void fw_frame(fwb_t * b, int f) {
    if (f < FW_RISE) {                                   /* the rocket: head and a short tail */
        static const uint8_t TS[FW_TAIL] = { 3, 3, 2, 2 };
        static const uint8_t TC[FW_TAIL] = { 2, 4, 4, 4 };
        for (int k = 0; k < FW_TAIL; k++) {
            int ff = f - k;
            if (ff < 0) { fw_put(b, FW_SP + k, 0, 0, 1, 3); continue; }
            int u = (ff + 1) * 256 / FW_RISE;
            int x = b->rx + (b->bx - b->rx) * u / 256;
            int y = DISP_VER - (DISP_VER - b->by) * (int)s_fw_climb[ff + 1] / 256;
            fw_put(b, FW_SP + k, x, y, GLU(TS[k]) < 2 ? 2 : GLU(TS[k]), TC[k]);
        }
        return;
    }
    for (int k = 0; k < FW_TAIL; k++) fw_put(b, FW_SP + k, 0, 0, 1, 3);
    int a = f - FW_RISE;
    int L = b->kind == FWK_RAIN ? FW_LIFE_RAIN : FW_LIFE_N;
    if (a >= L) { fw_hide(b); b->active = 0; return; }
    int p1 = L * 42 / 100, p2 = L * 65 / 100;
    int s = a < p1 ? GLU(8) : a < p2 ? GLU(5) : GLU(4);              /* big, small, smaller */
    int e = s_fw_ease[a];
    int fall = b->kind == FWK_RAIN ? GLU(s_fw_grav[a]) : 0;
    for (int i = 0; i < b->n; i++) {
        int c = b->sc[i];
        if (a >= p2) {                                               /* hanging: glitter, a spark now and then changes */
            uint32_t r = fw_rand();
            if ((r & 3u) == 0u) {
                uint32_t q = (r >> 4) & 7u;
                b->keep[i] = (uint8_t)(q < 4u ? 2 : q == 4u ? 3 : b->sc[i]);
            }
            c = b->keep[i];
        }
        int x = b->bx + b->dx[i] * b->R / 256 * e / 256;
        int y = b->by + b->dy[i] * b->R / 256 * e / 256 + fall;
        fw_put(b, i, x, y, s, c);
    }
}

static void fw_start(void) {
    fw_tables();
    s_fw_on = 1;
    s_fw_max = FW_DEFAULT_MAX;
    s_fw_full = 0;
    s_fw_seed = 7u + s_tick_counter;
    s_fw_next = 0;
    s_fw_volley = 0;
    s_fw_last[0] = s_fw_last[1] = 0;
    s_fw_lastkind = -1;
    for (int s = 0; s < FW_SLOTS; s++) { s_fwb[s].active = 0; s_fwb[s].ndirty = 0; }
    if (!s_fw_cv) {
        s_fw_cv = lv_obj_create(s_overlay);
        lv_obj_remove_style_all(s_fw_cv);
        lv_obj_clear_flag(s_fw_cv, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(s_fw_cv, DISP_HOR, DISP_VER);
        lv_obj_set_pos(s_fw_cv, 0, 0);
        lv_obj_add_event_cb(s_fw_cv, fw_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    }
}

static void fw_stop(void) {
    s_fw_on = 0;
    for (int s = 0; s < FW_SLOTS; s++) { s_fwb[s].active = 0; s_fwb[s].ndirty = 0; }
    if (s_fw_cv) { lv_obj_del(s_fw_cv); s_fw_cv = NULL; }   /* redraws what was under it */
}

static void fw_step(void) {
    if (!s_fw_on) return;
    uint32_t ms = s_tick_counter * (uint32_t)TICK_MS;
    int n = 0;
    for (int s = 0; s < FW_SLOTS; s++) {
        fwb_t * b = &s_fwb[s];
        if (b->active) {
            int f = (int)((ms - b->t0) / FW_FRAME_MS);
            if (f != b->lastf) { b->lastf = f; fw_frame(b, f); }
        }
        fw_flush(b);
        if (b->active) n++;
    }
    if (s_fw_full) {                                    /* tests: keep s_fw_max in the air */
        if (n < s_fw_max && ms >= s_fw_next) s_fw_next = fw_launch(ms) ? ms : ms + 1000u;
        return;
    }
    /* Like the real thing: a wait of a few seconds, then 2, 3 or 4 rockets (now and then one)
     * a little apart, never at the same moment. */
    if (ms < s_fw_next) return;
    if (s_fw_volley == 0) {
        uint32_t r = fw_rand() % 10u;
        s_fw_volley = r < 1u ? 1 : r < 4u ? 2 : r < 7u ? 3 : 4;
    }
    if (n >= s_fw_max) { s_fw_next = ms + 200u; return; }
    if (fw_launch(ms)) {
        s_fw_volley--;
        s_fw_next = ms + (s_fw_volley > 0 ? 150u + fw_rand() % 450u : 2000u + fw_rand() % 4000u);
    } else {
        s_fw_volley = 0;
        s_fw_next = ms + 1000u;
    }
}

/* Tests: how many bursts are in the air; and load them (n at once, a new one the moment one ends). */
int anim_overlay_fw_active(void) {
    int n = 0;
    for (int s = 0; s < FW_SLOTS; s++) n += s_fwb[s].active;
    return n;
}
void anim_overlay_fw_load(int n) {
    s_fw_max = n < 1 ? 1 : n > FW_SLOTS ? FW_SLOTS : n;
    s_fw_full = 1;
}
