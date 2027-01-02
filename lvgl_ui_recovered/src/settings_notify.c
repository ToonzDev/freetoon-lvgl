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
#include "month_note.h"   /* Maandoverzicht */
#include "stats_night.h"  /* Sluipverbruik */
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
#include "ui_form.h"

/* ============== Meldingen: notifications from outside (#102) ============== */
static lv_obj_t * nx_lbl_test = NULL;
static lv_obj_t * nx_key = NULL;          /* the token field */
static lv_obj_t * nx_quiet_from = NULL;
static lv_obj_t * nx_quiet_to = NULL;

/* Quiet hours of the notifications: on when notify_quiet_on says so; -1 (never set) = on when the two times differ. */
static int nx_quiet_is_on(void) {
    return settings.notify_quiet_on < 0 ? settings.notify_quiet_from != settings.notify_quiet_to : settings.notify_quiet_on;
}

/* How to send a notification: address, header, MQTT topic and an example, for the popup "Toon voorbeeld JSON". */
static const char * nx_example_text(void) {
    static char buf[640];
    char ip[40];
    ft_lan_ip(ip, sizeof ip);
    snprintf(buf, sizeof buf,
        tr("HTTP:  POST http://%s:10081/api/notify\n"
           "       header  X-FreeToon-Token: <sleutel>\n"
           "MQTT:  freetoon/toon/notify  (broker uit mqtt.cfg)\n\n"
           "{\"title\":\"Voordeur\", \"text\":\"Er wordt aangebeld\",\n"
           " \"priority\":\"info|normal|urgent\", \"icon\":\"bell\", \"timeout\":60}",
           "HTTP:  POST http://%s:10081/api/notify\n"
           "       header  X-FreeToon-Token: <token>\n"
           "MQTT:  freetoon/toon/notify  (broker from mqtt.cfg)\n\n"
           "{\"title\":\"Front door\", \"text\":\"Someone rang\",\n"
           " \"priority\":\"info|normal|urgent\", \"icon\":\"bell\", \"timeout\":60}"), ip);
    return buf;
}

static void nx_key_show(void) {
    if (nx_key) lv_textarea_set_text(nx_key, settings.notify_token);
}

