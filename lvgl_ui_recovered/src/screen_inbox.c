/*
 * Inbox modal — a full-screen ui_page overlay ("Berichten") with a scrollable
 * list of notifications. Each row has subject (type+subType chip), text body,
 * unread indicator, and Delete button. A row is as high as its text. Tapping a row marks it read.
 *
 * The modal is created on demand via screen_inbox_show() so it's always
 * fresh wrt the current inbox_msgs[]. lv_obj_del on close fully removes
 * it (no caching) — the list is small and rebuild is cheap.
 */
#include "screens.h"
#include "display.h"   /* SF()/SX()/SY() scaling for Toon 1 */
#include "i18n.h"
#include "inbox.h"
#include "month_note.h"
#include "ui_form.h"
#include "settings.h"
#include "theme.h"
#include "ui_page.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

static lv_obj_t * modal = NULL;
static lv_obj_t * list_panel;

/* The page's X: close it our way and tell ui_page we did (1). Deleted async: we are
 * inside the X's own click event. */
static int inbox_close_hook(void * ud) {
    (void)ud;
    if (modal) { lv_obj_del_async(modal); modal = NULL; }
    return 1;
}

typedef struct { int idx; lv_obj_t * row; } row_ud_t;
static row_ud_t row_ud[INBOX_MAX];

static void rebuild_list(void);  /* fwd */

/* A tap on "Je maandoverzicht staat klaar" (month_note.c): the web page as a QR code, in January the one of the year next
 * to it. The addresses come from the text, so the message of a master opens the master's page. */
static void on_qr_close(lv_event_t * e) { ui_form_popup_close((lv_obj_t *)lv_event_get_user_data(e)); }
static int report_qr_open(const char * text) {
    char url[2][80];
    int n = month_note_urls(text, url);
    if (!n || !modal) return 0;
    const int w = n == 2 ? 640 : 560, col = n == 2 ? w / 2 : w;
    lv_obj_t * p, * bd = ui_form_popup(modal, tr("Open op je telefoon", "Open on your phone"), w, 344, &p);
    for (int i = 0; i < n; i++) {
        int d = 0;
        lv_obj_t * q = ui_form_qr(p, 0, 92, url[i], &d);
        lv_obj_align(q, LV_ALIGN_TOP_MID, SX(n == 2 ? (i ? col / 2 : -col / 2) : 0), SY(92));
        for (int k = 0; k < 2; k++) {                       /* above it what it is, under it the address */
            lv_obj_t * l = lv_label_create(p);
            lv_obj_set_style_text_font(l, k ? SF(14) : SF(20), 0);
            lv_obj_set_style_text_color(l, lv_color_hex(k ? THEME_TEXT_DIM : THEME_TEXT_HI), 0);
            lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
            lv_label_set_text(l, k ? url[i] + 7 : strstr(url[i], "/jaar") ? tr("Jaaroverzicht", "Yearly report") : tr("Maandoverzicht", "Monthly report"));
            lv_obj_align(l, LV_ALIGN_TOP_MID, SX(n == 2 ? (i ? col / 2 : -col / 2) : 0), SY(k ? 92 + d + 8 : 62));
        }
    }
    lv_obj_t * b = ui_form_button(p, tr("Sluiten", "Close"), 200, UI_FORM_BTN_SEC, on_qr_close, bd);
    lv_obj_align(b, LV_ALIGN_BOTTOM_RIGHT, -SX(24), -SY(20));
    return 1;
}

static void on_row_tap(lv_event_t * e) {
    row_ud_t * ud = (row_ud_t *)lv_event_get_user_data(e);
    if (!ud || ud->idx < 0 || ud->idx >= inbox_count) return;
    int night = !strcmp(inbox_msgs[ud->idx].sub_type, "night_use");      /* stats_night.c: show it in the chart */
    char text[INBOX_TEXT_LEN] = "";
    if (!strcmp(inbox_msgs[ud->idx].sub_type, "month_report")) snprintf(text, sizeof text, "%s", inbox_msgs[ud->idx].text);
    if (!inbox_msgs[ud->idx].read) {
        inbox_mark_read(inbox_msgs[ud->idx].uuid);
        if (!night) rebuild_list();
    }
    if (night) {
        inbox_close_hook(NULL);
        screen_stats_open_night();
    }
    if (text[0]) report_qr_open(text);
}
static void on_row_delete(lv_event_t * e) {
    row_ud_t * ud = (row_ud_t *)lv_event_get_user_data(e);
    if (!ud || ud->idx < 0 || ud->idx >= inbox_count) return;
    inbox_delete(inbox_msgs[ud->idx].uuid);
    rebuild_list();
}

