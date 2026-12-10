/*
 * Weekly schedule screen.
 *
 * Layout:
 *   Header:        back btn, "Schedule" title.
 *   Day chips:     [Mon][Tue][Wed][Thu][Fri][Sat][Sun] — selected highlighted.
 *   Timeline grid: 7 rows × 24h, colored blocks per entry, "now" marker.
 *   Day detail:    list of switch points for the selected day, each row has
 *                  time + state + [Edit] + [Delete]. Bottom: [+ Add point].
 *
 * Edit modal: time + state buttons, [Save] / [Cancel] / [Delete].
 *
 * On any change we call schedule_save() which writes back via hcb_config.
 */
#include "screens.h"
#include "i18n.h"
#include "display.h"
#include "schedule.h"
#include "settings.h"
#include "theme.h"
#include "boxtalk.h"
#include "thermostat.h"
#include "pin_modal.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

static lv_obj_t * scr_root = NULL;
static int selected_day = 0;      /* 0=Mon..6=Sun */
static lv_obj_t * day_chips[7];
static lv_obj_t * timeline_box;   /* parent of all schedule rectangles */
static lv_obj_t * timeline_now_line;
static lv_obj_t * hour_labels[5] = {NULL};
static lv_obj_t * day_list;       /* parent of switch-point rows */
static lv_timer_t * refresh_timer = NULL;
static lv_obj_t * sw_preheat = NULL;
static lv_obj_t * lbl_preheat = NULL;

/* Layout constants — VERTICAL orientation: one column per weekday, time
 * runs top→bottom (00:00 at top, 24:00 at bottom). Reads like a planner.
 * Adapts to Toon 1 (800x480) and Toon 2 (1024x600). */
#define TL_BOX_X      ((DISP_HOR < 900) ? 46 : 60)
#define TL_BOX_Y      ((DISP_VER < 550) ? 98 : 118)
#define TL_COL_W      ((DISP_HOR < 900) ? 102 : 126)
#define TL_HOUR_PX    ((DISP_VER < 550) ? 7 : 10)
#define TL_H          (24 * TL_HOUR_PX)
#define TL_W          (7 * TL_COL_W)
#define TL_PAD_TOP    0
#define TL_PAD_BOTTOM 0
#define TL_PAD_LEFT   0
#define TL_PAD_RIGHT  0

/* Forward decls */
static void rebuild_day_list(void);
static void rebuild_timeline(void);
static void show_edit_modal(int idx);   /* idx<0 = add new */
static void on_copy_day(lv_event_t * e);

/* #125: the program as last drawn (schedule_signature()). The 1 s refresh
 * redraws when the program in memory no longer matches it, whoever changed
 * it: POST /api/schedule from a client or the web page (pwa_server.c), a
 * client's state frames from its master (client_link.c), schedule_load(),
 * or on ReToon thermostat.json changed by another tool. */
static unsigned drawn_sig;
static void redraw_program(void) {
    drawn_sig = schedule_signature();      /* before drawing: a change during it shows next tick */
    rebuild_timeline();
    rebuild_day_list();
}

static void on_back(lv_event_t * e) { (void)e; ui_pop(); }

