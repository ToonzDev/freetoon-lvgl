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
#include "preset_temps.h"  /* the stands' temperatures, without waiting for them */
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
static lv_obj_t * th_ring;      /* the ring (thermo_ring.h) */
static lv_obj_t * rt_hvac;      /* "Verwarming staat uit in ReToon" (retoon_hvac_ui.h) */
static lv_timer_t * refresh_timer = NULL;

/* mode buttons [0] Programma [1] Handmatig, stand rows [0..3] Comfort / Thuis / Slapen / Weg */
static lv_obj_t * btn_mode[2];
static lv_obj_t * row_btn[4], * row_temp[4];
static lv_obj_t * wk_strip, * wk_now, * wk_next, * wk_title, * wk_man, * wk_dim[2], * wk_hatch[2];
static unsigned   wk_sig = 0;
static int        wk_day = -1, wk_minute = -1;

#define TH_IDLE     THERMO_STAND_BG       /* thermo_ring.h: the home tile has the same buttons */
#define TH_SELECTED THERMO_STAND_ON
/* text on the amber bar and chip: in the light theme UI_AMBER and UI_AMBER_BG are the same colour */
#define TH_ON_AMBER  (settings.home_light_mode ? THEME_TEXT_HI : UI_AMBER)
#define TH_ON_AMBER2 (settings.home_light_mode ? THEME_TEXT_HI : THEME_TEXT_DIM)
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
    thermo_ring_drop_hold();
    if (s != -1) thermo_boost_forget();    /* a stand or Programma: the boost is over. Handmatig keeps the temperature, so the boost goes on */
    if      (s == -2) thermostat_resume_schedule();
    else if (s == -1) {
        /* Programma -> Handmatig: a stand that runs (its own temperature, no +/- on top) stays selected and is held */
        int p = (toon_state.active_state >= 0 && toon_state.active_state <= 3) ? toon_state.active_state : boxtalk_temp_override_origin();
        int c = p >= 0 && p <= 3 ? preset_temps_get(p) : -1;
        int now_c = (int)(toon_state.setpoint * 100.0f + 0.5f);
        if (c >= 500 && (c - now_c < 6 && now_c - c < 6)) thermostat_set_manual_preset(p);
        else                                              thermostat_set_manual();
    }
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
static lv_obj_t * btn_boiler;                 /* "Ketel..." in the header */
static void th_header_time(void);
/* The X closes the page, also with a popup open (ui_page.h). The day popup is nearly as high as the screen, so of the
 * header only the X stays above it: the clock, the date and "Ketel..." go until the popup closes. */
static void pop_header(int open) {
    if (btn_boiler) { if (open) lv_obj_add_flag(btn_boiler, LV_OBJ_FLAG_HIDDEN); else lv_obj_clear_flag(btn_boiler, LV_OBJ_FLAG_HIDDEN); }
    /* the row itself is clear but as wide as the screen: it took the taps on Vandaag / Morgen / Vandaag en morgen under it */
    if (open) lv_obj_clear_flag(th_pg.header, LV_OBJ_FLAG_CLICKABLE); else lv_obj_add_flag(th_pg.header, LV_OBJ_FLAG_CLICKABLE);
    if (open) { ui_page_set_title(&th_pg, ""); ui_page_set_subtitle(&th_pg, ""); ui_page_raise_header(scr_root); }
    else      { th_hdr_min = -1; th_header_time(); }
}
static void pop_close(void) { if (pop_modal) { lv_obj_del_async(pop_modal); pop_modal = NULL; pop_header(0); } }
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
    pop_header(1);
    return p;
}

/* ---- the pencil: the temperature of one stand ---- */
static int pe_idx, pe_start, pe_val;                 /* centi-degrees */
static lv_obj_t * pe_lbl, * pe_keep, * pe_save;
static const int PE_DEFAULT[4] = { 2000, 1900, 1600, 1500 };   /* docs/API.md: what a Toon starts with; only when a stand's value is not known */

static void pe_paint(void) {
    char b[40];
    snprintf(b, sizeof b, "%d.%d\xC2\xB0", pe_val / 100, (pe_val / 10) % 10);
    lv_label_set_text(pe_lbl, b);
    int changed = pe_val != pe_start;
    lv_obj_set_style_bg_color(pe_save, lv_color_hex(changed ? UI_OK_BG : THEME_BTN_BG), 0);
    lv_obj_set_style_opa(pe_save, changed ? LV_OPA_COVER : LV_OPA_40, 0);
    if (changed) lv_obj_add_flag(pe_save, LV_OBJ_FLAG_CLICKABLE); else lv_obj_clear_flag(pe_save, LV_OBJ_FLAG_CLICKABLE);
}
static void on_pe_step(lv_event_t * e) {
    int d = (int)(intptr_t)lv_event_get_user_data(e);
    int v = pe_val + d;
    if (v < 500 || v > 3000) return;
    pe_val = v;
    pe_paint();
}
static void pe_apply(void * c) {
    int v = (int)(intptr_t)c;
    thermostat_set_state_value(v >> 16, v & 0xffff);
}
static void on_pe_save(lv_event_t * e) {
    (void)e;
    int v = (pe_idx << 16) | pe_val, changed = pe_val != pe_start;
    pop_close();
    if (changed) pin_gate(pe_apply, (void *)(intptr_t)v);      /* it was behind the PIN of Settings (Voorkeuren) */
}
static void on_pencil(lv_event_t * e) {
    pe_idx = (int)(intptr_t)lv_event_get_user_data(e);
    int v = preset_temps_get(pe_idx);
    if (v < 500) v = PE_DEFAULT[pe_idx];
    pe_start = pe_val = v;
    lv_obj_t * p = pop_open(460, 250);
    lv_obj_t * t = pop_label(p, preset_name(pe_idx), SF(28), THEME_TEXT_HI);
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, MY(16));
    lv_obj_t * b = pop_btn(p, LV_SYMBOL_MINUS, MX(100), MY(86), THEME_BTN_ACCENT, on_pe_step, -50);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, MX(30), MY(64));
    b = pop_btn(p, LV_SYMBOL_PLUS, MX(100), MY(86), THEME_BTN_ACCENT, on_pe_step, 50);
    lv_obj_align(b, LV_ALIGN_TOP_RIGHT, -MX(30), MY(64));
    pe_lbl = pop_label(p, "", SF(48), THEME_TEXT_HI);
    lv_obj_align(pe_lbl, LV_ALIGN_TOP_MID, 0, MY(84));
    char k[40];
    snprintf(k, sizeof k, tr("Behoud %d.%d\xC2\xB0", "Keep %d.%d\xC2\xB0"), pe_start / 100, (pe_start / 10) % 10);
    pe_keep = pop_btn(p, k, MX(190), MY(56), THEME_BTN_BG, on_pop_close, 0);
    lv_obj_align(pe_keep, LV_ALIGN_BOTTOM_LEFT, MX(30), -MY(22));
    pe_save = pop_btn(p, tr("Opslaan", "Save"), MX(190), MY(56), UI_OK_BG, on_pe_save, 0);
    lv_obj_align(pe_save, LV_ALIGN_BOTTOM_RIGHT, -MX(30), -MY(22));
    pe_paint();
}

