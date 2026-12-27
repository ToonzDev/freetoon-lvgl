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
#include <stdio.h>
#include <string.h>
#include <stdint.h>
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
#define COL_ADJ    (settings.home_light_mode ? 0x1d6fd6 : 0x8cc8ff)

static int g_lock_last = -1; static lv_obj_t * g_lock_root;     /* thermo_ring_set_locked: only touch the objects when it changes */
static lv_obj_t * g_root, * g_arc, * g_state, * g_sub, * g_mi, * g_pl;
static lv_obj_t * g_row, * g_flame, * g_flame_pc, * g_tap, * g_tap_pc, * g_cross;
static int    g_d;
static int    g_drag;          /* the knob is being dragged */
static time_t g_adj_until;     /* showing the setpoint big until then */
static time_t g_hold_until;    /* after a change: keep our value until the thermostat follows */
static int    g_hold_val;      /* tenths */
static int    g_pad;           /* tenths: how much wider the range of the arc is than SP_MIN..SP_MAX, at each end */
static int    g_ignore;        /* a press that did not start on the knob: its moves are undone */
static uint32_t g_col = 0xffffffff;
static uint32_t g_fcol, g_tcol;    /* the colours of the flame and the tap now (set only when they change) */
/* The big number and the small line under it are two "elements": the room temperature and the setpoint. An element is a
 * word ("In huis ", "Streef "), the digits and a degree ring. One is on top and big, the other under it and small. When the
 * state changes they swap in two steps: first the sizes (the top one shrinks, the bottom one grows, each where it is), then
 * the places. The sizes go in steps of the fonts that exist (no scaling of text: no layer, no FPU needed); places and colours
 * are whole numbers. The degree ring always hangs at the top right of the digits, at every size. */
#define SWAP_MS 660
typedef struct { lv_obj_t * pre, * dig, * ring; char num[24]; const char * prefix; uint32_t col; int step; } elem_t;
static elem_t g_el[2];            /* 0 the room temperature, 1 the setpoint */
static int g_top;                 /* which one is on top and big (the state we are in, or are going to) */
static int g_from;                /* the one that was on top when a swap started */
static int g_swapping;
static int g_tw, g_by;            /* width between the - and + buttons; the height of their middle (from the middle of the ring) */
static int g_state_big = 1, g_has_sub = -1;   /* the state text in the big or the small font; with or without the second line */
static int g_dirty;               /* a text changed: place the parts again */
static int g_yt, g_yb, g_cx;      /* centres of the top slot, the bottom slot, and the ring, in the root */
static const int STEP_DESIGN[6]  = { 100, 72, 56, 44, 32, 22 };      /* design px of the font of each step (SF()) */
static const uint8_t STEP_PREFIX[6] = { 0, 0, 0, 0, 128, 255 };      /* the word shows only when the text is small */

static void flame_col(uint32_t c) { if (c != g_fcol) { g_fcol = c; lv_obj_set_style_img_recolor(g_flame, lv_color_hex(c), 0); } }
static void tap_col(uint32_t c)   { if (c != g_tcol) { g_tcol = c; lv_obj_set_style_img_recolor(g_tap, lv_color_hex(c), 0); } }

static int snap(int v) {       /* 0.5 °C steps */
    v = (v + 2) / 5 * 5;
    return v < SP_MIN ? SP_MIN : v > SP_MAX ? SP_MAX : v;
}

static int cur_setpoint(void) {
    int sp = (int)(toon_state.setpoint * 10.0f + 0.5f);
    if (g_hold_until > time(NULL)) return g_hold_val;
    return sp;
}

static void adjusting(void) { g_adj_until = time(NULL) + ADJ_SECONDS; }

static void apply_cb(void * ctx) { thermostat_setpoint_user((int)(intptr_t)ctx / 10.0f); }
static void up_cb(void * ctx)    { (void)ctx; thermostat_setpoint_increase(); }
static void down_cb(void * ctx)  { (void)ctx; thermostat_setpoint_decrease(); }

static void hold(int v) { g_hold_val = v; g_hold_until = time(NULL) + HOLD_SECONDS; }

/* Is the press on (or close to) the knob? The ring itself takes no taps: a tap on the track used to jump the knob there,
 * and a tap near the - or + button on the end of the ring sent it to 6 or 30. Only a drag from the knob moves it. */
