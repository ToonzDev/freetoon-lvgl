/* See thermo_ring.h. */
#include "thermo_ring.h"
#include "screens.h"
#include "display.h"
#include "i18n.h"
#include "settings.h"
#include "theme.h"
#include "ui_lazy.h"
#include "icons.h"
#include "flame_anim.h"
#include "boxtalk.h"
#include "thermostat.h"
#include "energy.h"
#include "pin_modal.h"
#include "thermo_quick.h"
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>

#define SP_MIN 60            /* 6.0 °C, in tenths (the happ's range) */
#define SP_MAX 300           /* 30.0 °C */
#define SWEEP  260           /* degrees of the ring; the open part (100) is at the bottom */
#define ADJ_SECONDS 3        /* the setpoint stays big this long after the last change */
#define HOLD_SECONDS 5       /* our value stays until the thermostat follows */

#define COL_HEAT   (settings.home_light_mode ? 0xe8590c : 0xff6a2b)
#define COL_IDLE   (settings.home_light_mode ? 0x2563eb : 0x3b9bff)
#define COL_TRACK  (settings.home_light_mode ? 0xdde5ee : 0x24344c)
#define COL_OFF    (settings.home_light_mode ? 0x9aa8b8 : 0x46586f)
#define COL_PRE    0xffaa44
#define COL_HOTTAP 0xf04a3c
#define COL_COLD   0x4da6ff
#define COL_NOTE   (settings.home_light_mode ? 0xa86400 : 0xffaa44)      /* Handmatig, a holiday: amber that can be read on white */
#define COL_PROG   (settings.home_light_mode ? 0x188a38 : 0x5fd38a)
#define COL_ADJ    (settings.home_light_mode ? 0x1d6fd6 : 0x8cc8ff)

/* The big number and the small line under it are two "elements": the room temperature and the setpoint. An element is a
 * word ("In huis ", "Streef "), the digits and a degree ring. One is on top and big, the other under it and small. When the
 * state changes they swap in two steps: first the sizes (the top one shrinks, the bottom one grows, each where it is), then
 * the places. The sizes go in steps of the fonts that exist (no scaling of text: no layer, no FPU needed); places and colours
 * are whole numbers. The degree ring always hangs at the top right of the digits, at every size. */
#define SWAP_MS 660
typedef struct { lv_obj_t * pre, * dig, * ring; char num[24]; const char * prefix; uint32_t col; int step; } elem_t;

typedef struct {
    int flags;                    /* THERMO_RING_xxx; 0 = the thermostat screen */
    lv_obj_t * root, * arc, * state, * sub, * mi, * pl, * mid;
    lv_obj_t * row, * flame, * flame_pc, * tap, * tap_pc, * cross;
    int    d;
    int    drag;                  /* the knob is being dragged */
    time_t adj_until;             /* the setpoint is shown as "being changed" until then */
    int    pad;                   /* tenths: how much wider the range of the arc is than SP_MIN..SP_MAX, at each end */
    int    ignore;                /* a press that did not start on the knob: its moves are undone */
    int    locked;                /* thermo_ring_set_locked: only touch the objects when it changes */
    uint32_t col, fcol, tcol;     /* the colours of the ring, the flame and the tap now (set only when they change) */
    elem_t el[2];                 /* 0 the room temperature, 1 the setpoint */
    int top;                      /* which one is on top and big (the state we are in, or are going to) */
    int from;                     /* the one that was on top when a swap started */
    int swapping;
    int tw, by;                   /* width between the - and + buttons; the height of their middle (from the middle of the ring) */
    int state_big, has_sub;       /* which of f_state the state text has; with or without the second line */
    int dirty;                    /* a text changed: place the parts again */
    int yt, yb, cx;               /* centres of the top slot, the bottom slot, and the ring, in the root */
    /* a tile only: */
    const lv_font_t * f_big, * f_small, * f_state[3];
    int small;                    /* a small ring: no words, the second number stands between the buttons */
    lv_event_cb_t on_open;        /* a tap in the middle (or anywhere, while locked) */
} ring_t;
/* One thermostat, however many rings show it: a change on one is on the other too. */
static time_t g_hold_until;       /* after a change: keep our value until the thermostat follows */
static int    g_hold_val;         /* tenths */

static const int STEP_DESIGN[6]  = { 100, 72, 56, 44, 32, 22 };      /* design px of the font of each step (SF()) */
static const uint8_t STEP_PREFIX[6] = { 0, 0, 0, 0, 128, 255 };      /* the word shows only when the text is small */

static void flame_col(ring_t * r, uint32_t c) { if (c != r->fcol) { r->fcol = c; lv_obj_set_style_img_recolor(r->flame, lv_color_hex(c), 0); } }
static void tap_col(ring_t * r, uint32_t c)   { if (c != r->tcol) { r->tcol = c; lv_obj_set_style_img_recolor(r->tap, lv_color_hex(c), 0); } }

static int snap(int v) {       /* 0.5 °C steps */
    v = (v + 2) / 5 * 5;
    return v < SP_MIN ? SP_MIN : v > SP_MAX ? SP_MAX : v;
}

void thermo_ring_drop_hold(void) { g_hold_until = 0; }

