/* Thermostat screen (fullscreen, from the home tile or the thermostat tile).
 *
 *   +------------------------------------------------------------+
 *   | 18:40  date                                            [X] |
 *   |   ring (thermo_ring.c)        +- card ------------------+  |
 *   |   room temperature, setpoint  | Programma | Handmatig   |  |
 *   |   boiler state, - / +         | Comfort 20.0   [pencil] |  |
 *   |                               | Thuis   19.0   [pencil] |  |
 *   |   [ Boost +1.0 voor 1 uur ]   | Slapen  16.0   [pencil] |  |
 *   |   [ Vakantie... ][ Ketel... ] | Weg     15.0   [pencil] |  |
 *   |                               +-------------------------+  |
 *   |                               | Weekschema bar [Aanpassen] |
 *
 * Only thermostat things are here: the boiler's values are on the Ketel page (screen_boiler.c), the room
 * air (humidity, CO2) is on the climate tile. The presets' temperatures are edited here with the pencil. */
#include "screens.h"
#include "i18n.h"
#include "display.h"
#include "boxtalk.h"
#include "thermostat.h"
#include "settings.h"
#include "theme.h"
#include "pin_modal.h"
#include "ui_lazy.h"
#include "ui_style.h"
#include "thermo_quick.h"
#include "thermo_ring.h"
#include "retoon_hvac_ui.h"
#include "ui_page.h"
#include "schedule.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

#define MX(x) ((lv_coord_t)((x) * DISP_HOR / 800))     /* the mock-ups are drawn on 800 x 480 */
#define MY(y) ((lv_coord_t)((y) * DISP_VER / 480))

static lv_obj_t * scr_root = NULL;
static ui_page_t  th_pg;       /* the page frame: clock as title, date as subtitle, X */
static long       th_hdr_min = -1;
static lv_obj_t * rt_hvac;      /* "Verwarming staat uit in ReToon" (retoon_hvac_ui.h) */
static lv_timer_t * refresh_timer = NULL;

/* mode buttons [0] Programma [1] Handmatig, stand rows [0..3] Comfort / Thuis / Slapen / Weg */
static lv_obj_t * btn_mode[2];
static lv_obj_t * row_btn[4], * row_temp[4];
static lv_obj_t * wk_strip, * wk_now, * wk_next;
static unsigned   wk_sig = 0;
static int        wk_day = -1, wk_minute = -1;

#define TH_IDLE   (settings.home_light_mode ? 0xd0d8e2u : (theme_index() == UI_THEME_BLUE ? 0x243242u : THEME_BTN_BG))
#define TH_SELECTED (theme_is_colorful() ? THEME_BTN_ACCENT : 0x3377ccu)
#define TH_TEXT_IDLE (settings.home_light_mode ? 0x1e2838u : THEME_TEXT_DIM)

static const char * preset_name(int i) {
    static const char * nl[4] = { "Comfort", "Thuis", "Slapen", "Weg" };
    static const char * en[4] = { "Comfort", "Home", "Sleep", "Away" };
    return settings.language == LANG_EN ? en[i] : nl[i];
}

/* ---------------------------------------------------------------- taps (through the PIN gate) */
static void on_open_schedule(lv_event_t * e) { (void)e; ui_push(screen_schedule_create()); }
static void on_open_boiler(lv_event_t * e)   { (void)e; ui_push_owned(screen_boiler_create()); }
static void on_open_vacation(lv_event_t * e) { (void)e; ui_push_owned(screen_vacation_create()); }

static void program_tap_apply(void * ctx) {
    int s = (int)(intptr_t)ctx;
    if      (s == -2) thermostat_resume_schedule();
    else if (s == -1) thermostat_set_manual();
    else {
        int ps = toon_state.program_state;
        int on_program = (ps == 1 || ps == 2 || ps == 3 || ps == 8) || (boxtalk_temp_override_origin() >= 0);
        if (!on_program || ps == 0) thermostat_set_manual_preset(s);
        else                        thermostat_set_program(s);
    }
}
static void on_program_tap(lv_event_t * e) {
    pin_gate(program_tap_apply, lv_event_get_user_data(e));   /* -2 Programma, -1 Handmatig, 0..3 a stand */
}

/* ---------------------------------------------------------------- popups */
static lv_obj_t * pop_modal = NULL;           /* the dimmed layer with a popup, a child of the screen */
static void pop_close(void) { if (pop_modal) { lv_obj_del_async(pop_modal); pop_modal = NULL; } }
static void on_pop_close(lv_event_t * e) { (void)e; pop_close(); }

