/* anim_garland.inc - paper garlands for the birthday effect, included by anim_overlay.c
 * (it shares the overlay and the tick counter, so it is not a file of its own).
 *
 * A thin rope hangs in three swags along the top of the screen, and one more over a
 * tile. Paper triangles in several colours hang from the ropes, both top corners on
 * the rope. A soft breeze runs along them from left to right: every flag swings a
 * little, a bit later than its left neighbour.
 *
 * Cost: a flag is a small picture that is only swapped when its swing step changes
 * (nothing is rotated or zoomed while drawing). The ropes are drawn once. The pictures
 * are rendered once, white, by the little rasteriser below, and tinted per flag. */

/* The sizes below are in pixels of the 800 px wide screen (what the mock-ups used). */
#define GLU(v) ((v) * DISP_HOR / 800)

/* Round to the nearest whole number. Not lroundf(): the Toon 1's glibc lacks it (abi-check). */
#define GL_RND(x) ((int)((x) < 0 ? (x) - 0.5f : (x) + 0.5f))

#define GL_MAX_FLAGS 40
#define GL_ROPES     4             /* three swags along the top, one over a tile */
#define GL_TH_N      11            /* rope slope steps: -15 .. +15 degrees in 3 degree steps */
#define GL_TH_STEP   3.0f
#define GL_SW_N      5             /* swing steps: -10 .. +10 degrees in 5 degree steps (fewer steps = fewer redraws) */
#define GL_SW_STEP   5.0f
#define GL_SIZES     2             /* 0 = along the top, 1 = over the tile */
#define GL_PERIOD_MS 3500.0f       /* one swing of the breeze */

static const uint32_t PALETTE_GARLAND[] = {
    0xe53b3b, 0xf5c22b, 0x3fb550, 0x3b82f6, 0xe85db8, 0xf08a24, 0xa85ce0
};
#define NUM_GARLAND (sizeof(PALETTE_GARLAND)/sizeof(PALETTE_GARLAND[0]))

typedef struct {
    lv_obj_t * img;
    int ax, ay;          /* where the flag hangs on the rope (the middle of its top edge) */
    int size, ti;        /* size class and rope slope step */
    int si;              /* swing step now shown, -1 = none yet */
    int phase;           /* where in the wave this flag is (0 .. GL_TAB-1): from its x */
    int used;            /* part of the current layout; unused flags stay hidden */
} gflag_t;

static gflag_t s_gflags[GL_MAX_FLAGS];
static int s_gn = 0;                           /* flags in the layout */
static lv_obj_t * s_gropes[GL_ROPES];
static lv_point_t s_gpts[GL_ROPES][24];
static lv_img_dsc_t * s_gframes[GL_SIZES][GL_TH_N][GL_SW_N];
static int8_t s_gdx[GL_SIZES][GL_TH_N][GL_SW_N], s_gdy[GL_SIZES][GL_TH_N][GL_SW_N];   /* picture's top left from the hanging point */
static lv_obj_t * s_gl_scr = NULL;             /* the screen the tile garland was laid out for */
static int s_gl_on = 0;

/* The breeze from tables, so a step is whole-number arithmetic only: a Toon 1 has no
 * floating point unit and every sinf() would be done in software. */
#define GL_TAB   64
#define GL_STR_N 32
static int8_t  s_gl_sin[GL_TAB];     /* one swing, -127 .. 127 */
static uint8_t s_gl_str[GL_STR_N];   /* how strong the breeze is over time, 77 .. 255 */
#define GL_EVERY (100 / TICK_MS)     /* a swing step is looked at about every 100 ms */

static void gl_dim(int sz, int * w, int * h) {
    *w = sz ? GLU(14) : GLU(16);
    *h = sz ? GLU(15) : GLU(17);
}

/* Which side of the edge a->b the point p is on (all in 1/16 pixel, integers). */
static int gl_edge(const int * a, const int * b, int px, int py) {
    return (b[0] - a[0]) * (py - a[1]) - (b[1] - a[1]) * (px - a[0]);
}

/* True when the point is inside triangle a-b-c (either winding). */
static int gl_inside(int px, int py, const int * a, const int * b, const int * c) {
    int d1 = gl_edge(a, b, px, py), d2 = gl_edge(b, c, px, py), d3 = gl_edge(c, a, px, py);
    return !(((d1 < 0) || (d2 < 0) || (d3 < 0)) && ((d1 > 0) || (d2 > 0) || (d3 > 0)));
}

/* One white triangle with soft edges. Its top corners lie on a rope that slopes by
 * ti steps, the point hangs down and is swung aside by si steps. The rope attaches
 * in the middle of the top edge: that is the picture's pivot (half, GL_CY). */
