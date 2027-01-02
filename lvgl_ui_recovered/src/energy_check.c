/*
 * energy_check.c - does a chart jump after a meter change? See energy_check.h.
 */
#include "energy_check.h"
#include "energy_mix.h"
#include "rrd_repair.h"
#include "settings.h"
#include "notify.h"
#include "ui_form.h"
#include "ui_page.h"
#include "theme.h"
#include "display.h"
#include "i18n.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define NIGHTS_S   (14L * 86400L)     /* the night check runs this long after a change */
#define TOL_KWH    1.0                /* counters that differ less meet (a reading of a few seconds apart) */
#define TOL_M3     0.5

/* ---- the popup ---- */
#define MAX_POPUPS 6
static lv_obj_t * g_popups[MAX_POPUPS];             /* the live backdrops, for energy_popup_close_all() */
static void popup_del(void * bd) { if (lv_obj_is_valid((lv_obj_t *)bd)) lv_obj_del((lv_obj_t *)bd); }
static void on_bd_delete(lv_event_t * e) {
    lv_obj_t * bd = lv_event_get_target(e);
    for (int i = 0; i < MAX_POPUPS; i++) if (g_popups[i] == bd) g_popups[i] = NULL;
}
void energy_popup_close(lv_obj_t * card) {
    if (!card || !lv_obj_is_valid(card)) return;
    lv_obj_t * bd = lv_obj_get_parent(card);
    lv_obj_add_flag(bd, LV_OBJ_FLAG_HIDDEN);       /* gone at once; deleted after the click */
    lv_async_call(popup_del, bd);
}
void energy_popup_close_all(void) {
    for (int i = 0; i < MAX_POPUPS; i++)
        if (g_popups[i]) { lv_obj_t * bd = g_popups[i]; g_popups[i] = NULL; if (lv_obj_is_valid(bd)) lv_obj_del(bd); }
}
static void on_popup_btn(lv_event_t * e) { energy_popup_close(lv_obj_get_parent(lv_event_get_target(e))); }

