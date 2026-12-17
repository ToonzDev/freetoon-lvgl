/*
 * settings_clients.c - Settings windows about another Toon: "Ketel via Toon" (the boiler on
 * another Toon) and "Clientmodus" (mirror a master Toon). Moved out of screen_settings.c
 * (#104); the shared window helpers are in settings_internal.h.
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

static lv_obj_t * ta_master   = NULL;
static lv_obj_t * ta_master_user = NULL;
static lv_obj_t * ta_master_pass = NULL;
static lv_obj_t * sw_client   = NULL;

/* Boiler on another Toon (boiler_remote.h): this Toon decides when to heat,
 * the Toon wired to the boiler is set to the "on" / "off" setpoint. */
static lv_obj_t * ta_br_host, * ta_br_on, * ta_br_off, * ta_br_sender, * lbl_br_status, * lbl_br_msg;
static void br_tick(void) {
    if (!lbl_br_status) return;
    boiler_remote_status_t st;
    boiler_remote_status(&st);
    char b[420];
    int o = 0;
    if (st.configured) {
        o += snprintf(b + o, sizeof b - o, "%s %s\n", tr("Eigen warmtevraag:", "Own heat demand:"),
                      st.demand < 0 ? "?" : st.demand ? tr("ja", "yes") : tr("nee", "no"));
        if (st.last_sent)
            o += snprintf(b + o, sizeof b - o, "%s %.1f°C (%lds %s)%s\n", tr("Ketel-Toon gezet op", "Boiler Toon set to"),
                          st.sent_setpoint / 100.0, (long)(time(NULL) - st.last_sent), tr("geleden", "ago"),
                          st.reachable ? "" : tr(" - niet bereikbaar", " - not reachable"));
        if (st.reachable && st.remote_temp > -90)
            o += snprintf(b + o, sizeof b - o, "%s %.1f°C, %s %s\n", tr("Ketel-Toon: kamer", "Boiler Toon: room"),
                          st.remote_temp, tr("brander", "burner"),
                          st.remote_burner == 1 || st.remote_burner == 3 ? tr("aan", "on") : tr("uit", "off"));
        if (st.reachable)
            o += snprintf(b + o, sizeof b - o, "%s\n", st.remote_freetoon
                          ? tr("Vangnet actief (FreeToon op de ketel-Toon).", "Safety net on (FreeToon on the boiler Toon).")
                          : tr("Geen vangnet: op de ketel-Toon draait geen FreeToon.", "No safety net: the boiler Toon does not run FreeToon."));
        if (st.error[0]) o += snprintf(b + o, sizeof b - o, "%s\n", st.error);
    }
    if (st.hb_last)
        o += snprintf(b + o, sizeof b - o, "%s %s (%lds %s)%s",
                      tr("Deze Toon wordt aangestuurd door", "This Toon is driven by"), st.hb_from,
                      (long)(time(NULL) - st.hb_last), tr("geleden", "ago"),
                      st.hb_tripped ? tr(" - stil: veilig setpoint gezet", " - silent: safe setpoint set") : "");
    if (!o) snprintf(b, sizeof b, "%s", tr("Uit.", "Off."));
    ui_label_set_text(lbl_br_status, b);
}
/* A setpoint field in hundredths of a °C (settings.boiler_remote_on/off use that unit);
 * a comma works as the decimal point. Empty = dflt, outside 6..30 °C = -1. */
