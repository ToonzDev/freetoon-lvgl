/* cam_pic.c - see cam_pic.h. */
#include "cam_pic.h"
#include "lvgl/src/extra/libs/sjpg/tjpgd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void cam_pic_fit(int sw, int sh, int w, int h, int * ow, int * oh, int * cx, int * cy, int * cw, int * ch) {
    long a = (long)sw * h, b = (long)sh * w;         /* a > b: the picture is wider than the room */
    *cx = *cy = 0; *cw = sw; *ch = sh; *ow = w; *oh = h;
    long less = a < b ? a : b, more = a < b ? b : a;
    if (less * 3 >= more * 2) {                      /* fill the room */
        if (a > b) { *cw = (int)(b / h); if (*cw < 1) *cw = 1; *cx = (sw - *cw) / 2; }
        else       { *ch = (int)(a / w); if (*ch < 1) *ch = 1; *cy = (sh - *ch) / 2; }
    } else if (a > b) { *oh = (int)(b / sw); if (*oh < 1) *oh = 1; }
    else              { *ow = (int)(a / sh); if (*ow < 1) *ow = 1; }
}

typedef struct { FILE * f; uint8_t * rgb; int w, h; int light, dither; } dev_t_;   /* light: 256 = as it is */

/* One pixel of the result, 0..255 per colour. */
static inline void put(const dev_t_ * d, cam_pic_t * o, int x, int y, int r, int g, int b) {
    if (d->light != 256) { r = r * d->light >> 8; g = g * d->light >> 8; b = b * d->light >> 8; }
#if LV_COLOR_DEPTH == 16
    if (d->dither) {                                 /* 5, 6 and 5 bits stay: spread what is cut off over the pixels around */
        static const uint8_t M[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };
        int m = M[y & 3][x & 3];
        r += m >> 1; g += m >> 2; b += m >> 1;
        if (r > 255) r = 255;
        if (g > 255) g = 255;
        if (b > 255) b = 255;
    }
#endif
    o->px[y * o->w + x] = lv_color_make((uint8_t)r, (uint8_t)g, (uint8_t)b);
}

static size_t jin(JDEC * jd, uint8_t * buf, size_t n) {
    dev_t_ * d = jd->device;
    if (buf) return fread(buf, 1, n, d->f);
    return fseek(d->f, (long)n, SEEK_CUR) == 0 ? n : 0;
}
static int jout(JDEC * jd, void * bitmap, JRECT * r) {
    dev_t_ * d = jd->device;
    const uint8_t * s = bitmap;
    int n = r->right - r->left + 1;                  /* pixels in a row of this block */
    for (int y = r->top; y <= r->bottom; y++, s += n * 3) {
        if (y >= d->h || r->left >= d->w) continue;
        int m = r->left + n > d->w ? d->w - r->left : n;
        memcpy(d->rgb + ((size_t)y * d->w + r->left) * 3, s, (size_t)m * 3);
    }
    return 1;
}

/* The average of the block of source pixels under each new one: for a large step down. */
static void shrink(const dev_t_ * d, int cx, int cy, int cw, int ch, cam_pic_t * o) {
    for (int y = 0; y < o->h; y++) {
        int y0 = cy + y * ch / o->h, y1 = cy + (y + 1) * ch / o->h;
        if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < o->w; x++) {
            int x0 = cx + x * cw / o->w, x1 = cx + (x + 1) * cw / o->w, c[3] = { 0, 0, 0 };
            if (x1 <= x0) x1 = x0 + 1;
            for (int j = y0; j < y1; j++) {
                const uint8_t * s = d->rgb + ((size_t)j * d->w + x0) * 3;
                for (int i = x0; i < x1; i++, s += 3) { c[0] += s[0]; c[1] += s[1]; c[2] += s[2]; }
            }
            int n = (y1 - y0) * (x1 - x0);
            put(d, o, x, y, c[0] / n, c[1] / n, c[2] / n);
        }
    }
}

/* Between the four nearest source pixels: for a small step down, and for a step up. Positions in 1/256 pixel. */
static void smooth(const dev_t_ * d, int cx, int cy, int cw, int ch, cam_pic_t * o) {
    for (int y = 0; y < o->h; y++) {
        int fy = (int)((long)(2 * y + 1) * ch * 128 / o->h) - 128;
        if (fy < 0) fy = 0;
        if (fy > (ch - 1) * 256) fy = (ch - 1) * 256;
        int ya = cy + fy / 256, yb = ya + (fy / 256 < ch - 1), wy = fy & 255;
        const uint8_t * ra = d->rgb + (size_t)ya * d->w * 3, * rb = d->rgb + (size_t)yb * d->w * 3;
        for (int x = 0; x < o->w; x++) {
            int fx = (int)((long)(2 * x + 1) * cw * 128 / o->w) - 128;
            if (fx < 0) fx = 0;
            if (fx > (cw - 1) * 256) fx = (cw - 1) * 256;
            int xa = (cx + fx / 256) * 3, xb = xa + (fx / 256 < cw - 1 ? 3 : 0), wx = fx & 255, c[3];
            for (int i = 0; i < 3; i++) {
                int t = ra[xa + i] * (256 - wx) + ra[xb + i] * wx, u = rb[xa + i] * (256 - wx) + rb[xb + i] * wx;
                c[i] = (t * (256 - wy) + u * wy + 32768) >> 16;
            }
            put(d, o, x, y, c[0], c[1], c[2]);
        }
    }
}

