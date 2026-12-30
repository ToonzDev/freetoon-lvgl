/*
 * Chooser for the Verlichting home tile: which light each of its places
 * shows (up to TL_SLOTS). The places are chips at the top: pick one, then
 * tap a light in the list (Domoticz, Home Assistant, Homey, Hue lamps and
 * rooms, Z-Wave, HomeWizard sockets) to put it there; tapping the light that is already there
 * clears the place. A light moves when it was on another place. Places the
 * tile is too small for are greyed: make the tile bigger in the layout
 * editor to show them.
 *
 * Opened with a long press on the Verlichting tile. Built per open
 * (ui_push_owned), freed on close. The choice lives in
 * settings.tile_light1..8 (tile_lights.h), the same slots the Domoticz T1/T2
 * buttons, the HA Home flag and the Homey home button write.
 */
#include "screens.h"
#include "display.h"
#include "i18n.h"
#include "settings.h"
#include "theme.h"
#include "ui_page.h"
#include "ui_lazy.h"
#include "tile_lights.h"
#include "domoticz.h"
#include "homeassistant.h"
#include "homey.h"
#include "hue.h"
#include "screen_zwave.h"
#include "layout.h"
#include <stdio.h>
#include <string.h>
#include <stdint.h>


/* ---- the place button of the device lists (screens.h) ---- */
int tl_tile_shown(void) {
    const layout_tile_t * lt = layout_find(LT_LIGHTS);
    return lt && lt->visible;
}

/* "+" puts the device on the first free place the tile shows, a tap on its number takes it off.
 * A full tile is not changed: the user chooses what to remove. */
void tl_btn_tap(lv_obj_t * page, const char * ref) {
    if (!ref || !ref[0]) return;
    if (tl_slot_of(ref) >= 0) tl_pin(ref, 0, 0);
    else if (!tl_tile_shown())
        ui_page_toast(page, tr("Er staat nog geen tegel Lampen en scenes op het hoofdscherm. Zet hem erop in Instellingen > Tegelindeling, met + Tegel.",
                               "There is no Lights and scenes tile on the home screen yet. Add it in Settings > Tile layout, with + Tile."));
    else if (tl_pin(ref, 1, 0) < 0)
        ui_page_toast(page, tr("De tegel Lampen en scenes is vol: haal er eerst iets af, of maak hem groter in de indeling.",
                               "The Lights and scenes tile is full: take something off first, or make it bigger in the layout."));
}

void tl_btn_set(lv_obj_t * btn, lv_obj_t * lbl, int at) {
    char t[12];
    snprintf(t, sizeof t, "%d", at + 1);         /* at < TL_SLOTS */
    ui_label_set_text(lbl, at >= 0 ? t : LV_SYMBOL_PLUS);
    ui_obj_set_style_bg_color(btn, lv_color_hex(at >= 0 ? UI_TILE_LIGHTS : THEME_OFF), 0);
    ui_obj_set_style_text_color(lbl, lv_color_hex(at >= 0 ? 0x101820 : THEME_TEXT_HI), 0);
}

/* Room for every source's full list; the 40 spare covers the Z-Wave switches and
 * HomeWizard sockets. */
#define TLS_MAX (DOMOTICZ_MAX_DEV + HA_DEVICE_MAX + HY_MAX_DEV + HUE_MAX_LIGHTS + HUE_MAX_GROUPS + 40)

typedef struct {
    char       ref[TL_REF_LEN + 4];
    lv_obj_t * card;
    lv_obj_t * badge;       /* place number when the light is on the tile */
} trow_t;

static lv_obj_t   * scr_root = NULL;
static lv_obj_t   * list = NULL;
static lv_obj_t   * empty_hint = NULL;
static lv_obj_t   * cap_hint = NULL;
static lv_obj_t   * chip[TL_SLOTS];
static lv_obj_t   * chip_lbl[TL_SLOTS];
static char         chip_txt[TL_SLOTS][96];   /* text set last (LONG_DOT labels) */
static lv_timer_t * refresh_timer = NULL;
static trow_t       rows[TLS_MAX];
static int          nrows = 0;
static int          sel = 0;            /* the place a tap in the list fills */
static unsigned long built_sig = 0;

static int dz_on(void) { return settings.enable_domoticz || (settings.client_mode && domoticz_state.count > 0); }
static int hue_on(void) { return settings.hue_enabled && hue_state.connected; }

/* A cheap fingerprint of what the list would hold (device counts per source):
 * the 1 s timer rebuilds the list only when it changes, else it just updates
 * the marks. */