static int cur_setpoint(void) {
    int sp = (int)(toon_state.setpoint * 10.0f + 0.5f);
    if (g_hold_until > time(NULL)) return g_hold_val;
    return sp;
}

static void adjusting(ring_t * r) { r->adj_until = time(NULL) + ADJ_SECONDS; }

static void apply_cb(void * ctx) { thermo_boost_forget(); thermostat_setpoint_user((int)(intptr_t)ctx / 10.0f); }
static void up_cb(void * ctx)    { (void)ctx; thermo_boost_forget(); thermostat_setpoint_increase(); }
static void down_cb(void * ctx)  { (void)ctx; thermo_boost_forget(); thermostat_setpoint_decrease(); }

static void hold(int v) { g_hold_val = v; g_hold_until = time(NULL) + HOLD_SECONDS; }

/* Where the knob stands for a setpoint (tenths), on the screen. Returns its radius. */
static int knob_pos(ring_t * r, int sp, int * kx, int * ky) {
    lv_area_t a; lv_obj_get_coords(r->arc, &a);
    int w = lv_area_get_width(&a);
    int aw = lv_obj_get_style_arc_width(r->arc, LV_PART_INDICATOR);
    int rad = w / 2 - aw / 2;
    int total = SP_MAX - SP_MIN + 2 * r->pad;
    int ang = 90 + (360 - SWEEP) / 2 + SWEEP * (sp - (SP_MIN - r->pad)) / total;        /* the knob's angle, degrees */
    *kx = a.x1 + w / 2 + rad * lv_trigo_sin(ang + 90) / 32767;
    *ky = a.y1 + w / 2 + rad * lv_trigo_sin(ang) / 32767;
    return aw / 2 + aw / 3;
}

/* Is the press on (or close to) the knob? The ring itself takes no taps: a tap on the track used to jump the knob there,
 * and a tap near the - or + button on the end of the ring sent it to 6 or 30. Only a drag from the knob moves it. */
static int press_on_knob(ring_t * r) {
    lv_indev_t * in = lv_indev_get_act();
    if (!in) return 1;
    lv_point_t p; lv_indev_get_point(in, &p);
    int sp = cur_setpoint(), kx, ky;
    if (sp < SP_MIN) sp = SP_MIN; else if (sp > SP_MAX) sp = SP_MAX;
    int tol = knob_pos(r, sp, &kx, &ky) * 5 / 2;                                         /* 2.5 knob radii */
    long dx = p.x - kx, dy = p.y - ky;
    return dx * dx + dy * dy <= (long)tol * tol;
}

static void ring_update(ring_t * r);
static void on_arc(lv_event_t * e) {
    ring_t * r = lv_event_get_user_data(e);
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_PRESSED) {
        r->ignore = !press_on_knob(r);
    } else if (c == LV_EVENT_VALUE_CHANGED) {
        if (r->ignore) {                                          /* not the knob: put it back where it was */
            int sp = cur_setpoint();
            lv_arc_set_value(r->arc, sp < SP_MIN ? SP_MIN : sp > SP_MAX ? SP_MAX : sp);
            return;
        }
        int v = lv_arc_get_value(r->arc);                         /* the ring is a little longer than the range: stop the knob at its ends */
        if (v < SP_MIN) lv_arc_set_value(r->arc, SP_MIN);
        else if (v > SP_MAX) lv_arc_set_value(r->arc, SP_MAX);
        r->drag = 1;
        adjusting(r);
        ring_update(r);
    } else if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) {
        if (r->ignore) { r->ignore = 0; return; }
        if (!r->drag) return;
        r->drag = 0;
        int v = snap(lv_arc_get_value(r->arc));
        lv_arc_set_value(r->arc, v);
        hold(v);
        adjusting(r);
        pin_gate(apply_cb, (void *)(intptr_t)v);
        ring_update(r);
    }
}

static void on_step(lv_event_t * e) {
    ring_t * r = lv_event_get_user_data(e);
    int up = lv_event_get_current_target(e) == r->pl;
    int cur = cur_setpoint();
    if (cur < SP_MIN) cur = 170;     /* no setpoint known yet: step from 17.0 °C */
    int v = snap(cur + (up ? 5 : -5));
    lv_arc_set_value(r->arc, v);
    hold(v);
    adjusting(r);
    pin_gate(up ? up_cb : down_cb, NULL);
    ring_update(r);
}

static void swap_cb(void * var, int32_t v);
static void on_delete(lv_event_t * e) {
    ring_t * r = lv_event_get_user_data(e);
    if (lv_event_get_target(e) != r->root) return;
    lv_anim_del(r, swap_cb);
    lv_obj_set_user_data(r->root, NULL);
    free(r);
}

/* Locked, the knob and the buttons take no tap: it lands here, and opens the thermostat screen, which says why. */
static void on_root(lv_event_t * e) {
    ring_t * r = lv_event_get_user_data(e);
    if (r->locked == 1 && r->on_open) r->on_open(e);
}

static lv_obj_t * round_btn(ring_t * r, int sz, const char * sym) {
    lv_obj_t * b = lv_btn_create(r->root);
    lv_obj_set_size(b, sz, sz);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(THEME_BTN_ACCENT), 0);
    lv_obj_set_ext_click_area(b, sz / 5);
    lv_obj_add_event_cb(b, on_step, LV_EVENT_CLICKED, r);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, sym);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, sz >= SX(46) ? SF(24) : SF(18), 0);
    lv_obj_center(l);
    return b;
}

