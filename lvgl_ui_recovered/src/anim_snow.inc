/* anim_snow.inc - the snow effect's small dots and the snow that stays lying, included by
 * anim_overlay.c after anim_fw.inc. (The big flakes are the overlay's normal snowflakes.)
 *
 * - Many small dots fall to the bottom of the screen.
 * - Where a dot lands on the top of something visible, it now and then stays lying: on a text
 *   (the top of its letters; each line of a text of several lines), a button, a picture, and -
 *   not on the dim screen, where the tiles cannot be seen - the top of a tile. Most dots fall on,
 *   so it keeps snowing. Small text, or a line under another one, only gets a thin layer, no
 *   higher than the room above its letters: it never covers the line above, and when the layer
 *   is full the dots fall on (it does not break up).
 * - A pile grows in small cells and spreads a little to the sides. When a cell gets too high
 *   (a good deal higher than before), the pile breaks up into many small white dots that swirl
 *   down, faster than the normal snow, and out of the screen; a new pile can start there. When
 *   the screen has as much snow as it may have (it must stay readable), no dot sticks.
 * - Once a second the screen is read again: snow on something that moved or went away falls
 *   straight down out of the screen (a thin layer just goes).
 *
 * Cost: one see-through object draws every dot, pile and falling piece; only what changed is
 * marked dirty, and never more than SN_AREAS areas per frame (LVGL redraws the WHOLE screen past
 * 32). The dots move in turn, a batch per tick, each a bigger step. Whole numbers only: a Toon 1
 * has no floating point unit. */

#ifdef TOON1
#define SN_DOTS     40                  /* 4 big flakes take 8 of LVGL's 32 areas; 64 dots stuttered on a Toon 1 (user, 2026-12-18) */
#define SN_BATCH    10                  /* every dot still moves each 4th frame */
#else
#define SN_DOTS     70                  /* 6 big flakes take 12 */
#define SN_BATCH    14
#endif
#define SN_AREAS    26                  /* dirty areas per frame, at most (LVGL keeps 32) */
#define SN_SURF     80                  /* 40 were full before the last tiles of a busy home screen */
#define SN_CELLS    2400                /* pile cells for the whole screen */
#define SN_CELL     GLU(4)              /* a pile cell is this wide */
#define SN_HMAX     GLU(18)             /* a cell this high: the pile breaks up and falls */
#define SN_TOTAL    (DISP_HOR * 8)      /* snow lying on the whole screen, at most (sum of cell heights) */
#ifdef TOON1
#define SN_SPARKS   48                  /* small dots from a broken pile, at the same time (80 stuttered) */
#else
#define SN_SPARKS   140
#endif
#define SN_STICK    3                   /* a landing dot stays lying 1 in SN_STICK times */

typedef struct { int16_t x1, x2, y; uint16_t c0, nc; uint8_t keep, tile, hmax; } sn_surf_t;   /* hmax: its pile at most */
typedef struct { int16_t x, y; int8_t vx; uint8_t vy, sz, used; } sn_spark_t;

static int16_t s_sn_x[SN_DOTS], s_sn_y[SN_DOTS];
static uint8_t s_sn_sp[SN_DOTS], s_sn_sz[SN_DOTS];
static sn_surf_t s_sn_surf[SN_SURF];
static int s_sn_nsurf = 0, s_sn_ncells = 0;
static uint8_t s_sn_h[SN_CELLS];
static sn_spark_t s_sn_spark[SN_SPARKS];
static lv_obj_t * s_sn_cv = NULL;
static lv_obj_t * s_sn_scr = NULL;
static int s_sn_on = 0, s_sn_next = 0, s_sn_total = 0;
static uint32_t s_sn_seed = 99;
static int s_sn_stick = SN_STICK;
/* Paused (Kerst on a Toon 1, while Santa comes by): no new dots at the top, the falling ones fall out
 * and wait above the screen (SN_PARKED: never drawn), none sticks, so the piles stay as they are. */