static unsigned long sig(void) {
    unsigned long h = 5381u;
    h = h * 33u + (unsigned long)(dz_on() ? domoticz_state.count : -1);
    h = h * 33u + (unsigned long)(settings.enable_ha ? ha_device_count : -1);
    h = h * 33u + (unsigned long)(settings.enable_homey ? homey_state.ndev : -1);
    h = h * 33u + (unsigned long)(hue_on() ? hue_state.count * 64 + hue_state.group_count : -1);
    h = h * 33u + (unsigned long)zwave_switch_count_cached();
    for (int i = 0; i < HW_SOCKET_MAX; i++) h = h * 33u + (unsigned long)(settings.hw_socket_host[i][0] != 0);
    return h;
}

/* First empty place the tile shows, after `from`; else `from` itself. */
static int next_free(int from) {
    int cap = tl_capacity();
    for (int k = 1; k <= cap; k++) {
        int s = (from + k) % cap;
        tl_src_t t = tl_resolve(s);
        if (t.kind == TL_NONE) return s;
    }
    return from;
}

/* ---- marks: the chips, and which row is on which place ---- */
static void refresh_marks(void) {
    char cur[TL_SLOTS][TL_REF_LEN + 4];
    int cap = tl_capacity();
    for (int k = 0; k < TL_SLOTS; k++) {
        tl_src_t s = tl_resolve(k);
        tl_ref(&s, cur[k], sizeof cur[k]);
        if (!chip[k]) continue;
        char name[80];
        if (s.kind == TL_NONE) snprintf(name, sizeof name, "%s", tr("(leeg)", "(empty)"));
        else tl_status(&s, name, sizeof name, NULL);
        char txt[96];
        snprintf(txt, sizeof txt, "%d  %s", k + 1, name);
        ui_label_set_text_cached(chip_lbl[k], txt, chip_txt[k], sizeof chip_txt[k]);
        int fits = k < cap;
        ui_obj_set_style_border_color(chip[k], lv_color_hex(k == sel ? UI_TILE_LIGHTS : THEME_BORDER), 0);
        ui_obj_set_style_border_width(chip[k], k == sel ? 3 : 1, 0);
        ui_obj_set_style_text_color(chip_lbl[k], lv_color_hex(fits ? THEME_TEXT_HI : THEME_TEXT_DIM), 0);
        ui_obj_set_style_bg_opa(chip[k], fits ? LV_OPA_COVER : LV_OPA_50, 0);
    }
    if (cap_hint) {
        static char cap_txt[160];
        char h[160];
        if (sel >= cap)
            snprintf(h, sizeof h, tr("Plek %d past niet op de tegel: maak hem groter in de lay-out-editor.",
                                     "Place %d does not fit on the tile: make it bigger in the layout editor."), sel + 1);
        else
            snprintf(h, sizeof h, "%s", tr("Kies een plek, tik dan een lamp. Nog eens tikken haalt hem weg.",
                                           "Pick a place, then tap a light. Tap it again to remove it."));
        if (!lv_label_get_text(cap_hint)[0]) cap_txt[0] = 0;    /* new screen: label starts empty */
        ui_label_set_text_cached(cap_hint, h, cap_txt, sizeof cap_txt);
    }
    for (int i = 0; i < nrows; i++) {
        int at = -1;
        for (int k = 0; k < TL_SLOTS && at < 0; k++)
            if (!strcmp(rows[i].ref, cur[k])) at = k;
        ui_obj_set_style_border_color(rows[i].card, lv_color_hex(at >= 0 ? UI_TILE_LIGHTS : THEME_BORDER), 0);
        ui_obj_set_style_border_width(rows[i].card, at >= 0 ? 2 : (settings.home_light_mode ? 1 : 0), 0);
        if (at >= 0) {
            ui_label_set_text_fmt(rows[i].badge, "%d", at + 1);
            ui_obj_clear_flag(rows[i].badge, LV_OBJ_FLAG_HIDDEN);
        } else ui_obj_add_flag(rows[i].badge, LV_OBJ_FLAG_HIDDEN);
    }
}

/* ---- actions ---- */
static void on_chip(lv_event_t * e) {
    sel = (int)(intptr_t)lv_event_get_user_data(e);
    refresh_marks();
}
static void on_pick(lv_event_t * e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= nrows) return;
    int at = tl_slot_of(rows[i].ref);
    if (at == sel) {                      /* already here: clear the place */
        tl_set(sel, "");
    } else {
        tl_set(sel, rows[i].ref);         /* moves it when it was elsewhere */
        sel = next_free(sel);
    }
    refresh_marks();
}
static void on_clear_sel(lv_event_t * e) {
    (void)e;
    tl_set(sel, "");
    refresh_marks();
}

