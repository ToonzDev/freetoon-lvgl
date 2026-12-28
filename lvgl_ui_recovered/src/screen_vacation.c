/* Vacation page (thermostat screen > "Vakantie..."): the Toon goes to Away (held) until a day and hour,
 * then the weekly program takes over again (thermo_quick.c). A month calendar picks the day (up to
 * 60 days ahead), - and + step the hour. The days the Toon is away are blue.
 * Not in the web build: the end time is kept by the Toon itself. */
#include "screens.h"
#include "i18n.h"
#include "display.h"
#include "boxtalk.h"
#include "settings.h"
#include "theme.h"
#include "ui_lazy.h"
#include "ui_style.h"
#include "ui_page.h"
#include "pin_modal.h"
#include "schedule.h"
#include "preset_temps.h"
#include "thermo_quick.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

#define MX(x) ((lv_coord_t)((x) * DISP_HOR / 800))     /* the mock-ups are drawn on 800 x 480 */
#define MY(y) ((lv_coord_t)((y) * DISP_VER / 480))
#define MAX_DAYS 60

static lv_obj_t * scr_root;
static lv_obj_t * cell[42], * cell_lbl[42];
static lv_obj_t * lbl_month, * lbl_date, * lbl_over, * lbl_hour, * lbl_note;
static lv_obj_t * btn_left, * btn_right, * btn_prev, * btn_next;
static time_t  hol_until;        /* the chosen return time */
static time_t  hol_start_val;    /* what it was when the page opened (an active holiday) */
static int     view_y, view_m;  /* the month on show: year, 0..11 */
static int     active;           /* a holiday is running */