#define SN_PARKED (-30000)
static int s_sn_pause = 0;
/* Tests */
static int s_sn_slides = 0, s_sn_drops = 0, s_sn_maxh = 0;

static uint32_t sn_rand(void) {
    s_sn_seed = s_sn_seed * 1664525u + 1013904223u;
    return s_sn_seed >> 8;
}

static lv_area_t s_sn_ovf;              /* what did not fit in the frame's areas, as one box */
static int s_sn_has_ovf = 0, s_sn_budget = SN_AREAS;

static void sn_dirty(int x1, int y1, int x2, int y2) {
    if (!s_sn_cv) return;
    if (x2 < 0 || y2 < 0 || x1 >= DISP_HOR || y1 >= DISP_VER) return;
    lv_area_t a = { (lv_coord_t)x1, (lv_coord_t)y1, (lv_coord_t)x2, (lv_coord_t)y2 };
    if (s_frame_areas < s_sn_budget) {
        lv_obj_invalidate_area(s_sn_cv, &a);
        s_frame_areas++;
        return;
    }
    if (!s_sn_has_ovf) { s_sn_ovf = a; s_sn_has_ovf = 1; return; }
    if (a.x1 < s_sn_ovf.x1) s_sn_ovf.x1 = a.x1;
    if (a.y1 < s_sn_ovf.y1) s_sn_ovf.y1 = a.y1;
    if (a.x2 > s_sn_ovf.x2) s_sn_ovf.x2 = a.x2;
    if (a.y2 > s_sn_ovf.y2) s_sn_ovf.y2 = a.y2;
}

/* ---- the things snow can lie on ---- */
static void sn_add_surf_h(int x1, int x2, int y, int tile, int hmax) {
    if (s_sn_nsurf >= SN_SURF || y < GLU(6) || y >= DISP_VER - GLU(4)) return;
    if (x1 < 0) x1 = 0;
    if (x2 >= DISP_HOR) x2 = DISP_HOR - 1;
    int nc = (x2 - x1 + 1) / SN_CELL;
    if (nc < 3) return;
    sn_surf_t * s = &s_sn_surf[s_sn_nsurf++];
    s->x1 = (int16_t)x1; s->x2 = (int16_t)(x1 + nc * SN_CELL - 1); s->y = (int16_t)y;
    s->nc = (uint16_t)nc; s->c0 = 0; s->keep = 0; s->tile = (uint8_t)tile;
    s->hmax = (uint8_t)(hmax < SN_HMAX ? hmax : SN_HMAX);
}

static void sn_add_surf(int x1, int x2, int y, int tile) { sn_add_surf_h(x1, x2, y, tile, SN_HMAX); }

/* ---- where a picture really has ink: its empty edges carry no snow ---- */
typedef struct { const void * src; const uint8_t * data; int16_t top, x1, x2; } sn_ink_t;
static sn_ink_t s_sn_ink[24];
static int s_sn_nink = 0, s_sn_inkrr = 0;

/* Top ink row of a picture, and the ink columns in the top quarter of the ink. 0 when the
 * picture's format is not one we read (then its box is used). Read once per picture. */
