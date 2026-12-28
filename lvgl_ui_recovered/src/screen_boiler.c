/* Boiler page (thermostat screen > "Ketel..."): what the boiler is doing and its values.
 * Status and modulation on top, six value tiles under it, the water pressure coloured by what is
 * normal (green fine, orange nearly too low / a little high, red too low / too high).
 * "Alle velden" (OTGW only) opens the full list of the OpenTherm gateway (screen_heater_advanced.c).
 * Not here: the room air (humidity, CO2), which is on the climate tile. */
#include "screens.h"
#include "i18n.h"
#include "display.h"
#include "boxtalk.h"
#include "settings.h"
#include "theme.h"
#include "ui_lazy.h"
#include "ui_style.h"
#include "ui_page.h"
#include "airhist.h"      /* the pressure of the last day */
#include "waterpress.h"
#include "icons.h"
#include "energy.h"
#include <stdio.h>
#include <time.h>
#include <string.h>

#define MX(x) ((lv_coord_t)((x) * DISP_HOR / 800))     /* the mock-ups are drawn on 800 x 480 */
#define MY(y) ((lv_coord_t)((y) * DISP_VER / 480))

#define COL_HEAT   0xff6a2b
#define COL_HOTTAP 0xf04a3c
#define COL_COLD   0x4da6ff
#define COL_PRE    0xffaa44
#define COL_FLOW   0xff8866
#define COL_RET    0x66aaff

/* The pressure at rest over the last day (waterpress.h), from the hourly history; worked out once a minute. */
static float pressure_rest(float now_bar) {
    static float rest, for_bar;
    static long at;
    long t = (long)time(NULL);
    if (at && t >= at && t - at < 60 && for_bar == now_bar) return rest;
    float s[33];
    int n = airhist_pres_last(t - 24 * 3600, s, 32);
    s[n++] = now_bar;
    rest = n > 3 ? waterpress_rest(s, n) : 0;            /* a Toon that just started to record: not known */
    at = t; for_bar = now_bar;
    return rest;
}

static lv_obj_t * scr_root;
static lv_timer_t * tmr;
static lv_obj_t * st_icon_flame, * st_icon_tap, * st_cross, * st_text, * st_desc;
static lv_obj_t * mod_box, * mod_pct, * mod_bar, * mod_fill, * mod_kind;
static lv_obj_t * tile[6], * tile_val[6], * tile_sub[6];
static lv_obj_t * conn;

static void on_all_fields(lv_event_t * e) { (void)e; ui_push_owned(screen_heater_advanced_create()); }

static void on_delete(lv_event_t * e) {
    if (lv_event_get_target(e) != scr_root) return;
    if (tmr) { lv_timer_del(tmr); tmr = NULL; }
    scr_root = NULL;
}

static lv_obj_t * mk_img(lv_obj_t * par, const lv_img_dsc_t * src, int h, uint32_t col) {
    lv_obj_t * im = lv_img_create(par);
    lv_img_set_src(im, src);
    int ih = (int)src->header.h, z = ih > 0 ? h * 256 / ih : 256;
    lv_img_set_size_mode(im, LV_IMG_SIZE_MODE_REAL);
    lv_img_set_zoom(im, (uint16_t)(z < 64 ? 64 : z > 256 ? 256 : z));
    lv_obj_set_style_img_recolor(im, lv_color_hex(col), 0);
    lv_obj_set_style_img_recolor_opa(im, 255, 0);
    return im;
}

static void show(lv_obj_t * o, int on) {
    if (on) ui_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN); else ui_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