static time_t at(int y, int m, int d, int hour) {
    struct tm tm = {0};
    tm.tm_year = y - 1900; tm.tm_mon = m; tm.tm_mday = d; tm.tm_hour = hour; tm.tm_isdst = -1;
    return mktime(&tm);
}
static int mdays(int y, int m) {
    static const int dm[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    int n = dm[m];
    if (m == 1 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) n = 29;
    return n;
}
static void clamp_until(void) {
    time_t now = time(NULL);
    if (hol_until < now + 3600) {                    /* at least an hour ahead: the next full hour after that */
        struct tm tm; time_t t = now + 3600; localtime_r(&t, &tm);
        hol_until = at(tm.tm_year + 1900, tm.tm_mon, tm.tm_mday, tm.tm_hour + 1);
    }
    if (hol_until > now + (time_t)MAX_DAYS * 86400) hol_until = now + (time_t)MAX_DAYS * 86400;
}

static void paint(void) {
    time_t now = time(NULL);
    struct tm tn, th;
    localtime_r(&now, &tn);
    localtime_r(&hol_until, &th);
    int first_wday = 0;
    { time_t f = at(view_y, view_m, 1, 12); struct tm tf; localtime_r(&f, &tf); first_wday = (tf.tm_wday + 6) % 7; }
    int nd = mdays(view_y, view_m);
    time_t today0 = at(tn.tm_year + 1900, tn.tm_mon, tn.tm_mday, 0);
    time_t sel0   = at(th.tm_year + 1900, th.tm_mon, th.tm_mday, 0);
    time_t far0   = now + (time_t)MAX_DAYS * 86400;
    char b[48];
    snprintf(b, sizeof b, "%s %d", i18n_month_long(view_m), view_y);
    ui_label_set_text(lbl_month, b);
    for (int i = 0; i < 42; i++) {
        int d = i - first_wday + 1;
        if (d < 1 || d > nd) { ui_obj_add_flag(cell[i], LV_OBJ_FLAG_HIDDEN); continue; }
        ui_obj_clear_flag(cell[i], LV_OBJ_FLAG_HIDDEN);
        time_t d0 = at(view_y, view_m, d, 0);
        int usable = d0 >= today0 && d0 <= far0;
        int is_sel = d0 == sel0;
        int away = d0 >= today0 && d0 < sel0;
        uint32_t bg = is_sel ? THEME_BTN_ACCENT : away ? 0x28507e : usable ? (settings.home_light_mode ? 0xd0d8e2 : THEME_BTN_BG) : THEME_ROW_BG;
        uint32_t fg = !usable ? THEME_TEXT_MUTED : (is_sel || away) ? 0xffffff : THEME_TEXT_HI;
        if (is_sel) bg = 0x3377cc;
        ui_obj_set_style_bg_color(cell[i], lv_color_hex(bg), 0);
        ui_obj_set_style_border_width(cell[i], is_sel ? 2 : 0, 0);
        ui_obj_set_style_text_color(cell_lbl[i], lv_color_hex(fg), 0);
        snprintf(b, sizeof b, "%d", d);
        ui_label_set_text(cell_lbl[i], b);
        if (usable) lv_obj_add_flag(cell[i], LV_OBJ_FLAG_CLICKABLE); else lv_obj_clear_flag(cell[i], LV_OBJ_FLAG_CLICKABLE);
    }
    /* previous / next month only inside the range now .. now + 60 days */
    int cur_y = tn.tm_year + 1900, cur_m = tn.tm_mon;
    struct tm tfar; localtime_r(&far0, &tfar);
    int can_prev = view_y * 12 + view_m > cur_y * 12 + cur_m;
    int can_next = view_y * 12 + view_m < (tfar.tm_year + 1900) * 12 + tfar.tm_mon;
    lv_obj_set_style_opa(btn_prev, can_prev ? LV_OPA_COVER : LV_OPA_30, 0);
    lv_obj_set_style_opa(btn_next, can_next ? LV_OPA_COVER : LV_OPA_30, 0);

    snprintf(b, sizeof b, "%s %d %s", i18n_day_short(th.tm_wday), th.tm_mday, i18n_month_short(th.tm_mon));
    ui_label_set_text(lbl_date, b);
    snprintf(b, sizeof b, "%02d:00", th.tm_hour);
    ui_label_set_text(lbl_hour, b);
    long left = (long)(hol_until - now), days = left / 86400;
    if (days >= 14 && days % 7 == 0)  snprintf(b, sizeof b, tr("over %ld weken", "in %ld weeks"), days / 7);
    else if (days >= 1)               snprintf(b, sizeof b, days == 1 ? tr("over %ld dag", "in %ld day") : tr("over %ld dagen", "in %ld days"), days);
    else                              snprintf(b, sizeof b, tr("over %ld uur", "in %ld hours"), left / 3600);
    ui_label_set_text(lbl_over, b);

    int changed = hol_until != hol_start_val;
    lv_obj_t * pb = btn_right;                       /* Start vakantie / Datum opslaan */
    int enabled = active ? changed : 1;
    lv_obj_set_style_opa(pb, enabled ? LV_OPA_COVER : LV_OPA_40, 0);
    if (enabled) lv_obj_add_flag(pb, LV_OBJ_FLAG_CLICKABLE); else lv_obj_clear_flag(pb, LV_OBJ_FLAG_CLICKABLE);
}

static void on_cell(lv_event_t * e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    int first_wday;
    { time_t f = at(view_y, view_m, 1, 12); struct tm tf; localtime_r(&f, &tf); first_wday = (tf.tm_wday + 6) % 7; }
    int d = i - first_wday + 1;
    if (d < 1 || d > mdays(view_y, view_m)) return;
    struct tm th; localtime_r(&hol_until, &th);
    hol_until = at(view_y, view_m, d, th.tm_hour);
    clamp_until();
    paint();
}
static void on_month(lv_event_t * e) {
    int dir = (int)(intptr_t)lv_event_get_user_data(e);
    time_t now = time(NULL); struct tm tn, tf;
    localtime_r(&now, &tn);
    time_t far0 = now + (time_t)MAX_DAYS * 86400; localtime_r(&far0, &tf);
    int v = view_y * 12 + view_m + dir;
    if (v < (tn.tm_year + 1900) * 12 + tn.tm_mon || v > (tf.tm_year + 1900) * 12 + tf.tm_mon) return;
    view_y = v / 12; view_m = v % 12;
    paint();
}
static void on_hour(lv_event_t * e) {
    int dir = (int)(intptr_t)lv_event_get_user_data(e);
    time_t n = hol_until + dir * 3600, now = time(NULL);
    if (n < now + 3600 || n > now + (time_t)MAX_DAYS * 86400) return;
    hol_until = n;
    struct tm th; localtime_r(&hol_until, &th);
    view_y = th.tm_year + 1900; view_m = th.tm_mon;
    paint();
}

/* The page closes after the PIN: the PIN prompt is on this page, so closing first took the prompt with it and nothing
 * happened. */
static void start_apply(void * c) { (void)c; thermo_holiday_start(hol_until); ui_pop(); }
static void stop_apply(void * c)  { (void)c; thermo_holiday_stop(); ui_pop(); }
static void on_right(lv_event_t * e) {            /* Start vakantie / Datum opslaan */
    (void)e;
    pin_gate(start_apply, NULL);
}
static void on_left(lv_event_t * e) {             /* Terug / Stop vakantie */
    (void)e;
    if (active) pin_gate(stop_apply, NULL);
    else        ui_pop();
}

static void on_delete(lv_event_t * e) {
    if (lv_event_get_target(e) != scr_root) return;
    scr_root = NULL;
}

static lv_obj_t * mk_btn(lv_obj_t * par, int x, int y, int w, int h, uint32_t bg, const char * txt, const lv_font_t * f,
                         lv_event_cb_t cb, intptr_t ud, lv_obj_t ** lbl) {
    lv_obj_t * b = lv_btn_create(par);
    lv_obj_set_size(b, MX(w), MY(h));
    lv_obj_set_pos(b, MX(x), MY(y));
    lv_obj_set_style_radius(b, 10, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
    lv_obj_set_style_border_color(b, lv_color_hex(settings.home_light_mode ? 0x1e2838 : 0xffffff), 0);
    lv_obj_set_style_border_width(b, 0, 0);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)ud);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_center(l);
    if (lbl) *lbl = l;
    return b;
}
static lv_obj_t * mk_label(lv_obj_t * par, const lv_font_t * f, uint32_t col) {
    lv_obj_t * l = lv_label_create(par);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    lv_label_set_text(l, "");
    return l;
}

