/* anim_xmas.inc - the Christmas decorations, included by anim_overlay.c after anim_garland.inc
 * (it shares the overlay, the tick counter and the little rasteriser helpers).
 *
 * - Lights: three swags of small bulbs along the top. Every 6 to 10 s the pattern shifts
 *   one step (a few bulbs go dim, a few light up). Nothing moves in between.
 * - Ornaments: balls (ten colours), a star, a bell, a heart, a gingerbread man and a candy
 *   cane hang still from the top edge of tiles. Where, is decided from the screen as it is
 *   now: never on the lights, never on a text, button or picture, never on each other.
 * - Star toppers: a star on a thin stick on the first letter of a few big texts, sized by
 *   the letter. One of them twinkles now and then (about every 10 s).
 * - Snow: the normal flakes of the overlay plus a few tiny dots.
 *
 * Cost: everything is drawn once as small pictures and then only moved or swapped when it
 * changes (a bulb every ~8 s, a twinkle every ~10 s, the dots every other tick). Whole
 * numbers only while it runs: a Toon 1 has no floating point unit. */

#define XU (16 * DISP_HOR / 800)       /* 1/16 pixel per design unit; designs are in half pixels of an 800 px screen */
#define XH (XU / 2)
#define XP(v) ((v) * XH)               /* a design coordinate (half pixels) to 1/16 pixel */

#define XM_BAND      GLU(30)           /* the lights live above this line: nothing else goes there */
#define XM_SWAGS     3
#define XM_PER_SWAG  8
#define XM_BULBS     (XM_SWAGS * XM_PER_SWAG)
#define XM_ORN_MAX   8
#define XM_TOP_MAX   5
#define XM_DOTS_MAX  64
#define XM_RECTS     64
#define XM_TILES     16
#define XM_LABELS    24
#define XM_FALL_MAX  2                 /* ornaments falling at the same time */
#define XM_SLOTS     15                /* 10 ball colours, star, bell, heart, gingerbread man, cane */

#ifdef TOON1
#define XM_DOTS 40
#else
#define XM_DOTS 56
#endif

static const uint32_t XM_BALL[10] = {
    0xdc2828, 0x28aa50, 0xfac828, 0x3c82f0, 0x9646c8, 0xf064aa, 0xc8cdd7, 0xfa821e, 0x1eaaaa, 0xf5f5fa
};
static const uint32_t XM_BULB[4] = { 0xe62828, 0x28be50, 0xfac828, 0x3c82f0 };
static const uint32_t XM_TOPC[XM_TOP_MAX] = { 0xffd73c, 0xff7878, 0x96e6aa, 0xc8a0fa, 0x82befa };

/* ---- a tiny rasteriser: shapes in 1/16 pixel, 3x3 samples per pixel, integers only ---- */
typedef struct { uint8_t r, g, b, a; } xpx_t;
typedef struct { xpx_t * px; int w, h; } xcv_t;

static int xcv_new(xcv_t * c, int w, int h) {
    c->w = w; c->h = h;
    c->px = (xpx_t *)calloc((size_t)w * (size_t)h, sizeof(xpx_t));
    return c->px != NULL;
}

static void xcv_blend(xcv_t * c, int x, int y, uint32_t rgb, int cover) {
    if (cover <= 0 || x < 0 || y < 0 || x >= c->w || y >= c->h) return;
    xpx_t * p = &c->px[y * c->w + x];
    int sa = cover * 255 / 9, da = p->a;
    int oa = sa + da * (255 - sa) / 255;
    if (oa <= 0) return;
    int sr = (int)((rgb >> 16) & 0xff), sg = (int)((rgb >> 8) & 0xff), sb = (int)(rgb & 0xff);
    int k = da * (255 - sa) / 255;
    p->r = (uint8_t)((sr * sa + p->r * k) / oa);
    p->g = (uint8_t)((sg * sa + p->g * k) / oa);
    p->b = (uint8_t)((sb * sa + p->b * k) / oa);
    p->a = (uint8_t)oa;
}

static const int XSUB[3] = { 3, 8, 13 };

static void xcv_disc(xcv_t * c, int cx, int cy, int r, uint32_t rgb) {
    int x0 = (cx - r) / 16 - 1, x1 = (cx + r) / 16 + 1, y0 = (cy - r) / 16 - 1, y1 = (cy + r) / 16 + 1;
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            int cov = 0;
            for (int sy = 0; sy < 3; sy++)
                for (int sx = 0; sx < 3; sx++) {
                    int dx = x * 16 + XSUB[sx] - cx, dy = y * 16 + XSUB[sy] - cy;
                    cov += (dx * dx + dy * dy <= r * r);
                }
            xcv_blend(c, x, y, rgb, cov);
        }
}

static void xcv_rect(xcv_t * c, int ax, int ay, int bx, int by, uint32_t rgb) {
    for (int y = ay / 16; y <= by / 16; y++)
        for (int x = ax / 16; x <= bx / 16; x++) {
            int cov = 0;
            for (int sy = 0; sy < 3; sy++)
                for (int sx = 0; sx < 3; sx++) {
                    int px = x * 16 + XSUB[sx], py = y * 16 + XSUB[sy];
                    cov += (px >= ax && px < bx && py >= ay && py < by);
                }
            xcv_blend(c, x, y, rgb, cov);
        }
}