#define GL_CY 3
static lv_img_dsc_t * gl_frame(int sz, int ti, int si) {
    lv_img_dsc_t ** slot = &s_gframes[sz][ti][si];
    if (*slot) return *slot;
    int fw, fh;
    gl_dim(sz, &fw, &fh);
    const float rad = (float)M_PI / 180.0f;
    float th = (float)(ti - GL_TH_N / 2) * GL_TH_STEP * rad;
    float sw = (float)(si - GL_SW_N / 2) * GL_SW_STEP * rad;
    int half = (int)ceilf((float)fh * 0.2f + (float)fw / 2.0f) + 2;
    int W = 2 * half, H = fh + GL_CY + 3;
    const int PX = LV_IMG_PX_SIZE_ALPHA_BYTE;
    uint8_t * buf = (uint8_t *)calloc((size_t)W * (size_t)H, (size_t)PX);
    lv_img_dsc_t * d = (lv_img_dsc_t *)calloc(1, sizeof(*d));
    if (!buf || !d) { free(buf); free(d); return NULL; }

    /* The three corners in 1/16 pixel. Floats only here, once per picture; the loop
     * over the pixels is integer only (a Toon 1 has no floating point unit). */
    int cx = half * 16, cy = GL_CY * 16;
    int hw = (int)GL_RND((float)fw * 8.0f), fh16 = fh * 16;
    int A[2] = { cx - (int)GL_RND((float)hw * cosf(th)), cy - (int)GL_RND((float)hw * sinf(th)) };
    int B[2] = { cx + (int)GL_RND((float)hw * cosf(th)), cy + (int)GL_RND((float)hw * sinf(th)) };
    int C[2] = { cx + (int)GL_RND((float)fh16 * sinf(sw)), cy + (int)GL_RND((float)fh16 * cosf(sw)) };
    static const int SUB[3] = { 3, 8, 13 };             /* 3x3 samples per pixel: soft edge */
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            int cover = 0;
            for (int sy = 0; sy < 3; sy++)
                for (int sx = 0; sx < 3; sx++)
                    cover += gl_inside(x * 16 + SUB[sx], y * 16 + SUB[sy], A, B, C);
            uint8_t * px = buf + ((size_t)y * (size_t)W + (size_t)x) * (size_t)PX;
            memset(px, 0xff, (size_t)PX - 1);           /* white; the flag is tinted when shown */
            px[PX - 1] = (uint8_t)(cover * 255 / 9);
        }
    }
    /* Crop to what is drawn: LVGL redraws a picture's whole box when it changes, and
     * the box of a swinging triangle is mostly empty. */
    int x0 = W, x1 = -1, y0 = H, y1 = -1;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            if (buf[((size_t)y * (size_t)W + (size_t)x) * (size_t)PX + (size_t)PX - 1]) {
                if (x < x0) x0 = x;
                if (x > x1) x1 = x;
                if (y < y0) y0 = y;
                if (y > y1) y1 = y;
            }
    int cw = x1 - x0 + 1, ch = y1 - y0 + 1;
    uint8_t * crop = (uint8_t *)malloc((size_t)cw * (size_t)ch * (size_t)PX);
    if (!crop) { free(buf); free(d); return NULL; }
    for (int y = 0; y < ch; y++)
        memcpy(crop + (size_t)y * (size_t)cw * (size_t)PX,
               buf + ((size_t)(y0 + y) * (size_t)W + (size_t)x0) * (size_t)PX, (size_t)cw * (size_t)PX);
    free(buf);
    s_gdx[sz][ti][si] = (int8_t)(x0 - half);
    s_gdy[sz][ti][si] = (int8_t)(y0 - GL_CY);
    d->header.cf = LV_IMG_CF_TRUE_COLOR_ALPHA;
    d->header.always_zero = 0;
    d->header.w = (uint32_t)cw;
    d->header.h = (uint32_t)ch;
    d->data_size = (uint32_t)((size_t)cw * (size_t)ch * (size_t)PX);
    d->data = crop;
    *slot = d;
    return d;
}

static void gl_frames_free(void) {
    for (int z = 0; z < GL_SIZES; z++)
        for (int t = 0; t < GL_TH_N; t++)
            for (int s = 0; s < GL_SW_N; s++) {
                lv_img_dsc_t * d = s_gframes[z][t][s];
                if (!d) continue;
                lv_img_cache_invalidate_src(d);       /* the image cache keys on the pointer */
                free((void *)d->data);
                free(d);
                s_gframes[z][t][s] = NULL;
            }
}

