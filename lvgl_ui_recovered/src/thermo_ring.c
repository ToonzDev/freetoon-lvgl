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
#define SWEEP  240           /* degrees of the ring; the open part (120) is at the bottom */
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

static lv_obj_t * g_root, * g_arc, * g_big, * g_deg, * g_small, * g_state, * g_sub;
static lv_obj_t * g_row, * g_flame, * g_flame_pc, * g_tap, * g_tap_pc, * g_cross;
static int    g_d;
static int    g_drag;          /* the knob is being dragged */
static time_t g_adj_until;     /* showing the setpoint big until then */
static time_t g_hold_until;    /* after a change: keep our value until the thermostat follows */
static int    g_hold_val;      /* tenths */
static uint32_t g_col = 0xffffffff;
static uint32_t g_fcol, g_tcol;    /* the colours of the flame and the tap now (set only when they change) */
static char     g_bigtxt[16];    /* what the big number says now: the labels are placed only when it changes */
/* The swap of the big number and the small line (room temperature <-> setpoint): the old texts (ghosts) slide up
 * and fade out while the new ones slide in from below and fade in, 440 ms. Only text opacity and a translate are
 * animated, with whole numbers: no layer, no float (the Toon 1 has no FPU). */
#define SWAP_MS 440
static lv_obj_t * g_big_o, * g_deg_o, * g_small_o;      /* the ghosts */
static int g_last_adj = -1;                              /* adj of the last update; -1 = none yet */
static int g_dy;                                         /* how far the texts slide, px */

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