static void on_nx_enable(lv_event_t * e) {
    settings.notify_enabled = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    if (settings.notify_enabled && !settings.notify_token[0]) notify_ext_new_token();
    settings_save();
    nx_key_show();
}
static void on_nx_new_token(lv_event_t * e) {
    (void)e;
    notify_ext_new_token();
    settings_save();
    nx_key_show();
}
static void on_nx_quiet_on(lv_event_t * e) {
    int on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings.notify_quiet_on = on;
    if (on && settings.notify_quiet_from == settings.notify_quiet_to) {      /* switched on with two equal times: use the usual night */
        settings.notify_quiet_from = 23; settings.notify_quiet_to = 7;
        if (nx_quiet_from) ui_form_stepper_set(nx_quiet_from, 23);
        if (nx_quiet_to)   ui_form_stepper_set(nx_quiet_to, 7);
    }
    if (nx_quiet_from) ui_form_enable(nx_quiet_from, on);
    if (nx_quiet_to)   ui_form_enable(nx_quiet_to, on);
    settings_save();
}
static void on_nx_quiet(lv_event_t * e) {
    int which = (int)(intptr_t)lv_event_get_user_data(e);
    int v = ui_form_stepper_get(lv_event_get_target(e));
    if (which == 0) settings.notify_quiet_from = v; else settings.notify_quiet_to = v;
    settings_save();
}
static void on_nx_test(lv_event_t * e) {
    (void)e;
    const char * js = tr(
        "{\"title\":\"Testmelding\",\"text\":\"Zo ziet een melding van buiten eruit.\\nKies OK om te sluiten.\","
        "\"priority\":\"normal\",\"icon\":\"bell\",\"timeout\":20,\"sender\":\"FreeToon\",\"id\":\"test\"}",
        "{\"title\":\"Test notification\",\"text\":\"This is what a notification from outside looks like.\\nTap OK to close.\","
        "\"priority\":\"normal\",\"icon\":\"bell\",\"timeout\":20,\"sender\":\"FreeToon\",\"id\":\"test\"}");
    int rc = notify_ext_post_json(js, strlen(js), "Test");
    if (nx_lbl_test)
        lv_label_set_text(nx_lbl_test, rc == NOTIFY_OK ? "" :
                          tr("Zet eerst 'Meldingen van buiten' aan.", "Switch on 'Notifications from outside' first."));
}
static void on_nx_example(lv_event_t * e) {
    (void)e;
    ui_form_dialog(cur_modal, tr("Een melding sturen", "Sending a notification"), nx_example_text(),
                   tr("Sluiten", "Close"), tr("Testmelding", "Test"), 0, on_nx_test, NULL);
}
static void on_nx_kinds(lv_event_t * e) {
    (void)e;
    static const char * const terms[3] = { "info", "normal", "urgent" };
    const char * tx[3] = { tr("Alleen als het scherm aan is.", "Only while the screen is on."),
                           tr("Maakt het scherm wakker, behalve in de stille uren.", "Wakes the screen, except in the quiet hours."),
                           tr("Altijd, en blijft staan tot je op OK tikt.", "Always, and stays until you tap OK.") };
    ui_form_dialog_terms(cur_modal, tr("Soorten melding", "Kinds of notification"), terms, tx, 3,
                         tr("Alles komt ook in Berichten.", "Everything also goes to Messages."),
                         NULL, tr("Sluiten", "Close"), 0, NULL, NULL);
}
/* The Toon's own message: the house uses more electricity at night than it did (stats_night.c). */
static void on_nx_night(lv_event_t * e) {
    settings.night_check = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    if (!settings.night_check && settings.night_told_w > 0) { snight_message_clear(); settings.night_told_w = 0; }
    settings_save();
}
/* And the other one: the report of the month that is over is ready (month_note.c). */
static void on_nx_month(lv_event_t * e) {
    settings.month_note = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    if (!settings.month_note) month_note_clear();
    settings_save();
}
static void on_nx_modal_delete(lv_event_t * e) { (void)e; nx_lbl_test = nx_key = nx_quiet_from = nx_quiet_to = NULL; }

/* A block "quiet hours": a switch and the two times as - and +. wide: from and to side by side (a block as wide as the
 * form); not wide: one under the other (half the form). Returns the switch; from / to get the two steppers. */
static lv_obj_t * qh_block(ui_form_t * f, int span, const char * heading, int wide, int on, int from, int to,
                           lv_event_cb_t cb_on, void * ud_on, lv_event_cb_t cb_time, void * ud_from, void * ud_to,
                           lv_obj_t ** o_from, lv_obj_t ** o_to, ui_form_t * keep_open) {
    ui_form_t g = ui_form_group_begin(f, span, heading);
    lv_obj_t * sw = ui_form_toggle(&g, 1, tr("Stille uren gebruiken", "Use quiet hours"), on, cb_on, ud_on, 0);
    if (wide) ui_form_cols(&g, 2);
    *o_from = ui_form_stepper(&g, 1, tr("Van", "From"), 0, 23, from, 1, "%02d:00", cb_time, ud_from);
    *o_to   = ui_form_stepper(&g, 1, tr("Tot", "Until"), 0, 23, to, 1, "%02d:00", cb_time, ud_to);
    if (wide) ui_form_cols(&g, 1);
    ui_form_enable(*o_from, on);
    ui_form_enable(*o_to, on);
    if (keep_open) { *keep_open = g; return sw; }          /* the caller adds more and closes the block */
    ui_form_group_end(&g);
    return sw;
}

