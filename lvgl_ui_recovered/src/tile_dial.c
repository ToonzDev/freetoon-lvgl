/* See tile_dial.h. */
#include "tile_dial.h"
#include "thermo_ring.h"
#include "screens.h"
#include "display.h"
#include "i18n.h"
#include "settings.h"
#include "theme.h"
#include "ui_lazy.h"
#include "boxtalk.h"
#include "thermostat.h"
#include "thermo_quick.h"
#include "thermo_bar.h"
#include "preset_temps.h"
#include "schedule.h"
#include "pin_modal.h"
#include "retoon_hvac_ui.h"
#include <stdio.h>
#include <string.h>
#include <stdint.h>

#define T1 (DISP_VER < 600)

static lv_obj_t * g_tile, * g_ring;
static lv_obj_t * g_bar;          /* a holiday: the bar over the stands (thermo_bar.c) */
static lv_obj_t * g_bolt[4];      /* the bolt of the stand that the boost runs on (hidden otherwise) */
static lv_obj_t * g_strip[4];     /* the stands' colour strips: the stand that the boost runs on shows a bolt instead */
static lv_obj_t * g_pre[4], * g_name[4], * g_temp[4];    /* the stands, their names and temperatures (NULL: no room) */
static lv_obj_t * g_info, * g_boiler, * g_pct, * g_prog; /* the state in words: beside a low ring; g_prog alone: under a small one */
static lv_obj_t * g_hvac;      /* "Verwarming staat uit in ReToon" (retoon_hvac_ui.h) */
static lv_event_cb_t g_open;

static int text_w(const char * t, const lv_font_t * f) { return lv_txt_get_width(t, (uint32_t)strlen(t), f, 0, LV_TEXT_FLAG_NONE); }

/* A holiday or "vandaag als" holds the thermostat: as on the thermostat screen the stands then take no choice. */
static int stands_locked(void) { return thermo_holiday_active() || thermo_dayas_running(); }

/* A stand: as on the classic thermostat tile (screen_home.c preset_apply): with the program on, switch the program's
 * stand; otherwise set the stand and stay manual. */
static void preset_cb(void * ctx) {
    int s = (int)(intptr_t)ctx;
    thermo_boost_forget();                                   /* a stand of your own: the boost is over, the new one stays */
    thermo_ring_drop_hold();
    if (!thermo_schedule_on() || toon_state.program_state == 0) thermostat_set_manual_preset(s);
    else                                                         thermostat_set_program(s);
}
static void on_preset(lv_event_t * e) {
    if (stands_locked()) { if (g_open) g_open(e); return; }      /* the thermostat screen says why, and has the Stop button */
    pin_gate(preset_cb, lv_event_get_user_data(e));
}

static void on_tile_delete(lv_event_t * e) {
    if (lv_event_get_target(e) != g_tile) return;
    g_tile = g_ring = g_info = g_boiler = g_pct = g_prog = g_hvac = g_bar = NULL;
    for (int i = 0; i < 4; i++) g_pre[i] = g_name[i] = g_temp[i] = g_strip[i] = g_bolt[i] = NULL;
}

static lv_obj_t * label(lv_obj_t * parent, const lv_font_t * f, const char * text) {
    lv_obj_t * l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, f, 0);
    lv_label_set_text(l, text);
    return l;
}

static void ring_at(int cx, int cy, int d, int flags) {
    if (d < 72) d = 72;                           /* a tile of one row (the editor makes none): still a ring */
    g_ring = thermo_ring_create(g_tile, d, THERMO_RING_TILE | flags, g_open);
    if (g_ring) lv_obj_set_pos(g_ring, cx - lv_obj_get_style_width(g_ring, 0) / 2, cy - lv_obj_get_style_height(g_ring, 0) / 2);
}