static int br_parse_c(lv_obj_t * ta, int dflt) {
    const char * t = lv_textarea_get_text(ta);
    if (!t || !t[0]) return dflt;
    char buf[16];
    snprintf(buf, sizeof buf, "%s", t);
    for (char * p = buf; *p; p++) if (*p == ',') *p = '.';
    double v = atof(buf);
    int c = (int)(v * 100 + (v >= 0 ? 0.5 : -0.5));
    return (c >= 600 && c <= 3000) ? c : -1;
}
static void on_br_save(lv_event_t * e) {
    (void)e;
    const char * h = lv_textarea_get_text(ta_br_host);
    char host[64];
    snprintf(host, sizeof host, "%s", h ? h : "");
    if (host[0] && !boiler_remote_host_ok(host)) {
        lv_label_set_text(lbl_br_msg, tr("Ongeldig adres.", "Invalid address."));
        return;
    }
    const char * sd = lv_textarea_get_text(ta_br_sender);
    char sender[64];
    snprintf(sender, sizeof sender, "%s", sd ? sd : "");
    struct in_addr sa;
    if (sender[0] && inet_pton(AF_INET, sender, &sa) != 1) {
        lv_label_set_text(lbl_br_msg, tr("Kamer-Toon: vul een IP-adres in (bijv. 192.168.1.20).",
                                         "Room Toon: enter an IP address (e.g. 192.168.1.20)."));
        return;
    }
    int on = br_parse_c(ta_br_on, 3000), off = br_parse_c(ta_br_off, 600);
    if (on < 0 || off < 0 || off >= on) {
        lv_label_set_text(lbl_br_msg, tr("Setpoints tussen 6 en 30°C, aan hoger dan uit.",
                                         "Setpoints between 6 and 30°C, on above off."));
        return;
    }
    snprintf(settings.boiler_remote_host, sizeof settings.boiler_remote_host, "%s", host);
    settings.boiler_remote_on = on;
    settings.boiler_remote_off = off;
    snprintf(settings.boiler_remote_sender, sizeof settings.boiler_remote_sender, "%s", sender);
    settings_save();
    lv_label_set_text(lbl_br_msg, host[0] ? tr("Opgeslagen. De ketel-Toon wordt binnen enkele seconden aangestuurd.",
                                               "Saved. The boiler Toon is driven within seconds.")
                                          : tr("Opgeslagen: uit.", "Saved: off."));
}
static lv_obj_t * br_ta(lv_obj_t * p, const char * label, const char * val, int y, int w) {
    lv_obj_t * l = lv_label_create(p);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, SF(22), 0);
    lv_label_set_text(l, label);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, SX(4), y);
    lv_obj_t * ta = lv_textarea_create(p); ta_make_numeric(ta);
    lv_obj_set_size(ta, w, SY(44));
    lv_obj_align(ta, LV_ALIGN_TOP_LEFT, SX(290), y - 4);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_text(ta, val);
    return ta;
}
void open_boiler_remote_modal(lv_event_t * e) {
    (void)e;
    lv_obj_t * p = modal_open(tr("Ketel via andere Toon", "Boiler via another Toon"), 540);
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);
    int y = 70;
    lv_obj_t * hint = lv_label_create(p);
    lv_obj_set_style_text_color(hint, lv_color_hex(0x88aabb), 0);
    lv_obj_set_style_text_font(hint, SF(16), 0);
    lv_obj_set_width(hint, SX(790));
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    lv_label_set_text(hint, tr("Hangt de ketel aan een andere Toon (bijvoorbeeld in een koude ruimte)? Vul op de kamer-Toon het "
                               "IP van de ketel-Toon in: de kamer-Toon bepaalt dan wanneer er gestookt wordt en zet de ketel-Toon "
                               "op het aan- of uit-setpoint, met zijn programma uit. Draait er FreeToon op de ketel-Toon, dan valt "
                               "die na 15 minuten zonder bericht terug op het uit-setpoint. Op de ketel-Toon het IP van de "
                               "kamer-Toon invullen: nodig als de ketel-Toon ReToon draait. Leeg = uit.",
                               "Is the boiler wired to another Toon (e.g. in a cold room)? On the room Toon, enter the boiler "
                               "Toon's IP: the room Toon then decides when to heat and sets the boiler Toon to the on or off "
                               "setpoint, its programme off. With FreeToon on the boiler Toon, it falls back to the off setpoint "
                               "after 15 minutes without word. On the boiler Toon, enter the room Toon's IP: needed when the "
                               "boiler Toon runs ReToon. Empty = off."));
    lv_obj_align(hint, LV_ALIGN_TOP_LEFT, SX(4), y);
    lv_obj_update_layout(hint);
    y += lv_obj_get_height(hint) + 24;
    char on[16], off[16];
    snprintf(on, sizeof on, "%.1f", settings.boiler_remote_on / 100.0);
    snprintf(off, sizeof off, "%.1f", settings.boiler_remote_off / 100.0);
    ta_br_host = br_ta(p, tr("IP van de ketel-Toon:", "Boiler Toon IP:"), settings.boiler_remote_host, y, SX(300)); y += 62;
    ta_br_on   = br_ta(p, tr("Aan-setpoint (°C):", "On setpoint (°C):"), on, y, SX(140)); y += 62;
    ta_br_off  = br_ta(p, tr("Uit-setpoint (°C):", "Off setpoint (°C):"), off, y, SX(140)); y += 62;
    ta_br_sender = br_ta(p, tr("IP van de kamer-Toon:", "Room Toon IP:"), settings.boiler_remote_sender, y, SX(300)); y += 66;

    lv_obj_t * btn = lv_btn_create(p);
    lv_obj_set_size(btn, (DISP_VER < 600 ? 160 : SX(180)), SY(50));
    lv_obj_align(btn, LV_ALIGN_TOP_LEFT, SX(4), y);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x3a6090), 0);
    lv_obj_add_event_cb(btn, on_br_save, LV_EVENT_CLICKED, NULL);
    lv_obj_t * bl = lv_label_create(btn);
    lv_label_set_text(bl, tr("Opslaan", "Save"));
    lv_obj_set_style_text_color(bl, lv_color_hex(0xffffff), 0);
    lv_obj_center(bl);
    lbl_br_msg = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_br_msg, lv_color_hex(0xfbbf24), 0);
    lv_obj_set_style_text_font(lbl_br_msg, SF(16), 0);
    lv_obj_set_width(lbl_br_msg, SX(560));
    lv_label_set_long_mode(lbl_br_msg, LV_LABEL_LONG_WRAP);
    lv_label_set_text(lbl_br_msg, "");
    lv_obj_align(lbl_br_msg, LV_ALIGN_TOP_LEFT, SX(210), y + 4);
    y += 70;

    lbl_br_status = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_br_status, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl_br_status, SF(18), 0);
    lv_obj_set_width(lbl_br_status, SX(790));
    lv_label_set_long_mode(lbl_br_status, LV_LABEL_LONG_WRAP);
    lv_label_set_text(lbl_br_status, "");
    lv_obj_align(lbl_br_status, LV_ALIGN_TOP_LEFT, SX(4), y);
    br_tick();
    modal_tick_fn = br_tick;
    modal_timer = lv_timer_create(modal_timer_cb, 1000, NULL);
}

