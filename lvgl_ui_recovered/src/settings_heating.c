/*
 * settings_heating.c - Settings windows "Verwarming" (temperature offset, pre-heating,
 * OpenTherm / on-off, ReToon heating switch), the boiler-type confirm, the heating installation
 * ("Verwarmingsinstallatie") and the preset temperatures. Moved out of screen_settings.c (#104);
 * the shared window helpers are in settings_internal.h.
 */
#include "screens.h"
#include "strutil.h"
#include "shell_util.h"
#include "boiler_remote.h"
#include "platform.h"
#include "ui_lazy.h"
#include "display.h"
#include "settings.h"
#include "energy.h"   /* water_meter_m3 */
#include "notify_ext.h"
#include "theme.h"
#include "i18n.h"
#include "domoticz.h"
#include "homey.h"
#include "otgw.h"
#include "ventilation.h"
#include "ha_mqtt.h"
#include "video.h"
#include "hue.h"
#include "homeassistant.h"
#include "calendar.h"
#include "weather.h"
#include "backlight.h"
#include "boxtalk.h"
#include "thermostat.h"
#include "wifi.h"
#include "icons.h"
#include "wxicon.h"
#include "tile_slots.h"
#include "tile_ext.h"
#include "tile_wifiqr.h"
#include "pin_modal.h"      /* pin_gate */
#include "homey_parse.h"   /* hy_fold_text */
#include "news.h"
#include "wastecollection.h"
#include "update_check.h"
#include "update_modal.h"
#include "app_updates.h"
#include "homewizard.h"
#include "rrd_repair.h"
#include "anim_overlay.h"
#include "clock_studio.h"
#include "telegram.h"
#include "pwa_server.h"
#include "retoon_bridge.h"   /* retoon_hvac */
#include "retoon_hvac_ui.h"
#include "sound.h"           /* Geluid (ReToon) */
#include "blesens.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <unistd.h>
#include <pthread.h>
#include "client_link.h"   /* client_link_check_master */
#include <sys/stat.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <net/if.h>
#include <stdlib.h>
#include "settings_internal.h"

static lv_obj_t * sl_offset,   * lbl_offset_val;
static lv_obj_t * sw_preheat_settings = NULL;
static lv_obj_t * lbl_preheat_val = NULL;
static lv_obj_t * sw_boiler;
static lv_obj_t * lbl_boiler_mode;
static lv_obj_t * lbl_boiler_ot;
/* ReToon: its thermostat switch (hvac heat / off), first row of Verwarming */
static lv_obj_t * sw_hvac = NULL;
static lv_obj_t * lbl_hvac_val = NULL;
static int        pending_boiler_type = -1;
static int        s_ot_check_countdown = -1;
static int        s_ot_err_display_countdown = 0;
/* Heating settings that can't be changed here, so they show read-only:
 *   - a client whose master doesn't take them (a stock master, or FreeToon before
 *     /api/heating); a client with a FreeToon master changes the master's, through
 *     boxtalk.c. That holds for the correction, pre-heating and the
 *     Verwarmingsinstallatie (heat_readonly);
 *   - ReToon: the correction, pre-heating and the Verwarmingsinstallatie are
 *     written into its thermostat.json (thermostat.c). */
static int heat_readonly(void) {
    return settings.client_mode && !boxtalk_heating_remote();
}
static int heat_install_readonly(void) {
    return heat_readonly();
}
static const char * heat_readonly_text(void) {
    return (platform_is_retoon() && !settings.client_mode) ? tr("Geregeld door ReToon", "Managed by ReToon")
                                                           : tr("Beheerd door Master", "Managed by Master");
}
/* ReToon takes -5.0 .. 5.0, happ_thermstat (qt-gui's range) -6.0 .. 6.0; in tenths */
static int offset_range(void) { return (platform_is_retoon() && !settings.client_mode) ? 50 : 60; }
/* Room-temp correction: happ_thermstat owns it (shared with qt-gui), the
 * slider works in tenths of a degree over qt-gui's ±6.0 range. Dragging only
 * updates the label; the value is written once, on release. */
static void offset_label(int tenths) {
    if (!lbl_offset_val) return;
    if (tenths == 0) { lv_label_set_text(lbl_offset_val, "0.0 C"); return; }
    lv_label_set_text_fmt(lbl_offset_val, "%c%d.%d C", tenths < 0 ? '-' : '+',
                          abs(tenths) / 10, abs(tenths) % 10);
}
static int offset_tenths_now(void) {
    float o = toon_state.temp_offset;
    return (int)(o * 10.0f + (o < 0 ? -0.5f : 0.5f));
}
static void on_offset_change(lv_event_t * e) {
    lv_obj_t * s = lv_event_get_target(e);
    int v = lv_slider_get_value(s);
    offset_label(v);
    if (lv_event_get_code(e) == LV_EVENT_RELEASED && !heat_readonly()
        && toon_state.temp_offset_valid && v != offset_tenths_now())
        thermostat_set_temp_offset(v / 10.0f);
}
/* Keep the slider in step with happ_thermstat (startup read arriving late,
 * or the read-back after a write) unless the user is dragging it. */
