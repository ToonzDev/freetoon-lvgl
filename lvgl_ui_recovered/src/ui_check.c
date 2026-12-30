/* ui_check.c -- layout checker for the simulator (not built for the Toons).
 *
 * ui_check_run(root, name) walks the object tree of a screen, after layout,
 * and prints one line per finding:
 *
 *   [check] <screen> <kind> "<text>" x,y wxh  (detail)
 *
 * Kinds:
 *   TRUNC     text is cut: label in DOT mode shows "...", or CLIP mode is too narrow
 *   WRAPCUT   wrapped text is taller than its label box
 *   OVERLAP   the text of two labels overlaps
 *   ONBTN     the text of a label overlaps a button that is not its parent
 *   OUTSIDE   the text sticks out of its parent (button, card)
 *   OFFSCR    the text lies partly outside the screen
 *   TIGHT     the text leaves less than 12 px (both sides together) inside its button
 *   NOGLYPH   the font has no glyph for a character of the text (drawn as an empty box)
 *   KNOBCUT   the knob of a dial (lv_arc) is partly outside a parent that clips it, or outside the screen:
 *             the knob is no longer a full circle (a dial's top knob was cut flat, 27 Dec 2026)
 *   BTNCUT    a round button (radius >= half its size) is partly outside a parent that clips it
 *
 * Text is measured with the real font, so it is only as good as the sim.
 * Objects inside a scrolled list are skipped for OUTSIDE/OFFSCR: a row that
 * is half out of view is normal there.
 */
#include <stdio.h>
#include <string.h>
#include "lvgl/lvgl.h"
#include "lvgl/src/widgets/lv_label.h"
#include "lvgl/src/widgets/lv_arc.h"
#include <math.h>
#include "display.h"

#define MAXL 768
#ifndef LV_LABEL_DOT_END_INV
#define LV_LABEL_DOT_END_INV 0xFFFFFFFF   /* private to lv_label.c */
#endif

typedef struct {
    lv_obj_t * o;
    lv_area_t  t;          /* the area the text really takes */
    int        scrolled;   /* has a scrolling ancestor */
} lab_t;

static lab_t labs[MAXL];
static int   n_labs;
static lv_obj_t * btns[MAXL];
static int   n_btns;
static lv_obj_t * arcs[64];
static int   n_arcs;
static int   n_found;
static const char * g_name;

static int is_hidden(lv_obj_t * o)
{
    for (lv_obj_t * p = o; p; p = lv_obj_get_parent(p))
        if (lv_obj_has_flag(p, LV_OBJ_FLAG_HIDDEN)) return 1;
    return 0;
}

static int in_scroll(lv_obj_t * o)
{
    for (lv_obj_t * p = lv_obj_get_parent(o); p; p = lv_obj_get_parent(p)) {
        if (lv_obj_get_scroll_top(p) > 0 || lv_obj_get_scroll_bottom(p) > 0 ||
            lv_obj_get_scroll_left(p) > 0 || lv_obj_get_scroll_right(p) > 0) return 1;
    }
    return 0;
}

static int is_ancestor(lv_obj_t * a, lv_obj_t * o)
{
    for (lv_obj_t * p = lv_obj_get_parent(o); p; p = lv_obj_get_parent(p))
        if (p == a) return 1;
    return 0;
}

static void report(const char * kind, lv_obj_t * o, const lv_area_t * a, const char * detail)
{
    const char * t = lv_obj_check_type(o, &lv_label_class) ? lv_label_get_text(o) : "";
    char buf[48]; size_t k = 0;
    for (; t[k] && k < sizeof buf - 1; k++) buf[k] = (t[k] == '\n') ? ' ' : t[k];
    /* never end inside a UTF-8 character ("€" is 3 bytes): back up to its first byte, so the
     * printed text, and an allow-list line copied from it, stays valid UTF-8 */
    if (t[k]) while (k > 0 && ((unsigned char)t[k] & 0xC0) == 0x80) k--;
    buf[k] = 0;
    printf("[check] %-12s %-8s \"%s\" %d,%d %dx%d  %s\n", g_name ? g_name : "?", kind, buf,
           (int)a->x1, (int)a->y1, (int)lv_area_get_width(a), (int)lv_area_get_height(a), detail);
    n_found++;
}

