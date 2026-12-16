/* ReToon's thermostat switch in FreeToon's screens - see retoon_hvac_ui.h. */
#include "retoon_hvac_ui.h"
#include "retoon_bridge.h"
#include "platform.h"
#include "settings.h"
#include "display.h"
#include "i18n.h"
#include "pin_modal.h"
#include <stdint.h>
#include <stdio.h>

#define C_WARN_BG   0xc62828       /* the same red in the light and dark theme */
#define C_WARN_TXT  0xffffff

int rt_hvac_ui_active(void) { return platform_is_retoon() && !settings.client_mode; }
int rt_hvac_ui_warn(void)   { return rt_hvac_ui_active() && retoon_heating_off(); }

/* ------------------------------------------------------- confirm dialog */
static lv_obj_t * g_dlg;            /* the backdrop, NULL = closed */
static int        g_dlg_on;
static void     (*g_dlg_done)(void);

/* Async delete: this runs from a click on one of the dialog's own buttons. */
static void dlg_close(void) {
    if (g_dlg) { lv_obj_del_async(g_dlg); g_dlg = NULL; }
    void (*d)(void) = g_dlg_done;
    g_dlg_done = NULL;
    if (d) d();
}

static void apply_cb(void * ctx) {
    int on = (int)(intptr_t)ctx;
    if (retoon_set_hvac(on) != 0)
        fprintf(stderr, "[retoon] hvac %s: not sent (command queue full)\n", on ? "heat" : "off");
}

static void on_yes(lv_event_t * e) {
    (void)e;
    int on = g_dlg_on;              /* read before dlg_close(): its done callback may open a new one */
    dlg_close();
    pin_gate(apply_cb, (void *)(intptr_t)on);
}
static void on_no(lv_event_t * e) { (void)e; dlg_close(); }

static lv_obj_t * dlg_btn(lv_obj_t * parent, const char * txt, uint32_t bg, lv_event_cb_t cb,
                          lv_align_t al) {
    lv_obj_t * b = lv_btn_create(parent);
    lv_obj_set_size(b, SX(260), SY(64));
    lv_obj_align(b, al, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, SF(22), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(0xffffff), 0);
    lv_obj_center(l);
    return b;
}