static int sn_img_ink(const lv_img_dsc_t * d, int * top, int * x1, int * x2) {
    for (int i = 0; i < s_sn_nink; i++)
        if (s_sn_ink[i].src == d && s_sn_ink[i].data == d->data) {
            if (s_sn_ink[i].top < 0) return 0;
            *top = s_sn_ink[i].top; *x1 = s_sn_ink[i].x1; *x2 = s_sn_ink[i].x2;
            return 1;
        }
    int w = d->header.w, h = d->header.h, bpp = 0, aofs = 0;
    if (d->header.cf == LV_IMG_CF_ALPHA_8BIT) { bpp = 1; aofs = 0; }
    else if (d->header.cf == LV_IMG_CF_TRUE_COLOR_ALPHA) { bpp = LV_IMG_PX_SIZE_ALPHA_BYTE; aofs = bpp - 1; }
    int t = -1, a1 = w, a2 = -1;
    if (bpp && d->data && d->data_size >= (uint32_t)(w * h * bpp)) {
        for (int y = 0; y < h && t < 0; y++)
            for (int x = 0; x < w; x++)
                if (d->data[(y * w + x) * bpp + aofs] > 96) { t = y; break; }
        if (t >= 0) {
            int band = t + (h - t) / 4 + 1;
            for (int y = t; y < band && y < h; y++)
                for (int x = 0; x < w; x++)
                    if (d->data[(y * w + x) * bpp + aofs] > 96) { if (x < a1) a1 = x; if (x > a2) a2 = x; }
        }
    }
    {
        int n = (int)(sizeof s_sn_ink / sizeof s_sn_ink[0]);
        sn_ink_t * c = s_sn_nink < n ? &s_sn_ink[s_sn_nink++] : &s_sn_ink[s_sn_inkrr++ % n];
        c->src = d; c->data = d->data; c->top = (int16_t)t; c->x1 = (int16_t)a1; c->x2 = (int16_t)a2;
    }
    if (t < 0) return 0;
    *top = t; *x1 = a1; *x2 = a2;
    return 1;
}

/* The top of a picture object as it is drawn (zoomed around its pivot). */
static void sn_img_surface(lv_obj_t * o, const lv_area_t * a) {
    const void * src = lv_img_get_src(o);
    int t, i1, i2;
    if (src && lv_img_src_get_type(src) == LV_IMG_SRC_VARIABLE &&
        sn_img_ink((const lv_img_dsc_t *)src, &t, &i1, &i2)) {
        int z = lv_img_get_zoom(o);
        lv_point_t pv;
        lv_img_get_pivot(o, &pv);
        int y = a->y1 + pv.y + (t - pv.y) * z / 256;
        int x1 = a->x1 + pv.x + (i1 - pv.x) * z / 256, x2 = a->x1 + pv.x + (i2 - pv.x) * z / 256;
        if (x2 - x1 >= GLU(12)) sn_add_surf(x1 + GLU(1), x2 - GLU(1), y, 0);
        return;
    }
    sn_add_surf(a->x1 + GLU(3), a->x2 - GLU(3), a->y1, 0);
}