static lv_obj_t * mk_img(lv_obj_t * par, const lv_img_dsc_t * src, int h) {
    lv_obj_t * im = lv_img_create(par);
    lv_img_set_src(im, src);
    int ih = (int)src->header.h;
    int z = ih > 0 ? h * 256 / ih : 256;
    lv_img_set_size_mode(im, LV_IMG_SIZE_MODE_REAL);
    lv_img_set_zoom(im, (uint16_t)(z < 64 ? 64 : z > 256 ? 256 : z));
    lv_obj_set_style_img_recolor_opa(im, 255, 0);
    ui_obj_add_flag(im, LV_OBJ_FLAG_HIDDEN);
    return im;
}

static lv_obj_t * mk_label(lv_obj_t * par, const lv_font_t * f, uint32_t col) {
    lv_obj_t * l = lv_label_create(par);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    lv_label_set_text(l, "");
    return l;
}

static uint32_t big_col(int i)   { return i == 0 ? THEME_TEXT_HI : COL_ADJ; }       /* the room: white, the setpoint: light blue */
static uint32_t small_col(int i) { return i == 0 ? THEME_TEXT_DIM : THEME_TEXT_HI; }
static int ease1000(int t) { return (int)((long)t * t / 1000 * (3000 - 2 * t) / 1000); }   /* smoothstep, 0..1000 */
static uint32_t mix(uint32_t from, uint32_t to, int t1000) {
    return lv_color_to32(lv_color_mix(lv_color_hex(to), lv_color_hex(from), (uint8_t)(t1000 * 255 / 1000))) & 0xffffff;
}

/* The font of a step. A tile does not swap: only the big and the small one, by the size of its ring. */
static const lv_font_t * step_font(const ring_t * r, int step) {
    if (r->flags & THERMO_RING_TILE) return step == 0 ? r->f_big : r->f_small;
    return SF(STEP_DESIGN[step]);
}

/* One element: font step, centre height and colour. Sets what changed only; places the three parts. */
static void elem_place(ring_t * r, elem_t * e, int step, int yc, uint32_t col) {
    const lv_font_t * f = step_font(r, step);
    int word = r->small ? 0 : STEP_PREFIX[step];                           /* the digit fonts have no letters */
    if (e->step != step + 1) {
        e->step = step + 1;
        lv_obj_set_style_text_font(e->dig, f, 0);
        lv_obj_set_style_text_font(e->pre, f, 0);
        ui_label_set_text(e->pre, word ? e->prefix : "");
        lv_obj_set_style_text_opa(e->pre, word, 0);
    }
    if (e->col != col) {
        e->col = col;
        lv_obj_set_style_text_color(e->dig, lv_color_hex(col), 0);
        lv_obj_set_style_text_color(e->pre, lv_color_hex(col), 0);
        lv_obj_set_style_border_color(e->ring, lv_color_hex(col), 0);
    }
    lv_obj_update_layout(e->dig);
    int lh = lv_font_get_line_height(f);
    int wd = lv_txt_get_width(e->num, (uint32_t)strlen(e->num), f, 0, LV_TEXT_FLAG_NONE);
    int wp = word ? lv_txt_get_width(e->prefix, (uint32_t)strlen(e->prefix), f, 0, LV_TEXT_FLAG_NONE) : 0;
    int rs = lh * 21 / 100; if (rs < 7) rs = 7;
    int top = lh * 3 / 100;                                                /* the top of the ring on the top of the digits */
    if (r->flags & THERMO_RING_TILE) {                                     /* its fonts have more room above the digits */
        lv_font_glyph_dsc_t g;
        rs = lh * 19 / 100; if (rs < 6) rs = 6;
        if (lv_font_get_glyph_dsc(f, &g, '0', 0)) top = lh - f->base_line - g.ofs_y - g.box_h - rs / 5;
    }
    int gap = rs / 6 + 1;
    int x0 = r->cx - (wp + wd + gap + rs) / 2, y0 = yc - lh / 2;
    lv_obj_set_size(e->ring, rs, rs);
    lv_obj_set_style_border_width(e->ring, rs >= 12 ? rs / 6 : 1, 0);
    lv_obj_set_pos(e->pre, x0, y0);
    lv_obj_set_pos(e->dig, x0 + wp, y0);
    lv_obj_set_pos(e->ring, x0 + wp + wd + gap, y0 + top);
}

static uint32_t top_col(const ring_t * r, int i) {     /* on a tile the setpoint is always the big one: blue only while you change it */
    if (i == 1 && (r->flags & THERMO_RING_TILE) && !r->drag && r->adj_until <= time(NULL)) return THEME_TEXT_HI;
    return big_col(i);
}

static void layout_static(ring_t * r) {      /* the end positions of the state r->top */
    for (int i = 0; i < 2; i++) {
        int top = i == r->top;
        elem_place(r, &r->el[i], top ? 0 : 5, top ? r->yt : r->yb, top ? top_col(r, i) : small_col(i));
    }
}