lv_obj_t * screen_vacation_create(void) {
    ui_page_t pg = ui_page_create(tr("Vakantie", "Holiday"), 0);
    scr_root = pg.root;
    lv_obj_add_event_cb(scr_root, on_delete, LV_EVENT_DELETE, NULL);
    active = thermo_holiday_active();
    time_t now = time(NULL);
    if (active) hol_until = (time_t)settings.holiday_until;
    else {                                            /* a week ahead at 17:00 */
        struct tm tm; time_t t = now + 7 * 86400; localtime_r(&t, &tm);
        hol_until = at(tm.tm_year + 1900, tm.tm_mon, tm.tm_mday, 17);
    }
    clamp_until();
    hol_start_val = active ? hol_until : 0;
    { struct tm th; localtime_r(&hol_until, &th); view_y = th.tm_year + 1900; view_m = th.tm_mon; }

    /* the month: arrows and name */
    btn_prev = mk_btn(scr_root, 24, 64, 60, 48, THEME_BTN_BG, LV_SYMBOL_LEFT, SF(18), on_month, -1, NULL);
    btn_next = mk_btn(scr_root, 384, 64, 60, 48, THEME_BTN_BG, LV_SYMBOL_RIGHT, SF(18), on_month, 1, NULL);
    lbl_month = mk_label(scr_root, SF(18), THEME_TEXT_HI);
    lv_obj_set_width(lbl_month, MX(280));
    lv_obj_set_style_text_align(lbl_month, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(lbl_month, MX(94), MY(78));
    for (int i = 0; i < 7; i++) {                     /* Monday first, as the week schedule */
        lv_obj_t * l = mk_label(scr_root, SF(12), THEME_TEXT_DIM);
        lv_label_set_text(l, schedule_day_short(i));
        lv_obj_set_width(l, MX(60));
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_pos(l, MX(24 + i * 60), MY(120));
    }
    for (int i = 0; i < 42; i++)
        cell[i] = mk_btn(scr_root, 26 + (i % 7) * 60, 140 + (i / 7) * 52, 56, 46, THEME_BTN_BG, "", SF(18), on_cell, i, &cell_lbl[i]);
    lv_obj_t * leg = mk_label(scr_root, SF(12), THEME_TEXT_DIM);
    lv_label_set_text(leg, tr("Vakantie is tot maximaal 60 dagen vooruit", "A holiday is up to 60 days ahead at most"));
    lv_obj_align(leg, LV_ALIGN_BOTTOM_LEFT, MX(24), -MY(6));

    /* the right side: the return time */
    lv_obj_t * card = lv_obj_create(scr_root);
    lv_obj_set_size(card, MX(306), MY(300));
    lv_obj_set_pos(card, MX(470), MY(76));
    lv_obj_set_style_bg_color(card, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_radius(card, 12, 0);
    lv_obj_set_style_pad_all(card, 0, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t * t = mk_label(card, SF(16), THEME_TEXT_DIM);
    lv_label_set_text(t, tr("Terug op", "Back on"));
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, MY(14));
    lbl_date = mk_label(card, SF(36), THEME_TEXT_HI);
    lv_obj_align(lbl_date, LV_ALIGN_TOP_MID, 0, MY(40));
    lbl_over = mk_label(card, SF(16), THEME_TEXT_DIM);
    lv_obj_align(lbl_over, LV_ALIGN_TOP_MID, 0, MY(92));
    t = mk_label(card, SF(16), THEME_TEXT_DIM);
    lv_label_set_text(t, tr("Tijd", "Time"));
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, MY(126));
    mk_btn(card, 10, 150, 84, 64, THEME_BTN_ACCENT, LV_SYMBOL_MINUS, SF(24), on_hour, -1, NULL);
    mk_btn(card, 212, 150, 84, 64, THEME_BTN_ACCENT, LV_SYMBOL_PLUS, SF(24), on_hour, 1, NULL);
    lbl_hour = mk_label(card, SF(28), THEME_TEXT_HI);
    lv_obj_align(lbl_hour, LV_ALIGN_TOP_MID, 0, MY(166));
    lbl_note = mk_label(card, SF(12), THEME_TEXT_DIM);
    char n[160];
    int away_c = preset_temps_get(3);
    if (away_c < 500) away_c = 1500;
    snprintf(n, sizeof n, tr("De Toon staat zolang op Weg (%.1f\xC2\xB0).\nDaarna volgt hij weer het programma.",
                             "The Toon is on Away (%.1f\xC2\xB0) until then.\nThen it follows the programme again."), away_c / 100.0);
    lv_label_set_text(lbl_note, n);
    lv_obj_set_style_text_align(lbl_note, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(lbl_note, LV_ALIGN_TOP_MID, 0, MY(236));

    btn_left = mk_btn(scr_root, 470, 392, 148, 60, active ? UI_BAD_BG : THEME_BTN_BG,
                      active ? tr("Stop vakantie", "End holiday") : tr("Terug", "Back"), SF(18), on_left, 0, NULL);
    btn_right = mk_btn(scr_root, 628, 392, 148, 60, UI_OK_BG,
                       active ? tr("Datum opslaan", "Save date") : tr("Start vakantie", "Start holiday"), SF(18), on_right, 0, NULL);
    paint();
    return scr_root;
}
