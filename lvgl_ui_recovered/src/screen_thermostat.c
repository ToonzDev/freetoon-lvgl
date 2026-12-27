/*
 * Thermostat detail screen — full-screen room temperature view with
 * setpoint adjustment. Reachable from the home tile.
 */
#include "screens.h"
#include "flame_anim.h"
#include "i18n.h"
#include "display.h"
#include "boxtalk.h"
#include "thermostat.h"
#include "homewizard.h"
#include "icons.h"
#include "settings.h"
#include "energy.h"   /* water_meter_m3 */
#include "theme.h"
#include "pin_modal.h"
#include "ui_lazy.h"
#include "thermo_quick.h"
#include "retoon_hvac_ui.h"
#include "ui_page.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

static lv_obj_t * scr_root = NULL;
static lv_obj_t * lbl_temp;
static char last_temp_txt[16];     /* text the temperature was last placed for */
static lv_obj_t * lbl_temp_unit;   /* small "°C" at the top right of the digits, as on the dim screen */
static lv_obj_t * lbl_humidity;
static lv_obj_t * lbl_voc;
static lv_obj_t * lbl_water;
static lv_obj_t * lbl_setpoint;
static lv_obj_t * lbl_conn;
static lv_obj_t * rt_hvac;      /* "Verwarming staat uit in ReToon" (retoon_hvac_ui.h) */
#define RT_HVAC_W  SX(600)
#define RT_HVAC_Y  SY(92)
static lv_obj_t * lbl_burner;
static lv_obj_t * lbl_ch_hdr;
static lv_obj_t * lbl_flow;
static lv_obj_t * lbl_return;
static lv_obj_t * lbl_req;      /* requested CH water temperature */
static lv_obj_t * img_flame;
static lv_obj_t * img_faucet;
static lv_obj_t * img_drop;
/* Radiator+flame glyph next to the big indoor-temp, shown while CH is firing. */
static lv_obj_t * img_temp_flame;
static lv_timer_t * refresh_timer = NULL;
/* Program preset buttons just below the indoor temp.
 *   [0] Scheduled  → resume_schedule (whatever the schedule says now)
 *   [1] Manual     → set_manual (permanent hold, activeState = -1).
 *                    This is the dedicated "leave the schedule
 *                    indefinitely" control; the home tile's +/- nudges
 *                    are temporary (auto-resume at the next switch).
 *   [2..5] Comfort/Home/Sleep/Away → set_program(0..3)
 * Sentinel -2 in prog_state[] means "resume schedule" — distinct from -1
 * (manual). The active mode (Scheduled or Manual) AND the active preset
 * both get a white outline; the two highlights live on different buttons
 * so they don't clash. */
static lv_obj_t * btn_prog[6] = {0};
static const int  prog_state[6] = {-2, -1, 0, 1, 2, 3};

static void on_open_advanced(lv_event_t * e) { (void)e; ui_push_owned(screen_heater_advanced_create()); }
/* Gated via pin_modal: setpoint nudges, preset taps, and schedule/manual
 * mode toggle all run through pin_gate so the PIN prompts when enabled. */
static void sp_up_apply(void * c)   { (void)c; thermostat_setpoint_increase(); }
static void sp_down_apply(void * c) { (void)c; thermostat_setpoint_decrease(); }
static void on_setpoint_up(lv_event_t * e)   { (void)e; pin_gate(sp_up_apply,   NULL); }
static void on_setpoint_down(lv_event_t * e) { (void)e; pin_gate(sp_down_apply, NULL); }
static void on_open_schedule(lv_event_t * e) { (void)e; ui_push(screen_schedule_create()); }
static void program_tap_apply(void * ctx) {
    int s = (int)(intptr_t)ctx;
    if      (s == -2) thermostat_resume_schedule();
    else if (s == -1) thermostat_set_manual();
    else {
        int ps = toon_state.program_state;
        int on_program = (ps == 1 || ps == 2 || ps == 3 || ps == 8) || (boxtalk_temp_override_origin() >= 0);
        if (!on_program || ps == 0) {
            thermostat_set_manual_preset(s);
        } else {
            thermostat_set_program(s);
        }
    }
}
static void on_program_tap(lv_event_t * e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    int s = prog_state[idx];
    pin_gate(program_tap_apply, (void *)(intptr_t)s);
}

/* Dark-theme button colours: the old blue-grey in Blauw, the theme's own in Donker
 * and Kleurrijk (theme.h). Selected: blue, purple in Kleurrijk. Outside the
 * WASM_BUILD block below: the program buttons use them in the web build too. */
#define TH_IDLE_DARK  (theme_index() == UI_THEME_BLUE ? 0x243242u : THEME_BTN_BG)
#define TH_SELECTED   (theme_is_colorful() ? THEME_BTN_ACCENT : 0x3377ccu)

#ifndef WASM_BUILD
/* ---- quick actions: Boost +1° and Holiday (thermo_quick.c) ------------------
 * Idea and first version: Lourens Meek (PR #16). Not in the web build: the
 * end times are kept by the Toon, a browser tab could not end them. */
static lv_obj_t * btn_boost = NULL, * lbl_boost = NULL;
static lv_obj_t * btn_holiday = NULL, * lbl_holiday = NULL;
static lv_obj_t * hol_modal = NULL, * hol_lbl_date = NULL;
static time_t     hol_until = 0;
static lv_obj_t * btn_sunday = NULL, * lbl_sunday = NULL, * sun_modal = NULL;

#define QUICK_ON_BOOST   0xcc7733   /* as Comfort */
#define QUICK_ON_HOLIDAY 0x557788   /* as Weg (Away) */

static void quick_style(lv_obj_t * b, lv_obj_t * l, int on, int usable, uint32_t on_col) {
    int light = settings.home_light_mode;
    ui_obj_set_style_bg_color(b, lv_color_hex(on ? on_col : (light ? 0xd0d8e2 : TH_IDLE_DARK)), 0);
    ui_obj_set_style_text_color(l, lv_color_hex(on ? 0xffffff
                                   : !usable ? (light ? 0x8a96a6 : 0x4e6070)
                                   : (light ? 0x1e2838 : THEME_TEXT_DIM)), 0);
}