/* ---- "Vandaag/morgen als...": another day's program today or tomorrow (thermo_quick.c). One choice at a time. ---- */
static int toon_day_of(int days_ahead) {                 /* 0 = Monday .. 6 = Sunday, as the schedule */
    time_t t = thermo_day_start(days_ahead) + 12 * 3600; struct tm tm; localtime_r(&t, &tm);
    return (tm.tm_wday + 6) % 7;
}
static const char * day_lc(int d) {                      /* "zaterdag" (lower case, for running text) */
    static char b[24];
    snprintf(b, sizeof b, "%s", i18n_day_long((d + 1) % 7));
    if (settings.language != LANG_EN && b[0] >= 'A' && b[0] <= 'Z') b[0] = (char)(b[0] + 32);
    return b;
}
static int day_last = -1;                                 /* the last day chosen: preselected next time (not saved) */
static int dayas_waits(void) { return thermo_dayas_set() && !thermo_dayas_running(); }   /* "morgen als": starts at midnight */
static const char * stop_text(char * o, size_t n) {       /* "stopt om 00:00" / "stopt di 00:00" */
    time_t u = (time_t)settings.dayas_until; struct tm tm; localtime_r(&u, &tm);
    if (u <= thermo_day_start(1)) snprintf(o, n, "%s", tr("stopt om 00:00", "stops at 00:00"));
    else snprintf(o, n, tr("stopt %s 00:00", "stops %s 00:00"), i18n_day_short(tm.tm_wday));
    return o;
}
static void bar_fill(lv_obj_t * strip, lv_coord_t W, int day, int letters);
static lv_obj_t * stand_letter(lv_obj_t * par, int st, const lv_font_t * f);

/* ---- Boost: a temporary +1.0 for an hour (thermo_quick.c) ---- */
static lv_obj_t * boost_bar, * boost_l1, * boost_l2, * boost_tag, * boost_stop, * btn_holiday, * lbl_holiday;
static lv_obj_t * boost_stop_lbl, * btn_day, * day_l1, * day_l2;


static void boost_apply(void * c) {
    (void)c;
    if (thermo_boost_active()) thermo_boost_stop(); else thermo_boost_start();
}
static void holiday_stop_apply(void * c) { (void)c; thermo_holiday_stop(); }
/* Stop on the bar: ends the holiday while one runs (the bar then is the holiday's), else the boost */
static void dayas_stop_apply(void * c) { (void)c; thermo_dayas_stop(); }
static void on_boost_stop(lv_event_t * e)  {
    (void)e;
    pin_gate(thermo_holiday_active() ? holiday_stop_apply : thermo_dayas_running() ? dayas_stop_apply : boost_apply, NULL);
}
static void on_boost(lv_event_t * e) {
    (void)e;
    if (thermo_holiday_active() || thermo_dayas_running() || thermo_boost_active()) return;   /* those hold the thermostat; Stop stops */
    pin_gate(boost_apply, NULL);                                        /* starts; the bar then says what happens */
}