static void rebuild_list(void) {
    lv_coord_t at = lv_obj_get_scroll_y(list_panel), y = 0;      /* after a tap or a delete: stay where the user is */
    lv_obj_clean(list_panel);

    if (inbox_count == 0) {
        lv_obj_t * empty = lv_label_create(list_panel);
        lv_obj_set_style_text_color(empty, lv_color_hex(THEME_TEXT_MUTED), 0);
        lv_obj_set_style_text_font(empty, SF(22), 0);
        lv_label_set_text(empty, tr("Geen berichten.", "No messages."));
        lv_obj_align(empty, LV_ALIGN_TOP_LEFT, 0, 12);
        return;
    }

    for (int i = 0; i < inbox_count; i++) {
        inbox_msg_t * m = &inbox_msgs[i];
        row_ud[i].idx = i;

        lv_obj_t * row = lv_obj_create(list_panel);
        lv_obj_set_width(row, SX(920));
        lv_obj_set_pos(row, 0, y);
        uint32_t row_bg = m->read
            ? THEME_CARD_BG
            : (settings.home_light_mode ? 0xdbeafe : 0x223e6a);
        lv_obj_set_style_bg_color(row, lv_color_hex(row_bg), 0);
        lv_obj_set_style_border_color(row, lv_color_hex(THEME_BORDER), 0);
        lv_obj_set_style_border_width(row, settings.home_light_mode ? 1 : 0, 0);
        lv_obj_set_style_radius(row, 10, 0);
        lv_obj_set_style_pad_hor(row, 12, 0);
        lv_obj_set_style_pad_ver(row, SY(10), 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(row, on_row_tap, LV_EVENT_CLICKED, &row_ud[i]);

        /* unread dot */
        if (!m->read) {
            lv_obj_t * dot = lv_obj_create(row);
            lv_obj_set_size(dot, SX(12), SY(12));
            lv_obj_align(dot, LV_ALIGN_LEFT_MID, 0, 0);
            lv_obj_set_style_bg_color(dot, lv_color_hex(THEME_WARN_ORANGE), 0);
            lv_obj_set_style_radius(dot, 6, 0);
            lv_obj_set_style_border_width(dot, 0, 0);
        }

        /* subject chip — type / subType */
        char subj[80];
        snprintf(subj, sizeof(subj), "%s / %s",
                 m->type[0] ? m->type : "?",
                 m->sub_type[0] ? m->sub_type : "?");
        lv_obj_t * lbl_subj = lv_label_create(row);
        lv_obj_set_style_text_color(lbl_subj, lv_color_hex(THEME_TEXT_MUTED), 0);
        lv_obj_set_style_text_font(lbl_subj, SF(18), 0);
        lv_label_set_text(lbl_subj, subj);
        lv_obj_align(lbl_subj, LV_ALIGN_TOP_LEFT, SX(24), 0);

        /* text body */
        lv_obj_t * lbl_text = lv_label_create(row);
        lv_obj_set_style_text_color(lbl_text, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_style_text_font(lbl_text, SF(22), 0);
        lv_obj_set_width(lbl_text, SX(720));
        lv_label_set_long_mode(lbl_text, LV_LABEL_LONG_WRAP);
        lv_label_set_text(lbl_text, m->text);
        lv_obj_align(lbl_text, LV_ALIGN_TOP_LEFT, SX(24), SY(26));
        lv_obj_update_layout(lbl_text);
        lv_coord_t h = SY(26) + lv_obj_get_height(lbl_text) + 2 * SY(10) + 2 * lv_obj_get_style_border_width(row, 0);
        if (h < SY(90)) h = SY(90);
        lv_obj_set_height(row, h);
        y += h + SY(10);

        /* delete button */
        lv_obj_t * btn = lv_btn_create(row);
        lv_obj_set_size(btn, SX(150), SY(50));   /* "Verwijderen" fits on a Toon 1 (130 was tight; 110 for "Verwijder") */
        lv_obj_align(btn, LV_ALIGN_RIGHT_MID, 0, 0);
        lv_obj_set_style_bg_color(btn, lv_color_hex(0xaa3344), 0);
        lv_obj_set_style_radius(btn, 10, 0);
        lv_obj_add_event_cb(btn, on_row_delete, LV_EVENT_CLICKED, &row_ud[i]);
        lv_obj_t * btn_lbl = lv_label_create(btn);
        lv_label_set_text(btn_lbl, tr("Verwijderen", "Remove"));
        lv_obj_set_style_text_color(btn_lbl, lv_color_hex(0xffffff), 0);
        lv_obj_set_style_text_font(btn_lbl, SF(18), 0);
        lv_obj_center(btn_lbl);
    }
    lv_obj_update_layout(list_panel);
    lv_obj_scroll_to_y(list_panel, at, LV_ANIM_OFF);         /* never past the end of a shorter list */
}

/* 1 = the messages page is open (the dim screen's envelope test in the sim) */
int screen_inbox_is_open(void) { return modal != NULL; }

void screen_inbox_show(void) {
    if (modal) lv_obj_del(modal);

    /* The frame (title, X top right) is a ui_page overlay. ui_page builds overlays on
     * lv_layer_top(); move it onto the current screen, as before, so it goes when the
     * screen goes. The X runs inbox_close_hook() so `modal` is cleared too. */
    ui_page_t pg = ui_page_create(tr("Berichten", "Messages"), UI_PAGE_OVERLAY);
    lv_obj_set_parent(pg.root, lv_scr_act());
    ui_page_set_on_close(&pg, inbox_close_hook, NULL);
    modal = pg.root;

    /* Scrollable list area, under the 70 px header */
    list_panel = lv_obj_create(modal);
    lv_obj_set_size(list_panel, SX(960), DISP_VER - SY(82));
    lv_obj_set_pos(list_panel, SX(30), SY(76));
    lv_obj_set_style_bg_opa(list_panel, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(list_panel, 0, 0);
    lv_obj_set_style_pad_all(list_panel, 0, 0);
    /* Vertical scrolling enabled by default. */

    rebuild_list();
}