/* Client mode: this Toon mirrors a master Toon over its PWA API.
 * "Toepassen" with client mode on first checks the master (address, and its
 * web login with the user / password typed here) in a thread; only when it
 * answers is the setting saved and the UI restarted, else the reason shows. */
static lv_obj_t * lbl_client_status = NULL, * btn_client_apply = NULL;
/* 0 idle, 1 running, 2 done. The thread fills client_check_rc / _msg before it sets 2;
 * the modal's timer (client_check_tick, LVGL thread) shows the result. */
static volatile int client_check_state = 0;
static int  client_check_rc = 0;
static char client_check_msg[200];
static char client_check_host[64], client_check_user[64], client_check_pass[64];

static void client_apply_save(void);

static void * client_check_thread(void * a) {
    (void)a;
    char msg[200];
    int rc = client_link_check_master(client_check_host, client_check_user, client_check_pass,
                                      msg, sizeof msg);
    snprintf(client_check_msg, sizeof client_check_msg, "%s", msg);
    client_check_rc = rc;
    client_check_state = 2;
    return NULL;
}

static void client_check_tick(void) {
    if (client_check_state != 2 || !lbl_client_status) return;
    client_check_state = 0;
    int ok = client_check_rc == CL_CHECK_OK || client_check_rc == CL_CHECK_STOCK;
    lv_obj_set_style_text_color(lbl_client_status, lv_color_hex(ok ? 0x66cc88 : 0xff6655), 0);
    lv_label_set_text(lbl_client_status, client_check_msg);
    lv_obj_scroll_to_view(lbl_client_status, LV_ANIM_ON);
    if (btn_client_apply) lv_obj_clear_state(btn_client_apply, LV_STATE_DISABLED);
    fprintf(stderr, "[settings] client mode check: %s\n", client_check_msg);
    if (ok) client_apply_save();
}

