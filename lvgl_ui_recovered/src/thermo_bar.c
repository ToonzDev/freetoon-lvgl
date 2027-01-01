/* See thermo_bar.h. */
#include "thermo_bar.h"
#include "screens.h"
#include "display.h"
#include "i18n.h"
#include "settings.h"
#include "theme.h"
#include "ui_style.h"
#include "ui_lazy.h"
#include "thermo_quick.h"
#include "thermo_ring.h"
#include "preset_temps.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>

#define T1 (DISP_VER < 600)
#define PURPLE 0xa864ff                                   /* the bar of Weg, as in the schedule and on the stands */

typedef struct { int w, h, tall; lv_obj_t * chip, * chip_bar, * chip_l, * text, * text2, * stop, * stop_l; } bar_t;

static int text_w(const char * t, const lv_font_t * f) { return lv_txt_get_width(t, (uint32_t)strlen(t), f, 0, LV_TEXT_FLAG_NONE); }

static lv_obj_t * label(lv_obj_t * p, const lv_font_t * f, uint32_t col) {
    lv_obj_t * l = lv_label_create(p);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    lv_obj_clear_flag(l, LV_OBJ_FLAG_CLICKABLE);
    return l;
}

static void on_delete(lv_event_t * e) {
    if (lv_event_get_target(e) != lv_event_get_current_target(e)) return;
    free(lv_event_get_user_data(e));
}

