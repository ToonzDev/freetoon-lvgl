/*
 * settings_meters.c - Settings window "Stroom en gas" (24 Dec 2026, docs/ui-polish/STYLEGUIDE.md, mockups r76-r88).
 *
 * Only the meters you have, one card each, then a row "Een andere meter die je hebt" with "Meter toevoegen...".
 * The Toon adapter is a card too (no pencil, no bin; "Ingangen..." opens the meter adapter's inputs). Every meter
 * that is added is read; three values each come from one of them (energy_mix.h):
 *
 *   +-- HomeWizard P1  192.168.1.40 ----------------------------- [ / ] [bin] --+
 *   | Stroom en gas komen van deze meter.                                       |
 *   | [Stroom nu   in gebruik] [Meterstand stroom  in gebruik] [Meterstand gas ] |   in use: a blue frame
 *   +---------------------------------------------------------------------------+
 *   +-- ESPHome P1  slimmelezer.local ------ [ESPHome P1 voor alles] [ / ] [bin] +
 *   | Staat klaar. Nu niet gebruikt voor stroom en gas.                         |
 *   |  Stroom nu 386 W     Meterstand stroom ...     Meterstand gas ...         |
 *   +---------------------------------------------------------------------------+
 *   [ Gebruik meerdere meters tegelijk                       Meters mengen... ]
 *   [ Een andere meter die je hebt                          Meter toevoegen... ]   (dashed lines)
 *
 * "<meter> voor alles" puts all three values on that meter (it is also how mixing stops). "Meters mengen..."
 * gives every value cell a dashed frame: a tap picks that meter for the value; Opslaan / Terug. With three or four
 * meters the cards get smaller (the cells next to the buttons, a meter that is not in use as one line), so four
 * fit without scrolling. A counter that moves to another meter is compared at once (energy_check.c).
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
#include "energy_mix.h"
#include "energy_check.h"
#include "homewizard.h"
#include "p1esphome.h"
#include "homeassistant.h"
#include "meteradapter.h"
#include "ma_admin.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <time.h>
#include <math.h>

void open_ha_entities_tab(int tab);          /* settings_integrations.c */

#define CARD_GAP   8
#define PAD        14        /* also the room under the lowest control of a card (formstest: 12 at least) */
#define FULL_H     150       /* name, a text line, the cells */
#define FULL_H_LOW 168       /* the same with the text line under buttons with words ("Toon-adapter voor alles") */
#define COMP_H     102       /* name line, the cells next to the buttons: four in mixing fit a Toon 1 */
#define LINE_H     78        /* a meter that is not in use: name line and "nu 380 W" */
#define ROW_H      76        /* the mix row, the add row: a standard button with 12 above and under */
#define CELL_GAP   10
#define BTN_SQ     52

enum { ST_FULL, ST_COMP, ST_LINE };
enum { C_PLAIN, C_USED, C_DASH, C_NONE };

typedef struct {
    lv_obj_t * box, * name, * val, * tag;
    lv_obj_t * dash[4];
    lv_point_t pts[4][2];
    int state;
} cell_t;

static lv_obj_t * g_win = NULL, * g_body = NULL;
static int g_W;
static lv_timer_t * g_tmr = NULL;
static int g_mixing = 0, g_mix_src[3], g_mix_asked = 0;
static int g_order[ENERGY_N_METERS], g_n;           /* the meters shown, top to bottom */
static int g_style[ENERGY_N_METERS];
static cell_t g_cell[ENERGY_N_METERS][3];
static lv_obj_t * g_text[ENERGY_N_METERS];          /* the line under the name (FULL) or the state after it */
static lv_obj_t * g_now[ENERGY_N_METERS];           /* LINE: "nu 380 W" */
static lv_obj_t * g_note = NULL;                    /* the green line after a change whose counters meet */
static long g_note_until = 0;
static long g_changed[ENERGY_N_METERS];             /* when a meter was added or its address changed */
static unsigned g_sig = 0;

/* ==================== the meters ==================== */
static const char * m_name(int m) {
    switch (m) {
        case ENERGY_SRC_HOMEWIZARD: return "HomeWizard P1";
        case ENERGY_SRC_ESPHOME:    return "ESPHome P1";
        case ENERGY_SRC_HA:         return "Home Assistant";
        default:                    return tr("Toon-meteradapter", "Toon meter adapter");
    }
}
static const char * m_sub(int m) {
    switch (m) {
        case ENERGY_SRC_HOMEWIZARD: return settings.p1_elec_host;
        case ENERGY_SRC_ESPHOME:    return settings.p1esp_host;
        case ENERGY_SRC_HA:         return settings.ha_host;
        default: {                  /* the adapter: whether it answers; how many when there are more */
            static char b[96];
            ma_info_t in; ma_get_info(&in);
            if (in.n > 1) {
                int up = 0;
                for (int i = 0; i < in.n; i++) up += in.dev[i].dev_status == 2;
                if (up == in.n) snprintf(b, sizeof b, tr("%d adapters, verbonden", "%d adapters, connected"), in.n);
                else snprintf(b, sizeof b, tr("%d adapters, %d zonder verbinding", "%d adapters, %d not connected"), in.n, in.n - up);
            } else if (in.n > 0)
                snprintf(b, sizeof b, "%s", in.dev[0].dev_status == 2 ? tr("Verbonden", "Connected") : tr("Geen verbinding", "No connection"));
            else snprintf(b, sizeof b, "%s", tr("in de Toon", "in the Toon"));
            return b;
        }
    }
}
static const char * m_hint(int m) {
    switch (m) {
        case ENERGY_SRC_HOMEWIZARD: return tr("De P1-meter van HomeWizard", "The HomeWizard P1 meter");
        case ENERGY_SRC_ESPHOME:    return tr("SlimmeLezer of een andere ESPHome-lezer", "SlimmeLezer or another ESPHome reader");
        case ENERGY_SRC_HA:         return tr("Sensoren uit je Home Assistant", "Sensors from your Home Assistant");
        default:                    return tr("Nieuw, of van een oude Toon", "New, or from an old Toon");
    }
}
static int adapter_found(void) {
#ifdef SIM
    if (getenv("SIM_SG_NOADAPTER")) return 0;        /* screenshots: the add list with the adapter in it */
#endif
    ma_info_t in;
    ma_get_info(&in);
    return in.n > 0 || meter_state.connected;
}
static int m_has(int m) {
    if (m != ENERGY_SRC_HA) return ENERGY_HAS_ALL;
    if (!settings.enable_ha) return 0;
    return (settings.ha_power_entity[0] ? 1 << ENERGY_VAL_POWER : 0) |
           (settings.ha_elec_t1_entity[0] && settings.ha_elec_t2_entity[0] ? 1 << ENERGY_VAL_ELEC : 0) |
           (settings.ha_gas_entity[0] ? 1 << ENERGY_VAL_GAS : 0);
}
static int m_present(int m) {
    switch (m) {
        case ENERGY_SRC_HOMEWIZARD: return settings.enable_p1_elec && settings.p1_elec_host[0];
        case ENERGY_SRC_ESPHOME:    return settings.p1esp_host[0] != 0;
        case ENERGY_SRC_HA:         return m_has(m) != 0;
        default:                    return adapter_found();
    }
}
static unsigned present_mask(void) {
    unsigned p = 0;
    for (int m = 0; m < ENERGY_N_METERS; m++) if (m_present(m)) p |= 1u << m;
    return p;
}
static void cur_src(int src[3]) { energy_mix_load(&ENERGY_LOGGERS_CFG(), m_has(ENERGY_SRC_HA), src); }