static void refresh(lv_timer_t * t) {
    (void)t;
    if (!scr_root) return;
    int ot = toon_state.boiler_type == 0;
    int mod = ot ? (int)(toon_state.modulation_level + 0.5f) : 0;
    int cold = water_available() && water_now_lpm() > 0.05f && !toon_state.dhw_on;
    const char * txt, * desc; uint32_t col = THEME_TEXT_DIM;
    int f = 0, tp = 0, x = 0;
    if (!toon_state.connected) {
        x = 1; col = COL_HOTTAP; txt = tr("Niet bereikbaar", "Not reachable"); desc = tr("De Toon krijgt geen antwoord van de ketel", "The Toon gets no answer from the boiler");
    } else if (boxtalk_preheat_shown()) {
        f = 1; col = COL_PRE; txt = tr("Voorverwarmen", "Pre-heating"); desc = tr("De ketel warmt alvast op voor het volgende blok", "The boiler warms up ahead of the next block");
        lv_obj_set_style_img_recolor(st_icon_flame, lv_color_hex(COL_PRE), 0);
    } else if (toon_state.burner_on) {
        f = 1; col = COL_HEAT; txt = tr("Verwarmen", "Heating"); desc = toon_state.dhw_on ? tr("De brander brandt voor de verwarming en het warme water", "The burner fires for the heating and the hot water")
                                                                                       : tr("De brander brandt voor de verwarming", "The burner fires for the heating");
        lv_obj_set_style_img_recolor(st_icon_flame, lv_color_hex(COL_HEAT), 0);
    } else if (toon_state.dhw_on) {
        tp = 1; col = COL_HOTTAP; txt = tr("Warm water", "Hot water"); desc = tr("De ketel verwarmt water voor de kraan", "The boiler heats water for the tap");
        lv_obj_set_style_img_recolor(st_icon_tap, lv_color_hex(COL_HOTTAP), 0);
    } else if (cold) {
        tp = 1; col = COL_COLD; txt = tr("Koud water", "Cold water"); desc = tr("Er loopt koud water, de ketel doet niets", "Cold water runs, the boiler does nothing");
        lv_obj_set_style_img_recolor(st_icon_tap, lv_color_hex(COL_COLD), 0);
    } else {
        txt = tr("Ketel rust", "Boiler idle"); desc = tr("De brander is uit", "The burner is off");
    }
    show(st_icon_flame, f); show(st_icon_tap, tp); show(st_cross, x);
    ui_label_set_text(st_text, txt);
    ui_obj_set_style_text_color(st_text, lv_color_hex(col), 0);
    ui_label_set_text(st_desc, desc);
    show(mod_box, ot && toon_state.connected);
    if (ot) {
        ui_label_set_text_fmt(mod_pct, "%d%%", mod);
        lv_coord_t w = lv_obj_get_width(mod_bar);
        lv_obj_set_width(mod_fill, mod <= 0 ? 0 : w * (mod > 100 ? 100 : mod) / 100);
    }
    ui_label_set_text(mod_kind, ot ? "OpenTherm" : toon_state.boiler_type == 1 ? tr("Aan/uit-ketel", "On/off boiler") : "");
    if (!ot && toon_state.boiler_type == 1) show(mod_box, 1);       /* the box carries the kind only */

    float flow = toon_state.boiler_out_temp > 0 ? toon_state.boiler_out_temp : toon_state.boiler_temp;
    if (flow > 0)   ui_label_set_text_fmt(tile_val[0], "%.1f\xC2\xB0", (double)flow); else ui_label_set_text(tile_val[0], "--");
    if (toon_state.boiler_in_temp > 0) ui_label_set_text_fmt(tile_val[1], "%.1f\xC2\xB0", (double)toon_state.boiler_in_temp);
    else ui_label_set_text(tile_val[1], tr("n.v.t.", "n/a"));
    if (toon_state.ch_setpoint > 0) ui_label_set_text_fmt(tile_val[2], "%.0f\xC2\xB0", (double)toon_state.ch_setpoint); else ui_label_set_text(tile_val[2], "--");

    float bar = toon_state.water_pressure;
    float rest = pressure_rest(bar);
    waterpress_t pc = waterpress_class(bar, rest);
    uint32_t pcol = THEME_TEXT_DIM; const char * psub = tr("niet gemeld door de ketel", "not reported by the boiler");
    switch (pc) {
    case WP_OK:        pcol = UI_OK;    psub = tr("in orde", "fine"); break;
    case WP_LOW_SOON:  pcol = UI_AMBER; psub = tr("bijna te laag, vul bij", "nearly too low, top up"); break;
    case WP_LOW:       pcol = UI_BAD;   psub = tr("te laag, vul water bij", "too low, top up"); break;
    case WP_HIGH_SOON: pcol = UI_AMBER; psub = tr("wat hoog", "a little high"); break;
    case WP_HIGH:      pcol = UI_BAD;   psub = tr("te hoog", "too high"); break;
    default: break;
    }
    char ptxt[64];
    if (rest > 0 && pc != WP_NONE && pc != WP_HIGH && pc != WP_HIGH_SOON) {
        snprintf(ptxt, sizeof ptxt, tr("%s (%.1f in rust)", "%s (%.1f at rest)"),
                 pc == WP_LOW_SOON || pc == WP_LOW ? tr("vul water bij", "top up") : psub, (double)rest);
        psub = ptxt;
    }
    if (pc == WP_NONE) ui_label_set_text(tile_val[3], "--"); else ui_label_set_text_fmt(tile_val[3], "%.1f bar", (double)bar);
    ui_obj_set_style_text_color(tile_val[3], lv_color_hex(pcol), 0);
    ui_label_set_text(tile_sub[3], psub);
    ui_obj_set_style_text_color(tile_sub[3], lv_color_hex(pc == WP_NONE || pc == WP_OK ? THEME_TEXT_DIM : pcol), 0);
    ui_obj_set_style_text_color(tile_sub[3], lv_color_hex(pc == WP_NONE ? THEME_TEXT_DIM : pcol), 0);
    ui_obj_set_style_border_width(tile[3], (pc == WP_NONE || pc == WP_OK) ? 0 : 3, 0);
    ui_obj_set_style_border_color(tile[3], lv_color_hex(pcol), 0);

    int inst = toon_state.ch_inst_valid;
    show(tile[4], inst); show(tile[5], inst);
    if (inst) {
        ui_label_set_text_fmt(tile_val[4], "%.0f\xC2\xB0", (double)toon_state.ch_max_temp);
        ui_label_set_text_fmt(tile_val[5], tr("%.0f\xC2\xB0/uur", "%.0f\xC2\xB0/hour"), (double)toon_state.ch_max_rate);
    }
    ui_label_set_text(conn, !toon_state.connected ? tr("Verbinding met de ketel: geen antwoord", "Connection to the boiler: no answer")
                    : toon_state.ot_comm_error     ? tr("Verbinding met de ketel: foutmelding van OpenTherm", "Connection to the boiler: OpenTherm reports an error")
                                                   : tr("Verbinding met de ketel: in orde", "Connection to the boiler: fine"));
    ui_obj_set_style_text_color(conn, lv_color_hex(toon_state.connected && !toon_state.ot_comm_error ? THEME_TEXT_DIM : UI_BAD), 0);
}