/* First character of the label's text that its font (or the font's fallback) has no glyph
 * for, 0 when all are there. LVGL draws such a character as an empty box, which none of
 * the size checks see: the € in a 16 px label on Toon 1 showed as one for weeks.
 * Recolor markers and line breaks are plain ASCII, which every font has. */
static uint32_t missing_glyph(lv_obj_t * o)
{
    const lv_font_t * f = lv_obj_get_style_text_font(o, LV_PART_MAIN);
    const char * txt = lv_label_get_text(o);
    uint32_t i = 0;
    while (txt[i]) {
        uint32_t cp = _lv_txt_encoded_next(txt, &i);
        if (cp < 0x20 || cp == 0x200B) continue;   /* \n, \t; zero-width space */
        lv_font_glyph_dsc_t g;
        if (!lv_font_get_glyph_dsc(f, &g, cp, 0)) return cp;
    }
    return 0;
}

/* The area the text of a label takes: its size with the font, placed by text-align. */
static void text_area(lv_obj_t * o, lv_area_t * t, int * truncated, int * wrapcut)
{
    lv_area_t c; lv_obj_get_content_coords(o, &c);
    const lv_font_t * f = lv_obj_get_style_text_font(o, LV_PART_MAIN);
    lv_coord_t ls = lv_obj_get_style_text_letter_space(o, LV_PART_MAIN);
    lv_coord_t ln = lv_obj_get_style_text_line_space(o, LV_PART_MAIN);
    lv_label_long_mode_t lm = lv_label_get_long_mode(o);
    const char * txt = lv_label_get_text(o);
    char plain[256];
    if (lv_label_get_recolor(o)) {           /* "#rrggbb text#": measure without the markers */
        size_t k = 0;
        for (const char * q = txt; *q && k < sizeof plain - 1; ) {
            if (*q == '#') {
                int hex = 1;
                for (int i = 1; i <= 6; i++) if (!((q[i] >= '0' && q[i] <= '9') || (q[i] >= 'a' && q[i] <= 'f') || (q[i] >= 'A' && q[i] <= 'F'))) hex = 0;
                if (hex && q[7] == ' ') { q += 8; continue; }
                q++; continue;               /* closing # */
            }
            plain[k++] = *q++;
        }
        plain[k] = 0; txt = plain;
    }
    lv_coord_t cw = lv_area_get_width(&c), ch = lv_area_get_height(&c);
    lv_point_t sz;
    *truncated = 0; *wrapcut = 0;

    if (lm == LV_LABEL_LONG_WRAP) {
        lv_txt_get_size(&sz, txt, f, ls, ln, cw, LV_TEXT_FLAG_NONE);
        if (sz.y > ch + 1) *wrapcut = 1;
    } else {
        lv_txt_get_size(&sz, txt, f, ls, ln, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        if (lm == LV_LABEL_LONG_DOT) {
            if (((lv_label_t *)o)->dot_end != LV_LABEL_DOT_END_INV) *truncated = 1;
        } else if (lm == LV_LABEL_LONG_CLIP) {
            if (sz.x > cw + 1) *truncated = 1;
        }
    }
    lv_coord_t w = sz.x < cw ? sz.x : cw;
    lv_coord_t h = sz.y;
    if (lm == LV_LABEL_LONG_WRAP && sz.y > ch) h = ch;      /* what is drawn */
    lv_text_align_t al = lv_obj_get_style_text_align(o, LV_PART_MAIN);
    lv_coord_t x = c.x1;
    if (al == LV_TEXT_ALIGN_CENTER) x = c.x1 + (cw - w) / 2;
    else if (al == LV_TEXT_ALIGN_RIGHT) x = c.x2 - w + 1;
    t->x1 = x; t->y1 = c.y1; t->x2 = x + w - 1; t->y2 = c.y1 + h - 1;
}

/* Is any of the text's area visible? Parents clip their children (a tileview page
 * that is off to the side, a card that is too small). Nothing visible = skip. */
static int text_visible(lv_obj_t * o, const lv_area_t * t)
{
    lv_area_t v = *t, r;
    for (lv_obj_t * p = lv_obj_get_parent(o); p; p = lv_obj_get_parent(p)) {
        lv_area_t pa; lv_obj_get_coords(p, &pa);
        if (!_lv_area_intersect(&r, &v, &pa)) return 0;
        v = r;
    }
    return 1;
}

static void collect(lv_obj_t * o)
{
    if (is_hidden(o)) return;
    if (lv_obj_check_type(o, &lv_label_class)) {
        const char * t = lv_label_get_text(o);
        if (t && t[0] && n_labs < MAXL) {
            int tr, wc; lv_area_t a;
            text_area(o, &a, &tr, &wc);
            if (tr && lv_obj_has_flag(o, UI_CUT_OK_FLAG)) tr = 0;   /* cut on purpose (display.h) */
            if (!text_visible(o, &a)) goto children;
            lab_t * L = &labs[n_labs++];
            L->o = o; L->t = a; L->scrolled = in_scroll(o);
            if (tr) report("TRUNC", o, &a, "text does not fit its box");
            uint32_t mg = missing_glyph(o);
            if (mg) {
                char d[48];
                snprintf(d, sizeof d, "font has no glyph U+%04X", (unsigned)mg);
                report("NOGLYPH", o, &a, d);
            }
            if (wc) report("WRAPCUT", o, &a, "wrapped text is taller than the box");
        }
    } else if (lv_obj_check_type(o, &lv_btn_class) && n_btns < MAXL) {
        btns[n_btns++] = o;
    } else if (lv_obj_check_type(o, &lv_arc_class) && n_arcs < 64) {
        arcs[n_arcs++] = o;
    }
children:;
    uint32_t n = lv_obj_get_child_cnt(o), first = 0;
    /* A full-screen layer that takes taps, dimmed (a popup's backdrop) or opaque (a page on top of another page), covers
     * its earlier siblings: what is under it is not on show, so it cannot collide with what is on top. */
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t * c = lv_obj_get_child(o, i);
        if (is_hidden(c) || !lv_obj_has_flag(c, LV_OBJ_FLAG_CLICKABLE)) continue;
        if (lv_obj_get_width(c) >= DISP_HOR * 95 / 100 && lv_obj_get_height(c) >= DISP_VER * 95 / 100 &&
            lv_obj_get_style_bg_opa(c, 0) > LV_OPA_TRANSP) first = i;
    }
    for (uint32_t i = first; i < n; i++) collect(lv_obj_get_child(o, i));
}

