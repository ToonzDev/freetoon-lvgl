/*
 * settings_zonwater.c - Settings windows "Water" and "Zon" (29 Dec 2026, docs/ui-polish/STYLEGUIDE.md, mockups zw_round145).
 * Both sit under AANSLUITINGEN in Settings > Thermostaat & energie, next to Stroom en gas, and look like it: a card
 * per meter with value cells; a cell in use has the blue frame. They were the tabs Water and Zon of Integraties.
 *
 * Water: one card for the water meter that is read.
 *   +-- HomeWizard-watermeter  192.168.1.41 . Verbonden ---------------- [Andere bron...] --+
 *   | Water komt van deze meter. Kies wat de tegel toont.                                    |
 *   | [Meterstand      op de tegel] [Verbruik vandaag          ]   a tap on a cell picks it  |
 *   |  Sensor      Correctie     Tegel                                      [Corrigeren...]  |
 *   |  142,386  +  +0,200    =   142,586 m3                                                  |
 *   +----------------------------------------------------------------------------------------+
 *   "Andere bron..." opens "Waar komt water vandaan?" (Automatisch / HomeWizard / ToonWater, Terug at the bottom
 *   right); HomeWizard and ToonWater ask the IP address in a popup with a status line.
 *
 * Zon: a card per source; every source is read, a switch "Telt mee" says whether it counts for the Zon tile
 * (settings.solar_off, solar_counts() in energy.c). Then a row to add a source and the sum "ZON OP DE TEGEL".
 *   +-- kWh-meter 1  192.168.1.60 . Verbonden -- [Zon nu 1.240 W]  Telt mee (o)  [ / ] [bin] --+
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
#include "energy_check.h"
#include "homewizard.h"
#include "homeassistant.h"
#include "meteradapter.h"
#include "ma_admin.h"
#include "solar_app.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <time.h>
#include <pthread.h>
#include <unistd.h>

void open_ha_entities_tab(int tab);          /* settings_integrations.c */

#define PAD      14
#define CARD_GAP 8
#define ROW_H    76                           /* the add row and the sum row: a standard button with 12 above and under */