void on_client_apply(lv_event_t * e) {
    (void)e;
    int on = sw_client ? lv_obj_has_state(sw_client, LV_STATE_CHECKED) : settings.client_mode;
    if (!on || !ta_master || !lbl_client_status) { client_apply_save(); return; }
    if (client_check_state == 1) return;                /* already checking */
    const char * h = lv_textarea_get_text(ta_master);
    const char * u = ta_master_user ? lv_textarea_get_text(ta_master_user) : "";
    const char * pw = ta_master_pass ? lv_textarea_get_text(ta_master_pass) : "";
    snprintf(client_check_host, sizeof client_check_host, "%s", h ? h : "");
    snprintf(client_check_user, sizeof client_check_user, "%s", (u && *u) ? u : "admin");
    snprintf(client_check_pass, sizeof client_check_pass, "%s", pw ? pw : "");
    lv_obj_set_style_text_color(lbl_client_status, lv_color_hex(THEME_TEXT_HI), 0);
    lv_label_set_text(lbl_client_status, tr("Master controleren...", "Checking the master..."));
    lv_obj_scroll_to_view(lbl_client_status, LV_ANIM_ON);
    if (btn_client_apply) lv_obj_add_state(btn_client_apply, LV_STATE_DISABLED);
    client_check_state = 1;
    pthread_t t;
    if (pthread_create(&t, NULL, client_check_thread, NULL) == 0) {
        pthread_detach(t);
    } else {                                            /* no thread: save as before */
        client_check_state = 0;
        if (btn_client_apply) lv_obj_clear_state(btn_client_apply, LV_STATE_DISABLED);
        client_apply_save();
    }
}