static void offset_sync(void) {
    if (!sl_offset || heat_readonly()) return;
    if (lv_obj_has_state(sl_offset, LV_STATE_PRESSED)) return;
    if (!toon_state.temp_offset_valid) {
        lv_obj_add_state(sl_offset, LV_STATE_DISABLED);
        if (lbl_offset_val) lv_label_set_text(lbl_offset_val, tr("Onbekend", "Unknown"));
        return;
    }
    lv_obj_clear_state(sl_offset, LV_STATE_DISABLED);
    int t = offset_tenths_now();
    if (lv_slider_get_value(sl_offset) != t) lv_slider_set_value(sl_offset, t, LV_ANIM_OFF);
    offset_label(t);
}
/* ====================== boiler-type confirm dialog ====================== */

static void confirm_dismiss(void) {
    if (confirm_box) { lv_obj_del_async(confirm_box); confirm_box = NULL; }
}

static void on_boiler_confirm_yes(lv_event_t * e) {
    (void)e;
    if (pending_boiler_type == 0 || pending_boiler_type == 1) {
        thermostat_set_boiler_type(pending_boiler_type);
        if (pending_boiler_type == 0) {
            /* User requested OpenTherm: start a 35-second countdown to verify OT boiler comms.
             * happ_thermstat takes up to ~30s to exhaust retries if no boiler is connected. */
            s_ot_check_countdown = 35;
            s_ot_err_display_countdown = 0;
            toon_state.ot_comm_error = 0;
        } else {
            s_ot_check_countdown = -1;
            s_ot_err_display_countdown = 0;
        }
    }
    confirm_dismiss();
}

static void on_boiler_confirm_no(lv_event_t * e) {
    (void)e;
    /* revert the switch to whatever the boiler currently reports */
    if (sw_boiler) {
        if (toon_state.boiler_type == 0) lv_obj_clear_state(sw_boiler, LV_STATE_CHECKED);
        else                             lv_obj_add_state(sw_boiler, LV_STATE_CHECKED);
    }
    confirm_dismiss();
}