/* The part of a sw x sh picture that fills w x h, whatever it cuts off. */
static void cover(int sw, int sh, int w, int h, int * cx, int * cy, int * cw, int * ch) {
    long a = (long)sw * h, b = (long)sh * w;
    *cw = a > b ? (int)(b / h) : sw;
    *ch = a > b ? sh : (int)(a / w);
    if (*cw < 1) *cw = 1;
    if (*ch < 1) *ch = 1;
    *cx = (sw - *cw) / 2;
    *cy = (sh - *ch) / 2;
}

/* How much light may stay (of 256) so that all but the lightest 5 % of the shown part is no lighter than cap. */
static int light_for(const dev_t_ * d, int cx, int cy, int cw, int ch, int cap, int max_pct) {
    int hist[256] = { 0 }, n = 0, over = 0, v = 255, most = max_pct * 256 / 100;
    for (int y = cy; y < cy + ch; y += 4) {
        const uint8_t * s = d->rgb + ((size_t)y * d->w + cx) * 3;
        for (int x = 0; x < cw; x += 4, s += 12) { hist[(s[0] * 77 + s[1] * 150 + s[2] * 29) >> 8]++; n++; }
    }
    while (v > 0 && (over += hist[v]) <= n / 20) v--;
    int l = v > 0 ? cap * 256 / v : most;
    return l > most ? most : l;
}

static int load(const char * path, int w, int h, int wall, int cap, int max_pct, cam_pic_t * out) {
    JDEC jd;
    dev_t_ d = { 0 };
    d.light = 256;
    int rc = -1, ow, oh, cx, cy, cw, ch, s = 0;
    memset(out, 0, sizeof *out);
    if (w < 8 || h < 8) return -1;
    void * work = malloc(4096);
    d.f = work ? fopen(path, "rb") : NULL;
    if (!d.f) { free(work); return -1; }
    if (jd_prepare(&jd, jin, work, 4096, &d) != JDR_OK || jd.width < 8 || jd.height < 8) goto done;
    /* the decoder can halve the picture up to three times, which saves most of the work: as far as it stays large enough */
    ow = w; oh = h;
    if (wall) cover(jd.width, jd.height, w, h, &cx, &cy, &cw, &ch);
    else      cam_pic_fit(jd.width, jd.height, w, h, &ow, &oh, &cx, &cy, &cw, &ch);
    while (s < 3 && (cw >> (s + 1)) >= ow && (ch >> (s + 1)) >= oh) s++;
    d.w = jd.width >> s;
    d.h = jd.height >> s;
    d.rgb = calloc((size_t)d.w * d.h, 3);
    if (!d.rgb || jd_decomp(&jd, jout, (uint8_t)s) != JDR_OK) goto done;
    if (wall) {
        cover(d.w, d.h, w, h, &cx, &cy, &cw, &ch);
        d.light = light_for(&d, cx, cy, cw, ch, cap, max_pct);
        d.dither = 1;
    } else cam_pic_fit(d.w, d.h, w, h, &ow, &oh, &cx, &cy, &cw, &ch);
    out->px = malloc((size_t)ow * oh * sizeof(lv_color_t));
    if (!out->px) goto done;
    out->w = ow;
    out->h = oh;
    if (cw >= 2 * ow && ch >= 2 * oh) shrink(&d, cx, cy, cw, ch, out);
    else                              smooth(&d, cx, cy, cw, ch, out);
    rc = 0;
done:
    fclose(d.f);
    free(d.rgb);
    free(work);
    return rc;
}

int cam_pic_load(const char * path, int w, int h, cam_pic_t * out) { return load(path, w, h, 0, 0, 0, out); }
int cam_pic_load_wall(const char * path, int w, int h, int cap, int max_pct, cam_pic_t * out) {
    return load(path, w, h, 1, cap, max_pct, out);
}

static lv_color_t mix(uint32_t a, uint32_t b, int part, int full) {
    if (full < 1) full = 1;
    int c[3];
    for (int i = 0; i < 3; i++) {
        int x = (a >> (16 - 8 * i)) & 255, y = (b >> (16 - 8 * i)) & 255;
        c[i] = x + (y - x) * part / full;
    }
    return lv_color_make(c[0], c[1], c[2]);
}

void cam_pic_round(cam_pic_t * p, int radius, uint32_t top, uint32_t bottom, int y0, int full) {
    int r = radius;
    if (!p->px) return;
    if (r > p->w / 2) r = p->w / 2;
    if (r > p->h / 2) r = p->h / 2;
    for (int y = 0; y < r; y++)
        for (int x = 0; x < r; x++) {
            int in = 0;                              /* of 16 points in this pixel, how many are inside the arc */
            for (int k = 0; k < 16; k++) {
                int dx = 8 * r - (8 * x + 2 * (k & 3) + 1), dy = 8 * r - (8 * y + 2 * (k >> 2) + 1);
                in += dx * dx + dy * dy <= 64 * r * r;
            }
            if (in == 16) continue;
            for (int q = 0; q < 4; q++) {
                int px = q & 1 ? p->w - 1 - x : x, py = q & 2 ? p->h - 1 - y : y;
                lv_color_t * c = &p->px[py * p->w + px];
                *c = lv_color_mix(*c, mix(top, bottom, y0 + py, full), (uint8_t)(in * 255 / 16));
            }
        }
}