static int press_on_knob(void) {
    lv_indev_t * in = lv_indev_get_act();
    if (!in) return 1;
    lv_point_t p; lv_indev_get_point(in, &p);
    lv_area_t a; lv_obj_get_coords(g_arc, &a);
    int w = lv_area_get_width(&a);
    int aw = lv_obj_get_style_arc_width(g_arc, LV_PART_INDICATOR);
    int r = w / 2 - aw / 2;
    int sp = cur_setpoint();
    if (sp < SP_MIN) sp = SP_MIN; else if (sp > SP_MAX) sp = SP_MAX;
    int total = SP_MAX - SP_MIN + 2 * g_pad;
    int ang = 90 + (360 - SWEEP) / 2 + SWEEP * (sp - (SP_MIN - g_pad)) / total;        /* the knob's angle, degrees */
    int kx = a.x1 + w / 2 + r * lv_trigo_sin(ang + 90) / 32767;
    int ky = a.y1 + w / 2 + r * lv_trigo_sin(ang) / 32767;
    int tol = (aw / 2 + aw / 3) * 5 / 2;                                                 /* 2.5 knob radii */
    long dx = p.x - kx, dy = p.y - ky;
    return dx * dx + dy * dy <= (long)tol * tol;
}

static void on_arc(lv_event_t * e) {
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_PRESSED) {
        g_ignore = !press_on_knob();
    } else if (c == LV_EVENT_VALUE_CHANGED) {
        if (g_ignore) {                                          /* not the knob: put it back where it was */
            int sp = cur_setpoint();
            lv_arc_set_value(g_arc, sp < SP_MIN ? SP_MIN : sp > SP_MAX ? SP_MAX : sp);
            return;
        }
        int v = lv_arc_get_value(g_arc);                         /* the ring is a little longer than the range: stop the knob at its ends */
        if (v < SP_MIN) lv_arc_set_value(g_arc, SP_MIN);
        else if (v > SP_MAX) lv_arc_set_value(g_arc, SP_MAX);
        g_drag = 1;
        adjusting();
        thermo_ring_update();
    } else if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) {
        if (g_ignore) { g_ignore = 0; return; }
        if (!g_drag) return;
        g_drag = 0;
        int v = snap(lv_arc_get_value(g_arc));
        lv_arc_set_value(g_arc, v);
        hold(v);
        adjusting();
        pin_gate(apply_cb, (void *)(intptr_t)v);
        thermo_ring_update();
    }
}

static void on_step(lv_event_t * e) {
    int up = (int)(intptr_t)lv_event_get_user_data(e);
    int cur = cur_setpoint();
    if (cur < SP_MIN) cur = 170;     /* no setpoint known yet: step from 17.0 °C */
    int v = snap(cur + (up ? 5 : -5));
    lv_arc_set_value(g_arc, v);
    hold(v);
    adjusting();
    pin_gate(up ? up_cb : down_cb, NULL);
    thermo_ring_update();
}

static void swap_cb(void * var, int32_t v);
static void on_delete(lv_event_t * e) {
    if (lv_event_get_target(e) != g_root) return;
    lv_anim_del(g_root, swap_cb);
    g_root = g_arc = g_state = g_sub = g_mi = g_pl = NULL; g_lock_last = -1; g_lock_root = NULL;
    g_row = g_flame = g_flame_pc = g_tap = g_tap_pc = g_cross = NULL;
    memset(g_el, 0, sizeof g_el);
    g_swapping = 0;
    g_drag = 0;
    g_col = 0xffffffff;
}

static lv_obj_t * round_btn(lv_obj_t * parent, int sz, const char * sym, int up) {
    lv_obj_t * b = lv_btn_create(parent);
    lv_obj_set_size(b, sz, sz);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(THEME_BTN_ACCENT), 0);
    lv_obj_set_ext_click_area(b, sz / 5);
    lv_obj_add_event_cb(b, on_step, LV_EVENT_CLICKED, (void *)(intptr_t)up);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, sym);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, SF(24), 0);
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