static void on_boiler_switch(lv_event_t * e) {
    int want_onoff = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    pending_boiler_type = want_onoff;     /* 1 = On/Off, 0 = OpenTherm */

    /* Confirm dialog, layered on top of the Heating modal. */
    confirm_box = lv_obj_create(cur_modal);
    lv_obj_remove_style_all(confirm_box);
    lv_obj_set_size(confirm_box, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(confirm_box, 0, 0);
    lv_obj_set_style_bg_color(confirm_box, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(confirm_box, LV_OPA_60, 0);
    lv_obj_clear_flag(confirm_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(confirm_box, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t * dlg = lv_obj_create(confirm_box);
    lv_obj_set_size(dlg, SX(720), SY(360));
    lv_obj_center(dlg);
    lv_obj_set_style_bg_color(dlg, lv_color_hex(0x2a1c1c), 0);
    lv_obj_set_style_border_color(dlg, lv_color_hex(0xcc5544), 0);
    lv_obj_set_style_border_width(dlg, 2, 0);
    lv_obj_set_style_radius(dlg, 16, 0);
    lv_obj_set_style_pad_all(dlg, 24, 0);
    lv_obj_clear_flag(dlg, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(dlg, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t * dt = lv_label_create(dlg);
    lv_obj_set_style_text_font(dt, SF(28), 0);
    lv_obj_set_style_text_color(dt, lv_color_hex(0xffcc66), 0);
    lv_label_set_text(dt, tr("Ketelregeling wijzigen?", "Change boiler control?"));
    lv_obj_align(dt, LV_ALIGN_TOP_LEFT, 0, 0);

    lv_obj_t * body = lv_label_create(dlg);
    lv_obj_set_style_text_font(body, SF(18), 0);
    lv_obj_set_style_text_color(body, lv_color_hex(0xddddee), 0);
    lv_label_set_long_mode(body, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(body, SX(672));
    lv_label_set_text_fmt(body,
        tr("Ketelregeling omzetten naar %s?\n\n"
           "Dit verandert hoe Toon je ketel aanstuurt en wordt direct naar "
           "het apparaat geschreven. Wijzig dit alleen als je je ketel-"
           "bedrading kent - de verkeerde instelling kan je verwarming uitschakelen.",
           "Switch boiler control to %s?\n\n"
           "This reconfigures how Toon drives your boiler and is written to "
           "the device immediately. Only change it if you know your boiler "
           "wiring - the wrong setting can stop your heating from working."),
        want_onoff ? "On/Off" : "OpenTherm");
    lv_obj_align(body, LV_ALIGN_TOP_LEFT, 0, SY(48));

    lv_obj_t * b_no = lv_btn_create(dlg);
    lv_obj_set_size(b_no, SX(200), SY(64));
    lv_obj_align(b_no, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_bg_color(b_no, lv_color_hex(0x44556a), 0);
    lv_obj_set_style_radius(b_no, 12, 0);
    lv_obj_add_event_cb(b_no, on_boiler_confirm_no, LV_EVENT_CLICKED, NULL);
    lv_obj_t * b_no_l = lv_label_create(b_no);
    lv_label_set_text(b_no_l, tr("Annuleren", "Cancel"));
    lv_obj_set_style_text_font(b_no_l, SF(22), 0);
    lv_obj_center(b_no_l);

    lv_obj_t * b_yes = lv_btn_create(dlg);
    lv_obj_set_size(b_yes, SX(260), SY(64));
    lv_obj_align(b_yes, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_set_style_bg_color(b_yes, lv_color_hex(0xcc5544), 0);
    lv_obj_set_style_radius(b_yes, 12, 0);
    lv_obj_add_event_cb(b_yes, on_boiler_confirm_yes, LV_EVENT_CLICKED, NULL);
    lv_obj_t * b_yes_l = lv_label_create(b_yes);
    lv_label_set_text_fmt(b_yes_l, tr("Zet %s", "Set %s"), want_onoff ? "On/Off" : "OpenTherm");
    lv_obj_set_style_text_font(b_yes_l, SF(22), 0);
    lv_obj_center(b_yes_l);
    ui_page_raise_header(cur_modal);    /* the X of the window still closes it (modal_close drops confirm_box) */
}

/* Pre-heating row: shows happ_thermstat's own setting (maxPreheatTime > 0),
 * nothing is stored locally. Widgets are only touched when the shown state
 * changes (0 = off, 1 = on, 2 = active). */
static int s_preheat_shown = -1;

static void preheat_row_sync(void) {
    if (!lbl_preheat_val || !sw_preheat_settings || heat_readonly()) return;
    int en = toon_state.preheating_enabled ? 1 : 0;
    int st = (en && boxtalk_preheat_shown()) ? 2 : en;
    if (st == s_preheat_shown) return;
    s_preheat_shown = st;
    if (en) lv_obj_add_state(sw_preheat_settings, LV_STATE_CHECKED);
    else    lv_obj_clear_state(sw_preheat_settings, LV_STATE_CHECKED);
    lv_label_set_text(lbl_preheat_val, st == 2 ? tr("Actief", "Active")
                                     : st == 1 ? tr("Aan", "On") : tr("Uit", "Off"));
    lv_obj_set_style_text_color(lbl_preheat_val,
        lv_color_hex(st == 2 ? THEME_WARN_ORANGE : THEME_TEXT_DIM), 0);
}

static void on_preheat_settings_toggle(lv_event_t * e) {
    (void)e;
    if (!sw_preheat_settings) return;
    thermostat_set_preheating(lv_obj_has_state(sw_preheat_settings, LV_STATE_CHECKED));
    /* If the send failed, toon_state is unchanged and this flips it back. */
    s_preheat_shown = -1;
    preheat_row_sync();
}

/* ---- Verwarmingsinstallatie (qt-gui Instellingen > Verwarming) ----------
 * Standaard (90°, max. 3°/uur) or Handmatig: Aanvoertemperatuur 6..90° and
 * Max. opwarmsnelheid 1..8° per uur. happ_thermstat owns the values (shared
 * with qt-gui): read with GetChSettings, written with SetChSettings. */
static lv_obj_t * lbl_chinst_val = NULL;
static lv_obj_t * chinst_dlg = NULL, * chinst_lbl_temp = NULL, * chinst_lbl_rate = NULL;
static lv_obj_t * chinst_btn_std = NULL, * chinst_btn_man = NULL, * chinst_manual_box = NULL;
static int chinst_type = CH_INST_STANDARD, chinst_temp = 90, chinst_rate = 3;
static int chinst_shown = -2;   /* last painted (type*10000 + temp*100 + rate), -1 = unknown */

/* this Toon's own ReToon: thermostat.json, 20..80 °C (thermostat.c) */
static int chinst_retoon(void) { return platform_is_retoon() && !settings.client_mode; }
static int chinst_tmin(void) { return chinst_retoon() ? 20 : 6; }
static int chinst_tmax(void) { return chinst_retoon() ? 80 : 90; }

static void chinst_row_sync(void) {
    if (!lbl_chinst_val || heat_install_readonly()) return;
    int key = toon_state.ch_inst_valid
            ? toon_state.ch_heating_type * 10000 + (int)(toon_state.ch_max_temp + 0.5f) * 100
              + (int)(toon_state.ch_max_rate + 0.5f)
            : -1;
    if (key == chinst_shown) return;
    chinst_shown = key;
    if (!toon_state.ch_inst_valid) {
        lv_label_set_text(lbl_chinst_val, tr("Onbekend", "Unknown"));
    } else if (toon_state.ch_heating_type == CH_INST_CURVE) {     /* ReToon's heating curve */
        char c[48];
        retoon_ch_curve_text(c, sizeof c);
        lv_label_set_text_fmt(lbl_chinst_val, tr("Stooklijn %s, max. %d\xC2\xB0 /uur", "Heating curve %s, max. %d\xC2\xB0 /hour"),
                              c, (int)(toon_state.ch_max_rate + 0.5f));
    } else if (chinst_retoon() && toon_state.ch_heating_type != CH_INST_MANUAL) {
        /* ReToon's "boiler": the boiler's own maximum, no 90° of FreeToon's own */
        lv_label_set_text_fmt(lbl_chinst_val, tr("Standaard (ketel, max. %d\xC2\xB0 /uur)", "Default (boiler, max. %d\xC2\xB0 /hour)"),
                              (int)(toon_state.ch_max_rate + 0.5f));
    } else
        lv_label_set_text_fmt(lbl_chinst_val, tr("%s (%d\xC2\xB0, max. %d\xC2\xB0 /uur)", "%s (%d\xC2\xB0, max. %d\xC2\xB0 /hour)"),
                              toon_state.ch_heating_type == CH_INST_MANUAL ? tr("Handmatig", "Manual")
                                                                           : tr("Standaard", "Default"),
                              (int)(toon_state.ch_max_temp + 0.5f), (int)(toon_state.ch_max_rate + 0.5f));
}

void chinst_paint(void) {
    if (!chinst_dlg) return;
    int man = chinst_type == CH_INST_MANUAL;
    lv_obj_set_style_bg_color(chinst_btn_std, lv_color_hex(man ? THEME_BTN_BG : THEME_BTN_ACCENT), 0);
    lv_obj_set_style_bg_color(chinst_btn_man, lv_color_hex(man ? THEME_BTN_ACCENT : THEME_BTN_BG), 0);
    if (man) lv_obj_clear_flag(chinst_manual_box, LV_OBJ_FLAG_HIDDEN);
    else     lv_obj_add_flag(chinst_manual_box, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text_fmt(chinst_lbl_temp, "%d\xC2\xB0", chinst_temp);
    lv_label_set_text_fmt(chinst_lbl_rate, tr("%d\xC2\xB0 per uur", "%d\xC2\xB0 per hour"), chinst_rate);
}
static void chinst_close(void) {
    if (chinst_dlg) { lv_obj_del_async(chinst_dlg); chinst_dlg = NULL; }
}
/* Also when the Verwarming window closes with the dialog still open. */
static void on_chinst_deleted(lv_event_t * e) {
    if (lv_event_get_target(e) == chinst_dlg) chinst_dlg = NULL;
}
static void on_chinst_type(lv_event_t * e) {
    chinst_type = (int)(intptr_t)lv_event_get_user_data(e);
    if (chinst_type == CH_INST_MANUAL && toon_state.ch_heating_type != CH_INST_MANUAL
        && chinst_temp == 90 && chinst_rate == 3) {
        chinst_temp = 80;   /* qt-gui's starting point for Handmatig */
    }
    chinst_paint();
}
static void on_chinst_step(lv_event_t * e) {
    int code = (int)(intptr_t)lv_event_get_user_data(e);   /* 1/-1 temp, 2/-2 rate */
    if (code == 1  && chinst_temp < chinst_tmax()) chinst_temp++;
    if (code == -1 && chinst_temp > chinst_tmin()) chinst_temp--;
    if (code == 2  && chinst_rate < 8)  chinst_rate++;
    if (code == -2 && chinst_rate > 1)  chinst_rate--;
    chinst_paint();
}
static void on_chinst_cancel(lv_event_t * e) { (void)e; chinst_close(); }
static void on_chinst_save(lv_event_t * e) {
    (void)e;
    thermostat_set_ch_settings(chinst_type, chinst_temp, chinst_rate);
    chinst_shown = -2;              /* repaint the row from the read-back */
    chinst_close();
}

static lv_obj_t * chinst_btn(lv_obj_t * par, const char * txt, lv_coord_t w, lv_coord_t h,
                             lv_event_cb_t cb, intptr_t ud) {
    lv_obj_t * b = lv_btn_create(par);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)ud);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, SF(20), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_center(l);
    return b;
}

/* "-  value  +" with a caption above, inside the manual box. */
static lv_obj_t * chinst_stepper(lv_obj_t * par, lv_coord_t x, const char * caption, int code) {
    lv_obj_t * c = lv_label_create(par);
    lv_label_set_text(c, caption);
    lv_obj_set_style_text_font(c, SF(18), 0);
    lv_obj_set_style_text_color(c, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_align(c, LV_ALIGN_TOP_LEFT, x, 0);
    lv_obj_t * b = chinst_btn(par, "-", SX(64), SY(56), on_chinst_step, -code);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, x, SY(32));
    b = chinst_btn(par, "+", SX(64), SY(56), on_chinst_step, code);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, x + SX(228), SY(32));
    lv_obj_t * v = lv_label_create(par);
    lv_obj_set_style_text_font(v, SF(24), 0);
    lv_obj_set_style_text_color(v, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_width(v, SX(156));
    lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(v, LV_ALIGN_TOP_LEFT, x + SX(68), SY(46));
    return v;
}

void open_chinst_dialog(lv_event_t * e) {
    (void)e;
    if (chinst_dlg || !cur_modal || heat_install_readonly()) return;
    if (!toon_state.ch_inst_valid) { thermostat_get_ch_settings(); return; }
    chinst_type = toon_state.ch_heating_type == CH_INST_MANUAL ? CH_INST_MANUAL : CH_INST_STANDARD;
    chinst_temp = (int)(toon_state.ch_max_temp + 0.5f);
    chinst_rate = (int)(toon_state.ch_max_rate + 0.5f);
    if (chinst_temp < chinst_tmin()) chinst_temp = chinst_tmin();
    if (chinst_temp > chinst_tmax()) chinst_temp = chinst_tmax();
    if (chinst_rate < 1) chinst_rate = 1;
    if (chinst_rate > 8) chinst_rate = 8;

    /* over the Verwarming window, gone with it */
    chinst_dlg = lv_obj_create(cur_modal);
    lv_obj_remove_style_all(chinst_dlg);
    lv_obj_set_size(chinst_dlg, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(chinst_dlg, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(chinst_dlg, LV_OPA_60, 0);
    lv_obj_add_flag(chinst_dlg, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(chinst_dlg, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(chinst_dlg, on_chinst_cancel, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(chinst_dlg, on_chinst_deleted, LV_EVENT_DELETE, NULL);

    lv_obj_t * p = lv_obj_create(chinst_dlg);
    lv_obj_set_size(p, SX(680), SY(430));
    lv_obj_center(p);
    lv_obj_set_style_bg_color(p, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(p, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_radius(p, 16, 0);
    lv_obj_set_style_pad_all(p, SX(24), 0);
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t * t = lv_label_create(p);
    lv_label_set_text(t, tr("Verwarmingsinstallatie", "Heating installation"));
    lv_obj_set_style_text_font(t, SF(28), 0);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);

    lv_coord_t bw = SX(305);
    chinst_btn_std = chinst_btn(p, chinst_retoon() ? tr("Standaard (ketel, 3\xC2\xB0 /uur)", "Default (boiler, 3\xC2\xB0 /hour)")
                                                   : tr("Standaard (90\xC2\xB0, max. 3\xC2\xB0 /uur)", "Default (90\xC2\xB0, max. 3\xC2\xB0 /hour)"),
                                bw, SY(56), on_chinst_type, CH_INST_STANDARD);
    lv_obj_align(chinst_btn_std, LV_ALIGN_TOP_LEFT, 0, SY(50));
    chinst_btn_man = chinst_btn(p, tr("Handmatig", "Manual"), bw, SY(56), on_chinst_type, CH_INST_MANUAL);
    lv_obj_align(chinst_btn_man, LV_ALIGN_TOP_RIGHT, 0, SY(50));

    chinst_manual_box = lv_obj_create(p);
    lv_obj_remove_style_all(chinst_manual_box);
    lv_obj_set_size(chinst_manual_box, LV_PCT(100), SY(100));
    lv_obj_align(chinst_manual_box, LV_ALIGN_TOP_LEFT, 0, SY(130));
    lv_obj_clear_flag(chinst_manual_box, LV_OBJ_FLAG_SCROLLABLE);
    chinst_lbl_temp = chinst_stepper(chinst_manual_box, 0, tr("Aanvoertemperatuur", "Flow temperature"), 1);
    chinst_lbl_rate = chinst_stepper(chinst_manual_box, SX(334), tr("Max. opwarmsnelheid", "Max. heating rate"), 2);

    lv_obj_t * note = lv_label_create(p);
    lv_obj_set_width(note, LV_PCT(100));
    lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
    if (!chinst_retoon())
        lv_label_set_text(note, tr("Gedeeld met de Eneco-weergave; het wordt direct in de thermostaat opgeslagen.",
                                   "Shared with the Eneco UI; stored in the thermostat straight away."));
    else if (toon_state.ch_heating_type == CH_INST_CURVE)
        lv_label_set_text(note, tr("Nu: de stooklijn van ReToon (in te stellen op de ReToon-webpagina). Opslaan vervangt die.",
                                   "Now: ReToon's heating curve (set on ReToon's web page). Saving replaces it."));
    else
        lv_label_set_text(note, tr("Gedeeld met de ReToon-webpagina; ReToon neemt het direct over. Aanvoer 20-80\xC2\xB0.",
                                   "Shared with ReToon's web page; ReToon takes it at once. Flow 20-80\xC2\xB0."));
    lv_obj_set_style_text_font(note, SF(16), 0);
    lv_obj_set_style_text_color(note, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_align(note, LV_ALIGN_TOP_LEFT, 0, SY(244));

    lv_obj_t * b = chinst_btn(p, tr("Annuleren", "Cancel"), bw, SY(56), on_chinst_cancel, 0);
    lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    b = chinst_btn(p, tr("Opslaan", "Save"), bw, SY(56), on_chinst_save, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(THEME_BTN_ACCENT), 0);
    lv_obj_align(b, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    chinst_paint();
}

/* The switch shows what ReToon reports; a tap only asks (confirm dialog). */
static void hvac_row_sync(void) {
    if (!sw_hvac || !lv_obj_is_valid(sw_hvac)) return;
    int hv = retoon_hvac();
    int known = retoon_bridge_connected() && hv >= 0;
    char raw[16];
    retoon_hvac_raw(raw, sizeof raw);
    const char * txt = !retoon_bridge_connected() ? tr("Onbekend", "Unknown")
                     : hv == 1 ? tr("Aan", "On") : hv == 0 ? tr("Uit", "Off")
                     : raw[0] ? raw : tr("Onbekend", "Unknown");
    if (lbl_hvac_val) {
        ui_label_set_text(lbl_hvac_val, txt);
        ui_obj_set_style_text_color(lbl_hvac_val, lv_color_hex(hv == 0 && known ? 0xff6655 : THEME_TEXT_DIM), 0);
    }
    if ((hv != 0) != lv_obj_has_state(sw_hvac, LV_STATE_CHECKED)) {
        if (hv != 0) lv_obj_add_state(sw_hvac, LV_STATE_CHECKED);
        else         lv_obj_clear_state(sw_hvac, LV_STATE_CHECKED);
    }
    if (retoon_bridge_connected() != !lv_obj_has_state(sw_hvac, LV_STATE_DISABLED)) {
        if (retoon_bridge_connected()) lv_obj_clear_state(sw_hvac, LV_STATE_DISABLED);
        else                           lv_obj_add_state(sw_hvac, LV_STATE_DISABLED);
    }
}
static void on_hvac_switch(lv_event_t * e) {
    int want = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    hvac_row_sync();                          /* back to the real state until confirmed */
    rt_hvac_confirm_open(want, hvac_row_sync);
}
static void heating_tick(void) {
    hvac_row_sync();
    chinst_row_sync();
    offset_sync();
    preheat_row_sync();
    if (s_ot_err_display_countdown > 0) {
        s_ot_err_display_countdown--;
        if (lbl_boiler_mode) {
            lv_label_set_text(lbl_boiler_mode, tr("Huidige modus: On/Off (OT-fout)", "Current mode: On/Off (OT error)"));
        }
        if (lbl_boiler_ot) {
            lv_label_set_text(lbl_boiler_ot, tr("Geen ketelreactie: teruggezet naar On/Off", "No boiler response: reverted to On/Off"));
        }
        return;
    }

    /* The automatic revert to On/Off (CR6) only happens at the end of the
     * check that follows the user's own switch to OpenTherm (below). It used
     * to fire whenever this modal was open and happ_thermstat reported an OT
     * error, even a transient one, and wrote On/Off to the device: an
     * OpenTherm boiler then never fired again (field report). Any other OT
     * error is only shown ("OT-link FOUT"), the setting is left alone. */
    if (s_ot_check_countdown > 0) {
        s_ot_check_countdown--;
        if (lbl_boiler_mode) {
            /* Keep concise so it never collides with the switch label on the right */
            lv_label_set_text(lbl_boiler_mode, tr("Huidige modus: controleren...", "Current mode: checking..."));
        }
        if (lbl_boiler_ot) {
            /* Full-width line at SY(70) displays the remaining seconds */
            lv_label_set_text_fmt(lbl_boiler_ot,
                tr("OpenTherm ketel zoeken... (%d s)", "Searching for OpenTherm boiler... (%d s)"),
                s_ot_check_countdown + 1);
        }
        return;
    } else if (s_ot_check_countdown == 0) {
        s_ot_check_countdown = -1;
        /* Timeout reached: check if OpenTherm communications are active */
        if (toon_state.ot_comm_error != 0) {
            /* No OpenTherm comms found: move back to On/Off (CR6) */
            s_ot_err_display_countdown = 6;
            thermostat_set_boiler_type(1);
            toon_state.boiler_type = 1;           /* show it now, before happ_thermstat's read-back */
            if (sw_boiler) {
                lv_obj_add_state(sw_boiler, LV_STATE_CHECKED);
            }
            if (lbl_boiler_mode) {
                lv_label_set_text(lbl_boiler_mode, tr("Huidige modus: On/Off (OT-fout)", "Current mode: On/Off (OT error)"));
            }
            if (lbl_boiler_ot) {
                lv_label_set_text(lbl_boiler_ot, tr("Geen ketelreactie: teruggezet naar On/Off", "No boiler response: reverted to On/Off"));
            }
            return;
        }
    }

    if (lbl_boiler_mode) {
        const char * m = (toon_state.boiler_type == 0) ? "OpenTherm" : "On/Off";
        lv_label_set_text_fmt(lbl_boiler_mode, tr("Huidige modus: %s", "Current mode: %s"), m);
    }
    if (lbl_boiler_ot) {
        if (toon_state.boiler_type == 0) {
            lv_label_set_text_fmt(lbl_boiler_ot, tr("Modulatie %d%%   -   OT-link %s", "Modulation %d%%   -   OT link %s"),
                                  (int)toon_state.modulation_level,
                                  toon_state.ot_comm_error ? tr("FOUT", "ERROR") : "OK");
        } else {
            lv_label_set_text(lbl_boiler_ot, "");
        }
    }
}
void open_heating_modal(lv_event_t * e) {
    (void)e;
    int rt_hvac_row = rt_hvac_ui_active();     /* ReToon: its thermostat switch first */
    lv_obj_t * p = modal_open(tr("Verwarming", "Heating"), rt_hvac_row ? 675 : 600);
    int y = 70;
    sw_hvac = lbl_hvac_val = NULL;
    if (rt_hvac_row) {
        lv_obj_t * rh = panel_row(p, y, tr("Verwarming (ReToon)", "Heating (ReToon)"), &lbl_hvac_val);
        sw_hvac = row_switch(rh, retoon_hvac() != 0, on_hvac_switch);
        hvac_row_sync();
        y += 75;
    }

    /* indoor temp calibration */
    lv_obj_t * r = panel_row(p, y, tr("Correctie binnentemperatuur", "Indoor temp offset"), &lbl_offset_val);
    if (heat_readonly()) {
        lv_label_set_text(lbl_offset_val, heat_readonly_text());
        sl_offset = row_slider(r, -60, 60, 0, on_offset_change);
        lv_obj_add_state(sl_offset, LV_STATE_DISABLED);
    } else {
        /* Stock: shared with the stock GUI, read from / written to
         * happ_thermstat. ReToon: thermostat.json, read back from retoon/climate. */
        sl_offset = row_slider(r, -offset_range(), offset_range(), 0, on_offset_change);
        lv_obj_add_event_cb(sl_offset, on_offset_change, LV_EVENT_RELEASED, NULL);
        offset_sync();
        if (!platform_is_retoon() || settings.client_mode) boxtalk_get_temp_offset();
    }
    y += 85;

    /* pre-heating (aanwarmvervroeging) */
    lv_obj_t * r_ph = panel_row(p, y, tr("Voorverwarmen (aanwarmen)", "Pre-heating (optimal start)"), &lbl_preheat_val);
    /* row_switch also moves the value label left of the switch. */
    sw_preheat_settings = row_switch(r_ph, toon_state.preheating_enabled, on_preheat_settings_toggle);
    s_preheat_shown = -1;
    if (heat_readonly()) {
        /* The slave's own happ_thermstat doesn't drive the boiler. */
        lv_obj_add_state(sw_preheat_settings, LV_STATE_DISABLED);
        lv_label_set_text(lbl_preheat_val, heat_readonly_text());
    } else {
        preheat_row_sync();
    }
    y += 75;

    /* Verwarmingsinstallatie: Standaard / Handmatig (max flow temperature,
     * max heating rate); tap the row for the dialog. */
    lv_obj_t * r_ci = panel_row(p, y, tr("Verwarmingsinstallatie", "Heating installation"), &lbl_chinst_val);
    lv_obj_set_style_text_font(lbl_chinst_val, SF(20), 0);
    lv_obj_align(lbl_chinst_val, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    chinst_shown = -2;
    if (heat_install_readonly()) {
        lv_label_set_text(lbl_chinst_val, heat_readonly_text());
    } else {
        lv_obj_t * ed = lv_label_create(r_ci);
        lv_label_set_text(ed, tr("Wijzigen " LV_SYMBOL_RIGHT, "Change " LV_SYMBOL_RIGHT));
        lv_obj_set_style_text_font(ed, SF(20), 0);
        lv_obj_set_style_text_color(ed, lv_color_hex(THEME_ACCENT_BLUE), 0);
        lv_obj_align(ed, LV_ALIGN_RIGHT_MID, 0, 0);
        lv_obj_add_event_cb(r_ci, open_chinst_dialog, LV_EVENT_CLICKED, NULL);
        chinst_row_sync();
        thermostat_get_ch_settings();
    }
    y += 85;

    /* boiler control type */
    lv_obj_t * box = lv_obj_create(p);
    lv_obj_set_size(box, SX(800), SY(200));
    lv_obj_align(box, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_obj_set_style_bg_color(box, lv_color_hex(0x1f3050), 0);
    lv_obj_set_style_border_width(box, 0, 0);
    lv_obj_set_style_radius(box, 12, 0);
    lv_obj_set_style_pad_all(box, 14, 0);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(box, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t * hdr = lv_label_create(box);
    lv_obj_set_style_text_color(hdr, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_text_font(hdr, SF(22), 0);
    lv_label_set_text(hdr, tr("Ketelregeling", "Boiler control"));
    lv_obj_align(hdr, LV_ALIGN_TOP_LEFT, 0, 0);

    s_ot_check_countdown = -1;
    s_ot_err_display_countdown = 0;
    sw_boiler = lv_switch_create(box);
    lv_obj_set_size(sw_boiler, SX(64), SY(30));
    lv_obj_align(sw_boiler, LV_ALIGN_TOP_RIGHT, SX(-4), SY(2));
    if (toon_state.boiler_type == 0) lv_obj_clear_state(sw_boiler, LV_STATE_CHECKED);
    else                             lv_obj_add_state(sw_boiler, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw_boiler, on_boiler_switch, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t * swlbl = lv_label_create(box);
    lv_obj_set_style_text_color(swlbl, lv_color_hex(0x88aabb), 0);
    lv_obj_set_style_text_font(swlbl, SF(18), 0);
    lv_label_set_text(swlbl, tr("Uit = OpenTherm    Aan = On/Off", "Off = OpenTherm    On = On/Off"));
    lv_obj_align(swlbl, LV_ALIGN_TOP_RIGHT, SX(-4), SY(38));

    lbl_boiler_mode = lv_label_create(box);
    lv_obj_set_style_text_color(lbl_boiler_mode, lv_color_hex(0xffcc44), 0);
    lv_obj_set_style_text_font(lbl_boiler_mode, SF(22), 0);
    lv_obj_align(lbl_boiler_mode, LV_ALIGN_TOP_LEFT, 0, SY(36));

    lbl_boiler_ot = lv_label_create(box);
    lv_obj_set_style_text_color(lbl_boiler_ot, lv_color_hex(0x88aabb), 0);
    lv_obj_set_style_text_font(lbl_boiler_ot, SF(18), 0);
    lv_obj_align(lbl_boiler_ot, LV_ALIGN_TOP_LEFT, 0, SY(70));

    lv_obj_t * warn = lv_label_create(box);
    lv_obj_set_style_text_color(warn, lv_color_hex(0xcc7766), 0);
    lv_obj_set_style_text_font(warn, SF(18), 0);
    lv_label_set_long_mode(warn, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(warn, SX(772));
    lv_label_set_text(warn,
        tr("Wijzigen schrijft direct naar de ketel. Je wordt om bevestiging gevraagd.",
           "Changing this writes to the live boiler. You'll be asked to confirm."));
    lv_obj_align(warn, LV_ALIGN_BOTTOM_LEFT, 0, 0);

    /* refresh the boiler labels live + re-query the type */
    heating_tick();
    boxtalk_get_boiler_type();
    modal_tick_fn = heating_tick;
    modal_timer = lv_timer_create(modal_timer_cb, 1000, NULL);
}

/* ---------- Preset temperatures ---------- */
/* Each scheme state (0=Comfort..3=Away) has a stored room-setpoint inside
 * happ_thermstat — that's the temperature the schedule daemon snaps to
 * when it transitions between presets, AND what the one-tap preset
 * buttons on the home/heater screens apply. Without an editor those
 * values can only be set via the stock Toon UI (which we replaced) or
 * by hand-poking the HTTP API. */
#include "ui_form.h"
static lv_obj_t * pst_step[4];               /* the - value + control of each stand */
static int        last_preset_centi[4] = {-1,-1,-1,-1};
static int        pst_pending[4];            /* a value not sent yet: a held button changes it ten times a second */
static lv_timer_t * pst_timer = NULL;

/* The standard values of a Toon (docs/API.md: GET /api/presets answers 2000, 1900, 1600, 1500). */
static const int PST_DEFAULT_C[4] = { 2000, 1900, 1600, 1500 };

static void pst_flush(void) {
    for (int i = 0; i < 4; i++) {
        if (!pst_pending[i]) continue;
        pst_pending[i] = 0;
        if (pst_step[i]) thermostat_set_state_value(i, ui_form_stepper_get(pst_step[i]) * 10);
    }
}
static void pst_timer_cb(lv_timer_t * t) { (void)t; pst_flush(); lv_timer_del(pst_timer); pst_timer = NULL; }

static void on_preset_change(lv_event_t * e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    int centi = ui_form_stepper_get(lv_event_get_target(e)) * 10;
    if (centi == last_preset_centi[idx]) return;
    last_preset_centi[idx] = centi;
    pst_pending[idx] = 1;
    if (pst_timer) lv_timer_reset(pst_timer);
    else pst_timer = lv_timer_create(pst_timer_cb, 400, NULL);       /* one write after the last tap, not one per step */
}
static void on_presets_delete(lv_event_t * e) {
    (void)e;
    pst_flush();                                   /* the window closes before the pause is over: write it now */
    if (pst_timer) { lv_timer_del(pst_timer); pst_timer = NULL; }
    for (int i = 0; i < 4; i++) pst_step[i] = NULL;
}
static void on_presets_default_yes(lv_event_t * e) {
    (void)e;
    for (int i = 0; i < 4; i++) {
        if (pst_step[i]) ui_form_stepper_set(pst_step[i], PST_DEFAULT_C[i] / 10);
        last_preset_centi[i] = PST_DEFAULT_C[i];
        pst_pending[i] = 0;
        thermostat_set_state_value(i, PST_DEFAULT_C[i]);
    }
}
static void on_presets_default(lv_event_t * e) {
    (void)e;
    static char kept[160];
    snprintf(kept, sizeof kept, tr("Comfort wordt %.1f, Thuis %.1f, Slapen %.1f en Weg %.1f \xc2\xb0""C.",
                                   "Comfort becomes %.1f, Home %.1f, Sleep %.1f and Away %.1f \xc2\xb0""C."),
             PST_DEFAULT_C[0] / 100.0, PST_DEFAULT_C[1] / 100.0, PST_DEFAULT_C[2] / 100.0, PST_DEFAULT_C[3] / 100.0);
    ui_form_dialog(cur_modal, tr("Terug naar standaard?", "Back to the defaults?"), kept,
                   tr("Annuleren", "Cancel"), tr("Terugzetten", "Reset"), 0, on_presets_default_yes, NULL);
}

void open_presets_modal(lv_event_t * e) {
    (void)e;
    /* on ReToon thermostat_set_state_value writes toon-boilerd's thermostat.json */
    g_modal_wide = 1;                                   /* the form uses the whole width (STYLEGUIDE section 9) */
    lv_obj_t * p = modal_open(tr("Voorkeurstemperaturen", "Preset temperatures"), 480);
    lv_obj_add_event_cb(p, on_presets_delete, LV_EVENT_DELETE, NULL);
    modal_set_subtitle(tr("De vier standen van de thermostaat", "The four modes of the thermostat"));
    static const char * names[4];
    names[0] = tr("COMFORT", "COMFORT");
    names[1] = tr("THUIS",   "HOME");
    names[2] = tr("SLAPEN",  "SLEEP");
    names[3] = tr("WEG",     "AWAY");
    ui_form_t f = ui_form_begin(p, 4, 70, modal_form_w());
    ui_form_cols(&f, 2);
    for (int i = 0; i < 4; i++) {
        int v = boxtalk_get_state_value(i);
        if (v < 500) v = PST_DEFAULT_C[i];   /* fallback if happ_thermstat unreachable */
        last_preset_centi[i] = v;
        pst_pending[i] = 0;
        ui_form_t g = ui_form_group_begin(&f, 1, names[i]);
        pst_step[i] = ui_form_stepper(&g, 1, "", 50, 300, v / 10, 0, "%d.%d \xc2\xb0""C", on_preset_change, (void *)(intptr_t)i);
        ui_form_stepper_cfg(pst_step[i], 5, 1);          /* half a degree a tap, the value in tenths */
        ui_form_group_end(&g);
    }
    ui_form_cols(&f, 1);
    ui_form_btn_t bt[1] = { { tr("Terug naar standaard", "Back to defaults"), 260, on_presets_default, NULL, 0 } };
    ui_form_buttons_left(&f, bt, 1, NULL);
    ui_form_end(&f);
}

#ifdef SIM
/* The sim test (sim.c, `formstest`) reaches the - value + controls of Voorkeurstemperaturen and its reset. */
lv_obj_t * settings_presets_sim_obj(int i) { return i >= 0 && i < 4 ? pst_step[i] : NULL; }
void settings_presets_sim_default(void) { on_presets_default_yes(NULL); }
#endif

#ifdef SIM
/* Simulator hook "chinstman" (screen_settings_sim_modal): the installation dialog with a
 * manual installation filled in. */
void chinst_sim_manual(void) {
    open_heating_modal(NULL); open_chinst_dialog(NULL);
    chinst_type = CH_INST_MANUAL; chinst_temp = 60; chinst_rate = 2; chinst_paint();
}
#endif