static void xcv_tri(xcv_t * c, int ax, int ay, int bx, int by, int cx, int cy, uint32_t rgb) {
    int A[2] = { ax, ay }, B[2] = { bx, by }, C[2] = { cx, cy };
    int x0 = ax, x1 = ax, y0 = ay, y1 = ay;
    if (bx < x0) x0 = bx;
    if (cx < x0) x0 = cx;
    if (bx > x1) x1 = bx;
    if (cx > x1) x1 = cx;
    if (by < y0) y0 = by;
    if (cy < y0) y0 = cy;
    if (by > y1) y1 = by;
    if (cy > y1) y1 = cy;
    for (int y = y0 / 16 - 1; y <= y1 / 16 + 1; y++)
        for (int x = x0 / 16 - 1; x <= x1 / 16 + 1; x++) {
            int cov = 0;
            for (int sy = 0; sy < 3; sy++)
                for (int sx = 0; sx < 3; sx++)
                    cov += gl_inside(x * 16 + XSUB[sx], y * 16 + XSUB[sy], A, B, C);
            xcv_blend(c, x, y, rgb, cov);
        }
}

/* A five pointed star, centre (cx,cy), outer radius R, inner radius r (1/16 pixel). */
static const int16_t XS_COS[10] = { 0, 588, 951, 951, 588, 0, -588, -951, -951, -588 };
static const int16_t XS_SIN[10] = { -1000, -809, -309, 309, 809, 1000, 809, 309, -309, -809 };
static void xcv_star(xcv_t * c, int cx, int cy, int R, int r, uint32_t rgb) {
    int vx[10], vy[10];
    for (int i = 0; i < 10; i++) {
        int rr = (i & 1) ? r : R;
        vx[i] = cx + rr * XS_COS[i] / 1000;
        vy[i] = cy + rr * XS_SIN[i] / 1000;
    }
    for (int i = 0; i < 10; i++) xcv_tri(c, cx, cy, vx[i], vy[i], vx[(i + 1) % 10], vy[(i + 1) % 10], rgb);
}

/* The canvas as an LVGL picture (true colour + alpha); frees the canvas. */
static lv_img_dsc_t * xcv_finish(xcv_t * c) {
    const int PX = LV_IMG_PX_SIZE_ALPHA_BYTE;
    lv_img_dsc_t * d = (lv_img_dsc_t *)calloc(1, sizeof(*d));
    uint8_t * buf = (uint8_t *)malloc((size_t)c->w * (size_t)c->h * (size_t)PX);
    if (!d || !buf) { free(d); free(buf); free(c->px); c->px = NULL; return NULL; }
    for (int i = 0; i < c->w * c->h; i++) {
        lv_color_t col = lv_color_make(c->px[i].r, c->px[i].g, c->px[i].b);
        memcpy(buf + (size_t)i * (size_t)PX, &col, sizeof(col));
        buf[(size_t)i * (size_t)PX + (size_t)PX - 1] = c->px[i].a;
    }
    d->header.cf = LV_IMG_CF_TRUE_COLOR_ALPHA;
    d->header.always_zero = 0;
    d->header.w = (uint32_t)c->w;
    d->header.h = (uint32_t)c->h;
    d->data_size = (uint32_t)((size_t)c->w * (size_t)c->h * (size_t)PX);
    d->data = buf;
    free(c->px);
    c->px = NULL;
    return d;
}

static void xm_img_free(lv_img_dsc_t ** d) {
    if (!*d) return;
    lv_img_cache_invalidate_src(*d);
    free((void *)(*d)->data);
    free(*d);
    *d = NULL;
}

/* ---- the ornaments: 48 x 60 half pixels, hanging from the middle of the top edge ---- */
#define XO_W 48
#define XO_H 60
static lv_img_dsc_t * s_xorn[XM_SLOTS];

static uint32_t xm_light(uint32_t c) { return ((c & 0xfefefe) >> 1) + 0x7f7f7f; }

static lv_img_dsc_t * xm_orn(int slot) {
    if (s_xorn[slot]) return s_xorn[slot];
    xcv_t c;
    int w = (XO_W * XH + 15) / 16, h = (XO_H * XH + 15) / 16;
    if (!xcv_new(&c, w, h)) return NULL;
    const uint32_t GOLD = 0xf2b929;
    if (slot < 10) {
        xcv_rect(&c, XP(22), XP(0), XP(26), XP(6), GOLD);
        xcv_disc(&c, XP(24), XP(24), XP(16), XM_BALL[slot]);
        xcv_disc(&c, XP(18), XP(18), XP(4), xm_light(XM_BALL[slot]));
    } else if (slot == 10) {
        xcv_rect(&c, XP(23), XP(0), XP(25), XP(4), 0xc8cdd7);
        xcv_star(&c, XP(24), XP(26), XP(22), XP(9), 0xffd73c);
    } else if (slot == 11) {
        xcv_rect(&c, XP(22), XP(0), XP(26), XP(6), 0xc8cdd7);
        xcv_disc(&c, XP(24), XP(22), XP(14), GOLD);
        xcv_rect(&c, XP(10), XP(22), XP(38), XP(36), GOLD);
        xcv_disc(&c, XP(24), XP(39), XP(4), 0x8b5e14);
    } else if (slot == 12) {
        xcv_rect(&c, XP(23), XP(0), XP(25), XP(10), 0xc8cdd7);
        xcv_disc(&c, XP(16), XP(18), XP(10), 0xdc3250);
        xcv_disc(&c, XP(32), XP(18), XP(10), 0xdc3250);
        xcv_tri(&c, XP(6), XP(22), XP(42), XP(22), XP(24), XP(46), 0xdc3250);
    } else if (slot == 13) {
        xcv_rect(&c, XP(23), XP(0), XP(25), XP(6), 0xc8cdd7);
        xcv_disc(&c, XP(24), XP(14), XP(8), 0xbe783c);
        xcv_rect(&c, XP(18), XP(20), XP(30), XP(40), 0xbe783c);
        xcv_rect(&c, XP(4), XP(22), XP(44), XP(30), 0xbe783c);
        xcv_rect(&c, XP(18), XP(38), XP(23), XP(54), 0xbe783c);
        xcv_rect(&c, XP(25), XP(38), XP(30), XP(54), 0xbe783c);
        xcv_disc(&c, XP(24), XP(26), XP(2), 0xffffff);
    } else {
        static const int16_t HC[7] = { -1000, -866, -500, 0, 500, 866, 1000 };
        static const int16_t HS[7] = { 0, -500, -866, -1000, -866, -500, 0 };
        xcv_rect(&c, XP(9), XP(16), XP(15), XP(56), 0xffffff);
        for (int y = 20; y < 56; y += 8) xcv_rect(&c, XP(9), XP(y), XP(15), XP(y + 4), 0xdc2828);
        for (int i = 0; i < 7; i++)
            xcv_disc(&c, XP(24) + XP(12) * HC[i] / 1000, XP(16) + XP(12) * HS[i] / 1000, XP(3), (i & 1) ? 0xdc2828 : 0xffffff);
    }
    s_xorn[slot] = xcv_finish(&c);
    return s_xorn[slot];
}