/* ---- widgets ---- */
static void add_header(const char * txt) {
    lv_obj_t * h = lv_label_create(list);
    lv_obj_set_width(h, lv_pct(100));
    lv_obj_set_style_text_font(h, SF(18), 0);
    lv_obj_set_style_text_color(h, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_pad_top(h, 6, 0);
    lv_label_set_text(h, txt);
}

static void add_row(const char * ref, const char * name, int available, int dimmable) {
    if (nrows >= TLS_MAX) return;
    int is_t1 = DISP_VER < 600;
    trow_t * r = &rows[nrows];
    snprintf(r->ref, sizeof r->ref, "%s", ref);

    lv_obj_t * c = lv_obj_create(list);
    r->card = c;
    lv_obj_set_size(c, lv_pct(100), is_t1 ? 46 : SY(52));
    lv_obj_set_style_bg_color(c, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(c, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(c, settings.home_light_mode ? 1 : 0, 0);
    lv_obj_set_style_radius(c, 10, 0);
    lv_obj_set_style_pad_all(c, 4, 0);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(c, on_pick, LV_EVENT_CLICKED, (void *)(intptr_t)nrows);

    int bw = is_t1 ? 40 : SX(46);
    lv_obj_t * nm = lv_label_create(c);
    lv_obj_set_style_text_font(nm, SF(20), 0);
    lv_obj_set_style_text_color(nm, lv_color_hex(available ? THEME_TEXT_HI : THEME_TEXT_DIM), 0);
    lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
    lv_obj_set_width(nm, DISP_HOR - 24 - bw - (is_t1 ? 150 : SX(170)));
    if (available) lv_label_set_text(nm, name);
    else lv_label_set_text_fmt(nm, "%s  (%s)", name, tr("offline", "offline"));
    lv_obj_align(nm, LV_ALIGN_LEFT_MID, 8, 0);

    if (dimmable) {
        lv_obj_t * d = lv_label_create(c);
        lv_obj_set_style_text_font(d, SF(16), 0);
        lv_obj_set_style_text_color(d, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_label_set_text(d, tr("dimbaar", "dimmable"));
        lv_obj_align(d, LV_ALIGN_RIGHT_MID, -(bw + 16), 0);
    }

    r->badge = lv_label_create(c);
    lv_obj_set_size(r->badge, bw, is_t1 ? 34 : SY(38));
    lv_obj_set_style_bg_color(r->badge, lv_color_hex(UI_TILE_LIGHTS), 0);
    lv_obj_set_style_bg_opa(r->badge, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(r->badge, 8, 0);
    lv_obj_set_style_text_font(r->badge, SF(22), 0);
    lv_obj_set_style_text_color(r->badge, lv_color_hex(0x202020), 0);
    lv_obj_set_style_text_align(r->badge, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_top(r->badge, is_t1 ? 4 : SY(6), 0);
    lv_label_set_text(r->badge, "");
    lv_obj_align(r->badge, LV_ALIGN_RIGHT_MID, -4, 0);
    lv_obj_add_flag(r->badge, LV_OBJ_FLAG_HIDDEN);
    nrows++;
}

/* One device from tl_enumerate(): a header when the group changes. */
static char g_last_group[48];
static void enum_row(void * ctx, const char * group, const char * ref,
                     const char * name, int available, int dimmable) {
    (void)ctx;
    if (strcmp(group, g_last_group)) {
        add_header(group);
        snprintf(g_last_group, sizeof g_last_group, "%s", group);
    }
    add_row(ref, name, available, dimmable);
}

static void rebuild(void) {
    if (!list) return;
    lv_obj_clean(list);
    nrows = 0;
    built_sig = sig();
    g_last_group[0] = 0;
    tl_enumerate(enum_row, NULL);

    if (empty_hint) {
        if (nrows) lv_obj_add_flag(empty_hint, LV_OBJ_FLAG_HIDDEN);
        else       lv_obj_clear_flag(empty_hint, LV_OBJ_FLAG_HIDDEN);
    }
    refresh_marks();
}

static void refresh_cb(lv_timer_t * t) {
    (void)t;
    if (!scr_root || lv_scr_act() != scr_root) return;
    if (sig() != built_sig) rebuild();
    else refresh_marks();
}

static void on_scr_event(lv_event_t * e) {
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_SCREEN_LOADED) {
        if (refresh_timer) lv_timer_resume(refresh_timer);
    } else if (c == LV_EVENT_SCREEN_UNLOADED) {
        if (refresh_timer) lv_timer_pause(refresh_timer);
    } else if (c == LV_EVENT_DELETE) {
        if (refresh_timer) { lv_timer_del(refresh_timer); refresh_timer = NULL; }
        scr_root = list = empty_hint = cap_hint = NULL;
        for (int k = 0; k < TL_SLOTS; k++) chip[k] = chip_lbl[k] = NULL;
        nrows = 0;
    }
}

lv_obj_t * screen_tile_lights_create(void) {
    int is_t1 = DISP_VER < 600;
    ui_page_t pg = ui_page_create(tr("Lampen en scenes", "Lights and scenes"), 0);
    scr_root = pg.root;
    lv_obj_add_event_cb(scr_root, on_scr_event, LV_EVENT_SCREEN_LOADED,   NULL);
    lv_obj_add_event_cb(scr_root, on_scr_event, LV_EVENT_SCREEN_UNLOADED, NULL);
    lv_obj_add_event_cb(scr_root, on_scr_event, LV_EVENT_DELETE,          NULL);
    nrows = 0;
    sel = next_free(tl_capacity() - 1);   /* the first empty place, else 1 */
    {
        tl_src_t s0 = tl_resolve(sel);
        if (s0.kind != TL_NONE) sel = 0;
    }

    /* Clear the selected place: a header button left of the X. */
    ui_page_add_button_ex(&pg, tr("Plek leeg", "Clear place"), on_clear_sel, NULL, UI_PAGE_BTN_NEUTRAL, 150);

    /* The places: two rows of four chips. */
    int top = is_t1 ? 66 : SY(76);
    int gap = is_t1 ? 6 : SX(8);
    int cw = (DISP_HOR - 24 - 3 * gap) / 4;
    int chh = is_t1 ? 40 : SY(46);
    for (int k = 0; k < TL_SLOTS; k++) {
        lv_obj_t * c = lv_obj_create(scr_root);
        chip[k] = c;
        lv_obj_set_size(c, cw, chh);
        lv_obj_set_pos(c, 12 + (k % 4) * (cw + gap), top + (k / 4) * (chh + gap));
        lv_obj_set_style_bg_color(c, lv_color_hex(THEME_CARD_BG), 0);
        lv_obj_set_style_border_color(c, lv_color_hex(THEME_BORDER), 0);
        lv_obj_set_style_border_width(c, 1, 0);
        lv_obj_set_style_radius(c, 10, 0);
        lv_obj_set_style_pad_all(c, 4, 0);
        lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(c, 3);
        lv_obj_add_event_cb(c, on_chip, LV_EVENT_CLICKED, (void *)(intptr_t)k);
        chip_lbl[k] = lv_label_create(c);
        chip_txt[k][0] = 0;
        lv_obj_set_style_text_font(chip_lbl[k], SF(16), 0);
        lv_obj_set_style_text_color(chip_lbl[k], lv_color_hex(THEME_TEXT_HI), 0);
        lv_label_set_long_mode(chip_lbl[k], LV_LABEL_LONG_DOT);
        lv_obj_set_width(chip_lbl[k], cw - 14);
        lv_label_set_text(chip_lbl[k], "");
        lv_obj_align(chip_lbl[k], LV_ALIGN_LEFT_MID, 4, 0);
    }

    int hy = top + 2 * (chh + gap);
    cap_hint = lv_label_create(scr_root);
    lv_obj_set_style_text_color(cap_hint, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(cap_hint, SF(16), 0);
    lv_label_set_long_mode(cap_hint, LV_LABEL_LONG_DOT);
    lv_obj_set_width(cap_hint, DISP_HOR - 24);
    lv_label_set_text(cap_hint, "");
    lv_obj_set_pos(cap_hint, 14, hy);

    int ly = hy + (is_t1 ? 22 : SY(26));
    list = lv_obj_create(scr_root);
    lv_obj_set_size(list, DISP_HOR - 24, DISP_VER - ly - 6);
    lv_obj_align(list, LV_ALIGN_TOP_MID, 0, ly);
    lv_obj_set_style_bg_opa(list, 0, 0);
    lv_obj_set_style_border_width(list, 0, 0);
    lv_obj_set_style_pad_all(list, 2, 0);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list, 6, 0);

    empty_hint = lv_label_create(scr_root);
    lv_obj_set_style_text_color(empty_hint, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(empty_hint, SF(22), 0);
    lv_obj_set_width(empty_hint, DISP_HOR - 120);
    lv_label_set_long_mode(empty_hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(empty_hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(empty_hint, tr("Nog geen lampen gevonden.\nStel Domoticz, Home Assistant, Homey, Hue of Z-Wave in via Instellingen.",
                                     "No lights found yet.\nSet up Domoticz, Home Assistant, Homey, Hue or Z-Wave in Settings."));
    lv_obj_align(empty_hint, LV_ALIGN_CENTER, 0, SY(60));
    lv_obj_add_flag(empty_hint, LV_OBJ_FLAG_HIDDEN);

    refresh_timer = lv_timer_create(refresh_cb, 1000, NULL);
    rebuild();
    return scr_root;
}