static void sn_collect(lv_obj_t * parent, int depth, int dim) {
    uint32_t n = lv_obj_get_child_cnt(parent);
    for (uint32_t i = 0; i < n && s_sn_nsurf < SN_SURF; i++) {
        lv_obj_t * o = lv_obj_get_child(parent, i);
        if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) || o == s_overlay) continue;
        lv_area_t a;
        lv_obj_get_coords(o, &a);
        int w = lv_area_get_width(&a), h = lv_area_get_height(&a);
        if (lv_obj_check_type(o, &lv_label_class)) {
            const char * t = lv_label_get_text(o);
            const lv_font_t * f = lv_obj_get_style_text_font(o, LV_PART_MAIN);
            if (!t || !t[0] || !f) continue;
            lv_font_glyph_dsc_t g;                               /* the top of a digit or capital */
            int cap = lv_font_get_glyph_dsc(f, &g, '0', 0) ? g.box_h : f->line_height * 7 / 10;
            if (cap < GLU(8)) continue;
            lv_area_t c;
            lv_obj_get_content_coords(o, &c);
            int cw = lv_area_get_width(&c), lh = f->line_height;
            int ls = lv_obj_get_style_text_line_space(o, LV_PART_MAIN);
            int multi = strchr(t, '\n') != NULL;
            /* big text on one line: a full pile; smaller text or lines under each other: a thin layer,
             * the room above the letters (and half the descenders of a line above) */
            int hmax = SN_HMAX;
            if (multi || cap < GLU(12)) {
                hmax = (lh - f->base_line - cap) + ls + f->base_line / 2;
                if (hmax < GLU(3)) hmax = GLU(3);
                if (hmax > GLU(8)) hmax = GLU(8);
            }
            lv_text_align_t al = lv_obj_get_style_text_align(o, LV_PART_MAIN);
            const char * p = t;
            for (int line = 0; line < 8; line++) {               /* each line its own surface */
                const char * e = strchr(p, '\n');
                int len = e ? (int)(e - p) : (int)strlen(p);
                int y0 = c.y1 + line * (lh + ls);
                if (y0 + lh > c.y2 + 1 && line > 0) break;       /* clipped off the label */
                if (len > 0) {
                    char buf[96];
                    if (len > (int)sizeof buf - 1) len = (int)sizeof buf - 1;
                    memcpy(buf, p, (size_t)len);
                    buf[len] = 0;
                    lv_point_t sz;
                    lv_txt_get_size(&sz, buf, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
                    int w = sz.x < cw ? sz.x : cw, x0 = c.x1;
                    if (al == LV_TEXT_ALIGN_CENTER) x0 += (cw - w) / 2;
                    else if (al == LV_TEXT_ALIGN_RIGHT) x0 += cw - w;
                    sn_add_surf_h(x0 + GLU(2), x0 + w - GLU(2), y0 + (lh - f->base_line) - cap, 0, hmax);
                }
                if (!e) break;
                p = e + 1;
            }
        } else if (lv_obj_check_type(o, &lv_img_class)) {
            if (w >= GLU(24) && w < DISP_HOR / 2) sn_img_surface(o, &a);
        } else if (lv_obj_check_type(o, &lv_switch_class) ||
                   (lv_obj_check_type(o, &lv_btn_class) && w < DISP_HOR / 3 && h < GLU(100))) {
            if (w >= GLU(24) && w < DISP_HOR / 2) sn_add_surf(a.x1 + GLU(3), a.x2 - GLU(3), a.y1, 0);
        } else {
            int tile = w >= GLU(100) && h >= GLU(50) && w < DISP_HOR * 8 / 10;
            if (tile && !dim && lv_obj_get_style_bg_opa(o, LV_PART_MAIN) > LV_OPA_50) sn_add_surf(a.x1 + GLU(8), a.x2 - GLU(8), a.y1, 1);
            if (depth < 5) sn_collect(o, depth + 1, dim);
        }
    }
}

/* ---- a broken pile: many small dots that swirl down fast ---- */
/* Spray the snow of a box (x, y, w, h) as dots, spread over the box. dir: sideways push, or 0. */
static void sn_spray(int x, int y, int w, int h, int dir) {
    int n = w * h / (GLU(12) * GLU(4));
    if (n < 2) n = 2;
    int sz = GLU(2) < 2 ? 2 : GLU(2);
    for (int i = 0; i < SN_SPARKS && n > 0; i++) {
        sn_spark_t * p = &s_sn_spark[i];
        if (p->used) continue;
        p->x = (int16_t)(x + (int)(sn_rand() % (uint32_t)(w > 0 ? w : 1)));
        p->y = (int16_t)(y + (int)(sn_rand() % (uint32_t)(h > 0 ? h : 1)) - sz);
        p->vx = (int8_t)(dir * (1 + (int)(sn_rand() % 2u)));
        p->vy = (uint8_t)(GLU(2) + sn_rand() % (uint32_t)(GLU(3) + 1));
        p->sz = (uint8_t)sz; p->used = 1;
        n--;
    }
}

/* Let the snow of surface s go, in a few pieces. slide: sideways first. */
static void sn_release(sn_surf_t * s, int slide) {
    int per = s->nc / 4 + 1, dir = (sn_rand() & 1u) ? 1 : -1;
    for (int c = 0; c < s->nc; c += per) {
        int top = 0, any = 0;
        for (int k = c; k < c + per && k < s->nc; k++) {
            int h = s_sn_h[s->c0 + k];
            if (h > top) top = h;
            any += h;
            s_sn_total -= h;
            s_sn_h[s->c0 + k] = 0;
        }
        if (!any) continue;
        int x = s->x1 + c * SN_CELL, w = per * SN_CELL;
        if (x + w > s->x2 + 1) w = s->x2 + 1 - x;
        sn_dirty(x, s->y - top, x + w - 1, s->y - 1);
        sn_spray(x, s->y - top, w, top, slide ? dir : 0);
    }
    if (s_sn_total < 0) s_sn_total = 0;
    if (slide) s_sn_slides++; else s_sn_drops++;
}