/* 1 when the area lies inside every ancestor that clips its children (and the screen). A scrolling
 * ancestor is skipped: what is half out of view there is normal. */
static int inside_clips(lv_obj_t * o, const lv_area_t * a)
{
    for (lv_obj_t * p = lv_obj_get_parent(o); p; p = lv_obj_get_parent(p)) {
        if (lv_obj_has_flag(p, LV_OBJ_FLAG_OVERFLOW_VISIBLE)) continue;
        if (lv_obj_has_flag(p, LV_OBJ_FLAG_SCROLLABLE) &&
            (lv_obj_get_scroll_top(p) > 0 || lv_obj_get_scroll_bottom(p) > 0 ||
             lv_obj_get_scroll_left(p) > 0 || lv_obj_get_scroll_right(p) > 0)) return 1;
        lv_area_t pa; lv_obj_get_coords(p, &pa);
        if (a->x1 < pa.x1 || a->x2 > pa.x2 || a->y1 < pa.y1 || a->y2 > pa.y2) return 0;
    }
    return 1;
}

/* The knob of a dial and the round buttons must be whole circles: not cut by a parent. */
static void check_round(void)
{
    for (int i = 0; i < n_arcs; i++) {
        lv_obj_t * o = arcs[i];
        if (lv_obj_get_style_bg_opa(o, LV_PART_KNOB) == LV_OPA_TRANSP) continue;       /* no knob */
        lv_area_t c; lv_obj_get_coords(o, &c);
        lv_coord_t w = lv_area_get_width(&c), h = lv_area_get_height(&c);
        lv_coord_t aw = lv_obj_get_style_arc_width(o, LV_PART_INDICATOR);
        lv_coord_t kp = lv_obj_get_style_pad_left(o, LV_PART_KNOB);
        double r = (w < h ? w : h) / 2.0 - aw / 2.0;                  /* the knob's path */
        lv_arc_t * a = (lv_arc_t *)o;
        double ang = ((int)a->rotation + (int)a->indic_angle_end) * 3.14159265358979 / 180.0;
        double kx = c.x1 + w / 2.0 + r * cos(ang), ky = c.y1 + h / 2.0 + r * sin(ang);
        double half = aw / 2.0 + kp;
        lv_area_t k = { (lv_coord_t)(kx - half), (lv_coord_t)(ky - half), (lv_coord_t)(kx + half), (lv_coord_t)(ky + half) };
        lv_area_t scr = { 0, 0, DISP_HOR - 1, DISP_VER - 1 };
        if (!inside_clips(o, &k) || k.x1 < scr.x1 || k.x2 > scr.x2 || k.y1 < scr.y1 || k.y2 > scr.y2)
            report("KNOBCUT", o, &k, "the knob is cut off: it is not a whole circle");
    }
    for (int i = 0; i < n_btns; i++) {
        lv_obj_t * b = btns[i];
        lv_area_t c; lv_obj_get_coords(b, &c);
        lv_coord_t w = lv_area_get_width(&c), h = lv_area_get_height(&c);
        if (lv_obj_get_style_radius(b, LV_PART_MAIN) < (w < h ? w : h) / 2) continue;   /* not a round one */
        if (!inside_clips(b, &c)) report("BTNCUT", b, &c, "a round button is cut off by its parent");
    }
}