static void quick_paint(void) {
    if (!lbl_boost || !lbl_holiday) return;
    int boost = thermo_boost_active(), hol = thermo_holiday_active();
    if (boost) {
        struct tm tm; time_t u = (time_t)settings.boost_until;
        localtime_r(&u, &tm);
        ui_label_set_text_fmt(lbl_boost, tr("Boost tot %02d:%02d", "Boost to %02d:%02d"), tm.tm_hour, tm.tm_min);
    } else {
        ui_label_set_text(lbl_boost, "Boost +1\xC2\xB0");
    }
    quick_style(btn_boost, lbl_boost, boost, !hol && !thermo_sunday_running(), QUICK_ON_BOOST);
    if (lbl_sunday) {
        int set = thermo_sunday_set();
        if (!set)                        ui_label_set_text(lbl_sunday, tr("Als zondag", "As Sunday"));
        else if (!thermo_sunday_running()) ui_label_set_text(lbl_sunday, tr("Morgen zondag", "Sunday tomorrow"));
        else if (settings.sunday_until > (int)thermo_day_start(1)) {
            struct tm b; time_t u = (time_t)settings.sunday_until - 1;   /* the last day */
            localtime_r(&u, &b);
            ui_label_set_text_fmt(lbl_sunday, tr("Zondag t/m %s", "Sunday to %s"), i18n_day_short(b.tm_wday));
        }
        else                             ui_label_set_text(lbl_sunday, tr("Vandaag zondag", "Sunday today"));
        quick_style(btn_sunday, lbl_sunday, set, set || thermo_sunday_usable(), 0x4f8a5b);
    }
    if (hol) {
        struct tm tm; time_t u = (time_t)settings.holiday_until;
        localtime_r(&u, &tm);
        ui_label_set_text_fmt(lbl_holiday, tr("Terug %d %s", "Back %d %s"), tm.tm_mday, i18n_month_short(tm.tm_mon));
    } else {
        ui_label_set_text(lbl_holiday, tr("Vakantie", "Holiday"));
    }
    quick_style(btn_holiday, lbl_holiday, hol, 1, QUICK_ON_HOLIDAY);
}

static void boost_apply(void * c) {
    (void)c;
    if (thermo_boost_active()) thermo_boost_stop();
    else                       thermo_boost_start();
    quick_paint();
}
static void on_boost(lv_event_t * e) {
    (void)e;
    if (thermo_holiday_active()) return;          /* the holiday holds Away */
    pin_gate(boost_apply, NULL);
}

static void hol_paint(void) {
    if (!hol_lbl_date) return;
    struct tm tm;
    localtime_r(&hol_until, &tm);
    lv_label_set_text_fmt(hol_lbl_date, "%s %d %s  %02d:00", i18n_day_short(tm.tm_wday), tm.tm_mday,
                          i18n_month_short(tm.tm_mon), tm.tm_hour);
}
static void hol_close(void) {
    if (hol_modal) { lv_obj_del_async(hol_modal); hol_modal = NULL; hol_lbl_date = NULL; }
}
static void on_hol_step(lv_event_t * e) {
    long d = (long)(intptr_t)lv_event_get_user_data(e);   /* seconds */
    time_t n = hol_until + d, now = time(NULL);
    if (n < now + 3600) return;                 /* at least an hour ahead */
    if (n > now + 60L * 86400) return;          /* at most 60 days */
    hol_until = n;
    hol_paint();
}
static void hol_start_apply(void * c) { (void)c; thermo_holiday_start(hol_until); quick_paint(); }
static void hol_stop_apply(void * c)  { (void)c; thermo_holiday_stop(); quick_paint(); }
static void on_hol_start(lv_event_t * e)  { (void)e; hol_close(); pin_gate(hol_start_apply, NULL); }
static void on_hol_stop(lv_event_t * e)   { (void)e; hol_close(); pin_gate(hol_stop_apply, NULL); }
static void on_hol_cancel(lv_event_t * e) { (void)e; hol_close(); }

static lv_obj_t * hol_btn(lv_obj_t * par, const char * txt, lv_coord_t w, uint32_t bg,
                          lv_event_cb_t cb, intptr_t ud) {
    lv_obj_t * b = lv_btn_create(par);
    lv_obj_set_size(b, w, SY(52));
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)ud);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, SF(18), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_center(l);
    return b;
}

/* Pick the return day and hour: default a week ahead at 17:00, 1 h to 60
 * days. A child of the thermostat screen, so it goes when the screen goes. */