static void sn_sparks_step(void) {
    for (int i = 0; i < SN_SPARKS; i++) {
        sn_spark_t * p = &s_sn_spark[i];
        if (!p->used) continue;
        int ox = p->x, oy = p->y, z = p->sz;
        int vx = p->vx + (int)(sn_rand() % 3u) - 1;                 /* swirl */
        int lim = GLU(3) < 2 ? 2 : GLU(3);
        if (vx > lim) vx = lim;
        if (vx < -lim) vx = -lim;
        p->vx = (int8_t)vx;
        p->x = (int16_t)(ox + vx);
        if (p->vy < GLU(7)) p->vy++;                                /* faster and faster, up to a limit */
        p->y = (int16_t)(oy + p->vy);
        sn_dirty(ox < p->x ? ox : p->x, oy, (ox > p->x ? ox : p->x) + z - 1, p->y + z - 1);
        if (p->y >= DISP_VER || p->x < -z || p->x >= DISP_HOR) p->used = 0;
    }
}

/* ---- read the screen again; keep the snow of what is still there ---- */
static void sn_surfaces_sync(void) {
    sn_surf_t old[SN_SURF];
    uint8_t oldh[SN_CELLS];
    int nold = s_sn_nsurf;
    memcpy(old, s_sn_surf, sizeof(sn_surf_t) * (size_t)nold);
    memcpy(oldh, s_sn_h, (size_t)s_sn_ncells);
    s_sn_nsurf = 0;
    if (lv_scr_act() != s_sn_scr) s_sn_nink = 0;              /* a new screen: read its pictures again */
    s_sn_scr = lv_scr_act();
    int dim = ui_is_dimmed();
    sn_collect(s_sn_scr, 0, dim);
    int nc = 0;
    for (int i = 0; i < s_sn_nsurf; i++) {                      /* cells for the new list */
        sn_surf_t * s = &s_sn_surf[i];
        if (nc + s->nc > SN_CELLS) { s_sn_nsurf = i; break; }
        s->c0 = (uint16_t)nc;
        nc += s->nc;
    }
    s_sn_ncells = nc;
    memset(s_sn_h, 0, (size_t)nc);
    for (int j = 0; j < nold; j++) {                            /* the same thing again: keep its snow */
        sn_surf_t * o = &old[j];
        int kept = 0;
        for (int i = 0; i < s_sn_nsurf && !kept; i++) {
            sn_surf_t * s = &s_sn_surf[i];
            /* the same thing (a picture whose frames change a little counts as the same) */
            if (s->keep || abs(s->x1 - o->x1) > GLU(4) || abs(s->x2 - o->x2) > GLU(4) || abs(s->y - o->y) > GLU(3)) continue;
            s->y = o->y;                                        /* stay where the snow already lies */
            memcpy(&s_sn_h[s->c0], &oldh[o->c0], (size_t)(s->nc < o->nc ? s->nc : o->nc));
            s->keep = 1;
            kept = 1;
        }
        if (!kept) {                                            /* gone or moved: its snow falls */
            int any = 0;
            for (int k = 0; k < o->nc; k++) any |= oldh[o->c0 + k];
            if (any && o->hmax < SN_HMAX) {
                /* a thin layer (small text, a time or a value that changes often): it just goes, no
                 * falling pieces; those were still swirling seconds later (a check 5 s after waking) */
                sn_dirty(o->x1, o->y - o->hmax, o->x2, o->y - 1);
            } else if (any) {
                int per = o->nc / 4 + 1;
                for (int c = 0; c < o->nc; c += per) {
                    int top = 0, sum = 0;
                    for (int k = c; k < c + per && k < o->nc; k++) {
                        int h = oldh[o->c0 + k];
                        if (h > top) top = h;
                        sum += h;
                    }
                    if (!sum) continue;
                    int x = o->x1 + c * SN_CELL, w = per * SN_CELL;
                    if (x + w > o->x2 + 1) w = o->x2 + 1 - x;
                    sn_dirty(x, o->y - top, x + w - 1, o->y - 1);
                    sn_spray(x, o->y - top, w, top, 0);
                }
                s_sn_drops++;
            }
        }
    }
    s_sn_total = 0;
    for (int i = 0; i < s_sn_ncells; i++) s_sn_total += s_sn_h[i];
    for (int i = 0; i < s_sn_nsurf; i++) s_sn_surf[i].keep = 0;
}

