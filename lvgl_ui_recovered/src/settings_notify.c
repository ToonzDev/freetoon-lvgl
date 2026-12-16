/*
 * settings_notify.c - Settings windows "Meldingen" (notifications from outside, #102)
 * and "Geluid" (notification sounds, ReToon). Moved out of screen_settings.c (#104);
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
/* ============== Meldingen: notifications from outside (#102) ============== */
static lv_obj_t * nx_lbl_help = NULL;
static lv_obj_t * nx_lbl_test = NULL;

static void nx_help_text(void) {
    if (!nx_lbl_help) return;
    char ip[40];
    ft_lan_ip(ip, sizeof ip);
    if (!settings.notify_enabled) {
        lv_label_set_text(nx_lbl_help, tr("Uit: de Toon neemt geen meldingen aan.",
                                          "Off: the Toon accepts no notifications."));
        return;
    }
    lv_label_set_text_fmt(nx_lbl_help,
        tr("Sleutel: %s\n\n"
           "HTTP:  POST http://%s:10081/api/notify\n"
           "       header  X-FreeToon-Token: <sleutel>\n"
           "MQTT:  freetoon/toon/notify  (broker uit mqtt.cfg)\n\n"
           "JSON:  {\"title\":\"Voordeur\", \"text\":\"Er wordt aangebeld\",\n"
           "        \"priority\":\"info|normal|urgent\", \"icon\":\"bell\", \"timeout\":60}",
           "Token: %s\n\n"
           "HTTP:  POST http://%s:10081/api/notify\n"
           "       header  X-FreeToon-Token: <token>\n"
           "MQTT:  freetoon/toon/notify  (broker from mqtt.cfg)\n\n"
           "JSON:  {\"title\":\"Front door\", \"text\":\"Someone rang\",\n"
           "        \"priority\":\"info|normal|urgent\", \"icon\":\"bell\", \"timeout\":60}"),
        settings.notify_token, ip);
}

static void on_nx_enable(lv_event_t * e) {
    settings.notify_enabled = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    if (settings.notify_enabled && !settings.notify_token[0]) notify_ext_new_token();
    settings_save();
    nx_help_text();
}
static void on_nx_new_token(lv_event_t * e) {
    (void)e;
    notify_ext_new_token();
    settings_save();
    nx_help_text();
}
static void on_nx_quiet(lv_event_t * e) {
    lv_obj_t * dd = lv_event_get_target(e);
    int which = (int)(intptr_t)lv_event_get_user_data(e);
    int v = (int)lv_dropdown_get_selected(dd);
    if (which == 0) settings.notify_quiet_from = v; else settings.notify_quiet_to = v;
    settings_save();
}
static void on_nx_test(lv_event_t * e) {
    (void)e;
    const char * js = tr(
        "{\"title\":\"Testmelding\",\"text\":\"Zo ziet een melding van buiten eruit.\\nTik op OK om te sluiten.\","
        "\"priority\":\"normal\",\"icon\":\"bell\",\"timeout\":20,\"sender\":\"FreeToon\",\"id\":\"test\"}",
        "{\"title\":\"Test notification\",\"text\":\"This is what a notification from outside looks like.\\nTap OK to close.\","
        "\"priority\":\"normal\",\"icon\":\"bell\",\"timeout\":20,\"sender\":\"FreeToon\",\"id\":\"test\"}");
    int rc = notify_ext_post_json(js, strlen(js), "Test");
    if (nx_lbl_test)
        lv_label_set_text(nx_lbl_test, rc == NOTIFY_OK ? "" :
                          tr("Zet eerst 'Meldingen van buiten' aan.", "Switch on 'Notifications from outside' first."));
}
static void on_nx_modal_delete(lv_event_t * e) { (void)e; nx_lbl_help = nx_lbl_test = NULL; }