/* ---- the sparkle on a topper: a white cross ---- */
static lv_img_dsc_t * s_xspark = NULL;
#define XSPARK_K GLU(7)
static lv_img_dsc_t * xm_spark(void) {
    if (s_xspark) return s_xspark;
    xcv_t c;
    int n = 2 * XSPARK_K + 1;
    if (!xcv_new(&c, n, n)) return NULL;
    xcv_rect(&c, 0, XSPARK_K * 16, n * 16, XSPARK_K * 16 + 16, 0xffffff);
    xcv_rect(&c, XSPARK_K * 16, 0, XSPARK_K * 16 + 16, n * 16, 0xffffff);
    s_xspark = xcv_finish(&c);
    return s_xspark;
}

/* ---- a topper: a star on a stick; r = star radius, h = stick length (pixels) ---- */
static lv_img_dsc_t * xm_topper(int r, int h, uint32_t col) {
    xcv_t c;
    int w = 2 * r + 2, ht = h + 2 * r + 2;
    if (!xcv_new(&c, w, ht)) return NULL;
    int sw = (r >= 8) ? 32 : 16;
    xcv_rect(&c, (r + 1) * 16 - sw / 2, (r + 1) * 16, (r + 1) * 16 + sw / 2, ht * 16, 0x967040);
    xcv_star(&c, (r + 1) * 16, (r + 1) * 16, r * 16, r * 7, col);
    return xcv_finish(&c);
}

/* ---- state ---- */
typedef struct { lv_obj_t * img; lv_obj_t * str; int used; int sx, sy, L, fall, vy; } xorn_t;
typedef struct { lv_obj_t * img; lv_img_dsc_t * dsc; int cx, cy; int used; } xtop_t;

static xorn_t s_xorns[XM_ORN_MAX];
static xtop_t s_xtops[XM_TOP_MAX];
static lv_obj_t * s_xspark_img = NULL;
static lv_obj_t * s_xbulb[XM_BULBS];
static lv_obj_t * s_xrope[XM_SWAGS];
static lv_point_t s_xpts[XM_SWAGS][XM_PER_SWAG + 2];
static lv_obj_t * s_xdot[XM_DOTS_MAX];
static int16_t s_xdot_x[XM_DOTS_MAX], s_xdot_y[XM_DOTS_MAX];
static uint8_t s_xdot_sp[XM_DOTS_MAX], s_xdot_ph[XM_DOTS_MAX], s_xdot_sz[XM_DOTS_MAX];
static int8_t s_xsin[GL_TAB];
static int16_t s_xisin[256];                /* one turn of sine, -256 .. 256: the flakes sway from this table */
static int xm_isin(int i) { return s_xisin[i & 255]; }
static int s_xm_on = 0;
static int s_xm_ntops = 0, s_xm_norns = 0, s_xm_orn_seq = 0;
static int s_xm_pat = 0;                   /* light pattern step */
static uint32_t s_xm_next_light = 0, s_xm_next_twinkle = 0, s_xm_twinkle_end = 0;
static uint32_t s_xm_hash = 0;
static lv_obj_t * s_xm_scr = NULL;
static uint32_t s_xm_seed = 1;

/* Tests: how many of each thing is shown now. */
static int s_xm_stat_lights = 0;

static uint32_t xm_rand(void) {            /* small LCG: layouts must be the same for the same screen */
    s_xm_seed = s_xm_seed * 1664525u + 1013904223u;
    return s_xm_seed >> 8;
}

static uint32_t xm_ms(void) { return s_tick_counter * (uint32_t)TICK_MS; }

/* ---- the screen as it is now: texts/buttons/pictures (obstacles), tiles, labels ---- */
static lv_area_t s_xtile[XM_TILES];
static int s_xntile = 0;