/* ---- a dot lands ---- */
static int sn_land(int x, int oy, int ny) {
    for (int i = 0; i < s_sn_nsurf; i++) {
        sn_surf_t * s = &s_sn_surf[i];
        if (x < s->x1 || x > s->x2) continue;
        int c = (x - s->x1) / SN_CELL;
        int ytop = s->y - s_sn_h[s->c0 + c];
        if (!(oy < ytop && ny >= ytop)) continue;
        if (sn_rand() % (uint32_t)s_sn_stick) return 0;        /* most fall on */
        if (s_sn_total >= SN_TOTAL) return 0;                  /* enough snow lying: keep it readable */
        if (s->hmax < SN_HMAX && s_sn_h[s->c0 + c] + 2 > s->hmax) return 0;   /* a thin layer that is full */
        uint8_t * h = &s_sn_h[s->c0];
        /* A dot lands as a small heap: the cell gets the most, its neighbours a little. Then the
         * heap settles (a cell is never more than 2 px above its neighbour), so the snow lies as
         * one layer and not as loose stripes. */
        h[c] = (uint8_t)(h[c] + 2);
        int add = 2;
        for (int d = 1; d <= 2; d++) {                           /* and two cells on each side */
            if (c - d >= 0) { h[c - d]++; add++; }
            if (c + d < s->nc) { h[c + d]++; add++; }
        }
        int lo = c - 5 < 0 ? 0 : c - 5, hi = c + 5 >= s->nc ? s->nc - 1 : c + 5;
        for (int pass = 0; pass < 3; pass++)
            for (int k = lo; k < hi; k++) {
                if (h[k] > h[k + 1] + 2) { h[k]--; h[k + 1]++; }
                else if (h[k + 1] > h[k] + 2) { h[k + 1]--; h[k]++; }
            }
        if (s->hmax < SN_HMAX)                                   /* a thin layer: never above its room */
            for (int k = lo; k <= hi; k++)
                if (h[k] > s->hmax) { add -= h[k] - s->hmax; h[k] = s->hmax; }
        s_sn_total += add;
        int top = 0;
        for (int k = lo; k <= hi; k++) if (h[k] > top) top = h[k];
        if (top > s_sn_maxh) s_sn_maxh = top;
        sn_dirty(s->x1 + lo * SN_CELL, s->y - top, s->x1 + (hi + 1) * SN_CELL - 1, s->y - 1);
        if (s->hmax >= SN_HMAX && top >= SN_HMAX) sn_release(s, 1);   /* a thin layer never breaks up */
        return 1;
    }
    return 0;
}

static void sn_dot_new(int i, int top) {
    s_sn_x[i] = (int16_t)(2 + sn_rand() % (uint32_t)(DISP_HOR - 4));
    s_sn_y[i] = (int16_t)(top ? -2 - (int)(sn_rand() % 30u) : (int)(sn_rand() % (uint32_t)DISP_VER));
    s_sn_sp[i] = (uint8_t)(1 + sn_rand() % 3u);
    s_sn_sz[i] = (uint8_t)(GLU(2) + (int)(sn_rand() % 2u));
    if (s_sn_sz[i] < 2) s_sn_sz[i] = 2;
}