static void paint_quick(void) {
    int boost = thermo_boost_active(), hol = thermo_holiday_active();
    if (hol) {          /* boost is not possible in a holiday: the bar says the holiday runs and has the Stop button */
        struct tm tm; time_t u = (time_t)settings.holiday_until; localtime_r(&u, &tm);
        ui_label_set_text_fmt(boost_l1, tr("Vakantie tot %d %s %02d:%02d", "Holiday until %d %s %02d:%02d"), tm.tm_mday, i18n_month_long(tm.tm_mon), tm.tm_hour, tm.tm_min);
        ui_label_set_text(boost_l2, tr("Daarna weer het weekschema", "Then the week schedule again"));
        ui_obj_add_flag(boost_tag, LV_OBJ_FLAG_HIDDEN);
        ui_obj_clear_flag(boost_stop, LV_OBJ_FLAG_HIDDEN);
        ui_obj_set_style_text_color(boost_l1, lv_color_hex(TH_ON_AMBER), 0);
        ui_obj_set_style_text_color(boost_l2, lv_color_hex(TH_ON_AMBER2), 0);
        ui_obj_set_style_bg_color(boost_bar, lv_color_hex(UI_AMBER_BG), 0);
        ui_obj_set_style_border_width(boost_bar, 2, 0);
    } else if (thermo_dayas_running()) {      /* "vandaag als": the bar says so and has the Stop button; no boost meanwhile */
        char st[40];
        ui_label_set_text_fmt(boost_l1, tr("Vandaag als %s", "Today as %s"), day_lc(thermo_dayas_day()));
        ui_label_set_text_fmt(boost_l2, "%s%s", thermo_dayas_tomorrow() ? tr("en morgen ook, ", "and tomorrow, ") : "", stop_text(st, sizeof st));
        ui_obj_add_flag(boost_tag, LV_OBJ_FLAG_HIDDEN);
        ui_obj_clear_flag(boost_stop, LV_OBJ_FLAG_HIDDEN);
        ui_obj_set_style_text_color(boost_l1, lv_color_hex(TH_ON_AMBER), 0);
        ui_obj_set_style_text_color(boost_l2, lv_color_hex(TH_ON_AMBER2), 0);
        ui_obj_set_style_bg_color(boost_bar, lv_color_hex(UI_AMBER_BG), 0);
        ui_obj_set_style_border_width(boost_bar, 2, 0);
    } else if (boost) {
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
        ui_obj_set_style_text_color(boost_l1, lv_color_hex(TH_ON_AMBER), 0);
        ui_obj_set_style_text_color(boost_l2, lv_color_hex(TH_ON_AMBER2), 0);
        ui_obj_set_style_bg_color(boost_bar, lv_color_hex(UI_AMBER_BG), 0);
        ui_obj_set_style_border_width(boost_bar, 2, 0);
    } else {
        ui_label_set_text(boost_l1, tr("Boost +1.0\xC2\xB0 voor 1 uur", "Boost +1.0\xC2\xB0 for 1 hour"));
        ui_label_set_text(boost_l2, hol ? tr("Niet tijdens de vakantie", "Not during the holiday")
                                        : tr("Tik om te starten, stopt na 1 uur", "Tap to start, ends after 1 hour"));
        ui_obj_clear_flag(boost_tag, LV_OBJ_FLAG_HIDDEN);
        ui_obj_add_flag(boost_stop, LV_OBJ_FLAG_HIDDEN);
        ui_obj_set_style_text_color(boost_l1, lv_color_hex(hol ? THEME_TEXT_MUTED : THEME_TEXT_HI), 0);
        ui_obj_set_style_text_color(boost_l2, lv_color_hex(THEME_TEXT_DIM), 0);
        ui_obj_set_style_bg_color(boost_bar, lv_color_hex(THEME_CARD_BG), 0);
        ui_obj_set_style_border_width(boost_bar, 0, 0);
    }
    /* the chip opens the vacation page: to start a holiday, or (while one runs) to change it; Stop is on the bar above */
    ui_label_set_text(lbl_holiday, hol ? tr("Vakantie wijzigen...", "Change holiday...") : tr("Vakantie...", "Holiday..."));

    /* the day chip: amber with its status while "morgen als" waits; grey while it cannot be used or "vandaag als" runs */
    int run = thermo_dayas_running(), set = thermo_dayas_set(), usable = thermo_dayas_usable();
    uint32_t bg = TH_IDLE, c1 = THEME_TEXT_HI; int two = 0, click = usable && !run;
    char l1[48] = "", l2[48] = "";
    if (run)         { snprintf(l1, sizeof l1, "%s", tr("Dag wijzigen...", "Change day...")); bg = THEME_ROW_BG; c1 = THEME_TEXT_MUTED; }
    else if (set)    { snprintf(l1, sizeof l1, tr("Morgen als %s", "Tomorrow as %s"), day_lc(thermo_dayas_day())); stop_text(l2, sizeof l2);
                       bg = UI_AMBER_BG; c1 = TH_ON_AMBER; two = 1; }
    else             { snprintf(l1, sizeof l1, "%s", tr("Vandaag/morgen als...", "Today/tomorrow as...")); if (!usable) { bg = THEME_ROW_BG; c1 = THEME_TEXT_MUTED; } }
    static char last_sig[100]; static lv_obj_t * last_btn; char sig[100];
    snprintf(sig, sizeof sig, "%s|%s|%d|%u|%d", l1, l2, click, (unsigned)bg, settings.home_light_mode);
    if (!strcmp(sig, last_sig) && btn_day == last_btn) return;
    snprintf(last_sig, sizeof last_sig, "%s", sig); last_btn = btn_day;
    ui_label_set_text(day_l1, l1);
    ui_label_set_text(day_l2, l2);
    ui_obj_set_style_text_font(day_l1, SF(two ? 16 : 17), 0);
    lv_obj_align(day_l1, LV_ALIGN_CENTER, 0, two ? -MY(9) : 0);
    lv_obj_align(day_l2, LV_ALIGN_CENTER, 0, MY(9));
    if (two) ui_obj_clear_flag(day_l2, LV_OBJ_FLAG_HIDDEN); else ui_obj_add_flag(day_l2, LV_OBJ_FLAG_HIDDEN);
    ui_obj_set_style_bg_color(btn_day, lv_color_hex(bg), 0);
    ui_obj_set_style_border_color(btn_day, lv_color_hex(UI_AMBER), 0);
    ui_obj_set_style_border_width(btn_day, two ? 1 : 0, 0);
    ui_obj_set_style_text_color(day_l1, lv_color_hex(c1), 0);
    if (click) ui_obj_add_flag(btn_day, LV_OBJ_FLAG_CLICKABLE); else ui_obj_clear_flag(btn_day, LV_OBJ_FLAG_CLICKABLE);
}

/* ---- the day popup "Dagprogramma": a segment (today / tomorrow / both), the seven days with their bar, Terug / Opslaan ---- */
static int dp_tab, dp_sel;                          /* DAYAS_xxx; the chosen day (0 = Monday) or -1 */
static lv_obj_t * dp_seg[3], * dp_row[7], * dp_name[7], * dp_own_txt[7], * dp_bar[7], * dp_note, * dp_save;
#define DP_BAR_X 176                                /* the bars of the rows, in mock px */
static int dp_own(void) { return dp_tab == DAYAS_BOTH ? -1 : toon_day_of(dp_tab); }   /* both: two days, so no row is "this day itself" */
static int dp_default(void) { int own = dp_own(); return (day_last >= 0 && day_last != own) ? day_last : (own == 5 ? 6 : 5); }