/* Put flag f on its picture for swing step si (only when that changed). */
static void gl_show(gflag_t * f, int si) {
    if (f->si == si) return;
    lv_img_dsc_t * d = gl_frame(f->size, f->ti, si);
    if (!d) return;
    lv_img_set_src(f->img, d);
    lv_obj_set_pos(f->img, f->ax + s_gdx[f->size][f->ti][si], f->ay + s_gdy[f->size][f->ti][si]);
    f->si = si;
}

/* Hang one swag: a rope from x0 to x1 that sags by `sag` in the middle, with flags
 * every `gap` pixels. Returns nothing; flags and rope are put in the pools. */
static void gl_swag(int rope, int x0, int x1, int y, int sag, int gap, int sz) {
    if (rope >= GL_ROPES) return;
    if (!s_gropes[rope]) {
        s_gropes[rope] = lv_line_create(s_overlay);
        lv_obj_set_pos(s_gropes[rope], 0, 0);
        lv_obj_set_style_line_width(s_gropes[rope], 1, 0);
        lv_obj_set_style_line_color(s_gropes[rope], lv_color_hex(0xc8cdd7), 0);
        lv_obj_set_style_line_opa(s_gropes[rope], LV_OPA_COVER, 0);
        lv_obj_clear_flag(s_gropes[rope], LV_OBJ_FLAG_CLICKABLE);
    }
    int np = (x1 - x0) / GLU(12) + 2;
    if (np > 24) np = 24;
    for (int i = 0; i < np; i++) {
        float u = (float)i / (float)(np - 1);
        s_gpts[rope][i].x = (lv_coord_t)((float)x0 + (float)(x1 - x0) * u);
        s_gpts[rope][i].y = (lv_coord_t)((float)y + (float)sag * 4.0f * u * (1.0f - u));
    }
    lv_line_set_points(s_gropes[rope], s_gpts[rope], (uint16_t)np);
    lv_obj_clear_flag(s_gropes[rope], LV_OBJ_FLAG_HIDDEN);

    int n = (x1 - x0) / gap;
    if (n < 2) n = 2;
    for (int i = 0; i < n && s_gn < GL_MAX_FLAGS; i++) {
        gflag_t * f = &s_gflags[s_gn];
        float u = ((float)i + 0.5f) / (float)n;
        f->ax = (int)((float)x0 + (float)(x1 - x0) * u);
        f->ay = (int)((float)y + (float)sag * 4.0f * u * (1.0f - u));
        float slope = (float)sag * 4.0f * (1.0f - 2.0f * u) / (float)(x1 - x0);
        /* atan(x) = x for a gentle slope (under 0.25 along the top, at most ~0.4 over a
         * narrow tile, and clamped to +-15 degrees below anyway): 1 rad = 57.3 degrees */
        int ti = GL_RND(slope * (180.0f / (float)M_PI) / GL_TH_STEP) + GL_TH_N / 2;
        if (ti < 0) ti = 0;
        if (ti > GL_TH_N - 1) ti = GL_TH_N - 1;
        f->ti = ti;
        f->size = sz;
        f->si = -1;
        f->phase = (f->ax * GL_TAB / GLU(320)) % GL_TAB;
        if (!f->img) {
            f->img = lv_img_create(s_overlay);
            lv_obj_clear_flag(f->img, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_style_img_recolor_opa(f->img, 255, 0);
        }
        lv_obj_set_style_img_recolor(f->img, lv_color_hex(PALETTE_GARLAND[(unsigned)(s_gn + rope) % NUM_GARLAND]), 0);
        lv_obj_clear_flag(f->img, LV_OBJ_FLAG_HIDDEN);
        f->used = 1;
        s_gn++;
    }
}

/* Find the tile to hang the garland over: of the tiles in the second row (not touching
 * the top), the right-most one. A tile is any child of the screen that is big enough. */
static int gl_find_tile(lv_obj_t * parent, int depth, lv_area_t * best) {
    int found = 0;
    uint32_t n = lv_obj_get_child_cnt(parent);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t * o = lv_obj_get_child(parent, i);
        if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) continue;
        lv_area_t a;
        lv_obj_get_coords(o, &a);
        int w = lv_area_get_width(&a), h = lv_area_get_height(&a);
        if (w > DISP_HOR * 8 / 10 && h > DISP_VER * 8 / 10) {      /* a full-screen holder: look inside */
            if (depth < 2 && gl_find_tile(o, depth + 1, best)) found = 1;
            continue;
        }
        if (w < GLU(120) || h < GLU(60)) continue;
        if (a.y1 < GLU(100) || a.y1 > DISP_VER / 2) continue;
        if (!found || a.x1 > best->x1 || (a.x1 == best->x1 && a.y1 < best->y1)) { *best = a; found = 1; }
    }
    return found;
}

