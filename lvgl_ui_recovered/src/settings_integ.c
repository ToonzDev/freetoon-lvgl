/*
 * settings_integ.c - Settings window "Integraties" (23 Dec 2026, docs/ui-polish/STYLEGUIDE.md): five tabs
 *   Energie   one energy source (buttons), the card of that source with its live status, "Grafieken nakijken"
 *   Water     one water meter (Automatisch / HomeWizard / ToonWater), the card of that meter, the tile and the reading
 *   Zon       the HomeWizard kWh meters as a list (2 at most), the Home Assistant sensor, what the Zon tile adds up
 *   Stekkers  the HomeWizard Energy Sockets as a list (4 at most), Hernoem and a bin per row
 *   Overig    Itho, ventilation via Homey, Home Assistant on / off, the camera button
 * The status line in a card (a dot and a text) is refreshed every second by the window's own timer. A change that
 * only works after a restart (Itho, Home Assistant on / off) shows "Herstart nodig" with an orange button under
 * the tabs. Every change is saved at once; there is no Save button.
 */
#include "screens.h"
#include "settings.h"
#include "settings_internal.h"
#include "ui_form.h"
#include "ui_page.h"
#include "ui_style.h"
#include "theme.h"
#include "display.h"
#include "i18n.h"
#include "energy.h"
#include "homewizard.h"
#include "p1esphome.h"
#include "homeassistant.h"
#include "meteradapter.h"
#include "solar_app.h"
#include "rrd_repair.h"
#include "video.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <time.h>
#include <pthread.h>

void open_ha_entities_tab(int tab);          /* settings_integrations.c */

static ui_tabs_t g_it;
static int g_it_W;
static lv_obj_t * g_it_win = NULL;           /* the window (for popups) */
static lv_timer_t * g_it_timer = NULL;
static int g_it_restart = 0;                 /* a change that needs a restart: kept while the UI runs */
static lv_obj_t * g_it_rs_btn = NULL, * g_it_rs_msg = NULL;
static long g_changed[2];                    /* when the address of the energy / water source changed */
static int g_water_found = -1;               /* automatic water meter found when the page was built */

typedef struct { lv_obj_t * dot, * lbl; } it_status_t;
static it_status_t st_energy, st_water;
static lv_obj_t * g_tile_example = NULL, * g_meter_fix = NULL, * g_meter_off = NULL;
static lv_obj_t * g_mval[3];               /* Meterstand corrigeren: sensor, correction, tile */
static lv_obj_t * g_src_strip = NULL, * g_water_strip = NULL;   /* the source choices (sim tests) */

static void forget(lv_event_t * e) { lv_obj_t ** p = (lv_obj_t **)lv_event_get_user_data(e); if (p) *p = NULL; }
static void forget_on_delete(lv_obj_t * o, lv_obj_t ** p) { if (o) lv_obj_add_event_cb(o, forget, LV_EVENT_DELETE, p); }

/* "0,42" in Dutch, "0.42" in English */
static void fmt_num(char * b, size_t n, double v, int prec) {
    snprintf(b, n, "%.*f", prec, v);
    if (settings.language != LANG_EN) for (char * c = b; *c; c++) if (*c == '.') *c = ',';
}
static void fmt_power(char * b, size_t n, float w) {
    char v[16];
    if (w > -1000 && w < 1000) snprintf(b, n, "%d W", (int)w);
    else { fmt_num(v, sizeof v, w / 1000.0, 2); snprintf(b, n, "%s kW", v); }
}