static void sn_draw_cb(lv_event_t * e) {
    lv_draw_ctx_t * ctx = lv_event_get_draw_ctx(e);
    const lv_area_t * clip = ctx->clip_area;
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_opa = LV_OPA_COVER;
    d.bg_color = lv_color_hex(0xebf0ff);
    for (int i = 0; i < SN_DOTS; i++) {
        int x = s_sn_x[i], y = s_sn_y[i], z = s_sn_sz[i];
        if (x > clip->x2 || x + z - 1 < clip->x1 || y > clip->y2 || y + z - 1 < clip->y1) continue;
        lv_area_t a = { (lv_coord_t)x, (lv_coord_t)y, (lv_coord_t)(x + z - 1), (lv_coord_t)(y + z - 1) };
        lv_draw_rect(ctx, &d, &a);
    }
    d.bg_color = lv_color_hex(0xf4f8ff);
    for (int i = 0; i < s_sn_nsurf; i++) {
        sn_surf_t * s = &s_sn_surf[i];
        if (s->x1 > clip->x2 || s->x2 < clip->x1 || s->y - SN_HMAX > clip->y2 || s->y - 1 < clip->y1) continue;
        for (int c = 0; c < s->nc; c++) {
            int h = s_sn_h[s->c0 + c];
            if (!h) continue;
            int x = s->x1 + c * SN_CELL;
            lv_area_t a = { (lv_coord_t)x, (lv_coord_t)(s->y - h), (lv_coord_t)(x + SN_CELL - 1), (lv_coord_t)(s->y - 1) };
            lv_draw_rect(ctx, &d, &a);
        }
    }
    for (int i = 0; i < SN_SPARKS; i++) {
        sn_spark_t * p = &s_sn_spark[i];
        if (!p->used) continue;
        if (p->x > clip->x2 || p->x + p->sz - 1 < clip->x1 || p->y > clip->y2 || p->y + p->sz - 1 < clip->y1) continue;
        lv_area_t a = { p->x, p->y, (lv_coord_t)(p->x + p->sz - 1), (lv_coord_t)(p->y + p->sz - 1) };
        lv_draw_rect(ctx, &d, &a);
    }
}

/* Pause the falling snow (1) or let it snow again (0); the piles stay. The dots come back from up to a
 * screen height above the top, so the snow thickens over a few seconds (all at the top at once fell as
 * one band: not like snow). */
static void sn_pause(int on) {
    s_sn_pause = on;
    if (!on)
        for (int i = 0; i < SN_DOTS; i++)
            if (s_sn_y[i] <= SN_PARKED) {
                sn_dot_new(i, 1);
                s_sn_y[i] = (int16_t)(-2 - (int)(sn_rand() % (uint32_t)DISP_VER));
            }
}

/* Dots still falling (0 when the snow is off). */
static int sn_dots_falling(void) {
    int n = 0;
    if (s_sn_on)
        for (int i = 0; i < SN_DOTS; i++) n += s_sn_y[i] > SN_PARKED;
    return n;
}

int anim_overlay_snow_falling(void) { return sn_dots_falling(); }