lv_obj_t * thermo_bar_create(lv_obj_t * parent, int x, int y, int w, int h, lv_event_cb_t on_open) {
    bar_t * b = calloc(1, sizeof *b);
    if (!b) return NULL;
    b->tall = h >= 110 || (w < 300 && h >= 74);
    if (!b->tall && h > 46) { y += (h - 46) / 2; h = 46; }        /* one line: not higher than a button row */
    b->w = w; b->h = h;
    lv_obj_t * o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, w, h);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_style_radius(o, 10, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(o, 2, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(o, b);
    lv_obj_add_event_cb(o, on_delete, LV_EVENT_DELETE, b);
    if (on_open) lv_obj_add_event_cb(o, on_open, LV_EVENT_CLICKED, NULL);

    const lv_font_t * fs = T1 ? &lv_font_montserrat_12 : &lv_font_montserrat_14;
    b->chip = lv_obj_create(o);                           /* Weg 17.0°: the stand the holiday holds, with its temperature */
    lv_obj_remove_style_all(b->chip);
    lv_obj_set_style_radius(b->chip, 8, 0);
    lv_obj_set_style_bg_opa(b->chip, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(b->chip, 2, 0);
    lv_obj_set_style_border_color(b->chip, lv_color_hex(PURPLE), 0);
    lv_obj_clear_flag(b->chip, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    b->chip_bar = lv_obj_create(b->chip);
    lv_obj_remove_style_all(b->chip_bar);
    lv_obj_set_size(b->chip_bar, 5, 14);
    lv_obj_set_style_radius(b->chip_bar, 2, 0);
    lv_obj_set_style_bg_color(b->chip_bar, lv_color_hex(PURPLE), 0);
    lv_obj_set_style_bg_opa(b->chip_bar, LV_OPA_COVER, 0);
    lv_obj_clear_flag(b->chip_bar, LV_OBJ_FLAG_CLICKABLE);
    b->chip_l = label(b->chip, fs, 0xffffff);

    b->text  = label(o, T1 ? &lv_font_montserrat_14 : &lv_font_montserrat_16, 0);
    b->text2 = label(o, fs, 0xffffff);

    b->stop = lv_btn_create(o);                           /* opens the thermostat screen: the three dots say so */
    lv_obj_set_style_radius(b->stop, 8, 0);
    lv_obj_set_style_shadow_width(b->stop, 0, 0);
    lv_obj_set_style_border_width(b->stop, 0, 0);
    lv_obj_set_style_bg_color(b->stop, lv_color_hex(THEME_BTN_ACCENT), 0);
    if (on_open) lv_obj_add_event_cb(b->stop, on_open, LV_EVENT_CLICKED, NULL);
    b->stop_l = label(b->stop, fs, 0xffffff);
    lv_label_set_text(b->stop_l, tr("Stoppen...", "Stop..."));
    lv_obj_center(b->stop_l);
    thermo_bar_update(o);
    return o;
}

void thermo_bar_update(lv_obj_t * o) {
    bar_t * b = o ? lv_obj_get_user_data(o) : NULL;
    if (!b) return;
    int lm = settings.home_light_mode;
    lv_obj_set_style_bg_color(o, lv_color_hex(lm ? UI_AMBER_BG : 0x463a24), 0);
    lv_obj_set_style_border_color(o, lv_color_hex(UI_AMBER), 0);
    lv_obj_set_style_bg_color(b->chip, lv_color_hex(THERMO_STAND_BG), 0);
    lv_obj_set_style_text_color(b->chip_l, lv_color_hex(lm ? 0x1e2838 : 0xffffff), 0);
    lv_obj_set_style_text_color(b->text, lv_color_hex(lm ? 0x1e2838 : UI_AMBER), 0);
    lv_obj_set_style_text_color(b->text2, lv_color_hex(lm ? 0x1e2838 : 0xffffff), 0);

    struct tm tm; time_t u = (time_t)settings.holiday_until; localtime_r(&u, &tm);
    char when[48], day[32], weg[24];
    snprintf(day, sizeof day, "%d %s", tm.tm_mday, i18n_month_short(tm.tm_mon));
    snprintf(when, sizeof when, "%s %02d:%02d", day, tm.tm_hour, tm.tm_min);
    int wt = preset_temps_get(3);                         /* Weg */
    if (wt >= 500) snprintf(weg, sizeof weg, tr("Weg %d.%d\xC2\xB0", "Away %d.%d\xC2\xB0"), wt / 100, wt / 10 % 10);
    else           snprintf(weg, sizeof weg, "%s", tr("Weg", "Away"));
    const lv_font_t * fs = lv_obj_get_style_text_font(b->chip_l, 0);
    const char * stop = tr("Stoppen...", "Stop...");
    /* the stand and the button are equally wide: as wide as the wider of the two needs */
    int cneed = 8 + 5 + 6 + text_w(weg, fs) + 10, sneed = text_w(stop, fs) + 24;
    int bw = cneed > sneed ? cneed : sneed;
    int ch = b->tall ? 32 : 30;
    lv_label_set_text(b->chip_l, weg);
    lv_label_set_text(b->stop_l, stop);

    if (b->tall) {                                        /* a card: the words, the end, the stand, and the button at the bottom */
        int pad = 10, aw = b->w - 4 - 2 * pad;
        const lv_font_t * ft[4] = { &lv_font_montserrat_20, &lv_font_montserrat_16, &lv_font_montserrat_14, &lv_font_montserrat_12 };
        const char * title = tr("Vakantie", "Holiday");
        int k = T1 ? 1 : 0;
        while (k < 3 && text_w(title, ft[k]) > aw) k++;
        char d2[48];
        snprintf(d2, sizeof d2, tr("tot %s", "until %s"), when);
        if (text_w(d2, fs) > aw) snprintf(d2, sizeof d2, tr("tot %s", "until %s"), day);
        if (text_w(d2, fs) > aw) d2[0] = 0;
        if (bw > aw) {                                    /* a narrow card: a shorter stand and button */
            char w2[24];
            snprintf(w2, sizeof w2, tr("Weg %d\xC2\xB0", "Away %d\xC2\xB0"), wt / 100);
            if (wt < 500 || 19 + text_w(w2, fs) > aw) snprintf(w2, sizeof w2, "%s", tr("Weg", "Away"));
            lv_label_set_text(b->chip_l, w2);
            lv_label_set_text(b->stop_l, text_w("Stop...", fs) + 12 <= aw ? "Stop..." : "...");
            bw = aw;
        }
        int th = lv_font_get_line_height(ft[k]), fh = lv_font_get_line_height(fs), inner = b->h - 4;
        int no_title = text_w(title, ft[3]) > aw;
        if (no_title) { title = ""; d2[0] = 0; }
        int has_date = d2[0] != 0, has_chip = 1;
        int need = pad + th + 4 + (has_date ? fh + 6 : 0) + ch + 6 + (has_chip ? ch + 6 : 0) + pad;
        if (need > inner) { has_chip = 0; need -= ch + 6; }                 /* no room: the stand goes first, then the date */
        if (need > inner && has_date) { has_date = 0; need -= fh + 6; }
        lv_obj_set_style_text_font(b->text, ft[k], 0);
        lv_label_set_long_mode(b->text, LV_LABEL_LONG_CLIP);
        lv_label_set_long_mode(b->text2, LV_LABEL_LONG_CLIP);
        lv_obj_set_width(b->text, aw); lv_obj_set_width(b->text2, aw);
        lv_label_set_text(b->text, title);
        lv_label_set_text(b->text2, d2);
        lv_obj_clear_flag(b->text2, LV_OBJ_FLAG_HIDDEN);
        if (!has_date) lv_obj_add_flag(b->text2, LV_OBJ_FLAG_HIDDEN);
        if (!has_chip) lv_obj_add_flag(b->chip, LV_OBJ_FLAG_HIDDEN); else lv_obj_clear_flag(b->chip, LV_OBJ_FLAG_HIDDEN);
        if (no_title) { th = 0; lv_obj_add_flag(b->text, LV_OBJ_FLAG_HIDDEN); } else lv_obj_clear_flag(b->text, LV_OBJ_FLAG_HIDDEN);
        lv_obj_align(b->text, LV_ALIGN_TOP_LEFT, pad, pad - 2);
        lv_obj_align_to(b->text2, b->text, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 4);
        lv_obj_set_size(b->chip, aw, ch);
        lv_obj_align(b->chip_bar, LV_ALIGN_LEFT_MID, 6, 0);
        lv_obj_align(b->chip_l, LV_ALIGN_CENTER, 6, 0);
        if (no_title) lv_obj_align(b->chip, LV_ALIGN_TOP_LEFT, pad - 2, pad - 2);
        else lv_obj_align_to(b->chip, has_date ? b->text2 : b->text, LV_ALIGN_OUT_BOTTOM_LEFT, 0, has_date ? 6 : 8);
        lv_obj_set_size(b->stop, aw, ch);
        lv_obj_align(b->stop, LV_ALIGN_BOTTOM_LEFT, pad - 2, -(pad - 2));
        lv_obj_center(b->stop_l);
        return;
    }
    {   /* a narrow bar: a shorter stand ("Weg 17°", "Weg") and button ("Stop...", "...") until both fit */
        char w2[24];
        snprintf(w2, sizeof w2, tr("Weg %d\xC2\xB0", "Away %d\xC2\xB0"), wt / 100);
        const char * cl[4] = { weg, w2, w2, tr("Weg", "Away") }, * sl[4] = { stop, stop, "Stop...", "Stop..." };
        int n = 0;
        for (; n < 4; n++) {
            if (n == 1 && wt < 500) continue;
            int c2 = 8 + 5 + 6 + text_w(cl[n], fs) + 10, s2 = text_w(sl[n], fs) + 24;
            bw = c2 > s2 ? c2 : s2;
            if (2 * bw + 26 <= b->w) break;
        }
        if (n == 4) n = 3;
        lv_label_set_text(b->chip_l, cl[n]);
        lv_label_set_text(b->stop_l, sl[n]);
    }
    lv_obj_set_size(b->chip, bw, ch);
    lv_obj_set_size(b->stop, bw, ch);
    lv_obj_align(b->chip_bar, LV_ALIGN_LEFT_MID, 6, 0);
    lv_obj_align(b->chip_l, LV_ALIGN_CENTER, 6, 0);
    lv_obj_center(b->stop_l);
    lv_label_set_text(b->text2, "");
    lv_obj_add_flag(b->text2, LV_OBJ_FLAG_HIDDEN);
    /* one line: [Weg 17.0°] text ... [Stoppen...]; the text as long as it fits: date and time, the date, or the word */
    const lv_font_t * f = lv_obj_get_style_text_font(b->text, 0);
    int avail = b->w - 4 - 8 - bw - 10 - 8 - bw - 8;
    char t[64];
    snprintf(t, sizeof t, tr("Vakantie tot %s", "Holiday until %s"), when);
    if (text_w(t, f) > avail) snprintf(t, sizeof t, tr("Vakantie tot %s", "Holiday until %s"), day);
    if (text_w(t, f) > avail) snprintf(t, sizeof t, "%s", tr("Vakantie", "Holiday"));
    if (text_w(t, f) > avail) t[0] = 0;
    lv_label_set_text(b->text, t);
    lv_obj_align(b->chip, LV_ALIGN_LEFT_MID, 8, 0);
    lv_obj_align(b->text, LV_ALIGN_LEFT_MID, 8 + bw + 10, 0);
    lv_obj_align(b->stop, LV_ALIGN_RIGHT_MID, -8, 0);
}