static void dp_paint(void) {
    int own = dp_own(), set = thermo_dayas_set();
    for (int t = 0; t < 3; t++) {
        int on = t == dp_tab;
        lv_obj_set_style_bg_color(dp_seg[t], lv_color_hex(on ? TH_SELECTED : TH_IDLE), 0);
        lv_obj_set_style_border_width(dp_seg[t], on ? 2 : 0, 0);
        lv_obj_set_style_text_color(lv_obj_get_child(dp_seg[t], 0), lv_color_hex(on ? 0xffffff : THEME_TEXT_HI), 0);
    }
    for (int i = 0; i < 7; i++) {
        int grey = (i == own && !set), on = (i == dp_sel);
        char nm[40];
        snprintf(nm, sizeof nm, "%s%s", i18n_day_long((i + 1) % 7), (i == own && set) ? tr(" (gewoon)", " (usual)") : "");
        lv_label_set_text(dp_name[i], nm);
        lv_obj_set_style_text_color(dp_name[i], lv_color_hex(grey ? THEME_TEXT_MUTED : (on ? 0xffffff : THEME_TEXT_HI)), 0);
        lv_obj_set_style_bg_color(dp_row[i], lv_color_hex(grey ? THEME_ROW_BG : on ? TH_SELECTED : TH_IDLE), 0);
        lv_obj_set_style_border_width(dp_row[i], on ? 2 : 0, 0);
        if (grey) { lv_obj_clear_flag(dp_row[i], LV_OBJ_FLAG_CLICKABLE); lv_obj_add_flag(dp_bar[i], LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(dp_own_txt[i], LV_OBJ_FLAG_HIDDEN); }
        else      { lv_obj_add_flag(dp_row[i], LV_OBJ_FLAG_CLICKABLE); lv_obj_clear_flag(dp_bar[i], LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(dp_own_txt[i], LV_OBJ_FLAG_HIDDEN); }
    }
    char n[96], st[40];
    if (dp_sel < 0) n[0] = 0;
    else if (dp_tab == DAYAS_BOTH) snprintf(n, sizeof n, tr("Vandaag en morgen volgen %s. Stopt %s 00:00.", "Today and tomorrow follow %s. Stops %s 00:00."), day_lc(dp_sel), i18n_day_short((toon_day_of(2) + 1) % 7));
    else if (dp_sel == own) snprintf(n, sizeof n, tr("%s volgt %s, het gewone programma.", "%s follows %s, the usual program."), dp_tab ? tr("Morgen", "Tomorrow") : tr("Vandaag", "Today"), day_lc(own));
    else snprintf(n, sizeof n, tr("%s volgt %s. Stopt %s.", "%s follows %s. Stops %s."), dp_tab ? tr("Morgen", "Tomorrow") : tr("Vandaag", "Today"), day_lc(dp_sel),
                  dp_tab ? ((void)snprintf(st, sizeof st, "%s 00:00", i18n_day_short((own + 2) % 7)), st) : tr("om 00:00", "at 00:00"));
    lv_label_set_text(dp_note, n);
    int ok = dp_sel >= 0 && !(dp_sel == own && !set);
    lv_obj_set_style_bg_color(dp_save, lv_color_hex(ok ? UI_OK_BG : THEME_BTN_BG), 0);
    lv_obj_set_style_opa(dp_save, ok ? LV_OPA_COVER : LV_OPA_40, 0);
    if (ok) lv_obj_add_flag(dp_save, LV_OBJ_FLAG_CLICKABLE); else lv_obj_clear_flag(dp_save, LV_OBJ_FLAG_CLICKABLE);
}
static void on_dp_tab(lv_event_t * e) {
    dp_tab = (int)(intptr_t)lv_event_get_user_data(e);
    if (dp_sel < 0 || (dp_sel == dp_own() && !thermo_dayas_set())) dp_sel = dp_default();
    dp_paint();
}
static void on_dp_row(lv_event_t * e) { dp_sel = (int)(intptr_t)lv_event_get_user_data(e); dp_paint(); }
static void dp_apply(void * c) {
    int v = (int)(intptr_t)c, tab = v >> 4 & 3, sel = v & 15;
    if (thermo_dayas_set()) thermo_dayas_stop();          /* one choice at a time: this one replaces the other */
    if (!(v & 0x100)) {
        day_last = sel;
        thermo_dayas_start(sel, tab);
    }
    paint_quick();
}
static void on_dp_save(lv_event_t * e) {
    (void)e;
    int own = dp_own(), stop = (dp_sel == own);             /* the own day = the usual program: Opslaan switches the choice off */
    int v = (dp_tab << 4) | dp_sel | (stop ? 0x100 : 0);
    pop_close();
    pin_gate(dp_apply, (void *)(intptr_t)v);
}
static void on_day_open(lv_event_t * e) {
    (void)e;
    if (!thermo_dayas_usable() || thermo_dayas_running()) return;
    if (schedule_count == 0) schedule_load();
    dp_tab = DAYAS_TOMORROW;             /* what waits is always "morgen als"; while today's runs the button is off */
    dp_sel = dayas_waits() ? thermo_dayas_day() : dp_default();
    if (dp_sel == dp_own() && !thermo_dayas_set()) dp_sel = dp_default();
    lv_obj_t * p = pop_open(580, 472);
    lv_obj_t * t = pop_label(p, tr("Dagprogramma", "Day program"), SF(22), THEME_TEXT_HI);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, MX(24), MY(20));
    const char * lb[3] = { tr("Vandaag", "Today"), tr("Morgen", "Tomorrow"), tr("Vandaag en morgen", "Today and tomorrow") };
    static const int seg_x[3] = { 180, 282, 384 }, seg_w[3] = { 94, 94, 172 };
    for (int i = 0; i < 3; i++) {
        dp_seg[i] = pop_btn(p, lb[i], MX(seg_w[i]), MY(42), TH_IDLE, on_dp_tab, i);
        lv_obj_set_style_border_color(dp_seg[i], lv_color_hex(0xffffff), 0);
        lv_obj_set_style_text_font(lv_obj_get_child(dp_seg[i], 0), SF(14), 0);
        lv_obj_set_pos(dp_seg[i], MX(seg_x[i]), MY(8));
    }
    for (int i = 0; i < 7; i++) {
        dp_row[i] = lv_btn_create(p);
        lv_obj_set_size(dp_row[i], MX(532), MY(37));
        lv_obj_set_pos(dp_row[i], MX(24), MY(60 + i * 40));
        lv_obj_set_style_radius(dp_row[i], 10, 0);
        lv_obj_set_style_shadow_width(dp_row[i], 0, 0);
        lv_obj_set_style_border_color(dp_row[i], lv_color_hex(0xffffff), 0);
        lv_obj_add_event_cb(dp_row[i], on_dp_row, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        dp_name[i] = pop_label(dp_row[i], "", SF(16), THEME_TEXT_HI);
        lv_obj_align(dp_name[i], LV_ALIGN_LEFT_MID, MX(6), 0);
        dp_own_txt[i] = pop_label(dp_row[i], tr("is deze dag zelf", "this day itself"), SF(12), THEME_TEXT_MUTED);
        lv_obj_align(dp_own_txt[i], LV_ALIGN_LEFT_MID, MX(DP_BAR_X), 0);
        dp_bar[i] = lv_obj_create(dp_row[i]);
        lv_obj_remove_style_all(dp_bar[i]);
        lv_obj_set_size(dp_bar[i], MX(320), MY(22));
        lv_obj_align(dp_bar[i], LV_ALIGN_LEFT_MID, MX(DP_BAR_X), 0);
        lv_obj_clear_flag(dp_bar[i], LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_style_outline_width(dp_bar[i], 1, 0);         /* Slapen is nearly the blue of a chosen row */
        lv_obj_set_style_outline_color(dp_bar[i], lv_color_hex(0x101820), 0);
        lv_obj_set_style_outline_opa(dp_bar[i], LV_OPA_60, 0);
        lv_obj_add_flag(dp_bar[i], LV_OBJ_FLAG_EVENT_BUBBLE);
        bar_fill(dp_bar[i], MX(320), i, 1);
    }
    /* what the letters and colours are */
    lv_obj_t * leg = lv_obj_create(p);
    lv_obj_remove_style_all(leg);
    lv_obj_set_size(leg, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(leg, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(leg, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(leg, MX(6), 0);
    lv_obj_clear_flag(leg, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    for (int i = 0; i < 4; i++) {
        lv_obj_t * c = lv_obj_create(leg);
        lv_obj_remove_style_all(c);
        lv_obj_set_size(c, MX(20), MY(18));
        lv_obj_set_style_bg_color(c, lv_color_hex(schedule_state_color(i)), 0);
        lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(c, 3, 0);
        lv_obj_clear_flag(c, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        stand_letter(c, i, SF(14));
        lv_obj_t * nm = pop_label(leg, preset_name(i), SF(14), THEME_TEXT_HI);
        lv_obj_set_style_pad_right(nm, i < 3 ? MX(16) : 0, 0);
    }
    lv_obj_align(leg, LV_ALIGN_TOP_RIGHT, -MX(40), MY(342));
    dp_note = pop_label(p, "", SF(14), THEME_TEXT_DIM);
    lv_obj_align(dp_note, LV_ALIGN_TOP_LEFT, MX(24), MY(367));
    lv_obj_t * b = pop_btn(p, tr("Terug", "Back"), MX(250), MY(50), THEME_BTN_BG, on_pop_close, 0);
    lv_obj_set_pos(b, MX(24), MY(392));
    dp_save = pop_btn(p, tr("Opslaan", "Save"), MX(250), MY(50), UI_OK_BG, on_dp_save, 0);
    lv_obj_set_pos(dp_save, MX(306), MY(392));
    dp_paint();
}

/* ---------------------------------------------------------------- week schedule card */
/* 8 x 8 alpha map, diagonal stripes: tiled over the day bar while Handmatig holds the temperature */
#define HATCH_ROW(n) { ((n) % 8) < 2 ? 255 : 0, ((n + 1) % 8) < 2 ? 255 : 0, ((n + 2) % 8) < 2 ? 255 : 0, ((n + 3) % 8) < 2 ? 255 : 0, \
                       ((n + 4) % 8) < 2 ? 255 : 0, ((n + 5) % 8) < 2 ? 255 : 0, ((n + 6) % 8) < 2 ? 255 : 0, ((n + 7) % 8) < 2 ? 255 : 0 }
static const uint8_t hatch_map[8][8] = { HATCH_ROW(0), HATCH_ROW(7), HATCH_ROW(6), HATCH_ROW(5), HATCH_ROW(4), HATCH_ROW(3), HATCH_ROW(2), HATCH_ROW(1) };
static const lv_img_dsc_t hatch_dsc = {
    .header = { .cf = LV_IMG_CF_ALPHA_8BIT, .always_zero = 0, .reserved = 0, .w = 8, .h = 8 },
    .data_size = 64, .data = (const uint8_t *)hatch_map,
};

/* One day of the week program as coloured blocks on `strip` (W px wide); also the day rows of the popup. */
/* letters: the first letter of the stand in each block that has room for it, so the bar can be read without telling
 * the colours apart (C T S W, in English C H S A; the popup has the names under the bars). */
static uint32_t on_stand_color(int st) {                  /* black or white, whichever reads best on it */
    uint32_t c = schedule_state_color(st);
    return ((c >> 16 & 255) * 299 + (c >> 8 & 255) * 587 + (c & 255) * 114) / 1000 > 150 ? 0x101820 : 0xffffff;
}
static lv_obj_t * stand_letter(lv_obj_t * par, int st, const lv_font_t * f) {
    char b[2] = { preset_name(st)[0], 0 };
    lv_obj_t * l = lv_label_create(par);
    lv_label_set_text(l, b);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(on_stand_color(st)), 0);
    lv_obj_center(l);
    return l;
}
static void bar_fill(lv_obj_t * strip, lv_coord_t W, int day, int letters) {
    lv_obj_t * track = lv_obj_create(strip);
    lv_obj_remove_style_all(track);
    lv_obj_set_size(track, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(track, lv_color_hex(THEME_ROW_BG), 0);
    lv_obj_set_style_bg_opa(track, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(track, 3, 0);
    lv_obj_clear_flag(track, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(track, LV_OBJ_FLAG_EVENT_BUBBLE);
    int t0 = day * 1440, t1 = t0 + 1440, week = 7 * 1440;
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
            lv_obj_t * seg = lv_obj_create(strip);
            lv_obj_remove_style_all(seg);
            lv_obj_set_pos(seg, W * (a - t0) / 1440, 0);
            lv_obj_set_size(seg, W * (b - a) / 1440 + 1, LV_PCT(100));
            lv_obj_set_style_bg_color(seg, lv_color_hex(schedule_state_color(e->target_state)), 0);
            lv_obj_set_style_bg_opa(seg, LV_OPA_COVER, 0);
            lv_obj_clear_flag(seg, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_add_flag(seg, LV_OBJ_FLAG_EVENT_BUBBLE);
            if (letters && e->target_state >= 0 && e->target_state <= 3) {
                const lv_font_t * f[2] = { SF(14), SF(12) };
                char c = preset_name(e->target_state)[0];
                for (int k = 0; k < 2; k++)
                    if (lv_font_get_glyph_width(f[k], (uint32_t)c, 0) <= W * (b - a) / 1440 - 1) { stand_letter(seg, e->target_state, f[k]); break; }
            }
        }
    }
}

#define WK_W MX(212)                                     /* the two day bars of the card */
static lv_obj_t * wk_strip2, * wk_lab1, * wk_lab2;
static int wk_a = -1, wk_b = -1;                         /* the days the two bars show (0 = Monday) */

static void wk_build(void) {
    lv_obj_t * st[2] = { wk_strip, wk_strip2 };
    int day[2] = { wk_a, wk_b };
    for (int k = 0; k < 2; k++) {
        lv_obj_clean(st[k]);
        bar_fill(st[k], WK_W, day[k], 0);
        wk_dim[k] = lv_obj_create(st[k]);                /* Handmatig / holiday: the bar is dimmed and striped (shown by wk_update) */
        lv_obj_remove_style_all(wk_dim[k]);
        lv_obj_set_size(wk_dim[k], LV_PCT(100), LV_PCT(100));
        lv_obj_set_style_bg_color(wk_dim[k], lv_color_hex(THEME_BTN_ACCENT), 0);
        lv_obj_set_style_bg_opa(wk_dim[k], LV_OPA_70, 0);
        lv_obj_set_style_radius(wk_dim[k], 3, 0);
        lv_obj_clear_flag(wk_dim[k], LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(wk_dim[k], LV_OBJ_FLAG_HIDDEN);
        wk_hatch[k] = lv_obj_create(st[k]);
        lv_obj_remove_style_all(wk_hatch[k]);
        lv_obj_set_size(wk_hatch[k], LV_PCT(100), LV_PCT(100));
        lv_obj_set_style_bg_opa(wk_hatch[k], LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_img_src(wk_hatch[k], &hatch_dsc, 0);
        lv_obj_set_style_bg_img_tiled(wk_hatch[k], true, 0);
        lv_obj_set_style_bg_img_recolor(wk_hatch[k], lv_color_black(), 0);
        lv_obj_set_style_bg_img_recolor_opa(wk_hatch[k], LV_OPA_COVER, 0);
        lv_obj_set_style_bg_img_opa(wk_hatch[k], LV_OPA_40, 0);
        lv_obj_clear_flag(wk_hatch[k], LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(wk_hatch[k], LV_OBJ_FLAG_HIDDEN);
    }
    wk_now = lv_obj_create(wk_strip);                    /* the white line at "now", on today's bar */
    lv_obj_remove_style_all(wk_now);
    lv_obj_set_size(wk_now, 3, MY(16));
    lv_obj_set_style_bg_color(wk_now, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_bg_opa(wk_now, LV_OPA_COVER, 0);
    lv_obj_clear_flag(wk_now, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    wk_minute = -1;
}

/* The next switch point after now: "Om 23:00 op Slapen", "Morgen om 07:00 op Thuis", "Ma om 07:00 op ...". A day that
 * follows another one ("vandaag/morgen als") counts with that day's program. */
static const char * next_switch_text(char * out, size_t n, const struct tm * tn) {
    if (schedule_count <= 0) { snprintf(out, n, "%s", tr("Nog geen weekschema", "No week schedule yet")); return out; }
    int today = (tn->tm_wday + 6) % 7, nowm = tn->tm_hour * 60 + tn->tm_min, run = thermo_dayas_running(), tom = thermo_dayas_tomorrow();
        for (int d = 0; d <= 7; d++) {
        int day = (d == 0 && run) || (d == 1 && tom) ? thermo_dayas_day() : (today + d) % 7, best = 1441, bi = -1;
        for (int i = 0; i < schedule_count; i++) {
            const schedule_entry_t * e = &schedule_entries[i];
            int m = e->start_hour * 60 + e->start_min;
            if (e->start_day == day && (d > 0 || m > nowm) && m < best) { best = m; bi = i; }
        }
        if (bi < 0) {
            /* "vandaag als" has no switch left: at midnight the usual program is back */
            if (d == 0 && run && !tom) { snprintf(out, n, "%s", tr("Om 00:00 weer het weekschema", "At 00:00 the week schedule again")); return out; }
            continue;
        }
        char dt[24];
        if (d == 0)      snprintf(dt, sizeof dt, "%s", tr("Om", "At"));
        else if (d == 1) snprintf(dt, sizeof dt, "%s", tr("Morgen om", "Tomorrow at"));
        else             snprintf(dt, sizeof dt, "%s %s", schedule_day_short((today + d) % 7), tr("om", "at"));
        snprintf(out, n, tr("%s %02d:%02d op %s", "%s %02d:%02d to %s"), dt, best / 60, best % 60, preset_name(schedule_entries[bi].target_state));
        return out;
    }
    out[0] = 0;
    return out;
}

/* The stand the week program gives at time t (-1 without a program). */
static int stand_at(time_t t) {
    struct tm tt; localtime_r(&t, &tt);
    int m = ((tt.tm_wday + 6) % 7) * 1440 + tt.tm_hour * 60 + tt.tm_min, week = 7 * 1440;
    for (int i = 0; i < schedule_count; i++) {
        const schedule_entry_t * e = &schedule_entries[i];
        int a = e->start_day * 1440 + e->start_hour * 60 + e->start_min;
        int b = e->end_day * 1440 + e->end_hour * 60 + e->end_min;
        if (b <= a) b += week;
        if ((m >= a && m < b) || (m + week >= a && m + week < b)) return e->target_state;
    }
    return -1;
}

static void wk_stripes(int on) {
    for (int k = 0; k < 2; k++) {
        if (on) { ui_obj_clear_flag(wk_dim[k], LV_OBJ_FLAG_HIDDEN); ui_obj_clear_flag(wk_hatch[k], LV_OBJ_FLAG_HIDDEN); }
        else    { ui_obj_add_flag(wk_dim[k], LV_OBJ_FLAG_HIDDEN);   ui_obj_add_flag(wk_hatch[k], LV_OBJ_FLAG_HIDDEN); }
    }
}
static void wk_update(int manual, int holiday) {
    time_t now = time(NULL); struct tm tm; localtime_r(&now, &tm);
    int today = (tm.tm_wday + 6) % 7, sr = thermo_dayas_running(), st = thermo_dayas_tomorrow();
    int a = sr ? thermo_dayas_day() : today, b = st ? thermo_dayas_day() : (today + 1) % 7;
    unsigned sig = schedule_signature();
    static int wk_on = 0;
    if (sig != wk_sig || tm.tm_yday != wk_day || a != wk_a || b != wk_b || (sr | st << 1) != wk_on) {
        wk_sig = sig; wk_day = tm.tm_yday; wk_a = a; wk_b = b; wk_on = sr | st << 1; wk_build();
        /* an amber frame on the bar that follows another day */
        lv_obj_t * o[2] = { wk_strip, wk_strip2 }; int on[2] = { sr, st };
        lv_obj_t * lab[2] = { wk_lab1, wk_lab2 };
        for (int k = 0; k < 2; k++) {
            char lt[24];     /* the label of a bar that follows another day says which: "morgen za" */
            if (on[k]) snprintf(lt, sizeof lt, "%s %s", k ? tr("morgen", "tmrw") : tr("vandaag", "today"), i18n_day_short((thermo_dayas_day() + 1) % 7));
            else       snprintf(lt, sizeof lt, "%s", k ? tr("morgen", "tomorrow") : tr("vandaag", "today"));
            lv_label_set_text(lab[k], lt);
            lv_obj_set_style_border_width(o[k], on[k] ? 1 : 0, 0);
            lv_obj_set_style_text_color(lab[k], lv_color_hex(on[k] ? UI_AMBER : THEME_TEXT_HI), 0);
        }
    }
    int min = tm.tm_hour * 60 + tm.tm_min;
    if (min != wk_minute && wk_now) {
        wk_minute = min;
        lv_obj_set_pos(wk_now, WK_W * min / 1440 - 1, -MY(3));
    }
    /* A holiday: the schedule waits until the return time: the card says what it gives then ("7 januari 17:00 op Comfort") */
    if (holiday) {
        time_t u = (time_t)settings.holiday_until; struct tm th; localtime_r(&u, &th);
        int stn = stand_at(u);
        char nx[64];
        snprintf(nx, sizeof nx, tr("%d %s %02d:%02d op %s", "%d %s %02d:%02d to %s"), th.tm_mday, i18n_month_long(th.tm_mon), th.tm_hour, th.tm_min,
                 stn >= 0 ? preset_name(stn) : tr("het schema", "the schedule"));
        ui_label_set_text(wk_title, tr("WEEKSCHEMA UIT", "WEEK SCHEDULE OFF"));
        ui_obj_add_flag(wk_man, LV_OBJ_FLAG_HIDDEN);
        ui_label_set_text(wk_next, nx);
        ui_obj_set_style_text_opa(wk_next, LV_OPA_COVER, 0);
        wk_stripes(1);
    } else
    /* Handmatig holds the temperature, so no "next switch": the card says the schedule waits */
    if (manual) {
        ui_label_set_text(wk_title, tr("WEEKSCHEMA UIT", "WEEK SCHEDULE OFF"));
        ui_obj_clear_flag(wk_man, LV_OBJ_FLAG_HIDDEN);
        ui_label_set_text(wk_next, tr(" aan, het schema wacht", " is on, the schedule waits"));
        ui_obj_set_style_text_opa(wk_next, LV_OPA_80, 0);
        wk_stripes(1);
    } else {
        char nx[64];
        ui_label_set_text(wk_title, tr("WEEKSCHEMA", "WEEK SCHEDULE"));
        ui_obj_add_flag(wk_man, LV_OBJ_FLAG_HIDDEN);
        ui_label_set_text(wk_next, next_switch_text(nx, sizeof nx, &tm));
        ui_obj_set_style_text_opa(wk_next, LV_OPA_COVER, 0);
        wk_stripes(0);
    }
}

/* ---------------------------------------------------------------- refresh */
static void th_header_time(void) {
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    long now_min = (long)(now / 60);
    if (now_min == th_hdr_min || pop_modal) return;         /* not over a popup */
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
    thermo_ring_update(th_ring);
    rt_hvac_banner_sync(rt_hvac);

    /* the mode: on the schedule (also during a +/- override, which ends at the next switch point) or manual */
    int temp_origin = boxtalk_temp_override_origin();
    int ps = toon_state.program_state;
    int on_schedule = (ps == 1 || ps == 2 || ps == 3 || ps == 8) || (temp_origin >= 0);
    int preset = (toon_state.active_state >= 0 && toon_state.active_state <= 3) ? toon_state.active_state : temp_origin;
    /* While a holiday runs Programma, Handmatig and the stands are grey and take no tap: stop the holiday first. The pencils stay. */
    int hol = thermo_holiday_active() || thermo_dayas_running();          /* both lock the controls (the holiday has its own bar text) */
    thermo_ring_set_locked(th_ring, thermo_dayas_running());
    for (int i = 0; i < 2; i++) {
        int act = !hol && i == (on_schedule ? 0 : 1);
        ui_obj_set_style_border_width(btn_mode[i], act ? 2 : 0, 0);
        ui_obj_set_style_bg_color(btn_mode[i], lv_color_hex(act ? TH_SELECTED : hol ? THEME_ROW_BG : TH_IDLE), 0);
        ui_obj_set_style_text_color(lv_obj_get_child(btn_mode[i], 0), lv_color_hex(act ? 0xffffff : hol ? THEME_TEXT_MUTED : TH_TEXT_IDLE), 0);
        if (hol) ui_obj_clear_flag(btn_mode[i], LV_OBJ_FLAG_CLICKABLE); else ui_obj_add_flag(btn_mode[i], LV_OBJ_FLAG_CLICKABLE);
    }
    /* The stands take a tap in Handmatig too: the Toon then holds that stand's temperature without the schedule
     * (thermostat_set_manual_preset). The pencil of each stand edits its temperature in either mode. */
    for (int i = 0; i < 4; i++) {
        int act = !hol && i == preset;
        ui_obj_set_style_border_width(row_btn[i], act ? 2 : 0, 0);
        ui_obj_set_style_bg_color(row_btn[i], lv_color_hex(act ? TH_SELECTED : hol ? THEME_ROW_BG : TH_IDLE), 0);
        lv_obj_t * nm = lv_obj_get_child(row_btn[i], 1);
        ui_obj_set_style_text_color(nm, lv_color_hex(act ? 0xffffff : hol ? THEME_TEXT_MUTED : (settings.home_light_mode ? 0x1e2838 : THEME_TEXT_HI)), 0);
        ui_obj_set_style_text_color(row_temp[i], lv_color_hex(act ? 0xffffff : hol ? THEME_TEXT_MUTED : TH_TEXT_IDLE), 0);
        if (hol) ui_obj_clear_flag(row_btn[i], LV_OBJ_FLAG_CLICKABLE); else ui_obj_add_flag(row_btn[i], LV_OBJ_FLAG_CLICKABLE);
        int v = preset_temps_get(i);
        if (v >= 500) ui_label_set_text_fmt(row_temp[i], "%d.%d\xC2\xB0", v / 100, (v / 10) % 10);
        else          ui_label_set_text(row_temp[i], "--");
    }
    paint_quick();
    wk_update(!on_schedule, thermo_holiday_active());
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
    btn_boiler = ui_page_add_button(&th_pg, tr("Ketel...", "Boiler..."), on_open_boiler, NULL);   /* next to the X */

    /* ring: left, under the header */
    int d = MY(290);                                         /* the ring: as large as the space under it allows */
    th_ring = thermo_ring_create(scr_root, d, 0, NULL);      /* a little larger than the ring: the knob stays whole */
    if (th_ring) lv_obj_set_pos(th_ring, MX(250) - lv_obj_get_width(th_ring) / 2, MY(62) + d / 2 - lv_obj_get_height(th_ring) / 2);

    /* right card: mode buttons and the four stands */
    card_obj(scr_root, 462, 64, 314, 286, THEME_CARD_BG);       /* higher: room for the week schedule card */
    static const char * mode_nl[2] = { "Programma", "Handmatig" };
    static const char * mode_en[2] = { "Programme", "Manual" };
    for (int i = 0; i < 2; i++) {
        btn_mode[i] = flat_btn(scr_root, 474 + i * 149, 74, 141, 42, TH_IDLE, on_program_tap, i == 0 ? -2 : -1);   /* the right one ends where the rows end (x 764) */
        btn_text(btn_mode[i], settings.language == LANG_EN ? mode_en[i] : mode_nl[i], THEME_TEXT_HI);
    }
    for (int i = 0; i < 4; i++) {
        int y = 124 + i * 56;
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
    lv_obj_t * wk = card_obj(scr_root, 462, 356, 314, 102, THEME_BTN_ACCENT);
    wk_title = lv_label_create(wk);
    lv_label_set_text(wk_title, tr("WEEKSCHEMA", "WEEK SCHEDULE"));
    lv_obj_set_style_text_font(wk_title, SF(12), 0);
    lv_obj_set_style_text_color(wk_title, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_align(wk_title, LV_ALIGN_TOP_LEFT, MX(14), MY(17));
    lv_obj_t ** strips[2] = { &wk_strip, &wk_strip2 }; lv_obj_t ** labs[2] = { &wk_lab1, &wk_lab2 };
    for (int k = 0; k < 2; k++) {                        /* two day bars: today and tomorrow */
        lv_obj_t * lb = lv_label_create(wk);
        lv_label_set_text(lb, k ? tr("morgen", "tomorrow") : tr("vandaag", "today"));
        lv_obj_set_style_text_font(lb, SF(12), 0);
        lv_obj_set_style_text_color(lb, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_align(lb, LV_ALIGN_TOP_LEFT, MX(14), MY(44 + k * 15));
        *labs[k] = lb;
        lv_obj_t * so = lv_obj_create(wk);
        lv_obj_remove_style_all(so);
        lv_obj_set_size(so, WK_W, MY(10));
        lv_obj_align(so, LV_ALIGN_TOP_LEFT, MX(88), MY(50 + k * 15));
        lv_obj_set_style_border_color(so, lv_color_hex(UI_AMBER), 0);
        lv_obj_set_style_border_opa(so, LV_OPA_COVER, 0);
        lv_obj_set_style_border_post(so, true, 0);
        lv_obj_set_style_radius(so, 3, 0);
        lv_obj_clear_flag(so, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        *strips[k] = so;
    }
    wk_now = NULL; wk_a = wk_b = -1;
    lv_obj_t * wr = lv_obj_create(wk);                   /* the line under the bar: [Handmatig] + text */
    lv_obj_remove_style_all(wr);
    lv_obj_set_size(wr, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(wr, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(wr, 0, 0);
    lv_obj_clear_flag(wr, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_align(wr, LV_ALIGN_BOTTOM_LEFT, MX(14), -MY(7));
    wk_man = lv_label_create(wr);
    lv_label_set_text(wk_man, tr("Handmatig", "Manual"));
    lv_obj_set_style_text_font(wk_man, SF(14), 0);
    lv_obj_set_style_text_color(wk_man, lv_color_hex(UI_AMBER), 0);
    lv_obj_add_flag(wk_man, LV_OBJ_FLAG_HIDDEN);
    wk_next = lv_label_create(wr);
    lv_label_set_text(wk_next, "");
    lv_obj_set_style_text_font(wk_next, SF(14), 0);
    lv_label_set_long_mode(wk_next, LV_LABEL_LONG_DOT);              /* never over the card's edge, whatever the text */
    lv_obj_set_style_max_width(wk_next, MX(286), 0);
    lv_obj_set_style_text_color(wk_next, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_t * wb = lv_btn_create(wk);
    lv_obj_set_size(wb, MX(116), MY(34));
    lv_obj_align(wb, LV_ALIGN_TOP_RIGHT, -MX(12), MY(8));        /* its right edge on the rows' right edge (x 764) */
    lv_obj_set_ext_click_area(wb, 6);
    lv_obj_set_style_radius(wb, 10, 0);
    lv_obj_set_style_shadow_width(wb, 0, 0);
    lv_obj_set_style_bg_color(wb, lv_color_hex(0x3377ccu), 0);
    lv_obj_add_event_cb(wb, on_open_schedule, LV_EVENT_CLICKED, NULL);
    lv_obj_t * wl = lv_label_create(wb);
    lv_label_set_text(wl, tr("Aanpassen", "Edit"));
    lv_obj_set_style_text_font(wl, SF(16), 0);
    lv_obj_set_style_text_color(wl, lv_color_hex(0xffffff), 0);     /* on blue in every theme */
    lv_obj_center(wl);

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
    lv_obj_set_size(boost_stop, MX(98), MY(42));
    lv_obj_align(boost_stop, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_set_style_radius(boost_stop, 10, 0);
    lv_obj_set_style_shadow_width(boost_stop, 0, 0);
    lv_obj_set_style_bg_color(boost_stop, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_add_event_cb(boost_stop, on_boost_stop, LV_EVENT_CLICKED, NULL);
    lv_obj_t * sl = lv_label_create(boost_stop);
    boost_stop_lbl = sl;
    lv_label_set_text(sl, tr("Stop nu", "Stop now"));
    lv_obj_set_style_text_font(sl, SF(16), 0);
    lv_obj_set_style_text_color(sl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_center(sl);
    lv_obj_add_flag(boost_stop, LV_OBJ_FLAG_HIDDEN);

    btn_holiday = flat_btn(scr_root, 24, 406, 200, 48, TH_IDLE, on_open_vacation, 0);
    lbl_holiday = btn_text(btn_holiday, "", THEME_TEXT_HI);
    btn_day = flat_btn(scr_root, 236, 406, 200, 48, TH_IDLE, on_day_open, 0);
    day_l1 = btn_text(btn_day, "", THEME_TEXT_HI);
    day_l2 = lv_label_create(btn_day);
    lv_label_set_text(day_l2, "");
    lv_obj_set_style_text_font(day_l2, SF(12), 0);
    lv_obj_set_style_text_color(day_l2, lv_color_hex(THEME_TEXT_HI), 0);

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

#ifdef SIM
/* `dagtest` in the simulator taps these for real (sim.c). */
lv_obj_t * screen_thermostat_sim_obj(int what, int i) {
    switch (what) {
    case 0:  return btn_day;                             /* Vandaag/morgen als... */
    case 1:  return pop_modal ? dp_seg[i] : NULL;
    case 2:  return pop_modal ? dp_row[i] : NULL;
    case 3:  return pop_modal ? dp_save : NULL;
    case 4:  return boost_stop;                          /* Stop nu */
    case 5:  return th_pg.close;
    case 6:  return lv_obj_get_child(row_btn[i], 3);     /* the pencil of a stand */
    case 7:  return pop_modal ? pe_keep : NULL;
    case 8:  return th_ring;
    default: return pop_modal;
    }
}
int screen_thermostat_sim_tab(void) { return dp_tab; }
int screen_thermostat_sim_sel(void) { return dp_sel; }
#endif