static int inter(const lv_area_t * a, const lv_area_t * b, lv_area_t * r)
{
    return _lv_area_intersect(r, a, b);
}

int ui_check_run(lv_obj_t * root, const char * name)
{
    g_name = name; n_labs = 0; n_btns = 0; n_arcs = 0; n_found = 0;
    lv_obj_update_layout(root);
    collect(root);

    check_round();

    lv_area_t scr = { 0, 0, DISP_HOR - 1, DISP_VER - 1 };

    for (int i = 0; i < n_labs; i++) {
        lab_t * A = &labs[i];
        lv_area_t oa; lv_obj_get_coords(A->o, &oa);
        lv_obj_t * par = lv_obj_get_parent(A->o);

        if (par && lv_obj_check_type(par, &lv_btn_class)) {
            lv_area_t pb; lv_obj_get_coords(par, &pb);
            int gap = (int)lv_area_get_width(&pb) - (int)lv_area_get_width(&A->t);
            if (gap < 12) report("TIGHT", A->o, &A->t, "text nearly touches the edges of its button");
        }

        if (!A->scrolled) {
            lv_area_t r;
            if (inter(&A->t, &scr, &r)) {
                if (lv_area_get_width(&r) < lv_area_get_width(&A->t) - 1 ||
                    lv_area_get_height(&r) < lv_area_get_height(&A->t) - 1)
                    report("OFFSCR", A->o, &A->t, "text is partly outside the screen");
            }
            /* the screen itself is covered by OFFSCR */
            if (par && par != lv_scr_act() && lv_obj_get_parent(par)) {
                lv_area_t pa; lv_obj_get_content_coords(par, &pa);
                lv_area_t pb; lv_obj_get_coords(par, &pb);
                if (A->t.x1 < pb.x1 - 1 || A->t.x2 > pb.x2 + 1 || A->t.y1 < pb.y1 - 1 || A->t.y2 > pb.y2 + 1)
                    report("OUTSIDE", A->o, &A->t, "text sticks out of its parent");
            }
        }

        for (int j = i + 1; j < n_labs; j++) {
            lab_t * B = &labs[j];
            if (is_ancestor(A->o, B->o) || is_ancestor(B->o, A->o)) continue;
            lv_area_t r;
            if (!inter(&A->t, &B->t, &r)) continue;
            if (lv_area_get_width(&r) < 3 || lv_area_get_height(&r) < 3) continue;
            char d[96]; snprintf(d, sizeof d, "with \"%.20s\" (%d,%d)", lv_label_get_text(B->o), (int)B->t.x1, (int)B->t.y1);
            report("OVERLAP", A->o, &A->t, d);
        }

        for (int k = 0; k < n_btns; k++) {
            lv_obj_t * b = btns[k];
            if (b == A->o || is_ancestor(b, A->o)) continue;
            lv_area_t ba; lv_obj_get_coords(b, &ba);
            lv_area_t r;
            if (!inter(&A->t, &ba, &r)) continue;
            if (lv_area_get_width(&r) < 3 || lv_area_get_height(&r) < 3) continue;
            /* a button that holds this label further up the tree was skipped above; cards are
             * not lv_btn, so a card holding both never counts */
            report("ONBTN", A->o, &A->t, "text overlaps another button");
        }
    }
    return n_found;
}