static void xm_tiles_collect(lv_obj_t * parent, int depth) {
    uint32_t n = lv_obj_get_child_cnt(parent);
    for (uint32_t i = 0; i < n && s_xntile < XM_TILES; i++) {
        lv_obj_t * o = lv_obj_get_child(parent, i);
        if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) continue;
        lv_area_t a;
        lv_obj_get_coords(o, &a);
        int w = lv_area_get_width(&a), h = lv_area_get_height(&a);
        if (w > DISP_HOR * 8 / 10 && h > DISP_VER * 8 / 10) {      /* a full-screen holder: look inside */
            if (depth < 2) xm_tiles_collect(o, depth + 1);
            continue;
        }
        if (w < GLU(100) || h < GLU(50)) continue;
        s_xtile[s_xntile++] = a;
    }
}

typedef struct { int cx, top, capH; uint32_t ch; int ok; } xlab_t;
static xlab_t s_xlab[XM_LABELS];
static int s_xnlab = 0;

/* The first letter of a text: where its ink is (centre x, top y) and how tall a capital is. */
static void xm_labels_collect(lv_obj_t * parent, int depth) {
    uint32_t n = lv_obj_get_child_cnt(parent);
    for (uint32_t i = 0; i < n && s_xnlab < XM_LABELS; i++) {
        lv_obj_t * o = lv_obj_get_child(parent, i);
        if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) continue;
        if (lv_obj_check_type(o, &lv_label_class)) {
            const char * t = lv_label_get_text(o);
            if (!t || !t[0]) continue;
            const lv_font_t * f = lv_obj_get_style_text_font(o, LV_PART_MAIN);
            lv_font_glyph_dsc_t g;
            uint32_t ch = (unsigned char)t[0];
            if (!f || ch > 127 || !lv_font_get_glyph_dsc(f, &g, ch, 0)) continue;
            lv_area_t c;
            lv_obj_get_content_coords(o, &c);
            lv_point_t sz;
            lv_txt_get_size(&sz, t, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            int x0 = c.x1, cw = lv_area_get_width(&c);
            if (sz.x < cw) {
                lv_text_align_t al = lv_obj_get_style_text_align(o, LV_PART_MAIN);
                if (al == LV_TEXT_ALIGN_CENTER) x0 += (cw - sz.x) / 2;
                else if (al == LV_TEXT_ALIGN_RIGHT) x0 += cw - sz.x;
            }
            xlab_t * l = &s_xlab[s_xnlab++];
            l->ch = ch;
            l->cx = x0 + g.ofs_x + g.box_w / 2;
            l->top = c.y1 + (f->line_height - f->base_line) - g.box_h - g.ofs_y;
            l->capH = g.box_h;
            l->ok = 1;
        } else if (depth < 5 && !lv_obj_check_type(o, &lv_img_class)) {
            if (lv_obj_check_type(o, &lv_btn_class)) {          /* a tile may be a button; a real button is small */
                lv_area_t b;
                lv_obj_get_coords(o, &b);
                if (lv_area_get_width(&b) < GLU(150) || lv_area_get_height(&b) < GLU(80)) continue;
            }
            xm_labels_collect(o, depth + 1);
        }
    }
}

static uint32_t xm_screen_hash(void) {
    /* Only the tiles: text that changes (clock, values) must not move the decorations. */
    uint32_t h = 2166136261u;
    for (int i = 0; i < s_xntile; i++) {
        h = (h ^ (uint32_t)s_xtile[i].x1) * 16777619u; h = (h ^ (uint32_t)s_xtile[i].y1) * 16777619u;
        h = (h ^ (uint32_t)s_xtile[i].y2) * 16777619u;
    }
    return h;
}

static int xm_hit(int ax1, int ay1, int ax2, int ay2, int bx1, int by1, int bx2, int by2) {
    return !(ax2 < bx1 || ax1 > bx2 || ay2 < by1 || ay1 > by2);
}

/* ---- the lights ---- */
static void xm_lights_color(int i) {
    int s = i / XM_PER_SWAG, k = i % XM_PER_SWAG;
    int lit = ((s_xm_pat + k + s * 3) & 3) != 0;
    uint32_t c = XM_BULB[(k + s) & 3];
    if (!lit) c = (c >> 2) & 0x3f3f3f;
    lv_obj_set_style_bg_color(s_xbulb[i], lv_color_hex(c), 0);
}