static void stand(int i, int x, int y, int w, int h, int temps) {
    static const char * const nl[4] = { "Comfort", "Thuis", "Slapen", "Weg" };
    static const char * const en[4] = { "Comfort", "Home", "Sleep", "Away" };
    lv_obj_t * b = lv_btn_create(g_tile);
    g_pre[i] = b;
    lv_obj_set_size(b, w, h);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_style_radius(b, 10, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_set_style_border_width(b, 0, 0);
    lv_obj_set_ext_click_area(b, 3);
    lv_obj_add_event_cb(b, on_preset, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    int bar = w >= 96;                                       /* the colour the stand has in the schedule */
    /* one size for all four: the longest name with what stands beside it */
    int lead = bar ? 22 : 0, tail = temps ? text_w("20.5\xC2\xB0", &lv_font_montserrat_16) + 18 : 12;
    const lv_font_t * f = &lv_font_montserrat_16;
    if (text_w("Comfort", f) + lead + tail > w) f = &lv_font_montserrat_14;
    if (text_w("Comfort", f) + lead + tail > w) f = &lv_font_montserrat_12;
    if (bar) {
        lv_obj_t * s = lv_obj_create(b);
        lv_obj_remove_style_all(s);
        lv_obj_set_size(s, 6, h * 45 / 100);
        lv_obj_align(s, LV_ALIGN_LEFT_MID, 8, 0);
        lv_obj_set_style_bg_color(s, lv_color_hex(schedule_state_color(i)), 0);
        lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(s, 3, 0);
        lv_obj_clear_flag(s, LV_OBJ_FLAG_CLICKABLE);
        g_strip[i] = s;
    }
    g_bolt[i] = label(b, T1 ? &lv_font_montserrat_12 : &lv_font_montserrat_14, LV_SYMBOL_CHARGE);
    lv_obj_set_style_text_color(g_bolt[i], lv_color_hex(THERMO_BOOST), 0);
    lv_obj_align(g_bolt[i], LV_ALIGN_LEFT_MID, bar ? 7 : 6, 0);
    lv_obj_add_flag(g_bolt[i], LV_OBJ_FLAG_HIDDEN);
    g_name[i] = label(b, f, settings.language == LANG_EN ? en[i] : nl[i]);
    if (bar) lv_obj_align(g_name[i], LV_ALIGN_LEFT_MID, lead, 0); else lv_obj_center(g_name[i]);
    if (temps) {
        g_temp[i] = label(b, f, "");
        lv_obj_align(g_temp[i], LV_ALIGN_RIGHT_MID, -10, 0);
    }
}

/* Over the stands while a holiday runs: one bar with Weg, the end and Stoppen... */
static void hol_bar(int x, int y, int w, int h) {
    g_bar = thermo_bar_create(g_tile, x, y, w, h, g_open);
}

/* Beside a low ring: what the boiler does, its percentage, and the program. */
static void info(int x, int w, int h) {
    g_info = lv_obj_create(g_tile);
    lv_obj_remove_style_all(g_info);
    lv_obj_set_size(g_info, w, h);
    lv_obj_set_pos(g_info, x, 0);
    lv_obj_set_flex_flow(g_info, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(g_info, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(g_info, 2, 0);
    lv_obj_clear_flag(g_info, LV_OBJ_FLAG_SCROLLABLE);
    if (g_open) lv_obj_add_event_cb(g_info, g_open, LV_EVENT_CLICKED, NULL);
    g_boiler = label(g_info, &lv_font_montserrat_16, "");
    g_pct    = label(g_info, &lv_font_montserrat_14, "");
    g_prog   = label(g_info, &lv_font_montserrat_16, "");
    lv_obj_set_width(g_boiler, w);                            /* a text of two words that is too long goes on a second line */
    lv_obj_set_width(g_prog, w);
    lv_obj_set_style_pad_top(g_prog, 10, 0);
    ui_obj_set_style_text_color(g_pct, lv_color_hex(THEME_TEXT_DIM), 0);
}

#define KNOB 6                                    /* room for the knob, which is wider than the ring */
static int ring_h(int d) { return d * 93 / 100; } /* a ring of width d is this high: it is open at the bottom */
static int ring_for(int w, int h) {               /* the largest ring in w x h */
    int d = (h - KNOB / 2) * 100 / 93 - KNOB;
    return d < w - KNOB ? d : w - KNOB;
}

/* corner: what the gear takes of the height at the top right (0: nothing). */
static void place(int cw, int ch, int corner) {
    int gap = T1 ? 8 : 10;
    /* wide: the ring at the left, the stands (or, in a low tile, the state in words) at the right */
    int d = ring_for(cw, ch), colw = cw - (d + KNOB) - gap;
    if (colw >= (T1 ? 68 : 84)) {
        int maxw = T1 ? 190 : 240, maxh = T1 ? 48 : 58, rh = (ch - 3 * 8) / 4, y0 = 0;
        int stands = rh >= (T1 ? 32 : 38), vgap = 8, under = (ch - corner - 3 * 8) / 4;
        if (corner > 0 && under < 38) { vgap = 5; under = (ch - corner - 3 * 5) / 4; }
        if (colw > maxw) colw = maxw;
        if (corner > 0 && under >= 32) { rh = under; y0 = corner; }   /* the stands start below the gear */
        else vgap = 8;
        if (rh > maxh) { rh = maxh; if ((ch - 4 * rh - 3 * 8) / 2 > y0) y0 = (ch - 4 * rh - 3 * 8) / 2; }
        int x0 = (cw - (d + KNOB + gap + colw)) / 2, x1 = x0 + d + KNOB + gap;
        ring_at(x0 + (d + KNOB) / 2, (ch - ring_h(d)) / 2 + d / 2 + 1, d, stands ? 0 : THERMO_RING_BESIDE);
        if (stands) {
            for (int i = 0; i < 4; i++) stand(i, x1, y0 + i * (rh + vgap), colw, rh, colw >= (T1 ? 136 : 140));
            hol_bar(x1, y0, colw, 4 * rh + 3 * vgap);
        }
        else info(x1 - 2, colw + 8, ch);                      /* a little into the padding of the tile: the words are long */
        return;
    }
    /* tall: the stands under the ring, as long as the ring stays large enough */
    int bh = T1 ? 32 : 38, one = text_w("Comfort", &lv_font_montserrat_14) + 8 <= (cw - 3 * 6) / 4;
    int out = cw < 120 ? 5 : 0, g2 = out ? 4 : 6;             /* a narrow tile: its padding is needed for the names */
    int below = one ? bh : 2 * bh + 6, e = ring_for(cw, ch - below - gap);
    if (e >= (T1 ? 118 : 140) || (e >= (cw - KNOB) * 9 / 10 && e >= 96)) {
        int high = ring_h(e) + KNOB / 2 + gap + below, y0 = (ch - high) / 2, by = y0 + high - below;
        ring_at(cw / 2, y0 + KNOB / 2 + e / 2, e, 0);
        for (int i = 0; i < 4; i++) {
            int w = one ? (cw - 18) / 4 : (cw + 2 * out - g2) / 2;
            if (one) stand(i, i * (w + 6), by, w, bh, 0);
            else     stand(i, (i & 1) * (w + g2) - out, by + (i >> 1) * (bh + 6), w, bh, w >= (T1 ? 118 : 128));
        }
        hol_bar(one ? 0 : -out, by, one ? cw : cw + 2 * out, one ? bh : 2 * bh + 6);
        return;
    }
    /* the ring alone. A small one has no words: the program goes under it when there is room */
    int line = d < 143 && ch - ring_h(d) >= 34 ? 26 : 0;
    ring_at(cw / 2, (ch - line - ring_h(d)) / 2 + d / 2 + 1, d, line ? THERMO_RING_BESIDE : THERMO_RING_PROGRAM);
    if (line) {
        g_prog = label(g_tile, T1 ? &lv_font_montserrat_14 : &lv_font_montserrat_16, "");
        lv_obj_align(g_prog, LV_ALIGN_TOP_MID, 0, (ch - line - ring_h(d)) / 2 + ring_h(d) + 8);
    }
}

void td_tile_build(lv_obj_t * tile, lv_obj_t * title, lv_event_cb_t on_open, int keep_bottom) {
    g_tile = tile;
    g_open = on_open;
    lv_obj_add_event_cb(tile, on_tile_delete, LV_EVENT_DELETE, NULL);
    if (title) ui_obj_add_flag(title, LV_OBJ_FLAG_HIDDEN);   /* the ring says what it is */

    lv_obj_update_layout(tile);
    int cw = lv_obj_get_content_width(tile), ch = lv_obj_get_content_height(tile);
    lv_area_t a;
    lv_obj_get_content_coords(tile, &a);
    place(cw, ch, keep_bottom > a.y1 ? keep_bottom - a.y1 : 0);

    /* ReToon's thermostat off: over the whole tile */
    if (rt_hvac_ui_active()) {
        g_hvac = rt_hvac_banner_create_ex(tile, cw, 14, 1);
        lv_obj_align(g_hvac, LV_ALIGN_BOTTOM_MID, 0, 0);
    }
    td_tile_update();
}

static void update_stands(void) {
    int on = thermo_schedule_on(), lock = stands_locked(), org = boxtalk_temp_override_origin();
    int hol = thermo_holiday_active(), run = thermo_boost_active() && !lock;
    int hi = (toon_state.active_state >= 0 && toon_state.active_state <= 3) ? toon_state.active_state : org;
    for (int i = 0; i < 4; i++) {
        /* a holiday: the bar over the stands (and the boost button) takes their place */
        if (hol) ui_obj_add_flag(g_pre[i], LV_OBJ_FLAG_HIDDEN); else ui_obj_clear_flag(g_pre[i], LV_OBJ_FLAG_HIDDEN);
        /* the stand that runs has a border, and is filled while the program runs (in Handmatig: the border only) */
        int act = !lock && i == hi, fill = act && on, bst = act && run;     /* bst: the boost runs on it: orange, with a bolt */
        ui_obj_set_style_border_width(g_pre[i], act ? 2 : 0, 0);
        ui_obj_set_style_border_color(g_pre[i], lv_color_hex(bst ? THERMO_BOOST : settings.home_light_mode ? 0x1e2838 : 0xffffff), 0);
        ui_obj_set_style_bg_color(g_pre[i], lv_color_hex(bst ? THERMO_BOOST_BG : fill ? THERMO_STAND_ON : lock ? THEME_ROW_BG : THERMO_STAND_BG), 0);
        lv_color_t tc = lv_color_hex(fill || bst ? (bst && settings.home_light_mode ? 0x1e2838 : 0xffffff) : lock ? THEME_TEXT_MUTED : settings.home_light_mode ? 0x1e2838 : THEME_TEXT_HI);
        ui_obj_set_style_text_color(g_name[i], tc, 0);
        if (g_strip[i]) { if (bst) ui_obj_add_flag(g_strip[i], LV_OBJ_FLAG_HIDDEN); else ui_obj_clear_flag(g_strip[i], LV_OBJ_FLAG_HIDDEN); }
        {   /* the boost: a bolt in the place of the strip, or (no strip) before the name when there is room; else only the border.
             * Without the boost everything stands where the stand was built: the name at the strip, or in the middle */
            const lv_font_t * nf = lv_obj_get_style_text_font(g_name[i], 0);
            int bolt = bst, room = lv_obj_get_width(g_pre[i]) - 4;
            if (bolt && !g_strip[i] && text_w(lv_label_get_text(g_name[i]), nf) + 2 * 16 > room) bolt = 0;
            if (bolt) ui_obj_clear_flag(g_bolt[i], LV_OBJ_FLAG_HIDDEN); else ui_obj_add_flag(g_bolt[i], LV_OBJ_FLAG_HIDDEN);
            if (g_strip[i]) lv_obj_align(g_name[i], LV_ALIGN_LEFT_MID, 22, 0);
            else if (bolt)  lv_obj_align(g_name[i], LV_ALIGN_CENTER, 8, 0);
            else            lv_obj_align(g_name[i], LV_ALIGN_CENTER, 0, 0);
        }
        if (!g_temp[i]) continue;
        ui_obj_set_style_text_color(g_temp[i], tc, 0);
        int v = preset_temps_get(i);
        if (v >= 500 && bst && settings.boost_target_centi >= 500 && lv_obj_get_width(g_pre[i]) >= (T1 ? 180 : 200))
            ui_label_set_text_fmt(g_temp[i], "%d.%d\xC2\xB0 " LV_SYMBOL_RIGHT " %d.%d\xC2\xB0", v / 100, v / 10 % 10,
                                  settings.boost_target_centi / 100, settings.boost_target_centi / 10 % 10);
        else if (v >= 500 && bst && settings.boost_target_centi >= 500)
            ui_label_set_text_fmt(g_temp[i], "%d.%d\xC2\xB0", settings.boost_target_centi / 100, settings.boost_target_centi / 10 % 10);
        else if (v >= 500) ui_label_set_text_fmt(g_temp[i], "%d.%d\xC2\xB0", v / 100, v / 10 % 10);
        else          ui_label_set_text(g_temp[i], "--");
    }
    if (g_bar) {
        if (hol) { ui_obj_clear_flag(g_bar, LV_OBJ_FLAG_HIDDEN); thermo_bar_update(g_bar); }
        else ui_obj_add_flag(g_bar, LV_OBJ_FLAG_HIDDEN);
    }
}

static void update_info(void) {
    uint32_t bc, pc;
    int pct, w = lv_obj_get_style_width(g_boiler, 0);
    const char * b = thermo_ring_boiler_text(&bc, &pct), * p = thermo_ring_program_text(1, &pc);
    if (boxtalk_preheat_shown() && text_w(b, &lv_font_montserrat_12) > w) b = tr("Voor-\nverwarmen", "Pre-heating");
    const lv_font_t * f = &lv_font_montserrat_16;            /* both lines in the largest size in which both fit */
    if (text_w(b, f) > w || text_w(p, f) > w) f = &lv_font_montserrat_14;
    if (text_w(b, f) > w || text_w(p, f) > w) f = &lv_font_montserrat_12;
    lv_obj_t * l[2] = { g_boiler, g_prog };
    for (int i = 0; i < 2; i++) {
        if (lv_obj_get_style_text_font(l[i], 0) != f) lv_obj_set_style_text_font(l[i], f, 0);
        ui_label_set_text(l[i], i ? p : b);
        ui_obj_set_style_text_color(l[i], lv_color_hex(i ? pc : bc), 0);
    }
    if (pct > 0 && pct <= 100) { ui_label_set_text_fmt(g_pct, "%d%%", pct); ui_obj_clear_flag(g_pct, LV_OBJ_FLAG_HIDDEN); }
    else ui_obj_add_flag(g_pct, LV_OBJ_FLAG_HIDDEN);
}

/* A preview of the tile for the "Tegel toevoegen" window (tile_preview.c); leaves the home tile's widgets alone. */
void td_tile_preview(lv_obj_t * tile, lv_obj_t * title) {
#define TD_STATE(X) X(g_tile) X(g_ring) X(g_bar) X(g_strip) X(g_bolt) X(g_pre) X(g_name) X(g_temp) X(g_info) X(g_boiler) X(g_pct) X(g_prog) X(g_hvac) X(g_open)
#define TD_SAVE(v) __typeof__(v) sv_##v; memcpy(&sv_##v, &v, sizeof v);
#define TD_LOAD(v) memcpy(&v, &sv_##v, sizeof v);
    TD_STATE(TD_SAVE)
    g_info = g_boiler = g_pct = g_prog = g_hvac = g_bar = NULL;
    memset(g_strip, 0, sizeof g_strip); memset(g_bolt, 0, sizeof g_bolt); memset(g_pre, 0, sizeof g_pre); memset(g_name, 0, sizeof g_name); memset(g_temp, 0, sizeof g_temp);
    td_tile_build(tile, title, NULL, 0);
    TD_STATE(TD_LOAD)
#undef TD_SAVE
#undef TD_LOAD
}

void td_tile_update(void) {
    if (!g_tile) return;
    rt_hvac_banner_sync(g_hvac);
    thermo_ring_update(g_ring);
    thermo_ring_set_locked(g_ring, thermo_dayas_running() || thermo_holiday_active());   /* - and + dim, a tap opens the thermostat screen */
    if (g_pre[0]) update_stands();
    if (g_info) update_info();
    else if (g_prog) {
        uint32_t c;
        ui_label_set_text(g_prog, thermo_ring_program_text(1, &c));
        ui_obj_set_style_text_color(g_prog, lv_color_hex(c), 0);
    }
}

#ifdef SIM
/* `dial-tile-test` in the simulator (sim.c). */
lv_obj_t * td_tile_sim_obj(int what, int i) { return what == 0 ? g_ring : what == 1 ? g_pre[i] : g_info; }
#endif