/* (Re)build the layout: the top swags once, the tile garland for the screen shown now. */
static void gl_layout(void) {
    for (int i = 0; i < GL_MAX_FLAGS; i++) {
        s_gflags[i].used = 0;
        if (s_gflags[i].img) lv_obj_add_flag(s_gflags[i].img, LV_OBJ_FLAG_HIDDEN);
    }
    for (int r = 0; r < GL_ROPES; r++) if (s_gropes[r]) lv_obj_add_flag(s_gropes[r], LV_OBJ_FLAG_HIDDEN);
    s_gn = 0;
    int third = DISP_HOR / 3;
    gl_swag(0, 0,         third,        0, GLU(16), GLU(38), 0);
    gl_swag(1, third,     2 * third,    0, GLU(16), GLU(38), 0);
    gl_swag(2, 2 * third, DISP_HOR,     0, GLU(16), GLU(38), 0);
    s_gl_scr = lv_scr_act();
    lv_area_t t;
    if (gl_find_tile(s_gl_scr, 0, &t))
        gl_swag(3, t.x1 + GLU(6), t.x2 - GLU(6), t.y1 + GLU(1), GLU(10), GLU(36), 1);
}

static void garland_start(void) {
    for (int i = 0; i < GL_TAB; i++) s_gl_sin[i] = (int8_t)GL_RND(127.0f * sinf(2.0f * (float)M_PI * (float)i / GL_TAB));
    for (int i = 0; i < GL_STR_N; i++)
        s_gl_str[i] = (uint8_t)GL_RND(166.0f + 89.0f * sinf(2.0f * (float)M_PI * (float)i / GL_STR_N));
    s_gl_on = 1;
    gl_layout();
}

/* Hide it (another effect, or stopped) and free the pictures. No flag may point at
 * a picture when it is freed, hidden flags included. */
static void garland_stop(void) {
    s_gl_on = 0;
    for (int i = 0; i < GL_MAX_FLAGS; i++) {
        if (!s_gflags[i].img) continue;
        lv_img_set_src(s_gflags[i].img, &icon_anim_snowflake);   /* any static picture: never freed */
        lv_obj_add_flag(s_gflags[i].img, LV_OBJ_FLAG_HIDDEN);
        s_gflags[i].si = -1;
        s_gflags[i].used = 0;
    }
    for (int r = 0; r < GL_ROPES; r++) if (s_gropes[r]) lv_obj_add_flag(s_gropes[r], LV_OBJ_FLAG_HIDDEN);
    s_gn = 0;
    gl_frames_free();
}

/* One step of the breeze. A wave runs along the flags (the phase follows x), the breeze
 * itself gets stronger and weaker over about 17 s. Soft: at most 10 degrees. */
static void garland_step(void) {
    if (!s_gl_on) return;
    if (lv_scr_act() != s_gl_scr) gl_layout();       /* another screen: its tile, its garland */
    if (s_tick_counter % GL_EVERY) return;            /* the swing is slow: no need to look every tick */
    uint32_t ms = s_tick_counter * (uint32_t)TICK_MS;
    int t = (int)((ms % (uint32_t)GL_PERIOD_MS) * GL_TAB / (uint32_t)GL_PERIOD_MS);
    int str = s_gl_str[(ms % 17000u) * GL_STR_N / 17000u];
    for (int i = 0; i < s_gn; i++) {
        gflag_t * f = &s_gflags[i];
        int v = (int)s_gl_sin[(t - f->phase + GL_TAB) % GL_TAB] * str;      /* -127*255 .. 127*255 */
        /* v / 32385 (= 127*255) is -1 .. 1; scale to the swing steps, rounded
         * (16192 is half of 32385) */
        int si = GL_SW_N / 2 + (v * (GL_SW_N / 2) + (v < 0 ? -16192 : 16192)) / 32385;
        if (si < 0) si = 0;
        if (si > GL_SW_N - 1) si = GL_SW_N - 1;
        gl_show(f, si);
    }
}

/* For tests: flags that are on screen now. */
int anim_overlay_garland_count(void) {
    if (!s_gl_on || !s_overlay || lv_obj_has_flag(s_overlay, LV_OBJ_FLAG_HIDDEN)) return 0;
    int n = 0;
    for (int i = 0; i < s_gn; i++)
        if (s_gflags[i].img && !lv_obj_has_flag(s_gflags[i].img, LV_OBJ_FLAG_HIDDEN) && s_gflags[i].si >= 0) n++;
    return n;
}