static void client_apply_save(void) {
    if (sw_client) settings.client_mode = lv_obj_has_state(sw_client, LV_STATE_CHECKED) ? 1 : 0;
    if (ta_master) {
        const char * h = lv_textarea_get_text(ta_master);
        snprintf(settings.master_host, sizeof settings.master_host, "%s", h ? h : "");
    }
    if (ta_master_user) {
        const char * u = lv_textarea_get_text(ta_master_user);
        snprintf(settings.master_web_user, sizeof settings.master_web_user, "%s", (u && *u) ? u : "admin");
    }
    if (ta_master_pass) {
        const char * pw = lv_textarea_get_text(ta_master_pass);
        snprintf(settings.master_web_pass, sizeof settings.master_web_pass, "%s", pw ? pw : "");
    }
    platform_retoon_client_set(settings.client_mode);   /* ReToon: kept over restarts */
    settings_save();
    open_restart_confirm(NULL);   /* takes effect after a UI restart */
}
void open_client_modal(lv_event_t * e) {
    (void)e;
    lv_obj_t * p = modal_open(tr("Clientmodus", "Client mode"), 470);
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);
    int y = 70;

    sw_client = modal_add_enable(tr("Inschakelen", "Enable"), settings.client_mode, NULL, NULL);
    modal_set_subtitle(tr("Spiegel een master-Toon", "Mirror a master Toon"));

    lv_obj_t * lbl = lv_label_create(p);
    lv_obj_set_style_text_color(lbl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl, SF(22), 0);
    lv_label_set_text(lbl, tr("Master-IP:", "Master IP:"));
    lv_obj_align(lbl, LV_ALIGN_TOP_LEFT, SX(4), y);
    ta_master = lv_textarea_create(p); ta_make_numeric(ta_master);
    lv_obj_set_size(ta_master, SX(400), SY(44));
    lv_obj_align(ta_master, LV_ALIGN_TOP_LEFT, SX(200), y - 4);
    lv_textarea_set_one_line(ta_master, true);
    lv_textarea_set_text(ta_master, settings.master_host);
    y += 64;

    /* The master's web login (its Settings > Webtoegang), if it has one. */
    lv_obj_t * lu = lv_label_create(p);
    lv_obj_set_style_text_color(lu, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lu, SF(22), 0);
    lv_label_set_text(lu, tr("Web-gebruiker:", "Web user:"));
    lv_obj_align(lu, LV_ALIGN_TOP_LEFT, SX(4), y);
    ta_master_user = lv_textarea_create(p);
    lv_obj_set_size(ta_master_user, SX(400), SY(44));
    lv_obj_align(ta_master_user, LV_ALIGN_TOP_LEFT, SX(200), y - 4);
    lv_textarea_set_one_line(ta_master_user, true);
    lv_textarea_set_text(ta_master_user, settings.master_web_user);
    y += 60;

    lv_obj_t * lpw = lv_label_create(p);
    lv_obj_set_style_text_color(lpw, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lpw, SF(22), 0);
    lv_label_set_text(lpw, tr("Web-wachtw.:", "Web password:"));
    lv_obj_align(lpw, LV_ALIGN_TOP_LEFT, SX(4), y);
    ta_master_pass = lv_textarea_create(p);
    lv_obj_set_size(ta_master_pass, SX(400), SY(44));
    lv_obj_align(ta_master_pass, LV_ALIGN_TOP_LEFT, SX(200), y - 4);
    lv_textarea_set_one_line(ta_master_pass, true);
    lv_textarea_set_password_mode(ta_master_pass, true);
    lv_textarea_set_text(ta_master_pass, settings.master_web_pass);
    y += 64;

    lv_obj_t * lnote = lv_label_create(p);
    lv_obj_set_style_text_color(lnote, lv_color_hex(0x88aabb), 0);
    lv_obj_set_style_text_font(lnote, SF(16), 0);
    lv_label_set_text(lnote, tr("Gebruiker en wachtwoord van Webtoegang op de master (leeg als die geen login heeft).",
                                "User and password of Web Access on the master (empty if it has no login)."));
    lv_obj_align(lnote, LV_ALIGN_TOP_LEFT, SX(4), y);
    y += 40;

    lv_obj_t * hint = lv_label_create(p);
    lv_obj_set_style_text_color(hint, lv_color_hex(0x88aabb), 0);
    lv_obj_set_style_text_font(hint, SF(18), 0);
    lv_label_set_text(hint,
        tr("Deze Toon wordt een alleen-weergave-slave: hij toont de thermostaat/\n"
           "ketel/lucht/gordijnen van de master en stuurt bediening terug, zonder\n"
           "lokale sensoren of integraties. Voer het IP van de master-Toon in\n"
           "(een Android-tablet kan in plaats daarvan http://<master>:10081 openen).",
           "This Toon becomes a display-only slave: it shows the master's\n"
           "thermostat/boiler/air/curtains and sends control back to it, with\n"
           "no local sensors or integrations. Enter the master Toon's IP\n"
           "(an Android tablet can instead just open http://<master>:10081 )."));
    lv_obj_align(hint, LV_ALIGN_TOP_LEFT, SX(4), y);
    y += 110;

    lv_obj_t * btn = lv_btn_create(p);
    lv_obj_set_size(btn, (DISP_VER < 600 ? 230 : SX(240)), SY(50));
    lv_obj_align(btn, LV_ALIGN_TOP_LEFT, SX(4), y);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x3a6090), 0);
    lv_obj_add_event_cb(btn, on_client_apply, LV_EVENT_CLICKED, NULL);
    /* The switch is only stored by this button: it must stay usable while the switch is off,
     * or client mode could never be switched off. */
    ui_page_gate_exempt(sw_client, btn);
    lv_obj_t * bl = lv_label_create(btn);
    lv_label_set_text(bl, tr("Toepassen & herstarten", "Apply & restart"));
    lv_obj_set_style_text_color(bl, lv_color_hex(0xffffff), 0);
    lv_obj_center(bl);
    btn_client_apply = btn;

    /* the master check's result, under the button */
    lbl_client_status = lv_label_create(p);
    lv_obj_set_style_text_font(lbl_client_status, SF(18), 0);
    lv_obj_set_width(lbl_client_status, SX(780));
    lv_label_set_long_mode(lbl_client_status, LV_LABEL_LONG_WRAP);
    lv_label_set_text(lbl_client_status, "");
    lv_obj_align(lbl_client_status, LV_ALIGN_TOP_LEFT, SX(4), y + SY(60));
    client_check_state = 0;
    modal_tick_fn = client_check_tick;
    modal_timer = lv_timer_create(modal_timer_cb, 300, NULL);
}

