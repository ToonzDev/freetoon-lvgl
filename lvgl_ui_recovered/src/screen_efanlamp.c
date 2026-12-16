/*
 * screen_efanlamp.c — BLE ceiling fan control screen
 *
 * Layout:
 *   Ventilator                                   [X]
 *   subtitle: status (connected + speed / disconnected, last source)
 *   ──────────────────────────────────────────────────
 *   [ Uit ][ 1 ][ 2 ][ 3 ][ 4 ][ 5 ][ 6 ]   [ Achteruit ]
 */
#include "screens.h"
#include "display.h"
#include "i18n.h"
#include "settings.h"
#include "theme.h"
#include "ui_page.h"
#include "ui_lazy.h"   /* status: set only when the text changes (idle redraw) */
#include "efanlamp.h"
#include <stdio.h>
#include <string.h>

/* ── colours ──────────────────────────────────────────────────── */

/* ── state ─────────────────────────────────────────────────────── */
static lv_obj_t   * scr_root      = NULL;
static lv_obj_t   * lbl_status    = NULL;
static lv_timer_t * refresh_timer = NULL;

#define FAN_BTN_COUNT  8   /* Uit + 1..6 + Achteruit */
static lv_obj_t   * fan_btns[FAN_BTN_COUNT] = {0};

/* ── helpers ─────────────────────────────────────────────────── */
static lv_obj_t * make_btn(lv_obj_t * parent, const char * label,
                            uint32_t col, lv_event_cb_t cb, intptr_t ud)
{
    lv_obj_t * b = lv_btn_create(parent);
    lv_obj_set_style_bg_color(b, lv_color_hex(col), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(b, SX(8), 0);
    lv_obj_set_style_border_color(b, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(b, settings.home_light_mode ? 1 : 0, 0);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, label);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, SF(20), 0);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)ud);
    return b;
}

static void highlight_btn(lv_obj_t * btn, int active) {
    lv_obj_set_style_border_width(btn, active ? SX(3) : (settings.home_light_mode ? 1 : 0), 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(active ? (settings.home_light_mode ? 0x1d4ed8 : THEME_TEXT_HI) : THEME_BORDER), 0);
}

/* ── fan button handler ───────────────────────────────────────── */
static void on_fan_btn(lv_event_t * e) {
    intptr_t ud = (intptr_t)lv_event_get_user_data(e);
    if (ud == -1) {
        efanlamp_fan_set(0, 0);
    } else if (ud >= 1 && ud <= 6) {
        efanlamp_fan_set(1, (int)ud);
    } else if (ud == 7) {
        /* "Achteruit": efanlamp.h has no direction command, so this only
         * turns the fan on at its last speed (3 when unknown) */
        efanlamp_fan_set(1, efanlamp.fan_speed > 0 ? efanlamp.fan_speed : 3);
    }
}

/* ── refresh ──────────────────────────────────────────────────── */
static void refresh_cb(lv_timer_t * t) {
    (void)t;
    if (!scr_root || lv_scr_act() != scr_root) return;

    if (!efanlamp.connected) {
        ui_label_set_text(lbl_status, tr("Niet verbonden", "Disconnected"));
    } else {
        char src[32] = "";
        if (efanlamp.last_source[0])
            snprintf(src, sizeof src, "  |  %s", (const char *)efanlamp.last_source);
        if (efanlamp.fan_on)
            ui_label_set_text_fmt(lbl_status,
                tr("Verbonden  |  L%d%s", "Connected  |  L%d%s"),
                efanlamp.fan_speed, src);
        else
            ui_label_set_text_fmt(lbl_status,
                tr("Verbonden  |  uit%s", "Connected  |  off%s"), src);
    }

    /* highlight active fan speed button ("Achteruit", the last one, has no state to show) */
    for (int i = 0; i < FAN_BTN_COUNT - 1; i++) {
        if (!fan_btns[i]) continue;
        intptr_t ud = (intptr_t)lv_obj_get_event_user_data(fan_btns[i], 0);
        int active = (ud == -1 && !efanlamp.fan_on) ||
                     (ud >= 1 && ud <= 6 && efanlamp.fan_on && efanlamp.fan_speed == (int)ud);
        highlight_btn(fan_btns[i], active);
    }
}

/* Built fresh on every open and pushed with ui_push_owned(): the stack
 * deletes it when it leaves. Free the 1 s timer with it (it used to keep
 * running forever, one more per open). Only touch the statics if this is
 * still the current instance. */
static void on_scr_delete(lv_event_t * e) {
    if (lv_event_get_target(e) != scr_root) return;
    if (refresh_timer) { lv_timer_del(refresh_timer); refresh_timer = NULL; }
    scr_root = NULL;
    lbl_status = NULL;
    for (int i = 0; i < FAN_BTN_COUNT; i++) fan_btns[i] = NULL;
}

/* ── screen builder ───────────────────────────────────────────── */
lv_obj_t * screen_efanlamp_create(void) {
    if (refresh_timer) { lv_timer_del(refresh_timer); refresh_timer = NULL; }
    /* ui_page gives root, header, left title and the X (ui_pop). */
    ui_page_t pg = ui_page_create(tr("Ventilator", "Fan"), 0);
    scr_root = pg.root;
    lv_obj_add_event_cb(scr_root, on_scr_delete, LV_EVENT_DELETE, NULL);

    /* ── status (connected, speed, source): the page subtitle under the title, like the
     * other pages; refresh_cb() updates its text ─────────────── */
    ui_page_set_subtitle(&pg, "...");
    lbl_status = pg.subtitle;

    /* ── fan speed row: [Uit][1][2][3][4][5][6]  [Achteruit] ── */
    const char * fan_labels[] = {
        tr("Uit","Off"), "1", "2", "3", "4", "5", "6"
    };
    const intptr_t fan_uds[] = { -1, 1, 2, 3, 4, 5, 6 };
    int btn_w = SX(96), btn_h = SY(90), btn_gap = SX(10);
    int row_y = SY(86);   /* right under the header: the status line moved into it */
    for (int i = 0; i < 7; i++) {
        fan_btns[i] = make_btn(scr_root, fan_labels[i], THEME_BTN_BG, on_fan_btn, fan_uds[i]);
        lv_obj_set_size(fan_btns[i], btn_w, btn_h);
        lv_obj_set_pos(fan_btns[i], SX(10) + i * (btn_w + btn_gap), row_y);
    }
    /* Reverse button — right side */
    fan_btns[7] = make_btn(scr_root, tr("Achteruit", "Reverse"), THEME_BTN_BG, on_fan_btn, 7);
    lv_obj_set_size(fan_btns[7], SX(130), btn_h);
    lv_obj_set_pos(fan_btns[7], LV_HOR_RES - SX(140), row_y);

    refresh_cb(NULL);
    refresh_timer = lv_timer_create(refresh_cb, 1000, NULL);
    return scr_root;
}