/* One element: font step, centre height and colour. Sets what changed only; places the three parts. */
static void elem_place(elem_t * e, int step, int yc, uint32_t col) {
    const lv_font_t * f = SF(STEP_DESIGN[step]);
    if (e->step != step + 1) {
        e->step = step + 1;
        lv_obj_set_style_text_font(e->dig, f, 0);
        lv_obj_set_style_text_font(e->pre, f, 0);
        ui_label_set_text(e->pre, STEP_PREFIX[step] ? e->prefix : "");     /* the digit fonts have no letters */
        lv_obj_set_style_text_opa(e->pre, STEP_PREFIX[step], 0);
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
    int wp = STEP_PREFIX[step] ? lv_txt_get_width(e->prefix, (uint32_t)strlen(e->prefix), f, 0, LV_TEXT_FLAG_NONE) : 0;
    int rs = lh * 21 / 100; if (rs < 7) rs = 7;
    int gap = rs / 6 + 1;
    int x0 = g_cx - (wp + wd + gap + rs) / 2, y0 = yc - lh / 2;
    lv_obj_set_size(e->ring, rs, rs);
    lv_obj_set_style_border_width(e->ring, rs >= 12 ? rs / 6 : 1, 0);
    lv_obj_set_pos(e->pre, x0, y0);
    lv_obj_set_pos(e->dig, x0 + wp, y0);
    lv_obj_set_pos(e->ring, x0 + wp + wd + gap, y0 + lh * 3 / 100);       /* the top of the ring on the top of the digits */
}

static void layout_static(void) {            /* the end positions of the state g_top */
    for (int i = 0; i < 2; i++) {
        int top = i == g_top;
        elem_place(&g_el[i], top ? 0 : 5, top ? g_yt : g_yb, top ? big_col(i) : small_col(i));
    }
}

/* v 0..1000. First half: the sizes swap in place. Second half: the places swap. */
static void swap_cb(void * var, int32_t v) {
    (void)var;
    if (!g_root) return;
    int p1 = v < 500 ? ease1000(v * 2) : 1000;
    int p2 = v > 500 ? ease1000((v - 500) * 2) : 0;
    int a = g_from, b = 1 - g_from;           /* a: top and big -> bottom and small. b: the other way */
    int sa = (p1 * 5 + 500) / 1000, sb = 5 - sa;
    elem_place(&g_el[a], sa, g_yt + (g_yb - g_yt) * p2 / 1000, mix(big_col(a), small_col(a), p1));
    elem_place(&g_el[b], sb, g_yb - (g_yb - g_yt) * p2 / 1000, mix(small_col(b), big_col(b), p1));
}
static void swap_done(lv_anim_t * a) {
    (void)a;
    if (!g_root) return;
    g_swapping = 0;
    layout_static();
}
static void swap_start(int new_top) {
    if (g_swapping) { lv_anim_del(g_root, swap_cb); g_swapping = 0; layout_static(); }   /* finish the one that runs at once */
    g_from = g_top;
    g_top = new_top;
    g_swapping = 1;
    swap_cb(NULL, 0);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, g_root);
    lv_anim_set_exec_cb(&a, swap_cb);
    lv_anim_set_values(&a, 0, 1000);
    lv_anim_set_time(&a, SWAP_MS);
    lv_anim_set_path_cb(&a, lv_anim_path_linear);
    lv_anim_set_ready_cb(&a, swap_done);
    lv_anim_start(&a);
}