/* ==================== small parts (as in settings_meters.c) ==================== */
static lv_obj_t * label(lv_obj_t * p, int x, int y, int w, const char * t, uint32_t col, int font) {
    lv_obj_t * l = lv_label_create(p);
    if (w > 0) {                                     /* one line, cut with "..." */
        lv_obj_set_size(l, SX(w), lv_font_get_line_height(SF(font)));
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    }
    lv_obj_set_style_text_font(l, SF(font), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    lv_label_set_text(l, t);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, SX(x), SY(y));
    return l;
}
static int text_w(const char * t, int font) {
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
static void fmt_power(char * b, size_t n, float w) {
    char x[32];
    if (w < 1000) snprintf(b, n, "%d W", (int)(w < 0 ? 0 : w));
    else { fmt_num(x, sizeof x, w, 0); snprintf(b, n, "%s W", x); }
}
static void fmt_m3(char * b, size_t n, double m3) {
    if (m3 < 0) { snprintf(b, n, "--"); return; }
    char v[32]; fmt_num(v, sizeof v, m3, 3); snprintf(b, n, "%s m\xc2\xb3", v);
}
/* a value cell: name at the top, value under it, "op de tegel" / nothing at the top right; used = the blue frame */
typedef struct { lv_obj_t * box, * name, * val, * tag; int state; } cell_t;
static void cell_style(cell_t * c, int used, int grey) {
    int st = grey ? 2 : used;
    if (!c->box || c->state == st) return;
    c->state = st;
    lv_obj_set_style_bg_color(c->box, lv_color_hex(used ? THEME_BTN_ACCENT : THEME_CARD_BG), 0);
    lv_obj_set_style_bg_opa(c->box, grey ? LV_OPA_50 : LV_OPA_COVER, 0);
    /* an outline drawn inside the box, not a border: a border makes the content area smaller, so the text moved 2 px
     * when the frame came or went (STYLEGUIDE 9.2 rule 11) */
    lv_obj_set_style_outline_width(c->box, used ? 2 : 0, 0);
    lv_obj_set_style_outline_pad(c->box, -2, 0);
    lv_obj_set_style_outline_color(c->box, lv_color_hex(THEME_ACCENT_BLUE), 0);
    if (c->tag) { if (used) lv_obj_clear_flag(c->tag, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(c->tag, LV_OBJ_FLAG_HIDDEN); }
    set_col(c->name, used ? THEME_TEXT_HI : THEME_TEXT_DIM);
}
static void cell_make(cell_t * c, lv_obj_t * card, int x, int y, int w, int h, const char * name, const char * tag,
                      lv_event_cb_t cb, void * ud) {
    memset(c, 0, sizeof *c);
    c->state = -1;
    c->box = lv_obj_create(card);
    lv_obj_remove_style_all(c->box);
    lv_obj_set_size(c->box, SX(w), SY(h));
    lv_obj_align(c->box, LV_ALIGN_TOP_LEFT, SX(x), SY(y));
    lv_obj_set_style_radius(c->box, 8, 0);
    lv_obj_clear_flag(c->box, LV_OBJ_FLAG_SCROLLABLE);
    if (cb) { lv_obj_add_flag(c->box, LV_OBJ_FLAG_CLICKABLE); lv_obj_add_event_cb(c->box, cb, LV_EVENT_CLICKED, ud); }
    int tw = tag ? text_w(tag, 12) : 0;
    c->name = label(c->box, 10, 6, w - 20 - (tw ? tw + 10 : 0), name, THEME_TEXT_DIM, 14);
    c->val = label(c->box, 10, h - 32, w - 20, "", THEME_TEXT_HI, 18);
    if (tag) {
        c->tag = label(c->box, 0, 6, 0, tag, THEME_TEXT_HI, 12);
        lv_obj_align(c->tag, LV_ALIGN_TOP_RIGHT, -SX(10), SY(8));
        lv_obj_add_flag(c->tag, LV_OBJ_FLAG_HIDDEN);
    }
}
/* ==================== a popup with an address field ====================
 * At the top under the header (the keyboard fits below), a line of text, "IP-adres", the field and a status line;
 * Terug at the left, the green button at the right. The green button first asks the device (GET /api on a thread,
 * homewizard_probe()); without an answer the popup stays with a red line. ToonWater is saved without asking. */
typedef void (*ip_apply_t)(const char * ip, int arg);
static lv_obj_t * g_win = NULL;                /* the window that is open (Water or Zon) */
static lv_obj_t * g_ip_bd = NULL, * g_ip_ta = NULL, * g_ip_st = NULL, * g_ip_dot = NULL;
static lv_timer_t * g_ip_tmr = NULL;
static ip_apply_t g_ip_apply;
static int g_ip_arg, g_ip_probe;
static volatile int s_probe_state = 0;        /* 0 idle, 1 busy, 2 answer, 3 no answer */
static volatile unsigned s_probe_gen = 0;
static char s_probe_ip[64];
static void * probe_thread(void * arg) {
    unsigned gen = (unsigned)(uintptr_t)arg;
    char ip[64]; snprintf(ip, sizeof ip, "%s", s_probe_ip);
    int ok = homewizard_probe(ip);
    if (gen == s_probe_gen) s_probe_state = ok ? 2 : 3;
    return NULL;
}
static void ip_status(uint32_t col, const char * t) {
    if (!g_ip_st) return;
    set_text(g_ip_st, t);
    set_col(g_ip_st, col);
    lv_obj_set_style_bg_color(g_ip_dot, lv_color_hex(col), 0);
    if (t[0]) lv_obj_clear_flag(g_ip_dot, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(g_ip_dot, LV_OBJ_FLAG_HIDDEN);
}
static void ip_close(void) {
    if (g_ip_tmr) { lv_timer_del(g_ip_tmr); g_ip_tmr = NULL; }
    s_probe_gen++; s_probe_state = 0;
    lv_obj_t * bd = g_ip_bd;
    g_ip_bd = g_ip_ta = g_ip_st = g_ip_dot = NULL;
    if (bd && lv_obj_is_valid(bd)) { lv_obj_add_flag(bd, LV_OBJ_FLAG_HIDDEN); lv_obj_del_async(bd); }
}
static void ip_gone(lv_event_t * e) {
    (void)e;
    if (g_ip_tmr) { lv_timer_del(g_ip_tmr); g_ip_tmr = NULL; }
    s_probe_gen++; s_probe_state = 0;
    g_ip_bd = g_ip_ta = g_ip_st = g_ip_dot = NULL;
}
static void ip_tick(lv_timer_t * t) {
    (void)t;
    if (s_probe_state == 2) { s_probe_state = 0; g_ip_apply(s_probe_ip, g_ip_arg); ip_close(); return; }
    if (s_probe_state == 3) {
        char b[96];
        snprintf(b, sizeof b, tr("Geen antwoord van %s.", "No answer from %s."), s_probe_ip);
        ip_status(UI_BAD, b);
        s_probe_state = 0;
    }
}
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
static void on_ip_back(lv_event_t * e) { (void)e; ip_close(); }
static void on_ip_go(lv_event_t * e) {
    (void)e;
    if (!g_ip_ta || s_probe_state == 1) return;
    char ip[64];
    clean_host(lv_textarea_get_text(g_ip_ta), ip, sizeof ip, g_ip_probe);   /* HomeWizard: an IP address; ToonWater: a host name too */
    if (!ip[0]) { ip_status(THEME_TEXT_DIM, g_ip_probe ? tr("Vul het IP-adres in.", "Enter the IP address.") : tr("Vul de hostnaam of het IP-adres in.", "Enter the host name or IP address.")); return; }
    snprintf(s_probe_ip, sizeof s_probe_ip, "%s", ip);
    if (!g_ip_probe) { g_ip_apply(ip, g_ip_arg); ip_close(); return; }
    ip_status(THEME_TEXT_DIM, tr("Controleren...", "Checking..."));
    s_probe_state = 1;
    pthread_t th;
    if (pthread_create(&th, NULL, probe_thread, (void *)(uintptr_t)++s_probe_gen) != 0) { s_probe_state = 3; return; }
    pthread_detach(th);
}
static void ip_popup(const char * title, const char * text, const char * value, const char * ph, const char * go,
                     int probe, ip_apply_t apply, int arg) {
    if (!g_win) return;
    ip_close();
    g_ip_apply = apply; g_ip_arg = arg; g_ip_probe = probe;
    lv_obj_t * bd = lv_obj_create(g_win);
    lv_obj_remove_style_all(bd);
    lv_obj_set_size(bd, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(bd, 0, 0);
    lv_obj_set_style_bg_color(bd, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(bd, LV_OPA_70, 0);
    lv_obj_clear_flag(bd, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(bd, LV_OBJ_FLAG_CLICKABLE);
    ui_page_raise_header(g_win);
    lv_obj_add_event_cb(bd, ip_gone, LV_EVENT_DELETE, NULL);
    const int W = 680, H = 290;
    lv_obj_t * card = lv_obj_create(bd);
    lv_obj_set_size(card, SX(W), SY(H));
    lv_obj_align(card, LV_ALIGN_TOP_MID, 0, SY(68));         /* under the header, above the keyboard */
    lv_obj_set_style_bg_color(card, lv_color_hex(THEME_ROW_BG), 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_set_style_pad_all(card, SX(16), 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
    label(card, 0, 0, W - 32, title, THEME_TEXT_HI, 22);
    label(card, 0, 38, W - 32, text, THEME_TEXT_HI, 16);
    label(card, 0, 70, W - 32, probe ? tr("IP-adres", "IP address") : tr("Hostnaam of IP-adres", "Host name or IP address"), THEME_TEXT_DIM, 14);
    lv_obj_t * ta = lv_textarea_create(card);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_max_length(ta, 63);
    lv_textarea_set_placeholder_text(ta, ph);
    if (probe) { lv_textarea_set_accepted_chars(ta, "0123456789."); ta_make_numeric(ta); }   /* ToonWater: the normal keyboard, a host name may be typed */
    lv_textarea_set_text(ta, value ? value : "");
    lv_obj_set_size(ta, SX(380), SY(UI_FORM_FIELD_H));
    lv_obj_align(ta, LV_ALIGN_TOP_LEFT, 0, SY(94));
    g_ip_dot = lv_obj_create(card);
    lv_obj_remove_style_all(g_ip_dot);
    lv_obj_set_size(g_ip_dot, SX(12), SX(12));
    lv_obj_set_style_radius(g_ip_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(g_ip_dot, LV_OPA_COVER, 0);
    lv_obj_align(g_ip_dot, LV_ALIGN_TOP_LEFT, 0, SY(156));
    lv_obj_add_flag(g_ip_dot, LV_OBJ_FLAG_HIDDEN);
    g_ip_st = label(card, 22, 150, W - 32 - 22, "", THEME_TEXT_DIM, 16);
    int bw = (W - 32 - 16) / 2;
    lv_obj_t * b = ui_form_button(card, tr("Terug", "Back"), bw, UI_FORM_BTN_SEC, on_ip_back, NULL);
    lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    b = ui_form_button(card, go, bw, UI_FORM_BTN_DO, on_ip_go, NULL);
    lv_obj_align(b, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    g_ip_bd = bd; g_ip_ta = ta;
    s_probe_state = 0;
    g_ip_tmr = lv_timer_create(ip_tick, 200, NULL);
    if (ui_form_kb_hook) ui_form_kb_hook(card);
}
/* a "choose one" popup: rows with a name, a hint and "Kies deze" (or a lit "In gebruik"), Terug at the bottom right */
typedef struct { const char * name, * hint; int state; } pick_row_t;    /* state 0 Kies deze, 1 In gebruik, 2 Vol */
static lv_obj_t * g_pick = NULL;
static void on_pick_gone(lv_event_t * e) { (void)e; g_pick = NULL; }
static void pick_close(void) { if (g_pick) energy_popup_close(g_pick); g_pick = NULL; }
static void on_pick_back(lv_event_t * e) { (void)e; pick_close(); }
static void pick_popup(const char * title, const pick_row_t * rows, int n, lv_event_cb_t cb) {
    if (!g_win) return;
    const int pitch = 78, rh = 70;
    int h = 76 + n * pitch + UI_FORM_BTN_H + 36;
    g_pick = energy_popup(g_win, 680, h, title);
    lv_obj_add_event_cb(g_pick, on_pick_gone, LV_EVENT_DELETE, NULL);
    int y = 68;
    for (int i = 0; i < n; i++) {
        lv_obj_t * r = box(g_pick, 20, y, 640, rh, THEME_CARD_BG);
        label(r, PAD, 10, 440, rows[i].name, rows[i].state == 2 ? THEME_TEXT_DIM : THEME_TEXT_HI, 18);
        label(r, PAD, 40, 440, rows[i].hint, THEME_TEXT_DIM, 14);
        const char * bt = rows[i].state == 1 ? tr("In gebruik", "In use") : rows[i].state == 2 ? tr("Vol", "Full") : tr("Kies deze", "Choose");
        lv_obj_t * b = ui_form_button(r, bt, 160, rows[i].state == 1 ? THEME_BTN_ACCENT : UI_FORM_BTN_SEC,
                                      rows[i].state ? NULL : cb, (void *)(intptr_t)i);
        lv_obj_align(b, LV_ALIGN_RIGHT_MID, -SX(10), 0);
        if (rows[i].state == 2) ui_form_enable(b, 0);
        y += pitch;
    }
    lv_obj_t * back = ui_form_button(g_pick, tr("Terug", "Back"), 220, UI_FORM_BTN_SEC, on_pick_back, NULL);
    lv_obj_align(back, LV_ALIGN_BOTTOM_RIGHT, -SX(24), -SY(20));      /* Terug at the bottom right (29 Dec 2026) */
}

/* ======================================================================================================== */
/* ==================== Water ==================== */
static lv_obj_t * g_wbody = NULL;
static int g_W;
static lv_timer_t * g_wtmr = NULL;
static cell_t g_wcell[2];
static lv_obj_t * g_wbtn[2], * g_wchosen[2];      /* "Toon op tegel" / "Op de tegel" in each cell */
static lv_obj_t * g_wstate = NULL, * g_wsum[3] = { NULL }, * g_wfix = NULL;
static long g_wchanged = 0;
static int g_wsig = -1;

/* a client Toon (settings.client_mode) shows the water of the master Toon: no meter to choose or to correct here */
static int water_found(void) { int s = water_source(); return settings.client_mode || s == WATER_SRC_ADAPTER || s == WATER_SRC_ENECO; }
static int water_pick(void) { return settings.client_mode ? 0 : water_choice(); }
static void water_rebuild(void);
static void water_tick(lv_timer_t * t);
static void water_rebuild_async(void * u) { (void)u; if (g_wbody) water_rebuild(); }
static void water_rebuild_later(void) { lv_async_call(water_rebuild_async, NULL); }
static int water_sig(void) { return water_pick() * 4 + water_found() + (water_source() == WATER_SRC_ENECO) * 2; }

static void on_wcell(lv_event_t * e) {
    int m = (int)(intptr_t)lv_event_get_user_data(e);
    if (settings.water_tile_mode == m) return;
    settings.water_tile_mode = m;
    settings_save();
    ui_refresh_home();
    water_tick(NULL);                                /* the frame and the buttons swap at once */
}
/* ---- the source ---- */
static void water_use(int src, const char * host) {
    settings.water_src = src;
    if (src == 1) { snprintf(settings.p1_water_host, sizeof settings.p1_water_host, "%s", host); settings.enable_p1_water = 1; }
    if (src == 2) snprintf(settings.toonwater_host, sizeof settings.toonwater_host, "%s", host);
    settings_save();
    homewizard_ensure_started();
    g_wchanged = (long)time(NULL);
    water_rebuild_later();
}
static void water_apply_ip(const char * ip, int src) { water_use(src, ip); }
static void water_ask_ip2(int src, int edit);
static void water_ask_ip(int src) { water_ask_ip2(src, 0); }
static void on_wedit(lv_event_t * e) { (void)e; water_ask_ip2(water_choice(), 1); }
static void water_ask_ip2(int src, int edit) {
    const char * go = edit ? tr("Toepassen", "Apply") : tr("Gebruiken", "Use");
    if (src == 1) ip_popup(tr("Water van HomeWizard", "Water from HomeWizard"),
                           tr("Vul het IP-adres van de HomeWizard-watermeter in.", "Enter the IP address of the HomeWizard water meter."),
                           settings.p1_water_host, "192.168.1.41", go, 1, water_apply_ip, 1);
    else ip_popup(tr("Water van ToonWater", "Water from ToonWater"),
                  tr("Vul de hostnaam of het IP-adres van de ToonWater-sensor in.", "Enter the host name or IP address of the ToonWater sensor."),
                  settings.toonwater_host, "192.168.1.50", go, 0, water_apply_ip, 2);
}
static void on_wsrc_pick(lv_event_t * e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    pick_close();
    if (i == 0) water_use(0, NULL); else water_ask_ip(i);
}
static void on_wsrc(lv_event_t * e) {
    (void)e;
    int c = water_choice();
    pick_row_t r[3] = {
        { tr("Automatisch", "Automatic"), c == 0 && !water_found() ? tr("Nu geen watermeter gevonden", "No water meter found now")
                                                                 : tr("De Toon zoekt zelf een watermeter", "The Toon looks for a water meter itself"), c == 0 },
        { "HomeWizard", tr("HomeWizard-watermeter, met IP-adres", "HomeWizard water meter, with an IP address"), c == 1 },
        { "ToonWater", tr("ToonWater-sensor, met IP-adres", "ToonWater sensor, with an IP address"), c == 2 },
    };
    pick_popup(tr("Waar komt water vandaan?", "Where does water come from?"), r, 3, on_wsrc_pick);
}
/* ---- Meterstand corrigeren: the typed reading becomes the correction ---- */
static lv_obj_t * g_fix_bd = NULL, * g_fix_ta = NULL;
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
static void fix_close(void) {
    lv_obj_t * bd = g_fix_bd;
    g_fix_bd = g_fix_ta = NULL;
    if (bd && lv_obj_is_valid(bd)) { lv_obj_add_flag(bd, LV_OBJ_FLAG_HIDDEN); lv_obj_del_async(bd); }
}
static void on_fix_gone(lv_event_t * e) { (void)e; g_fix_bd = g_fix_ta = NULL; }
static void on_fix_keep(lv_event_t * e) { (void)e; fix_close(); }
static void on_fix_off(lv_event_t * e) { (void)e; settings.water_offset_m3 = 0; settings_save(); fix_close(); }
static void on_fix_save(lv_event_t * e) { (void)e; if (g_fix_ta) water_reading_apply(lv_textarea_get_text(g_fix_ta)); fix_close(); }
static void on_wfix(lv_event_t * e) {
    (void)e;
    if (!g_win || water_raw_m3() <= 0) return;
    char cur[32], keep[64], raw[32], sub[80];
    fmt_num(cur, sizeof cur, water_meter_m3(), 3);
    fmt_num(raw, sizeof raw, water_raw_m3(), 3);
    snprintf(keep, sizeof keep, tr("Behoud %s", "Keep %s"), cur);
    snprintf(sub, sizeof sub, tr("Sensor meet nu %s", "The sensor measures %s now"), raw);
    lv_obj_t * bd = lv_obj_create(g_win);
    lv_obj_remove_style_all(bd);
    lv_obj_set_size(bd, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(bd, 0, 0);
    lv_obj_set_style_bg_color(bd, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(bd, LV_OPA_70, 0);
    lv_obj_clear_flag(bd, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(bd, LV_OBJ_FLAG_CLICKABLE);
    ui_page_raise_header(g_win);
    lv_obj_add_event_cb(bd, on_fix_gone, LV_EVENT_DELETE, NULL);
    const int W = 720, H = 256;
    lv_obj_t * card = lv_obj_create(bd);
    lv_obj_set_size(card, SX(W), SY(H));
    lv_obj_align(card, LV_ALIGN_TOP_MID, 0, SY(68));
    lv_obj_set_style_bg_color(card, lv_color_hex(THEME_ROW_BG), 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_set_style_pad_all(card, SX(16), 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
    label(card, 0, 0, W - 32, tr("Meterstand corrigeren", "Correct the meter reading"), THEME_TEXT_HI, 22);
    label(card, 0, 38, W - 32, tr("Typ wat de watermeter in huis nu toont.", "Type what the water meter in the house shows now."), THEME_TEXT_HI, 16);
    label(card, 0, 70, 380, tr("Meterstand (m\xc2\xb3)", "Meter reading (m\xc2\xb3)"), THEME_TEXT_DIM, 14);
    lv_obj_t * ta = lv_textarea_create(card);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_accepted_chars(ta, "0123456789.,");
    ta_make_numeric(ta);
    lv_textarea_set_text(ta, cur);
    lv_obj_set_size(ta, SX(380), SY(UI_FORM_FIELD_H));
    lv_obj_align(ta, LV_ALIGN_TOP_LEFT, 0, SY(94));
    label(card, 400, 106, W - 32 - 400, sub, THEME_TEXT_DIM, 14);
    int on = settings.water_offset_m3 != 0, n = on ? 3 : 2;
    int bw = (W - 32 - 12 * (n - 1)) / n;
    lv_obj_t * b = ui_form_button(card, keep, bw, UI_FORM_BTN_SEC, on_fix_keep, NULL);
    lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    if (on) {
        b = ui_form_button(card, tr("Correctie uit", "Correction off"), bw, UI_BAD_BG, on_fix_off, NULL);
        lv_obj_align(b, LV_ALIGN_BOTTOM_MID, 0, 0);
    }
    b = ui_form_button(card, tr("Bewaar nieuwe stand", "Save new reading"), bw, UI_FORM_BTN_DO, on_fix_save, NULL);
    lv_obj_align(b, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    g_fix_bd = bd; g_fix_ta = ta;
    if (ui_form_kb_hook) ui_form_kb_hook(card);
}
/* ---- the card ---- */
#define W_CARD_H  232
static void water_rebuild(void) {
    if (!g_wbody) return;
    lv_obj_clean(g_wbody);
    memset(g_wcell, 0, sizeof g_wcell);
    g_wstate = g_wfix = NULL;
    for (int i = 0; i < 3; i++) g_wsum[i] = NULL;
    for (int i = 0; i < 2; i++) g_wbtn[i] = g_wchosen[i] = NULL;
    g_wsig = water_sig();
    int c = water_pick(), src = water_source(), client = settings.client_mode;
    int y = 70;
    if (c == 0 && !water_found()) {
        /* nothing found: what Automatisch looks for, then the add row as in Stroom en gas (29 Dec 2026) */
        lv_obj_t * card = box(g_wbody, 4, y, g_W, 84, THEME_ROW_BG);
        label(card, PAD, 12, g_W - 2 * PAD, tr("Automatisch: geen watermeter gevonden", "Automatic: no water meter found"), THEME_TEXT_HI, 20);
        label(card, PAD, 46, g_W - 2 * PAD, tr("De Toon zoekt een watermeter op de Toon-meteradapter en die van Eneco.",
                                               "The Toon looks for a water meter on the Toon meter adapter and the Eneco one."), THEME_TEXT_DIM, 14);
        y += 84 + CARD_GAP;
        lv_obj_t * r = box(g_wbody, 4, y, g_W, ROW_H, THEME_BG);
        static lv_point_t pts[2][2];
        lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, 0);
        hline_dashed(r, 0, g_W, pts[0]);
        hline_dashed(r, ROW_H - 2, g_W, pts[1]);
        label(r, PAD, 14, g_W - 2 * PAD - 300 - 12, tr("Een watermeter die je hebt", "A water meter you have"), THEME_TEXT_DIM, 16);
        label(r, PAD, 42, g_W - 2 * PAD - 300 - 12, tr("HomeWizard-watermeter, ToonWater-sensor", "HomeWizard water meter, ToonWater sensor"), THEME_TEXT_DIM, 14);
        btn(r, PAD, (ROW_H - UI_FORM_BTN_H) / 2, 300, tr("Watermeter toevoegen...", "Add a water meter..."), UI_FORM_BTN_DO, on_wsrc, NULL);
        return;
    }
    lv_obj_t * card = box(g_wbody, 4, y, g_W, client ? 160 : W_CARD_H, THEME_ROW_BG);
    const char * name = client ? tr("Water van de master-Toon", "Water from the master Toon")
                      : c == 1 ? tr("HomeWizard-watermeter", "HomeWizard water meter")
                      : c == 2 ? tr("ToonWater-sensor", "ToonWater sensor")
                      : src == WATER_SRC_ENECO ? tr("Watermeter van Eneco", "Eneco water meter") : tr("Toon-meteradapter", "Toon meter adapter");
    const char * sub = c == 1 ? settings.p1_water_host : c == 2 ? settings.toonwater_host : client ? settings.master_host : tr("Automatisch gevonden", "Found automatically");
    int bw = 240;
    lv_obj_t * nm = label(card, PAD, 12, 0, name, THEME_TEXT_HI, 20);
    lv_obj_update_layout(nm);
    int nw = (int)lv_obj_get_width(nm) * DESIGN_HOR / DISP_HOR;
    char sb[80]; snprintf(sb, sizeof sb, "%s  -", sub);
    lv_obj_t * sl = label(card, PAD + nw + 12, 17, 0, sb, THEME_TEXT_DIM, 14);
    lv_obj_update_layout(sl);
    int sw = (int)lv_obj_get_width(sl) * DESIGN_HOR / DISP_HOR;
    int sx = PAD + nw + 12 + sw + 8;
    int pen = c == 1 || c == 2 ? UI_FORM_BTN_H + 12 : 0;   /* the pencil: the address of the meter in use (STYLEGUIDE 9.2 rule 7) */
    g_wstate = label(card, sx, 17, g_W - sx - PAD - bw - 12 - pen, "", THEME_TEXT_DIM, 14);
    if (!client) btn(card, PAD, 10, bw, tr("Andere bron...", "Another source..."), UI_FORM_BTN_SEC, on_wsrc, NULL);
    if (pen) btn(card, PAD + bw + 12, 10, UI_FORM_BTN_H, LV_SYMBOL_EDIT, UI_FORM_BTN_SEC, on_wedit, NULL);
    label(card, PAD, 50, g_W - 2 * PAD - bw - 12 - pen, client ? tr("De watermeter stel je in op de master-Toon.", "Set up the water meter on the master Toon.")
                                                                        : tr("Water komt van deze meter.", "Water comes from this meter."), THEME_TEXT_HI, 16);
    /* the two values, each with its button "Toon op tegel"; the one on the tile has the blue frame and "Op de tegel"
     * (ui_form_chosen, nothing to press) in the place of the button (29 Dec 2026, zw_round146 option C) */
    int cw = (g_W - 2 * PAD - 10) / 2;
    static const char * cn[2][2] = { { "Meterstand", "Meter reading" }, { "Verbruik vandaag", "Use today" } };
    for (int i = 0; i < 2; i++) {
        int cx = PAD + i * (cw + 10);
        cell_make(&g_wcell[i], card, cx, 80, cw, 66, settings.language == LANG_EN ? cn[i][1] : cn[i][0], NULL, on_wcell, (void *)(intptr_t)i);
        lv_obj_set_style_text_font(g_wcell[i].val, SF(18), 0);
        lv_obj_set_width(g_wcell[i].name, SX(cw - 20 - 200 - 8));
        lv_obj_set_width(g_wcell[i].val, SX(cw - 20 - 200 - 8));
        g_wbtn[i] = ui_form_button(g_wcell[i].box, tr("Toon op tegel", "Show on tile"), 200, UI_FORM_BTN_SEC, on_wcell, (void *)(intptr_t)i);
        lv_obj_align(g_wbtn[i], LV_ALIGN_RIGHT_MID, -SX(7), 0);
        g_wchosen[i] = ui_form_chosen(g_wcell[i].box, tr("Op de tegel", "On the tile"), 200);
        lv_obj_align(g_wchosen[i], LV_ALIGN_RIGHT_MID, -SX(7), 0);
    }
    if (client) { water_tick(NULL); return; }
    /* the sum in small columns under the cells: the word above, the number under it (29 Dec 2026, zw_round144 option 2) */
    int sy = 80 + 66 + 10;
    static const char * nl[3] = { "Sensor", "Correctie", "Tegel" };
    static const char * en[3] = { "Sensor", "Correction", "Tile" };
    int x = PAD + 10;
    char s[32];
    fmt_m3(s, sizeof s, 99999.999);                  /* the widest value: room for the columns */
    for (int i = 0; i < 3; i++) {
        const char * w = settings.language == LANG_EN ? en[i] : nl[i];
        label(card, x, sy + 2, 0, w, THEME_TEXT_DIM, 14);
        int vw = text_w(i == 0 ? "99.999,999" : i == 1 ? "+0,000" : s, 18);
        g_wsum[i] = label(card, x, sy + 24, vw + 4, "", THEME_TEXT_HI, 18);
        int cwid = (vw > text_w(w, 14) ? vw : text_w(w, 14)) + 18;
        x += cwid;
        if (i < 2) { label(card, x, sy + 24, 0, i == 0 ? "+" : "=", THEME_TEXT_DIM, 18); x += 26; }
    }
    g_wfix = btn(card, PAD, sy + 4, bw, tr("Corrigeren...", "Correct..."), UI_FORM_BTN_SEC, on_wfix, NULL);
    water_tick(NULL);                                /* the values at once, not a second later */
}
static void water_tick(lv_timer_t * t) {
    (void)t;
    if (!g_wbody) return;
#ifdef SIM
    extern void settings_zonwater_sim_feed(void);
    settings_zonwater_sim_feed();
#endif
    if (water_sig() != g_wsig) { water_rebuild(); return; }
    if (!g_wstate) return;
    int c = water_pick();
    long now = (long)time(NULL);
    const char * host = c == 1 ? settings.p1_water_host : settings.toonwater_host;
    char b[120];
    if (settings.client_mode && !water_available()) { set_text(g_wstate, tr("Nog geen waarde", "No value yet")); set_col(g_wstate, THEME_TEXT_DIM); }
    else if (c == 0) { set_text(g_wstate, tr("Verbonden", "Connected")); set_col(g_wstate, UI_OK); }
    else if (!host[0]) { set_text(g_wstate, c == 2 ? tr("Vul het adres in", "Enter the address") : tr("Vul het IP-adres in", "Enter the IP address")); set_col(g_wstate, THEME_TEXT_DIM); }
    else if (hw_state.connected_water) { set_text(g_wstate, tr("Verbonden", "Connected")); set_col(g_wstate, UI_OK); }
    else if (now - g_wchanged < 12) { set_text(g_wstate, tr("Controleren...", "Checking...")); set_col(g_wstate, THEME_TEXT_DIM); }
    else { set_text(g_wstate, tr("Geen antwoord", "No answer")); set_col(g_wstate, UI_BAD); }
    double m3 = water_meter_m3(), raw = water_raw_m3();
    float today = energy_water_today_m3();
    fmt_m3(b, sizeof b, m3); set_text(g_wcell[0].val, b);
    if (today < 0) snprintf(b, sizeof b, "--"); else snprintf(b, sizeof b, "%.0f L", (double)today * 1000.0);
    set_text(g_wcell[1].val, b);
    for (int i = 0; i < 2; i++) {
        int on = settings.water_tile_mode == i;
        cell_style(&g_wcell[i], on, 0);
        if (g_wbtn[i]) { if (on) lv_obj_add_flag(g_wbtn[i], LV_OBJ_FLAG_HIDDEN); else lv_obj_clear_flag(g_wbtn[i], LV_OBJ_FLAG_HIDDEN); }
        if (g_wchosen[i]) { if (on) lv_obj_clear_flag(g_wchosen[i], LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(g_wchosen[i], LV_OBJ_FLAG_HIDDEN); }
    }
    char r[32], o[32], s[32], on[32];
    if (raw > 0) fmt_num(r, sizeof r, raw, 3); else snprintf(r, sizeof r, "--");
    double off = settings.water_offset_m3;
    fmt_num(on, sizeof on, off < 0 ? -off : off, 3);
    if (off != 0) snprintf(o, sizeof o, "%c%s", off < 0 ? '-' : '+', on); else snprintf(o, sizeof o, "%s", on);
    fmt_m3(s, sizeof s, raw > 0 ? m3 : -1);
    set_text(g_wsum[0], r); set_text(g_wsum[1], o); set_text(g_wsum[2], s);
    set_col(g_wsum[1], off != 0 ? UI_AMBER : THEME_TEXT_HI);
    if (g_wfix && ui_form_is_off(g_wfix) == (raw > 0)) ui_form_enable(g_wfix, raw > 0);
}
static void water_gone(lv_event_t * e) {
    (void)e;
    if (g_wtmr) { lv_timer_del(g_wtmr); g_wtmr = NULL; }
    g_wbody = NULL; g_win = NULL; g_pick = NULL;
    g_wstate = g_wfix = NULL;
    for (int i = 0; i < 3; i++) g_wsum[i] = NULL;
    for (int i = 0; i < 2; i++) g_wbtn[i] = g_wchosen[i] = NULL;
    memset(g_wcell, 0, sizeof g_wcell);
}
void open_water_modal(lv_event_t * e) {
    (void)e;
#ifdef SIM
    extern void settings_zonwater_sim_setup(void);
    settings_zonwater_sim_setup();
#endif
    g_modal_wide = 1;
    g_wbody = modal_open("Water", 480);
    g_win = cur_modal;
    g_W = modal_form_w();
    lv_obj_add_event_cb(g_wbody, water_gone, LV_EVENT_DELETE, NULL);
    water_rebuild();
    water_tick(NULL);
    g_wtmr = lv_timer_create(water_tick, 1000, NULL);
#ifdef SIM
    extern void settings_zonwater_sim_dialog(const char * what);
    if (getenv("SIM_ZW_DLG")) settings_zonwater_sim_dialog(getenv("SIM_ZW_DLG"));
#endif
}
const char * settings_water_caption(void) { return tr("watermeter", "water meter"); }

/* ======================================================================================================== */
/* ==================== Zon ==================== */
enum { Z_KWH1, Z_KWH2, Z_HA, Z_APP1, Z_APP2, Z_ADAPTER, Z_N };
static lv_obj_t * g_zbody = NULL;
static lv_timer_t * g_ztmr = NULL;
static int g_zorder[Z_N], g_zn;
static cell_t g_zcell[Z_N];
static lv_obj_t * g_zstate[Z_N], * g_ztm[Z_N], * g_zsum = NULL, * g_ztotal = NULL, * g_znote = NULL;
static void zon_tick(lv_timer_t * t);
static long g_zchanged[2];
static unsigned g_zsig = 0;

static int z_bit(int z) {
    switch (z) {
        case Z_KWH1: return SOLAR_SRC_KWH1; case Z_KWH2: return SOLAR_SRC_KWH2; case Z_HA: return SOLAR_SRC_HA;
        case Z_APP1: return SOLAR_SRC_APP1; case Z_APP2: return SOLAR_SRC_APP2; default: return SOLAR_SRC_ADAPTER;
    }
}
static int adapter_solar_set(void) { return ma_has_usage("solar") || meter_state.ds_solar; }
static int z_present(int z) {
    switch (z) {
        case Z_KWH1: return settings.hw_kwh_host[0] != 0;
        case Z_KWH2: return settings.hw_kwh2_host[0] != 0;
        case Z_HA:   return settings.ha_solar_entity[0] != 0 || settings.ha_solar_total_entity[0] != 0;
        case Z_APP1: return solar_app_slot_active(1);
        case Z_APP2: return solar_app_slot_active(2);
        default: {                                   /* only when Ingangen... can open its inputs, or it gives solar already */
            ma_info_t in; ma_get_info(&in);
            return in.n > 0 || meteradapter_have_solar();
        }
    }
}
/* the source can count: it is there and has a value to give (the adapter: its solar input is set up) */
static int z_can_count(int z) { return z_present(z) && (z != Z_ADAPTER || adapter_solar_set()); }
static const char * z_name(int z) {
    static char b[2][48];
    switch (z) {
        case Z_KWH1: return tr("kWh-meter 1", "kWh meter 1");
        case Z_KWH2: return tr("kWh-meter 2", "kWh meter 2");
        case Z_HA:   return "Home Assistant";
        case Z_APP1: case Z_APP2: {
            solar_app_state_t a; solar_app_get(z == Z_APP1 ? 1 : 2, &a);
            snprintf(b[z - Z_APP1], sizeof b[0], tr("Omvormer-app %s", "Inverter app %s"), a.brand);
            return b[z - Z_APP1];
        }
        default:     return tr("Toon-meteradapter", "Toon meter adapter");
    }
}
static const char * z_sub(int z) {
    switch (z) {
        case Z_KWH1: return settings.hw_kwh_host;
        case Z_KWH2: return settings.hw_kwh2_host;
        case Z_HA: {
            const char * e = settings.ha_solar_entity[0] ? settings.ha_solar_entity : settings.ha_solar_total_entity;
            return strncmp(e, "sensor.", 7) ? e : e + 7;
        }
        case Z_APP1: case Z_APP2: return tr("via de Winkel", "through the Store");
        default: return tr("Zon-ingang", "Solar input");
    }
}
/* the power of one source now; < 0 = no value */
static float z_power(int z) {
    switch (z) {
        case Z_KWH1: return hw_state.connected_kwh && hw_state.kwh1_total_wh >= 0 ? hw_state.kwh1_power_w : -1;
        case Z_KWH2: return hw_state.connected_kwh && hw_state.kwh2_total_wh >= 0 ? hw_state.kwh2_power_w : -1;
        case Z_HA:   return settings.enable_ha && ha_state.have_solar ? (ha_state.solar_w > 0 ? ha_state.solar_w : 0) : -1;
        case Z_APP1: return solar_app_slot_power_w(1);
        case Z_APP2: return solar_app_slot_power_w(2);
        default:     return meteradapter_have_solar() ? (meter_state.solar_w > 0 ? meter_state.solar_w : 0) : -1;
    }
}
static void z_state(int z, char * b, size_t n, uint32_t * col) {
    long now = (long)time(NULL);
    *col = UI_OK;
    if (z == Z_ADAPTER && !adapter_solar_set()) { snprintf(b, n, "%s", tr("Zon-ingang niet ingesteld", "Solar input not set up")); *col = THEME_TEXT_DIM; return; }
    if (z == Z_ADAPTER) {
        snprintf(b, n, "%s", meteradapter_have_solar() ? tr("Zon-ingang, verbonden", "Solar input, connected") : tr("Zon-ingang, geen waarde", "Solar input, no value"));
        *col = meteradapter_have_solar() ? UI_OK : THEME_TEXT_DIM; return;
    }
    if (z == Z_HA && !settings.enable_ha) { snprintf(b, n, "%s", tr("staat uit", "is off")); *col = UI_AMBER; return; }
    if ((z == Z_KWH1 || z == Z_KWH2) && settings.client_mode) {   /* homewizard.c does not run there */
        snprintf(b, n, "%s", tr("niet gelezen", "not read")); *col = UI_AMBER; return;
    }
    if ((z == Z_KWH1 || z == Z_KWH2) && (now - g_zchanged[z] < 12 || !hw_state.polled_kwh) && z_power(z) < 0) {
        snprintf(b, n, "%s", tr("Controleren...", "Checking...")); *col = THEME_TEXT_DIM; return;
    }
    if (z_power(z) < 0) {
        snprintf(b, n, "%s", z == Z_HA ? tr("Nog geen waarde", "No value yet") : tr("Geen antwoord", "No answer"));
        *col = z == Z_HA ? THEME_TEXT_DIM : UI_BAD; return;
    }
    snprintf(b, n, "%s", tr("Verbonden", "Connected"));
}
static void zon_rebuild(void);
static void zon_rebuild_async(void * u) { (void)u; if (g_zbody) zon_rebuild(); }
static void zon_rebuild_later(void) { lv_async_call(zon_rebuild_async, NULL); }
static unsigned zon_sig(void) {
    unsigned s = (unsigned)settings.enable_ha << 12;     /* not solar_off: a switch only changes the values (no rebuild) */
    for (int z = 0; z < Z_N; z++) s |= (unsigned)z_present(z) << z | (unsigned)z_can_count(z) << (z + 6);
    return s;
}
static void on_zswitch(lv_event_t * e) {
    int z = (int)(intptr_t)lv_event_get_user_data(e);
    int on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    int bit = 1 << z_bit(z);
    if (on) settings.solar_off &= ~bit; else settings.solar_off |= bit;
    settings_save();
    fprintf(stderr, "[zon] %s %s\n", z_name(z), on ? "counts" : "does not count");
    set_col(g_ztm[z], on ? THEME_TEXT_HI : THEME_TEXT_DIM);
    zon_tick(NULL);                                  /* the cell and the sum follow at once; nothing is built again */
}
/* ---- kWh meters ---- */
static void kwh_apply(const char * ip, int slot) {
    char * dst = slot ? settings.hw_kwh2_host : settings.hw_kwh_host;
    snprintf(dst, sizeof settings.hw_kwh_host, "%s", ip);
    settings_save();
    homewizard_ensure_started();
    g_zchanged[slot] = (long)time(NULL);
    zon_rebuild_later();
}
static void kwh_ask(int slot, int edit) {
    char title[48];
    if (edit) snprintf(title, sizeof title, tr("kWh-meter %d aanpassen", "Change kWh meter %d"), slot + 1);
    else snprintf(title, sizeof title, "%s", tr("kWh-meter toevoegen", "Add a kWh meter"));
    ip_popup(title, tr("Zet 'Lokale API' aan in de HomeWizard Energy-app.", "Switch on 'Local API' in the HomeWizard Energy app."),
             edit ? (slot ? settings.hw_kwh2_host : settings.hw_kwh_host) : "", "192.168.1.60",
             edit ? tr("Toepassen", "Apply") : tr("Toevoegen", "Add"), 1, kwh_apply, slot);
}
static void on_zedit(lv_event_t * e) { kwh_ask((int)(intptr_t)lv_event_get_user_data(e), 1); }
static int g_zdel;
static void zon_remove(int z) {
    if (z == Z_KWH1) settings.hw_kwh_host[0] = 0;
    if (z == Z_KWH2) settings.hw_kwh2_host[0] = 0;
    /* only the two solar entities are emptied, the rest of Home Assistant stays; the poller reads an empty entity
     * as "no value" at its next round (poll_ha_number) */
    if (z == Z_HA) settings.ha_solar_entity[0] = settings.ha_solar_total_entity[0] = 0;
    settings.solar_off &= ~(1 << z_bit(z));          /* a source added there later counts again */
    settings_save();
    zon_rebuild_later();
}
static void on_zdel_yes(lv_event_t * e) { (void)e; zon_remove(g_zdel); }
static void on_zdel(lv_event_t * e) {
    int z = g_zdel = (int)(intptr_t)lv_event_get_user_data(e);
    if (!g_win) return;
    char t[64], keep[64];
    if (z == Z_HA) {
        ui_form_dialog(g_win, tr("Home Assistant-sensor verwijderen?", "Remove the Home Assistant sensor?"),
                       tr("De Zon-tegel gebruikt deze sensor dan niet meer. De rest van Home Assistant blijft zoals het is.",
                          "The Solar tile then stops using this sensor. The rest of Home Assistant stays as it is."),
                       tr("Behoud sensor", "Keep the sensor"), tr("Verwijderen", "Remove"), UI_BAD_BG, on_zdel_yes, NULL);
        return;
    }
    snprintf(t, sizeof t, tr("kWh-meter %d verwijderen?", "Remove kWh meter %d?"), z + 1);
    snprintf(keep, sizeof keep, tr("Behoud kWh-meter %d", "Keep kWh meter %d"), z + 1);
    ui_form_dialog(g_win, t, tr("De Toon leest deze kWh-meter dan niet meer. De meter zelf blijft werken.",
                                "The Toon then stops reading this kWh meter. The meter itself keeps working."),
                   keep, tr("Verwijderen", "Remove"), UI_BAD_BG, on_zdel_yes, NULL);
}
static void ha_setup(void) {
    if (!settings.enable_ha) { settings.enable_ha = 1; settings_save(); ha_start(); }
    open_ha_entities_tab(2);                         /* the Energie tab of the Home Assistant window: Zonnepanelen (W) */
}
static void on_zha(lv_event_t * e) { (void)e; ha_setup(); }
/* ---- the adapter's inputs (screen_meteradapters.c, "Ingangen instellen") ---- */
static lv_obj_t * g_hidden = NULL;
static void inputs_done(void) {
    if (g_hidden && lv_obj_is_valid(g_hidden)) lv_obj_clear_flag(g_hidden, LV_OBJ_FLAG_HIDDEN);
    g_hidden = NULL;
    if (g_zbody) zon_rebuild_later();
}
static void on_zinputs(lv_event_t * e) {
    (void)e;
    ma_info_t in; ma_get_info(&in);
    if (!in.n) return;
    int k = 0;
    for (int i = 0; i < in.n && !k; i++)
        for (int u = 0; u < in.dev[i].n_usage; u++) if (!strcmp(in.dev[i].usage[u].type, "solar")) { k = i; break; }
    g_hidden = cur_modal;                         /* the window is on the top layer: a pushed screen would be under it */
    if (g_hidden) lv_obj_add_flag(g_hidden, LV_OBJ_FLAG_HIDDEN);
    screen_meteradapters_flow(MA_FLOW_METERS, in.dev[k].uuid, inputs_done);
}
/* ---- Bron toevoegen ---- */
static int kwh_free(void) { return !settings.hw_kwh_host[0] ? 0 : !settings.hw_kwh2_host[0] ? 1 : -1; }
static void on_zadd_pick(lv_event_t * e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    pick_close();
    if (i == 0 && kwh_free() >= 0) kwh_ask(kwh_free(), 0);
    if (i == 1) ha_setup();
}
static void on_zadd(lv_event_t * e) {
    (void)e;
    int n = (settings.hw_kwh_host[0] != 0) + (settings.hw_kwh2_host[0] != 0);
    char h[96];
    snprintf(h, sizeof h, tr("Bij de omvormer (%d van 2 in gebruik)", "At the inverter (%d of 2 in use)"), n);
    pick_row_t r[2] = {
        { tr("HomeWizard kWh-meter", "HomeWizard kWh meter"), h, n >= 2 ? 2 : 0 },
        { tr("Home Assistant-sensor", "Home Assistant sensor"), tr("Een sensor met de opbrengst in W", "A sensor with the production in W"), z_present(Z_HA) ? 1 : 0 },
    };
    pick_popup(tr("Zonbron toevoegen", "Add a solar source"), r, 2, on_zadd_pick);
}
/* ---- building ---- */
#define Z_CELL_W 180
#define Z_SW_W   76
#define Z_TOTAL_W 170
static void zon_card(int z, int y, int h) {
    lv_obj_t * card = box(g_zbody, 4, y, g_W, h, THEME_ROW_BG);
    /* from the right: bin, pencil / Instellen... (190), the switch with "Telt mee", the cell "Zon nu" */
    int r2 = PAD + UI_FORM_BTN_H + 12;               /* right edge of the second button */
    int sw_r = r2 + 170 + 16;                        /* right edge of the switch */
    int lab_r = sw_r + Z_SW_W + 10;
    const char * tm = tr("Telt mee", "Counts");
    int cell_r = lab_r + text_w(tm, 14) + 12;
    int cell_x = g_W - cell_r - Z_CELL_W;
    int by = (h - UI_FORM_BTN_H) / 2;
    if (z == Z_KWH1 || z == Z_KWH2) {
        btn(card, PAD, by, UI_FORM_BTN_H, LV_SYMBOL_TRASH, UI_BAD_BG, on_zdel, (void *)(intptr_t)z);
        btn(card, r2, by, UI_FORM_BTN_H, LV_SYMBOL_EDIT, UI_FORM_BTN_SEC, on_zedit, (void *)(intptr_t)z);
    } else if (z == Z_HA) {
        btn(card, PAD, by, UI_FORM_BTN_H, LV_SYMBOL_TRASH, UI_BAD_BG, on_zdel, (void *)(intptr_t)z);
        btn(card, r2, by, 170, tr("Instellen...", "Set up..."), UI_FORM_BTN_SEC, on_zha, NULL);
    } else if (z == Z_ADAPTER) {
        btn(card, PAD, by, 170 + UI_FORM_BTN_H + 12, tr("Ingangen...", "Inputs..."), UI_FORM_BTN_SEC, on_zinputs, NULL);
    }
    /* line 1: the name; line 2: the address and the state after it, in its own colour (the adapter: its solar input) */
    int avail = cell_x - 12 - PAD;
    label(card, PAD, h / 2 - 30, avail, z_name(z), THEME_TEXT_HI, 20);
    if (z == Z_ADAPTER) g_zstate[z] = label(card, PAD, h / 2 + 4, avail, "", THEME_TEXT_DIM, 14);
    else {
        char sb[96]; snprintf(sb, sizeof sb, "%s  -", z_sub(z));
        int sw = text_w(sb, 14);
        if (sw > avail / 2) sw = avail / 2;           /* a long entity name gives way to the state */
        label(card, PAD, h / 2 + 4, sw, sb, THEME_TEXT_DIM, 14);
        g_zstate[z] = label(card, PAD + sw + 8, h / 2 + 4, avail - sw - 8, "", THEME_TEXT_DIM, 14);
    }
    int ch = h - 26;                                 /* 13 above and under: room under the lowest control (formstest) */
    cell_make(&g_zcell[z], card, cell_x, (h - ch) / 2, Z_CELL_W, ch, tr("Zon nu", "Solar now"), NULL, NULL, NULL);
    if (z_can_count(z)) {
        lv_obj_t * s = lv_switch_create(card);
        lv_obj_set_size(s, SX(Z_SW_W), SY(40));
        if (solar_counts(z_bit(z))) lv_obj_add_state(s, LV_STATE_CHECKED);
        lv_obj_align(s, LV_ALIGN_RIGHT_MID, -SX(sw_r), 0);
        lv_obj_add_event_cb(s, on_zswitch, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)z);
        lv_obj_t * l = g_ztm[z] = label(card, 0, 0, 0, tm, solar_counts(z_bit(z)) ? THEME_TEXT_HI : THEME_TEXT_DIM, 14);
        lv_obj_align(l, LV_ALIGN_RIGHT_MID, -SX(lab_r), 0);
    }
}
static void zon_rebuild(void) {
    if (!g_zbody) return;
    lv_obj_clean(g_zbody);
    memset(g_zcell, 0, sizeof g_zcell);
    for (int z = 0; z < Z_N; z++) g_zstate[z] = g_ztm[z] = NULL;
    g_zsum = g_ztotal = g_znote = NULL;
    g_zsig = zon_sig();
    g_zn = 0;
    for (int z = 0; z < Z_N; z++) if (z_present(z)) g_zorder[g_zn++] = z;
    int h = g_zn > 4 ? 70 : 82;                      /* five sources (an inverter app): smaller cards, still no scrolling */
    int y = 70;
    for (int i = 0; i < g_zn; i++) { zon_card(g_zorder[i], y, h); y += h + CARD_GAP; }
    int can_kwh = kwh_free() >= 0, can_ha = !z_present(Z_HA);
    if (can_kwh || can_ha) {                          /* the add row (dashed lines) */
        char sub[96];
        snprintf(sub, sizeof sub, "%s%s%s", can_kwh ? tr("HomeWizard kWh-meter", "HomeWizard kWh meter") : "",
                 can_kwh && can_ha ? ", " : "", can_ha ? "Home Assistant" : "");
        lv_obj_t * r = box(g_zbody, 4, y, g_W, ROW_H, THEME_BG);
        static lv_point_t pts[2][2];
        lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, 0);
        hline_dashed(r, 0, g_W, pts[0]);
        hline_dashed(r, ROW_H - 2, g_W, pts[1]);
        label(r, PAD, 14, g_W - 2 * PAD - 260 - 12, g_zn ? tr("Nog een bron voor je zonnepanelen", "Another source for your solar panels")
                                                         : tr("Een bron voor je zonnepanelen", "A source for your solar panels"), THEME_TEXT_DIM, 16);
        label(r, PAD, 42, g_W - 2 * PAD - 260 - 12, sub, THEME_TEXT_DIM, 14);
        btn(r, PAD, (ROW_H - UI_FORM_BTN_H) / 2, 260, tr("Bron toevoegen...", "Add a source..."), UI_FORM_BTN_DO, on_zadd, NULL);
        y += ROW_H + CARD_GAP;
    }
    int any = 0;
    for (int z = 0; z < Z_N; z++) any |= z_can_count(z);
    if (!any) {
        label(g_zbody, 4 + PAD, y + 4, g_W - 2 * PAD, tr("Nog geen bron voor de Zon-tegel.", "No source for the Solar tile yet."), THEME_TEXT_DIM, 16);
    } else {                                          /* what the tile adds up */
        lv_obj_t * s = box(g_zbody, 4, y, g_W, 72, THEME_CARD_BG);
        label(s, PAD, 5, 0, tr("ZON OP DE TEGEL", "SOLAR ON THE TILE"), THEME_TEXT_DIM, 14);
        g_zsum = label(s, PAD, 24, g_W - 2 * PAD - Z_TOTAL_W - 12, "", THEME_TEXT_HI, 16);
        /* the total in its own place at the right: four sources filled the line on a Toon 1 and cut it off */
        g_ztotal = label(s, g_W - PAD - Z_TOTAL_W, 20, Z_TOTAL_W, "", THEME_TEXT_HI, 20);
        lv_obj_set_style_text_align(g_ztotal, LV_TEXT_ALIGN_RIGHT, 0);
        g_znote = label(s, PAD, 47, g_W - 2 * PAD, "", THEME_TEXT_DIM, 14);
    }
    modal_attach_kb(g_zbody);
    zon_tick(NULL);                                  /* the values at once, not a second later */
}
static void zon_tick(lv_timer_t * t) {
    (void)t;
    if (!g_zbody) return;
#ifdef SIM
    extern void settings_zonwater_sim_feed(void);
    settings_zonwater_sim_feed();
#endif
    if (zon_sig() != g_zsig) { zon_rebuild(); return; }
    char b[240], v[32];
    size_t o = 0;
    int parts = 0;
    float total = 0;
    b[0] = 0;
    for (int i = 0; i < g_zn; i++) {
        int z = g_zorder[i];
        uint32_t col; char st[64];
        z_state(z, st, sizeof st, &col);
        set_text(g_zstate[z], st); set_col(g_zstate[z], col);
        float w = z_power(z);
        int counts = z_can_count(z) && solar_counts(z_bit(z));
        if (!z_can_count(z)) snprintf(v, sizeof v, "%s", tr("staat uit", "off"));
        else if (w < 0) snprintf(v, sizeof v, "--");
        else fmt_power(v, sizeof v, w);
        set_text(g_zcell[z].val, v);
        set_col(g_zcell[z].val, counts && w >= 0 ? UI_OK : THEME_TEXT_DIM);
        cell_style(&g_zcell[z], counts, !z_can_count(z));
        if (counts) {
            const char * nm = z == Z_HA ? "Home Assistant" : z == Z_ADAPTER ? tr("meteradapter", "meter adapter") : z_name(z);
            if (o < sizeof b) o += (size_t)snprintf(b + o, sizeof b - o, "%s%s", parts++ ? " + " : "", nm);
            if (w > 0) total += w;
        }
    }
    if (g_zsum) {
        if (parts) { char tt[48]; fmt_power(v, sizeof v, total); snprintf(tt, sizeof tt, tr("nu %s", "now %s"), v); set_text(g_ztotal, tt); }
        else set_text(g_ztotal, "");
        if (!parts) snprintf(b, sizeof b, "%s", tr("Geen bron telt mee. De Zon-tegel toont niets.", "No source counts. The Solar tile shows nothing."));
        set_text(g_zsum, b);
        set_col(g_zsum, parts ? THEME_TEXT_HI : UI_AMBER);
        set_text(g_znote, parts > 1 ? tr("Meten twee bronnen dezelfde panelen? Zet er dan een uit.", "Do two sources measure the same panels? Then switch one off.")
                                    : tr("Zet een bron uit als hij niet mee moet tellen.", "Switch a source off when it must not count."));
        set_col(g_znote, parts > 1 ? UI_AMBER : THEME_TEXT_DIM);
    }
}
static void zon_gone(lv_event_t * e) {
    (void)e;
    if (g_ztmr) { lv_timer_del(g_ztmr); g_ztmr = NULL; }
    g_zbody = NULL; g_win = NULL; g_pick = NULL;
    memset(g_zcell, 0, sizeof g_zcell);
    for (int z = 0; z < Z_N; z++) g_zstate[z] = g_ztm[z] = NULL;
    g_zsum = g_ztotal = g_znote = NULL;
}
void open_zon_modal(lv_event_t * e) {
    (void)e;
#ifdef SIM
    extern void settings_zonwater_sim_setup(void);
    settings_zonwater_sim_setup();
#endif
    g_modal_wide = 1;
    g_zbody = modal_open(tr("Zon", "Solar"), 480);
    g_win = cur_modal;
    g_W = modal_form_w();
    lv_obj_add_event_cb(g_zbody, zon_gone, LV_EVENT_DELETE, NULL);
    zon_rebuild();
    zon_tick(NULL);
    g_ztmr = lv_timer_create(zon_tick, 1000, NULL);
#ifdef SIM
    extern void settings_zonwater_sim_dialog(const char * what);
    if (getenv("SIM_ZW_DLG")) settings_zonwater_sim_dialog(getenv("SIM_ZW_DLG"));
#endif
}
const char * settings_zon_caption(void) { return tr("panelen & meters", "panels & meters"); }

#ifdef SIM
/* ---- the sim: mock meters, for the VNC sim, screenshots and the tests ----
 * The kWh meters and the water meter are mock HomeWizard devices at 192.168.99.x (homewizard.c, sim_mock()): they
 * answer the probe and the polls like real ones. Home Assistant and the meter adapter are fed here every second.
 * SIM_ZW_DATA=1 or a file /tmp/sim_zonwater (VNC sim: also after the start, at the next opening of Zon or Water):
 *                  kWh meters 1 and 2 (192.168.99.60, .61), the Home Assistant sensor, the water meter (192.168.99.41)
 * SIM_ZW_OFF       settings.solar_off at the start (a number)
 * SIM_ZW_WATER     settings.water_src (0, 1, 2)
 * SIM_ZW_CORR      settings.water_offset_m3
 * SIM_ZW_ADAPTER   a Toon meter adapter with its solar input set up ("1", 640 W) or not ("0")
 * SIM_ZW_KWH2DOWN  kWh meter 2 at 192.168.99.70, which does not answer
 * SIM_ZW_DLG       a popup: wsrc, whw, wtw, wfix, zadd, kwhadd, kwhedit, kwhdel, hadel */
static int g_sim = 0;                             /* 1 the mock is on, 2 the tests: fixed values, no polls needed */
static lv_timer_t * g_sim_tmr = NULL;
void settings_zonwater_sim_feed(void) {
    if (!g_sim) return;
    if (settings.enable_ha && settings.ha_solar_entity[0]) { ha_state.have_solar = 1; ha_state.solar_w = 1230; }
    if (getenv("SIM_ZW_ADAPTER") && getenv("SIM_ZW_ADAPTER")[0] == '1') {
        meter_state.connected = 1; meter_state.ds_solar = 1; meter_state.solar_w = 640; meter_state.solar_at = (long)time(NULL);
    }
    if (g_sim != 2) return;
    int down2 = getenv("SIM_ZW_KWH2DOWN") != NULL;
    hw_state.polled_kwh = 1; hw_state.connected_kwh = 1;
    hw_state.kwh1_power_w = 1240; hw_state.kwh1_total_wh = 8123400;
    hw_state.kwh2_power_w = down2 ? 0 : 880; hw_state.kwh2_total_wh = down2 ? -1 : 4022100;
    hw_state.kwh_power_w = hw_state.kwh1_power_w + hw_state.kwh2_power_w;
    hw_state.connected_water = 1; hw_state.water_total_m3 = 142.386f;
}
static void sim_tmr(lv_timer_t * t) { (void)t; settings_zonwater_sim_feed(); }
void settings_zonwater_sim_setup(void) {
    static int done = 0, adapter = 0;             /* once: in the VNC sim a change made in the window stays */
    /* SIM_ZW_DATA without SIM_ZW_ADAPTER: an adapter without a solar input, so Ingangen... can be tried */
    int want = getenv("SIM_ZW_ADAPTER") || getenv("SIM_ZW_DATA") || access("/tmp/sim_zonwater", F_OK) == 0;
    if (want && !adapter) {
        adapter = 1;
        extern void settings_meters_sim_adapter(void);
        settings_meters_sim_adapter();
        if (getenv("SIM_ZW_ADAPTER") && getenv("SIM_ZW_ADAPTER")[0] == '1') {    /* its solar input is set up */
            ma_info_t in; ma_get_info(&in);
            if (in.n && in.dev[0].n_usage < MA_MAX_USAGE) {
                ma_usage_t * u = &in.dev[0].usage[in.dev[0].n_usage++];
                memset(u, 0, sizeof *u);
                snprintf(u->type, sizeof u->type, "solar");
                in.seq++;
                ma_own_set_info(&in);
            }
        }
    }
    if (done || (!getenv("SIM_ZW_DATA") && access("/tmp/sim_zonwater", F_OK) != 0)) return;
    done = 1;
    if (!g_sim) g_sim = 1;
    snprintf(settings.hw_kwh_host, sizeof settings.hw_kwh_host, "192.168.99.60");
    snprintf(settings.hw_kwh2_host, sizeof settings.hw_kwh2_host, "%s", getenv("SIM_ZW_KWH2DOWN") ? "192.168.99.70" : "192.168.99.61");
    settings.enable_ha = 1;
    snprintf(settings.ha_solar_entity, sizeof settings.ha_solar_entity, "sensor.solar_power");
    snprintf(settings.p1_water_host, sizeof settings.p1_water_host, "192.168.99.41");
    settings.enable_p1_water = 1;
    settings.water_src = getenv("SIM_ZW_WATER") ? atoi(getenv("SIM_ZW_WATER")) : 1;
    if (getenv("SIM_ZW_OFF")) settings.solar_off = atoi(getenv("SIM_ZW_OFF"));
    if (getenv("SIM_ZW_CORR")) settings.water_offset_m3 = atof(getenv("SIM_ZW_CORR"));
    homewizard_ensure_started();
    { int k = g_sim; g_sim = 2; settings_zonwater_sim_feed(); g_sim = k; }   /* values at once; the mock polls follow */
    if (!g_sim_tmr) g_sim_tmr = lv_timer_create(sim_tmr, 1000, NULL);
    fprintf(stderr, "[sim] mock solar and water meters on (192.168.99.60, .61, .41)\n");
}
void settings_zonwater_sim_data(int on) { g_sim = on ? 2 : 0; if (on) settings_zonwater_sim_feed(); }
void settings_zonwater_sim_dialog(const char * what) {
    lv_event_t fake; memset(&fake, 0, sizeof fake);
    if (!strcmp(what, "wsrc")) on_wsrc(NULL);
    if (!strcmp(what, "whw")) water_ask_ip(1);
    if (!strcmp(what, "wtw")) water_ask_ip(2);
    if (!strcmp(what, "wfix")) on_wfix(NULL);
    if (!strcmp(what, "zadd")) on_zadd(NULL);
    if (!strcmp(what, "kwhadd")) kwh_ask(1, 0);
    if (!strcmp(what, "kwhedit")) kwh_ask(0, 1);
    if (!strcmp(what, "kwhdel")) { fake.user_data = (void *)(intptr_t)Z_KWH1; on_zdel(&fake); }
    if (!strcmp(what, "hadel")) { fake.user_data = (void *)(intptr_t)Z_HA; on_zdel(&fake); }
    if (!strcmp(what, "inputs")) on_zinputs(NULL);
}
/* the tests: tap a cell / a switch / pick a water source, read what a card shows */
void settings_zonwater_sim_water_cell(int m) { lv_event_t f; memset(&f, 0, sizeof f); f.user_data = (void *)(intptr_t)m; on_wcell(&f); water_tick(NULL); }
int  settings_zonwater_sim_water_used(int m) { return m >= 0 && m < 2 && g_wcell[m].box ? g_wcell[m].state : -1; }
void settings_zonwater_sim_water_src(int src, const char * host) { water_use(src, host); }
void settings_zonwater_sim_ip(const char * ip) { if (g_ip_ta) { lv_textarea_set_text(g_ip_ta, ip); on_ip_go(NULL); } }
int  settings_zonwater_sim_ip_open(void) { return g_ip_bd != NULL; }
void settings_zonwater_sim_fix(const char * v) { on_wfix(NULL); if (g_fix_ta) { lv_textarea_set_text(g_fix_ta, v); on_fix_save(NULL); } }
void settings_zonwater_sim_switch(int src_bit, int on) {
    for (int z = 0; z < Z_N; z++) if (z_bit(z) == src_bit) {
        int bit = 1 << src_bit;
        if (on) settings.solar_off &= ~bit; else settings.solar_off |= bit;
        settings_save();
        if (g_zbody) { zon_rebuild(); zon_tick(NULL); }
        return;
    }
}
int  settings_zonwater_sim_zon_cards(void) { return g_zn; }
int  settings_zonwater_sim_zon_used(int z) { return z >= 0 && z < Z_N && g_zcell[z].box ? g_zcell[z].state : -1; }
const char * settings_zonwater_sim_zon_sum(void) { return g_zsum ? lv_label_get_text(g_zsum) : ""; }
const char * settings_zonwater_sim_zon_total(void) { return g_ztotal ? lv_label_get_text(g_ztotal) : ""; }
void settings_zonwater_sim_remove(int z) { zon_remove(z); if (g_zbody) { zon_rebuild(); zon_tick(NULL); } }
#endif