static lv_obj_t * card(lv_obj_t * par, int x, int y, int w, int h, uint32_t bg) {
    lv_obj_t * c = lv_obj_create(par);
    lv_obj_set_size(c, MX(w), MY(h));
    lv_obj_set_pos(c, MX(x), MY(y));
    lv_obj_set_style_bg_color(c, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(c, 0, 0);
    lv_obj_set_style_radius(c, 12, 0);
    lv_obj_set_style_pad_all(c, 0, 0);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return c;
}
static lv_obj_t * label(lv_obj_t * par, const lv_font_t * f, uint32_t col) {
    lv_obj_t * l = lv_label_create(par);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    lv_label_set_text(l, "");
    return l;
}

lv_obj_t * screen_boiler_create(void) {
    ui_page_t pg = ui_page_create(tr("Ketel", "Boiler"), 0);
    scr_root = pg.root;
    lv_obj_add_event_cb(scr_root, on_delete, LV_EVENT_DELETE, NULL);
    if (settings.otgw_host[0])                         /* the full field list needs the OpenTherm gateway */
        ui_page_add_button_ex(&pg, tr("Alle velden", "All fields"), on_all_fields, NULL, UI_PAGE_BTN_NEUTRAL, 150);

    /* status card */
    lv_obj_t * sc = card(scr_root, 24, 76, 752, 76, THEME_CARD_BG);
    int ih = lv_font_get_line_height(SF(22));
    st_icon_flame = mk_img(sc, &icon_flame, ih, COL_HEAT);
    st_icon_tap   = mk_img(sc, &icon_faucet, ih, COL_HOTTAP);
    lv_obj_align(st_icon_flame, LV_ALIGN_TOP_LEFT, MX(20), MY(16));
    lv_obj_align(st_icon_tap, LV_ALIGN_TOP_LEFT, MX(20), MY(18));
    st_cross = lv_obj_create(sc);
    lv_obj_remove_style_all(st_cross);
    lv_obj_set_size(st_cross, ih, ih);
    lv_obj_set_style_radius(st_cross, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(st_cross, 2, 0);
    lv_obj_set_style_border_color(st_cross, lv_color_hex(COL_HOTTAP), 0);
    lv_obj_clear_flag(st_cross, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_align(st_cross, LV_ALIGN_TOP_LEFT, MX(18), MY(16));
    lv_obj_t * xl = lv_label_create(st_cross);
    lv_label_set_text(xl, LV_SYMBOL_CLOSE);
    lv_obj_set_style_text_font(xl, SF(14), 0);
    lv_obj_set_style_text_color(xl, lv_color_hex(COL_HOTTAP), 0);
    lv_obj_center(xl);
    st_text = label(sc, SF(22), THEME_TEXT_DIM);
    lv_obj_align(st_text, LV_ALIGN_TOP_LEFT, MX(52), MY(12));
    st_desc = label(sc, SF(14), THEME_TEXT_DIM);
    lv_obj_align(st_desc, LV_ALIGN_TOP_LEFT, MX(52), MY(46));
    mod_box = lv_obj_create(sc);
    lv_obj_remove_style_all(mod_box);
    lv_obj_set_size(mod_box, MX(240), MY(64));
    lv_obj_align(mod_box, LV_ALIGN_TOP_RIGHT, -MX(16), MY(6));
    lv_obj_clear_flag(mod_box, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t * ml = label(mod_box, SF(12), THEME_TEXT_DIM);
    lv_label_set_text(ml, tr("Modulatie", "Modulation"));
    lv_obj_align(ml, LV_ALIGN_TOP_LEFT, 0, MY(2));
    mod_pct = label(mod_box, SF(18), THEME_TEXT_HI);
    lv_obj_align(mod_pct, LV_ALIGN_TOP_RIGHT, 0, 0);
    mod_bar = lv_obj_create(mod_box);
    lv_obj_remove_style_all(mod_bar);
    lv_obj_set_size(mod_bar, LV_PCT(100), MY(10));
    lv_obj_align(mod_bar, LV_ALIGN_TOP_LEFT, 0, MY(26));
    lv_obj_set_style_bg_color(mod_bar, lv_color_hex(THEME_ROW_BG), 0);
    lv_obj_set_style_bg_opa(mod_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(mod_bar, 4, 0);
    lv_obj_clear_flag(mod_bar, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    mod_fill = lv_obj_create(mod_bar);
    lv_obj_remove_style_all(mod_fill);
    lv_obj_set_size(mod_fill, 0, LV_PCT(100));
    lv_obj_set_style_bg_color(mod_fill, lv_color_hex(COL_HEAT), 0);
    lv_obj_set_style_bg_opa(mod_fill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(mod_fill, 4, 0);
    lv_obj_clear_flag(mod_fill, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    mod_kind = label(mod_box, SF(12), THEME_TEXT_DIM);
    lv_obj_align(mod_kind, LV_ALIGN_TOP_LEFT, 0, MY(42));

    /* six value tiles */
    static const char * nl[6] = { "Aanvoer", "Retour", "Gevraagd", "Waterdruk", "Max. aanvoer", "Max. opwarmen" };
    static const char * en[6] = { "Flow", "Return", "Requested", "Water pressure", "Max. flow", "Max. heat-up" };
    static const char * snl[6] = { "water naar de radiatoren", "water terug naar de ketel", "wat de Toon aan de ketel vraagt",
                                   "", "ingesteld bij Verwarming", "ingesteld bij Verwarming" };
    static const char * sen[6] = { "water to the radiators", "water back to the boiler", "what the Toon asks of the boiler",
                                   "", "set in Heating", "set in Heating" };
    static const uint32_t vcol[6] = { COL_FLOW, COL_RET, 0, 0, 0, 0 };
    for (int i = 0; i < 6; i++) {
        int x = 24 + (i % 3) * 256, y = 164 + (i / 3) * 140;
        tile[i] = card(scr_root, x, y, 240, 128, i < 4 ? THEME_CARD_BG : THEME_ROW_BG);
        lv_obj_t * l = label(tile[i], SF(14), THEME_TEXT_DIM);
        lv_label_set_text(l, settings.language == LANG_EN ? en[i] : nl[i]);
        lv_obj_align(l, LV_ALIGN_TOP_LEFT, MX(16), MY(10));
        tile_val[i] = label(tile[i], SF(36), vcol[i] ? vcol[i] : THEME_TEXT_HI);
        lv_obj_align(tile_val[i], LV_ALIGN_LEFT_MID, MX(16), 0);
        tile_sub[i] = label(tile[i], SF(12), THEME_TEXT_DIM);
        lv_label_set_text(tile_sub[i], settings.language == LANG_EN ? sen[i] : snl[i]);
        lv_label_set_long_mode(tile_sub[i], LV_LABEL_LONG_DOT);
        lv_obj_set_width(tile_sub[i], MX(212));
        lv_obj_align(tile_sub[i], LV_ALIGN_BOTTOM_LEFT, MX(16), -MY(10));
    }
    conn = label(scr_root, SF(12), THEME_TEXT_DIM);
    lv_obj_align(conn, LV_ALIGN_BOTTOM_LEFT, MX(24), -MY(10));

    refresh(NULL);
    tmr = lv_timer_create(refresh, 1000, NULL);
    return scr_root;
}