/* ---- the restart line at the bottom of the tab Overig (the switches that need it are there) ---- */
static void restart_show(void) {
    int show = g_it_restart && g_it.sel == 4;
    if (g_it_rs_btn) { if (show) lv_obj_clear_flag(g_it_rs_btn, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(g_it_rs_btn, LV_OBJ_FLAG_HIDDEN); }
    if (g_it_rs_msg) { const char * t = show ? tr("Herstart nodig om toe te passen.", "Restart needed to apply.") : "";
                       if (strcmp(lv_label_get_text(g_it_rs_msg), t)) lv_label_set_text(g_it_rs_msg, t); }
}
static void on_tab_click(lv_event_t * e) { (void)e; restart_show(); }
void integ_note_restart(void) { g_it_restart = 1; restart_show(); }

/* ---- a status line: a dot and a text, in a card ---- */
static void status_make(lv_obj_t * parent, int x, int y, int w, it_status_t * st) {
    st->dot = lv_obj_create(parent);
    lv_obj_remove_style_all(st->dot);
    lv_obj_set_size(st->dot, SX(12), SX(12));
    lv_obj_set_style_radius(st->dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(st->dot, LV_OPA_COVER, 0);
    lv_obj_align(st->dot, LV_ALIGN_TOP_LEFT, SX(x), SY(y + 5));
    st->lbl = lv_label_create(parent);
    lv_obj_set_width(st->lbl, SX(w - 22));
    lv_label_set_long_mode(st->lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(st->lbl, SF(16), 0);
    lv_label_set_text(st->lbl, "");
    lv_obj_align(st->lbl, LV_ALIGN_TOP_LEFT, SX(x + 22), SY(y));
    forget_on_delete(st->dot, &st->dot);
    forget_on_delete(st->lbl, &st->lbl);
}
static void status_set(it_status_t * st, uint32_t col, const char * text) {
    if (!st->lbl || !st->dot) return;
    if (strcmp(lv_label_get_text(st->lbl), text)) lv_label_set_text(st->lbl, text);   /* only on a change: idle redraw */
    uint32_t key = col | 0x01000000u;                   /* 0 = not set yet */
    if ((uint32_t)(uintptr_t)lv_obj_get_user_data(st->lbl) != key) {
        lv_obj_set_user_data(st->lbl, (void *)(uintptr_t)key);
        lv_obj_set_style_text_color(st->lbl, lv_color_hex(col), 0);
        lv_obj_set_style_bg_color(st->dot, lv_color_hex(col), 0);
    }
}
static void enable_if_changed(lv_obj_t * o, int on) { if (o && ui_form_is_off(o) == on) ui_form_enable(o, on); }
static lv_obj_t * text_at(lv_obj_t * parent, int x, int y, int w, const char * t, uint32_t col, int font) {
    lv_obj_t * l = lv_label_create(parent);
    lv_obj_set_width(l, SX(w));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(l, SF(font), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    lv_label_set_text(l, t);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, SX(x), SY(y));
    return l;
}
static lv_obj_t * btn_at(lv_obj_t * parent, int x, int y, int w, const char * t, uint32_t col, lv_event_cb_t cb, void * ud) {
    lv_obj_t * b = ui_form_button(parent, t, w, col, cb, ud);   /* the standard button (STYLEGUIDE 9.2) */
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, SX(x), SY(y));
    return b;
}

/* ---- an address field that commits when it loses focus or its window closes ---- */
typedef struct { char * dst; size_t sz; int kind; } it_field_t;   /* kind: 0 IP, 1 host, 2 Itho */
enum { F_P1, F_ESP, F_WATER, F_TOONWATER, F_ITHO, F_N };
static it_field_t s_fields[F_N];
static void on_field(lv_event_t * e) {
    lv_event_code_t c = lv_event_get_code(e);
    if (c != LV_EVENT_DEFOCUSED && c != LV_EVENT_DELETE && c != LV_EVENT_READY) return;
    int which = (int)(intptr_t)lv_event_get_user_data(e);
    it_field_t * F = &s_fields[which];
    const char * v = lv_textarea_get_text(lv_event_get_target(e));
    if (!F->dst || !v) return;
    char h[64]; size_t o = 0;
    while (*v == ' ') v++;
    if (!strncasecmp(v, "http://", 7)) v += 7;
    for (; *v && *v != '/' && o + 1 < sizeof h && o + 1 < F->sz; v++) {
        unsigned char ch = (unsigned char)*v;
        if (F->kind == 0 ? (isdigit(ch) || ch == '.') : (isalnum(ch) || ch == '.' || ch == '-' || ch == ':')) h[o++] = (char)ch;
    }
    h[o] = 0;
    if (strcmp(h, F->dst) == 0) return;
    snprintf(F->dst, F->sz, "%s", h);
    settings_save();
    if (which == F_P1 || which == F_ESP) g_changed[0] = (long)time(NULL);
    if (which == F_WATER || which == F_TOONWATER) g_changed[1] = (long)time(NULL);
    if (which == F_ESP) p1esphome_start();        /* the poller reads the host every round: it only has to run */
    else if (which != F_ITHO) homewizard_ensure_started();
    if (which == F_ITHO && c != LV_EVENT_DELETE) integ_note_restart();
}
static lv_obj_t * addr_field(ui_form_t * f, int span, const char * label, int which, char * dst, size_t sz, int kind, const char * ph) {
    s_fields[which] = (it_field_t){ dst, sz, kind };
    lv_obj_t * ta = ui_form_field(f, span, label, 0);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_max_length(ta, (uint32_t)(sz - 1));
    if (kind == 0) { lv_textarea_set_accepted_chars(ta, "0123456789."); ta_make_numeric(ta); }
    lv_textarea_set_placeholder_text(ta, ph);
    lv_textarea_set_text(ta, dst);
    lv_obj_add_event_cb(ta, on_field, LV_EVENT_ALL, (void *)(intptr_t)which);
    return ta;
}

/* The block of "one source of several" (STYLEGUIDE 9.3): the heading, the buttons of the choice, a thin line, then at
 * the left one line that says where it comes from plus the status, at the right a field or a button (or nothing).
 * Returns the form of the block; the caller adds the right part and ends it. *strip gets the choice. */
static ui_form_t source_block(ui_form_t * f, const char * heading, const char * const * names, int n, int sel,
                              lv_event_cb_t cb, lv_obj_t ** strip, const char * what, it_status_t * st, int two) {
    ui_form_t g = ui_form_group_begin(f, 1, heading);
    *strip = ui_form_choice(&g, 1, "", names, n, sel, cb, NULL);
    forget_on_delete(*strip, strip);
    int x, w;
    lv_obj_t * par = ui_form_custom(&g, 1, 1, &x, &w);     /* the line between the choice and the source */
    lv_obj_t * line = lv_obj_create(par);
    lv_obj_remove_style_all(line);
    lv_obj_set_size(line, SX(w), 1);
    lv_obj_set_style_bg_color(line, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    lv_obj_align(line, LV_ALIGN_TOP_LEFT, SX(x), SY(g.y));
    if (two) ui_form_cols(&g, 2);
    par = ui_form_custom(&g, 1, 70, &x, &w);
    lv_obj_t * t = text_at(par, x, g.y, w, what, THEME_TEXT_HI, 16);
    lv_obj_update_layout(t);
    int th = (int)lv_obj_get_height(t) * DESIGN_VER / DISP_VER + 1;   /* the line may wrap on a Toon 1 */
    status_make(par, x, g.y + th + 8, w, st);
    int need = th + 8 + 44;                                /* room for a status of two lines */
    if (need > g.row_h) g.row_h = need;
    return g;
}

static void rebuild_async(void * u);
static void rebuild_later(int tab) { lv_async_call(rebuild_async, (void *)(intptr_t)tab); }

/* ==================== "Grafieken nakijken" (rrd_repair.c) ====================
 * After a switch from the meter adapter to a HomeWizard P1 a chart can show a jump. The window first looks (a dry
 * run, nothing changes) and says what it found; "Herstel de grafieken" only shows when there is something to
 * repair. The work runs on a thread; a timer copies its status into the window. */
static lv_obj_t * s_fix_dlg = NULL, * s_fix_lbl = NULL, * s_fix_go = NULL, * s_fix_close = NULL;
static lv_timer_t * s_fix_tmr = NULL;
static void fix_close(void) {
    if (s_fix_tmr) { lv_timer_del(s_fix_tmr); s_fix_tmr = NULL; }
    if (s_fix_dlg) { lv_obj_del_async(s_fix_dlg); s_fix_dlg = NULL; }
    s_fix_lbl = s_fix_go = s_fix_close = NULL;
}
static void on_fix_dlg_delete(lv_event_t * e) {
    if (lv_event_get_target(e) != s_fix_dlg) return;
    s_fix_dlg = NULL;
    fix_close();
}
static void on_fix_close(lv_event_t * e) {
    (void)e;
    if (rrd_repair_status(NULL, 0, NULL) == RRD_REPAIR_APPLYING) return;    /* let it finish */
    fix_close();
}
static void on_fix_go(lv_event_t * e) { (void)e; rrd_repair_apply_start(); }
static void fix_tick(lv_timer_t * t) {
    (void)t;
    if (!s_fix_lbl) return;
    static char txt[1024];
    int have = 0;
    int st = rrd_repair_status(txt, sizeof txt, &have);
    lv_label_set_text(s_fix_lbl, txt);
    int busy = st == RRD_REPAIR_SCANNING || st == RRD_REPAIR_APPLYING;
    if (st == RRD_REPAIR_SCANNED && have) lv_obj_clear_flag(s_fix_go, LV_OBJ_FLAG_HIDDEN);
    else                                  lv_obj_add_flag(s_fix_go, LV_OBJ_FLAG_HIDDEN);
    if (busy) lv_obj_add_flag(s_fix_close, LV_OBJ_FLAG_HIDDEN);
    else      lv_obj_clear_flag(s_fix_close, LV_OBJ_FLAG_HIDDEN);
}
static void open_history_fix(lv_event_t * e) {
    (void)e;
    if (s_fix_dlg || !cur_modal) return;
    /* on the window, under its header: the X of the window still closes it (STYLEGUIDE "The X always closes") */
    s_fix_dlg = lv_obj_create(cur_modal);
    lv_obj_add_event_cb(s_fix_dlg, on_fix_dlg_delete, LV_EVENT_DELETE, NULL);
    lv_obj_remove_style_all(s_fix_dlg);
    lv_obj_set_size(s_fix_dlg, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_style_bg_color(s_fix_dlg, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_fix_dlg, LV_OPA_60, 0);
    lv_obj_add_flag(s_fix_dlg, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(s_fix_dlg, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t * card = lv_obj_create(s_fix_dlg);
    lv_obj_set_size(card, SX(680), SY(400));
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(THEME_ROW_BG), 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_set_style_pad_all(card, 0, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    text_at(card, 20, 18, 640, tr("Grafieken nakijken", "Check the charts"), THEME_TEXT_HI, 22);
    s_fix_lbl = text_at(card, 20, 60, 640, "", THEME_TEXT_HI, 16);
    s_fix_close = btn_at(card, 20, 400 - 20 - UI_FORM_BTN_H, 220, tr("Sluiten", "Close"), UI_FORM_BTN_SEC, on_fix_close, NULL);
    s_fix_go = btn_at(card, 680 - 20 - 280, 400 - 20 - UI_FORM_BTN_H, 280, tr("Herstel de grafieken", "Repair the charts"), UI_FORM_BTN_DO, on_fix_go, NULL);
    lv_obj_add_flag(s_fix_go, LV_OBJ_FLAG_HIDDEN);
    rrd_repair_scan_start();              /* no-op while a run is busy: shows its status */
    s_fix_tmr = lv_timer_create(fix_tick, 400, NULL);
    fix_tick(NULL);
    ui_page_raise_header(cur_modal);
}

/* ==================== tab Energie ==================== */
static const char * src_name(int i) {
    switch (i) {
        case 1:  return "HomeWizard P1";
        case 2:  return "ESPHome P1";
        case 3:  return "Home Assistant";
        default: return tr("Toon-adapter", "Toon adapter");
    }
}
static void on_energy_src(lv_event_t * e) {
    int sel = ui_form_modes_get(lv_event_get_current_target(e));
    if (sel < 0 || sel > 3 || sel == settings.energy_source) return;
    settings.energy_source = sel;
    settings.enable_p1_elec = sel == 1;          /* the chosen source is the one that is read */
    settings_save();
    if (sel == 1) homewizard_ensure_started();
    if (sel == 2) p1esphome_start();
    g_changed[0] = (long)time(NULL);
    rebuild_later(0);
}
static void on_ha_setup(lv_event_t * e) { (void)e; open_ha_entities_tab(2); }
static void build_energy(lv_obj_t * page) {
    ui_form_t f = ui_form_begin(page, 0, 0, g_it_W);
    static const char * names[4];
    for (int i = 0; i < 4; i++) names[i] = src_name(i);
    int s = settings.energy_source;
    static const char * const what_nl[4] = { "Stroom en gas komen van de meteradapter.", "Stroom en gas komen van HomeWizard P1-meter.",
                                             "Stroom en gas komen van de SlimmeLezer.", "Stroom en gas komen van Home Assistant." };
    static const char * const what_en[4] = { "Power and gas come from the meter adapter.", "Power and gas come from the HomeWizard P1 meter.",
                                             "Power and gas come from the SlimmeLezer.", "Power and gas come from Home Assistant." };
    const char * what = (settings.language == LANG_EN ? what_en : what_nl)[s >= 0 && s <= 3 ? s : 0];
    ui_form_t g = source_block(&f, tr("ENERGIEBRON: WAAR KOMEN STROOM EN GAS VANDAAN?", "ENERGY SOURCE: WHERE DO POWER AND GAS COME FROM?"),
                               names, 4, s, on_energy_src, &g_src_strip, what, &st_energy, s != 0);
    if (s == 1) {
        addr_field(&g, 1, tr("IP-adres", "IP address"), F_P1, settings.p1_elec_host, sizeof settings.p1_elec_host, 0, "192.168.1.40");
    } else if (s == 2) {
        addr_field(&g, 1, tr("Host of IP-adres", "Host or IP address"), F_ESP, settings.p1esp_host, sizeof settings.p1esp_host, 1, "slimmelezer.local");
    } else if (s == 3) {
        int x, w;
        lv_obj_t * par = ui_form_custom(&g, 1, 70, &x, &w);
        btn_at(par, x + w - 260, g.y + 70 - UI_FORM_BTN_H, 260, tr("Instellen...", "Set up..."), UI_FORM_BTN_SEC, on_ha_setup, NULL);
    }
    ui_form_group_end(&g);
    if (!settings.client_mode) {                  /* hcb_rrd is local: a client has no history of its own */
        ui_form_t h = ui_form_group_begin(&f, 1, tr("GRAFIEKEN NAKIJKEN", "CHECK THE CHARTS"));
        ui_form_cols(&h, 2);
        int x, w;
        lv_obj_t * par = ui_form_custom(&h, 1, UI_FORM_BTN_H, &x, &w);
        text_at(par, x, h.y - 2, w + 120, tr("Springt een grafiek na de overstap naar HomeWizard P1?\nDe Toon zoekt eerst wat er mis is. Er verandert niets.",
                                             "Does a chart jump after the switch to a HomeWizard P1?\nThe Toon looks first. Nothing changes."), THEME_TEXT_DIM, 14);
        par = ui_form_custom(&h, 1, UI_FORM_BTN_H, &x, &w);
        btn_at(par, x + w - 260, h.y, 260, tr("Grafieken nakijken", "Check the charts"), UI_FORM_BTN_SEC, open_history_fix, NULL);
        ui_form_group_end(&h);
    }
    ui_form_end(&f);
}
static void tick_energy(void) {
    char b[160], p[24];
    long now = (long)time(NULL);
    int fresh = now - g_changed[0] < 12;
    switch (settings.energy_source) {
        case 1:
            if (!settings.p1_elec_host[0]) status_set(&st_energy, THEME_TEXT_DIM, tr("Vul het IP-adres van de P1-meter in.", "Enter the IP address of the P1 meter."));
            else if (hw_state.connected_p1) { fmt_power(p, sizeof p, hw_state.power_w); snprintf(b, sizeof b, tr("Verbonden, nu %s", "Connected, now %s"), p); status_set(&st_energy, UI_OK, b); }
            else if (fresh) status_set(&st_energy, THEME_TEXT_DIM, tr("Controleren...", "Checking..."));
            else { snprintf(b, sizeof b, tr("Geen antwoord van %s.", "No answer from %s."), settings.p1_elec_host); status_set(&st_energy, UI_BAD, b); }
            break;
        case 2:
            if (!settings.p1esp_host[0]) status_set(&st_energy, THEME_TEXT_DIM, tr("Vul de host of het IP-adres in.", "Enter the host or the IP address."));
            else if (p1esp_state.connected) { fmt_power(p, sizeof p, p1esp_state.power_w); snprintf(b, sizeof b, tr("Verbonden, nu %s", "Connected, now %s"), p); status_set(&st_energy, UI_OK, b); }
            else if (fresh) status_set(&st_energy, THEME_TEXT_DIM, tr("Controleren...", "Checking..."));
            else { snprintf(b, sizeof b, tr("Geen antwoord van %s.", "No answer from %s."), settings.p1esp_host); status_set(&st_energy, UI_BAD, b); }
            break;
        case 3:
            if (!settings.enable_ha) status_set(&st_energy, UI_AMBER, tr("Home Assistant staat uit. Zet het aan bij Overig.", "Home Assistant is off. Switch it on under Other."));
            else if (ha_state.have_power) { fmt_power(p, sizeof p, ha_state.energy_power_w); snprintf(b, sizeof b, tr("Verbonden, nu %s", "Connected, now %s"), p); status_set(&st_energy, UI_OK, b); }
            else if (ha_state.connected) status_set(&st_energy, UI_AMBER, tr("Verbonden, maar de stroomsensor geeft nog niets.", "Connected, but the power sensor gives nothing yet."));
            else status_set(&st_energy, UI_BAD, tr("Geen antwoord van Home Assistant.", "No answer from Home Assistant."));
            break;
        default:
            if (meter_state.connected) { fmt_power(p, sizeof p, meter_state.power_w); snprintf(b, sizeof b, tr("Verbonden, nu %s", "Connected, now %s"), p); status_set(&st_energy, UI_OK, b); }
            else status_set(&st_energy, UI_BAD, tr("Geen antwoord van de meteradapter.", "No answer from the meter adapter."));
    }
}

/* ==================== tab Water ==================== */
static int water_found(void) { int s = water_source(); return s == WATER_SRC_ADAPTER || s == WATER_SRC_ENECO; }
static void on_water_src(lv_event_t * e) {
    int sel = ui_form_modes_get(lv_event_get_current_target(e));
    if (sel < 0 || sel > 2 || sel == water_choice()) return;
    settings.water_src = sel;
    if (sel == 1) settings.enable_p1_water = 1;
    settings_save();
    homewizard_ensure_started();
    g_changed[1] = (long)time(NULL);
    rebuild_later(1);
}
static void on_tile_mode(lv_event_t * e) {
    settings.water_tile_mode = ui_form_modes_get(lv_event_get_current_target(e)) == 1;
    settings_save();
}
static void meter_text(char * b, size_t n, double m3) {
    if (m3 < 0) { snprintf(b, n, "--"); return; }
    char v[32]; fmt_num(v, sizeof v, m3, 3); snprintf(b, n, "%s m\xc2\xb3", v);
}
/* the typed reading becomes the correction: what the meter in the house shows minus the meter's own total */
static void water_reading_apply(const char * v) {
    char t[32]; size_t o = 0;
    for (; *v && o + 1 < sizeof t; v++) {                  /* "1.234,567" or "1234,567" -> 1234.567 */
        if (isdigit((unsigned char)*v)) t[o++] = *v;
        else if (*v == ',' || *v == '.') t[o++] = '.';
    }
    t[o] = 0;
    char * last = strrchr(t, '.');                          /* thousands dots: keep only the last separator */
    if (last) { char u[32]; size_t k = 0; for (char * p = t; *p; p++) if (*p != '.' || p == last) u[k++] = *p; u[k] = 0; snprintf(t, sizeof t, "%s", u); }
    if (!t[0] || water_raw_m3() <= 0) return;
    settings.water_offset_m3 = strtod(t, NULL) - water_raw_m3();
    settings_save();
    fprintf(stderr, "[settings] water meter correction %.4f m3\n", settings.water_offset_m3);
}
static lv_obj_t * g_prompt_ta = NULL;
static void on_meter_save(lv_event_t * e) { (void)e; if (g_prompt_ta) water_reading_apply(lv_textarea_get_text(g_prompt_ta)); }
static void on_meter_fix(lv_event_t * e) {
    (void)e;
    if (!g_it_win || water_raw_m3() <= 0) return;
    char cur[32], keep[64];
    fmt_num(cur, sizeof cur, water_meter_m3(), 3);
    snprintf(keep, sizeof keep, tr("Behoud %s", "Keep %s"), cur);
    ui_form_prompt(g_it_win, tr("Meterstand corrigeren", "Correct the meter reading"), tr("Typ wat de watermeter in huis nu toont.", "Type what the water meter in the house shows now."),
                   cur, keep, tr("Bewaar nieuwe stand", "Save new reading"), on_meter_save, NULL, &g_prompt_ta);
    if (g_prompt_ta) { lv_textarea_set_accepted_chars(g_prompt_ta, "0123456789.,"); ta_make_numeric(g_prompt_ta); forget_on_delete(g_prompt_ta, &g_prompt_ta); }
}
static void on_meter_off(lv_event_t * e) { (void)e; settings.water_offset_m3 = 0; settings_save(); }
static void build_water(lv_obj_t * page) {
    ui_form_t f = ui_form_begin(page, 0, 0, g_it_W);
    static const char * names[3];
    names[0] = tr("Automatisch", "Automatic"); names[1] = "HomeWizard"; names[2] = "ToonWater";
    int c = water_choice();
    g_water_found = water_found();
    int src = water_source();
    const char * what = c == 1 ? tr("Water komt van de HomeWizard-watermeter.", "Water comes from the HomeWizard water meter.")
                      : c == 2 ? tr("Water komt van de ToonWater-sensor.", "Water comes from the ToonWater sensor.")
                      : src == WATER_SRC_ADAPTER ? tr("Watermeter gevonden: die op de meteradapter.", "Water meter found: the one on the meter adapter.")
                      : src == WATER_SRC_ENECO ? tr("Watermeter gevonden: die van Eneco.", "Water meter found: the Eneco one.")
                      : tr("Geen watermeter gevonden.", "No water meter found.");
    ui_form_t g = source_block(&f, tr("WATERMETER", "WATER METER"), names, 3, c, on_water_src, &g_water_strip, what, &st_water, c != 0);
    if (c == 1) addr_field(&g, 1, tr("IP-adres", "IP address"), F_WATER, settings.p1_water_host, sizeof settings.p1_water_host, 0, "192.168.1.41");
    if (c == 2) addr_field(&g, 1, tr("IP-adres", "IP address"), F_TOONWATER, settings.toonwater_host, sizeof settings.toonwater_host, 1, "192.168.1.50");
    ui_form_group_end(&g);
    g_tile_example = g_meter_fix = g_meter_off = NULL;
    for (int i = 0; i < 3; i++) g_mval[i] = NULL;
    if (c != 0 || g_water_found) {
        ui_form_cols(&f, 2);
        ui_form_t t = ui_form_group_begin(&f, 1, tr("WATERTEGEL TOONT", "THE WATER TILE SHOWS"));
        static const char * tn[2];
        tn[0] = tr("Meterstand", "Meter reading"); tn[1] = tr("Verbruik vandaag", "Use today");
        ui_form_choice(&t, 1, "", tn, 2, settings.water_tile_mode ? 1 : 0, on_tile_mode, NULL);
        int x, w;
        lv_obj_t * par = ui_form_custom(&t, 1, 48, &x, &w);
        text_at(par, x, t.y, w, tr("Zo ziet de tegel eruit:", "The tile looks like this:"), THEME_TEXT_DIM, 14);
        g_tile_example = text_at(par, x, t.y + 22, w, "", THEME_TEXT_HI, 18);
        forget_on_delete(g_tile_example, &g_tile_example);
        ui_form_group_end(&t);
        ui_form_t m = ui_form_group_begin(&f, 1, tr("METERSTAND CORRIGEREN", "CORRECT THE METER READING"));
        par = ui_form_custom(&m, 1, UI_FORM_BTN_H, &x, &w);   /* the buttons at the top, level with the tile's buttons */
        int bw = (w - 12) / 2;
        g_meter_fix = btn_at(par, x, m.y, bw, tr("Corrigeren...", "Correct..."), UI_FORM_BTN_SEC, on_meter_fix, NULL);
        g_meter_off = btn_at(par, x + bw + 12, m.y, bw, tr("Correctie uit", "Correction off"), UI_BAD_BG, on_meter_off, NULL);
        forget_on_delete(g_meter_fix, &g_meter_fix); forget_on_delete(g_meter_off, &g_meter_off);
        /* a small sum: what the sensor measures + the correction = what the tile shows */
        par = ui_form_custom(&m, 1, 74, &x, &w);
        static const char * lab[3];
        lab[0] = tr("Sensor meet", "Sensor measures"); lab[1] = tr("Correctie", "Correction"); lab[2] = tr("Tegel toont", "Tile shows");
        for (int i = 0; i < 3; i++) {
            int yy = m.y + i * 24 + (i == 2 ? 4 : 0);
            text_at(par, x, yy, w / 2, lab[i], THEME_TEXT_DIM, 14);
            g_mval[i] = text_at(par, x + w / 2, yy, w / 2, "", THEME_TEXT_HI, 14);
            lv_obj_set_style_text_align(g_mval[i], LV_TEXT_ALIGN_RIGHT, 0);
            forget_on_delete(g_mval[i], &g_mval[i]);
        }
        lv_obj_t * line = lv_obj_create(par);
        lv_obj_remove_style_all(line);
        lv_obj_set_size(line, SX(w), 1);
        lv_obj_set_style_bg_color(line, lv_color_hex(THEME_BORDER), 0);
        lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
        lv_obj_align(line, LV_ALIGN_TOP_LEFT, SX(x), SY(m.y + 49));
        ui_form_group_end(&m);
    }
    ui_form_end(&f);
}
static void tick_water(void) {
    char b[160], v[40];
    int c = water_choice();
    long now = (long)time(NULL);
    if (c == 0 && water_found() != g_water_found) { rebuild_later(1); return; }
    const char * host = c == 1 ? settings.p1_water_host : settings.toonwater_host;
    double m3 = water_meter_m3();
    meter_text(v, sizeof v, m3);
    if (c == 0) {
        if (g_water_found) { snprintf(b, sizeof b, tr("Verbonden, %s", "Connected, %s"), v); status_set(&st_water, UI_OK, b); }
        else status_set(&st_water, THEME_TEXT_DIM, tr("Kies HomeWizard of ToonWater om er een te gebruiken.", "Choose HomeWizard or ToonWater to use one."));
    } else if (!host[0]) status_set(&st_water, THEME_TEXT_DIM, tr("Vul het IP-adres in.", "Enter the IP address."));
    else if (hw_state.connected_water) { snprintf(b, sizeof b, tr("Verbonden, %s", "Connected, %s"), v); status_set(&st_water, UI_OK, b); }
    else if (now - g_changed[1] < 12) status_set(&st_water, THEME_TEXT_DIM, tr("Controleren...", "Checking..."));
    else { snprintf(b, sizeof b, tr("Geen antwoord van %s.", "No answer from %s."), host); status_set(&st_water, UI_BAD, b); }
    if (g_tile_example) {
        float today = energy_water_today_m3();
        if (settings.water_tile_mode) { if (today < 0) snprintf(v, sizeof v, "--"); else snprintf(v, sizeof v, tr("%.0f L vandaag", "%.0f L today"), (double)today * 1000.0); }
        if (strcmp(lv_label_get_text(g_tile_example), v)) lv_label_set_text(g_tile_example, v);
    }
    if (g_mval[0]) {
        double raw = water_raw_m3();
        char r[40], s[40], o[48], on[40];
        meter_text(r, sizeof r, raw); meter_text(s, sizeof s, m3);
        fmt_num(on, sizeof on, settings.water_offset_m3 < 0 ? -settings.water_offset_m3 : settings.water_offset_m3, 3);
        if (settings.water_offset_m3 != 0) snprintf(o, sizeof o, "%c%s m\xc2\xb3", settings.water_offset_m3 < 0 ? '-' : '+', on);
        else snprintf(o, sizeof o, "%s", tr("geen", "none"));
        const char * vals[3] = { r, o, raw > 0 ? s : r };
        for (int i = 0; i < 3; i++) if (g_mval[i] && strcmp(lv_label_get_text(g_mval[i]), vals[i])) lv_label_set_text(g_mval[i], vals[i]);
        enable_if_changed(g_meter_fix, raw > 0);
        enable_if_changed(g_meter_off, settings.water_offset_m3 != 0);
    }
}

/* ==================== add / edit windows (kWh meter, socket) ====================
 * "Toevoegen" first asks the device (GET /api, on a thread); without an answer the window stays open with an
 * orange line under the fields. */
enum { ADD_SOCKET, ADD_KWH, EDIT_KWH };
static int s_add_kind, s_add_slot;
static lv_obj_t * s_add_name = NULL, * s_add_ip = NULL, * s_add_msg = NULL;
static lv_timer_t * s_add_tmr = NULL;
static volatile int s_probe_state = 0;        /* 0 idle, 1 busy, 2 answer, 3 no answer */
static volatile unsigned s_probe_gen = 0;
static char s_probe_ip[24];
static void * probe_thread(void * arg) {
    unsigned gen = (unsigned)(uintptr_t)arg;
    char ip[24]; snprintf(ip, sizeof ip, "%s", s_probe_ip);
    int ok = homewizard_probe(ip);
    if (gen == s_probe_gen) s_probe_state = ok ? 2 : 3;
    return NULL;
}
static void add_done(void) {
    char ip[24], nm[24] = "";
    snprintf(ip, sizeof ip, "%s", s_probe_ip);
    if (s_add_name) snprintf(nm, sizeof nm, "%s", lv_textarea_get_text(s_add_name));
    if (s_add_kind == ADD_SOCKET) {
        snprintf(settings.hw_socket_host[s_add_slot], sizeof settings.hw_socket_host[0], "%s", ip);
        snprintf(settings.hw_socket_name[s_add_slot], sizeof settings.hw_socket_name[0], "%s", nm[0] ? nm : ip);
    } else {
        char * dst = s_add_slot ? settings.hw_kwh2_host : settings.hw_kwh_host;
        snprintf(dst, sizeof settings.hw_kwh_host, "%s", ip);
    }
    settings_save();
    homewizard_ensure_started();
    modal_close(NULL);                                   /* the add window; Integraties stays */
    rebuild_later(s_add_kind == ADD_SOCKET ? 3 : 2);
}
static void add_tick(lv_timer_t * t) {
    (void)t;
    if (s_probe_state == 2) { s_probe_state = 0; add_done(); return; }
    if (s_probe_state == 3 && s_add_msg) {
        char b[96];
        snprintf(b, sizeof b, tr("Geen antwoord van %s.", "No answer from %s."), s_probe_ip);
        lv_label_set_text(s_add_msg, b);
        s_probe_state = 0;
    }
}
static void add_gone(lv_event_t * e) {
    (void)e;
    if (s_add_tmr) { lv_timer_del(s_add_tmr); s_add_tmr = NULL; }
    s_probe_gen++; s_probe_state = 0;
    s_add_name = s_add_ip = s_add_msg = NULL;
}
static void on_add_go(lv_event_t * e) {
    (void)e;
    if (!s_add_ip || s_probe_state == 1) return;
    const char * v = lv_textarea_get_text(s_add_ip);
    char ip[24]; size_t o = 0;
    for (; *v && o + 1 < sizeof ip; v++) if (isdigit((unsigned char)*v) || *v == '.') ip[o++] = *v;
    ip[o] = 0;
    if (!ip[0]) { lv_label_set_text(s_add_msg, tr("Vul het IP-adres in.", "Enter the IP address.")); return; }
    snprintf(s_probe_ip, sizeof s_probe_ip, "%s", ip);
    lv_label_set_text(s_add_msg, tr("Controleren...", "Checking..."));
    s_probe_state = 1;
    pthread_t th;
    if (pthread_create(&th, NULL, probe_thread, (void *)(uintptr_t)++s_probe_gen) != 0) { s_probe_state = 3; return; }
    pthread_detach(th);
}
static void kwh_remove(int slot) {
    if (slot) settings.hw_kwh2_host[0] = 0; else settings.hw_kwh_host[0] = 0;
    settings_save();
    rebuild_later(2);
}
static void on_kwh_edit_remove(lv_event_t * e) { (void)e; int s = s_add_slot; modal_close(NULL); kwh_remove(s); }
static void open_add_window(int kind, int slot) {
    s_add_kind = kind; s_add_slot = slot;
    g_modal_wide = 1;
    char title[48];
    if (kind == ADD_SOCKET) snprintf(title, sizeof title, "%s", tr("Stekker toevoegen", "Add a socket"));
    else if (kind == ADD_KWH) snprintf(title, sizeof title, "%s", tr("kWh-meter toevoegen", "Add a kWh meter"));
    else snprintf(title, sizeof title, tr("kWh-meter %d aanpassen", "Change kWh meter %d"), slot + 1);
    lv_obj_t * p = modal_open(title, 480);
    lv_obj_add_event_cb(p, add_gone, LV_EVENT_DELETE, NULL);
    ui_form_t f = ui_form_begin(p, 4, 70, modal_form_w());
    ui_form_t g = ui_form_group_begin(&f, 1, kind == ADD_SOCKET ? tr("STEKKER", "SOCKET") : tr("KWH-METER", "KWH METER"));
    if (kind == ADD_SOCKET) ui_form_cols(&g, 2);
    s_add_name = NULL;
    if (kind == ADD_SOCKET) {
        s_add_name = ui_form_field(&g, 1, tr("Naam", "Name"), 0);
        lv_textarea_set_placeholder_text(s_add_name, tr("Wasmachine", "Washing machine"));
        lv_textarea_set_max_length(s_add_name, sizeof settings.hw_socket_name[0] - 1);
    }
    s_add_ip = ui_form_field(&g, 1, tr("IP-adres", "IP address"), 0);
    lv_textarea_set_accepted_chars(s_add_ip, "0123456789.");
    ta_make_numeric(s_add_ip);
    lv_textarea_set_placeholder_text(s_add_ip, kind == ADD_SOCKET ? "192.168.1.53" : "192.168.1.60");
    if (kind == EDIT_KWH) lv_textarea_set_text(s_add_ip, slot ? settings.hw_kwh2_host : settings.hw_kwh_host);
    ui_form_group_end(&g);
    ui_form_cols(&f, 1);
    if (kind == EDIT_KWH) {
        ui_form_btn_t b[2] = { { tr("Verwijderen", "Remove"), 200, on_kwh_edit_remove, NULL, UI_BAD_BG },
                               { tr("Toepassen", "Apply"), 200, on_add_go, NULL, 0 } };
        s_add_msg = ui_form_buttons_msg(&f, b, 2, NULL);
    } else {
        ui_form_btn_t b[1] = { { tr("Toevoegen", "Add"), 200, on_add_go, NULL, 0 } };
        s_add_msg = ui_form_buttons_msg(&f, b, 1, NULL);
    }
    ui_form_end(&f);
    s_probe_state = 0;
    s_add_tmr = lv_timer_create(add_tick, 200, NULL);
}

/* ==================== tab Zon ==================== */
static void on_kwh_add(lv_event_t * e) { (void)e; open_add_window(ADD_KWH, settings.hw_kwh_host[0] ? 1 : 0); }
static void on_kwh_edit(lv_event_t * e) { open_add_window(EDIT_KWH, (int)(intptr_t)lv_event_get_user_data(e)); }
static int s_del_slot;
static void on_kwh_del_yes(lv_event_t * e) { (void)e; kwh_remove(s_del_slot); }
static void on_kwh_del(lv_event_t * e) {
    s_del_slot = (int)(intptr_t)lv_event_get_user_data(e);
    char t[48], b[160], keep[48];
    snprintf(t, sizeof t, tr("kWh-meter %d verwijderen?", "Remove kWh meter %d?"), s_del_slot + 1);
    snprintf(b, sizeof b, "%s", tr("De Toon leest deze kWh-meter dan niet meer. De meter zelf blijft werken.",
                                   "The Toon then stops reading this kWh meter. The meter itself keeps working."));
    snprintf(keep, sizeof keep, tr("Behoud kWh-meter %d", "Keep kWh meter %d"), s_del_slot + 1);
    if (g_it_win) ui_form_dialog(g_it_win, t, b, keep, tr("Verwijderen", "Remove"), UI_BAD_BG, on_kwh_del_yes, NULL);
}
/* The Home Assistant solar sensor no longer counts: only its two entities are emptied, the rest of Home Assistant
 * stays. The poller reads an empty entity as "no value" at its next round (poll_ha_number), so it applies at once. */
static void on_ha_solar_del_yes(lv_event_t * e) {
    (void)e;
    settings.ha_solar_entity[0] = 0;
    settings.ha_solar_total_entity[0] = 0;
    settings_save();
    rebuild_later(2);
}
static void on_ha_solar_del(lv_event_t * e) {
    (void)e;
    if (!g_it_win) return;
    ui_form_dialog(g_it_win, tr("Home Assistant-sensor niet meer meetellen?", "Stop counting the Home Assistant sensor?"),
                   tr("De Zon-tegel telt de zonnepanelen uit Home Assistant dan niet meer mee. De rest van Home Assistant blijft zoals het is.",
                      "The Solar tile then stops counting the solar panels from Home Assistant. The rest of Home Assistant stays as it is."),
                   tr("Behoud sensor", "Keep the sensor"), tr("Verwijderen", "Remove"), UI_BAD_BG, on_ha_solar_del_yes, NULL);
}
static void build_zon(lv_obj_t * page) {
    ui_form_t f = ui_form_begin(page, 0, 0, g_it_W);
    int n = (settings.hw_kwh_host[0] != 0) + (settings.hw_kwh2_host[0] != 0);
    char h[80];
    snprintf(h, sizeof h, tr("HOMEWIZARD KWH-METERS (%d VAN 2)", "HOMEWIZARD KWH METERS (%d OF 2)"), n);
    ui_form_t g = ui_form_group_begin(&f, 1, h);
    lv_obj_t * l = ui_form_list(&g, 1, 2, tr("Nog geen kWh-meter.", "No kWh meter yet."), NULL, on_kwh_edit, on_kwh_del);
    for (int i = 0; i < 2; i++) {
        const char * ip = i ? settings.hw_kwh2_host : settings.hw_kwh_host;
        if (!ip[0]) continue;
        char t[64]; snprintf(t, sizeof t, tr("kWh-meter %d\t%s", "kWh meter %d\t%s"), i + 1, ip);
        ui_form_list_add(l, UI_FORM_LIST_NOBAR, t, NULL, i);
    }
    for (int i = n; i < 2; i++)                    /* every place shown; the first free one has the add button */
        ui_form_list_add_slot(l, i == n ? tr("Bij de omvormer van je zonnepanelen", "At the inverter of your solar panels") : NULL,
                              i == n ? tr("kWh-meter toevoegen", "Add a kWh meter") : NULL, on_kwh_add, NULL);
    ui_form_group_end(&g);
    int ha = settings.enable_ha && settings.ha_solar_entity[0];
    ui_form_cols(&f, 2);
    ui_form_t s = ui_form_group_begin(&f, 1, tr("HOME ASSISTANT-SENSOR", "HOME ASSISTANT SENSOR"));
    lv_obj_t * hl = ui_form_note(&s, ha ? tr("Zonnepanelen (W): ingesteld", "Solar panels (W): set") : tr("Zonnepanelen (W): niet ingesteld", "Solar panels (W): not set"));
    if (ha) lv_obj_set_style_text_color(hl, lv_color_hex(UI_OK), 0);
    ui_form_btn_t hb[2] = { { tr("Instellen...", "Set up..."), 220, on_ha_setup, NULL, UI_FORM_BTN_SEC },
                            { LV_SYMBOL_TRASH, 50, on_ha_solar_del, NULL, UI_BAD_BG } };   /* a bin, as in the lists */
    ui_form_buttons_left(&s, hb, settings.ha_solar_entity[0] || settings.ha_solar_total_entity[0] ? 2 : 1, NULL);
    ui_form_group_end(&s);
    /* what the Zon tile adds up (energy_solar_w() in energy.c) */
    char sum[200] = ""; int parts = 0;
    for (int i = 0; i < 2; i++) {
        if (!(i ? settings.hw_kwh2_host : settings.hw_kwh_host)[0]) continue;
        char p[32]; snprintf(p, sizeof p, tr("kWh-meter %d", "kWh meter %d"), i + 1);
        snprintf(sum + strlen(sum), sizeof sum - strlen(sum), "%s%s", parts++ ? " + " : "", p);
    }
    if (ha) snprintf(sum + strlen(sum), sizeof sum - strlen(sum), "%s%s", parts++ ? " + " : "", tr("Home Assistant-sensor", "Home Assistant sensor"));
    if (meteradapter_have_solar()) snprintf(sum + strlen(sum), sizeof sum - strlen(sum), "%s%s", parts++ ? " + " : "", tr("meteradapter", "meter adapter"));
    if (solar_app_active()) snprintf(sum + strlen(sum), sizeof sum - strlen(sum), "%s%s", parts++ ? " + " : "", tr("Zonnepanelen-app", "Solar app"));
    ui_form_t z = ui_form_group_begin(&f, 1, tr("ZON OP DE TEGEL", "SOLAR ON THE TILE"));
    char line[240];
    if (parts) snprintf(line, sizeof line, tr("Zon op de tegel = %s", "Solar on the tile = %s"), sum);
    else snprintf(line, sizeof line, "%s", tr("Nog geen bron voor de Zon-tegel.", "No source for the Solar tile yet."));
    lv_obj_t * nl = ui_form_note(&z, line);
    lv_obj_set_style_text_color(nl, lv_color_hex(THEME_TEXT_HI), 0);
    if (parts > 1) {
        lv_obj_t * w2 = ui_form_note(&z, tr("De bronnen tellen op. Meten twee bronnen dezelfde panelen, dan telt het dubbel.",
                                            "The sources add up. When two measure the same panels, they count twice."));
        lv_obj_set_style_text_color(w2, lv_color_hex(UI_AMBER), 0);
    }
    ui_form_group_end(&z);
    ui_form_end(&f);
}

/* ==================== tab Stekkers ==================== */
static int first_free_socket(void) { for (int i = 0; i < HW_SOCKET_MAX; i++) if (!settings.hw_socket_host[i][0]) return i; return -1; }
static const char * sock_name(int i) { return settings.hw_socket_name[i][0] ? settings.hw_socket_name[i] : settings.hw_socket_host[i]; }
static void on_sock_add(lv_event_t * e) { (void)e; int i = first_free_socket(); if (i >= 0) open_add_window(ADD_SOCKET, i); }
static int s_ren_slot;
static void on_sock_rename_save(lv_event_t * e) {
    (void)e;
    if (!g_prompt_ta) return;
    char t[24]; snprintf(t, sizeof t, "%s", lv_textarea_get_text(g_prompt_ta));
    char * a = t; while (*a == ' ') a++;
    size_t n = strlen(a); while (n && a[n - 1] == ' ') a[--n] = 0;
    if (!a[0]) return;                                     /* an empty name: keep the old one */
    snprintf(settings.hw_socket_name[s_ren_slot], sizeof settings.hw_socket_name[0], "%s", a);
    settings_save();
    rebuild_later(3);
}
/* Rename the socket: the same question as the Z-Wave screen ("Behoud <naam>" / "Bewaar nieuwe naam"). Hernoem only
 * changes the name; a socket with another address is removed and added again. */
static void on_sock_rename(lv_event_t * e) {
    s_ren_slot = (int)(intptr_t)lv_event_get_user_data(e);
    if (!g_it_win || s_ren_slot < 0 || s_ren_slot >= HW_SOCKET_MAX) return;
    char t[64], keep[64];
    snprintf(t, sizeof t, tr("%s hernoemen", "Rename %s"), sock_name(s_ren_slot));
    snprintf(keep, sizeof keep, tr("Behoud %s", "Keep %s"), sock_name(s_ren_slot));
    ui_form_prompt(g_it_win, t, NULL, sock_name(s_ren_slot), keep, tr("Bewaar nieuwe naam", "Save new name"), on_sock_rename_save, NULL, &g_prompt_ta);
    if (g_prompt_ta) { lv_textarea_set_max_length(g_prompt_ta, sizeof settings.hw_socket_name[0] - 1); forget_on_delete(g_prompt_ta, &g_prompt_ta); }
}
static void on_sock_del_yes(lv_event_t * e) {
    (void)e;
    int i = s_del_slot;                                    /* the slot is emptied, the others keep their number (tiles use it) */
    if (i < 0 || i >= HW_SOCKET_MAX) return;
    settings.hw_socket_host[i][0] = 0;
    settings.hw_socket_name[i][0] = 0;
    settings_save();
    rebuild_later(3);
}
static void on_sock_del(lv_event_t * e) {
    s_del_slot = (int)(intptr_t)lv_event_get_user_data(e);
    if (!g_it_win || s_del_slot < 0 || s_del_slot >= HW_SOCKET_MAX) return;
    char t[64], b[160], keep[64];
    snprintf(t, sizeof t, "%s", tr("Stekker verwijderen?", "Remove the socket?"));
    snprintf(b, sizeof b, tr("\"%s\" verdwijnt van deze Toon. De stekker zelf blijft werken.", "\"%s\" disappears from this Toon. The socket itself keeps working."), sock_name(s_del_slot));
    snprintf(keep, sizeof keep, tr("Behoud %s", "Keep %s"), sock_name(s_del_slot));
    ui_form_dialog(g_it_win, t, b, keep, tr("Verwijderen", "Remove"), UI_BAD_BG, on_sock_del_yes, NULL);
}
static void build_sockets(lv_obj_t * page) {
    ui_form_t f = ui_form_begin(page, 0, 0, g_it_W);
    int n = homewizard_socket_count();
    char h[64];
    snprintf(h, sizeof h, tr("HOMEWIZARD STEKKERS (%d VAN %d)", "HOMEWIZARD SOCKETS (%d OF %d)"), n, HW_SOCKET_MAX);
    ui_form_t g = ui_form_group_begin(&f, 1, h);
    lv_obj_t * l = ui_form_list(&g, 1, HW_SOCKET_MAX, tr("Nog geen stekker.", "No socket yet."),
                                tr("Hernoem", "Rename"), on_sock_rename, on_sock_del);
    for (int i = 0; i < HW_SOCKET_MAX; i++) {
        if (!settings.hw_socket_host[i][0]) continue;
        char t[64]; snprintf(t, sizeof t, "%s\t%s", sock_name(i), settings.hw_socket_host[i]);
        ui_form_list_add(l, UI_FORM_LIST_NOBAR, t, NULL, i);
    }
    for (int i = n; i < HW_SOCKET_MAX; i++)        /* every place shown; the first free one has the add button */
        ui_form_list_add_slot(l, i == n ? tr("Een HomeWizard Energy Socket", "A HomeWizard Energy Socket") : NULL,
                              i == n ? tr("Stekker toevoegen", "Add a socket") : NULL, on_sock_add, NULL);
    ui_form_group_end(&g);
    ui_form_note(&f, tr("Zet 'Lokale API' aan in de HomeWizard Energy-app en geef elke stekker een vast IP-adres in je router. "
                        "Stekkers staan op het Apparaten-scherm.",
                        "Switch on 'Local API' in the HomeWizard Energy app and give every socket a fixed IP address in your router. "
                        "Sockets are on the Devices screen."));
    ui_form_end(&f);
}

/* ==================== tab Overig ==================== */
static void on_vent(lv_event_t * e) {
    settings.enable_vent = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
    integ_note_restart();                        /* the Itho poller only starts at boot (main.c) */
}
/* also the header switch of the Home Assistant window */
void settings_integ_on_ha(lv_event_t * e) {
    settings.enable_ha = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
    integ_note_restart();
}
static void on_video(lv_event_t * e) {
    settings.video_enabled = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
    video_set_enabled(settings.video_enabled);   /* Toon 1: warm pipeline on / off now */
}
static void on_vent_homey(lv_event_t * e) { open_vent_homey_modal(e); }
static void on_ha_open(lv_event_t * e) { open_ha_entities_modal(e); }
static void build_other(lv_obj_t * page) {
    ui_form_t f = ui_form_begin(page, 0, 0, g_it_W);
    ui_form_cols(&f, 2);
    ui_form_t a = ui_form_group_begin(&f, 1, tr("ITHO-VENTILATIE", "ITHO VENTILATION"));
    ui_form_toggle(&a, 1, tr("Inschakelen", "Enable"), settings.enable_vent, on_vent, NULL, 0);
    addr_field(&a, 1, tr("IP-adres van de Itho WiFi-module", "IP address of the Itho WiFi module"), F_ITHO, settings.vent_host, sizeof settings.vent_host, 1, "192.168.1.30");
    ui_form_group_end(&a);
    ui_form_t b = ui_form_group_begin(&f, 1, tr("VENTILATIE VIA HOMEY", "VENTILATION VIA HOMEY"));
    ui_form_note(&b, tr("Een ventilator op twee Homey-relais, bijvoorbeeld een Shelly.", "A fan on two Homey relays, for example a Shelly."));
    ui_form_btn_t vb[1] = { { tr("Instellen...", "Set up..."), 240, on_vent_homey, NULL, UI_FORM_BTN_SEC } };
    ui_form_buttons_left(&b, vb, 1, NULL);
    ui_form_group_end(&b);
    ui_form_t c = ui_form_group_begin(&f, 1, "HOME ASSISTANT");
    ui_form_toggle(&c, 1, tr("Inschakelen", "Enable"), settings.enable_ha, settings_integ_on_ha, NULL, 0);
    ui_form_btn_t hb[1] = { { tr("HA-entiteiten instellen...", "Set up HA entities..."), 300, on_ha_open, NULL, UI_FORM_BTN_SEC } };
    ui_form_buttons_left(&c, hb, 1, NULL);
    ui_form_group_end(&c);
#ifdef TOON1
    ui_form_t d = ui_form_group_begin(&f, 1, tr("CAMERA (TOON 1)", "CAMERA (TOON 1)"));
#else
    ui_form_t d = ui_form_group_begin(&f, 1, tr("CAMERA (ALLEEN TOON 1)", "CAMERA (TOON 1 ONLY)"));
#endif
    ui_form_toggle(&d, 1, tr("Camera-knop op het startscherm", "Camera button on the home screen"), settings.video_enabled, on_video, NULL, 0);
    ui_form_note(&d, tr("Een tik toont het live beeld van de deurbelcamera.", "A tap shows the live picture of the doorbell camera."));
    ui_form_group_end(&d);
#ifndef TOON1
    ui_form_enable(d.card, 0);                    /* the video decoder is in a Toon 1 only */
#endif
    ui_form_end(&f);
}

/* ==================== the window ==================== */
static void (* const k_build[5])(lv_obj_t *) = { build_energy, build_water, build_zon, build_sockets, build_other };
static void rebuild_tab(int i) {
    if (i < 0 || i > 4 || !g_it.page[i] || !lv_obj_is_valid(g_it.page[i])) return;
    if (i == 0) st_energy.dot = st_energy.lbl = NULL;
    if (i == 1) st_water.dot = st_water.lbl = NULL;
    lv_obj_clean(g_it.page[i]);
    k_build[i](g_it.page[i]);
    modal_attach_kb(g_it.page[i]);                /* the new fields get the keyboard */
}
static void rebuild_async(void * u) { if (g_it_win) rebuild_tab((int)(intptr_t)u); }
static void it_tick(lv_timer_t * t) {
    (void)t;
    if (!g_it_win) return;
    if (g_it.sel == 0) tick_energy();
    if (g_it.sel == 1) tick_water();
}
static void it_gone(lv_event_t * e) {
    (void)e;
    if (g_it_timer) { lv_timer_del(g_it_timer); g_it_timer = NULL; }
    g_it_win = NULL; g_it_rs_btn = g_it_rs_msg = NULL;
    for (int i = 0; i < UI_TABS_MAX; i++) g_it.page[i] = NULL;
    st_energy.dot = st_energy.lbl = st_water.dot = st_water.lbl = NULL;
}
#define IT_PAGE_H (DESIGN_VER - 70 - UI_TABS_OVER - 14)   /* design px of a tab page, to 12 px above the bottom; Overig keeps its lower part free for the restart line */
void open_integrations_modal(lv_event_t * e) {
    (void)e;
#ifdef SIM
    if (getenv("SIM_INT_DATA")) {                 /* screenshots: meters, sockets and a source to show */
        snprintf(settings.p1_elec_host, sizeof settings.p1_elec_host, "192.168.1.40");
        snprintf(settings.p1_water_host, sizeof settings.p1_water_host, "192.168.1.41");
        snprintf(settings.hw_kwh_host, sizeof settings.hw_kwh_host, "192.168.1.60");
        static const char * const sn[3] = { "Wasmachine", "Droger", "Tv-hoek" };
        for (int i = 0; i < 3; i++) {
            snprintf(settings.hw_socket_name[i], sizeof settings.hw_socket_name[i], "%s", sn[i]);
            snprintf(settings.hw_socket_host[i], sizeof settings.hw_socket_host[i], "192.168.1.5%d", i);
        }
        settings.enable_ha = 1;
        snprintf(settings.ha_solar_entity, sizeof settings.ha_solar_entity, "sensor.solar_power");
        if (getenv("SIM_INT_SRC")) settings.energy_source = atoi(getenv("SIM_INT_SRC"));
        if (getenv("SIM_INT_WATER")) { settings.water_src = atoi(getenv("SIM_INT_WATER")); settings.enable_p1_water = 1; }
        settings.enable_p1_elec = settings.energy_source == 1;
    }
#endif
    g_modal_wide = 1;                             /* the form uses the whole width (STYLEGUIDE section 9) */
    lv_obj_t * p = modal_open(tr("Integraties", "Integrations"), 480);
    g_it_win = cur_modal;
    g_it_W = modal_form_w();
    lv_obj_add_event_cb(p, it_gone, LV_EVENT_DELETE, NULL);
    static const char * names[5];
    names[0] = tr("Energie", "Energy"); names[1] = "Water"; names[2] = tr("Zon", "Solar");
    names[3] = tr("Stekkers", "Sockets"); names[4] = tr("Overig", "Other");
    ui_tabs_create(&g_it, p, 4, 70, g_it_W, IT_PAGE_H, names, 5);
    for (int i = 0; i < 5; i++) k_build[i](g_it.page[i]);
    for (int i = 0; i < 5; i++) lv_obj_add_event_cb(lv_obj_get_child(g_it.bar, i), on_tab_click, LV_EVENT_CLICKED, NULL);
    ui_form_t fb = ui_form_begin(p, 4, DESIGN_VER - 12 - UI_FORM_BTN_H, g_it_W);   /* over the free lower part of Overig */
    ui_form_btn_t rb[1] = { { tr("Herstart Toon", "Restart Toon"), 240, open_restart_confirm, NULL, UI_FORM_BTN_RESTART } };
    lv_obj_t * rbtn[1];
    g_it_rs_msg = ui_form_buttons_msg(&fb, rb, 1, rbtn);
    g_it_rs_btn = rbtn[0];
    ui_form_end(&fb);
    lv_obj_set_style_text_align(g_it_rs_msg, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_style_text_font(g_it_rs_msg, SF(16), 0);
    restart_show();
    g_it_timer = lv_timer_create(it_tick, 1000, NULL);
    it_tick(NULL);
#ifdef SIM
    const char * st = getenv("SIM_INT_TAB");      /* screenshots: the tab, and a question on it */
    if (st) ui_tabs_select(&g_it, atoi(st));
    it_tick(NULL);
    restart_show();
    const char * dl = getenv("SIM_INT_DLG");
    if (dl) {
        lv_event_t fake; memset(&fake, 0, sizeof fake);
        if (!strcmp(dl, "rename"))   { fake.user_data = (void *)(intptr_t)0; on_sock_rename(&fake); }
        if (!strcmp(dl, "sockdel"))  { fake.user_data = (void *)(intptr_t)0; on_sock_del(&fake); }
        if (!strcmp(dl, "meter"))    on_meter_fix(NULL);
        if (!strcmp(dl, "history"))  open_history_fix(NULL);
        if (!strcmp(dl, "sockadd"))  open_add_window(ADD_SOCKET, 1);
        if (!strcmp(dl, "kwhadd"))   open_add_window(ADD_KWH, 0);
        if (!strcmp(dl, "kwhedit"))  open_add_window(EDIT_KWH, 0);
        if (!strcmp(dl, "hasolardel")) on_ha_solar_del(NULL);
        if (!strcmp(dl, "restart"))  integ_note_restart();
    }
#endif
}
#ifdef SIM
void settings_integ_sim_tab(int i) { ui_tabs_select(&g_it, i); it_tick(NULL); restart_show(); }
/* a tap on button `sel` of the source choice of tab 0 (Energie) or 1 (Water) */
void settings_integ_sim_choose(int tab, int sel) {
    lv_obj_t * strip = tab == 0 ? g_src_strip : g_water_strip;
    if (!strip) return;
    ui_form_modes_set(strip, sel);
    lv_event_send(strip, LV_EVENT_VALUE_CHANGED, NULL);
}
int settings_integ_sim_count(int tab) { return (tab >= 0 && tab < 5 && g_it.page[tab]) ? (int)lv_obj_get_child_cnt(g_it.page[tab]) : -1; }
int settings_integ_sim_rename(int slot, const char * name) {
    lv_event_t fake; memset(&fake, 0, sizeof fake);
    fake.user_data = (void *)(intptr_t)slot;
    g_prompt_ta = NULL;
    on_sock_rename(&fake);
    if (!g_prompt_ta) return 0;
    int ok = !strcmp(lv_textarea_get_text(g_prompt_ta), sock_name(slot));
    lv_textarea_set_text(g_prompt_ta, name);
    on_sock_rename_save(NULL);
    lv_obj_t * card = lv_obj_get_parent(g_prompt_ta);
    lv_obj_t * bd = lv_obj_get_parent(card);
    lv_obj_add_flag(bd, LV_OBJ_FLAG_HIDDEN);
    lv_obj_del_async(bd);
    return ok;
}
void settings_integ_sim_remove_socket(int slot) { s_del_slot = slot; on_sock_del_yes(NULL); }
void settings_integ_sim_ha_solar_del(void) { on_ha_solar_del_yes(NULL); }
lv_obj_t * settings_integ_sim_page(int i) { return (i >= 0 && i < 5) ? g_it.page[i] : NULL; }
#endif