lv_obj_t * thermo_ring_create(lv_obj_t * parent, int d) {
    g_d = d;
    g_drag = 0; g_adj_until = 0; g_hold_until = 0; g_col = 0xffffffff; g_fcol = g_tcol = 0; g_dirty = 0; g_ignore = 0;
    int aw = d >= 300 ? 20 : 16;                              /* ring width */
    int m = aw / 3 + 8;                                       /* room around the ring for the knob (it is wider than the ring) and its shadow */
    g_root = lv_obj_create(parent);
    lv_obj_remove_style_all(g_root);
    lv_obj_set_size(g_root, d + 2 * m, d + 2 * m);
    lv_obj_clear_flag(g_root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(g_root, on_delete, LV_EVENT_DELETE, NULL);
    int cx = d / 2 + m, cy = d / 2 + m;

    g_arc = lv_arc_create(g_root);
    lv_obj_set_size(g_arc, d, d);
    lv_obj_set_pos(g_arc, m, m);
    lv_arc_set_rotation(g_arc, 90 + (360 - SWEEP) / 2);       /* the gap at the bottom */
    lv_arc_set_bg_angles(g_arc, 0, SWEEP);
    lv_arc_set_range(g_arc, SP_MIN, SP_MAX);
    lv_arc_set_value(g_arc, 200);
    lv_obj_set_style_arc_width(g_arc, aw, LV_PART_MAIN);
    lv_obj_set_style_arc_width(g_arc, aw, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(g_arc, true, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(g_arc, true, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(g_arc, lv_color_hex(COL_TRACK), LV_PART_MAIN);
    lv_obj_set_style_arc_color(g_arc, lv_color_hex(COL_IDLE), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(g_arc, lv_color_hex(0xffffff), LV_PART_KNOB);
    lv_obj_set_style_bg_opa(g_arc, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_pad_all(g_arc, aw / 3, LV_PART_KNOB);
    lv_obj_set_style_shadow_width(g_arc, 6, LV_PART_KNOB);
    lv_obj_set_style_shadow_opa(g_arc, LV_OPA_40, LV_PART_KNOB);
    lv_obj_set_style_bg_opa(g_arc, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_all(g_arc, 0, 0);
    lv_obj_set_ext_click_area(g_arc, aw);
    lv_obj_add_event_cb(g_arc, on_arc, LV_EVENT_ALL, NULL);
    lv_obj_clear_flag(g_arc, LV_OBJ_FLAG_SCROLL_CHAIN | LV_OBJ_FLAG_GESTURE_BUBBLE);

    /* icons row, centred at cy - 0.30 d */
    const lv_font_t * f_small = SF(18);
    int ih = lv_font_get_line_height(f_small);
    g_row = lv_obj_create(g_root);
    lv_obj_remove_style_all(g_row);
    lv_obj_set_size(g_row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(g_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(g_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(g_row, SX(6), 0);
    lv_obj_clear_flag(g_row, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    g_flame    = mk_img(g_row, &icon_flame, ih);
    flame_anim_attach(g_flame);
    g_flame_pc = mk_label(g_row, f_small, COL_HEAT);
    g_tap      = mk_img(g_row, &icon_faucet, ih);
    g_tap_pc   = mk_label(g_row, f_small, COL_HOTTAP);
    g_cross = lv_obj_create(g_row);                           /* a red circle with a cross: no answer */
    lv_obj_remove_style_all(g_cross);
    lv_obj_set_size(g_cross, ih + 2, ih + 2);
    lv_obj_set_style_radius(g_cross, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(g_cross, 2, 0);
    lv_obj_set_style_border_color(g_cross, lv_color_hex(COL_HOTTAP), 0);
    lv_obj_clear_flag(g_cross, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t * x = lv_label_create(g_cross);
    lv_label_set_text(x, LV_SYMBOL_CLOSE);
    lv_obj_set_style_text_font(x, SF(14), 0);
    lv_obj_set_style_text_color(x, lv_color_hex(COL_HOTTAP), 0);
    lv_obj_center(x);
    ui_obj_add_flag(g_cross, LV_OBJ_FLAG_HIDDEN);
    ui_obj_add_flag(g_flame_pc, LV_OBJ_FLAG_HIDDEN);
    ui_obj_add_flag(g_tap_pc, LV_OBJ_FLAG_HIDDEN);
    lv_obj_update_layout(g_row);
    lv_obj_align(g_row, LV_ALIGN_TOP_MID, 0, cy - d * 30 / 100 - ih / 2);

    /* the two elements: the room temperature and the setpoint (see the top of this file) */
    g_cx = cx; g_yt = cy - d * 3 / 100 - SY(4); g_yb = cy + d * 17 / 100;
    for (int i = 0; i < 2; i++) {
        elem_t * e = &g_el[i];
        e->prefix = i == 0 ? tr("In huis ", "Indoors ") : tr("Streef ", "Setpoint ");
        e->pre = mk_label(g_root, SF(22), THEME_TEXT_HI);
        e->dig = mk_label(g_root, SF(100), THEME_TEXT_HI);
        e->ring = lv_obj_create(g_root);                      /* the degree sign: a ring, the same at every size */
        lv_obj_remove_style_all(e->ring);
        lv_obj_set_style_radius(e->ring, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(e->ring, 2, 0);
        lv_obj_clear_flag(e->ring, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        snprintf(e->num, sizeof e->num, "--.-");
        lv_label_set_text(e->dig, e->num);
        e->step = 0; e->col = 0xffffffff;
    }
    g_top = 0; g_swapping = 0;
    layout_static();

    /* -/+ in the open bottom of the ring: the ring starts out of them (their middle is on the end of the ring), the state text between them */
    int bs = d * 21 / 100;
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
        g_pad = pad;
        lv_arc_set_range(g_arc, SP_MIN - pad, SP_MAX + pad);
    }
    lv_obj_t * mi = round_btn(g_root, bs, LV_SYMBOL_MINUS, 0);
    lv_obj_t * pl = round_btn(g_root, bs, LV_SYMBOL_PLUS, 1);
    g_mi = mi; g_pl = pl;
    lv_obj_set_pos(mi, cx - bx - bs / 2, cy + by - bs / 2);
    lv_obj_set_pos(pl, cx + bx - bs / 2, cy + by - bs / 2);
    /* the state text between them: on the line through the middle of the buttons (with a second line: the two around it) */
    int tw = 2 * (bx - bs / 2) - SX(8);
    g_tw = tw; g_by = by;
    g_state = mk_label(g_root, SF(18), THEME_TEXT_DIM);
    lv_obj_set_width(g_state, tw);
    lv_label_set_long_mode(g_state, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(g_state, LV_TEXT_ALIGN_CENTER, 0);
    g_sub = mk_label(g_root, SF(12), THEME_TEXT_DIM);
    lv_obj_set_width(g_sub, tw);
    lv_label_set_long_mode(g_sub, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(g_sub, LV_TEXT_ALIGN_CENTER, 0);
    g_state_big = 1; g_has_sub = -1;

    thermo_ring_update();
    return g_root;
}

static void fmt1(char * out, size_t n, float v) { snprintf(out, n, "%.1f", (double)v); }

static void show_icon(lv_obj_t * o, int on) {
    if (on) ui_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN); else ui_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}
static void set_pct(lv_obj_t * l, int mod) {
    if (mod > 0 && mod <= 100) { ui_label_set_text_fmt(l, "%d%%", mod); show_icon(l, 1); }
    else show_icon(l, 0);
}

void thermo_ring_set_locked(int locked) {
    if (!g_arc || !g_mi || !g_pl) return;
    if (locked == g_lock_last && g_root == g_lock_root) return;
    g_lock_last = locked; g_lock_root = g_root;
    lv_obj_t * o[3] = { g_arc, g_mi, g_pl };
    for (int i = 0; i < 3; i++) {
        if (locked) lv_obj_clear_flag(o[i], LV_OBJ_FLAG_CLICKABLE); else lv_obj_add_flag(o[i], LV_OBJ_FLAG_CLICKABLE);
    }
    lv_obj_set_style_opa(g_mi, locked ? LV_OPA_40 : LV_OPA_COVER, 0);
    lv_obj_set_style_opa(g_pl, locked ? LV_OPA_40 : LV_OPA_COVER, 0);
    lv_obj_set_style_opa(g_arc, locked ? LV_OPA_70 : LV_OPA_COVER, LV_PART_KNOB);
}

void thermo_ring_update(void) {
    if (!g_root || !g_arc) return;
    time_t now = time(NULL);
    int sp = cur_setpoint();
    int adj = g_drag || g_adj_until > now;
    char b[48], c[24];

    if (!g_drag && sp >= SP_MIN && sp <= SP_MAX) lv_arc_set_value(g_arc, sp);
    int shown_sp = g_drag ? snap(lv_arc_get_value(g_arc)) : sp;

    /* the two elements: texts first, then the swap when the state changed */
    float room = toon_state.indoor_temp;
    if (room > 0) fmt1(c, sizeof c, room); else snprintf(c, sizeof c, "--.-");
    if (strcmp(g_el[0].num, c) != 0) { snprintf(g_el[0].num, sizeof g_el[0].num, "%s", c); lv_label_set_text(g_el[0].dig, c); g_dirty = 1; }
    if (shown_sp >= SP_MIN) snprintf(c, sizeof c, "%d.%d", shown_sp / 10, shown_sp % 10); else snprintf(c, sizeof c, "--");
    if (strcmp(g_el[1].num, c) != 0) { snprintf(g_el[1].num, sizeof g_el[1].num, "%s", c); lv_label_set_text(g_el[1].dig, c); g_dirty = 1; }
    (void)b;
    int want_top = adj && shown_sp >= SP_MIN ? 1 : 0;
    if (want_top != g_top) { g_dirty = 0; swap_start(want_top); }
    else if (g_dirty && !g_swapping) { g_dirty = 0; layout_static(); }

    /* boiler state */
    int mod = toon_state.boiler_type == 0 ? (int)(toon_state.modulation_level + 0.5f) : 0;
    int cold = water_available() && water_now_lpm() > 0.05f && !toon_state.dhw_on;
    uint32_t col = COL_IDLE, scol = COL_OFF;
    const char * txt; char sub[40] = "";
    int f = 0, t = 0, x = 0;
    if (!toon_state.connected) {
        x = 1; col = COL_OFF; scol = COL_HOTTAP; txt = tr("Niet bereikbaar", "Not reachable");
    } else if (boxtalk_preheat_shown()) {
        char eta[32];
        boxtalk_preheat_eta(eta, sizeof eta);
        f = 1; scol = COL_PRE; txt = tr("Voorverwarmen", "Pre-heating");
        snprintf(sub, sizeof sub, tr("naar %.1f°%s", "to %.1f°%s"), (double)boxtalk_preheat_target(), eta);
        flame_col(COL_PRE);
    } else if (toon_state.burner_on) {
        f = 1; col = COL_HEAT; scol = COL_HEAT; txt = tr("Verwarmen", "Heating");
        flame_col(COL_HEAT);
        if (toon_state.dhw_on) {                 /* both flags: the burner heats and hot water is asked: both icons */
            t = 1; snprintf(sub, sizeof sub, "%s", tr("en warm water", "and hot water"));
            tap_col(COL_HOTTAP);
        } else if (cold) { t = 1; snprintf(sub, sizeof sub, "%s", tr("en koud water", "and cold water")); }
    } else if (toon_state.dhw_on) {
        t = 1; scol = COL_HOTTAP; txt = tr("Warm water", "Hot water");
        tap_col(COL_HOTTAP);
    } else if (cold) {
        t = 1; scol = COL_COLD; txt = tr("Koud water", "Cold water");
        tap_col(COL_COLD);
    } else {
        txt = tr("Ketel rust", "Boiler idle");
    }
    if (f && toon_state.burner_on && !boxtalk_preheat_shown()) set_pct(g_flame_pc, mod); else show_icon(g_flame_pc, 0);
    if (t && toon_state.dhw_on && !toon_state.burner_on) set_pct(g_tap_pc, mod); else show_icon(g_tap_pc, 0);      /* one percentage: at the flame when both show */
    if (f && t && !toon_state.dhw_on) tap_col(COL_COLD);
    show_icon(g_flame, f); show_icon(g_tap, t); show_icon(g_cross, x);
    {   /* a long word takes the smaller font, so it fits between the buttons */
        const lv_font_t * fb = SF(18);
        int big = lv_txt_get_width(txt, (uint32_t)strlen(txt), fb, 0, LV_TEXT_FLAG_NONE) <= g_tw;
        if (big != g_state_big) { g_state_big = big; lv_obj_set_style_text_font(g_state, big ? fb : SF(14), 0); }
        int has_sub = sub[0] != 0;
        if (has_sub != g_has_sub) {                 /* one line: on the line of the buttons; two lines: around it */
            g_has_sub = has_sub;
            lv_obj_align(g_state, LV_ALIGN_CENTER, 0, g_by - (has_sub ? SY(9) : 0));
            lv_obj_align(g_sub, LV_ALIGN_CENTER, 0, g_by + SY(10));
        }
    }
    ui_label_set_text(g_state, txt);
    ui_obj_set_style_text_color(g_state, lv_color_hex(scol), 0);
    ui_label_set_text(g_sub, sub);
    if (col != g_col) {
        g_col = col;
        lv_obj_set_style_arc_color(g_arc, lv_color_hex(col), LV_PART_INDICATOR);
    }
}