/* v 0..1000. First half: the sizes swap in place. Second half: the places swap. */
static void swap_cb(void * var, int32_t v) {
    ring_t * r = var;
    int p1 = v < 500 ? ease1000(v * 2) : 1000;
    int p2 = v > 500 ? ease1000((v - 500) * 2) : 0;
    int a = r->from, b = 1 - r->from;         /* a: top and big -> bottom and small. b: the other way */
    int sa = (p1 * 5 + 500) / 1000, sb = 5 - sa;
    elem_place(r, &r->el[a], sa, r->yt + (r->yb - r->yt) * p2 / 1000, mix(big_col(a), small_col(a), p1));
    elem_place(r, &r->el[b], sb, r->yb - (r->yb - r->yt) * p2 / 1000, mix(small_col(b), big_col(b), p1));
}
static void swap_done(lv_anim_t * a) {
    ring_t * r = a->var;
    r->swapping = 0;
    layout_static(r);
}
static void swap_start(ring_t * r, int new_top) {
    if (r->swapping) { lv_anim_del(r, swap_cb); r->swapping = 0; layout_static(r); }   /* finish the one that runs at once */
    r->from = r->top;
    r->top = new_top;
    r->swapping = 1;
    swap_cb(r, 0);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, r);
    lv_anim_set_exec_cb(&a, swap_cb);
    lv_anim_set_values(&a, 0, 1000);
    lv_anim_set_time(&a, SWAP_MS);
    lv_anim_set_path_cb(&a, lv_anim_path_linear);
    lv_anim_set_ready_cb(&a, swap_done);
    lv_anim_start(&a);
}

/* The parts of a tile's ring by its size. */
static const lv_font_t * tile_big_font(int d) {
    int px = d * 27 / 100;
    return px >= 90 ? &lv_font_montserrat_96_custom : px >= 69 ? &lv_font_montserrat_76_bold
         : px >= 45 ? &lv_font_montserrat_48 : px >= 34 ? &lv_font_montserrat_36
         : px >= 28 ? &lv_font_montserrat_28 : &lv_font_montserrat_24;
}
static const lv_font_t * tile_small_font(int d) {
    return d >= 300 ? &lv_font_montserrat_22 : d >= 230 ? &lv_font_montserrat_18 : d >= 170 ? &lv_font_montserrat_16
         : d >= 100 ? &lv_font_montserrat_14 : &lv_font_montserrat_12;
}