static lv_obj_t * pop_btn(lv_obj_t * par, const char * txt, lv_coord_t w, lv_coord_t h, uint32_t bg,
                          lv_event_cb_t cb, intptr_t ud) {
    lv_obj_t * b = lv_btn_create(par);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)ud);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, SF(18), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_center(l);
    return b;
}
static lv_obj_t * pop_label(lv_obj_t * par, const char * txt, const lv_font_t * f, uint32_t col) {
    lv_obj_t * l = lv_label_create(par);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    return l;
}
/* the dimmed layer and the panel (w x h in mock px) */
static lv_obj_t * pop_open(int w, int h) {
    pop_close();
    pop_modal = lv_obj_create(scr_root);
    lv_obj_remove_style_all(pop_modal);
    lv_obj_set_size(pop_modal, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(pop_modal, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(pop_modal, LV_OPA_60, 0);
    lv_obj_add_flag(pop_modal, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(pop_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t * p = lv_obj_create(pop_modal);
    lv_obj_set_size(p, MX(w), MY(h));
    lv_obj_center(p);
    lv_obj_set_style_bg_color(p, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(p, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_radius(p, 16, 0);
    lv_obj_set_style_pad_all(p, 0, 0);
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);              /* taps stay in the panel */
    return p;
}

/* ---- the pencil: the temperature of one stand ---- */
static int pe_idx, pe_start, pe_val;                 /* centi-degrees */
static lv_obj_t * pe_lbl, * pe_keep, * pe_save, * pe_def;
static const int PE_DEFAULT[4] = { 2000, 1900, 1600, 1500 };   /* docs/API.md: what a Toon starts with */

static void pe_paint(void) {
    char b[40];
    snprintf(b, sizeof b, "%d.%d\xC2\xB0", pe_val / 100, (pe_val / 10) % 10);
    lv_label_set_text(pe_lbl, b);
    int changed = pe_val != pe_start;
    lv_obj_set_style_bg_color(pe_save, lv_color_hex(changed ? UI_OK_BG : THEME_BTN_BG), 0);
    lv_obj_set_style_opa(pe_save, changed ? LV_OPA_COVER : LV_OPA_40, 0);
    if (changed) lv_obj_add_flag(pe_save, LV_OBJ_FLAG_CLICKABLE); else lv_obj_clear_flag(pe_save, LV_OBJ_FLAG_CLICKABLE);
    if (pe_val != PE_DEFAULT[pe_idx]) lv_obj_clear_flag(pe_def, LV_OBJ_FLAG_HIDDEN);
    else                              lv_obj_add_flag(pe_def, LV_OBJ_FLAG_HIDDEN);
}
static void on_pe_step(lv_event_t * e) {
    int d = (int)(intptr_t)lv_event_get_user_data(e);
    int v = pe_val + d;
    if (v < 500 || v > 3000) return;
    pe_val = v;
    pe_paint();
}
static void on_pe_default(lv_event_t * e) { (void)e; pe_val = PE_DEFAULT[pe_idx]; pe_paint(); }
static void on_pe_save(lv_event_t * e) {
    (void)e;
    if (pe_val != pe_start) thermostat_set_state_value(pe_idx, pe_val);
    pop_close();
}
static void on_pencil(lv_event_t * e) {
    pe_idx = (int)(intptr_t)lv_event_get_user_data(e);
    int v = boxtalk_get_state_value(pe_idx);
    if (v < 500) v = PE_DEFAULT[pe_idx];
    pe_start = pe_val = v;
    lv_obj_t * p = pop_open(460, 300);
    lv_obj_t * t = pop_label(p, preset_name(pe_idx), SF(28), THEME_TEXT_HI);
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, MY(16));
    lv_obj_t * h = pop_label(p, tr("Het weekschema gebruikt deze graden ook", "The schedule uses this temperature too"),
                             SF(14), THEME_TEXT_DIM);
    lv_obj_align(h, LV_ALIGN_TOP_MID, 0, MY(52));
    lv_obj_t * b = pop_btn(p, LV_SYMBOL_MINUS, MX(100), MY(86), THEME_BTN_ACCENT, on_pe_step, -50);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, MX(30), MY(78));
    b = pop_btn(p, LV_SYMBOL_PLUS, MX(100), MY(86), THEME_BTN_ACCENT, on_pe_step, 50);
    lv_obj_align(b, LV_ALIGN_TOP_RIGHT, -MX(30), MY(78));
    pe_lbl = pop_label(p, "", SF(48), THEME_TEXT_HI);
    lv_obj_align(pe_lbl, LV_ALIGN_TOP_MID, 0, MY(98));
    char d[64];
    snprintf(d, sizeof d, tr("Standaard van de Toon: %d.%d\xC2\xB0", "Toon default: %d.%d\xC2\xB0"),
             PE_DEFAULT[pe_idx] / 100, (PE_DEFAULT[pe_idx] / 10) % 10);
    pe_def = pop_btn(p, d, MX(250), MY(34), THEME_BTN_BG, on_pe_default, 0);
    lv_obj_align(pe_def, LV_ALIGN_TOP_MID, 0, MY(176));
    char k[40];
    snprintf(k, sizeof k, tr("Behoud %d.%d\xC2\xB0", "Keep %d.%d\xC2\xB0"), pe_start / 100, (pe_start / 10) % 10);
    pe_keep = pop_btn(p, k, MX(190), MY(56), THEME_BTN_BG, on_pop_close, 0);
    lv_obj_align(pe_keep, LV_ALIGN_BOTTOM_LEFT, MX(30), -MY(22));
    pe_save = pop_btn(p, tr("Opslaan", "Save"), MX(190), MY(56), UI_OK_BG, on_pe_save, 0);
    lv_obj_align(pe_save, LV_ALIGN_BOTTOM_RIGHT, -MX(30), -MY(22));
    pe_paint();
}

#ifndef WASM_BUILD
/* ---- Boost: a temporary +1.0 for an hour (thermo_quick.c) ---- */
static lv_obj_t * boost_bar, * boost_l1, * boost_l2, * boost_tag, * boost_stop, * btn_holiday, * lbl_holiday;

static void boost_apply(void * c) {
    (void)c;
    if (thermo_boost_active()) thermo_boost_stop(); else thermo_boost_start();
}
static void on_boost_start(lv_event_t * e) { (void)e; pop_close(); pin_gate(boost_apply, NULL); }
static void on_boost_stop(lv_event_t * e)  { (void)e; pin_gate(boost_apply, NULL); }

/* "what happens after": the same choice thermo_boost_stop() makes */
static void back_text(char * out, size_t n) {
    int ps = toon_state.program_state, p = toon_state.active_state;
    if (ps == PROG_MANUAL)
        snprintf(out, n, tr("je eigen temperatuur (%.1f\xC2\xB0)", "your own temperature (%.1f\xC2\xB0)"), (double)toon_state.setpoint);
    else if (ps == PROG_LOCKEDBASE && p >= 0 && p <= 3)
        snprintf(out, n, tr("de vastgehouden stand (%s)", "the held mode (%s)"), preset_name(p));
    else
        snprintf(out, n, "%s", tr("het Programma", "the Programme"));
}
static void on_boost(lv_event_t * e) {
    (void)e;
    if (thermo_holiday_active() || thermo_boost_active()) return;       /* the holiday holds Away; Stop stops */
    float now_sp = toon_state.setpoint;
    char l[5][120], back[80], hm[8];
    time_t end = time(NULL) + 3600; struct tm tm; localtime_r(&end, &tm);
    snprintf(hm, sizeof hm, "%02d:%02d", tm.tm_hour, tm.tm_min);
    back_text(back, sizeof back);
    snprintf(l[0], sizeof l[0], "%s", tr("Zet de temperatuur 1.0\xC2\xB0 hoger, voor 1 uur.", "Raises the temperature by 1.0\xC2\xB0 for 1 hour."));
    snprintf(l[1], sizeof l[1], tr("Nu: %.1f\xC2\xB0. Met boost: %.1f\xC2\xB0.", "Now: %.1f\xC2\xB0. With boost: %.1f\xC2\xB0."), (double)now_sp, (double)now_sp + 1.0);
    snprintf(l[2], sizeof l[2], tr("Stopt om %s, of eerder met Stop.", "Ends at %s, or earlier with Stop."), hm);
    snprintf(l[3], sizeof l[3], tr("Daarna gaat de Toon terug naar %s.", "Then the Toon goes back to %s."), back);
    snprintf(l[4], sizeof l[4], "%s", tr("Verander je zelf de temperatuur, dan blijft die staan.", "If you change the temperature yourself, it stays."));
    lv_obj_t * p = pop_open(560, 330);
    lv_obj_t * t = pop_label(p, tr("Boost: een uur warmer", "Boost: one hour warmer"), SF(28), THEME_TEXT_HI);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, MX(28), MY(18));
    for (int i = 0; i < 5; i++) {
        lv_obj_t * x = pop_label(p, l[i], SF(18), i < 4 ? THEME_TEXT_HI : THEME_TEXT_DIM);
        lv_label_set_long_mode(x, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(x, MX(504));
        lv_obj_align(x, LV_ALIGN_TOP_LEFT, MX(28), MY(70 + i * 32));
    }
    lv_obj_t * b = pop_btn(p, tr("Terug", "Back"), MX(230), MY(56), THEME_BTN_BG, on_pop_close, 0);
    lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, MX(28), -MY(22));
    b = pop_btn(p, tr("Start boost", "Start boost"), MX(230), MY(56), UI_AMBER_BG, on_boost_start, 0);
    lv_obj_align(b, LV_ALIGN_BOTTOM_RIGHT, -MX(28), -MY(22));
}

static void paint_quick(void) {
    int boost = thermo_boost_active(), hol = thermo_holiday_active();
    if (boost) {
        struct tm tm; time_t u = (time_t)settings.boost_until; localtime_r(&u, &tm);
        ui_label_set_text_fmt(boost_l1, tr("Boost aan: %.1f\xC2\xB0 tot %02d:%02d", "Boost on: %.1f\xC2\xB0 to %02d:%02d"),
                              settings.boost_target_centi / 100.0, tm.tm_hour, tm.tm_min);
        char back[80], l2[120];
        int pm = settings.boost_prev_mode, pp = settings.boost_prev_preset;
        if (pm == PROG_MANUAL) snprintf(back, sizeof back, tr("je eigen temperatuur (%.1f\xC2\xB0)", "your own temperature (%.1f\xC2\xB0)"), settings.boost_prev_centi / 100.0);
        else if (pm == PROG_LOCKEDBASE && pp >= 0 && pp <= 3) snprintf(back, sizeof back, tr("de vastgehouden stand (%s)", "the held mode (%s)"), preset_name(pp));
        else snprintf(back, sizeof back, "%s", tr("het Programma", "the Programme"));
        snprintf(l2, sizeof l2, tr("Daarna terug naar %s", "Then back to %s"), back);
        ui_label_set_text(boost_l2, l2);
        ui_obj_add_flag(boost_tag, LV_OBJ_FLAG_HIDDEN);
        ui_obj_clear_flag(boost_stop, LV_OBJ_FLAG_HIDDEN);
        ui_obj_set_style_text_color(boost_l1, lv_color_hex(UI_AMBER), 0);
        ui_obj_set_style_bg_color(boost_bar, lv_color_hex(UI_AMBER_BG), 0);
        ui_obj_set_style_border_width(boost_bar, 2, 0);
    } else {
        ui_label_set_text(boost_l1, tr("Boost +1.0\xC2\xB0 voor 1 uur", "Boost +1.0\xC2\xB0 for 1 hour"));
        ui_label_set_text(boost_l2, hol ? tr("Niet tijdens de vakantie", "Not during the holiday")
                                        : tr("Tik voor uitleg en start", "Tap for details and start"));
        ui_obj_clear_flag(boost_tag, LV_OBJ_FLAG_HIDDEN);
        ui_obj_add_flag(boost_stop, LV_OBJ_FLAG_HIDDEN);
        ui_obj_set_style_text_color(boost_l1, lv_color_hex(hol ? THEME_TEXT_MUTED : THEME_TEXT_HI), 0);
        ui_obj_set_style_bg_color(boost_bar, lv_color_hex(THEME_CARD_BG), 0);
        ui_obj_set_style_border_width(boost_bar, 0, 0);
    }
    if (hol) {
        struct tm tm; time_t u = (time_t)settings.holiday_until; localtime_r(&u, &tm);
        ui_label_set_text_fmt(lbl_holiday, tr("Vakantie tot %d %s", "Holiday to %d %s"), tm.tm_mday, i18n_month_short(tm.tm_mon));
        ui_obj_set_style_bg_color(btn_holiday, lv_color_hex(UI_AMBER_BG), 0);
    } else {
        ui_label_set_text(lbl_holiday, tr("Vakantie...", "Holiday..."));
        ui_obj_set_style_bg_color(btn_holiday, lv_color_hex(TH_IDLE), 0);
    }
}
#endif

/* ---------------------------------------------------------------- week schedule card */
static void wk_build(const struct tm * tm) {
    lv_obj_clean(wk_strip);
    lv_obj_t * track = lv_obj_create(wk_strip);
    lv_obj_remove_style_all(track);
    lv_obj_set_size(track, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(track, lv_color_hex(THEME_ROW_BG), 0);
    lv_obj_set_style_bg_opa(track, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(track, 3, 0);
    lv_obj_clear_flag(track, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_coord_t W = MX(286);                              /* the strip's width (not laid out yet while building) */
    int today = (tm->tm_wday + 6) % 7;                   /* 0 = Monday, as the schedule */
    int t0 = today * 1440, t1 = t0 + 1440, week = 7 * 1440;
    for (int i = 0; i < schedule_count; i++) {
        const schedule_entry_t * e = &schedule_entries[i];
        int s = e->start_day * 1440 + e->start_hour * 60 + e->start_min;
        int f = e->end_day * 1440 + e->end_hour * 60 + e->end_min;
        if (f <= s) f += week;
        for (int sh = -week; sh <= week; sh += week) {
            int a = s + sh, b = f + sh;
            if (a < t0) a = t0;
            if (b > t1) b = t1;
            if (b <= a) continue;
            lv_obj_t * seg = lv_obj_create(wk_strip);
            lv_obj_remove_style_all(seg);
            lv_obj_set_pos(seg, W * (a - t0) / 1440, 0);
            lv_obj_set_size(seg, W * (b - a) / 1440 + 1, LV_PCT(100));
            lv_obj_set_style_bg_color(seg, lv_color_hex(schedule_state_color(e->target_state)), 0);
            lv_obj_set_style_bg_opa(seg, LV_OPA_COVER, 0);
            lv_obj_clear_flag(seg, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        }
    }
    wk_now = lv_obj_create(wk_strip);                    /* the white line at "now" */
    lv_obj_remove_style_all(wk_now);
    lv_obj_set_size(wk_now, 3, MY(26));
    lv_obj_set_style_bg_color(wk_now, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_bg_opa(wk_now, LV_OPA_COVER, 0);
    lv_obj_clear_flag(wk_now, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    wk_minute = -1;
}

static void wk_update(void) {
    time_t now = time(NULL); struct tm tm; localtime_r(&now, &tm);
    unsigned sig = schedule_signature();
    if (sig != wk_sig || tm.tm_yday != wk_day) { wk_sig = sig; wk_day = tm.tm_yday; wk_build(&tm); }
    int min = tm.tm_hour * 60 + tm.tm_min;
    if (min != wk_minute && wk_now) {
        wk_minute = min;
        lv_coord_t W = MX(286);
        lv_obj_set_pos(wk_now, W * min / 1440 - 1, -MY(6));
    }
    if (toon_state.next_time > now && toon_state.next_setpoint > 0) {
        struct tm nt; time_t t = (time_t)toon_state.next_time; localtime_r(&t, &nt);
        ui_label_set_text_fmt(wk_next, tr("Straks %02d:%02d: %.1f\xC2\xB0", "Next %02d:%02d: %.1f\xC2\xB0"),
                              nt.tm_hour, nt.tm_min, (double)toon_state.next_setpoint);
    } else {
        ui_label_set_text(wk_next, schedule_count > 0 ? tr("Geen wissel meer", "No more switches")
                                                      : tr("Nog geen weekschema", "No week schedule yet"));
    }
}

/* ---------------------------------------------------------------- refresh */
static void th_header_time(void) {
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    long now_min = (long)(now / 60);
    if (now_min == th_hdr_min) return;
    th_hdr_min = now_min;
    char clk[16], line[80];
    strftime(clk, sizeof(clk), "%H:%M", &tm);
    snprintf(line, sizeof(line), "%s %d %s %d", i18n_day_long(tm.tm_wday), tm.tm_mday,
             i18n_month_long(tm.tm_mon), tm.tm_year + 1900);
    ui_page_set_title(&th_pg, clk);
    ui_page_set_subtitle(&th_pg, line);
}

static void refresh_body(void);
static void refresh_cb(lv_timer_t * t) {
    (void)t;
    if (!scr_root || lv_scr_act() != scr_root) return;
    boxtalk_tick();
    refresh_body();
}
static void refresh_body(void) {
    th_header_time();
    thermo_ring_update();
    rt_hvac_banner_sync(rt_hvac);

    /* the mode: on the schedule (also during a +/- override, which ends at the next switch point) or manual */
    int temp_origin = boxtalk_temp_override_origin();
    int ps = toon_state.program_state;
    int on_schedule = (ps == 1 || ps == 2 || ps == 3 || ps == 8) || (temp_origin >= 0);
    int preset = (toon_state.active_state >= 0 && toon_state.active_state <= 3) ? toon_state.active_state : temp_origin;
    for (int i = 0; i < 2; i++) {
        int act = i == (on_schedule ? 0 : 1);
        ui_obj_set_style_border_width(btn_mode[i], act ? 2 : 0, 0);
        ui_obj_set_style_bg_color(btn_mode[i], lv_color_hex(act ? TH_SELECTED : TH_IDLE), 0);
        ui_obj_set_style_text_color(lv_obj_get_child(btn_mode[i], 0), lv_color_hex(act ? 0xffffff : TH_TEXT_IDLE), 0);
    }
    for (int i = 0; i < 4; i++) {
        int act = i == preset;
        ui_obj_set_style_border_width(row_btn[i], act ? 2 : 0, 0);
        ui_obj_set_style_bg_color(row_btn[i], lv_color_hex(act ? TH_SELECTED : TH_IDLE), 0);
        lv_obj_t * nm = lv_obj_get_child(row_btn[i], 1);
        ui_obj_set_style_text_color(nm, lv_color_hex(act ? 0xffffff : (settings.home_light_mode ? 0x1e2838 : THEME_TEXT_HI)), 0);
        ui_obj_set_style_text_color(row_temp[i], lv_color_hex(act ? 0xffffff : TH_TEXT_IDLE), 0);
        int v = boxtalk_get_state_value(i);
        if (v >= 500) ui_label_set_text_fmt(row_temp[i], "%d.%d\xC2\xB0", v / 100, (v / 10) % 10);
        else          ui_label_set_text(row_temp[i], "--");
    }
#ifndef WASM_BUILD
    paint_quick();
#endif
    wk_update();
}

/* ---------------------------------------------------------------- build */
static lv_obj_t * card_obj(lv_obj_t * par, int x, int y, int w, int h, uint32_t bg) {
    lv_obj_t * c = lv_obj_create(par);
    lv_obj_set_size(c, MX(w), MY(h));
    lv_obj_set_pos(c, MX(x), MY(y));
    lv_obj_set_style_bg_color(c, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(c, 0, 0);
    lv_obj_set_style_radius(c, 12, 0);
    lv_obj_set_style_pad_all(c, 0, 0);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    return c;
}
static lv_obj_t * flat_btn(lv_obj_t * par, int x, int y, int w, int h, uint32_t bg, lv_event_cb_t cb, intptr_t ud) {
    lv_obj_t * b = lv_btn_create(par);
    lv_obj_set_size(b, MX(w), MY(h));
    lv_obj_set_pos(b, MX(x), MY(y));
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
    lv_obj_set_style_border_color(b, lv_color_hex(settings.home_light_mode ? 0x1e2838 : 0xffffff), 0);
    lv_obj_set_style_border_width(b, 0, 0);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)ud);
    return b;
}
static lv_obj_t * btn_text(lv_obj_t * b, const char * txt, uint32_t col) {
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, SF(18), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    lv_obj_center(l);
    return l;
}

static int scr_light_mode = -1;

lv_obj_t * screen_thermostat_create(void) {
    if (scr_root && scr_light_mode == THEME_KEY) {   /* cached */
        pop_close();
        return scr_root;
    }
    if (scr_root) { lv_obj_del(scr_root); scr_root = NULL; }
    pop_modal = NULL;
    scr_light_mode = THEME_KEY;
    wk_sig = 0; wk_day = -1; wk_minute = -1;
    if (schedule_count == 0) schedule_load();        /* the day bar needs the program */

    th_pg = ui_page_create("--:--", 0);              /* the clock is the title, set by th_header_time() */
    scr_root = th_pg.root;
    th_hdr_min = -1;
    th_header_time();

    /* ring: left, under the header */
    int d = MY(250);
    lv_obj_t * ring = thermo_ring_create(scr_root, d);
    lv_obj_set_pos(ring, MX(250) - d / 2, MY(64));

    /* right card: mode buttons and the four stands */
    card_obj(scr_root, 462, 76, 314, 286, THEME_CARD_BG);
    static const char * mode_nl[2] = { "Programma", "Handmatig" };
    static const char * mode_en[2] = { "Programme", "Manual" };
    for (int i = 0; i < 2; i++) {
        btn_mode[i] = flat_btn(scr_root, 474 + i * 154, 86, 146, 42, TH_IDLE, on_program_tap, i == 0 ? -2 : -1);
        btn_text(btn_mode[i], settings.language == LANG_EN ? mode_en[i] : mode_nl[i], THEME_TEXT_HI);
    }
    for (int i = 0; i < 4; i++) {
        int y = 136 + i * 56;
        row_btn[i] = flat_btn(scr_root, 474, y, 290, 50, TH_IDLE, on_program_tap, i);
        lv_obj_t * bar = lv_obj_create(row_btn[i]);                 /* child 0: the stand's colour */
        lv_obj_remove_style_all(bar);
        lv_obj_set_size(bar, MX(8), MY(24));
        lv_obj_align(bar, LV_ALIGN_LEFT_MID, MX(6), 0);
        lv_obj_set_style_bg_color(bar, lv_color_hex(schedule_state_color(i)), 0);
        lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(bar, 3, 0);
        lv_obj_clear_flag(bar, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(bar, LV_OBJ_FLAG_EVENT_BUBBLE);
        lv_obj_t * nm = lv_label_create(row_btn[i]);                /* child 1: the name */
        lv_label_set_text(nm, preset_name(i));
        lv_obj_set_style_text_font(nm, SF(18), 0);
        lv_obj_align(nm, LV_ALIGN_LEFT_MID, MX(28), 0);
        row_temp[i] = lv_label_create(row_btn[i]);                  /* child 2: the temperature */
        lv_label_set_text(row_temp[i], "--");
        lv_obj_set_style_text_font(row_temp[i], SF(18), 0);
        lv_obj_align(row_temp[i], LV_ALIGN_RIGHT_MID, -MX(70), 0);
        lv_obj_t * pe = lv_btn_create(row_btn[i]);                  /* child 3: the pencil */
        lv_obj_set_size(pe, MX(48), MY(40));
        lv_obj_align(pe, LV_ALIGN_RIGHT_MID, -MX(2), 0);
        lv_obj_set_style_radius(pe, 10, 0);
        lv_obj_set_style_shadow_width(pe, 0, 0);
        lv_obj_set_style_bg_color(pe, lv_color_hex(THEME_BTN_ACCENT), 0);
        lv_obj_set_ext_click_area(pe, 4);
        lv_obj_add_event_cb(pe, on_pencil, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t * pl = lv_label_create(pe);
        lv_label_set_text(pl, LV_SYMBOL_EDIT);
        lv_obj_set_style_text_font(pl, SF(18), 0);
        lv_obj_set_style_text_color(pl, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_center(pl);
    }

    /* week schedule card: the day as a bar, the next switch, and the way to the schedule */
    lv_obj_t * wk = card_obj(scr_root, 462, 368, 314, 90, THEME_BTN_ACCENT);
    lv_obj_t * wt = lv_label_create(wk);
    lv_label_set_text(wt, tr("WEEKSCHEMA", "WEEK SCHEDULE"));
    lv_obj_set_style_text_font(wt, SF(12), 0);
    lv_obj_set_style_text_color(wt, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_align(wt, LV_ALIGN_TOP_LEFT, MX(14), MY(8));
    wk_strip = lv_obj_create(wk);
    lv_obj_remove_style_all(wk_strip);
    lv_obj_set_size(wk_strip, MX(286), MY(14));
    lv_obj_align(wk_strip, LV_ALIGN_TOP_LEFT, MX(14), MY(32));
    lv_obj_clear_flag(wk_strip, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    wk_now = NULL;
    wk_next = lv_label_create(wk);
    lv_label_set_text(wk_next, "");
    lv_obj_set_style_text_font(wk_next, SF(14), 0);
    lv_obj_set_style_text_color(wk_next, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_align(wk_next, LV_ALIGN_BOTTOM_LEFT, MX(14), -MY(18));
    lv_obj_t * wb = lv_btn_create(wk);
    lv_obj_set_size(wb, MX(116), MY(36));
    lv_obj_align(wb, LV_ALIGN_BOTTOM_RIGHT, -MX(10), -MY(6));
    lv_obj_set_style_radius(wb, 10, 0);
    lv_obj_set_style_shadow_width(wb, 0, 0);
    lv_obj_set_style_bg_color(wb, lv_color_hex(0x3377ccu), 0);
    lv_obj_add_event_cb(wb, on_open_schedule, LV_EVENT_CLICKED, NULL);
    lv_obj_t * wl = lv_label_create(wb);
    lv_label_set_text(wl, tr("Aanpassen", "Edit"));
    lv_obj_set_style_text_font(wl, SF(16), 0);
    lv_obj_set_style_text_color(wl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_center(wl);

#ifndef WASM_BUILD
    /* boost bar */
    boost_bar = flat_btn(scr_root, 24, 340, 412, 58, THEME_CARD_BG, on_boost, 0);
    lv_obj_set_style_border_color(boost_bar, lv_color_hex(UI_AMBER), 0);
    boost_l1 = lv_label_create(boost_bar);
    lv_obj_set_style_text_font(boost_l1, SF(18), 0);
    lv_obj_set_style_text_color(boost_l1, lv_color_hex(THEME_TEXT_HI), 0);
    lv_label_set_text(boost_l1, "");
    lv_obj_align(boost_l1, LV_ALIGN_TOP_LEFT, MX(2), MY(0));
    boost_l2 = lv_label_create(boost_bar);
    lv_obj_set_style_text_font(boost_l2, SF(12), 0);
    lv_obj_set_style_text_color(boost_l2, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_label_set_text(boost_l2, "");
    lv_label_set_long_mode(boost_l2, LV_LABEL_LONG_DOT);
    lv_obj_set_width(boost_l2, MX(310));
    lv_obj_align(boost_l2, LV_ALIGN_BOTTOM_LEFT, MX(2), -MY(0));
    boost_tag = lv_label_create(boost_bar);
    lv_label_set_text(boost_tag, tr("tijdelijk", "temporary"));
    lv_obj_set_style_text_font(boost_tag, SF(12), 0);
    lv_obj_set_style_text_color(boost_tag, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_align(boost_tag, LV_ALIGN_TOP_RIGHT, -MX(4), MY(6));
    boost_stop = lv_btn_create(boost_bar);
    lv_obj_set_size(boost_stop, MX(76), MY(42));
    lv_obj_align(boost_stop, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_set_style_radius(boost_stop, 10, 0);
    lv_obj_set_style_shadow_width(boost_stop, 0, 0);
    lv_obj_set_style_bg_color(boost_stop, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_add_event_cb(boost_stop, on_boost_stop, LV_EVENT_CLICKED, NULL);
    lv_obj_t * sl = lv_label_create(boost_stop);
    lv_label_set_text(sl, "Stop");
    lv_obj_set_style_text_font(sl, SF(16), 0);
    lv_obj_set_style_text_color(sl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_center(sl);
    lv_obj_add_flag(boost_stop, LV_OBJ_FLAG_HIDDEN);

    btn_holiday = flat_btn(scr_root, 24, 406, 200, 48, TH_IDLE, on_open_vacation, 0);
    lbl_holiday = btn_text(btn_holiday, "", THEME_TEXT_HI);
    lv_obj_t * bk = flat_btn(scr_root, 236, 406, 200, 48, TH_IDLE, on_open_boiler, 0);
    btn_text(bk, tr("Ketel...", "Boiler..."), THEME_TEXT_HI);
#else
    lv_obj_t * bk = flat_btn(scr_root, 24, 406, 412, 48, TH_IDLE, on_open_boiler, 0);
    btn_text(bk, tr("Ketel...", "Boiler..."), THEME_TEXT_HI);
#endif

    /* ReToon's thermostat off: in the header, between the clock and the X */
    rt_hvac = NULL;
    if (rt_hvac_ui_active()) {
        rt_hvac = rt_hvac_banner_create(scr_root, MX(420), 20);
        lv_obj_align(rt_hvac, LV_ALIGN_TOP_MID, 0, MY(12));
    }

    ui_page_raise_header(scr_root);
    if (!refresh_timer) refresh_timer = lv_timer_create(refresh_cb, 500, NULL);
    refresh_body();
    return scr_root;
}