static void sn_start(void) {
    s_sn_on = 1;
    s_sn_pause = 0;
    s_sn_seed = 99u + s_tick_counter;
    s_sn_stick = SN_STICK;
    s_sn_nsurf = s_sn_ncells = 0; s_sn_total = 0; s_sn_next = 0;
    s_sn_slides = s_sn_drops = s_sn_maxh = 0;
    s_sn_nink = 0;
    memset(s_sn_spark, 0, sizeof s_sn_spark);
    for (int i = 0; i < SN_DOTS; i++) sn_dot_new(i, 0);
    if (!s_sn_cv) {
        s_sn_cv = lv_obj_create(s_overlay);
        lv_obj_remove_style_all(s_sn_cv);
        lv_obj_clear_flag(s_sn_cv, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(s_sn_cv, DISP_HOR, DISP_VER);
        lv_obj_set_pos(s_sn_cv, 0, 0);
        lv_obj_add_event_cb(s_sn_cv, sn_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    }
    sn_surfaces_sync();
    lv_obj_invalidate(s_sn_cv);
}

static void sn_stop(void) {
    s_sn_on = 0;
    s_sn_nsurf = s_sn_ncells = 0; s_sn_total = 0;
    memset(s_sn_spark, 0, sizeof s_sn_spark);
    if (s_sn_cv) { lv_obj_del(s_sn_cv); s_sn_cv = NULL; }
}

static void sn_step(void) {
    if (!s_sn_on) return;
    /* LVGL keeps 32 dirty areas; each moving big flake takes two. The snow gets what is left. */
    int flakes = 0;
    for (int i = 0; i < MAX_PARTICLES; i++) flakes += s_particles[i].active;
    s_sn_budget = 30 - 2 * flakes - sa_dirty_areas();        /* and what Santa marks (anim_santa.inc) */
    if (s_sn_budget > SN_AREAS) s_sn_budget = SN_AREAS;
    if (s_sn_budget < 2) s_sn_budget = 2;
    s_sn_budget--;                                          /* one is kept for the box of the rest */
    s_sn_has_ovf = 0;
    /* Another screen, dimmed or not, or once a second: read the screen again */
    if (lv_scr_act() != s_sn_scr || s_tick_counter % (1000 / TICK_MS) == 5) sn_surfaces_sync();
    sn_sparks_step();
    int every = (SN_DOTS + SN_BATCH - 1) / SN_BATCH;
    for (int n = 0; n < SN_BATCH; n++) {
        int i = s_sn_next;
        s_sn_next = (s_sn_next + 1) % SN_DOTS;
        int ox = s_sn_x[i], oy = s_sn_y[i], z = s_sn_sz[i];
        if (oy <= SN_PARKED) continue;                      /* paused: waits above the screen */
        int ny = oy + s_sn_sp[i] * every * TICK_MS / 35;
        int nx = ox + (int)(sn_rand() % 3u) - 1;
        int landed = s_sn_pause ? 0 : sn_land(nx + z / 2, oy + z, ny + z);
        s_sn_x[i] = (int16_t)nx; s_sn_y[i] = (int16_t)ny;
        sn_dirty(ox < nx ? ox : nx, oy, (ox > nx ? ox : nx) + z - 1, ny + z - 1);
        if (s_sn_pause && ny > DISP_VER) s_sn_y[i] = (int16_t)SN_PARKED;
        else if (landed || ny > DISP_VER) sn_dot_new(i, 1);
    }
    if (s_sn_has_ovf) { lv_obj_invalidate_area(s_sn_cv, &s_sn_ovf); s_frame_areas++; s_sn_has_ovf = 0; }
}

/* Tests: what lies on the screen now; and every landing dot sticks (n = 1), or 1 in n (normal: SN_STICK). */
void anim_overlay_snow_stats(int * cells, int * maxh, int * slides, int * drops, int * pieces) {
    int c = 0, m = 0, p = 0;
    for (int i = 0; s_sn_on && i < s_sn_ncells; i++) { if (s_sn_h[i]) c++; if (s_sn_h[i] > m) m = s_sn_h[i]; }
    for (int i = 0; i < SN_SPARKS; i++) p += s_sn_spark[i].used;
    if (cells) *cells = c;
    if (maxh) *maxh = m;
    if (slides) *slides = s_sn_slides;
    if (drops) *drops = s_sn_drops;
    if (pieces) *pieces = p;
}
void anim_overlay_snow_stick(int one_in) { s_sn_stick = one_in < 1 ? 1 : one_in; }
int anim_overlay_snow_hmax(void) { return SN_HMAX; }
/* Tests: surface i that carries snow (x1, y, x2, 1 for a tile); 0 past the end. */
int anim_overlay_snow_surface(int i, int box[4]) {
    int k = 0;
    for (int s = 0; s < s_sn_nsurf; s++) {
        int any = 0;
        for (int c = 0; c < s_sn_surf[s].nc; c++) any |= s_sn_h[s_sn_surf[s].c0 + c];
        if (!any) continue;
        if (k++ == i) { box[0] = s_sn_surf[s].x1; box[1] = s_sn_surf[s].y; box[2] = s_sn_surf[s].x2; box[3] = s_sn_surf[s].tile; return 1; }
    }
    return 0;
}