static void on_arc(lv_event_t * e) {
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_VALUE_CHANGED) {
        g_drag = 1;
        adjusting();
        thermo_ring_update();
    } else if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) {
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
    g_root = g_arc = g_big = g_deg = g_small = g_state = g_sub = NULL;
    g_row = g_flame = g_flame_pc = g_tap = g_tap_pc = g_cross = NULL;
    g_big_o = g_deg_o = g_small_o = NULL;
    g_last_adj = -1;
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

/* put the big number and its degree sign where they belong (centred; the sign hangs at the top right) */
static void place_big(lv_obj_t * big, lv_obj_t * deg) {
    lv_obj_update_layout(big);
    lv_obj_align(big, LV_ALIGN_CENTER, -SX(8), -g_d * 3 / 100 - SY(4));
    lv_obj_align_to(deg, big, LV_ALIGN_OUT_RIGHT_TOP, 0, SY(4));
}

static void swap_set(lv_obj_t * o, int dy, int opa) {
    lv_obj_set_style_translate_y(o, dy, 0);
    lv_obj_set_style_text_opa(o, (lv_opa_t)opa, 0);
}
/* v 0..255: the old texts at the top of their slide, the new ones from below */
static void swap_cb(void * var, int32_t v) {
    (void)var;
    if (!g_big) return;
    int up = -g_dy * v / 255, from_below = g_dy * (255 - v) / 255;
    swap_set(g_big_o, up, 255 - v);   swap_set(g_deg_o, up, 255 - v);   swap_set(g_small_o, up, 255 - v);
    swap_set(g_big, from_below, v);   swap_set(g_deg, from_below, v);   swap_set(g_small, from_below, v);
}
static void swap_done(lv_anim_t * a) {
    (void)a;
    if (!g_big) return;
    ui_obj_add_flag(g_big_o, LV_OBJ_FLAG_HIDDEN); ui_obj_add_flag(g_deg_o, LV_OBJ_FLAG_HIDDEN); ui_obj_add_flag(g_small_o, LV_OBJ_FLAG_HIDDEN);
    swap_set(g_big, 0, 255); swap_set(g_deg, 0, 255); swap_set(g_small, 0, 255);
}
/* Copy what the main labels say now into the ghosts and start the slide. Call BEFORE the main labels get their new text. */
static void swap_start(void) {
    lv_anim_del(g_root, swap_cb);
    swap_done(NULL);                                   /* a swap still running: finish it at once */
    lv_label_set_text(g_big_o, lv_label_get_text(g_big));
    lv_label_set_text(g_deg_o, lv_label_get_text(g_deg));
    lv_label_set_text(g_small_o, lv_label_get_text(g_small));
    lv_obj_set_style_text_color(g_big_o, lv_obj_get_style_text_color(g_big, LV_PART_MAIN), 0);
    lv_obj_set_style_text_color(g_deg_o, lv_obj_get_style_text_color(g_deg, LV_PART_MAIN), 0);
    lv_obj_set_style_text_color(g_small_o, lv_obj_get_style_text_color(g_small, LV_PART_MAIN), 0);
    place_big(g_big_o, g_deg_o);
    lv_obj_clear_flag(g_big_o, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(g_deg_o, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(g_small_o, LV_OBJ_FLAG_HIDDEN);
    swap_cb(NULL, 0);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, g_root);
    lv_anim_set_exec_cb(&a, swap_cb);
    lv_anim_set_values(&a, 0, 255);
    lv_anim_set_time(&a, SWAP_MS);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    lv_anim_set_ready_cb(&a, swap_done);
    lv_anim_start(&a);
}

lv_obj_t * thermo_ring_create(lv_obj_t * parent, int d) {
    g_d = d;
    g_drag = 0; g_adj_until = 0; g_hold_until = 0; g_col = 0xffffffff; g_fcol = g_tcol = 0; g_bigtxt[0] = 0;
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

    /* the big number (digits only: the big fonts have no degree sign) and its degree sign */
    const lv_font_t * big = SF(100);
    g_big = mk_label(g_root, big, THEME_TEXT_HI);
    lv_label_set_text(g_big, "--.-");
    g_deg = mk_label(g_root, dim_unit_font(), THEME_TEXT_HI);
    lv_label_set_text(g_deg, "\xC2\xB0");
    lv_obj_align(g_big, LV_ALIGN_CENTER, -SX(8), -d * 3 / 100 - SY(4));
    lv_obj_update_layout(g_big);
    lv_obj_align_to(g_deg, g_big, LV_ALIGN_OUT_RIGHT_TOP, 0, SY(4));

    g_small = mk_label(g_root, SF(22), THEME_TEXT_HI);
    lv_obj_align(g_small, LV_ALIGN_CENTER, 0, d * 17 / 100);
    /* the ghosts of the swap: same fonts and places, hidden until a swap runs */
    g_dy = d * 56 / 1000;
    g_big_o = mk_label(g_root, big, THEME_TEXT_HI);
    g_deg_o = mk_label(g_root, dim_unit_font(), THEME_TEXT_HI);
    g_small_o = mk_label(g_root, SF(22), THEME_TEXT_HI);
    lv_obj_align(g_small_o, LV_ALIGN_CENTER, 0, d * 17 / 100);
    ui_obj_add_flag(g_big_o, LV_OBJ_FLAG_HIDDEN); ui_obj_add_flag(g_deg_o, LV_OBJ_FLAG_HIDDEN); ui_obj_add_flag(g_small_o, LV_OBJ_FLAG_HIDDEN);

    /* -/+ in the open bottom of the ring, the state text between them */
    int bs = d * 21 / 100;
    int bx = d * 38 / 100, by = d * 37 / 100;
    lv_obj_t * mi = round_btn(g_root, bs, LV_SYMBOL_MINUS, 0);
    lv_obj_t * pl = round_btn(g_root, bs, LV_SYMBOL_PLUS, 1);
    lv_obj_set_pos(mi, cx - bx - bs / 2, cy + by - bs / 2);
    lv_obj_set_pos(pl, cx + bx - bs / 2, cy + by - bs / 2);
    int tw = 2 * (bx - bs / 2) - SX(8);
    g_state = mk_label(g_root, SF(18), THEME_TEXT_DIM);
    lv_obj_set_width(g_state, tw);
    lv_label_set_long_mode(g_state, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(g_state, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(g_state, LV_ALIGN_CENTER, 0, d * 34 / 100 - SY(6));
    g_sub = mk_label(g_root, SF(12), THEME_TEXT_DIM);
    lv_obj_set_width(g_sub, tw);
    lv_label_set_long_mode(g_sub, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(g_sub, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(g_sub, LV_ALIGN_CENTER, 0, d * 34 / 100 + SY(14));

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

void thermo_ring_update(void) {
    if (!g_root || !g_arc) return;
    time_t now = time(NULL);
    int sp = cur_setpoint();
    int adj = g_drag || g_adj_until > now;
    char b[48], c[24];

    if (!g_drag && sp >= SP_MIN && sp <= SP_MAX) lv_arc_set_value(g_arc, sp);
    int shown_sp = g_drag ? snap(lv_arc_get_value(g_arc)) : sp;

    /* big number and the small line under it: worked out first, put on the labels after the swap started */
    float room = toon_state.indoor_temp;
    uint32_t bigcol, smallcol;
    if (adj && shown_sp >= SP_MIN) {
        snprintf(c, sizeof c, "%d.%d", shown_sp / 10, shown_sp % 10);
        bigcol = COL_ADJ; smallcol = THEME_TEXT_DIM;
        if (room > 0) { fmt1(b, sizeof b, room); char t2[48]; snprintf(t2, sizeof t2, tr("In huis %s\xC2\xB0", "Indoors %s\xC2\xB0"), b); snprintf(b, sizeof b, "%s", t2); }
        else snprintf(b, sizeof b, "%s", tr("In huis --", "Indoors --"));
    } else {
        if (room > 0) fmt1(c, sizeof c, room); else snprintf(c, sizeof c, "--.-");
        bigcol = THEME_TEXT_HI; smallcol = THEME_TEXT_HI;
        if (shown_sp >= SP_MIN) snprintf(b, sizeof b, tr("Streef %d.%d\xC2\xB0", "Setpoint %d.%d\xC2\xB0"), shown_sp / 10, shown_sp % 10);
        else snprintf(b, sizeof b, "%s", tr("Streef --", "Setpoint --"));
    }
    if (g_last_adj >= 0 && g_last_adj != adj) swap_start();      /* room <-> setpoint: slide the old out, the new in */
    g_last_adj = adj;
    ui_label_set_text(g_big, c);
    ui_obj_set_style_text_color(g_big, lv_color_hex(bigcol), 0);
    ui_obj_set_style_text_color(g_deg, lv_color_hex(bigcol), 0);
    ui_label_set_text(g_small, b);
    ui_obj_set_style_text_color(g_small, lv_color_hex(smallcol), 0);
    if (strcmp(g_bigtxt, lv_label_get_text(g_big)) != 0) {      /* place the digits and the degree sign only when the text changed */
        snprintf(g_bigtxt, sizeof g_bigtxt, "%s", lv_label_get_text(g_big));
        place_big(g_big, g_deg);
    }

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
        if (cold) { t = 1; snprintf(sub, sizeof sub, "%s", tr("en koud water", "and cold water")); }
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
    if (t && toon_state.dhw_on) set_pct(g_tap_pc, mod); else show_icon(g_tap_pc, 0);
    if (f && t && !toon_state.dhw_on) tap_col(COL_COLD);
    show_icon(g_flame, f); show_icon(g_tap, t); show_icon(g_cross, x);
    ui_label_set_text(g_state, txt);
    ui_obj_set_style_text_color(g_state, lv_color_hex(scol), 0);
    ui_label_set_text(g_sub, sub);
    if (col != g_col) {
        g_col = col;
        lv_obj_set_style_arc_color(g_arc, lv_color_hex(col), LV_PART_INDICATOR);
    }
}