typedef struct { int up; float w; double t1, t2, gas; } reading_t;    /* < 0 = none */
static void m_read(int m, reading_t * r) {
    r->up = 0; r->w = NAN; r->t1 = r->t2 = r->gas = -1;
    switch (m) {
        case ENERGY_SRC_HOMEWIZARD:
            if (!(r->up = hw_state.connected_p1)) return;
            r->w = hw_state.power_w; r->t1 = hw_state.kwh_import_t1; r->t2 = hw_state.kwh_import_t2; r->gas = hw_state.gas_m3;
            break;
        case ENERGY_SRC_ESPHOME:
            if (!(r->up = p1esp_state.connected)) return;
            r->w = p1esp_state.power_w; r->t1 = p1esp_state.kwh_import_t1; r->t2 = p1esp_state.kwh_import_t2; r->gas = p1esp_state.gas_m3;
            break;
        case ENERGY_SRC_HA:
            r->up = settings.enable_ha && ha_state.connected;
            if (ha_state.have_power) r->w = ha_state.energy_power_w;
            if (ha_state.have_elec_t1 && ha_state.have_elec_t2) { r->t1 = ha_state.elec_t1_wh / 1000.0; r->t2 = ha_state.elec_t2_wh / 1000.0; }
            if (ha_state.have_gas) r->gas = ha_state.energy_gas_m3;
            break;
        default:
            if (!(r->up = meter_state.connected)) return;
            r->w = meteradapter_power_w();
            if (meter_state.reading_elec_normal_wh > 0 || meter_state.reading_elec_low_wh > 0) {
                r->t2 = meter_state.reading_elec_normal_wh / 1000.0; r->t1 = meter_state.reading_elec_low_wh / 1000.0;
            }
            if (meter_state.reading_gas_l > 0) r->gas = meter_state.reading_gas_l / 1000.0;
            else if (meter_state.gas_m3 > 0) r->gas = meter_state.gas_m3;
            break;
    }
    if (r->t1 <= 0 && r->t2 <= 0) r->t1 = r->t2 = -1;
    if (!(r->gas > 0)) r->gas = -1;
}

/* "1.284,512" (Dutch) */
static void fmt_num(char * b, size_t n, double v, int prec) {
    char raw[48];
    snprintf(raw, sizeof raw, "%.*f", prec, v < 0 ? -v : v);
    char * dot = strchr(raw, '.');
    size_t il = dot ? (size_t)(dot - raw) : strlen(raw), o = 0;
    char th = settings.language == LANG_EN ? ',' : '.', dc = settings.language == LANG_EN ? '.' : ',';
    if (v < 0) b[o++] = '-';
    for (size_t i = 0; i < il && o + 2 < n; i++) { b[o++] = raw[i]; size_t l = il - i - 1; if (l && l % 3 == 0) b[o++] = th; }
    if (dot && o + 1 < n) { b[o++] = dc; for (char * c = dot + 1; *c && o + 1 < n; c++) b[o++] = *c; }
    b[o] = 0;
}
static void fmt_value(int v, const reading_t * r, char * b, size_t n) {
    char x[32], y[32];
    if (v == ENERGY_VAL_POWER) {
        if (isnan(r->w)) snprintf(b, n, "--");
        else if (r->w > -1000 && r->w < 1000) snprintf(b, n, "%d W", (int)r->w);
        else { fmt_num(x, sizeof x, r->w / 1000.0, 2); snprintf(b, n, "%s kW", x); }
    } else if (v == ENERGY_VAL_ELEC) {
        if (r->t1 < 0) { snprintf(b, n, "--"); return; }
        fmt_num(x, sizeof x, r->t2, 0); fmt_num(y, sizeof y, r->t1, 0);
        snprintf(b, n, "%s / %s kWh", x, y);
    } else {
        if (r->gas < 0) { snprintf(b, n, "--"); return; }
        fmt_num(x, sizeof x, r->gas, 3); snprintf(b, n, "%s m\xc2\xb3", x);
    }
}