void open_notify_modal(lv_event_t * e) {
    (void)e;
    g_modal_wide = 1;                                       /* the form uses the whole width (STYLEGUIDE section 9) */
    lv_obj_t * p = modal_open(tr("Meldingen", "Notifications"), 480);
    lv_obj_add_event_cb(p, on_nx_modal_delete, LV_EVENT_DELETE, NULL);
    lv_obj_t * sw = modal_add_enable(tr("Van buiten", "From outside"), settings.notify_enabled, on_nx_enable, NULL);
    ui_form_t f = ui_form_begin(p, 4, 70, modal_form_w());

    ui_form_cols(&f, 2);
    ui_form_t gn = ui_form_group_begin(&f, 1, tr("BERICHT VAN DE TOON ZELF", "MESSAGE FROM THE TOON ITSELF"));
    if (settings.client_mode)                               /* the master checks; its message is in Berichten here too */
        ui_form_note(&gn, tr("Berichten over sluipverbruik en het maandoverzicht stel je in op de hoofd-Toon. Ze staan ook hier in Berichten.",
                             "You set the messages about standby use and the monthly report on the main Toon. They are in Messages here too."));
    else {
        ui_form_toggle(&gn, 1, tr("Als het sluipverbruik stijgt", "When the standby use rises"),
                       settings.night_check, on_nx_night, NULL, 0);
        ui_form_toggle(&gn, 1, tr("Als het maandoverzicht klaar is", "When the monthly report is ready"),
                       settings.month_note, on_nx_month, NULL, 0);
    }
    ui_form_group_end(&gn);
    ui_page_gate_exempt(sw, gn.card);                       /* the header switch is about messages from outside */
    ui_form_t gk = ui_form_group_begin(&f, 1, tr("SLEUTEL", "TOKEN"));
    nx_key = ui_form_field_btn(&gk, 1, "X-FreeToon-Token", tr("Vernieuw", "Renew"), on_nx_new_token, NULL, NULL);
    lv_textarea_set_one_line(nx_key, true);
    lv_obj_clear_flag(nx_key, LV_OBJ_FLAG_CLICKABLE);       /* it is shown, not typed */
    nx_key_show();
    {
        char ip[40], t[160];
        ft_lan_ip(ip, sizeof ip);
        snprintf(t, sizeof t, tr("Stuur naar http://%s:10081/api/notify of MQTT freetoon/toon/notify.",
                                 "Send to http://%s:10081/api/notify or MQTT freetoon/toon/notify."), ip);
        ui_form_note(&gk, t);
    }
    ui_form_group_end(&gk);
    ui_form_cols(&f, 1);

    qh_block(&f, 1, tr("STILLE UREN VOOR MELDINGEN", "QUIET HOURS FOR NOTIFICATIONS"), 1, nx_quiet_is_on(),
             settings.notify_quiet_from, settings.notify_quiet_to, on_nx_quiet_on, NULL, on_nx_quiet,
             (void *)(intptr_t)0, (void *)(intptr_t)1, &nx_quiet_from, &nx_quiet_to, NULL);

    ui_form_btn_t bt[3] = { { tr("Testmelding", "Test"), 200, on_nx_test, NULL, 0 },
                            { tr("Toon voorbeeld JSON", "Show example JSON"), 250, on_nx_example, NULL, 0 },
                            { tr("Soorten melding", "Kinds"), 220, on_nx_kinds, NULL, 0 } };
    ui_form_buttons_left(&f, bt, 3, NULL);
    nx_lbl_test = ui_form_note(&f, "");
    lv_obj_set_style_text_color(nx_lbl_test, lv_color_hex(UI_AMBER), 0);
    ui_form_end(&f);
}

/* ============== Geluid: notification sounds, ReToon only (sound.h) ==============
 * The tile shows only when sound_available(): on the stock software there is
 * no sound at all. */
static lv_obj_t * snd_quiet_from = NULL;
static lv_obj_t * snd_quiet_to = NULL;

static void on_snd_switch(lv_event_t * e) {
    int * field = (int *)lv_event_get_user_data(e);
    *field = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
}
static void on_snd_vol(lv_event_t * e) {
    settings.sound_volume = (lv_slider_get_value(lv_event_get_target(e)) + 1) * 10;
    settings_save();
}
static void on_snd_quiet_on(lv_event_t * e) {
    on_snd_switch(e);
    if (snd_quiet_from) ui_form_enable(snd_quiet_from, settings.sound_quiet);
    if (snd_quiet_to)   ui_form_enable(snd_quiet_to, settings.sound_quiet);
}
static void on_snd_quiet(lv_event_t * e) {
    int which = (int)(intptr_t)lv_event_get_user_data(e);
    int v = ui_form_stepper_get(lv_event_get_target(e));
    if (which == 0) settings.sound_quiet_from = v; else settings.sound_quiet_to = v;
    settings_save();
}
void on_snd_test(lv_event_t * e) { (void)e; sound_test(); }
static void on_snd_modal_delete(lv_event_t * e) { (void)e; snd_quiet_from = snd_quiet_to = NULL; }