void rt_hvac_confirm_open(int on, void (*done)(void)) {
    if (g_dlg) dlg_close();
    if (!rt_hvac_ui_active()) { if (done) done(); return; }   /* client / stock: never */
    g_dlg_on = on ? 1 : 0;
    g_dlg_done = done;

    g_dlg = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(g_dlg);
    lv_obj_set_size(g_dlg, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(g_dlg, 0, 0);
    lv_obj_set_style_bg_color(g_dlg, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_dlg, LV_OPA_70, 0);
    lv_obj_clear_flag(g_dlg, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_dlg, LV_OBJ_FLAG_CLICKABLE);           /* nothing under it reacts */

    lv_obj_t * d = lv_obj_create(g_dlg);
    lv_obj_set_size(d, SX(720), SY(340));
    lv_obj_center(d);
    lv_obj_set_style_bg_color(d, lv_color_hex(0x2a1c1c), 0);
    lv_obj_set_style_border_color(d, lv_color_hex(0xcc5544), 0);
    lv_obj_set_style_border_width(d, 2, 0);
    lv_obj_set_style_radius(d, 16, 0);
    lv_obj_set_style_pad_all(d, SUNI(24), 0);
    lv_obj_clear_flag(d, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(d, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t * t = lv_label_create(d);
    lv_obj_set_style_text_font(t, SF(28), 0);
    lv_obj_set_style_text_color(t, lv_color_hex(0xffcc66), 0);
    lv_label_set_text(t, on ? tr("Verwarming aanzetten?", "Switch the heating on?")
                            : tr("Verwarming uitzetten?", "Switch the heating off?"));
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);

    lv_obj_t * body = lv_label_create(d);
    lv_obj_set_style_text_font(body, SF(20), 0);
    lv_obj_set_style_text_color(body, lv_color_hex(0xddddee), 0);
    lv_label_set_long_mode(body, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(body, SX(720) - 2 * SUNI(24) - 4);
    lv_label_set_text(body, on
        ? tr("ReToon regelt de verwarming, en die staat nu uit: de ketel krijgt geen "
             "warmtevraag, alleen de vorstbeveiliging werkt.\n\n"
             "Aanzetten laat ReToon de kamer weer op de ingestelde temperatuur houden.",
             "ReToon controls the heating, and it is off now: the boiler gets no heat "
             "request, only the frost protection works.\n\n"
             "Switching it on lets ReToon keep the room at the set temperature again.")
        : tr("ReToon vraagt de ketel dan geen warmte meer, ook niet als het programma een "
             "hogere temperatuur wil. Alleen de vorstbeveiliging blijft werken.\n\n"
             "Warm water blijft gewoon werken.",
             "ReToon then asks the boiler for no heat at all, also when the program wants "
             "a higher temperature. Only the frost protection keeps working.\n\n"
             "Hot water keeps working."));
    lv_obj_align(body, LV_ALIGN_TOP_LEFT, 0, SY(50));

    dlg_btn(d, tr("Annuleren", "Cancel"), 0x44556a, on_no, LV_ALIGN_BOTTOM_LEFT);
    dlg_btn(d, on ? tr("Aanzetten", "Switch on") : tr("Uitzetten", "Switch off"),
            on ? 0x2e7d32 : 0xb03a2e, on_yes, LV_ALIGN_BOTTOM_RIGHT);
}

/* --------------------------------------------------------------- banner */
static void on_banner(lv_event_t * e) { (void)e; rt_hvac_confirm_open(1, NULL); }

/* A warning that must not be missed (user, 2026-12-10: "make the red box
 * much bigger"): a red block with a large title, one line of explanation and
 * a big button. font_px is the explanation's size; the title is larger. With
 * fill = 1 it covers its whole parent (a tile), else it is w wide. */
lv_obj_t * rt_hvac_banner_create_ex(lv_obj_t * parent, lv_coord_t w, int font_px, int fill) {
    lv_obj_t * b = lv_obj_create(parent);
    lv_obj_remove_style_all(b);
    if (fill) {
        lv_obj_set_size(b, lv_pct(100), lv_pct(100));
    } else {
        lv_obj_set_width(b, w);
        lv_obj_set_height(b, LV_SIZE_CONTENT);
    }
    lv_obj_set_style_bg_color(b, lv_color_hex(C_WARN_BG), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_border_width(b, 2, 0);
    lv_obj_set_style_pad_hor(b, SUNI(12), 0);
    lv_obj_set_style_pad_ver(b, SUNI(10), 0);
    lv_obj_set_style_pad_row(b, SUNI(8), 0);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);               /* the tap stays here (not the tile) */
    lv_obj_set_ext_click_area(b, SUNI(6));
    lv_obj_add_event_cb(b, on_banner, LV_EVENT_CLICKED, NULL);

    lv_obj_t * t = lv_label_create(b);
    lv_obj_set_style_text_font(t, SF(font_px + 10), 0);
    lv_obj_set_style_text_color(t, lv_color_hex(C_WARN_TXT), 0);
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(t, lv_pct(100));
    lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
    lv_label_set_text(t, tr("Verwarming staat UIT", "Heating is OFF"));

    lv_obj_t * l = lv_label_create(b);
    lv_obj_set_style_text_font(l, SF(font_px), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(C_WARN_TXT), 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(l, lv_pct(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_label_set_text(l, tr("ReToon vraagt de ketel geen warmte", "ReToon asks the boiler for no heat"));

    lv_obj_t * pill = lv_obj_create(b);
    lv_obj_remove_style_all(pill);
    lv_obj_set_size(pill, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(pill, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(pill, SUNI(22), 0);
    lv_obj_set_style_pad_ver(pill, SUNI(10), 0);
    lv_obj_clear_flag(pill, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t * pl = lv_label_create(pill);
    lv_obj_set_style_text_font(pl, SF(font_px + 4), 0);
    lv_obj_set_style_text_color(pl, lv_color_hex(C_WARN_BG), 0);
    lv_label_set_text(pl, tr("Verwarming aanzetten", "Switch heating on"));

    /* hidden until the caller's first sync, which also brings it in front
     * of what the caller builds after it */
    lv_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN);
    return b;
}

lv_obj_t * rt_hvac_banner_create(lv_obj_t * parent, lv_coord_t w, int font_px) {
    return rt_hvac_banner_create_ex(parent, w, font_px, 0);
}

void rt_hvac_banner_sync(lv_obj_t * b) {
    if (!b) return;
    int show = rt_hvac_ui_warn();
    if (show == !lv_obj_has_flag(b, LV_OBJ_FLAG_HIDDEN)) return;    /* no redraw every second */
    if (show) { lv_obj_clear_flag(b, LV_OBJ_FLAG_HIDDEN); lv_obj_move_foreground(b); }
    else      lv_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN);
}