/* ==================== small parts ==================== */
static lv_obj_t * label(lv_obj_t * p, int x, int y, int w, const char * t, uint32_t col, int font) {
    lv_obj_t * l = lv_label_create(p);
    if (w > 0) {                                     /* one line, cut with "..." (LONG_DOT needs a height) */
        lv_obj_set_size(l, SX(w), lv_font_get_line_height(SF(font)));
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    }
    lv_obj_set_style_text_font(l, SF(font), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    lv_label_set_text(l, t);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, SX(x), SY(y));
    return l;
}
static int text_w(const char * t, int font) {        /* design px */
    lv_point_t sz;
    lv_txt_get_size(&sz, t, SF(font), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return (int)sz.x * DESIGN_HOR / DISP_HOR + 1;
}
static void set_text(lv_obj_t * l, const char * t) { if (l && strcmp(lv_label_get_text(l), t)) lv_label_set_text(l, t); }
static void set_col(lv_obj_t * l, uint32_t c) {
    if (!l) return;
    uint32_t key = c | 0x01000000u;
    if ((uint32_t)(uintptr_t)lv_obj_get_user_data(l) == key) return;
    lv_obj_set_user_data(l, (void *)(uintptr_t)key);
    lv_obj_set_style_text_color(l, lv_color_hex(c), 0);
}
static lv_obj_t * box(lv_obj_t * p, int x, int y, int w, int h, uint32_t bg) {
    lv_obj_t * o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, SX(w), SY(h));
    lv_obj_align(o, LV_ALIGN_TOP_LEFT, SX(x), SY(y));
    lv_obj_set_style_radius(o, 12, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}
/* a button as wide as its text needs (the font of ui_form_button), at least min design px */
static int btn_w(const char * t, int min) {
    lv_point_t sz;
    lv_txt_get_size(&sz, t, lv_theme_get_font_normal(NULL), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    int w = (int)sz.x * DESIGN_HOR / DISP_HOR + 44;
    return w < min ? min : w;
}
static lv_obj_t * btn(lv_obj_t * p, int x_right, int y, int w, const char * t, uint32_t col, lv_event_cb_t cb, void * ud) {
    lv_obj_t * b = ui_form_button(p, t, w, col, cb, ud);
    lv_obj_align(b, LV_ALIGN_TOP_RIGHT, -SX(x_right), SY(y));
    return b;
}
static void hline_dashed(lv_obj_t * p, int y, int w, lv_point_t * pts) {
    pts[0].x = 0; pts[0].y = 0; pts[1].x = (lv_coord_t)SX(w); pts[1].y = 0;
    lv_obj_t * l = lv_line_create(p);
    lv_line_set_points(l, pts, 2);
    lv_obj_set_style_line_width(l, 2, 0);
    lv_obj_set_style_line_color(l, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_line_dash_width(l, 8, 0);
    lv_obj_set_style_line_dash_gap(l, 6, 0);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, 0, SY(y));
}

/* ==================== a value cell ==================== */
static void on_cell(lv_event_t * e);
static void cell_style(cell_t * c, int state) {
    if (!c->box || c->state == state) return;
    c->state = state;
    int used = state == C_USED, dash = state == C_DASH, none = state == C_NONE;
    lv_obj_set_style_bg_opa(c->box, used || none ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_color(c->box, lv_color_hex(none ? THEME_BG : THEME_BTN_ACCENT), 0);
    /* an outline drawn inside the box, not a border: a border makes the content area smaller, so the text moved 2 px
     * when the frame came or went (STYLEGUIDE 9.2 rule 11) */
    lv_obj_set_style_outline_width(c->box, used ? 2 : 0, 0);
    lv_obj_set_style_outline_pad(c->box, -2, 0);
    lv_obj_set_style_outline_color(c->box, lv_color_hex(THEME_ACCENT_BLUE), 0);
    for (int i = 0; i < 4; i++) if (c->dash[i]) { if (dash) lv_obj_clear_flag(c->dash[i], LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(c->dash[i], LV_OBJ_FLAG_HIDDEN); }
    if (c->tag) { if (used) lv_obj_clear_flag(c->tag, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(c->tag, LV_OBJ_FLAG_HIDDEN); }
    set_col(c->name, used ? THEME_TEXT_HI : THEME_TEXT_DIM);
}
static void cell_make(lv_obj_t * card, int m, int v, int x, int y, int w, int h) {
    static const char * nl[3] = { "Stroom nu", "Meterstand stroom", "Meterstand gas" };
    static const char * en[3] = { "Power now", "Electricity reading", "Gas reading" };
    cell_t * c = &g_cell[m][v];
    memset(c, 0, sizeof *c);
    c->state = -1;
    c->box = lv_obj_create(card);
    lv_obj_remove_style_all(c->box);
    lv_obj_set_size(c->box, SX(w), SY(h));
    lv_obj_align(c->box, LV_ALIGN_TOP_LEFT, SX(x), SY(y));
    lv_obj_set_style_radius(c->box, 8, 0);
    lv_obj_clear_flag(c->box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(c->box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(c->box, on_cell, LV_EVENT_CLICKED, (void *)(intptr_t)(m * 3 + v));
    /* a dashed frame: four lines (LVGL 8 draws no dashed border) */
    lv_coord_t W = SX(w) - 2, H = SY(h) - 2;
    lv_point_t q[4][2] = { { { 1, 1 }, { W, 1 } }, { { 1, H }, { W, H } }, { { 1, 1 }, { 1, H } }, { { W, 1 }, { W, H } } };
    for (int i = 0; i < 4; i++) {
        c->pts[i][0] = q[i][0]; c->pts[i][1] = q[i][1];
        lv_obj_t * l = lv_line_create(c->box);
        lv_line_set_points(l, c->pts[i], 2);
        lv_obj_set_style_line_width(l, 2, 0);
        lv_obj_set_style_line_color(l, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_line_dash_width(l, 6, 0);
        lv_obj_set_style_line_dash_gap(l, 4, 0);
        lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
        c->dash[i] = l;
    }
    const char * nm = settings.language == LANG_EN ? en[v] : nl[v];
    const char * tg = tr("in gebruik", "in use");
    int small = h < 58, nf = small ? 12 : 14, tw = text_w(tg, 12), fits = text_w(nm, nf) + tw + 30 <= w;   /* small: next to buttons */
    c->name = label(c->box, 10, 6, (fits ? w - tw - 30 : w - 16), nm, THEME_TEXT_DIM, nf);
    c->val = label(c->box, 10, small ? h - 26 : h - 30, w - 16, "", v == ENERGY_VAL_POWER ? UI_OK : THEME_TEXT_HI, small ? 14 : 18);
    if (fits) {                                       /* "in gebruik" at the top right, where it fits */
        c->tag = label(c->box, 0, 6, 0, tg, THEME_TEXT_HI, 12);
        lv_obj_align(c->tag, LV_ALIGN_TOP_RIGHT, -SX(10), SY(small ? 5 : 7));
        lv_obj_add_flag(c->tag, LV_OBJ_FLAG_HIDDEN);
    }
}

/* ==================== building ==================== */
static void rebuild(void);
static void rebuild_async(void * u) { (void)u; if (g_win) rebuild(); }
static void rebuild_later(void) { lv_async_call(rebuild_async, NULL); }

static void on_for_all(lv_event_t * e);
static void on_edit(lv_event_t * e);
static void on_del(lv_event_t * e);
static void on_inputs(lv_event_t * e);
static void on_adapter_del(lv_event_t * e);
static void on_adapters(lv_event_t * e);
static void on_adapter_add(void);
static void on_mix(lv_event_t * e);
static void on_use(lv_event_t * e);
static void on_mix_back(lv_event_t * e);
static void on_mix_save(lv_event_t * e);
static void on_add(lv_event_t * e);

/* does this meter have a value that now comes from another one? */
static int can_use(int m, const int src[3]) {
    for (int v = 0; v < 3; v++) if ((m_has(m) & (1 << v)) && src[v] != m) return 1;
    return 0;
}
/* the right-hand buttons of a meter card; returns their width */
static int card_buttons(lv_obj_t * card, int m, int y, const int src[3], int n_present, int short_all) {
    if (g_mixing) return 0;
    int used_all = src[0] == m && src[1] == m && src[2] == m;
    int x = PAD, w = 0;
    if (m != ENERGY_SRC_ADAPTER) {
        btn(card, x, y, BTN_SQ, LV_SYMBOL_TRASH, UI_BAD_BG, on_del, (void *)(intptr_t)m);
        x += BTN_SQ + 12;
        btn(card, x, y, BTN_SQ, LV_SYMBOL_EDIT, UI_FORM_BTN_SEC, on_edit, (void *)(intptr_t)m);
        x += BTN_SQ + 12;
    } else {
        ma_info_t in; ma_get_info(&in);
        if (in.n > 1) {                              /* more than one: their own page, a bin here would not say which one */
            char t[32];
            snprintf(t, sizeof t, tr("Adapters (%d)...", "Adapters (%d)..."), in.n);
            int w = btn_w(t, 160);
            btn(card, x, y, w, t, UI_FORM_BTN_SEC, on_adapters, NULL);
            x += w + 12;
        } else if (in.n > 0) {
            btn(card, x, y, BTN_SQ, LV_SYMBOL_TRASH, UI_BAD_BG, on_adapter_del, NULL);   /* the remove flow of the adapter */
            x += BTN_SQ + 12;
            int w = btn_w(tr("Ingangen...", "Inputs..."), 140);
            btn(card, x, y, w, tr("Ingangen...", "Inputs..."), UI_FORM_BTN_SEC, on_inputs, NULL);
            x += w + 12;
        }
    }
    if (!used_all && m_has(m) == ENERGY_HAS_ALL && n_present > 1) {
        char t[48];
        /* next to the cells of a small card the name is left out (it is the card's title): the values need the room */
        if (short_all || m == ENERGY_SRC_ADAPTER) snprintf(t, sizeof t, "%s", tr("Voor alles", "For all"));   /* the adapter's name is long: the card's title says whose button it is */
        else snprintf(t, sizeof t, tr("%s voor alles", "%s for all"), m_name(m));
        int w = btn_w(t, 160);
        btn(card, x, y, w, t, UI_FORM_BTN_SEC, on_for_all, (void *)(intptr_t)m);
        x += w + 12;
    }
    /* the only meter: without this button there was no way to use it (the others need a second meter) */
    if (n_present == 1 && can_use(m, src)) {
        int bw = btn_w(tr("Gebruiken", "Use"), 160);
        btn(card, x, y, bw, tr("Gebruiken", "Use"), UI_FORM_BTN_DO, on_use, (void *)(intptr_t)m);
        x += bw + 12;
    }
    w = x - PAD;
    return w;
}
static int build_card(int m, int y, int style, const int src[3], int n_present) {
    int h = style == ST_FULL ? FULL_H : style == ST_COMP ? COMP_H : LINE_H;
    lv_obj_t * card = box(g_body, 4, y, g_W, h, THEME_ROW_BG);
    lv_obj_t * nm = label(card, PAD, style == ST_FULL ? 12 : 10, 0, m_name(m), THEME_TEXT_HI, 20);
    lv_obj_update_layout(nm);
    int nw = (int)lv_obj_get_width(nm) * DESIGN_HOR / DISP_HOR;
    lv_obj_t * sb = label(card, PAD + nw + 12, style == ST_FULL ? 17 : 15, 0, m_sub(m), THEME_TEXT_DIM, 14);
    lv_obj_update_layout(sb);
    int sw = (int)lv_obj_get_width(sb) * DESIGN_HOR / DISP_HOR;
    int by = style == ST_FULL ? 10 : style == ST_COMP ? 34 : (LINE_H - BTN_SQ) / 2;
    int bw = card_buttons(card, m, by, src, n_present, style == ST_COMP);
    g_text[m] = g_now[m] = NULL;
    if (style == ST_FULL) {
        /* buttons with words take the room of the text line: the text goes under them, the card grows */
        int low = bw > 2 * (BTN_SQ + 12), ty = low ? 70 : 48, cy = low ? 96 : 76;
        lv_obj_set_height(card, SY(low ? FULL_H_LOW : FULL_H));
        g_text[m] = label(card, PAD, ty, g_W - 2 * PAD - (bw && !low ? bw + 12 : 0), "", THEME_TEXT_HI, 16);
        int cw = (g_W - 2 * PAD - 2 * CELL_GAP) / 3;
        for (int v = 0; v < 3; v++) cell_make(card, m, v, PAD + v * (cw + CELL_GAP), cy, cw, 58);
        if (low) h = FULL_H_LOW;
    } else {
        int tx = PAD + nw + 12 + sw + 10;
        int rest = g_W - tx - PAD - (style == ST_LINE ? bw + 12 : 0);
        g_text[m] = label(card, tx, 15, rest > 60 ? rest : 60, "", THEME_TEXT_DIM, 14);
        if (style == ST_COMP) {
            int cw = (g_W - 2 * PAD - (bw ? bw + 12 : 0) - 2 * CELL_GAP) / 3;
            for (int v = 0; v < 3; v++) cell_make(card, m, v, PAD + v * (cw + CELL_GAP), 34, cw, 56);
        } else
            g_now[m] = label(card, PAD, 42, g_W - 2 * PAD - bw - 12, "", THEME_TEXT_DIM, 14);
    }
    return h;
}
static lv_obj_t * row_card(int y, const char * title, const char * sub, int dashed, int bw) {
    lv_obj_t * r = box(g_body, 4, y, g_W, ROW_H, dashed ? THEME_BG : THEME_ROW_BG);
    if (dashed) {
        static lv_point_t pts[2][2];
        lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, 0);
        hline_dashed(r, 0, g_W, pts[0]);
        hline_dashed(r, ROW_H - 2, g_W, pts[1]);
    }
    label(r, PAD, 14, g_W - 2 * PAD - bw - 12, title, dashed ? THEME_TEXT_DIM : THEME_TEXT_HI, 16);   /* bw: the buttons */
    label(r, PAD, 42, g_W - 2 * PAD - bw - 12, sub, THEME_TEXT_DIM, 14);
    return r;
}
static void tick(lv_timer_t * t);
static unsigned signature(void) {
    int src[3]; cur_src(src);
    unsigned s = present_mask() | (unsigned)m_has(ENERGY_SRC_HA) << 4;
    for (int v = 0; v < 3; v++) s |= (unsigned)src[v] << (8 + 2 * v);
    ma_info_t in; ma_get_info(&in);
    s |= (unsigned)in.n << 16;                       /* and which of them answer: the card says so */
    for (int i = 0; i < in.n; i++) s |= (unsigned)(in.dev[i].dev_status == 2) << (20 + i);
    return s;
}
static void rebuild(void) {
    if (!g_body) return;
    lv_obj_clean(g_body);
    g_note = NULL;
    memset(g_cell, 0, sizeof g_cell);
    for (int m = 0; m < ENERGY_N_METERS; m++) g_text[m] = g_now[m] = NULL;
    g_sig = signature();
    int src[3]; cur_src(src);
    const int * use = g_mixing ? g_mix_src : src;
    unsigned pm = present_mask();
    /* the order: meters in use first (by value), then the others */
    g_n = 0;
    for (int v = 0; v < 3; v++) {
        int m = use[v], dup = 0;
        for (int i = 0; i < g_n; i++) dup |= g_order[i] == m;
        if (!dup && (pm & (1u << m))) g_order[g_n++] = m;
    }
    for (int m = 0; m < ENERGY_N_METERS; m++) {
        int dup = 0;
        for (int i = 0; i < g_n; i++) dup |= g_order[i] == m;
        if (!dup && (pm & (1u << m))) g_order[g_n++] = m;
    }
    int y = 70;
    for (int i = 0; i < g_n; i++) {
        int m = g_order[i];
        int used = use[0] == m || use[1] == m || use[2] == m;
        int st = g_n <= 2 ? ST_FULL : (g_mixing || used) ? ST_COMP : ST_LINE;
        g_style[m] = st;
        y += build_card(m, y, st, use, g_n) + CARD_GAP;
    }
    if (g_n >= 2) {                                    /* the mix row */
        char sub[96];
        int k = energy_mix_count(src);
        if (g_mixing) {
            lv_obj_t * r = row_card(y, tr("Meters mengen", "Mix meters"), tr("Per waarde kies je de meter.", "Pick the meter per value."), 0, 200 + 12 + 160);
            btn(r, PAD, (ROW_H - UI_FORM_BTN_H) / 2, 200, tr("Opslaan", "Save"), UI_FORM_BTN_DO, on_mix_save, NULL);
            btn(r, PAD + 200 + 12, (ROW_H - UI_FORM_BTN_H) / 2, 160, tr("Terug", "Back"), UI_FORM_BTN_SEC, on_mix_back, NULL);
        } else {
            if (k > 1) snprintf(sub, sizeof sub, k == 2 ? tr("Je gebruikt waarden van twee meters.", "You use values of two meters.")
                                                        : tr("Je gebruikt waarden van drie meters.", "You use values of three meters."));
            else snprintf(sub, sizeof sub, "%s", tr("Kies stroom nu, meterstand stroom en meterstand gas per meter",
                                                    "Pick power now, electricity reading and gas reading per meter"));
            lv_obj_t * r = row_card(y, k > 1 ? tr("Meerdere meters gemengd in gebruik", "Several meters mixed in use")
                                             : tr("Gebruik meerdere meters tegelijk", "Use several meters at once"), sub, 0, 260);
            btn(r, PAD, (ROW_H - UI_FORM_BTN_H) / 2, 260, tr("Meters mengen...", "Mix meters..."), UI_FORM_BTN_SEC, on_mix, NULL);
        }
        y += ROW_H + CARD_GAP;
    }
    if (!g_mixing) {                                   /* the add row: the kinds not added yet */
        char sub[120] = "";
        int left = 0;
        for (int m = 0; m < ENERGY_N_METERS; m++) {       /* 0: the Toon meter adapter, a kind to add too */
            if (pm & (1u << m)) continue;
            snprintf(sub + strlen(sub), sizeof sub - strlen(sub), "%s%s", left++ ? ", " : "", m_name(m));
        }
        /* the green line after a change takes the place of the add row while it shows, when both do not fit */
        int note_on = g_note_until > (long)time(NULL);
        if (left && !(note_on && y + ROW_H + CARD_GAP + 60 > DESIGN_VER - 12)) {
            lv_obj_t * r = row_card(y, tr("Een andere meter die je hebt", "Another meter you have"), sub, 1, 260);
            btn(r, PAD, (ROW_H - UI_FORM_BTN_H) / 2, 260, tr("Meter toevoegen...", "Add a meter..."), UI_FORM_BTN_DO, on_add, NULL);
            y += ROW_H + CARD_GAP;
        }
        if (!g_n)
            label(g_body, 4 + PAD, y + 4, g_W - 2 * PAD, tr("Nog geen meter. Zonder meter toont de Toon geen stroom en gas.",
                                                            "No meter yet. Without a meter the Toon shows no power and gas."), UI_AMBER, 16);
    }
    if (g_note_until > (long)time(NULL) && !g_mixing) {   /* the counters met at the last change */
        lv_obj_t * n = box(g_body, 4, y + 60 <= DESIGN_VER - 12 ? y : DESIGN_VER - 12 - 60, g_W, 60, UI_OK_BG);
        label(n, PAD, 8, g_W - 2 * PAD, tr("De tellers sluiten aan. De grafiek loopt gewoon door.", "The counters meet. The chart just goes on."), 0xffffff, 16);
        label(n, PAD, 33, g_W - 2 * PAD, tr("Vannacht kijkt de Toon nog een keer na.", "Tonight the Toon checks once more."), 0xe0f0e0, 14);
        g_note = n;
    }
    modal_attach_kb(g_body);
    tick(NULL);
}

/* ==================== the live values ==================== */
static void tick(lv_timer_t * t) {
    (void)t;
    if (!g_win) return;
#ifdef SIM
    extern void settings_meters_sim_feed(void);
    settings_meters_sim_feed();
#endif
    if (!g_mixing && signature() != g_sig) { rebuild(); return; }   /* a meter set up elsewhere (Home Assistant window) */
    if (g_note && g_note_until <= (long)time(NULL)) { rebuild(); return; }   /* the line is gone: the add row is back */
    int src[3]; cur_src(src);
    const int * use = g_mixing ? g_mix_src : src;
    long now = (long)time(NULL);
    for (int i = 0; i < g_n; i++) {
        int m = g_order[i], has = m_has(m);
        reading_t r; m_read(m, &r);
        int nu = (use[0] == m) + (use[1] == m) + (use[2] == m);
        char b[160];
        uint32_t col = g_style[m] == ST_FULL ? THEME_TEXT_HI : THEME_TEXT_DIM;
        const char * host = m == ENERGY_SRC_HOMEWIZARD ? settings.p1_elec_host : m == ENERGY_SRC_ESPHOME ? settings.p1esp_host : NULL;
        int full = g_style[m] == ST_FULL;
        if (!r.up && m == ENERGY_SRC_HA && !settings.enable_ha) {
            snprintf(b, sizeof b, "%s", tr("Home Assistant staat uit.", "Home Assistant is off.")); col = UI_AMBER;
        } else if (!r.up && now - g_changed[m] < 12) {
            snprintf(b, sizeof b, "%s", tr("Controleren...", "Checking...")); col = THEME_TEXT_DIM;
        } else if (!r.up) {
            if (host) snprintf(b, sizeof b, tr("Geen antwoord van %s.", "No answer from %s."), host);
            else snprintf(b, sizeof b, "%s", m == ENERGY_SRC_HA ? tr("Geen antwoord van Home Assistant.", "No answer from Home Assistant.")
                                                                : tr("Geen antwoord van de Toon-adapter.", "No answer from the Toon adapter."));
            col = UI_BAD;
        } else if (g_mixing)
            snprintf(b, sizeof b, "%s", full ? tr("Selecteer de waarden die van deze meter moeten komen.", "Select the values that must come from this meter.")
                                             : tr("- Selecteer de waarden", "- Select the values"));
        else if (nu == 3)
            snprintf(b, sizeof b, "%s", !full ? tr("- Gebruikt voor alles", "- Used for everything")
                                    : g_n == 1 ? tr("Stroom en gas komen van deze meter.", "Power and gas come from this meter.")
                                               : tr("Gebruikt voor stroom nu, meterstand stroom en meterstand gas.", "Used for power now, the electricity reading and the gas reading."));
        else if (g_n == 1 && can_use(m, use))
            snprintf(b, sizeof b, "%s", nu ? tr("Deels in gebruik. Kies Gebruiken voor de rest.", "Partly in use. Choose Use for the rest.")
                                           : tr("Staat klaar. Kies Gebruiken voor stroom en gas.", "Ready. Choose Use for power and gas."));
        else if (nu)
            snprintf(b, sizeof b, "%s", full ? tr("Deels in gebruik.", "Partly in use.") : tr("- Deels in gebruik", "- Partly in use"));
        else if (has != ENERGY_HAS_ALL)
            snprintf(b, sizeof b, "%s", full ? tr("Staat klaar. Geeft niet alles: te gebruiken via Meters mengen.", "Ready. Does not give everything: use it by mixing.")
                                             : tr("- Staat klaar", "- Ready"));
        else
            snprintf(b, sizeof b, "%s", full ? tr("Staat klaar. Nu niet gebruikt voor stroom en gas.", "Ready. Not used for power and gas now.")
                                             : tr("- Staat klaar", "- Ready"));
        set_text(g_text[m], b);
        set_col(g_text[m], col);
        if (g_now[m]) {
            char w[32]; fmt_value(ENERGY_VAL_POWER, &r, w, sizeof w);
            snprintf(b, sizeof b, tr("nu %s%s", "now %s%s"), w, !(has & (1 << ENERGY_VAL_ELEC))
                     ? tr("  -  geeft geen meterstand stroom: alleen te mengen", "  -  no electricity reading: for mixing only") : "");
            set_text(g_now[m], b);
        }
        for (int v = 0; v < 3; v++) {
            cell_t * c = &g_cell[m][v];
            if (!c->box) continue;
            int st = !(has & (1 << v)) ? C_NONE : use[v] == m ? C_USED : g_mixing ? C_DASH : C_PLAIN;
            cell_style(c, st);
            if (st == C_NONE) set_text(c->val, tr("geen sensor", "no sensor"));
            else { fmt_value(v, &r, b, sizeof b); set_text(c->val, b); }
            set_col(c->val, st == C_NONE ? THEME_TEXT_DIM : v == ENERGY_VAL_POWER ? UI_OK : THEME_TEXT_HI);
        }
    }
}

/* ==================== changes ==================== */
static void start_readers(const int src[3]) {
    for (int v = 0; v < 3; v++) {
        if (src[v] == ENERGY_SRC_HOMEWIZARD) homewizard_ensure_started();
        if (src[v] == ENERGY_SRC_ESPHOME) p1esphome_start();
    }
}
/* store where each value comes from; no question about the counters, the night check looks at them */
static void move_values(const int src[3]) {
    int es, fx[3];
    energy_mix_store(src, &es, fx);
    settings.energy_source = es;
    settings.src_power = fx[0]; settings.src_elec = fx[1]; settings.src_gas = fx[2];
    if (!settings.client_mode) settings.energy_switch_at = (long)time(NULL);
    settings_save();
    start_readers(src);
    fprintf(stderr, "[meters] power %s, electricity %s, gas %s\n", m_name(src[0]), m_name(src[1]), m_name(src[2]));
}
/* the only meter: every value it has comes from it */
static void on_use(lv_event_t * e) {
    int m = (int)(intptr_t)lv_event_get_user_data(e), src[3];
    cur_src(src);
    for (int v = 0; v < 3; v++) if (m_has(m) & (1 << v)) src[v] = m;
    move_values(src);
    rebuild_later();
}
/* A meter was added (here, or the sensors in the Home Assistant window): a value of a meter that is not there goes to
 * it. Nothing moves while the adapter may still answer (energy_adapter_absent). */
int settings_meters_adopt(void) {
    if (settings.client_mode) return 0;
    int src[3], has[ENERGY_N_METERS];
    cur_src(src);
    unsigned pm = present_mask();
    if (!energy_adapter_absent()) pm |= 1u << ENERGY_SRC_ADAPTER;
    for (int k = 0; k < ENERGY_N_METERS; k++) has[k] = m_has(k);
    if (!energy_mix_adopt(src, pm, has)) return 0;
    move_values(src);
    if (g_win) rebuild_later();
    return 1;
}
/* screen_meteradapters.c: the last adapter has left the list */
void settings_meters_adapter_removed(void) {
    meteradapter_forget();
    if (settings.client_mode) return;
    int src[3], has[ENERGY_N_METERS];
    cur_src(src);
    for (int k = 0; k < ENERGY_N_METERS; k++) has[k] = m_has(k);
    if (energy_mix_adopt(src, present_mask() & ~(1u << ENERGY_SRC_ADAPTER), has)) move_values(src);
}
/* store a choice per value; compare the counters that moved (energy_check.c) */
static void apply(const int nsrc[3], lv_obj_t * popup_parent) {
    int osrc[3]; cur_src(osrc);
    int es, fx[3];
    energy_mix_store(nsrc, &es, fx);
    settings.energy_source = es;
    settings.src_power = fx[0]; settings.src_elec = fx[1]; settings.src_gas = fx[2];
    settings_save();
    start_readers(nsrc);
    fprintf(stderr, "[meters] power %s, electricity %s, gas %s\n", m_name(nsrc[0]), m_name(nsrc[1]), m_name(nsrc[2]));
    energy_switch_t sw;
    memset(&sw, 0, sizeof sw);
    sw.moved_elec = osrc[ENERGY_VAL_ELEC] != nsrc[ENERGY_VAL_ELEC];
    sw.moved_gas = osrc[ENERGY_VAL_GAS] != nsrc[ENERGY_VAL_GAS];
    int from = sw.moved_gas ? osrc[ENERGY_VAL_GAS] : osrc[ENERGY_VAL_ELEC];
    int to = sw.moved_gas ? nsrc[ENERGY_VAL_GAS] : nsrc[ENERGY_VAL_ELEC];
    if (sw.moved_elec && sw.moved_gas && (osrc[1] != osrc[2] || nsrc[1] != nsrc[2])) sw.moved_elec = 0;   /* two pairs: the gas now, the night check does the rest */
    if (!present_mask() || !(present_mask() & (1u << from))) { sw.moved_elec = sw.moved_gas = 0; }       /* the old meter is gone: nothing to compare with */
    reading_t a, b; m_read(from, &a); m_read(to, &b);
    sw.old_name = m_name(from); sw.new_name = m_name(to);
    sw.old_t1 = a.t1; sw.old_t2 = a.t2; sw.new_t1 = b.t1; sw.new_t2 = b.t2;
    sw.old_gas = a.gas; sw.new_gas = b.gas;
    int r = energy_check_after_switch(popup_parent, &sw);
    if (r == 0) g_note_until = (long)time(NULL) + 60;
}
void settings_meters_use_for_all(int m, lv_obj_t * popup_parent) {
    int s[3] = { m, m, m };
    apply(s, popup_parent);
    if (g_win) rebuild_later();
}
static void on_for_all(lv_event_t * e) { settings_meters_use_for_all((int)(intptr_t)lv_event_get_user_data(e), g_win); }

static void on_mix(lv_event_t * e) { (void)e; cur_src(g_mix_src); g_mixing = 1; g_mix_asked = 0; rebuild_later(); }
static void on_mix_back(lv_event_t * e) { (void)e; g_mixing = 0; rebuild_later(); }
static void on_mix_save(lv_event_t * e) {
    (void)e;
    int s[3]; memcpy(s, g_mix_src, sizeof s);
    g_mixing = 0;
    apply(s, g_win);
    rebuild_later();
}
static void on_cell(lv_event_t * e) {
    int k = (int)(intptr_t)lv_event_get_user_data(e), m = k / 3, v = k % 3;
    if (!g_mixing || !(m_has(m) & (1 << v)) || g_mix_src[v] == m) return;
    g_mix_src[v] = m;
    tick(NULL);
}
/* the X while mixing: the choice is not saved yet */
static void on_mix_quit(lv_event_t * e) { (void)e; g_mixing = 0; modal_close(NULL); }
static int ask_close(void) {
    int src[3]; cur_src(src);
    if (!g_mixing || g_mix_asked || !memcmp(src, g_mix_src, sizeof src)) return 0;
    g_mix_asked = 1;
    ui_form_dialog(g_win, tr("Stoppen met mengen?", "Stop mixing?"), tr("Je keuze is nog niet opgeslagen.", "Your choice is not saved yet."),
                   tr("Verder met mengen", "Go on mixing"), tr("Sluiten zonder opslaan", "Close without saving"), UI_BAD_BG, on_mix_quit, NULL);
    return 1;
}

/* ---- the pencil: the address (HomeWizard, ESPHome) or the sensors (Home Assistant) ---- */
static lv_obj_t * g_ta = NULL;
static int g_edit_m;
static void forget_ta(lv_event_t * e) { (void)e; g_ta = NULL; }
static void clean_host(const char * v, char * out, size_t n, int ip_only) {
    size_t o = 0;
    while (*v == ' ') v++;
    if (!strncasecmp(v, "http://", 7)) v += 7;
    for (; *v && *v != '/' && o + 1 < n; v++) {
        unsigned char ch = (unsigned char)*v;
        if (ip_only ? (isdigit(ch) || ch == '.') : (isalnum(ch) || ch == '.' || ch == '-' || ch == ':')) out[o++] = (char)ch;
    }
    out[o] = 0;
}
static int set_host(int m, const char * v) {
    char h[64];
    if (m != ENERGY_SRC_HOMEWIZARD && m != ENERGY_SRC_ESPHOME) return 0;
    clean_host(v, h, sizeof h, m == ENERGY_SRC_HOMEWIZARD);
    if (!h[0]) return 0;
    if (m == ENERGY_SRC_HOMEWIZARD) {
        snprintf(settings.p1_elec_host, sizeof settings.p1_elec_host, "%s", h);
        settings.enable_p1_elec = 1;
    } else snprintf(settings.p1esp_host, sizeof settings.p1esp_host, "%s", h);
    settings_save();
    g_changed[m] = (long)time(NULL);
    if (m == ENERGY_SRC_HOMEWIZARD) homewizard_ensure_started(); else p1esphome_start();
    settings_meters_adopt();
    return 1;
}
static void on_edit_save(lv_event_t * e) {
    (void)e;
    if (g_ta && set_host(g_edit_m, lv_textarea_get_text(g_ta))) rebuild_later();
}
static void prompt_host(int m, int add) {
    g_edit_m = m;
    char title[64], keep[80];
    const char * host = m_sub(m);
    snprintf(title, sizeof title, add ? tr("%s toevoegen", "Add %s") : tr("%s: adres", "%s: address"), m_name(m));
    snprintf(keep, sizeof keep, tr("Behoud %s", "Keep %s"), host);
    const char * sub = m == ENERGY_SRC_HOMEWIZARD ? tr("IP-adres van de HomeWizard P1", "IP address of the HomeWizard P1")
                                                  : tr("Host of IP-adres van de SlimmeLezer", "Host or IP address of the SlimmeLezer");
    ui_form_prompt(g_win, title, sub, add ? "" : host, add ? tr("Terug", "Back") : keep,
                   add ? tr("Toevoegen", "Add") : tr("Bewaar nieuw adres", "Save new address"), on_edit_save, NULL, &g_ta);
    if (!g_ta) return;
    lv_obj_add_event_cb(g_ta, forget_ta, LV_EVENT_DELETE, NULL);
    lv_textarea_set_max_length(g_ta, 63);
    lv_textarea_set_placeholder_text(g_ta, m == ENERGY_SRC_HOMEWIZARD ? "192.168.1.40" : "slimmelezer.local");
    if (m == ENERGY_SRC_HOMEWIZARD) { lv_textarea_set_accepted_chars(g_ta, "0123456789."); ta_make_numeric(g_ta); }
}
static void ha_setup(void) {
    if (!settings.enable_ha) { settings.enable_ha = 1; settings_save(); ha_start(); }
    open_ha_entities_tab(2);
}
static void on_edit(lv_event_t * e) {
    int m = (int)(intptr_t)lv_event_get_user_data(e);
    if (m == ENERGY_SRC_HA) ha_setup(); else prompt_host(m, 0);
}

/* ---- the bin ---- */
static int g_del_m;
static void remove_meter(int m) {
    int src[3]; cur_src(src);
    int has[ENERGY_N_METERS];
    for (int k = 0; k < ENERGY_N_METERS; k++) has[k] = m_has(k);
    unsigned pm = present_mask();
    energy_mix_after_remove(src, m, pm, has);
    if (m == ENERGY_SRC_HOMEWIZARD) { settings.enable_p1_elec = 0; settings.p1_elec_host[0] = 0; }
    if (m == ENERGY_SRC_ESPHOME) settings.p1esp_host[0] = 0;
    if (m == ENERGY_SRC_HA) {
        settings.ha_power_entity[0] = settings.ha_gas_entity[0] = 0;
        settings.ha_elec_t1_entity[0] = settings.ha_elec_t2_entity[0] = 0;
    }
    fprintf(stderr, "[meters] removed %s\n", m_name(m));
    move_values(src);
}
static void on_del_yes(lv_event_t * e) { (void)e; remove_meter(g_del_m); rebuild_later(); }
static void on_del(lv_event_t * e) {
    int m = g_del_m = (int)(intptr_t)lv_event_get_user_data(e);
    int src[3]; cur_src(src);
    unsigned pm = present_mask() & ~(1u << m);
    int nu = (src[0] == m) + (src[1] == m) + (src[2] == m);
    char t[64], b[240], keep[64];
    snprintf(t, sizeof t, tr("%s verwijderen?", "Remove %s?"), m_name(m));
    snprintf(keep, sizeof keep, tr("Behoud %s", "Keep %s"), m_name(m));
    if (!pm)
        snprintf(b, sizeof b, "%s", tr("Dit is je enige meter. Daarna toont de Toon geen stroom en gas tot je een meter toevoegt. De grafieken blijven bewaard.",
                                       "This is your only meter. After that the Toon shows no power and gas until you add a meter. The charts are kept."));
    else if (!nu)
        snprintf(b, sizeof b, tr("%s is nu niet in gebruik. Er verandert niets aan stroom en gas.", "%s is not in use now. Nothing changes for power and gas."), m_name(m));
    else {
        int has[ENERGY_N_METERS], ns[3];
        for (int k = 0; k < ENERGY_N_METERS; k++) has[k] = m_has(k);
        memcpy(ns, src, sizeof ns);
        energy_mix_after_remove(ns, m, present_mask(), has);
        if (energy_mix_single(ns)) snprintf(b, sizeof b, tr("Stroom en gas komen dan van %s. De grafieken blijven bewaard.",
                                                            "Power and gas then come from %s. The charts are kept."), m_name(ns[0]));
        else snprintf(b, sizeof b, "%s", tr("De waarden van deze meter komen dan van je andere meters. De grafieken blijven bewaard.",
                                            "The values of this meter then come from your other meters. The charts are kept."));
    }
    ui_form_dialog(g_win, t, b, keep, tr("Verwijderen", "Remove"), UI_BAD_BG, on_del_yes, NULL);
}

/* ---- Meter toevoegen ---- */
static lv_obj_t * g_add_card = NULL;
static void on_add_pick(lv_event_t * e) {
    int m = (int)(intptr_t)lv_event_get_user_data(e);
    energy_popup_close(g_add_card);
    g_add_card = NULL;
    if (m == ENERGY_SRC_ADAPTER) on_adapter_add();
    else if (m == ENERGY_SRC_HA) ha_setup();
    else if (m == ENERGY_SRC_HOMEWIZARD || m == ENERGY_SRC_ESPHOME) prompt_host(m, 1);   /* -1: Terug */
}
static void on_add_gone(lv_event_t * e) { (void)e; g_add_card = NULL; }
/* What the list offers: 1 = a kind that is not there yet, 2 = one more Toon meter adapter (for solar panels, for example) */
static int can_add(int m, unsigned pm) {
    if (!(pm & (1u << m))) return 1;
    if (m != ENERGY_SRC_ADAPTER) return 0;
    ma_info_t in; ma_get_info(&in);
    return in.n > 0 && in.n < MA_MAX_DEV ? 2 : 0;
}
static void on_add(lv_event_t * e) {
    (void)e;
    unsigned pm = present_mask();
    int n = 0;
    for (int m = 0; m < ENERGY_N_METERS; m++) n += can_add(m, pm) != 0;
    if (!n || !g_win) return;
    const int pitch = n >= 4 ? 66 : 78, rh = n >= 4 ? 60 : 70;     /* four kinds: smaller rows, they must fit */
    int h = 76 + n * pitch + UI_FORM_BTN_H + 40;
    g_add_card = energy_popup(g_win, 680, h, tr("Meter toevoegen", "Add a meter"));
    lv_obj_add_event_cb(g_add_card, on_add_gone, LV_EVENT_DELETE, NULL);
    int y = 68;
    for (int m = 0; m < ENERGY_N_METERS; m++) {
        int more = can_add(m, pm);
        if (!more) continue;
        lv_obj_t * r = box(g_add_card, 20, y, 640, rh, THEME_CARD_BG);
        label(r, PAD, rh - 60 + 10, 380, more == 2 ? tr("Nog een Toon-meteradapter", "Another Toon meter adapter") : m_name(m), THEME_TEXT_HI, 18);
        label(r, PAD, rh - 70 + 40, 640 - 2 * PAD - 170, more == 2 ? tr("Bijvoorbeeld voor je zonnepanelen", "For your solar panels, for example")
                                                                   : m_hint(m), THEME_TEXT_DIM, 14);
        lv_obj_t * b = ui_form_button(r, tr("Kies deze", "Choose"), 160, UI_FORM_BTN_SEC, on_add_pick, (void *)(intptr_t)m);
        lv_obj_align(b, LV_ALIGN_RIGHT_MID, -SX(10), 0);
        y += pitch;
    }
    lv_obj_t * back = ui_form_button(g_add_card, tr("Terug", "Back"), 270, UI_FORM_BTN_SEC, NULL, NULL);
    lv_obj_align(back, LV_ALIGN_BOTTOM_LEFT, SX(24), -SY(20));
    lv_obj_add_event_cb(back, on_add_pick, LV_EVENT_CLICKED, (void *)(intptr_t)-1);
}

/* ---- the Toon adapter's inputs (screen_meteradapters.c, "Ingangen instellen") ---- */
static lv_obj_t * g_hidden = NULL;
static void inputs_done(void) {
    if (g_hidden && lv_obj_is_valid(g_hidden)) lv_obj_clear_flag(g_hidden, LV_OBJ_FLAG_HIDDEN);
    g_hidden = NULL;
    if (g_win) rebuild_later();
}
static void on_inputs(lv_event_t * e) {
    (void)e;
    ma_info_t in; ma_get_info(&in);
    if (!in.n) return;
    int k = 0;
    for (int i = 0; i < in.n; i++) if (in.dev[i].dev_status == 2) { k = i; break; }
    g_hidden = cur_modal;                         /* the window is on the top layer: a pushed screen would be under it */
    if (g_hidden) lv_obj_add_flag(g_hidden, LV_OBJ_FLAG_HIDDEN);
    screen_meteradapters_flow(MA_FLOW_METERS, in.dev[k].uuid, inputs_done);
}

/* The adapter's own flows (screen_meteradapters.c): add / take over (one popup), remove. The window hides while one runs. */
static void adapter_flow(int kind, const char * uuid) {
    g_hidden = cur_modal;
    if (g_hidden) lv_obj_add_flag(g_hidden, LV_OBJ_FLAG_HIDDEN);
    screen_meteradapters_flow(kind, uuid, inputs_done);
}
static void on_adapter_add(void) { adapter_flow(MA_FLOW_ADD, NULL); }
static void on_adapters(lv_event_t * e) { (void)e; adapter_flow(MA_FLOW_LIST, NULL); }
static void on_adapter_del(lv_event_t * e) {
    (void)e;
    ma_info_t in; ma_get_info(&in);
    if (!in.n) return;
    adapter_flow(MA_FLOW_REMOVE, in.dev[0].uuid);
}

/* ==================== the window ==================== */
static void on_gone(lv_event_t * e) {
    (void)e;
    if (g_tmr) { lv_timer_del(g_tmr); g_tmr = NULL; }
    g_win = g_body = NULL; g_note = NULL; g_add_card = NULL;
    g_mixing = 0;
    memset(g_cell, 0, sizeof g_cell);
    for (int m = 0; m < ENERGY_N_METERS; m++) g_text[m] = g_now[m] = NULL;
}
void open_meters_modal(lv_event_t * e) {
    (void)e;
#ifdef SIM
    extern void settings_meters_sim_setup(void);
    settings_meters_sim_setup();
#endif
    g_modal_wide = 1;
    g_body = modal_open(tr("Stroom en gas", "Power and gas"), 480);
    g_win = cur_modal;
    g_W = modal_form_w();
    g_mixing = 0;
    lv_obj_add_event_cb(g_body, on_gone, LV_EVENT_DELETE, NULL);
    modal_set_close_ask(ask_close);
    rebuild();
    g_tmr = lv_timer_create(tick, 1000, NULL);
#ifdef SIM
    extern void settings_meters_sim_mix(int on);
    extern void settings_meters_sim_pick(int m, int v);
    extern void settings_meters_sim_dialog(const char * what);
    if (getenv("SIM_SG_MIX")) {                   /* screenshots: mixing, with picks "mv,mv" */
        settings_meters_sim_mix(1);
        for (const char * p = getenv("SIM_SG_MIX"); p[0] >= '0' && p[1] >= '0'; ) {
            settings_meters_sim_pick(p[0] - '0', p[1] - '0');
            p += 2;
            if (*p == ',') p++;
        }
    }
    if (getenv("SIM_SG_DLG")) settings_meters_sim_dialog(getenv("SIM_SG_DLG"));
#endif
}

/* The caption of the Settings tile: the meter, "Meerdere meters", or "Grafiek nakijken" (orange) after the night
 * check found a jump. */
const char * settings_meters_caption(int * warn) {
    static char b[48];
    if (warn) *warn = 0;
    if (energy_check_found(NULL, 0)) { if (warn) *warn = 1; return tr("Grafiek nakijken", "Check the chart"); }
    snprintf(b, sizeof b, "%s", tr("meters & adapter", "meters & adapter"));     /* the tile sits under AANSLUITINGEN */
    return b;
}
/* screen_meteradapters.c: after "Ingangen instellen", may the adapter take over? 1 = it reads power and gas while
 * another meter is in use for them. *other = that meter's name. */
int settings_meters_adapter_offer(const char ** other) {
    int src[3]; cur_src(src);
    if (src[0] == 0 && src[1] == 0 && src[2] == 0) return 0;
    if (other) *other = m_name(src[ENERGY_VAL_GAS] != 0 ? src[ENERGY_VAL_GAS] : src[ENERGY_VAL_POWER]);
    return 1;
}

#ifdef SIM
/* ---- the sim: meters with values, for screenshots and the tests ----
 * SIM_SG_METERS  which meters are there: "hw", "hw,esp", "hw,esp,ha" ... (the adapter comes from the sim's own data)
 * SIM_SG_SRC     the source per value, three digits ("111" = HomeWizard for all, "112" = gas from ESPHome)
 * SIM_SG_HA_NOELEC  Home Assistant without electricity counters */
static int g_sim = 0;
void settings_meters_sim_feed(void) {
    if (!g_sim) return;
    if (getenv("SIM_SG_ADAPTER")) {
        meter_state.connected = 1; meter_state.power_w = 380;
        meter_state.reading_elec_normal_wh = 4811000; meter_state.reading_elec_low_wh = 3904000; meter_state.reading_gas_l = 1284500;
    }
    hw_state.connected_p1 = 1; hw_state.power_w = 384; hw_state.kwh_import_t1 = 3905.2f; hw_state.kwh_import_t2 = 4812.4f; hw_state.gas_m3 = 1284.512f;
    p1esp_state.connected = 1; p1esp_state.power_w = 386; p1esp_state.kwh_import_t1 = 3905.3f; p1esp_state.kwh_import_t2 = 4812.5f; p1esp_state.gas_m3 = 1284.512f;
    ha_state.connected = 1; ha_state.have_power = 1; ha_state.energy_power_w = 412; ha_state.have_gas = 1; ha_state.energy_gas_m3 = 1284.49f;
    ha_state.have_elec_t1 = ha_state.have_elec_t2 = !getenv("SIM_SG_HA_NOELEC");
    ha_state.elec_t1_wh = 3905400; ha_state.elec_t2_wh = 4812600;
}
void settings_meters_sim_adapter2(int up) {       /* SIM_SG_ADAPTER=2: a second one, for solar; up: it answers */
    ma_info_t in; ma_get_info(&in);
    if (in.n < 1) return;
    in.seq++; in.n = 2;
    ma_dev_t * d = &in.dev[1];
    memset(d, 0, sizeof *d);
    snprintf(d->uuid, sizeof d->uuid, "sim-ma-2");
    snprintf(d->ident, sizeof d->ident, "Meetmodule 2");
    d->dev_status = up ? 2 : 1; d->n_usage = 1;
    snprintf(d->usage[0].type, sizeof d->usage[0].type, "solar");
    ma_own_set_info(&in);
}
void settings_meters_sim_adapter(void) {          /* SIM_SG_ADAPTER: a Toon meter adapter that reads power and gas */
    ma_info_t in;
    memset(&in, 0, sizeof in);
    in.seq = 1; in.n = 1;
    snprintf(in.dev[0].uuid, sizeof in.dev[0].uuid, "sim-ma-1");
    snprintf(in.dev[0].ident, sizeof in.dev[0].ident, "Meetmodule 1");
    in.dev[0].dev_status = 2; in.dev[0].n_usage = 2;
    snprintf(in.dev[0].usage[0].type, sizeof in.dev[0].usage[0].type, "elec"); in.dev[0].usage[0].measure = 1;
    snprintf(in.dev[0].usage[1].type, sizeof in.dev[0].usage[1].type, "gas");  in.dev[0].usage[1].measure = 1;
    ma_own_set_info(&in);
}
void settings_meters_sim_setup(void) {
    static int done = 0;                          /* once: in the VNC sim a change made in the window stays */
    const char * ms = getenv("SIM_SG_METERS");
    if (done) return;
    done = 1;
    if (getenv("SIM_SG_ADAPTER")) settings_meters_sim_adapter();
    if (getenv("SIM_SG_ADAPTER") && getenv("SIM_SG_ADAPTER")[0] == '2') settings_meters_sim_adapter2(0);
    if (!ms) return;
    g_sim = 1;
    settings.enable_p1_elec = strstr(ms, "hw") != NULL;
    snprintf(settings.p1_elec_host, sizeof settings.p1_elec_host, "%s", strstr(ms, "hw") ? "192.168.1.40" : "");
    snprintf(settings.p1esp_host, sizeof settings.p1esp_host, "%s", strstr(ms, "esp") ? "slimmelezer.local" : "");
    if (strstr(ms, "ha")) {
        settings.enable_ha = 1;
        snprintf(settings.ha_host, sizeof settings.ha_host, "ha.local:8123");
        snprintf(settings.ha_power_entity, sizeof settings.ha_power_entity, "sensor.power");
        snprintf(settings.ha_gas_entity, sizeof settings.ha_gas_entity, "sensor.gas");
        if (!getenv("SIM_SG_HA_NOELEC")) {
            snprintf(settings.ha_elec_t1_entity, sizeof settings.ha_elec_t1_entity, "sensor.t1");
            snprintf(settings.ha_elec_t2_entity, sizeof settings.ha_elec_t2_entity, "sensor.t2");
        } else settings.ha_elec_t1_entity[0] = settings.ha_elec_t2_entity[0] = 0;
    } else settings.ha_power_entity[0] = settings.ha_gas_entity[0] = settings.ha_elec_t1_entity[0] = settings.ha_elec_t2_entity[0] = 0;
    const char * s = getenv("SIM_SG_SRC");
    if (s && strlen(s) >= 3) {
        int src[3] = { s[0] - '0', s[1] - '0', s[2] - '0' }, es, fx[3];
        energy_mix_store(src, &es, fx);
        settings.energy_source = es; settings.src_power = fx[0]; settings.src_elec = fx[1]; settings.src_gas = fx[2];
    }
    settings_meters_sim_feed();
}
void settings_meters_sim_data(int on) { g_sim = on; if (on) settings_meters_sim_feed(); }
void settings_meters_sim_mix(int on) { if (on) { cur_src(g_mix_src); g_mixing = 1; } else g_mixing = 0; rebuild(); }
void settings_meters_sim_pick(int m, int v) {
    lv_event_t fake; memset(&fake, 0, sizeof fake);
    fake.user_data = (void *)(intptr_t)(m * 3 + v);
    on_cell(&fake);
}
void settings_meters_sim_save(void) { on_mix_save(NULL); }
void settings_meters_sim_for_all(int m) { settings_meters_use_for_all(m, g_win); }
void settings_meters_sim_remove(int m) { remove_meter(m); if (g_win) rebuild(); }
void settings_meters_sim_dialog(const char * what) {
    lv_event_t fake; memset(&fake, 0, sizeof fake);
    if (!strcmp(what, "add")) on_add(NULL);
    if (!strncmp(what, "del", 3)) { fake.user_data = (void *)(intptr_t)(what[3] - '0'); on_del(&fake); }
    if (!strncmp(what, "edit", 4)) { fake.user_data = (void *)(intptr_t)(what[4] - '0'); on_edit(&fake); }
    if (!strcmp(what, "addesp")) prompt_host(ENERGY_SRC_ESPHOME, 1);
    if (!strcmp(what, "adapteradd")) on_adapter_add();
    if (!strcmp(what, "adapterdel")) on_adapter_del(NULL);
    if (!strcmp(what, "adapters")) on_adapters(NULL);
    if (!strcmp(what, "quit")) { if (!ask_close()) {} }
    if (!strcmp(what, "jump") || !strcmp(what, "nocompare") || !strcmp(what, "meet")) {   /* the compare at a change */
        energy_switch_t sw = { 1, 1, m_name(0), m_name(1), 1891.0, 2920.0, 1891.4, 2920.5, 1094.1, 1284.512 };
        if (!strcmp(what, "nocompare")) sw.old_gas = -1;
        if (!strcmp(what, "meet")) sw.new_gas = 1094.3;
        if (energy_check_after_switch(g_win, &sw) == 0) { g_note_until = (long)time(NULL) + 60; rebuild(); }
    }
    if (!strcmp(what, "check")) energy_check_open(g_win);
}
int settings_meters_sim_cards(void) { return g_n; }
int settings_meters_sim_cell(int m, int v) { return g_cell[m][v].box ? g_cell[m][v].state : -1; }
#endif