lv_obj_t * energy_popup(lv_obj_t * parent, int w, int h, const char * title) {
    lv_obj_t * bd = lv_obj_create(parent);
    lv_obj_remove_style_all(bd);
    lv_obj_set_size(bd, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(bd, 0, 0);
    lv_obj_set_style_bg_color(bd, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(bd, LV_OPA_60, 0);
    lv_obj_clear_flag(bd, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(bd, LV_OBJ_FLAG_CLICKABLE);          /* taps must not reach the window below */
    ui_page_raise_header(parent);                        /* ... but the X of the page still closes it */
    lv_obj_add_event_cb(bd, on_bd_delete, LV_EVENT_DELETE, NULL);
    for (int i = 0; i < MAX_POPUPS; i++) if (!g_popups[i]) { g_popups[i] = bd; break; }
    lv_obj_t * card = lv_obj_create(bd);
    lv_obj_set_size(card, SX(w), SY(h));
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(THEME_ROW_BG), 0);
    lv_obj_set_style_border_color(card, lv_color_hex(THEME_ACCENT_BLUE), 0);
    lv_obj_set_style_border_width(card, 2, 0);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_set_style_pad_all(card, 0, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t * t = lv_label_create(card);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(t, SF(22), 0);
    lv_label_set_text(t, title);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, SX(24), SY(20));
    return card;
}
static lv_obj_t * label(lv_obj_t * p, int x, int y, int w, const char * t, uint32_t col, int font) {
    lv_obj_t * l = lv_label_create(p);
    if (w > 0) { lv_obj_set_width(l, SX(w)); lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP); }
    lv_obj_set_style_text_font(l, SF(font), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    lv_label_set_text(l, t);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, SX(x), SY(y));
    return l;
}
/* a button of the popup: at the bottom left (left = 1) or right; it closes the popup, then calls cb */
static lv_obj_t * pbtn(lv_obj_t * card, const char * t, int w, uint32_t col, int left, lv_event_cb_t cb, void * ud, int close) {
    lv_obj_t * b = ui_form_button(card, t, w, col, NULL, NULL);
    lv_obj_align(b, left ? LV_ALIGN_BOTTOM_LEFT : LV_ALIGN_BOTTOM_RIGHT, left ? SX(24) : -SX(24), -SY(20));
    if (close) lv_obj_add_event_cb(b, on_popup_btn, LV_EVENT_CLICKED, NULL);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    return b;
}

/* "1.284,5" in Dutch, "1,284.5" in English */
static void fmt_num(char * b, size_t n, double v, int prec) {
    char raw[48];
    snprintf(raw, sizeof raw, "%.*f", prec, v < 0 ? -v : v);
    char * dot = strchr(raw, '.');
    size_t ilen = dot ? (size_t)(dot - raw) : strlen(raw);
    char th = settings.language == LANG_EN ? ',' : '.', dc = settings.language == LANG_EN ? '.' : ',';
    size_t o = 0;
    if (v < 0 && o + 1 < n) b[o++] = '-';
    for (size_t i = 0; i < ilen && o + 2 < n; i++) {
        b[o++] = raw[i];
        size_t left = ilen - i - 1;
        if (left && left % 3 == 0) b[o++] = th;
    }
    if (dot && o + 1 < n) { b[o++] = dc; for (char * c = dot + 1; *c && o + 1 < n; c++) b[o++] = *c; }
    b[o] = 0;
}

/* ==================== the repair / shift popup, driven by rrd_repair_status() ==================== */
enum { PM_CHECK, PM_FIX, PM_SHIFT };
static lv_obj_t * g_pc = NULL, * g_pc_title, * g_pc_txt, * g_pc_bar, * g_pc_note, * g_pc_b[2];
static lv_timer_t * g_pc_tmr = NULL;
static int g_pc_mode, g_pc_last = -1, g_pc_shift_e, g_pc_shift_g;
static void found_clear(void);

static void on_pc_delete(lv_event_t * e) {
    (void)e;
    if (g_pc_tmr) { lv_timer_del(g_pc_tmr); g_pc_tmr = NULL; }
    g_pc = NULL;
}
static void on_pc_apply(lv_event_t * e) { (void)e; rrd_repair_apply_start(); }
static void pc_buttons(const char * left, const char * right, uint32_t right_col, lv_event_cb_t right_cb) {
    for (int i = 0; i < 2; i++) if (g_pc_b[i]) { lv_obj_del(g_pc_b[i]); g_pc_b[i] = NULL; }
    if (left) g_pc_b[0] = pbtn(g_pc, left, 270, UI_FORM_BTN_SEC, 1, NULL, NULL, 1);
    if (right) g_pc_b[1] = pbtn(g_pc, right, 270, right_col, 0, right_cb, NULL, right_cb == NULL);
}
static void set_text(lv_obj_t * l, const char * t) { if (l && strcmp(lv_label_get_text(l), t)) lv_label_set_text(l, t); }
static void pc_tick(lv_timer_t * t) {
    (void)t;
    if (!g_pc) return;
    static char txt[1024];
    int have = 0;
    int st = rrd_repair_status(txt, sizeof txt, &have);
    int busy = st == RRD_REPAIR_APPLYING;
    if (busy) {
        lv_obj_clear_flag(g_pc_bar, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(g_pc_note, LV_OBJ_FLAG_HIDDEN);
        lv_bar_set_value(g_pc_bar, rrd_repair_progress(), LV_ANIM_OFF);
    } else {
        lv_obj_add_flag(g_pc_bar, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(g_pc_note, LV_OBJ_FLAG_HIDDEN);
    }
    if (st == RRD_REPAIR_DONE && g_pc_mode == PM_SHIFT) {
        const char * d = g_pc_shift_e && g_pc_shift_g ? tr("De grafieken van stroom en gas lopen door zonder sprong.",
                                                           "The electricity and gas charts go on without a jump.")
                       : g_pc_shift_g ? tr("De gasgrafiek loopt door zonder sprong.", "The gas chart goes on without a jump.")
                                      : tr("De stroomgrafiek loopt door zonder sprong.", "The electricity chart goes on without a jump.");
        snprintf(txt, sizeof txt, "%s", d);
    }
    set_text(g_pc_txt, txt);
    if (st == g_pc_last) return;                          /* the buttons only change with the state */
    g_pc_last = st;
    if (st == RRD_REPAIR_DONE) found_clear();
    const char * title = g_pc_mode == PM_SHIFT ? (st == RRD_REPAIR_DONE ? tr("Grafiek aangesloten", "Chart joined")
                                                                        : tr("Grafiek aansluiten", "Joining the chart"))
                       : g_pc_mode == PM_FIX ? (st == RRD_REPAIR_DONE ? tr("Grafiek hersteld", "Chart repaired")
                                              : st == RRD_REPAIR_FAILED ? tr("Herstellen is niet gelukt", "The repair did not work")
                                                                      : tr("Grafiek herstellen?", "Repair the chart?"))
                       : tr("Grafieken nakijken", "Check the charts");
    set_text(g_pc_title, title);
    if (st == RRD_REPAIR_SCANNED && have)
        pc_buttons(g_pc_mode == PM_FIX ? tr("Laat zoals het is", "Leave it as it is") : tr("Sluiten", "Close"),
                   g_pc_mode == PM_FIX ? tr("Herstel de grafiek", "Repair the chart") : tr("Herstel de grafieken", "Repair the charts"),
                   UI_FORM_BTN_DO, on_pc_apply);
    else if (st == RRD_REPAIR_DONE)
        pc_buttons(NULL, tr("Klaar", "Done"), UI_FORM_BTN_DO, NULL);
    else                                                  /* looking, busy, nothing found, failed: no choice */
        pc_buttons(NULL, tr("Sluiten", "Close"), UI_FORM_BTN_SEC, NULL);
}
static void pc_open(lv_obj_t * parent, int mode) {
    if (!parent) return;
    if (g_pc) energy_popup_close(g_pc);
    g_pc_mode = mode; g_pc_last = -1;
    g_pc = energy_popup(parent, 700, 380, "");
    lv_obj_add_event_cb(g_pc, on_pc_delete, LV_EVENT_DELETE, NULL);
    g_pc_title = lv_obj_get_child(g_pc, 0);
    g_pc_txt = label(g_pc, 24, 62, 652, "", THEME_TEXT_HI, 16);
    g_pc_bar = lv_bar_create(g_pc);
    lv_obj_set_size(g_pc_bar, SX(652), SY(12));
    lv_obj_align(g_pc_bar, LV_ALIGN_TOP_LEFT, SX(24), SY(170));
    lv_obj_set_style_bg_color(g_pc_bar, lv_color_hex(THEME_BG), 0);
    lv_obj_set_style_bg_color(g_pc_bar, lv_color_hex(UI_OK_BG), LV_PART_INDICATOR);
    lv_bar_set_range(g_pc_bar, 0, 100);
    g_pc_note = label(g_pc, 24, 196, 652, tr("Even geduld. Je kunt dit venster sluiten; het gaat door.",
                                             "Please wait. You can close this window; it goes on."), THEME_TEXT_DIM, 14);
    g_pc_b[0] = g_pc_b[1] = NULL;
    g_pc_tmr = lv_timer_create(pc_tick, 300, NULL);
    pc_tick(NULL);
}
void energy_check_open(lv_obj_t * parent) {
    rrd_repair_scan_start();                              /* no-op while a run is busy: shows its status */
    pc_open(parent, PM_CHECK);
}
void energy_check_fix_open(lv_obj_t * parent) {
    int have = 0;
    if (rrd_repair_status(NULL, 0, &have) != RRD_REPAIR_SCANNED || !have) rrd_repair_scan_start();   /* look again */
    pc_open(parent, PM_FIX);
}

/* ==================== at the change ==================== */
static energy_switch_t g_sw;
static char g_sw_old[32], g_sw_new[32];
static void on_join(lv_event_t * e) {
    lv_obj_t * parent = (lv_obj_t *)lv_event_get_user_data(e);
    rrd_shift_t s = { { 0, 0, 0 } };
    g_pc_shift_e = g_pc_shift_g = 0;
    if (g_sw.moved_gas && energy_mix_jump(g_sw.old_gas, g_sw.new_gas, TOL_M3) == 1) {
        s.off[0] = (g_sw.new_gas - g_sw.old_gas) * 1000.0; g_pc_shift_g = 1;
    }
    if (g_sw.moved_elec && energy_mix_jump(g_sw.old_t1 + g_sw.old_t2, g_sw.new_t1 + g_sw.new_t2, TOL_KWH) == 1) {
        s.off[1] = (g_sw.new_t2 - g_sw.old_t2) * 1000.0;
        s.off[2] = (g_sw.new_t1 - g_sw.old_t1) * 1000.0;
        g_pc_shift_e = 1;
    }
    rrd_repair_shift_start(&s, (long)time(NULL));
    pc_open(parent, PM_SHIFT);
}
static void row(lv_obj_t * card, int y, const char * name, double o, double n, const char * unit, int prec, int differs) {
    char a[48], b[48], t[64];
    label(card, 24, y, 300, name, THEME_TEXT_HI, 16);
    if (o > 0) { fmt_num(a, sizeof a, o, prec); snprintf(t, sizeof t, "%s %s", a, unit); } else snprintf(t, sizeof t, "--");
    lv_obj_t * l = label(card, 330, y, 170, t, THEME_TEXT_HI, 16);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, 0);
    if (n > 0) { fmt_num(b, sizeof b, n, prec); snprintf(t, sizeof t, "%s %s", b, unit); } else snprintf(t, sizeof t, "--");
    l = label(card, 506, y, 170, t, differs ? UI_AMBER : THEME_TEXT_HI, 16);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, 0);
}
int energy_check_after_switch(lv_obj_t * parent, const energy_switch_t * s) {
    if (!s || (!s->moved_elec && !s->moved_gas)) return -1;
    if (!settings.client_mode) { settings.energy_switch_at = (long)time(NULL); settings_save(); }
    g_sw = *s;
    snprintf(g_sw_old, sizeof g_sw_old, "%s", s->old_name ? s->old_name : "");
    snprintf(g_sw_new, sizeof g_sw_new, "%s", s->new_name ? s->new_name : "");
    int je = s->moved_elec ? energy_mix_jump(s->old_t1 + s->old_t2, s->new_t1 + s->new_t2, TOL_KWH) : 0;
    int jg = s->moved_gas ? energy_mix_jump(s->old_gas, s->new_gas, TOL_M3) : 0;
    if (!parent || settings.client_mode) return 0;
    if (je == 1 || jg == 1) {
        lv_obj_t * card = energy_popup(parent, 720, 380, tr("Grafiek laten aansluiten?", "Join the chart?"));
        label(card, 24, 56, 672, tr("De tellers van de twee meters verschillen. Zonder aansluiten springt de grafiek.",
                                    "The counters of the two meters differ. Without joining, the chart jumps."), THEME_TEXT_DIM, 14);
        /* the column heads: one line each, also for "Toon-meteradapter" (font 12, a head may be 200 wide, they are right-aligned) */
        lv_obj_t * h = label(card, 300, 106, 200, g_sw_old, THEME_TEXT_DIM, 12);
        lv_obj_set_style_text_align(h, LV_TEXT_ALIGN_RIGHT, 0);
        h = label(card, 476, 106, 200, g_sw_new, THEME_TEXT_DIM, 12);
        lv_obj_set_style_text_align(h, LV_TEXT_ALIGN_RIGHT, 0);
        int y = 128;
        if (s->moved_elec) { row(card, y, tr("Meterstand stroom", "Electricity reading"), s->old_t1 + s->old_t2, s->new_t1 + s->new_t2, "kWh", 0, je == 1); y += 30; }
        if (s->moved_gas)  { row(card, y, tr("Meterstand gas", "Gas reading"), s->old_gas, s->new_gas, "m\xc2\xb3", 1, jg == 1); y += 30; }
        char d[48], note[240];
        if (jg == 1) { fmt_num(d, sizeof d, s->new_gas - s->old_gas, 1);
                       snprintf(note, sizeof note, tr("Gas verschilt %s m\xc2\xb3. ", "Gas differs by %s m\xc2\xb3. "), d[0] == '-' ? d + 1 : d); }
        else { fmt_num(d, sizeof d, (s->new_t1 + s->new_t2) - (s->old_t1 + s->old_t2), 0);
               snprintf(note, sizeof note, tr("Stroom verschilt %s kWh. ", "Electricity differs by %s kWh. "), d[0] == '-' ? d + 1 : d); }
        snprintf(note + strlen(note), sizeof note - strlen(note), "%s",
                 tr("Aansluiten schuift de oude standen op; de staven in de grafiek blijven zoals ze waren.",
                    "Joining moves the old readings; the bars in the chart stay as they were."));
        if (!s->moved_elec || !s->moved_gas)
            snprintf(note + strlen(note), sizeof note - strlen(note), "%s",
                     tr(" Stroom nu is geen teller: die springt niet.", " Power now is no counter: it does not jump."));
        label(card, 24, y + 10, 672, note, THEME_TEXT_DIM, 14);
        pbtn(card, tr("Laat zoals het is", "Leave it as it is"), 300, UI_FORM_BTN_SEC, 1, NULL, NULL, 1);
        pbtn(card, tr("Sluit de grafiek aan", "Join the chart"), 300, UI_FORM_BTN_DO, 0, on_join, parent, 1);
        return 1;
    }
    if (je == -1 || jg == -1) {
        lv_obj_t * card = energy_popup(parent, 680, 280, tr("Vergelijken lukte niet", "Could not compare"));
        char b[240];
        int old_missing = (s->moved_gas && !(s->old_gas > 0)) || (s->moved_elec && !(s->old_t1 + s->old_t2 > 0));
        snprintf(b, sizeof b, tr("%s gaf geen meterstand.\nVannacht kijkt de Toon de grafiek na en meldt het als er iets springt.",
                                 "%s gave no meter reading.\nTonight the Toon checks the chart and tells you when something jumps."),
                 old_missing ? g_sw_old : g_sw_new);
        label(card, 24, 64, 632, b, THEME_TEXT_HI, 16);
        pbtn(card, tr("Begrepen", "Got it"), 270, UI_FORM_BTN_DO, 0, NULL, NULL, 1);
        return 1;
    }
    return 0;
}

/* ==================== at night ==================== */
static int g_found = 0, g_night_busy = 0, g_last_yday = -1;
static char g_found_line[128];
static void found_clear(void) {
    if (!g_found) return;
    g_found = 0;
    g_found_line[0] = 0;
    notify_clear("energy", "chart_jump");
}
static void found_set(void) {
    static const char * const mon_nl[12] = { "jan", "feb", "mrt", "apr", "mei", "jun", "jul", "aug", "sep", "okt", "nov", "dec" };
    static const char * const mon_en[12] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    long ts = 0; double sz = 0;
    int gas = rrd_repair_step(0, &ts, &sz), elec = 0;
    if (!gas) elec = rrd_repair_step(1, &ts, &sz) || rrd_repair_step(2, &ts, &sz);
    char day[24] = "";
    if (gas || elec) {
        time_t t = (time_t)ts; struct tm tm; localtime_r(&t, &tm);
        snprintf(day, sizeof day, "%d %s", tm.tm_mday, (settings.language == LANG_EN ? mon_en : mon_nl)[tm.tm_mon]);
        snprintf(g_found_line, sizeof g_found_line, gas ? tr("De gasgrafiek springt op %s.", "The gas chart jumps on %s.")
                                                        : tr("De stroomgrafiek springt op %s.", "The electricity chart jumps on %s."), day);
    } else
        snprintf(g_found_line, sizeof g_found_line, "%s", tr("Een grafiek heeft uurwaarden die niet kloppen.", "A chart has hourly values that are wrong."));
    g_found = 1;
    char msg[200];
    if (day[0]) snprintf(msg, sizeof msg, tr("Grafiek springt op %s. %s Herstel hem bij Statistieken.", "Chart jumps on %s. %s Repair it in Statistics."), day, g_found_line);
    else snprintf(msg, sizeof msg, tr("%s Herstel hem bij Statistieken.", "%s Repair it in Statistics."), g_found_line);
    notify_show("energy", "chart_jump", msg);
}
static void night_tick(lv_timer_t * t) {
    (void)t;
    time_t now = time(NULL);
    struct tm tm; localtime_r(&now, &tm);
    if (!g_night_busy && tm.tm_hour == 3 && tm.tm_min >= 30 && tm.tm_yday != g_last_yday && !settings.client_mode &&
        settings.energy_switch_at > 0 && (long)now - settings.energy_switch_at < NIGHTS_S) {
        g_last_yday = tm.tm_yday;
        if (rrd_repair_scan_start() == 0) { g_night_busy = 1; fprintf(stderr, "[echeck] night check started\n"); }
    }
    int have = 0;
    int st = rrd_repair_status(NULL, 0, &have);
    if (g_night_busy && st != RRD_REPAIR_SCANNING) {
        g_night_busy = 0;
        fprintf(stderr, "[echeck] night check: %s\n", st == RRD_REPAIR_SCANNED && have ? "something to repair" : "in order");
        if (st == RRD_REPAIR_SCANNED && have) found_set(); else found_clear();
    }
    if (g_found && st == RRD_REPAIR_DONE) found_clear();
}
void energy_check_start(void) {
    static lv_timer_t * tm = NULL;
    if (!tm) tm = lv_timer_create(night_tick, 30000, NULL);
}
int energy_check_found(char * line, size_t n) {
    if (g_found && line && n) snprintf(line, n, "%s", g_found_line);
    return g_found;
}
#ifdef SIM
void energy_check_sim_found(int on) {
    g_found = on;
    snprintf(g_found_line, sizeof g_found_line, "%s", on ? tr("De gasgrafiek springt op 22 dec.", "The gas chart jumps on 22 Dec.") : "");
}
#endif