static void xm_lights_build(void) {
    int third = DISP_HOR / 3;
    for (int s = 0; s < XM_SWAGS; s++) {
        int x0 = s * third, x1 = x0 + third;
        int np = XM_PER_SWAG + 2;
        for (int i = 0; i < np; i++) {
            int u16 = i * 16 / (np - 1);                       /* 0 .. 16 */
            s_xpts[s][i].x = (lv_coord_t)(x0 + (x1 - x0) * u16 / 16);
            s_xpts[s][i].y = (lv_coord_t)(GLU(2) + GLU(12) * 4 * u16 * (16 - u16) / 256);
        }
        if (!s_xrope[s]) {
            s_xrope[s] = lv_line_create(s_overlay);
            lv_obj_set_pos(s_xrope[s], 0, 0);
            lv_obj_set_style_line_width(s_xrope[s], 2, 0);
            lv_obj_set_style_line_color(s_xrope[s], lv_color_hex(0x3c5a3c), 0);
            lv_obj_clear_flag(s_xrope[s], LV_OBJ_FLAG_CLICKABLE);
        }
        lv_line_set_points(s_xrope[s], s_xpts[s], (uint16_t)np);
        lv_obj_clear_flag(s_xrope[s], LV_OBJ_FLAG_HIDDEN);
        for (int k = 0; k < XM_PER_SWAG; k++) {
            int i = s * XM_PER_SWAG + k;
            int u16 = (k + 1) * 16 / (XM_PER_SWAG + 1);
            int bx = x0 + (x1 - x0) * u16 / 16;
            int by = GLU(2) + GLU(12) * 4 * u16 * (16 - u16) / 256 + GLU(3);
            if (!s_xbulb[i]) {
                s_xbulb[i] = lv_obj_create(s_overlay);
                lv_obj_remove_style_all(s_xbulb[i]);
                lv_obj_clear_flag(s_xbulb[i], LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
                lv_obj_set_style_bg_opa(s_xbulb[i], LV_OPA_COVER, 0);
                lv_obj_set_style_radius(s_xbulb[i], LV_RADIUS_CIRCLE, 0);
                lv_obj_set_size(s_xbulb[i], GLU(7), GLU(10));
            }
            lv_obj_set_pos(s_xbulb[i], bx - GLU(7) / 2, by);
            lv_obj_clear_flag(s_xbulb[i], LV_OBJ_FLAG_HIDDEN);
            xm_lights_color(i);
        }
    }
}

/* ---- the snow dots ---- */
static void xm_dot_respawn(int i, int top) {
    s_xdot_x[i] = (int16_t)(5 + xm_rand() % (uint32_t)(DISP_HOR - 10));
    s_xdot_y[i] = (int16_t)(top ? -4 - (int)(xm_rand() % 20u) : (int)(xm_rand() % (uint32_t)DISP_VER));
    s_xdot_sp[i] = (uint8_t)(1 + (xm_rand() & 1));
    s_xdot_ph[i] = (uint8_t)(xm_rand() % GL_TAB);
    s_xdot_sz[i] = (uint8_t)(2 + xm_rand() % 3u);
    lv_obj_set_size(s_xdot[i], s_xdot_sz[i], s_xdot_sz[i]);
}

static void xm_dots_build(void) {
    for (int i = 0; i < XM_DOTS; i++) {
        if (!s_xdot[i]) {
            s_xdot[i] = lv_obj_create(s_overlay);
            lv_obj_remove_style_all(s_xdot[i]);
            lv_obj_clear_flag(s_xdot[i], LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_set_style_bg_opa(s_xdot[i], LV_OPA_COVER, 0);
            lv_obj_set_style_bg_color(s_xdot[i], lv_color_hex(0xebf0ff), 0);
            lv_obj_set_style_radius(s_xdot[i], LV_RADIUS_CIRCLE, 0);
        }
        xm_dot_respawn(i, 0);
        lv_obj_set_pos(s_xdot[i], s_xdot_x[i], s_xdot_y[i]);
        lv_obj_clear_flag(s_xdot[i], LV_OBJ_FLAG_HIDDEN);
    }
}

/* LVGL keeps at most LV_INV_BUF_SIZE (32) dirty areas per frame; one more and it redraws the
 * WHOLE screen. Every moved dot makes two (where it was, where it is), so only a few dots
 * move per tick, in turn, each a bigger step: XM_DOT_BATCH dots per tick. */
#define XM_DOT_BATCH 8
static void xm_dots_step(void) {
    static int next = 0;
    int every = (XM_DOTS + XM_DOT_BATCH - 1) / XM_DOT_BATCH;      /* each dot moves every `every` ticks */
    for (int n = 0; n < XM_DOT_BATCH; n++) {
        int i = next;
        next = (next + 1) % XM_DOTS;
        s_xdot_y[i] = (int16_t)(s_xdot_y[i] + s_xdot_sp[i] * every / 2);
        if (s_xdot_y[i] > DISP_VER) xm_dot_respawn(i, 1);
        int sway = (s_xsin[(s_xdot_ph[i] + s_tick_counter / 4) % GL_TAB] * 3) / 127;
        lv_obj_set_pos(s_xdot[i], s_xdot_x[i] + sway, s_xdot_y[i]);
    }
}

/* ---- the ornaments: they hang from the underside of what is really visible ----
 * A text, a button or a picture (s_rects). Tiles are not used: on the dim screen they cannot
 * be seen, and a ball hanging on nothing looks wrong. An ornament is checked once a second:
 * when the thing it hangs on has moved or gone, or something now sits under it, it lets go and
 * falls out of the bottom of the screen, and another one is hung somewhere else, if there is a
 * place. With no place left, nothing is hung. */

/* Does an ornament at x, hanging from y, length L, fit? (self = its own slot, or -1) */
static int xm_orn_fits(int self, int x, int y, int L) {
    int ow = (XO_W * XH + 15) / 16, oh = (XO_H * XH + 15) / 16;
    int x1 = x - ow / 2 - GLU(2), x2 = x + ow / 2 + GLU(2), y2 = y + L + oh;
    if (x1 < 0 || x2 >= DISP_HOR || y2 >= DISP_VER - GLU(4)) return 0;
    if (y < XM_BAND) return 0;                                         /* never on the lights */
    int support = 0;
    for (int i = 0; i < s_nrects; i++) {
        const lv_area_t * r = &s_rects[i];
        if (x >= r->x1 + GLU(2) && x <= r->x2 - GLU(2) && abs((r->y2 - GLU(3)) - y) <= GLU(5)) { support = 1; continue; }
        if (xm_hit(x1, y, x2, y2, r->x1 - GLU(3), r->y1 - GLU(3), r->x2 + GLU(3), r->y2 + GLU(3))) {
            if (x >= r->x1 && x <= r->x2 && y >= r->y1 && y <= r->y2) continue;      /* the thing it hangs on */
            return 0;
        }
    }
    if (!support) return 0;
    for (int i = 0; i < s_xm_ntops; i++) {                             /* never on a star topper */
        if (!s_xtops[i].used || !s_xtops[i].img) continue;
        lv_area_t t;
        lv_obj_get_coords(s_xtops[i].img, &t);
        if (xm_hit(x1, y, x2, y2, t.x1 - GLU(4), t.y1 - GLU(4), t.x2 + GLU(4), t.y2 + GLU(4))) return 0;
    }
    for (int i = 0; i < XM_ORN_MAX; i++) {                              /* never on each other */
        const xorn_t * o = &s_xorns[i];
        if (i == self || !o->used || o->fall) continue;
        if (xm_hit(x1 - GLU(14), y, x2 + GLU(14), y2, o->sx - ow / 2, o->sy, o->sx + ow / 2, o->sy + o->L + oh)) return 0;
    }
    return 1;
}

static void xm_orn_show(int n, int x, int y, int L, int slot) {
    xorn_t * o = &s_xorns[n];
    if (!o->str) {
        o->str = lv_obj_create(s_overlay);
        lv_obj_remove_style_all(o->str);
        lv_obj_clear_flag(o->str, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_style_bg_opa(o->str, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(o->str, lv_color_hex(0xaaaab4), 0);
    }
    if (!o->img) {
        o->img = lv_img_create(s_overlay);
        lv_obj_clear_flag(o->img, LV_OBJ_FLAG_CLICKABLE);
    }
    lv_img_dsc_t * d = xm_orn(slot);
    if (!d) { o->used = 0; return; }
    lv_img_set_src(o->img, d);
    int ow = (int)d->header.w;
    lv_obj_set_pos(o->str, x, y);
    lv_obj_set_size(o->str, 1, L + 1);
    lv_obj_set_pos(o->img, x - ow / 2, y + L);
    lv_obj_clear_flag(o->str, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(o->img, LV_OBJ_FLAG_HIDDEN);
    o->sx = x; o->sy = y; o->L = L; o->fall = 0; o->vy = 0; o->used = 1;
}

/* Hang one more, somewhere there is something to hang it on. 1 when it worked. */
static int xm_orn_add(void) {
    static const int LEN[3] = { 8, 14, 20 };
    int n = -1;
    for (int i = 0; i < XM_ORN_MAX; i++) if (!s_xorns[i].used) { n = i; break; }
    if (n < 0 || s_nrects == 0) return 0;
    for (int tries = 0; tries < 60; tries++) {
        const lv_area_t * r = &s_rects[xm_rand() % (uint32_t)s_nrects];
        int span = lv_area_get_width(r) - GLU(12);
        if (span <= 0) continue;
        int x = r->x1 + GLU(6) + (int)(xm_rand() % (uint32_t)span);
        int y = r->y2 - GLU(3);
        int L = GLU(LEN[xm_rand() % 3u]);
        if (!xm_orn_fits(-1, x, y, L)) continue;
        int seq = s_xm_orn_seq++;
        int slot = (seq & 1) ? 10 + (seq / 2) % 5 : (seq * 3) % 10;
        xm_orn_show(n, x, y, L, slot);
        return s_xorns[n].used;
    }
    return 0;
}

/* Once a second, and when the screen changes: let go of what has lost its place (at most XM_FALL_MAX
 * at once, the rest wait until one is gone), hang new ones. */
static void xm_orns_sync(void) {
    int falling = 0;                                                  /* at most two at a time: a Toon 1 is too slow for more */
    for (int i = 0; i < XM_ORN_MAX; i++) falling += s_xorns[i].used && s_xorns[i].fall;
    for (int i = 0; i < XM_ORN_MAX && falling < XM_FALL_MAX; i++) {
        xorn_t * o = &s_xorns[i];
        if (!o->used || o->fall) continue;
        if (!xm_orn_fits(i, o->sx, o->sy, o->L)) {
            o->fall = 1; o->vy = GLU(2);
            lv_obj_add_flag(o->str, LV_OBJ_FLAG_HIDDEN);              /* the string lets go */
            falling++;                                                /* the next one waits for the next check */
        }
    }
    int free_slots = 0;
    for (int i = 0; i < XM_ORN_MAX; i++) if (!s_xorns[i].used) free_slots++;
    for (int k = 0; k < free_slots; k++) if (!xm_orn_add()) break;
    s_xm_norns = XM_ORN_MAX;
}

/* A falling ornament: gravity in whole numbers, gone at the bottom of the screen. */
static void xm_orns_fall(void) {
    for (int i = 0; i < XM_ORN_MAX; i++) {
        xorn_t * o = &s_xorns[i];
        if (!o->used || !o->fall) continue;
        o->sy += o->vy;
        if ((s_tick_counter & 1u) == 0u) o->vy += 1;
        lv_obj_t * img = o->img;
        lv_obj_set_y(img, o->sy + o->L);
        if (o->sy + o->L > DISP_VER) {
            lv_obj_add_flag(img, LV_OBJ_FLAG_HIDDEN);
            o->used = 0; o->fall = 0;
        }
    }
}

/* ---- the star toppers: on the first letter of the biggest texts ---- */
static int xm_flat_top(uint32_t ch) {
    return (ch >= 'A' && ch <= 'Z' && ch != 'O' && ch != 'Q' && ch != 'C' && ch != 'G' && ch != 'S') || ch == '1';
}

static void xm_tops_free(void) {
    for (int i = 0; i < XM_TOP_MAX; i++) {
        if (s_xtops[i].img) {
            lv_img_set_src(s_xtops[i].img, &icon_anim_snowflake);
            lv_obj_add_flag(s_xtops[i].img, LV_OBJ_FLAG_HIDDEN);
        }
        xm_img_free(&s_xtops[i].dsc);
        s_xtops[i].used = 0;
    }
    s_xm_ntops = 0;
}

static void xm_tops_place(void) {
    xm_tops_free();
    s_xnlab = 0;
    xm_labels_collect(lv_scr_act(), 0);
    int px[XM_TOP_MAX], py[XM_TOP_MAX], n = 0;
    for (int pass = 0; pass < XM_LABELS && n < XM_TOP_MAX; pass++) {
        int best = -1;
        for (int i = 0; i < s_xnlab; i++) {                /* the biggest letter left */
            xlab_t * l = &s_xlab[i];
            if (!l->ok || !xm_flat_top(l->ch) || l->capH < 10) continue;
            if (l->ch == '1' && l->capH < GLU(30)) continue;      /* a number only when it is big: the clock */
            if (best < 0 || l->capH > s_xlab[best].capH) best = i;
        }
        if (best < 0) break;
        xlab_t * l = &s_xlab[best];
        l->ok = 0;
        int r = l->capH * 22 / 100 + 3, h = l->capH / 2;
        if (r > GLU(11)) r = GLU(11);
        int room = l->top - XM_BAND - 2;                      /* not into the lights */
        int need = h + 2 * r;
        if (room < GLU(14)) continue;
        if (need > room) { h = h * room / need; r = r * room / need; }
        if (r < 4) continue;
        int clash = 0;
        for (int k = 0; k < n; k++) if (abs(px[k] - l->cx) < GLU(30) && abs(py[k] - l->top) < GLU(40)) clash = 1;
        if (clash) continue;
        {   /* not on an ornament, and not on another text, button or picture */
            int tx1 = l->cx - r - 2, tx2 = l->cx + r + 2, ty1 = l->top - h - 2 * r - 2, ty2 = l->top - 2;
            for (int k = 0; k < s_xm_norns && !clash; k++) {
                if (!s_xorns[k].used || s_xorns[k].fall) continue;
                lv_area_t a, b;
                lv_obj_get_coords(s_xorns[k].str, &a);
                lv_obj_get_coords(s_xorns[k].img, &b);
                if (xm_hit(tx1, ty1, tx2, ty2, b.x1, a.y1, b.x2, b.y2)) clash = 1;
            }
            for (int k = 0; k < s_nrects && !clash; k++) {
                const lv_area_t * o = &s_rects[k];
                if (l->cx >= o->x1 && l->cx <= o->x2 && l->top + 2 >= o->y1 && l->top + 2 <= o->y2) continue;   /* its own text */
                if (xm_hit(tx1, ty1, tx2, ty2, o->x1, o->y1, o->x2, o->y2)) clash = 1;
            }
        }
        if (clash) continue;
        xtop_t * t = &s_xtops[n];
        t->dsc = xm_topper(r, h, XM_TOPC[n % XM_TOP_MAX]);
        if (!t->dsc) break;
        if (!t->img) {
            t->img = lv_img_create(s_overlay);
            lv_obj_clear_flag(t->img, LV_OBJ_FLAG_CLICKABLE);
        }
        lv_img_set_src(t->img, t->dsc);
        int w = (int)t->dsc->header.w, ht = (int)t->dsc->header.h;
        lv_obj_set_pos(t->img, l->cx - w / 2, l->top - ht + 1);
        lv_obj_clear_flag(t->img, LV_OBJ_FLAG_HIDDEN);
        t->cx = l->cx;
        t->cy = l->top - ht + 1 + r + 1;
        t->used = 1;
        px[n] = l->cx; py[n] = l->top; n++;
    }
    s_xm_ntops = n;
}

/* ---- the whole set ---- */
static void xm_layout(void) {
    s_xm_scr = lv_scr_act();
    balls_refresh_rects();                                  /* texts, buttons, pictures: s_rects */
    s_xntile = 0;
    xm_tiles_collect(s_xm_scr, 0);
    s_xm_hash = xm_screen_hash();
    xm_tops_place();                                        /* toppers first: the ornaments keep clear of them */
    xm_orns_sync();
    if (s_xspark_img) lv_obj_add_flag(s_xspark_img, LV_OBJ_FLAG_HIDDEN);
}

static void xmas_start(void) {
    for (int i = 0; i < 256; i++) s_xisin[i] = (int16_t)GL_RND(256.0f * sinf(2.0f * (float)M_PI * (float)i / 256.0f));
    for (int i = 0; i < GL_TAB; i++) s_xsin[i] = (int8_t)GL_RND(127.0f * sinf(2.0f * (float)M_PI * (float)i / GL_TAB));
    s_xm_on = 1;
    s_xm_pat = 0;
    s_xm_seed = 12345u;
    xm_lights_build();
    xm_dots_build();
    xm_layout();
    s_xm_next_light = 6000u + xm_rand() % 4000u;
    s_xm_next_twinkle = 3000u + xm_rand() % 6000u;
    s_xm_twinkle_end = 0;
    s_xm_stat_lights = 0;
}

static void xmas_stop(void) {
    s_xm_on = 0;
    for (int i = 0; i < XM_BULBS; i++) if (s_xbulb[i]) lv_obj_add_flag(s_xbulb[i], LV_OBJ_FLAG_HIDDEN);
    for (int s = 0; s < XM_SWAGS; s++) if (s_xrope[s]) lv_obj_add_flag(s_xrope[s], LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < XM_DOTS_MAX; i++) if (s_xdot[i]) lv_obj_add_flag(s_xdot[i], LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < XM_ORN_MAX; i++) {
        if (s_xorns[i].img) { lv_img_set_src(s_xorns[i].img, &icon_anim_snowflake); lv_obj_add_flag(s_xorns[i].img, LV_OBJ_FLAG_HIDDEN); }
        if (s_xorns[i].str) lv_obj_add_flag(s_xorns[i].str, LV_OBJ_FLAG_HIDDEN);
        s_xorns[i].used = 0; s_xorns[i].fall = 0;
    }
    if (s_xspark_img) { lv_img_set_src(s_xspark_img, &icon_anim_snowflake); lv_obj_add_flag(s_xspark_img, LV_OBJ_FLAG_HIDDEN); }
    xm_tops_free();
    for (int i = 0; i < XM_SLOTS; i++) xm_img_free(&s_xorn[i]);
    xm_img_free(&s_xspark);
    s_xm_norns = 0;
}

static void xmas_step(void) {
    if (!s_xm_on) return;
    uint32_t ms = xm_ms();
    /* Another screen: toppers and ornaments are redone. Once a second: toppers when the tiles
     * changed, ornaments always (one that lost its place falls, a new one is hung). */
    if (lv_scr_act() != s_xm_scr) xm_layout();
    else if (s_tick_counter % (1000 / TICK_MS) == 3) {
        uint32_t old = s_xm_hash;
        balls_refresh_rects();
        s_xntile = 0;
        xm_tiles_collect(s_xm_scr, 0);
        if (xm_screen_hash() != old) xm_layout();
        else xm_orns_sync();
    }
    xm_orns_fall();
    xm_dots_step();
    if (ms >= s_xm_next_light) {                             /* lights: one step every 6 to 10 s */
        s_xm_pat++;
        for (int i = 0; i < XM_BULBS; i++) xm_lights_color(i);
        s_xm_next_light = ms + 6000u + xm_rand() % 4000u;
        s_xm_stat_lights++;
    }
    if (s_xm_twinkle_end && ms >= s_xm_twinkle_end) {        /* twinkle over */
        if (s_xspark_img) lv_obj_add_flag(s_xspark_img, LV_OBJ_FLAG_HIDDEN);
        s_xm_twinkle_end = 0;
    }
    if (ms >= s_xm_next_twinkle) {                           /* a twinkle on one topper, about every 10 s */
        if (s_xm_ntops > 0) {
            xtop_t * t = &s_xtops[xm_rand() % (uint32_t)s_xm_ntops];
            lv_img_dsc_t * d = xm_spark();
            if (d) {
                if (!s_xspark_img) {
                    s_xspark_img = lv_img_create(s_overlay);
                    lv_obj_clear_flag(s_xspark_img, LV_OBJ_FLAG_CLICKABLE);
                }
                lv_img_set_src(s_xspark_img, d);
                lv_obj_set_pos(s_xspark_img, t->cx - XSPARK_K, t->cy - XSPARK_K);
                lv_obj_clear_flag(s_xspark_img, LV_OBJ_FLAG_HIDDEN);
                s_xm_twinkle_end = ms + 500u;
            }
        }
        s_xm_next_twinkle = ms + 7000u + xm_rand() % 6000u;
    }
}

/* For tests: what the Christmas set shows now. */
void anim_overlay_xmas_stats(int * ornaments, int * toppers, int * bulbs, int * light_steps) {
    int on = s_xm_on && s_overlay && !lv_obj_has_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
    if (ornaments) { int c = 0; for (int i = 0; on && i < XM_ORN_MAX; i++) c += s_xorns[i].used && !s_xorns[i].fall; *ornaments = c; }
    if (toppers) *toppers = on ? s_xm_ntops : 0;
    if (bulbs) *bulbs = on ? XM_BULBS : 0;
    if (light_steps) *light_steps = s_xm_stat_lights;
}

/* For tests: ornament i's box (string and picture); 0 when there is none. */
int anim_overlay_xmas_orn_box(int i, int box[4]) {
    if (i < 0 || i >= XM_ORN_MAX || !s_xorns[i].used || s_xorns[i].fall) return 0;
    lv_area_t s, b;
    lv_obj_get_coords(s_xorns[i].str, &s);
    lv_obj_get_coords(s_xorns[i].img, &b);
    box[0] = b.x1 < s.x1 ? b.x1 : s.x1; box[2] = b.x2 > s.x2 ? b.x2 : s.x2;
    box[1] = s.y1; box[3] = b.y2;
    return 1;
}

/* For tests: the obstacles the ornaments keep clear of. */
int anim_overlay_xmas_obstacle(int i, int box[4]) {
    if (i < 0 || i >= s_nrects) return 0;
    box[0] = s_rects[i].x1; box[1] = s_rects[i].y1; box[2] = s_rects[i].x2; box[3] = s_rects[i].y2;
    return 1;
}