lv_obj_t * thermo_ring_create(lv_obj_t * parent, int d, int flags, lv_event_cb_t on_open) {
    ring_t * r = calloc(1, sizeof *r);
    if (!r) return NULL;
    int tile = flags & THERMO_RING_TILE;
    r->flags = flags; r->d = d; r->col = 0xffffffff; r->locked = -1;
    r->small = tile && d < 143;
    int aw = d >= 300 ? 20 : !tile || d >= 230 ? 16 : d >= 170 ? 13 : 10;      /* ring width */
    int m = aw / 3 + 8;                                       /* room around the ring for the knob (it is wider than the ring) and its shadow */
    r->root = lv_obj_create(parent);
    lv_obj_remove_style_all(r->root);
    lv_obj_set_size(r->root, d + 2 * m, d + 2 * m);
    lv_obj_clear_flag(r->root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_user_data(r->root, r);
    lv_obj_add_event_cb(r->root, on_delete, LV_EVENT_DELETE, r);
    r->on_open = on_open;
    if (on_open) lv_obj_add_event_cb(r->root, on_root, LV_EVENT_CLICKED, r);
    int cx = d / 2 + m, cy = d / 2 + m;

    r->arc = lv_arc_create(r->root);
    lv_obj_set_size(r->arc, d, d);
    lv_obj_set_pos(r->arc, m, m);
    lv_arc_set_rotation(r->arc, 90 + (360 - SWEEP) / 2);       /* the gap at the bottom */
    lv_arc_set_bg_angles(r->arc, 0, SWEEP);
    lv_arc_set_range(r->arc, SP_MIN, SP_MAX);
    lv_arc_set_value(r->arc, 200);
    lv_obj_set_style_arc_width(r->arc, aw, LV_PART_MAIN);
    lv_obj_set_style_arc_width(r->arc, aw, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(r->arc, true, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(r->arc, true, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(r->arc, lv_color_hex(COL_TRACK), LV_PART_MAIN);
    lv_obj_set_style_arc_color(r->arc, lv_color_hex(COL_IDLE), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(r->arc, lv_color_hex(0xffffff), LV_PART_KNOB);
    lv_obj_set_style_bg_opa(r->arc, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_pad_all(r->arc, aw / 3, LV_PART_KNOB);
    lv_obj_set_style_shadow_width(r->arc, 6, LV_PART_KNOB);
    lv_obj_set_style_shadow_opa(r->arc, LV_OPA_40, LV_PART_KNOB);
    lv_obj_set_style_bg_opa(r->arc, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(r->arc, 0, 0);
    lv_obj_set_ext_click_area(r->arc, aw);
    lv_obj_add_event_cb(r->arc, on_arc, LV_EVENT_ALL, r);
    lv_obj_clear_flag(r->arc, LV_OBJ_FLAG_SCROLL_CHAIN | LV_OBJ_FLAG_GESTURE_BUBBLE);
    if (on_open) {                                            /* a tap in the middle (the arc is a square over it: this goes on top) */
        r->mid = lv_obj_create(r->root);
        lv_obj_remove_style_all(r->mid);
        lv_obj_set_size(r->mid, d * 6 / 10, d * 6 / 10);
        lv_obj_set_pos(r->mid, cx - d * 3 / 10, cy - d * 3 / 10);
        lv_obj_set_style_radius(r->mid, LV_RADIUS_CIRCLE, 0);
        lv_obj_clear_flag(r->mid, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(r->mid, on_open, LV_EVENT_CLICKED, NULL);
    }

    /* icons row, centred at cy - 0.30 d */
    const lv_font_t * f_small = !tile ? SF(18) : d >= 230 ? &lv_font_montserrat_18 : &lv_font_montserrat_14;
    int ih = !tile ? lv_font_get_line_height(f_small) : d >= 230 ? 22 : d >= 170 ? 18 : 15;
    r->row = lv_obj_create(r->root);
    lv_obj_remove_style_all(r->row);
    lv_obj_set_size(r->row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r->row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r->row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(r->row, SX(6), 0);
    lv_obj_clear_flag(r->row, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    r->flame    = mk_img(r->row, &icon_flame, ih);
    flame_anim_attach(r->flame);
    r->flame_pc = mk_label(r->row, f_small, COL_HEAT);
    r->tap      = mk_img(r->row, &icon_faucet, ih);
    r->tap_pc   = mk_label(r->row, f_small, COL_HOTTAP);
    r->cross = lv_obj_create(r->row);                           /* a red circle with a cross: no answer */
    lv_obj_remove_style_all(r->cross);
    lv_obj_set_size(r->cross, ih + 2, ih + 2);
    lv_obj_set_style_radius(r->cross, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(r->cross, 2, 0);
    lv_obj_set_style_border_color(r->cross, lv_color_hex(COL_HOTTAP), 0);
    lv_obj_clear_flag(r->cross, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t * x = lv_label_create(r->cross);
    lv_label_set_text(x, LV_SYMBOL_CLOSE);
    lv_obj_set_style_text_font(x, SF(14), 0);
    lv_obj_set_style_text_color(x, lv_color_hex(COL_HOTTAP), 0);
    lv_obj_center(x);
    ui_obj_add_flag(r->cross, LV_OBJ_FLAG_HIDDEN);
    ui_obj_add_flag(r->flame_pc, LV_OBJ_FLAG_HIDDEN);
    ui_obj_add_flag(r->tap_pc, LV_OBJ_FLAG_HIDDEN);
    lv_obj_update_layout(r->row);
    lv_obj_align(r->row, LV_ALIGN_TOP_MID, 0, cy - d * 30 / 100 - ih / 2);
    if (tile && d < 112) ui_obj_add_flag(r->row, LV_OBJ_FLAG_HIDDEN);      /* no room above the number */

    /* the two elements: the room temperature and the setpoint (see the top of this file) */
    r->cx = cx; r->yt = cy - d * 3 / 100 - (tile ? 0 : SY(4)); r->yb = cy + d * 17 / 100;
    r->f_big = tile_big_font(d); r->f_small = tile_small_font(d);
    for (int i = 0; i < 2; i++) {
        elem_t * e = &r->el[i];
        e->prefix = i == 0 ? tr("In huis ", "Indoors ") : tr("Streef ", "Setpoint ");
        e->pre = mk_label(r->root, step_font(r, 5), THEME_TEXT_HI);
        e->dig = mk_label(r->root, step_font(r, 0), THEME_TEXT_HI);
        e->ring = lv_obj_create(r->root);                      /* the degree sign: a ring, the same at every size */
        lv_obj_remove_style_all(e->ring);
        lv_obj_set_style_radius(e->ring, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(e->ring, 2, 0);
        lv_obj_clear_flag(e->ring, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        snprintf(e->num, sizeof e->num, "--.-");
        lv_label_set_text(e->dig, e->num);
        e->step = 0; e->col = 0xffffffff;
    }
    r->top = tile ? 1 : 0; r->swapping = 0;                    /* a tile: the setpoint is the big one, always */

    /* -/+ in the open bottom of the ring: the ring starts out of them (their middle is on the end of the ring), the state text between them */
    int bs = d * 21 / 100;
    if (tile && bs < (DISP_VER < 600 ? 28 : 32)) bs = DISP_VER < 600 ? 28 : 32;
    int arc_r = d / 2 - aw / 2;
    int half_gap = (360 - SWEEP) / 2;                              /* the - and + sit on the ends of the ring */
    int bx = arc_r * lv_trigo_sin(half_gap) / 32767, by = arc_r * lv_trigo_sin(half_gap + 90) / 32767;
    {   /* The - and + buttons cover the two ends of the ring. The knob must stay at least 3/4 visible there: at the ends
         * of the range its middle is half its radius outside the button. The ring is longer than the range by that much
         * at both ends (the range of the arc is wider; the value is kept inside SP_MIN..SP_MAX in on_arc). */
        int rk = aw / 2 + aw / 3;                              /* the knob's radius */
        int dist = bs / 2 + rk * 3 / 4;                        /* middle of the knob to the middle of the button */
        int deg = dist * 573 / arc_r / 10;                     /* the same distance along the ring, in degrees */
        int pad = (SP_MAX - SP_MIN) * deg / (SWEEP - 2 * deg); /* ... and in tenths of a degree C */
        r->pad = pad;
        lv_arc_set_range(r->arc, SP_MIN - pad, SP_MAX + pad);
    }
    lv_obj_t * mi = round_btn(r, bs, LV_SYMBOL_MINUS);
    lv_obj_t * pl = round_btn(r, bs, LV_SYMBOL_PLUS);
    r->mi = mi; r->pl = pl;
    lv_obj_set_pos(mi, cx - bx - bs / 2, cy + by - bs / 2);
    lv_obj_set_pos(pl, cx + bx - bs / 2, cy + by - bs / 2);
    /* the state text between them: on the line through the middle of the buttons (with a second line: the two around it) */
    int tw = 2 * (bx - bs / 2) - (tile ? 4 : SX(8));
    if (r->small) tw = d * 58 / 100;                           /* its one text stands above the number (tile_state) */
    r->tw = tw; r->by = by;
    if (r->small) r->yb = cy + by - 2;                         /* no room under the big number: between the buttons */
    else if (tile) {                                           /* the line stays above the tops of the buttons, and the number above the line */
        int hs = lv_font_get_line_height(r->f_small), hb = lv_font_get_line_height(r->f_big);
        int low = cy + by - bs / 2 - hs / 2 - 1;
        if (r->yb > low) r->yb = low;
        if (r->yt > r->yb - (hs + hb) / 2 - 1) r->yt = r->yb - (hs + hb) / 2 - 1;
    }
    if (tile && d < 112) {                                     /* smaller still: higher, where the round buttons leave more room */
        r->yt = cy - d * 12 / 100;
        r->yb = cy + by - bs / 2;
    }
    layout_static(r);
    r->f_state[0] = !tile ? SF(18) : d >= 230 ? &lv_font_montserrat_18 : &lv_font_montserrat_14;
    r->f_state[1] = !tile ? SF(14) : &lv_font_montserrat_14;
    r->f_state[2] = !tile ? SF(14) : &lv_font_montserrat_12;
    r->state = mk_label(r->root, r->f_state[0], THEME_TEXT_DIM);
    lv_obj_set_width(r->state, tw);
    lv_label_set_long_mode(r->state, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(r->state, LV_TEXT_ALIGN_CENTER, 0);
    r->sub = mk_label(r->root, SF(12), THEME_TEXT_DIM);
    lv_obj_set_width(r->sub, tw);
    lv_label_set_long_mode(r->sub, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(r->sub, LV_TEXT_ALIGN_CENTER, 0);
    r->state_big = 0; r->has_sub = -1;

    ring_update(r);
    return r->root;
}

static void fmt1(char * out, size_t n, float v) { snprintf(out, n, "%.1f", (double)v); }

static void show_icon(lv_obj_t * o, int on) {
    if (on) ui_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN); else ui_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}
static void set_pct(lv_obj_t * l, int mod) {
    if (mod > 0 && mod <= 100) { ui_label_set_text_fmt(l, "%d%%", mod); show_icon(l, 1); }
    else show_icon(l, 0);
}

void thermo_ring_set_locked(lv_obj_t * ring, int locked) {
    ring_t * r = ring ? lv_obj_get_user_data(ring) : NULL;
    if (!r || locked == r->locked) return;
    r->locked = locked;
    lv_obj_t * o[3] = { r->arc, r->mi, r->pl };
    for (int i = 0; i < 3; i++) {
        if (locked) lv_obj_clear_flag(o[i], LV_OBJ_FLAG_CLICKABLE); else lv_obj_add_flag(o[i], LV_OBJ_FLAG_CLICKABLE);
    }
    for (int i = 1; i < 3; i++) {
        lv_opa_t opa = locked ? LV_OPA_40 : LV_OPA_COVER;
        if (r->flags & THERMO_RING_TILE) {                     /* grey like the stands of the tile; the ring does not show through */
            lv_obj_set_style_bg_color(o[i], lv_color_hex(locked ? THEME_ROW_BG : THEME_BTN_ACCENT), 0);
            lv_obj_set_style_opa(lv_obj_get_child(o[i], 0), opa, 0);
        } else lv_obj_set_style_opa(o[i], opa, 0);
    }
    lv_obj_set_style_opa(r->arc, locked ? LV_OPA_70 : LV_OPA_COVER, LV_PART_KNOB);
}

/* What the boiler does now: one answer for the ring, its icons and the words on a tile. */
typedef struct { uint32_t col, scol, fcol, tcol; const char * txt; char sub[40]; int f, t, x, fpc, tpc; } boiler_t;
static void boiler_now(boiler_t * b) {
    int cold = water_available() && water_now_lpm() > 0.05f && !toon_state.dhw_on;
    int pre = 0;
    memset(b, 0, sizeof *b);
    b->col = COL_IDLE; b->scol = COL_OFF; b->fcol = COL_HEAT; b->tcol = cold ? COL_COLD : COL_HOTTAP;
    if (!toon_state.connected) {
        b->x = 1; b->col = COL_OFF; b->scol = COL_HOTTAP; b->txt = tr("Niet bereikbaar", "Not reachable");
    } else if (boxtalk_preheat_shown()) {
        char eta[32];
        boxtalk_preheat_eta(eta, sizeof eta);
        pre = 1; b->f = 1; b->scol = COL_PRE; b->fcol = COL_PRE; b->txt = tr("Voorverwarmen", "Pre-heating");
        snprintf(b->sub, sizeof b->sub, tr("naar %.1f°%s", "to %.1f°%s"), (double)boxtalk_preheat_target(), eta);
    } else if (toon_state.burner_on) {
        b->f = 1; b->col = COL_HEAT; b->scol = COL_HEAT; b->txt = tr("Verwarmen", "Heating");
        if (toon_state.dhw_on) {                 /* both flags: the burner heats and hot water is asked: both icons */
            b->t = 1; snprintf(b->sub, sizeof b->sub, "%s", tr("en warm water", "and hot water"));
        } else if (cold) { b->t = 1; snprintf(b->sub, sizeof b->sub, "%s", tr("en koud water", "and cold water")); }
    } else if (toon_state.dhw_on) {
        b->t = 1; b->scol = COL_HOTTAP; b->txt = tr("Warm water", "Hot water");
    } else if (cold) {
        b->t = 1; b->scol = COL_COLD; b->txt = tr("Koud water", "Cold water");
    } else {
        b->txt = tr("Ketel rust", "Boiler idle");
    }
    b->fpc = b->f && toon_state.burner_on && !pre;
    b->tpc = b->t && toon_state.dhw_on && !toon_state.burner_on;           /* one percentage: at the flame when both show */
}
static int modulation(void) { return toon_state.boiler_type == 0 ? (int)(toon_state.modulation_level + 0.5f) : 0; }

const char * thermo_ring_boiler_text(uint32_t * col, int * pct) {
    boiler_t b;
    boiler_now(&b);
    if (col) *col = b.scol == COL_OFF ? THEME_TEXT_DIM : b.scol == COL_PRE ? COL_NOTE : b.scol;
    if (pct) *pct = b.fpc || b.tpc ? modulation() : 0;
    return b.txt;
}

int thermo_schedule_on(void) {
    int ps = toon_state.program_state;
    return (ps == 1 || ps == 2 || ps == 3 || ps == 8) || boxtalk_temp_override_origin() >= 0;
}

/* "Als wo", where the whole day does not fit. */
static const char * dayas_short(void) {
    static char b[16];
    snprintf(b, sizeof b, tr("Als %s", "As %s"), i18n_day_short((thermo_dayas_day() + 1) % 7));
    return b;
}

const char * thermo_ring_program_text(int with_stand, uint32_t * col) {
    static const char * const nl[7] = { "Als maandag", "Als dinsdag", "Als woensdag", "Als donderdag", "Als vrijdag", "Als zaterdag", "Als zondag" };
    static const char * const en[7] = { "As Monday", "As Tuesday", "As Wednesday", "As Thursday", "As Friday", "As Saturday", "As Sunday" };
    int day = thermo_dayas_day();
    *col = COL_NOTE;
    if (thermo_holiday_active()) return tr("Vakantie", "Holiday");
    if (thermo_dayas_running() && day >= 0 && day < 7) return settings.language == LANG_EN ? en[day] : nl[day];
    if (!thermo_schedule_on()) return tr("Handmatig", "Manual");
    *col = COL_PROG;
    return with_stand ? program_label() : tr("Programma", "Programme");
}

/* A tile's line between the - and + buttons: what the tile does not show elsewhere. Without the stands: the stand that
 * runs, or Handmatig. With them: what the boiler does (the word at its icon), or Handmatig when it rests (a setpoint of
 * your own lights none of the four stands). Always first: a holiday or "vandaag als", which lock the stands: a small ring,
 * which has no words, shows that at the top, in the place of the icons. */
static void tile_state(ring_t * r, boiler_t * b) {
    int stands = !(r->flags & THERMO_RING_PROGRAM);
    int busy = b->f || b->t || b->x, lock = thermo_holiday_active() || thermo_dayas_running();
    if (r->small) {
        b->txt = ""; b->sub[0] = 0;
        if (!lock || r->d < 112 || (r->flags & THERMO_RING_BESIDE)) return;
        b->f = b->t = b->x = b->fpc = b->tpc = 0;
    }
    if (!lock && thermo_boost_active()) {                /* Boost +1: the time left, in the colour of the boost */
        static char bt[24];
        snprintf(bt, sizeof bt, tr("Boost %d min", "Boost %d min"), thermo_boost_minutes());
        b->txt = bt; b->scol = THERMO_BOOST; b->sub[0] = 0;
    } else if (!stands || lock || (!busy && !thermo_schedule_on())) { b->txt = thermo_ring_program_text(!stands, &b->scol); b->sub[0] = 0; }
    else if (b->scol == COL_PRE) b->scol = COL_NOTE;
    else if (b->scol == COL_OFF) b->scol = THEME_TEXT_DIM;
    if (r->d < 230 || lv_txt_get_width(b->sub, (uint32_t)strlen(b->sub), SF(12), 0, LV_TEXT_FLAG_NONE) > r->tw) b->sub[0] = 0;
    if (lock && !thermo_holiday_active() && lv_txt_get_width(b->txt, (uint32_t)strlen(b->txt), r->f_state[2], 0, LV_TEXT_FLAG_NONE) > r->tw)
        b->txt = dayas_short();
}

void thermo_ring_update(lv_obj_t * ring) {
    ring_t * r = ring ? lv_obj_get_user_data(ring) : NULL;
    if (r) ring_update(r);
}

static void ring_update(ring_t * r) {
    time_t now = time(NULL);
    int sp = cur_setpoint(), tile = r->flags & THERMO_RING_TILE;
    int adj = r->drag || r->adj_until > now;
    char c[24];

    if (!r->drag && sp >= SP_MIN && sp <= SP_MAX) lv_arc_set_value(r->arc, sp);
    int shown_sp = r->drag ? snap(lv_arc_get_value(r->arc)) : sp;

    /* the two elements: texts first, then the swap when the state changed */
    float room = toon_state.indoor_temp;
    if (room > 0) fmt1(c, sizeof c, room); else snprintf(c, sizeof c, "--.-");
    if (strcmp(r->el[0].num, c) != 0) { snprintf(r->el[0].num, sizeof r->el[0].num, "%s", c); lv_label_set_text(r->el[0].dig, c); r->dirty = 1; }
    if (shown_sp >= SP_MIN) snprintf(c, sizeof c, "%d.%d", shown_sp / 10, shown_sp % 10); else snprintf(c, sizeof c, "--");
    if (strcmp(r->el[1].num, c) != 0) { snprintf(r->el[1].num, sizeof r->el[1].num, "%s", c); lv_label_set_text(r->el[1].dig, c); r->dirty = 1; }
    int want_top = tile || (adj && shown_sp >= SP_MIN) ? 1 : 0;
    if (tile && r->el[1].col != top_col(r, 1)) r->dirty = 1;               /* blue while you change it, and back */
    if (want_top != r->top) { r->dirty = 0; swap_start(r, want_top); }
    else if (r->dirty && !r->swapping) { r->dirty = 0; layout_static(r); }

    /* boiler state */
    boiler_t b;
    boiler_now(&b);
    int mod = modulation();
    if (tile) tile_state(r, &b);
    if (b.f) flame_col(r, b.fcol);
    if (b.t) tap_col(r, b.tcol);
    if (b.fpc && !r->small) set_pct(r->flame_pc, mod); else show_icon(r->flame_pc, 0);
    if (b.tpc && !r->small) set_pct(r->tap_pc, mod); else show_icon(r->tap_pc, 0);
    show_icon(r->flame, b.f); show_icon(r->tap, b.t); show_icon(r->cross, b.x);
    {   /* a long word takes a smaller font, so it fits between the buttons */
        int k = 0, last = tile ? 2 : 1;
        while (k < last && lv_txt_get_width(b.txt, (uint32_t)strlen(b.txt), r->f_state[k], 0, LV_TEXT_FLAG_NONE) > r->tw - (tile ? 6 : 0)) k++;
        /* on a tile a word that does not fit at all is left out: the icon at the top says it too */
        if (tile && lv_txt_get_width(b.txt, (uint32_t)strlen(b.txt), r->f_state[k], 0, LV_TEXT_FLAG_NONE) > r->tw) { b.txt = ""; b.sub[0] = 0; }
        if (k != r->state_big) { r->state_big = k; lv_obj_set_style_text_font(r->state, r->f_state[k], 0); }
        int has_sub = b.sub[0] != 0;
        if (has_sub != r->has_sub) {                 /* one line: on the line of the buttons; two lines: around it */
            r->has_sub = has_sub;
            lv_obj_align(r->state, LV_ALIGN_CENTER, 0, r->small ? -r->d * 28 / 100 : r->by - (has_sub ? SY(9) : 0));
            lv_obj_align(r->sub, LV_ALIGN_CENTER, 0, r->by + SY(10));
        }
    }
    ui_label_set_text(r->state, b.txt);
    ui_obj_set_style_text_color(r->state, lv_color_hex(b.scol), 0);
    ui_label_set_text(r->sub, b.sub);
    if (b.col != r->col) {
        r->col = b.col;
        lv_obj_set_style_arc_color(r->arc, lv_color_hex(b.col), LV_PART_INDICATOR);
    }
}

#ifdef SIM
/* `dial-tile-test` in the simulator (sim.c): 0 the ring, 1 -, 2 +, 3 the middle, 4 the big number, 5 the small one,
 * 6 the text; and where the knob stands for a setpoint. */
lv_obj_t * thermo_ring_sim_obj(lv_obj_t * ring, int what) {
    ring_t * r = ring ? lv_obj_get_user_data(ring) : NULL;
    if (!r) return NULL;
    lv_obj_t * o[7] = { r->arc, r->mi, r->pl, r->mid, r->el[r->top].dig, r->el[1 - r->top].dig, r->state };
    return what >= 0 && what < 7 ? o[what] : NULL;
}
void thermo_ring_sim_knob(lv_obj_t * ring, int tenths, int * x, int * y) { knob_pos(lv_obj_get_user_data(ring), tenths, x, y); }
#endif