void open_notify_modal(lv_event_t * e) {
    (void)e;
    lv_obj_t * p = modal_open(tr("Meldingen", "Notifications"), 600);
    lv_obj_add_event_cb(p, on_nx_modal_delete, LV_EVENT_DELETE, NULL);
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    int y = 70;

    modal_add_enable(tr("Inschakelen", "Enable"), settings.notify_enabled, on_nx_enable, NULL);
    modal_set_subtitle(tr("Van buiten", "From outside"));

    /* quiet hours: only "urgent" wakes a dark screen */
    lv_obj_t * r = panel_row(p, y, tr("Stille uren", "Quiet hours"), NULL);
    {
        static char hours[24 * 6 + 1];
        if (!hours[0]) {
            size_t o = 0;
            for (int h = 0; h < 24; h++) o += (size_t)snprintf(hours + o, sizeof hours - o, h ? "\n%02d:00" : "%02d:00", h);
        }
        for (int k = 0; k < 2; k++) {
            lv_obj_t * dd = lv_dropdown_create(r);
            lv_dropdown_set_options(dd, hours);
            lv_dropdown_set_selected(dd, (uint16_t)(k == 0 ? settings.notify_quiet_from : settings.notify_quiet_to));
            lv_obj_set_width(dd, SX(120));
            lv_obj_align(dd, LV_ALIGN_RIGHT_MID, k == 0 ? SX(-176) : SX(-12), 0);
            lv_obj_add_event_cb(dd, on_nx_quiet, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)k);
        }
        lv_obj_t * tl = lv_label_create(r);
        lv_label_set_text(tl, tr("tot", "to"));
        lv_obj_set_style_text_color(tl, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_align(tl, LV_ALIGN_RIGHT_MID, SX(-142), 0);
    }
    y += 86;

    lv_obj_t * q = lv_label_create(p);
    lv_obj_set_style_text_color(q, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(q, SF(14), 0);
    lv_obj_set_width(q, SX(740));
    lv_label_set_long_mode(q, LV_LABEL_LONG_WRAP);
    lv_label_set_text(q, tr("info: alleen als het scherm aan is.  normal: maakt het scherm wakker, behalve in de stille uren.  "
                            "urgent: altijd, blijft staan tot OK. Alles komt ook in de inbox. Zelfde tijd = geen stille uren.",
                            "info: only while the screen is on.  normal: wakes the screen, except in the quiet hours.  "
                            "urgent: always, stays until OK. Everything also goes to the inbox. Same time = no quiet hours."));
    lv_obj_align(q, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    y += 60;

    lv_obj_t * b1 = modal_small_btn(p, SX(200), tr("Testmelding", "Test"), 0x2e6e3a, on_nx_test, 0);
    lv_obj_align(b1, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_obj_t * b2 = modal_small_btn(p, SX(200), tr("Nieuwe sleutel", "New token"), 0x224466, on_nx_new_token, 0);
    lv_obj_align(b2, LV_ALIGN_TOP_LEFT, SX(220), SY(y));
    nx_lbl_test = lv_label_create(p);
    lv_obj_set_style_text_color(nx_lbl_test, lv_color_hex(0xf0a040), 0);
    lv_obj_set_style_text_font(nx_lbl_test, SF(14), 0);
    lv_label_set_text(nx_lbl_test, "");
    lv_obj_align(nx_lbl_test, LV_ALIGN_TOP_LEFT, SX(440), SY(y + 14));
    y += 60;

    nx_lbl_help = lv_label_create(p);
    lv_obj_set_style_text_color(nx_lbl_help, lv_color_hex(0x9fc4e6), 0);
    lv_obj_set_style_text_font(nx_lbl_help, SF(16), 0);
    lv_obj_set_width(nx_lbl_help, SX(740));
    lv_label_set_long_mode(nx_lbl_help, LV_LABEL_LONG_WRAP);
    lv_obj_align(nx_lbl_help, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    nx_help_text();
}

/* ============== Geluid: notification sounds, ReToon only (sound.h) ==============
 * The tile shows only when sound_available(): on the stock software there is
 * no sound at all. */
static lv_obj_t * snd_lbl_vol = NULL;

static void on_snd_switch(lv_event_t * e) {
    int * field = (int *)lv_event_get_user_data(e);
    *field = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
}
static void on_snd_vol(lv_event_t * e) {
    lv_obj_t * s = lv_event_get_target(e);
    settings.sound_volume = (int)lv_slider_get_value(s);
    if (snd_lbl_vol) lv_label_set_text_fmt(snd_lbl_vol, "%d%%", settings.sound_volume);
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) settings_save();   /* once, not per step */
}
static void on_snd_quiet(lv_event_t * e) {
    lv_obj_t * dd = lv_event_get_target(e);
    int which = (int)(intptr_t)lv_event_get_user_data(e);
    int v = (int)lv_dropdown_get_selected(dd);
    if (which == 0) settings.sound_quiet_from = v; else settings.sound_quiet_to = v;
    settings_save();
}
void on_snd_test(lv_event_t * e) { (void)e; sound_test(); }
static void on_snd_modal_delete(lv_event_t * e) { (void)e; snd_lbl_vol = NULL; }

/* A switch row bound to an int field of settings. */
static void snd_switch_row(lv_obj_t * p, int y, const char * title, int * field) {
    lv_obj_t * r = panel_row(p, y, title, NULL);
    lv_obj_t * sw = lv_switch_create(r);
    lv_obj_set_size(sw, SX(64), SY(30));
    lv_obj_align(sw, LV_ALIGN_RIGHT_MID, SX(-4), 0);
    if (*field) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, on_snd_switch, LV_EVENT_VALUE_CHANGED, field);
}

void open_sound_modal(lv_event_t * e) {
    (void)e;
    g_modal_wide = 1;            /* an empty strip on the right to swipe the list (user, 2026-12-10) */
    lv_obj_t * p = modal_open(tr("Geluid", "Sound"), 900);
    lv_obj_add_event_cb(p, on_snd_modal_delete, LV_EVENT_DELETE, NULL);
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    int y = 70;

    modal_add_enable(tr("Inschakelen", "Enable"), settings.sound_enabled, on_snd_switch, &settings.sound_enabled);
    snd_switch_row(p, y, tr("Nieuwe berichten", "New messages"), &settings.sound_messages);
    y += 86;
    snd_switch_row(p, y, tr("Meldingen van buiten", "Notifications from outside"), &settings.sound_notify);
    y += 86;
    snd_switch_row(p, y, tr("Deurbel", "Doorbell"), &settings.sound_doorbell);
    y += 86;

    lv_obj_t * r = panel_row(p, y, tr("Volume", "Volume"), &snd_lbl_vol);
    lv_label_set_text_fmt(snd_lbl_vol, "%d%%", settings.sound_volume);
    lv_obj_t * s = row_slider(r, 0, 100, settings.sound_volume, on_snd_vol);
    lv_obj_add_event_cb(s, on_snd_vol, LV_EVENT_RELEASED, NULL);
    y += 86;

    snd_switch_row(p, y, tr("Stille uren", "Quiet hours"), &settings.sound_quiet);
    y += 86;
    r = panel_row(p, y, tr("Stil van", "Quiet from"), NULL);
    {
        static char hours[24 * 6 + 1];
        if (!hours[0]) {
            size_t o = 0;
            for (int h = 0; h < 24; h++) o += (size_t)snprintf(hours + o, sizeof hours - o, h ? "\n%02d:00" : "%02d:00", h);
        }
        for (int k = 0; k < 2; k++) {
            lv_obj_t * dd = lv_dropdown_create(r);
            lv_dropdown_set_options(dd, hours);
            lv_dropdown_set_selected(dd, (uint16_t)(k == 0 ? settings.sound_quiet_from : settings.sound_quiet_to));
            lv_obj_set_width(dd, SX(120));
            lv_obj_align(dd, LV_ALIGN_RIGHT_MID, k == 0 ? SX(-176) : SX(-12), 0);
            lv_obj_add_event_cb(dd, on_snd_quiet, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)k);
        }
        lv_obj_t * tl = lv_label_create(r);
        lv_label_set_text(tl, tr("tot", "to"));
        lv_obj_set_style_text_color(tl, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_align(tl, LV_ALIGN_RIGHT_MID, SX(-142), 0);
    }
    y += 86;
    snd_switch_row(p, y, tr("Urgent en deurbel ook in stille uren", "Urgent and doorbell in quiet hours too"),
                   &settings.sound_quiet_urgent);
    y += 86;

    lv_obj_t * b = modal_small_btn(p, SX(200), tr("Test", "Test"), 0x2e6e3a, on_snd_test, 0);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_obj_t * bl = lv_label_create(p);
    lv_obj_set_style_text_color(bl, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(bl, SF(14), 0);
    lv_obj_set_width(bl, SX(540));
    lv_label_set_long_mode(bl, LV_LABEL_LONG_WRAP);
    lv_label_set_text(bl, tr("Speelt alle geluiden na elkaar: bericht, melding, urgente melding, deurbel.",
                             "Plays every sound in a row: message, notification, urgent notification, doorbell."));
    lv_obj_align(bl, LV_ALIGN_TOP_LEFT, SX(220), SY(y + 6));
    y += 66;

    lv_obj_t * q = lv_label_create(p);
    lv_obj_set_style_text_color(q, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(q, SF(14), 0);
    lv_obj_set_width(q, SX(740));
    lv_label_set_long_mode(q, LV_LABEL_LONG_WRAP);
    lv_label_set_text(q, tr("Een bericht of melding klinkt een keer; hetzelfde soort geluid hooguit "
                            "eens per 10 seconden. Zelfde tijd bij van en tot = geen stille uren.",
                            "A message or notification sounds once; the same kind at most once per 10 seconds. "
                            "The same from and to time = no quiet hours."));
    lv_obj_align(q, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
}