static void on_holiday(lv_event_t * e) {
    (void)e;
    if (hol_modal || !scr_root) return;
    int active = thermo_holiday_active();
    if (active) {
        hol_until = (time_t)settings.holiday_until;
    } else {
        time_t t = time(NULL) + 7 * 86400;
        struct tm tm; localtime_r(&t, &tm);
        tm.tm_hour = 17; tm.tm_min = 0; tm.tm_sec = 0; tm.tm_isdst = -1;
        hol_until = mktime(&tm);
    }
    hol_modal = lv_obj_create(scr_root);
    lv_obj_remove_style_all(hol_modal);
    lv_obj_set_size(hol_modal, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(hol_modal, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(hol_modal, LV_OPA_60, 0);
    lv_obj_add_flag(hol_modal, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(hol_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(hol_modal, on_hol_cancel, LV_EVENT_CLICKED, NULL);

    lv_obj_t * p = lv_obj_create(hol_modal);
    lv_obj_set_size(p, SX(600), SY(340));
    lv_obj_center(p);
    lv_obj_set_style_bg_color(p, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(p, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_radius(p, 16, 0);
    lv_obj_set_style_pad_all(p, SX(24), 0);
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);          /* taps stay in the panel */

    lv_obj_t * t = lv_label_create(p);
    lv_label_set_text(t, tr("Vakantie", "Holiday"));
    lv_obj_set_style_text_font(t, SF(28), 0);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_t * h = lv_label_create(p);
    lv_label_set_text(h, tr("Weg tot je terug bent, daarna weer het programma",
                            "Away until you are back, then the programme again"));
    lv_obj_set_style_text_font(h, SF(16), 0);
    lv_obj_set_style_text_color(h, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_align(h, LV_ALIGN_TOP_LEFT, 0, SY(40));

    lv_obj_t * tl = lv_label_create(p);
    lv_label_set_text(tl, tr("Terug op", "Back on"));
    lv_obj_set_style_text_font(tl, SF(16), 0);
    lv_obj_set_style_text_color(tl, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_align(tl, LV_ALIGN_TOP_MID, 0, SY(78));
    hol_lbl_date = lv_label_create(p);
    lv_obj_set_style_text_font(hol_lbl_date, SF(36), 0);
    lv_obj_set_style_text_color(hol_lbl_date, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_align(hol_lbl_date, LV_ALIGN_TOP_MID, 0, SY(100));
    hol_paint();

    lv_coord_t sw = SX(118);
    lv_obj_t * b;
    b = hol_btn(p, tr("- dag", "- day"), sw, THEME_BTN_BG, on_hol_step, -86400);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, 0, SY(160));
    b = hol_btn(p, tr("+ dag", "+ day"), sw, THEME_BTN_BG, on_hol_step, 86400);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, sw + SX(8), SY(160));
    b = hol_btn(p, tr("- uur", "- hour"), sw, THEME_BTN_BG, on_hol_step, -3600);
    lv_obj_align(b, LV_ALIGN_TOP_RIGHT, -(sw + SX(8)), SY(160));
    b = hol_btn(p, tr("+ uur", "+ hour"), sw, THEME_BTN_BG, on_hol_step, 3600);
    lv_obj_align(b, LV_ALIGN_TOP_RIGHT, 0, SY(160));

    lv_coord_t bw = SX(268);
    b = hol_btn(p, active ? tr("Vakantie stoppen", "End holiday") : tr("Annuleren", "Cancel"),
                bw, THEME_BTN_BG, active ? on_hol_stop : on_hol_cancel, 0);
    lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    b = hol_btn(p, active ? tr("Datum opslaan", "Save date") : tr("Vakantie starten", "Start holiday"),
                bw, THEME_BTN_ACCENT, on_hol_start, 0);
    lv_obj_align(b, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
}

/* "Als zondag": Sunday's program today, tomorrow or both (thermo_quick.c). */

static void sun_close(void) {
    if (sun_modal) { lv_obj_del_async(sun_modal); sun_modal = NULL; }
}
static void sun_apply(void * c) {
    intptr_t which = (intptr_t)c;                 /* 0 today, 1 tomorrow, 2 both, -1 stop */
    if (which < 0) thermo_sunday_stop();
    else thermo_sunday_start(which == 1 ? thermo_day_start(1) : time(NULL),
                             thermo_day_start(which == 0 ? 1 : 2));
    quick_paint();
}
static void on_sun_pick(lv_event_t * e) {
    intptr_t which = (intptr_t)lv_event_get_user_data(e);
    sun_close();
    pin_gate(sun_apply, (void *)which);
}
static void on_sun_cancel(lv_event_t * e) { (void)e; sun_close(); }

static void on_sunday(lv_event_t * e) {
    (void)e;
    if (sun_modal || !scr_root) return;
    int set = thermo_sunday_set(), usable = thermo_sunday_usable();
    sun_modal = lv_obj_create(scr_root);
    lv_obj_remove_style_all(sun_modal);
    lv_obj_set_size(sun_modal, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(sun_modal, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(sun_modal, LV_OPA_60, 0);
    lv_obj_add_flag(sun_modal, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(sun_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(sun_modal, on_sun_cancel, LV_EVENT_CLICKED, NULL);

    lv_obj_t * p = lv_obj_create(sun_modal);
    lv_obj_set_size(p, SX(600), SY(320));
    lv_obj_center(p);
    lv_obj_set_style_bg_color(p, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(p, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_radius(p, 16, 0);
    lv_obj_set_style_pad_all(p, SX(24), 0);
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);          /* taps stay in the panel */

    lv_obj_t * t = lv_label_create(p);
    lv_label_set_text(t, tr("Als zondag", "As Sunday"));
    lv_obj_set_style_text_font(t, SF(28), 0);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_t * h = lv_label_create(p);
    lv_obj_set_width(h, SX(552));
    lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
    char ht[200];
    if (set) {
        struct tm a, b; time_t f = (time_t)settings.sunday_from, u = (time_t)settings.sunday_until - 1;
        localtime_r(&f, &a); localtime_r(&u, &b);
        if (a.tm_yday == b.tm_yday)
            snprintf(ht, sizeof ht, tr("Zondagprogramma op %s %d %s, daarna weer het gewone programma.",
                                       "Sunday's program on %s %d %s, then the usual program again."),
                     i18n_day_short(a.tm_wday), a.tm_mday, i18n_month_short(a.tm_mon));
        else
            snprintf(ht, sizeof ht, tr("Zondagprogramma tot en met %s %d %s, daarna weer het gewone programma.",
                                       "Sunday's program up to and including %s %d %s, then the usual program again."),
                     i18n_day_short(b.tm_wday), b.tm_mday, i18n_month_short(b.tm_mon));
    } else if (!usable) {
        snprintf(ht, sizeof ht, "%s", thermo_holiday_active()
                 ? tr("Kan niet tijdens de vakantie.", "Not during the holiday.")
                 : tr("Werkt alleen als de thermostaat op Programma staat.",
                      "Works only when the thermostat is on Program."));
    } else {
        snprintf(ht, sizeof ht, "%s", tr("Volg het zondagprogramma op een vrije dag; daarna weer het gewone programma. Zelf de thermostaat veranderen stopt het.",
                                         "Follow Sunday's program on a day off; then the usual program again. Changing the thermostat yourself stops it."));
    }
    lv_label_set_text(h, ht);
    lv_obj_set_style_text_font(h, SF(16), 0);
    lv_obj_set_style_text_color(h, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_align(h, LV_ALIGN_TOP_LEFT, 0, SY(40));

    lv_obj_t * b;
    if (!set && usable) {
        time_t now = time(NULL);
        struct tm tm; localtime_r(&now, &tm);
        int today_sun = tm.tm_wday == 0, tomorrow_sun = tm.tm_wday == 6;   /* nothing to change there */
        static const char * nl[3] = { "Vandaag", "Morgen", "Vandaag en morgen" };
        static const char * en[3] = { "Today", "Tomorrow", "Today and tomorrow" };
        lv_coord_t w[3] = { SX(150), SX(150), SX(236) }, x = 0;
        for (int i = 0; i < 3; i++) {
            int off = (i == 0 && today_sun) || (i == 1 && tomorrow_sun);
            b = hol_btn(p, tr(nl[i], en[i]), w[i], off ? THEME_CARD_BG : THEME_BTN_BG,
                        off ? on_sun_cancel : on_sun_pick, i);
            if (off) {
                lv_obj_set_style_border_color(b, lv_color_hex(THEME_BORDER), 0);
                lv_obj_set_style_border_width(b, 1, 0);
                lv_obj_set_style_text_opa(lv_obj_get_child(b, 0), LV_OPA_40, 0);
            }
            lv_obj_align(b, LV_ALIGN_TOP_LEFT, x, SY(140));
            x += w[i] + SX(8);
        }
    }
    lv_coord_t bw = SX(268);
    b = hol_btn(p, (set || usable) ? tr("Annuleren", "Cancel") : tr("Sluiten", "Close"),
                bw, THEME_BTN_BG, on_sun_cancel, 0);
    lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    if (set) {
        b = hol_btn(p, tr("Stoppen", "Stop"), bw, THEME_BTN_ACCENT, on_sun_pick, -1);
        lv_obj_align(b, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    }
}

/* Right column, under "Programma" (and the BoxTalk line under it). */
static lv_obj_t * quick_pill(lv_coord_t y, lv_event_cb_t cb, lv_obj_t ** out_lbl) {
    lv_obj_t * b = lv_btn_create(scr_root);
    lv_obj_set_size(b, 180, 44);
    lv_obj_align(b, LV_ALIGN_TOP_RIGHT, -12, y);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    *out_lbl = lv_label_create(b);
    lv_obj_set_style_text_font(*out_lbl, SF(18), 0);
    lv_obj_center(*out_lbl);
    return b;
}
#endif

/* x shift that puts the '.' of "20.5" on the label's own centre line */
static lv_coord_t dot_center_dx(const char * t, const lv_font_t * f) {
    const char * dot = t ? strchr(t, '.') : NULL;
    if (!dot || !f) return 0;
    char pre[24];
    size_t k = (size_t)(dot - t);
    if (k >= sizeof pre) return 0;
    memcpy(pre, t, k); pre[k] = 0;
    lv_point_t s_all, s_pre, s_dot;
    lv_txt_get_size(&s_all, t, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_txt_get_size(&s_pre, pre, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_txt_get_size(&s_dot, ".", f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return s_all.x / 2 - (s_pre.x + s_dot.x / 2);
}

/* A "+" or "-" drawn as bars, exactly centred in its button (a font's hyphen
 * sits a little off the middle). */
static void sign_make(lv_obj_t * btn, int plus, int len, uint32_t col) {
    int th = len / 5 < 2 ? 2 : len / 5;
    for (int i = 0; i < (plus ? 2 : 1); i++) {
        lv_obj_t * bar = lv_obj_create(btn);
        lv_obj_set_size(bar, i ? th : len, i ? len : th);
        lv_obj_set_style_bg_color(bar, lv_color_hex(col), 0);
        lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(bar, 0, 0);
        lv_obj_set_style_radius(bar, 1, 0);
        lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(bar, LV_OBJ_FLAG_EVENT_BUBBLE);
        lv_obj_center(bar);
    }
}

static ui_page_t th_pg;       /* the page frame: title, Weekschema, X */
static long th_hdr_min = -1;  /* minute (time / 60) of the header text; -1 = not set yet */

/* The clock is the title; the date sits under it on one small line. */
static void th_header_time(void) {
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    /* Whole minutes since 1970, not tm_min: the screen is cached, so an open at 15:05 after a
     * visit at 14:05 (or a day later) must still count as a new minute. */
    long now_min = (long)(now / 60);
    if (now_min == th_hdr_min) return;
    th_hdr_min = now_min;
    char clk[16], line[80];
    strftime(clk, sizeof(clk), "%H:%M", &tm);
    /* strftime is C-locale (always English): use the localised names, like the home clock */
    snprintf(line, sizeof(line), "%s %d %s %d", i18n_day_long(tm.tm_wday), tm.tm_mday,
             i18n_month_long(tm.tm_mon), tm.tm_year + 1900);
    ui_page_set_title(&th_pg, clk);   /* refits the label: digits differ in width */
    ui_page_set_subtitle(&th_pg, line);
}

static void refresh_cb(lv_timer_t * t) {
    (void)t;
    if (!scr_root || lv_scr_act() != scr_root) return;
    boxtalk_tick();
    th_header_time();

    if (toon_state.connected) {
        ui_obj_add_flag(lbl_conn, LV_OBJ_FLAG_HIDDEN);
    } else {
        ui_label_set_text(lbl_conn, tr("BoxTalk: verbinden...", "BoxTalk: connecting..."));
        ui_obj_set_style_text_color(lbl_conn, lv_color_hex(0xff8866), 0);
        ui_obj_clear_flag(lbl_conn, LV_OBJ_FLAG_HIDDEN);
    }

    if (toon_state.indoor_temp > 0)
        ui_label_set_text_fmt(lbl_temp, "%.1f", toon_state.indoor_temp);
    /* Place the digits, the unit and the radiator only when the text changed: moving
     * objects on every tick would redraw the screen while idle (ci_redraw_check). */
    if (strcmp(lv_label_get_text(lbl_temp), last_temp_txt) != 0) {
        snprintf(last_temp_txt, sizeof last_temp_txt, "%s", lv_label_get_text(lbl_temp));
        /* the decimal point on the screen's centre line (the unit hangs outside it) */
        lv_obj_align(lbl_temp, LV_ALIGN_TOP_MID,
                     dot_center_dx(last_temp_txt, lv_obj_get_style_text_font(lbl_temp, LV_PART_MAIN)),
                     SY(135));
        lv_obj_update_layout(lbl_temp);
        /* the unit hangs small at the top right of the digits (as on the dim screen);
         * the radiator sits right of it */
        lv_obj_align_to(lbl_temp_unit, lbl_temp, LV_ALIGN_OUT_RIGHT_TOP, 4, SY(14));
        lv_obj_update_layout(lbl_temp_unit);
        lv_obj_align_to(img_temp_flame, lbl_temp_unit, LV_ALIGN_OUT_RIGHT_MID, SX(14), 0);
    }
    rt_hvac_banner_sync(rt_hvac);

    /* Highlight logic: the mode button (Scheduled[0] or Manual[1]) gets a white
     * border based on whether we're on the schedule (program_state 1, 2, 3, 8);
     * the preset button (Comfort[2] / Home[3] / Sleep[4] / Away[5]) gets one
     * based on the LIVE comfort preset, which is active_state (happ's "activeState").
     * A +/- temporary override counts as "still on the schedule" so the Scheduled
     * mode + origin preset stay highlighted while it's in flight. */
    int temp_origin = boxtalk_temp_override_origin();   /* -1 if none */
    int ps = toon_state.program_state;
    int on_schedule = (ps == 1 || ps == 2 || ps == 3 || ps == 8) || (temp_origin >= 0);
    int mode_idx    = on_schedule ? 0 : 1;
    int preset;
    if (toon_state.active_state >= 0 && toon_state.active_state <= 3) {
        preset = toon_state.active_state;
    } else {
        preset = temp_origin;
    }
    int preset_idx = (preset >= 0 && preset <= 3) ? (2 + preset) : -1;
    for (int i = 0; i < 6; i++) {
        if (!btn_prog[i]) continue;
        if (i >= 2) {
            if (!on_schedule) {
                ui_obj_add_flag(btn_prog[i], LV_OBJ_FLAG_HIDDEN);
                continue;
            } else {
                ui_obj_clear_flag(btn_prog[i], LV_OBJ_FLAG_HIDDEN);
            }
        }
        int active = (i == mode_idx) || (i == preset_idx);
        ui_obj_set_style_border_width(btn_prog[i], active ? 2 : 0, 0);
        ui_obj_set_style_border_color(btn_prog[i],
                                      lv_color_hex(settings.home_light_mode ? 0x1e2838 : 0xffffff), 0);
        ui_obj_set_style_bg_color(btn_prog[i],
                                  lv_color_hex(active ? TH_SELECTED : (settings.home_light_mode ? 0xd0d8e2 : TH_IDLE_DARK)), 0);
        lv_obj_t * bl = lv_obj_get_child(btn_prog[i], 0);
        if (bl) {
            ui_obj_set_style_text_color(bl, lv_color_hex(active ? 0xffffff : (settings.home_light_mode ? 0x1e2838 : THEME_TEXT_DIM)), 0);
        }
    }
#ifndef WASM_BUILD
    quick_paint();
#endif
    if (toon_state.humidity > 0)
        ui_label_set_text_fmt(lbl_humidity, tr("RV %.0f%%", "RH %.0f%%"), toon_state.humidity);
    if (toon_state.eco2 || toon_state.tvoc) {
        ui_label_set_text_fmt(lbl_voc, tr("eCO2 %d ppm", "eCO2 %d ppm"), toon_state.eco2);
    } else if (toon_state.voc_quality[0]) {
        const char * q = toon_state.voc_quality;
        const char * qtxt =
            !strcmp(q, "good")     ? tr("Goed", "Good") :
            !strcmp(q, "fair")     ? tr("Redelijk", "Fair") :
            !strcmp(q, "moderate") ? tr("Matig", "Moderate") :
            !strcmp(q, "poor")     ? tr("Slecht", "Poor") :
            !strcmp(q, "warmup")   ? tr("Meten...", "Warming up") : q;
        ui_label_set_text_fmt(lbl_voc, tr("Lucht %s", "Air %s"), qtxt);
    }

    if (water_available() && water_meter_m3() >= 0) {   /* energy.h: every water source */
        /* 3 decimals — every litre poured ticks the displayed total. */
        float lpm = water_now_lpm();
        if (lpm > 0.05f)
            ui_label_set_text_fmt(lbl_water, "%.3f m³  /  %.1f L/min",
                                  water_meter_m3(), lpm);
        else
            ui_label_set_text_fmt(lbl_water, "%.3f m³",
                                  water_meter_m3());
    } else if (water_available()) {                     /* a flow without a meter reading */
        ui_label_set_text_fmt(lbl_water, "Water %.1f L/min", water_now_lpm());
    } else {
        ui_label_set_text(lbl_water, tr("Water -- m³", "Water -- m³"));
    }
    if (toon_state.setpoint > 0)
        ui_label_set_text_fmt(lbl_setpoint, tr("Streefwaarde: %.1f°C", "Setpoint: %.1f°C"), toon_state.setpoint);

    /* Status line — short word only ("Heating" / "Hot water" / "Boiler idle").
     * The radiator+flame glyph next to the indoor temp carries the visual,
     * and the right-column "CH water Flow … Return …" panel has the temps.
     * The old left-side flame/faucet/drop icons are now redundant — kept as
     * widgets but always hidden. */
    if (boxtalk_preheat_shown()) {
        /* qt-gui: "To 20.0° in 1h30" — the next block's setpoint. */
        char eta[32];
        boxtalk_preheat_eta(eta, sizeof eta);
        ui_label_set_text_fmt(lbl_burner, tr("Voorverwarmen naar %.1f°%s", "Pre-heating to %.1f°%s"),
                              boxtalk_preheat_target(), eta);
        ui_obj_set_style_text_color(lbl_burner, lv_color_hex(0xffaa44), 0);
    } else if (toon_state.burner_on || toon_state.dhw_on) {
        /* OpenTherm boilers report their modulation: "Verwarmen  45%" */
        const char * what = toon_state.burner_on ? tr("Verwarmen", "Heating") : tr("Warm water", "Hot water");
        int mod = (int)(toon_state.modulation_level + 0.5f);
        if (toon_state.boiler_type == 0 && mod > 0 && mod <= 100)
            ui_label_set_text_fmt(lbl_burner, "%s  %d%%", what, mod);
        else
            ui_label_set_text(lbl_burner, what);
        ui_obj_set_style_text_color(lbl_burner, lv_color_hex(toon_state.burner_on ? 0xff6644 : 0x44aaff), 0);
    } else {
        ui_label_set_text(lbl_burner, tr("Ketel rust", "Boiler idle"));
        ui_obj_set_style_text_color(lbl_burner, lv_color_hex(THEME_TEXT_DIM), 0);
    }
    ui_obj_add_flag(img_flame,  LV_OBJ_FLAG_HIDDEN);
    ui_obj_add_flag(img_faucet, LV_OBJ_FLAG_HIDDEN);
    ui_obj_add_flag(img_drop,   LV_OBJ_FLAG_HIDDEN);

    /* CH water inlet/outlet temps. Flow falls back to the boiler
       TemperatureSensor (always present) if the boilerTemps query hasn't
       answered; return comes only from the boilerRetTemps query. */
    float flow = toon_state.boiler_out_temp > 0 ? toon_state.boiler_out_temp
                                                : toon_state.boiler_temp;
    if (flow > 0) ui_label_set_text_fmt(lbl_flow, tr("Aanvoer  %.1f°C", "Flow  %.1f°C"), flow);
    else          ui_label_set_text(lbl_flow, tr("Aanvoer  -- C", "Flow  -- C"));
    if (toon_state.boiler_in_temp > 0)
        ui_label_set_text_fmt(lbl_return, tr("Retour  %.1f°C", "Return  %.1f°C"), toon_state.boiler_in_temp);
    else
        /* Many boilers leave OT DID 28 (CH return temp) unimplemented; OTGW
         * reports returnwatertemperature=0 in that case and happ_thermstat
         * forwards the zero unchanged. Mark it n/a so this row doesn't look
         * like a UI bug. */
        ui_label_set_text(lbl_return, tr("Retour  n.v.t.", "Return  n/a"));
    if (toon_state.ch_setpoint > 0)
        ui_label_set_text_fmt(lbl_req, tr("Gevraagd  %.0f°C", "Requested  %.0f°C"), toon_state.ch_setpoint);
    else
        ui_label_set_text(lbl_req, tr("Gevraagd  -- C", "Requested  -- C"));

    /* Radiator+flame next to the big indoor-temp — visible while CH fires. */
    if (img_temp_flame) {
        if (toon_state.burner_on)
            ui_obj_clear_flag(img_temp_flame, LV_OBJ_FLAG_HIDDEN);
        else
            ui_obj_add_flag(img_temp_flame, LV_OBJ_FLAG_HIDDEN);
    }
    /* No lv_obj_invalidate(scr_root): with the ui_lazy.h setters only what
     * changed is redrawn (was a full-screen redraw every 500 ms, as home and
     * dim were before 1df1144). */
}

static int scr_light_mode = -1;

lv_obj_t * screen_thermostat_create(void) {
    if (scr_root && scr_light_mode == THEME_KEY) {   /* cached */
#ifndef WASM_BUILD
        hol_close();                       /* reopened: no holiday dialog left open */
        sun_close();
#endif
        return scr_root;
    }
    if (scr_root) {
        lv_obj_del(scr_root);
        scr_root = NULL;
    }
#ifndef WASM_BUILD
    btn_boost = lbl_boost = btn_holiday = lbl_holiday = NULL;   /* went with the old screen */
    hol_modal = hol_lbl_date = NULL;
    btn_sunday = lbl_sunday = sun_modal = NULL;
#endif
    scr_light_mode = THEME_KEY;

    /* The frame (clock as title, X top right, Weekschema left of it) is ui_page; the rest is ours. */
    th_pg = ui_page_create("--:--", 0);   /* the title is the clock, set by th_header_time() */
    scr_root = th_pg.root;
    ui_page_add_button_ex(&th_pg, tr("Weekschema", "Schedule"), on_open_schedule, NULL,
                          UI_PAGE_BTN_ACCENT, 180);
    th_hdr_min = -1;
    th_header_time();

    /* Connection indicator just under the Schedule button (hidden during normal operation) */
    lbl_conn = lv_label_create(scr_root);
    lv_obj_set_style_text_color(lbl_conn, lv_color_hex(0xff8866), 0);
    lv_obj_set_style_text_font(lbl_conn, SF(18), 0);
    lv_obj_align(lbl_conn, LV_ALIGN_TOP_RIGHT, -20, 95);
    lv_label_set_text(lbl_conn, tr("BoxTalk: verbinden...", "BoxTalk: connecting..."));
    if (toon_state.connected) {
        lv_obj_add_flag(lbl_conn, LV_OBJ_FLAG_HIDDEN);
    }

#ifndef WASM_BUILD
    /* Quick actions under it: Boost +1° for an hour, Holiday. */
    btn_boost   = quick_pill(125, on_boost, &lbl_boost);
    btn_holiday = quick_pill(179, on_holiday, &lbl_holiday);
    btn_sunday  = quick_pill(233, on_sunday, &lbl_sunday);
    quick_paint();
#endif

    /* Big indoor temp */
    last_temp_txt[0] = 0;   /* new screen: place the temperature on the first tick */
    lbl_temp = lv_label_create(scr_root);
    /* same colour as the temperature on the dim screen (white; dark in light mode) */
    lv_obj_set_style_text_color(lbl_temp, lv_color_hex(THEME_TEXT_HI), 0);
    /* bigger than the dim screen's temperature, same family (Bold; Regular when the
     * dim screen is set to thin letters), so it pops out */
    lv_obj_set_style_text_font(lbl_temp, settings.dim_thin_font
        ? (DISP_VER < 600 ? &lv_font_montserrat_96_thin : &lv_font_montserrat_116_thin)
        : (DISP_VER < 600 ? &lv_font_montserrat_96_custom : &lv_font_montserrat_116_bold), 0);
    lv_obj_align(lbl_temp, LV_ALIGN_TOP_MID, 0, SY(135));
    lv_label_set_text(lbl_temp, "--.-");
    lbl_temp_unit = lv_label_create(scr_root);
    lv_obj_set_style_text_color(lbl_temp_unit, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl_temp_unit, dim_unit_font(), 0);
    lv_label_set_text(lbl_temp_unit, "°C");

    /* Radiator icon (with the flame animation) right of the unit — visible
     * only while the burner fires CH. Same colour as the home-tile flame. */
    img_temp_flame = lv_img_create(scr_root);
    lv_img_set_src(img_temp_flame, &icon_radiator);
    lv_img_set_zoom(img_temp_flame, 256);
    lv_obj_set_style_img_recolor(img_temp_flame, lv_color_hex(0xff6644), 0);
    lv_obj_set_style_img_recolor_opa(img_temp_flame, 255, 0);
    lv_obj_align(img_temp_flame, LV_ALIGN_CENTER, SX(145), SY(-75));   /* moved next to the unit in refresh_cb */
    lv_obj_add_flag(img_temp_flame, LV_OBJ_FLAG_HIDDEN);
    flame_anim_attach(img_temp_flame);

    /* Program preset buttons — two rows centered horizontally below the indoor temp.
     * Row 1 (SY(55)):  Scheduled / Manual mode toggle (2 wider buttons).
     * Row 2 (SY(111)): Comfort / Home / Sleep / Away presets (4 buttons),
     *                  shown only when the schedule is active. */
    {
        const char * names[6] = {tr("Programma", "Scheduled"), tr("Handmatig", "Manual"),
                                 tr("Comfort", "Comfort"), tr("Thuis", "Home"),
                                 tr("Slapen", "Sleep"), tr("Weg", "Away")};
        uint32_t     cols[6]  = {TH_IDLE_DARK, TH_IDLE_DARK, TH_IDLE_DARK, TH_IDLE_DARK, TH_IDLE_DARK, TH_IDLE_DARK};   /* grey; refresh_cb paints the selected one blue */

        /* Row 1: Mode buttons (0..1) */
        const int bw_mode = SX(170), bh_mode = SY(44), gap_mode = SX(14);
        int total_mode = 2 * bw_mode + gap_mode;
        for (int i = 0; i < 2; i++) {
            lv_obj_t * b = lv_btn_create(scr_root);
            lv_obj_set_size(b, bw_mode, bh_mode);
            lv_obj_align(b, LV_ALIGN_CENTER,
                         -total_mode / 2 + i * (bw_mode + gap_mode) + bw_mode / 2, SY(55));
            lv_obj_set_style_bg_color(b, lv_color_hex(cols[i]), 0);
            lv_obj_set_style_radius(b, 10, 0);
            lv_obj_set_style_border_color(b, lv_color_hex(0xffffff), 0);
            lv_obj_set_style_border_width(b, 0, 0);
            lv_obj_add_event_cb(b, on_program_tap, LV_EVENT_CLICKED,
                                (void *)(intptr_t)i);
            lv_obj_t * bl = lv_label_create(b);
            lv_label_set_text(bl, names[i]);
            lv_obj_set_style_text_color(bl, lv_color_hex(0xffffff), 0);
            lv_obj_set_style_text_font(bl, SF(18), 0);
            lv_obj_center(bl);
            btn_prog[i] = b;
        }

        /* Row 2: Preset buttons (2..5) */
        const int bw_pre = SX(125), bh_pre = SY(42), gap_pre = SX(8);
        int total_pre = 4 * bw_pre + 3 * gap_pre;
        for (int i = 2; i < 6; i++) {
            lv_obj_t * b = lv_btn_create(scr_root);
            lv_obj_set_size(b, bw_pre, bh_pre);
            lv_obj_align(b, LV_ALIGN_CENTER,
                         -total_pre / 2 + (i - 2) * (bw_pre + gap_pre) + bw_pre / 2, SY(111));
            lv_obj_set_style_bg_color(b, lv_color_hex(cols[i]), 0);
            lv_obj_set_style_radius(b, 10, 0);
            lv_obj_set_style_border_color(b, lv_color_hex(0xffffff), 0);
            lv_obj_set_style_border_width(b, 0, 0);
            lv_obj_add_event_cb(b, on_program_tap, LV_EVENT_CLICKED,
                                (void *)(intptr_t)i);
            lv_obj_t * bl = lv_label_create(b);
            lv_label_set_text(bl, names[i]);
            lv_obj_set_style_text_color(bl, lv_color_hex(0xffffff), 0);
            lv_obj_set_style_text_font(bl, SF(18), 0);
            lv_obj_center(bl);
            btn_prog[i] = b;
        }
    }

    /* Room readings (RV, eCO2, water). Placed here first; at the end they
       move into the left card above the setpoint row (see "Two cards"). */
    lbl_humidity = lv_label_create(scr_root);
    lv_obj_set_style_text_color(lbl_humidity, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(lbl_humidity, SF(22), 0);
    lv_obj_align(lbl_humidity, LV_ALIGN_BOTTOM_LEFT, 30,
                 SY(-260) - (DISP_VER < 600 ? 8 : 0));
    lv_label_set_text(lbl_humidity, tr("RV --%", "RH --%"));

    lbl_voc = lv_label_create(scr_root);
    lv_obj_set_style_text_color(lbl_voc, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(lbl_voc, SF(22), 0);
    lv_obj_align(lbl_voc, LV_ALIGN_BOTTOM_LEFT, 30,
                 SY(-225) - (DISP_VER < 600 ? 8 : 0));
    lv_label_set_text(lbl_voc, tr("eCO2 -- ppm", "eCO2 -- ppm"));

    lbl_water = lv_label_create(scr_root);
    lv_obj_set_style_text_color(lbl_water, lv_color_hex(settings.home_light_mode ? 0x0284c7 : 0x66aaff), 0);
    lv_obj_set_style_text_font(lbl_water, SF(22), 0);
    lv_obj_align(lbl_water, LV_ALIGN_BOTTOM_LEFT, 30,
                 SY(-190) - (DISP_VER < 600 ? 8 : 0));
    lv_label_set_text(lbl_water, tr("Water -- m³", "Water -- m³"));

    /* Setpoint row with +/- buttons: the Toon 2 proportions, scaled. Toon 1
       used a fixed 560x130 here (70% of its 800 px width), whose frame ran
       over the Water label on the left and Retour on the right. */
    int is_t1 = (DISP_VER < 600);
    int sp_w  = SX(580);
    int sp_h  = SY(92);
    int btn_w = SX(84);
    int btn_h = SY(70);
    const lv_font_t * sp_f  = SF(24);

    lv_obj_t * sp_row = lv_obj_create(scr_root);
    lv_obj_set_size(sp_row, sp_w, sp_h);
    /* Low on the screen, to win room above; its right end stays clear of the Advanced btn. */
    lv_obj_align(sp_row, LV_ALIGN_BOTTOM_MID, 0,
                 SY(-16));
    lv_obj_set_style_bg_color(sp_row, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_width(sp_row, 0, 0);
    lv_obj_set_style_radius(sp_row, 14, 0);
    lv_obj_clear_flag(sp_row, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * btn_dn = lv_btn_create(sp_row);
    lv_obj_set_size(btn_dn, btn_w, btn_h);
    lv_obj_align(btn_dn, LV_ALIGN_LEFT_MID, is_t1 ? 5 : 10, 0);
    lv_obj_set_style_bg_color(btn_dn, lv_color_hex(THEME_BTN_ACCENT), 0);
    lv_obj_add_event_cb(btn_dn, on_setpoint_down, LV_EVENT_CLICKED, NULL);
    sign_make(btn_dn, 0, btn_h * 3 / 10, THEME_TEXT_HI);

    lbl_setpoint = lv_label_create(sp_row);
    lv_obj_set_style_text_color(lbl_setpoint, lv_color_hex(THEME_TEXT_HI), 0);
    /* Smaller font gives plenty of breathing room between the - and + buttons */
    lv_obj_set_style_text_font(lbl_setpoint, sp_f, 0);
    lv_obj_align(lbl_setpoint, LV_ALIGN_CENTER, 0, 0);
    lv_label_set_text(lbl_setpoint, tr("Streefwaarde: --", "Setpoint: --"));

    lv_obj_t * btn_up = lv_btn_create(sp_row);
    lv_obj_set_size(btn_up, btn_w, btn_h);
    lv_obj_align(btn_up, LV_ALIGN_RIGHT_MID, is_t1 ? -5 : -10, 0);
    lv_obj_set_style_bg_color(btn_up, lv_color_hex(THEME_BTN_ACCENT), 0);
    lv_obj_add_event_cb(btn_up, on_setpoint_up, LV_EVENT_CLICKED, NULL);
    sign_make(btn_up, 1, btn_h * 3 / 10, THEME_TEXT_HI);

    /* The old boiler-state icons: still created, but refresh_cb keeps them
       hidden (the radiator next to the temperature took their place). */
    img_flame = lv_img_create(scr_root);
    lv_img_set_src(img_flame, &icon_flame);
    lv_obj_set_style_img_recolor(img_flame, lv_color_hex(0xff6644), 0);
    lv_obj_set_style_img_recolor_opa(img_flame, 255, 0);
    lv_obj_align(img_flame, LV_ALIGN_BOTTOM_LEFT, 30, -340);
    lv_obj_add_flag(img_flame, LV_OBJ_FLAG_HIDDEN);

    img_faucet = lv_img_create(scr_root);
    lv_img_set_src(img_faucet, &icon_faucet);
    lv_obj_set_style_img_recolor(img_faucet, lv_color_hex(0xcccccc), 0);
    lv_obj_set_style_img_recolor_opa(img_faucet, 255, 0);
    lv_obj_align(img_faucet, LV_ALIGN_BOTTOM_LEFT, 26, -344);
    lv_obj_add_flag(img_faucet, LV_OBJ_FLAG_HIDDEN);

    /* Red drop overlapping the faucet spout */
    img_drop = lv_img_create(scr_root);
    lv_img_set_src(img_drop, &icon_drop);
    lv_obj_set_style_img_recolor(img_drop, lv_color_hex(0xff3333), 0);
    lv_obj_set_style_img_recolor_opa(img_drop, 255, 0);
    lv_obj_align(img_drop, LV_ALIGN_BOTTOM_LEFT, 48, -320);
    lv_obj_add_flag(img_drop, LV_OBJ_FLAG_HIDDEN);

    /* "Boiler idle / Heating / Hot water" status label */
    lbl_burner = lv_label_create(scr_root);
    lv_obj_set_style_text_color(lbl_burner, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(lbl_burner, SF(22), 0);
    /* under the temperature, centred */
    lv_obj_set_width(lbl_burner, SX(420));
    lv_obj_set_style_text_align(lbl_burner, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(lbl_burner, LV_ALIGN_TOP_MID, 0, SY(135) + lv_font_get_line_height(lv_obj_get_style_text_font(lbl_temp, LV_PART_MAIN)) * 4 / 5 + SY(18));
    lv_label_set_text(lbl_burner, tr("Ketel rust", "Boiler idle"));

    /* CH water inlet/outlet block */
    lbl_ch_hdr = lv_label_create(scr_root);
    lv_obj_set_style_text_color(lbl_ch_hdr, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(lbl_ch_hdr, SF(18), 0);
    lv_obj_align(lbl_ch_hdr, LV_ALIGN_BOTTOM_RIGHT, -40,
                 SY(-250) - (DISP_VER < 600 ? 8 : 0));
    lv_label_set_text(lbl_ch_hdr, tr("CV-water", "CH water"));

    lbl_flow = lv_label_create(scr_root);
    lv_obj_set_style_text_color(lbl_flow, lv_color_hex(0xff8866), 0);
    lv_obj_set_style_text_font(lbl_flow, SF(22), 0);
    lv_obj_align(lbl_flow, LV_ALIGN_BOTTOM_RIGHT, -40,
                 SY(-220) - (DISP_VER < 600 ? 8 : 0));
    lv_label_set_text(lbl_flow, tr("Aanvoer  -- C", "Flow  -- C"));

    lbl_return = lv_label_create(scr_root);
    lv_obj_set_style_text_color(lbl_return, lv_color_hex(0x66aaff), 0);
    lv_obj_set_style_text_font(lbl_return, SF(22), 0);
    lv_obj_align(lbl_return, LV_ALIGN_BOTTOM_RIGHT, -40,
                 SY(-192) - (DISP_VER < 600 ? 8 : 0));
    lv_label_set_text(lbl_return, tr("Retour  -- C", "Return  -- C"));

    /* The water temperature happ_thermstat asks of the boiler
     * (currentInternalBoilerSetpoint), under the measured ones. */
    lbl_req = lv_label_create(scr_root);
    lv_obj_set_style_text_color(lbl_req, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl_req, SF(22), 0);
    lv_obj_align(lbl_req, LV_ALIGN_BOTTOM_RIGHT, -40,
                 SY(-164) - (DISP_VER < 600 ? 8 : 0));
    lv_label_set_text(lbl_req, tr("Gevraagd  -- C", "Requested  -- C"));

    /* Two cards, left and right of the preset buttons and of equal height:
     * the room readings (RV, eCO2, water) and the CH water. */
    {
        int cw_card = DISP_HOR * 21 / 100;
        int sp_off  = SY(-16);
        lv_obj_t * cards[2];
        for (int i = 0; i < 2; i++) {
            lv_obj_t * c = lv_obj_create(scr_root);
            lv_obj_set_size(c, cw_card, LV_SIZE_CONTENT);
            lv_obj_align(c, i ? LV_ALIGN_BOTTOM_RIGHT : LV_ALIGN_BOTTOM_LEFT,
                         i ? -SX(12) : SX(12), sp_off - sp_h - 8);
            lv_obj_set_style_bg_opa(c, LV_OPA_TRANSP, 0);   /* no box: it looked like a button */
            lv_obj_set_style_border_width(c, 0, 0);
            lv_obj_set_style_radius(c, 14, 0);
            lv_obj_set_style_pad_all(c, 10, 0);
            lv_obj_set_style_pad_row(c, 2, 0);
            lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
            lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
            cards[i] = c;
        }
        lv_obj_set_parent(lbl_humidity, cards[0]);
        lv_obj_set_parent(lbl_voc,      cards[0]);
        lv_obj_set_parent(lbl_water,    cards[0]);
        lv_obj_set_parent(lbl_ch_hdr,   cards[1]);
        lv_obj_set_parent(lbl_flow,     cards[1]);
        lv_obj_set_parent(lbl_return,   cards[1]);
        lv_obj_set_parent(lbl_req,      cards[1]);
        /* equal height: the CH card (4 lines) sets it, bottoms stay on one line */
        lv_obj_update_layout(cards[1]);
        lv_coord_t hh = lv_obj_get_height(cards[1]);
        lv_obj_set_height(cards[0], hh);
        lv_obj_update_layout(cards[0]);
    }

    /* "Advanced" button */
    lv_obj_t * adv = lv_btn_create(scr_root);
    /* width follows the label (16 px font on Toon 1), never less than the old 140 */
    lv_obj_set_size(adv, LV_SIZE_CONTENT, SY(44));
    lv_obj_set_style_min_width(adv, SX(140), 0);
    lv_obj_set_style_pad_hor(adv, SX(14), 0);
    lv_obj_align(adv, LV_ALIGN_BOTTOM_RIGHT, -SX(20), -SY(20));
    lv_obj_set_style_bg_color(adv, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_add_event_cb(adv, on_open_advanced, LV_EVENT_CLICKED, NULL);
    lv_obj_t * advl = lv_label_create(adv);
    lv_obj_set_style_text_color(advl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(advl, SF(18), 0);
    lv_label_set_text(advl, tr("Geavanceerd", "Advanced"));
    lv_obj_center(advl);

    /* ReToon's thermostat off: above the room temperature, under the clock */
    rt_hvac = NULL;
    if (rt_hvac_ui_active()) {
        rt_hvac = rt_hvac_banner_create(scr_root, RT_HVAC_W, 20);
        lv_obj_align(rt_hvac, LV_ALIGN_TOP_MID, 0, RT_HVAC_Y);
    }

    if (!refresh_timer) refresh_timer = lv_timer_create(refresh_cb, 500, NULL);
    return scr_root;
}