void open_sound_modal(lv_event_t * e) {
    (void)e;
    g_modal_wide = 1;                                       /* the form uses the whole width (STYLEGUIDE section 9) */
    lv_obj_t * p = modal_open(tr("Geluid", "Sound"), 480);
    lv_obj_add_event_cb(p, on_snd_modal_delete, LV_EVENT_DELETE, NULL);
    modal_add_enable(tr("Inschakelen", "Enable"), settings.sound_enabled, on_snd_switch, &settings.sound_enabled);
    modal_set_subtitle(tr("Geluid bij berichten en meldingen", "Sound for messages and notifications"));
    ui_form_t f = ui_form_begin(p, 4, 70, modal_form_w());
    ui_form_cols(&f, 2);

    ui_form_t g1 = ui_form_group_begin(&f, 1, tr("WANNEER EEN GELUID", "WHEN TO PLAY A SOUND"));
    ui_form_toggle(&g1, 1, tr("Nieuwe berichten", "New messages"), settings.sound_messages, on_snd_switch, &settings.sound_messages, 0);
    ui_form_toggle(&g1, 1, tr("Meldingen van buiten", "Notifications from outside"), settings.sound_notify, on_snd_switch, &settings.sound_notify, 0);
    ui_form_toggle(&g1, 1, tr("Deurbel", "Doorbell"), settings.sound_doorbell, on_snd_switch, &settings.sound_doorbell, 0);
    static const char * const vol_txt[10] = { "10 %", "20 %", "30 %", "40 %", "50 %", "60 %", "70 %", "80 %", "90 %", "100 %" };
    int vi = (settings.sound_volume + 5) / 10 - 1;           /* a stored value that is not a multiple of 10 stands on the nearest stop */
    ui_form_stops(&g1, 1, tr("Volume", "Volume"), vol_txt, 10, vi < 0 ? 0 : vi > 9 ? 9 : vi, on_snd_vol, NULL);
    ui_form_group_end(&g1);

    ui_form_t g2;
    qh_block(&f, 1, tr("STILLE UREN VOOR GELUID", "QUIET HOURS FOR SOUND"), 0, settings.sound_quiet,
             settings.sound_quiet_from, settings.sound_quiet_to, on_snd_quiet_on, &settings.sound_quiet, on_snd_quiet,
             (void *)(intptr_t)0, (void *)(intptr_t)1, &snd_quiet_from, &snd_quiet_to, &g2);
    ui_form_toggle(&g2, 1, tr("Urgent en deurbel blijven klinken", "Urgent and doorbell keep sounding"),
                   settings.sound_quiet_urgent, on_snd_switch, &settings.sound_quiet_urgent, 0);
    ui_form_group_end(&g2);

    ui_form_cols(&f, 1);
    ui_form_btn_t bt[1] = { { tr("Test", "Test"), 200, on_snd_test, NULL, 0 } };
    ui_form_buttons_left(&f, bt, 1, NULL);
    ui_form_note(&f, tr("Test speelt alle geluiden na elkaar: bericht, melding, urgente melding, deurbel. "
                        "Een bericht of melding klinkt een keer; hetzelfde soort hooguit eens per 10 seconden.",
                        "Test plays every sound in a row: message, notification, urgent notification, doorbell. "
                        "A message or notification sounds once; the same kind at most once per 10 seconds."));
    ui_form_end(&f);
}

#ifdef SIM
/* The sim test (sim.c, `formstest`) reaches the quiet-hours controls of Meldingen (0 = switch is the header, 1 = from,
 * 2 = to) and of Geluid (3 = from, 4 = to). */
lv_obj_t * settings_notify_sim_obj(int which) {
    switch (which) { case 1: return nx_quiet_from; case 2: return nx_quiet_to; case 3: return snd_quiet_from; case 4: return snd_quiet_to; }
    return NULL;
}
#endif