/* ---------- day chips ---------- */
static int chip_day_of(lv_obj_t * c) {
    for (int i = 0; i < 7; i++) if (day_chips[i] == c) return i;
    return -1;
}
static void style_chip(lv_obj_t * c, int sel) {
    lv_obj_set_style_bg_color(c, lv_color_hex(sel ? (settings.home_light_mode ? 0x2563eb : 0x3388aa) : THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(c, lv_color_hex(sel ? (settings.home_light_mode ? 0x1d4ed8 : 0xffffff) : THEME_BORDER), 0);
    lv_obj_set_style_border_width(c, sel ? 2 : 1, 0);
    lv_obj_t * lbl = lv_obj_get_child(c, 0);
    if (lbl) lv_obj_set_style_text_color(lbl, lv_color_hex(sel ? 0xffffff : THEME_TEXT_HI), 0);
}
static void on_chip_tap(lv_event_t * e) {
    int d = chip_day_of(lv_event_get_target(e));
    if (d < 0) return;
    selected_day = d;
    for (int i = 0; i < 7; i++) style_chip(day_chips[i], i == d);
    rebuild_day_list();
}

/* ---------- timeline (vertical layout) ---------- */
static void rebuild_timeline(void) {
    /* Clear all children of timeline_box except the now-line. */
    lv_obj_clean(timeline_box);
    timeline_now_line = NULL;

    /* Subtle vertical day-column divider lines connecting columns with day chips */
    for (int d = 1; d < 7; d++) {
        lv_obj_t * div = lv_obj_create(timeline_box);
        lv_obj_set_size(div, 1, TL_H);
        lv_obj_set_pos(div, d * TL_COL_W, 0);
        lv_obj_set_style_bg_color(div, lv_color_hex(THEME_BORDER), 0);
        lv_obj_set_style_bg_opa(div, LV_OPA_40, 0);
        lv_obj_set_style_border_width(div, 0, 0);
        lv_obj_set_style_radius(div, 0, 0);
        lv_obj_clear_flag(div, LV_OBJ_FLAG_SCROLLABLE);
    }

    /* Horizontal hour gridlines every 6 hours, spanning all 7 day columns. */
    for (int idx = 0, hr = 0; hr <= 24; hr += 6, idx++) {
        int y = hr * TL_HOUR_PX;
        lv_obj_t * tick = lv_obj_create(timeline_box);
        lv_obj_set_size(tick, TL_W, 1);
        lv_obj_set_pos(tick, 0, y);
        lv_obj_set_style_bg_color(tick, lv_color_hex(THEME_BORDER), 0);
        lv_obj_set_style_border_width(tick, 0, 0);
        lv_obj_set_style_radius(tick, 0, 0);
        lv_obj_clear_flag(tick, LV_OBJ_FLAG_SCROLLABLE);

        if (!hour_labels[idx]) {
            hour_labels[idx] = lv_label_create(scr_root);
            lv_label_set_text_fmt(hour_labels[idx], "%02d", hr);
            lv_obj_set_style_text_color(hour_labels[idx], lv_color_hex(THEME_TEXT_DIM), 0);
            lv_obj_set_style_text_font(hour_labels[idx], SF(14), 0);
        }
        lv_obj_set_pos(hour_labels[idx], TL_BOX_X - 26, TL_BOX_Y + TL_PAD_TOP + 1 + y - 7);
    }

    /* Schedule blocks. Each is a vertical rectangle inside its day's
     * column, from start-time at the top to end-time below. Overnight
     * entries split into a "rest of source day" piece + "start of next
     * day" piece. */
    for (int i = 0; i < schedule_count; i++) {
        const schedule_entry_t * e = &schedule_entries[i];
        int s_min = e->start_hour * 60 + e->start_min;
        int e_min = e->end_hour   * 60 + e->end_min;
        int day = e->start_day;
        uint32_t col = schedule_state_color(e->target_state);
        int col_x = day * TL_COL_W + 3;
        int col_w = TL_COL_W - 6;
        if (e->end_day == e->start_day && e_min > s_min) {
            int y1 = (s_min * TL_HOUR_PX) / 60;
            int y2 = (e_min * TL_HOUR_PX) / 60;
            lv_obj_t * b = lv_obj_create(timeline_box);
            lv_obj_set_size(b, col_w, y2 - y1);
            lv_obj_set_pos(b, col_x, y1);
            lv_obj_set_style_bg_color(b, lv_color_hex(col), 0);
            lv_obj_set_style_border_width(b, 0, 0);
            lv_obj_set_style_radius(b, 3, 0);
            lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
        } else {
            /* Overnight — bottom slice on start_day, top slice on end_day. */
            int y1 = (s_min * TL_HOUR_PX) / 60;
            int y_end = TL_H;
            lv_obj_t * b1 = lv_obj_create(timeline_box);
            lv_obj_set_size(b1, col_w, y_end - y1);
            lv_obj_set_pos(b1, col_x, y1);
            lv_obj_set_style_bg_color(b1, lv_color_hex(col), 0);
            lv_obj_set_style_border_width(b1, 0, 0);
            lv_obj_set_style_radius(b1, 3, 0);
            lv_obj_clear_flag(b1, LV_OBJ_FLAG_SCROLLABLE);

            int y2 = (e_min * TL_HOUR_PX) / 60;
            int d2 = e->end_day;
            int col_x2 = d2 * TL_COL_W + 3;
            lv_obj_t * b2 = lv_obj_create(timeline_box);
            lv_obj_set_size(b2, col_w, y2);
            lv_obj_set_pos(b2, col_x2, 0);
            lv_obj_set_style_bg_color(b2, lv_color_hex(col), 0);
            lv_obj_set_style_border_width(b2, 0, 0);
            lv_obj_set_style_radius(b2, 3, 0);
            lv_obj_clear_flag(b2, LV_OBJ_FLAG_SCROLLABLE);
        }
    }

    /* "Now" horizontal stripe across the current day's column. */
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    int wd = tm.tm_wday;            /* 0=Sunday..6=Saturday in tm */
    int toon_day = (wd + 6) % 7;    /* convert to 0=Mon */
    int y_now = ((tm.tm_hour * 60 + tm.tm_min) * TL_HOUR_PX) / 60;
    timeline_now_line = lv_obj_create(timeline_box);
    lv_obj_set_size(timeline_now_line, TL_COL_W - 2, 3);
    lv_obj_set_pos(timeline_now_line, toon_day * TL_COL_W + 1, y_now - 1);
    lv_obj_set_style_bg_color(timeline_now_line, lv_color_hex(settings.home_light_mode ? 0xd97706 : 0xffffff), 0);
    lv_obj_set_style_border_width(timeline_now_line, 0, 0);
    lv_obj_set_style_radius(timeline_now_line, 1, 0);
    lv_obj_clear_flag(timeline_now_line, LV_OBJ_FLAG_SCROLLABLE);
}

/* ---------- per-day list ---------- */
typedef struct { int idx; } row_userdata_t;
static row_userdata_t row_data[SCHEDULE_MAX];

static void on_edit_row(lv_event_t * e) {
    row_userdata_t * rd = (row_userdata_t *)lv_event_get_user_data(e);
    if (rd) show_edit_modal(rd->idx);
}
static void on_add_row(lv_event_t * e) { (void)e; show_edit_modal(-1); }

static void rebuild_day_list(void) {
    lv_obj_clean(day_list);

    lv_obj_t * hdr = lv_label_create(day_list);
    lv_obj_set_style_text_color(hdr, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(hdr, SF(22), 0);
    lv_label_set_text_fmt(hdr, tr("%s - schakelpunten", "%s - switch points"), schedule_day_short(selected_day));
    lv_obj_align(hdr, LV_ALIGN_TOP_LEFT, 0, 0);

    int row_y = 36;
    int row_count = 0;
    for (int i = 0; i < schedule_count; i++) {
        const schedule_entry_t * e = &schedule_entries[i];
        if (e->start_day != selected_day) continue;
        row_data[i].idx = i;

        lv_obj_t * row = lv_obj_create(day_list);
        lv_obj_set_size(row, lv_pct(100), 50);
        lv_obj_set_pos(row, 0, row_y);
        lv_obj_set_style_bg_color(row, lv_color_hex(THEME_CARD_BG), 0);
        lv_obj_set_style_radius(row, 8, 0);
        lv_obj_set_style_border_width(row, 0, 0);
        lv_obj_set_style_pad_all(row, 8, 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        /* color swatch */
        lv_obj_t * sw = lv_obj_create(row);
        lv_obj_set_size(sw, 14, 32);
        lv_obj_align(sw, LV_ALIGN_LEFT_MID, 0, 0);
        lv_obj_set_style_bg_color(sw, lv_color_hex(schedule_state_color(e->target_state)), 0);
        lv_obj_set_style_radius(sw, 4, 0);
        lv_obj_set_style_border_width(sw, 0, 0);

        char buf[64];
        snprintf(buf, sizeof(buf), "%02d:%02d   %s",
                 e->start_hour, e->start_min, schedule_state_name(e->target_state));
        lv_obj_t * lbl = lv_label_create(row);
        lv_obj_set_style_text_color(lbl, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_style_text_font(lbl, SF(22), 0);
        lv_label_set_text(lbl, buf);
        lv_obj_align(lbl, LV_ALIGN_LEFT_MID, 28, 0);

        lv_obj_t * btn = lv_btn_create(row);
        lv_obj_set_size(btn, 110, 40);
        lv_obj_align(btn, LV_ALIGN_RIGHT_MID, -4, 0);
        lv_obj_set_style_bg_color(btn, lv_color_hex(THEME_BTN_ACCENT), 0);
        lv_obj_add_event_cb(btn, on_edit_row, LV_EVENT_CLICKED, &row_data[i]);
        lv_obj_t * btn_lbl = lv_label_create(btn);
        lv_label_set_text(btn_lbl, tr("Wijzig", "Edit"));
        lv_obj_set_style_text_color(btn_lbl, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_center(btn_lbl);

        row_y += 56;
        row_count++;
    }

    if (row_count == 0) {
        lv_obj_t * empty = lv_label_create(day_list);
        lv_obj_set_style_text_color(empty, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(empty, SF(22), 0);
        lv_label_set_text(empty, tr("Geen schakelpunten voor deze dag.", "No switch points for this day."));
        lv_obj_align(empty, LV_ALIGN_TOP_LEFT, 0, 44);
        row_y = 100;
    }

    /* "Add" button at the end */
    lv_obj_t * add = lv_btn_create(day_list);
    /* width follows the label (long English text on Toon 2), never less than the old 180 */
    lv_obj_set_size(add, LV_SIZE_CONTENT, 50);
    lv_obj_set_style_min_width(add, 180, 0);
    lv_obj_set_style_pad_hor(add, 14, 0);
    lv_obj_set_pos(add, 0, row_y + 4);
    lv_obj_set_style_bg_color(add, lv_color_hex(settings.home_light_mode ? 0x2563eb : 0x3388aa), 0);
    lv_obj_set_style_radius(add, 10, 0);
    lv_obj_add_event_cb(add, on_add_row, LV_EVENT_CLICKED, NULL);
    lv_obj_t * add_lbl = lv_label_create(add);
    lv_label_set_text(add_lbl, tr("+ Schakelpunt", "+ Add switch point"));
    lv_obj_set_style_text_color(add_lbl, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_text_font(add_lbl, SF(18), 0);
    lv_obj_center(add_lbl);

    /* "Kopieer dag": this day's switch points to other days (as qt-gui) */
    if (row_count > 0) {
        lv_obj_update_layout(add);                       /* the add button may have grown */
        lv_obj_t * cp = lv_btn_create(day_list);
        lv_obj_set_size(cp, 180, 50);
        lv_obj_set_pos(cp, lv_obj_get_width(add) + 10, row_y + 4);
        lv_obj_set_style_bg_color(cp, lv_color_hex(THEME_BTN_BG), 0);
        lv_obj_set_style_radius(cp, 10, 0);
        lv_obj_add_event_cb(cp, on_copy_day, LV_EVENT_CLICKED, NULL);
        lv_obj_t * cl = lv_label_create(cp);
        lv_label_set_text(cl, tr("Kopieer dag", "Copy day"));
        lv_obj_set_style_text_color(cl, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_style_text_font(cl, SF(18), 0);
        lv_obj_center(cl);
    }
}

/* ---------- copy-day dialog ----------
 * qt-gui's "Kopieer <dag> naar:": pick the target days (the source day is
 * greyed out), Kopiëren replaces their switch points with this day's. */
static lv_obj_t * copy_modal = NULL;
static lv_obj_t * copy_day_btn[7];
static lv_obj_t * copy_msg = NULL;
static unsigned   copy_mask = 0;

static void copy_paint(void) {
    for (int d = 0; d < 7; d++) {
        if (!copy_day_btn[d]) continue;
        int on = (copy_mask >> d) & 1;
        lv_obj_set_style_bg_color(copy_day_btn[d], lv_color_hex(on ? THEME_BTN_ACCENT : THEME_BTN_BG), 0);
        lv_obj_set_style_border_width(copy_day_btn[d], on ? 2 : 0, 0);
    }
}
static void copy_close(void) {
    if (copy_modal) { lv_obj_del_async(copy_modal); copy_modal = NULL; copy_msg = NULL; }
    for (int d = 0; d < 7; d++) copy_day_btn[d] = NULL;
}
static void on_copy_toggle(lv_event_t * e) {
    int d = (int)(intptr_t)lv_event_get_user_data(e);
    if (d == selected_day) return;
    copy_mask ^= 1u << d;
    copy_paint();
}
static void on_copy_quick(lv_event_t * e) {
    unsigned m = (unsigned)(uintptr_t)lv_event_get_user_data(e);
    copy_mask = m & ~(1u << selected_day);
    copy_paint();
}
static void copy_apply(void * ctx) {
    (void)ctx;
    schedule_poll_external();              /* on top of the newest program (#125) */
    int rc = schedule_copy_day(selected_day, copy_mask);
    if (rc == SCHEDULE_COPY_FULL) {
        if (copy_msg) lv_label_set_text_fmt(copy_msg, tr("Te veel schakelpunten (max. %d): kies minder dagen.",
                                                         "Too many switch points (max. %d): pick fewer days."), SCHEDULE_MAX);
        return;
    }
    if (rc != 0) {
        if (copy_msg) lv_label_set_text(copy_msg, tr("Kies eerst een of meer dagen.", "Pick one or more days first."));
        return;
    }
    fprintf(stderr, "[sched] copied %s to day mask 0x%02x\n", schedule_day_short(selected_day), copy_mask);
    if (schedule_save() == 0) redraw_program();
    copy_close();
}
static void on_copy_go(lv_event_t * e) {
    (void)e;
    if (!copy_mask) {
        if (copy_msg) lv_label_set_text(copy_msg, tr("Kies eerst een of meer dagen.", "Pick one or more days first."));
        return;
    }
    pin_gate(copy_apply, NULL);
}
static void on_copy_cancel(lv_event_t * e) { (void)e; copy_close(); }

static lv_obj_t * copy_btn(lv_obj_t * par, const char * txt, int w, int h, const lv_font_t * f,
                           lv_event_cb_t cb, uintptr_t ud) {
    lv_obj_t * b = lv_btn_create(par);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_bg_color(b, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_style_border_color(b, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_radius(b, 10, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)ud);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_center(l);
    return b;
}

static void on_copy_day(lv_event_t * e) {
    (void)e;
    if (copy_modal) return;
    copy_mask = 0;
    int is_small = (DISP_VER < 550);
    copy_modal = lv_obj_create(lv_scr_act());
    lv_obj_set_size(copy_modal, DISP_HOR, DISP_VER);
    lv_obj_set_pos(copy_modal, 0, 0);
    lv_obj_set_style_bg_color(copy_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(copy_modal, 220, 0);
    lv_obj_set_style_border_width(copy_modal, 0, 0);
    lv_obj_set_style_radius(copy_modal, 0, 0);
    lv_obj_set_style_pad_all(copy_modal, 0, 0);
    lv_obj_clear_flag(copy_modal, LV_OBJ_FLAG_SCROLLABLE);

    int pw = is_small ? 660 : 820, ph = is_small ? 340 : 440, pad = is_small ? 14 : 24;
    lv_obj_t * panel = lv_obj_create(copy_modal);
    lv_obj_set_size(panel, pw, ph);
    lv_obj_align(panel, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(panel, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_radius(panel, 16, 0);
    lv_obj_set_style_border_color(panel, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(panel, 1, 0);
    lv_obj_set_style_pad_all(panel, pad, 0);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

    const lv_font_t * fb = is_small ? SF(18) : SF(22);
    lv_obj_t * title = lv_label_create(panel);
    lv_obj_set_style_text_color(title, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(title, is_small ? SF(20) : SF(26), 0);
    lv_label_set_text_fmt(title, tr("Kopieer %s naar:", "Copy %s to:"), schedule_day_short(selected_day));
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 0, 0);

    /* the seven days */
    int inner = pw - 2 * pad, gap = is_small ? 6 : 10;
    int dw = (inner - 6 * gap) / 7, dh = is_small ? 52 : 70;
    for (int d = 0; d < 7; d++) {
        copy_day_btn[d] = copy_btn(panel, schedule_day_short(d), dw, dh, fb, on_copy_toggle, (uintptr_t)d);
        lv_obj_align(copy_day_btn[d], LV_ALIGN_TOP_LEFT, d * (dw + gap), is_small ? 44 : 62);
        if (d == selected_day) {
            lv_obj_add_state(copy_day_btn[d], LV_STATE_DISABLED);
            lv_obj_set_style_bg_opa(copy_day_btn[d], LV_OPA_40, LV_STATE_DISABLED);
        }
    }
    /* quick picks */
    int qw = is_small ? 150 : 190, qh = is_small ? 40 : 50, qy = is_small ? 110 : 152;
    lv_obj_t * q = copy_btn(panel, tr("Werkdagen", "Weekdays"), qw, qh, fb, on_copy_quick, 0x1f);
    lv_obj_align(q, LV_ALIGN_TOP_LEFT, 0, qy);
    q = copy_btn(panel, tr("Weekend", "Weekend"), qw, qh, fb, on_copy_quick, 0x60);
    lv_obj_align(q, LV_ALIGN_TOP_LEFT, qw + gap, qy);
    q = copy_btn(panel, tr("Alle dagen", "All days"), qw, qh, fb, on_copy_quick, 0x7f);
    lv_obj_align(q, LV_ALIGN_TOP_LEFT, 2 * (qw + gap), qy);

    copy_msg = lv_label_create(panel);
    lv_obj_set_width(copy_msg, inner);
    lv_label_set_long_mode(copy_msg, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(copy_msg, is_small ? SF(16) : SF(18), 0);
    lv_obj_set_style_text_color(copy_msg, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_label_set_text(copy_msg, tr("De schakelpunten van de gekozen dagen worden vervangen.",
                                   "The switch points of the chosen days are replaced."));
    lv_obj_align(copy_msg, LV_ALIGN_TOP_LEFT, 0, qy + qh + (is_small ? 12 : 22));

    int bb_h = is_small ? 40 : 56, bb_w = is_small ? 145 : 190;
    lv_obj_t * go = lv_btn_create(panel);
    lv_obj_set_size(go, bb_w, bb_h);
    lv_obj_align(go, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_bg_color(go, lv_color_hex(settings.home_light_mode ? 0x2563eb : 0x3388aa), 0);
    lv_obj_add_event_cb(go, on_copy_go, LV_EVENT_CLICKED, NULL);
    lv_obj_t * l = lv_label_create(go); lv_label_set_text(l, tr("Kopieer", "Copy"));   /* (no ë in the font) */
    lv_obj_set_style_text_color(l, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_text_font(l, fb, 0);
    lv_obj_center(l);
    lv_obj_t * cancel = copy_btn(panel, tr("Annuleren", "Cancel"), bb_w, bb_h, fb, on_copy_cancel, 0);
    lv_obj_align(cancel, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    copy_paint();
}

/* ---------- edit modal ---------- */
typedef struct {
    int idx;            /* -1 = add new */
    int hour;
    int minute;
    int target_state;
    /* the switch point being edited, by its time: the program can change
     * under the open dialog (#125), so the index is looked up again when
     * the edit is applied */
    int orig_day, orig_hour, orig_min;
} edit_state_t;
static edit_state_t  edit_state;
static lv_obj_t *    edit_modal;
static lv_obj_t *    edit_time_lbl;
static lv_obj_t *    edit_state_lbls[4];

static void edit_update_time(void) {
    char b[16];
    snprintf(b, sizeof(b), "%02d:%02d", edit_state.hour, edit_state.minute);
    lv_label_set_text(edit_time_lbl, b);
}
static void edit_update_state_buttons(void) {
    for (int i = 0; i < 4; i++) {
        int active = (i == edit_state.target_state);
        lv_obj_t * btn = lv_obj_get_parent(edit_state_lbls[i]);
        lv_obj_set_style_bg_color(btn,
            lv_color_hex(active ? schedule_state_color(i) : THEME_BTN_BG), 0);
        lv_obj_set_style_border_color(btn,
            lv_color_hex(active ? 0xffffff : THEME_BORDER), 0);
        lv_obj_set_style_border_width(btn, active ? 2 : 1, 0);
    }
}

static void on_hour_inc(lv_event_t * e)   { (void)e; edit_state.hour = (edit_state.hour + 1) % 24;  edit_update_time(); }
static void on_hour_dec(lv_event_t * e)   { (void)e; edit_state.hour = (edit_state.hour + 23) % 24; edit_update_time(); }
static void on_min_inc(lv_event_t * e)    { (void)e; edit_state.minute = (edit_state.minute + 15) % 60; edit_update_time(); }
static void on_min_dec(lv_event_t * e)    { (void)e; edit_state.minute = (edit_state.minute + 45) % 60; edit_update_time(); }

static void on_state_btn(lv_event_t * e) {
    int st = (int)(long)lv_event_get_user_data(e);
    edit_state.target_state = st;
    edit_update_state_buttons();
}

static void close_modal(void) {
    if (edit_modal) { lv_obj_del(edit_modal); edit_modal = NULL; }
}

/* Compute the end-time of an entry as "next switch point on the same day,
   or 23:59 if last." For simplicity new entries default to a 1-hour window. */
static void fill_end_for_new(schedule_entry_t * e) {
    e->end_min  = e->start_min;
    e->end_hour = (e->start_hour + 1) % 24;
    e->end_day  = (e->start_hour + 1 >= 24) ? (e->start_day + 1) % 7 : e->start_day;
}

/* The edited switch point in the program as it is now: the program may have
 * been replaced while the dialog was open (#125). -1 = no longer there. */
static int edit_current_idx(void) {
    if (edit_state.idx < 0) return -1;
    for (int i = 0; i < schedule_count; i++) {
        const schedule_entry_t * e = &schedule_entries[i];
        if (e->start_day == edit_state.orig_day && e->start_hour == edit_state.orig_hour &&
            e->start_min == edit_state.orig_min)
            return i;
    }
    return -1;
}

/* Save + Delete are the only mutation points in this screen — every other
 * handler (chip taps, hour/minute spinners, state buttons) only mutates
 * the scratch `edit_state` struct. PIN-gate just the commits so the user
 * can still browse the schedule and the edit modal freely without being
 * prompted; the prompt fires when they're about to actually change the
 * stored schedule. edit_state is a static so it's still valid when the
 * gated action eventually fires (pin_modal defers asynchronously). */
static void save_apply(void * ctx) {
    (void)ctx;
    /* ReToon: a thermostat.json changed by another tool while the dialog was
     * open is read first, so this edit goes on top of it instead of writing
     * the older program back over it (#125) */
    schedule_poll_external();
    schedule_entry_t ent = {0};
    ent.target_state = edit_state.target_state;
    ent.start_min    = edit_state.minute;
    ent.start_hour   = edit_state.hour;
    ent.start_day    = selected_day;
    int idx = edit_current_idx();
    if (idx >= 0) {
        /* keep existing end-time */
        ent.end_min  = schedule_entries[idx].end_min;
        ent.end_hour = schedule_entries[idx].end_hour;
        ent.end_day  = schedule_entries[idx].end_day;
        schedule_replace(idx, &ent);
    } else {
        /* a new point, or the edited one was removed elsewhere meanwhile:
         * what the user saved goes in as a point of its own */
        fill_end_for_new(&ent);
        schedule_add(&ent);
    }
    if (schedule_save() == 0) redraw_program();
    close_modal();
}
static void on_save(lv_event_t * e) {
    (void)e;
    pin_gate(save_apply, NULL);
}
static void delete_apply(void * ctx) {
    (void)ctx;
    schedule_poll_external();              /* on top of the newest program (#125) */
    int idx = edit_current_idx();          /* gone elsewhere meanwhile: nothing to delete */
    if (idx >= 0) {
        schedule_remove(idx);
        if (schedule_save() == 0) redraw_program();
    }
    close_modal();
}
static void on_delete(lv_event_t * e) {
    (void)e;
    pin_gate(delete_apply, NULL);
}
static void on_cancel(lv_event_t * e) { (void)e; close_modal(); }

static void show_edit_modal(int idx) {
    if (edit_modal) lv_obj_del(edit_modal);

    if (idx >= 0) {
        edit_state.idx          = idx;
        edit_state.hour         = schedule_entries[idx].start_hour;
        edit_state.minute       = schedule_entries[idx].start_min;
        edit_state.target_state = schedule_entries[idx].target_state;
        edit_state.orig_day     = schedule_entries[idx].start_day;
        edit_state.orig_hour    = schedule_entries[idx].start_hour;
        edit_state.orig_min     = schedule_entries[idx].start_min;
    } else {
        edit_state.idx = -1;
        edit_state.hour = 12; edit_state.minute = 0; edit_state.target_state = 0;
    }

    int is_small = (DISP_VER < 550);

    edit_modal = lv_obj_create(lv_scr_act());
    lv_obj_set_size(edit_modal, DISP_HOR, DISP_VER);
    lv_obj_set_pos(edit_modal, 0, 0);
    lv_obj_set_style_bg_color(edit_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(edit_modal, 220, 0);
    lv_obj_set_style_border_width(edit_modal, 0, 0);
    lv_obj_set_style_radius(edit_modal, 0, 0);
    lv_obj_set_style_pad_all(edit_modal, 0, 0);
    lv_obj_clear_flag(edit_modal, LV_OBJ_FLAG_SCROLLABLE);

    int pw = is_small ? 660 : 820;
    int ph = is_small ? 360 : 470;
    int pad = is_small ? 14 : 24;

    lv_obj_t * panel = lv_obj_create(edit_modal);
    lv_obj_set_size(panel, pw, ph);
    lv_obj_align(panel, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(panel, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_radius(panel, 16, 0);
    lv_obj_set_style_border_color(panel, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(panel, 1, 0);
    lv_obj_set_style_pad_all(panel, pad, 0);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * title = lv_label_create(panel);
    lv_obj_set_style_text_color(title, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(title, is_small ? SF(20) : SF(26), 0);
    lv_label_set_text_fmt(title, tr("%s - schakelpunt", "%s - switch point"),
                          schedule_day_short(selected_day));
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 0, 0);

    /* Time editor: big time label on top, buttons below in their own row. */
    edit_time_lbl = lv_label_create(panel);
    lv_obj_set_style_text_color(edit_time_lbl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(edit_time_lbl, is_small ? SF(32) : SF(46), 0);
    edit_update_time();
    lv_obj_align(edit_time_lbl, LV_ALIGN_TOP_MID, 0, is_small ? 16 : 38);

    /* Buttons row (u-, u+, m-, m+) */
    lv_obj_t * b;
    int row_y = is_small ? 62 : 115;
    int tb_w = is_small ? 56 : 72;
    int tb_h = is_small ? 38 : 52;
    int off_far = is_small ? 135 : 190;
    int off_near = is_small ? 46 : 75;

    b = lv_btn_create(panel);
    lv_obj_set_size(b, tb_w, tb_h); lv_obj_align(b, LV_ALIGN_TOP_MID, -off_far, row_y);
    lv_obj_set_style_bg_color(b, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_add_event_cb(b, on_hour_dec, LV_EVENT_CLICKED, NULL);
    lv_obj_t * l = lv_label_create(b); lv_label_set_text(l, tr("u-", "h-"));
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, is_small ? SF(16) : SF(22), 0); lv_obj_center(l);

    b = lv_btn_create(panel);
    lv_obj_set_size(b, tb_w, tb_h); lv_obj_align(b, LV_ALIGN_TOP_MID, -off_near, row_y);
    lv_obj_set_style_bg_color(b, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_add_event_cb(b, on_hour_inc, LV_EVENT_CLICKED, NULL);
    l = lv_label_create(b); lv_label_set_text(l, tr("u+", "h+"));
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, is_small ? SF(16) : SF(22), 0); lv_obj_center(l);

    b = lv_btn_create(panel);
    lv_obj_set_size(b, tb_w, tb_h); lv_obj_align(b, LV_ALIGN_TOP_MID, off_near, row_y);
    lv_obj_set_style_bg_color(b, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_add_event_cb(b, on_min_dec, LV_EVENT_CLICKED, NULL);
    l = lv_label_create(b); lv_label_set_text(l, tr("m-", "m-"));
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, is_small ? SF(16) : SF(22), 0); lv_obj_center(l);

    b = lv_btn_create(panel);
    lv_obj_set_size(b, tb_w, tb_h); lv_obj_align(b, LV_ALIGN_TOP_MID, off_far, row_y);
    lv_obj_set_style_bg_color(b, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_add_event_cb(b, on_min_inc, LV_EVENT_CLICKED, NULL);
    l = lv_label_create(b); lv_label_set_text(l, tr("m+", "m+"));
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, is_small ? SF(16) : SF(22), 0); lv_obj_center(l);

    /* State picker row (4 buttons) */
    const char * names[] = {tr("Comfort", "Comfort"), tr("Thuis", "Home"),
                            tr("Slapen", "Sleep"), tr("Weg", "Away")};
    int inner_w = pw - 2 * pad;
    int gap = is_small ? 8 : 14;
    int sb_w = (inner_w - 3 * gap) / 4;
    int sb_h = is_small ? 44 : 68;
    int sb_y = is_small ? 116 : 205;

    for (int i = 0; i < 4; i++) {
        lv_obj_t * sb = lv_btn_create(panel);
        lv_obj_set_size(sb, sb_w, sb_h);
        lv_obj_set_pos(sb, i * (sb_w + gap), sb_y);
        lv_obj_set_style_radius(sb, 12, 0);
        lv_obj_add_event_cb(sb, on_state_btn, LV_EVENT_CLICKED, (void *)(long)i);
        lv_obj_t * lbl = lv_label_create(sb);
        lv_label_set_text(lbl, names[i]);
        lv_obj_set_style_text_color(lbl, lv_color_hex(0xffffff), 0);
        lv_obj_set_style_text_font(lbl, is_small ? SF(16) : SF(22), 0);
        lv_obj_center(lbl);
        edit_state_lbls[i] = lbl;
    }
    edit_update_state_buttons();

    /* Bottom buttons */
    int bb_h = is_small ? 40 : 56;
    int bb_w = is_small ? 145 : 190;

    lv_obj_t * save = lv_btn_create(panel);
    lv_obj_set_size(save, bb_w, bb_h);
    lv_obj_align(save, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_bg_color(save, lv_color_hex(settings.home_light_mode ? 0x2563eb : 0x3388aa), 0);
    lv_obj_add_event_cb(save, on_save, LV_EVENT_CLICKED, NULL);
    l = lv_label_create(save); lv_label_set_text(l, tr("Opslaan", "Save"));
    lv_obj_set_style_text_color(l, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_text_font(l, is_small ? SF(18) : SF(22), 0);
    lv_obj_center(l);

    if (idx >= 0) {
        lv_obj_t * del = lv_btn_create(panel);
        lv_obj_set_size(del, bb_w, bb_h);
        lv_obj_align(del, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_obj_set_style_bg_color(del, lv_color_hex(0xaa3344), 0);
        lv_obj_add_event_cb(del, on_delete, LV_EVENT_CLICKED, NULL);
        l = lv_label_create(del); lv_label_set_text(l, tr("Verwijderen", "Delete"));
        lv_obj_set_style_text_color(l, lv_color_hex(0xffffff), 0);
        lv_obj_set_style_text_font(l, is_small ? SF(18) : SF(22), 0);
        lv_obj_center(l);
    }

    lv_obj_t * cancel = lv_btn_create(panel);
    lv_obj_set_size(cancel, bb_w, bb_h);
    lv_obj_align(cancel, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_set_style_bg_color(cancel, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_add_event_cb(cancel, on_cancel, LV_EVENT_CLICKED, NULL);
    l = lv_label_create(cancel); lv_label_set_text(l, tr("Annuleren", "Cancel"));
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, is_small ? SF(18) : SF(22), 0);
    lv_obj_center(l);
}

/* Pre-heating toggle in the header. Mirrors qt-gui's week-program tab: the
 * checkbox shows happ_thermstat's own setting (maxPreheatTime > 0) and is only
 * shown while the program runs. Hidden in client mode — the slave cannot
 * change the master's setting. Widgets are touched only when a value changes,
 * so the 1 s refresh doesn't redraw the header every tick. */
static int ph_last_en = -1, ph_last_act = -1, ph_last_vis = -1;

static void update_preheat_ui(void) {
    if (!sw_preheat || !lbl_preheat) return;
    int vis = !settings.client_mode && toon_state.program_state != PROG_MANUAL;
    if (vis != ph_last_vis) {
        if (vis) { lv_obj_clear_flag(sw_preheat, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(lbl_preheat, LV_OBJ_FLAG_HIDDEN); }
        else     { lv_obj_add_flag(sw_preheat, LV_OBJ_FLAG_HIDDEN);   lv_obj_add_flag(lbl_preheat, LV_OBJ_FLAG_HIDDEN); }
        ph_last_vis = vis;
    }
    int en = toon_state.preheating_enabled ? 1 : 0;
    if (en != ph_last_en) {
        if (en) lv_obj_add_state(sw_preheat, LV_STATE_CHECKED);
        else    lv_obj_clear_state(sw_preheat, LV_STATE_CHECKED);
        ph_last_en = en;
    }
    int act = boxtalk_preheat_shown() ? 1 : 0;
    if (act != ph_last_act) {
        lv_label_set_text(lbl_preheat, act ? tr("Voorverwarmen (actief)", "Pre-heating (active)")
                                           : tr("Voorverwarmen", "Pre-heating"));
        lv_obj_set_style_text_color(lbl_preheat,
            lv_color_hex(act ? THEME_WARN_ORANGE : THEME_TEXT_HI), 0);
        ph_last_act = act;
    }
}

static void on_preheat_toggle(lv_event_t * e) {
    (void)e;
    if (!sw_preheat) return;
    int en = lv_obj_has_state(sw_preheat, LV_STATE_CHECKED) ? 1 : 0;
    thermostat_set_preheating(en);
    /* If the send failed, toon_state is unchanged and this flips it back. */
    ph_last_en = -1;
    update_preheat_ui();
}

/* Tapping the label toggles too (bigger touch target). */
static void on_preheat_label_tap(lv_event_t * e) {
    (void)e;
    if (!sw_preheat) return;
    if (lv_obj_has_state(sw_preheat, LV_STATE_CHECKED))
        lv_obj_clear_state(sw_preheat, LV_STATE_CHECKED);
    else
        lv_obj_add_state(sw_preheat, LV_STATE_CHECKED);
    on_preheat_toggle(NULL);
}

/* A finger on the screen (a tap or a scroll of the day list in progress):
 * the rows under it are not rebuilt then. */
static int pointer_down(void) {
    for (lv_indev_t * i = lv_indev_get_next(NULL); i; i = lv_indev_get_next(i))
        if (i->driver && i->driver->type == LV_INDEV_TYPE_POINTER &&
            i->proc.state == LV_INDEV_STATE_PRESSED)
            return 1;
    return 0;
}

/* #125: the program changed elsewhere -> redraw, keeping the selected day
 * and the day list's scroll position. Never while the user is busy here:
 * an open edit or copy dialog (its choices are applied to the program as it
 * is when they are saved, see edit_current_idx) or a finger down; the
 * redraw follows on the first tick after. */
static void follow_program(void) {
    if (edit_modal || copy_modal || pointer_down()) return;
    schedule_poll_external();              /* ReToon: thermostat.json changed by another tool */
    if (schedule_signature() == drawn_sig) return;
    fprintf(stderr, "[sched] program changed elsewhere: redrawing the open schedule screen\n");
    lv_coord_t sy = lv_obj_get_scroll_y(day_list);
    redraw_program();
    lv_obj_update_layout(day_list);
    lv_obj_scroll_to_y(day_list, sy, LV_ANIM_OFF);
}

/* 1 s timer: pre-heating status, a program changed elsewhere and the "now"
 * indicator. */
static void refresh_cb(lv_timer_t * t) {
    (void)t;
    if (!scr_root || lv_scr_act() != scr_root || !timeline_box) return;
    update_preheat_ui();
    follow_program();
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    int wd = tm.tm_wday;
    int toon_day = (wd + 6) % 7;
    int y_now = ((tm.tm_hour * 60 + tm.tm_min) * TL_HOUR_PX) / 60;
    if (!timeline_now_line) {
        timeline_now_line = lv_obj_create(timeline_box);
        lv_obj_set_size(timeline_now_line, TL_COL_W - 2, 3);
        lv_obj_set_style_bg_color(timeline_now_line, lv_color_hex(settings.home_light_mode ? 0xd97706 : 0xffffff), 0);
        lv_obj_set_style_border_width(timeline_now_line, 0, 0);
        lv_obj_set_style_radius(timeline_now_line, 1, 0);
        lv_obj_clear_flag(timeline_now_line, LV_OBJ_FLAG_SCROLLABLE);
    }
    lv_obj_set_pos(timeline_now_line, toon_day * TL_COL_W + 1, y_now - 1);
}

static int scr_light_mode = -1;

lv_obj_t * screen_schedule_create(void) {
    if (scr_root && scr_light_mode == settings.home_light_mode) {
        /* Refresh data each time we enter (in case schedule changed elsewhere) */
        copy_close();                      /* no copy dialog left open from last time */
        schedule_load();
        redraw_program();
        return scr_root;
    }
    if (scr_root) { lv_obj_del(scr_root); scr_root = NULL; }
    copy_modal = copy_msg = NULL;          /* went with the old screen */
    for (int d = 0; d < 7; d++) copy_day_btn[d] = NULL;
    scr_light_mode = settings.home_light_mode;
    memset(hour_labels, 0, sizeof(hour_labels));
    timeline_now_line = NULL;
    sw_preheat = NULL;
    lbl_preheat = NULL;
    ph_last_en = ph_last_act = ph_last_vis = -1;

    schedule_load();

    /* Default selected day to "today" */
    time_t now = time(NULL);
    struct tm tm; localtime_r(&now, &tm);
    selected_day = (tm.tm_wday + 6) % 7;

    scr_root = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_root, lv_color_hex(THEME_BG), 0);
    lv_obj_clear_flag(scr_root, LV_OBJ_FLAG_SCROLLABLE);

    /* Close "X" button + title */
    int x_w = (DISP_VER < 600) ? 60 : 70;
    int x_h = (DISP_VER < 600) ? 46 : 50;
    lv_obj_t * btn_close = lv_btn_create(scr_root);
    lv_obj_set_size(btn_close, x_w, x_h);
    lv_obj_align(btn_close, LV_ALIGN_TOP_RIGHT, SX(-12), SY(12));
    lv_obj_set_style_bg_color(btn_close, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_style_radius(btn_close, 12, 0);
    lv_obj_set_ext_click_area(btn_close, 25);
    lv_obj_add_event_cb(btn_close, on_back, LV_EVENT_CLICKED, NULL);
    lv_obj_t * xl = lv_label_create(btn_close);
    lv_label_set_text(xl, LV_SYMBOL_CLOSE);
    lv_obj_set_style_text_color(xl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(xl, SF(22), 0);
    lv_obj_center(xl);

    lv_obj_t * title = lv_label_create(scr_root);
    lv_obj_set_style_text_color(title, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(title, (DISP_VER < 550) ? SF(24) : SF(28), 0);
    if (settings.client_mode && settings.master_host[0]) {
        lv_label_set_text(title, tr("Programma (Master)", "Schedule (Master)"));
    } else {
        lv_label_set_text(title, tr("Programma", "Schedule"));
    }
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, SX(30), (DISP_VER < 550) ? 14 : SY(18));

    /* Pre-heating toggle, left of the close button. Switch and label are both
     * children of the screen aligned TOP_RIGHT, so their RIGHT edges are
     * fixed and LVGL re-applies the alignment whenever the label's size
     * changes: "Voorverwarmen" -> "Voorverwarmen (actief)" grows to the left.
     * (align_to on a still-empty label, and a flex row, both left the text
     * overlapping the switch or clipped on the left.) */
    const lv_font_t * ph_font = (DISP_VER < 550) ? SF(16) : SF(20);
    int sw_w = (DISP_VER < 550) ? SX(50) : SX(58);
    int sw_h = (DISP_VER < 550) ? 26 : 30;
    int sw_right = SX(-12) - x_w - SX(20);          /* right edge offset of the switch */
    int row_mid  = SY(12) + x_h / 2;                /* vertical centre of the close button */

    sw_preheat = lv_switch_create(scr_root);
    lv_obj_set_size(sw_preheat, sw_w, sw_h);
    lv_obj_align(sw_preheat, LV_ALIGN_TOP_RIGHT, sw_right, row_mid - sw_h / 2);
    lv_obj_set_ext_click_area(sw_preheat, 15);
    lv_obj_add_event_cb(sw_preheat, on_preheat_toggle, LV_EVENT_VALUE_CHANGED, NULL);

    lbl_preheat = lv_label_create(scr_root);
    lv_obj_set_style_text_font(lbl_preheat, ph_font, 0);
    lv_label_set_long_mode(lbl_preheat, LV_LABEL_LONG_CLIP);   /* never wrap */
    lv_obj_set_size(lbl_preheat, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_label_set_text(lbl_preheat, tr("Voorverwarmen", "Pre-heating"));
    lv_obj_align(lbl_preheat, LV_ALIGN_TOP_RIGHT, sw_right - sw_w - SX(12),
                 row_mid - lv_font_get_line_height(ph_font) / 2);
    lv_obj_add_flag(lbl_preheat, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(lbl_preheat, 10);
    lv_obj_add_event_cb(lbl_preheat, on_preheat_label_tap, LV_EVENT_CLICKED, NULL);

    update_preheat_ui();

    /* Day chips — precisely aligned over their corresponding timeline column */
    for (int i = 0; i < 7; i++) {
        lv_obj_t * c = lv_obj_create(scr_root);
        int chip_w = TL_COL_W - 4;
        int chip_h = (DISP_VER < 550) ? 32 : 40;
        int chip_x = TL_BOX_X + TL_PAD_LEFT + 1 + i * TL_COL_W + 2;
        int chip_y = (DISP_VER < 550) ? 56 : 68;

        lv_obj_set_size(c, chip_w, chip_h);
        lv_obj_set_pos(c, chip_x, chip_y);
        lv_obj_set_style_radius(c, 8, 0);
        lv_obj_set_style_pad_all(c, 0, 0);
        lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(c, on_chip_tap, LV_EVENT_CLICKED, NULL);

        lv_obj_t * lbl = lv_label_create(c);
        lv_label_set_text(lbl, schedule_day_short(i));
        lv_obj_set_style_text_font(lbl, (DISP_VER < 550) ? SF(16) : SF(20), 0);
        lv_obj_center(lbl);

        style_chip(c, i == selected_day);
        day_chips[i] = c;
    }

    /* Timeline container — sized with balanced vertical & horizontal padding */
    int box_w = TL_W + TL_PAD_LEFT + TL_PAD_RIGHT + 2;
    int box_h = TL_H + TL_PAD_TOP + TL_PAD_BOTTOM + 2;
    timeline_box = lv_obj_create(scr_root);
    lv_obj_set_size(timeline_box, box_w, box_h);
    lv_obj_set_pos(timeline_box, TL_BOX_X, TL_BOX_Y);
    lv_obj_set_style_bg_color(timeline_box, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_radius(timeline_box, 10, 0);
    lv_obj_set_style_border_color(timeline_box, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(timeline_box, 1, 0);
    lv_obj_set_style_pad_top(timeline_box, TL_PAD_TOP, 0);
    lv_obj_set_style_pad_bottom(timeline_box, TL_PAD_BOTTOM, 0);
    lv_obj_set_style_pad_left(timeline_box, TL_PAD_LEFT, 0);
    lv_obj_set_style_pad_right(timeline_box, TL_PAD_RIGHT, 0);
    lv_obj_clear_flag(timeline_box, LV_OBJ_FLAG_SCROLLABLE);

    /* Day-list container below the timeline */
    int list_y = TL_BOX_Y + box_h + ((DISP_VER < 550) ? 8 : 14);
    int list_h = DISP_VER - list_y - ((DISP_VER < 550) ? 6 : 10);
    day_list = lv_obj_create(scr_root);
    lv_obj_set_size(day_list, box_w, list_h);
    lv_obj_set_pos(day_list, TL_BOX_X, list_y);
    lv_obj_set_style_bg_opa(day_list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(day_list, 0, 0);
    lv_obj_set_style_pad_all(day_list, 0, 0);
    lv_obj_set_style_pad_right(day_list, 14, 0);
    lv_obj_add_flag(day_list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(day_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(day_list, LV_SCROLLBAR_MODE_ON);
    lv_obj_set_style_bg_color(day_list, lv_color_hex(THEME_BORDER),
                              LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(day_list, LV_OPA_70, LV_PART_SCROLLBAR);
    lv_obj_set_style_width(day_list, 6, LV_PART_SCROLLBAR);
    lv_obj_set_style_radius(day_list, 3, LV_PART_SCROLLBAR);
    lv_obj_set_style_radius(day_list, 3, LV_PART_SCROLLBAR);

    redraw_program();

    if (!refresh_timer) refresh_timer = lv_timer_create(refresh_cb, 1000, NULL);
    return scr_root;
}
