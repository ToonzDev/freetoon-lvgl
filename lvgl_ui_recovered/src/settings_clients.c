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
#include "ui_form.h"
#include "hostparse.h"

static lv_obj_t * ta_master   = NULL;
static lv_obj_t * ta_master_port = NULL;   /* the port of the other Toon; stored together with the IP as ip:port */
static lv_obj_t * ta_master_user = NULL;
static lv_obj_t * ta_master_pass = NULL;
static lv_obj_t * sw_client   = NULL;

/* Boiler on another Toon (boiler_remote.h): this Toon decides when to heat,
 * the Toon wired to the boiler is set to the "on" / "off" setpoint.
 * The Inschakelen switch, the role and the fields are only stored by Opslaan (like Client mode); the X asks
 * first when something differs from what is stored. */
static lv_obj_t * ta_br_host, * ta_br_on, * ta_br_off, * ta_br_sender, * lbl_br_status, * lbl_br_msg;
static lv_obj_t * br_modes, * br_card_ctl, * br_card_sp, * br_card_ket, * br_ip_val, * sw_br;
static lv_obj_t * br_btn_save, * br_ask;
static char br_me[48];                        /* this Toon's own IP, shown in the Status block */
static char br_start[4][64];                  /* the fields as opened: host, on, off, sender */
static int br_start_role, br_start_on;
static void br_tick(void) {
    if (!lbl_br_status) return;
    boiler_remote_status_t st;
    boiler_remote_status(&st);
    char b[420];
    int o = 0, bad = 0;
    if (st.configured) {
        o += snprintf(b + o, sizeof b - o, "%s %s. ", tr("Eigen warmtevraag:", "Own heat demand:"),
                      st.demand < 0 ? "?" : st.demand ? tr("ja", "yes") : tr("nee", "no"));
        if (st.last_sent) {
            o += snprintf(b + o, sizeof b - o, "%s %.1f°C (%lds %s)%s. ", tr("Ketel-Toon gezet op", "Boiler Toon set to"),
                          st.sent_setpoint / 100.0, (long)(time(NULL) - st.last_sent), tr("geleden", "ago"),
                          st.reachable ? "" : tr(" - niet bereikbaar", " - not reachable"));
            if (!st.reachable) bad = 1;
        }
        if (st.reachable && st.remote_temp > -90)
            o += snprintf(b + o, sizeof b - o, "%s %.1f°C, %s %s. ", tr("Ketel-Toon: kamer", "Boiler Toon: room"),
                          st.remote_temp, tr("brander", "burner"),
                          st.remote_burner == 1 || st.remote_burner == 3 ? tr("aan", "on") : tr("uit", "off"));
        if (st.reachable)
            o += snprintf(b + o, sizeof b - o, "%s ", st.remote_freetoon
                          ? tr("Vangnet actief.", "Safety net on.")
                          : tr("Geen vangnet (geen FreeToon op de ketel-Toon).", "No safety net (no FreeToon on the boiler Toon)."));
        if (st.error[0]) { o += snprintf(b + o, sizeof b - o, "%s ", st.error); bad = 1; }
    }
    if (st.hb_last) {
        o += snprintf(b + o, sizeof b - o, "%s %s (%lds %s)%s",
                      tr("Deze Toon wordt aangestuurd door", "This Toon is driven by"), st.hb_from,
                      (long)(time(NULL) - st.hb_last), tr("geleden", "ago"),
                      st.hb_tripped ? tr(" - stil: veilig setpoint gezet", " - silent: safe setpoint set") : "");
        if (st.hb_tripped) bad = 1;
    }
    if (!o) {
        if (!boiler_remote_enabled())
            snprintf(b, sizeof b, "%s", tr("Uit. Zet Inschakelen aan en tik op Opslaan.", "Off. Turn Enable on and tap Save."));
        else
            snprintf(b, sizeof b, "%s", boiler_remote_role() == 1 ? tr("Nog geen opdracht ontvangen.", "No order received yet.")
                                                                   : tr("Wacht op de eerste meting.", "Waiting for the first reading."));
    }
    lv_obj_set_style_text_color(lbl_br_status, lv_color_hex(bad ? UI_AMBER : THEME_TEXT_HI), 0);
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
static void br_msg(const char * t, int bad) {
    if (!lbl_br_msg) return;
    lv_obj_set_style_text_color(lbl_br_msg, lv_color_hex(bad ? UI_BAD : UI_AMBER), 0);
    lv_label_set_text(lbl_br_msg, t);
}
static void br_snapshot(void) {
    snprintf(br_start[0], sizeof br_start[0], "%s", lv_textarea_get_text(ta_br_host));
    snprintf(br_start[1], sizeof br_start[1], "%s", lv_textarea_get_text(ta_br_on));
    snprintf(br_start[2], sizeof br_start[2], "%s", lv_textarea_get_text(ta_br_off));
    snprintf(br_start[3], sizeof br_start[3], "%s", lv_textarea_get_text(ta_br_sender));
    br_start_role = ui_form_modes_get(br_modes);
    br_start_on = lv_obj_has_state(sw_br, LV_STATE_CHECKED) ? 1 : 0;
}
static void on_br_save(lv_event_t * e) {
    (void)e;
    int ket = ui_form_modes_get(br_modes) == 1;
    int en = lv_obj_has_state(sw_br, LV_STATE_CHECKED) ? 1 : 0;
    if (!en) {                           /* off: the IPs and setpoints stay stored for next time */
        settings.boiler_remote_enabled = 0;
        settings.boiler_remote_role = ket;
        settings_save();
        br_snapshot();
        br_msg(tr("Opgeslagen: uit.", "Saved: off."), 0);
        br_tick();
        return;
    }
    char host[64] = "", sender[64] = "";
    int on = settings.boiler_remote_on, off = settings.boiler_remote_off;
    if (!ket) {
        const char * h = lv_textarea_get_text(ta_br_host);
        snprintf(host, sizeof host, "%s", h ? h : "");
        if (!host[0]) { br_msg(tr("Vul het IP-adres van de ketel-Toon in.", "Enter the IP address of the boiler Toon."), 1); return; }
        if (!boiler_remote_host_ok(host)) { br_msg(tr("Ongeldig adres.", "Invalid address."), 1); return; }
        on = br_parse_c(ta_br_on, 3000); off = br_parse_c(ta_br_off, 600);
        if (on < 0 || off < 0 || off >= on) {
            br_msg(tr("Setpoints tussen 6 en 30°C, aan hoger dan uit.", "Setpoints between 6 and 30°C, on above off."), 1);
            return;
        }
    } else {
        const char * sd = lv_textarea_get_text(ta_br_sender);
        snprintf(sender, sizeof sender, "%s", sd ? sd : "");
        struct in_addr sa;
        if (!sender[0] && platform_is_retoon()) {
            br_msg(tr("Vul het IP-adres van de kamer-Toon in (nodig op ReToon).", "Enter the IP address of the room Toon (needed on ReToon)."), 1);
            return;
        }
        if (sender[0] && inet_pton(AF_INET, sender, &sa) != 1) {
            br_msg(tr("Kamer-Toon: vul een IP-adres in (bijv. 192.168.1.20).", "Room Toon: enter an IP address (e.g. 192.168.1.20)."), 1);
            return;
        }
    }
    /* Only the side of this Toon's role is kept; the other IP is cleared so the role stays unambiguous. */
    snprintf(settings.boiler_remote_host, sizeof settings.boiler_remote_host, "%s", host);
    settings.boiler_remote_on = on;
    settings.boiler_remote_off = off;
    snprintf(settings.boiler_remote_sender, sizeof settings.boiler_remote_sender, "%s", sender);
    settings.boiler_remote_enabled = 1;
    settings.boiler_remote_role = ket;
    settings_save();
    br_snapshot();
    br_msg(ket ? tr("Opgeslagen.", "Saved.")
               : tr("Opgeslagen. De ketel-Toon wordt binnen enkele seconden aangestuurd.", "Saved. The boiler Toon is driven within seconds."), 0);
    br_tick();
}
static void br_show_role(void) {
    int ket = ui_form_modes_get(br_modes) == 1;
    if (ket) { lv_obj_add_flag(br_card_ctl, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(br_card_sp, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(br_card_ket, LV_OBJ_FLAG_HIDDEN); }
    else     { lv_obj_clear_flag(br_card_ctl, LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(br_card_sp, LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(br_card_ket, LV_OBJ_FLAG_HIDDEN); }
    if (br_ip_val) {
        char t[160];
        snprintf(t, sizeof t, ket ? tr("IP van deze Toon: %s (vul dit in op de kamer-Toon)", "IP of this Toon: %s (enter it on the room Toon)")
                                  : tr("IP van deze Toon: %s (vul dit in op de ketel-Toon)", "IP of this Toon: %s (enter it on the boiler Toon)"),
                 br_me[0] ? br_me : "?");
        lv_label_set_text(br_ip_val, t);
    }
}
static void on_br_role(lv_event_t * e) { (void)e; br_show_role(); br_msg("", 0); }

/* The X: ask when the switch, the role or a field differs from what is stored. A second X closes. */
static void on_br_leave(lv_event_t * e) { (void)e; modal_close(NULL); }
static void br_ask_gone(lv_event_t * e) { (void)e; br_ask = NULL; }
static int br_ask_close(void) {
    if (br_ask) return 0;
    int changed = br_start_on != (lv_obj_has_state(sw_br, LV_STATE_CHECKED) ? 1 : 0) ||
                  br_start_role != ui_form_modes_get(br_modes) ||
                  strcmp(br_start[0], lv_textarea_get_text(ta_br_host)) || strcmp(br_start[1], lv_textarea_get_text(ta_br_on)) ||
                  strcmp(br_start[2], lv_textarea_get_text(ta_br_off)) || strcmp(br_start[3], lv_textarea_get_text(ta_br_sender));
    if (!changed) return 0;
    br_ask = ui_form_dialog(cur_modal, tr("Stoppen zonder opslaan?", "Stop without saving?"),
                            tr("Je wijzigingen zijn nog niet opgeslagen. Ze gaan verloren.",
                               "Your changes have not been saved yet. They are lost."),
                            tr("Verder aanpassen", "Keep editing"), tr("Sluiten zonder opslaan", "Close without saving"),
                            UI_BAD_BG, on_br_leave, NULL);
    lv_obj_add_event_cb(br_ask, br_ask_gone, LV_EVENT_DELETE, NULL);
    return 1;
}

void open_boiler_remote_modal(lv_event_t * e) {
    (void)e;
    g_modal_wide = 1;                    /* the form uses the whole width (STYLEGUIDE section 9) */
    lv_obj_t * p = modal_open(tr("Ketel via andere Toon", "Boiler via another Toon"), 540);
    const int W = modal_form_w();
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);
    br_ask = NULL;
    sw_br = modal_add_enable(tr("Inschakelen", "Enable"), boiler_remote_enabled(), NULL, NULL);
    modal_set_subtitle(tr("Twee Toons werken samen: de kamer-Toon bepaalt wanneer er gestookt wordt",
                          "Two Toons work together: the room Toon decides when to heat"));
    modal_set_close_ask(br_ask_close);
    char on[16], off[16];
    br_ip_val = NULL;
    snprintf(on, sizeof on, "%.1f", settings.boiler_remote_on / 100.0);
    snprintf(off, sizeof off, "%.1f", settings.boiler_remote_off / 100.0);
    ft_lan_ip(br_me, sizeof br_me);
    int role = boiler_remote_role();
    int retoon = platform_is_retoon();

    ui_form_t f = ui_form_begin(p, 4, 70, W);
    static const char * names[2];
    names[0] = tr("Kamer-Toon", "Room Toon"); names[1] = tr("Ketel-Toon", "Boiler Toon");
    br_modes = ui_form_modes(&f, tr("Deze Toon is de", "This Toon is the"), names, 2, role, on_br_role, NULL);

    /* both sides start at the same y; the one that does not apply is hidden */
    ui_form_newline(&f);
    ui_form_t room = f;
    ui_form_cols(&room, 2);
    ui_form_t g1 = ui_form_group_begin(&room, 1, tr("KETEL-TOON AANSTUREN", "DRIVE THE BOILER TOON"));
    ta_br_host = ui_form_field(&g1, 1, tr("IP van de ketel-Toon", "Boiler Toon IP"), 0);
    ta_make_numeric(ta_br_host);
    lv_textarea_set_text(ta_br_host, settings.boiler_remote_host);
    ui_form_note(&g1, tr("Bij stoken zet deze Toon de ketel-Toon op het aan-setpoint, anders op het uit-setpoint.",
                         "When heating, this Toon sets the boiler Toon to the on setpoint, otherwise to the off setpoint."));
    ui_form_group_end(&g1);
    br_card_ctl = g1.card;
    ui_form_t g2 = ui_form_group_begin(&room, 1, tr("SETPOINTS VOOR DE KETEL-TOON", "SETPOINTS FOR THE BOILER TOON"));
    ta_br_on = ui_form_field(&g2, 1, tr("Aan-setpoint (°C)", "On setpoint (°C)"), 0);
    ta_make_numeric(ta_br_on);
    lv_textarea_set_text(ta_br_on, on);
    ta_br_off = ui_form_field(&g2, 1, tr("Uit-setpoint (°C)", "Off setpoint (°C)"), 0);
    ta_make_numeric(ta_br_off);
    lv_textarea_set_text(ta_br_off, off);
    ui_form_group_end(&g2);
    br_card_sp = g2.card;
    int y_room = ui_form_end(&room);

    ui_form_t ket = f;
    ui_form_t g3 = ui_form_group_begin(&ket, 1, tr("KAMER-TOON DIE MIJ AANSTUURT", "ROOM TOON THAT DRIVES ME"));
    ta_br_sender = ui_form_field(&g3, 1, retoon ? tr("IP van de kamer-Toon (verplicht)", "Room Toon IP (required)")
                                                : tr("IP van de kamer-Toon (niet verplicht)", "Room Toon IP (optional)"), 0);
    ta_make_numeric(ta_br_sender);
    lv_textarea_set_text(ta_br_sender, settings.boiler_remote_sender);
    ui_form_note(&g3, retoon ? tr("Op ReToon neemt deze Toon alleen opdrachten van dit IP aan.",
                                  "On ReToon this Toon only accepts orders from this IP.")
                             : tr("Leeg: opdrachten van elk IP. Met een IP: alleen van dat IP.",
                                  "Empty: orders from any IP. With an IP: only from that IP."));
    ui_form_group_end(&g3);
    br_card_ket = g3.card;
    int y_ket = ui_form_end(&ket);

    /* the status: one block over the full width, two lines of room */
    ui_form_t fs = ui_form_begin(p, 4, y_room > y_ket ? y_room : y_ket, W);
    ui_form_t gs = ui_form_group_begin(&fs, 1, tr("STATUS", "STATUS"));
    br_ip_val = ui_form_note(&gs, "x");                   /* this Toon's own IP: what to enter on the other Toon */
    lbl_br_status = ui_form_note(&gs, "\n");
    lv_obj_set_style_text_color(lbl_br_status, lv_color_hex(THEME_TEXT_HI), 0);
    ui_form_group_end(&gs);
    int y = ui_form_end(&fs);
    br_show_role();

    ui_form_t row = ui_form_begin(p, 4, y, W);
    ui_form_btn_t bt[1] = { { tr("Opslaan", "Save"), 200, on_br_save, NULL, 0 } };
    lv_obj_t * out[1];
    lbl_br_msg = ui_form_buttons_msg(&row, bt, 1, out);    /* the message beside Opslaan: the window fits without scrolling */
    br_btn_save = out[0];
    ui_form_end(&row);
    /* The switch is only stored by this button: it must stay usable while the switch is off,
     * or the switch could never be saved off. */
    ui_page_gate_exempt(sw_br, br_btn_save);
    br_snapshot();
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

/* The address of the other Toon as it is stored: the IP field and the port field joined ("ip" or "ip:port"). */
static void client_master_text(char * out, size_t n) {
    hp_join(ta_master ? lv_textarea_get_text(ta_master) : "",
            ta_master_port ? lv_textarea_get_text(ta_master_port) : "", out, n);
}

void on_client_apply(lv_event_t * e) {
    (void)e;
    int on = sw_client ? lv_obj_has_state(sw_client, LV_STATE_CHECKED) : settings.client_mode;
    if (!on || !ta_master || !lbl_client_status) { client_apply_save(); return; }
    if (client_check_state == 1) return;                /* already checking */
    char hbuf[sizeof client_check_host];
    client_master_text(hbuf, sizeof hbuf);
    const char * h = hbuf;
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
        char hbuf[sizeof settings.master_host];
        client_master_text(hbuf, sizeof hbuf);
        snprintf(settings.master_host, sizeof settings.master_host, "%s", hbuf);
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
    g_modal_wide = 1;                    /* the form uses the whole width (STYLEGUIDE section 9) */
    lv_obj_t * p = modal_open(tr("Clientmodus", "Client mode"), 470);
    const int W = modal_form_w();
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);

    sw_client = modal_add_enable(tr("Inschakelen", "Enable"), settings.client_mode, NULL, NULL);
    modal_set_subtitle(tr("Spiegel een andere Toon", "Mirror another Toon"));

    /* STYLEGUIDE section 9: blocks, IP and port as two fields, the restart button orange at the right. The
     * content starts a little lower than usual so the subtitle under the title has room. */
    ui_form_t f = ui_form_begin(p, 4, 88, W);
    ui_form_note(&f, tr("Deze Toon laat het scherm van een andere Toon zien en bedient die. Hij gebruikt zelf geen sensoren of koppelingen.",
                        "This Toon shows the screen of another Toon and controls it. It uses no sensors or integrations of its own."));
    ui_form_cols(&f, 2);
    ui_form_t g1 = ui_form_group_begin(&f, 1, tr("ANDERE TOON", "OTHER TOON"));
    ui_form_ipport(&g1, 1, tr("IP-adres", "IP address"), tr("Poort", "Port"), &ta_master, &ta_master_port);
    ta_make_numeric(ta_master);
    ta_make_numeric(ta_master_port);
    {
        char hp[64], pt[16];
        hp_split(settings.master_host, hp, sizeof hp, pt, sizeof pt);
        lv_textarea_set_text(ta_master, hp);
        lv_textarea_set_text(ta_master_port, pt);
        lv_textarea_set_placeholder_text(ta_master_port, "10081");
    }
    ui_form_note(&g1, tr("Op de andere Toon hoef je niets in te stellen: het werkt meteen met een freetoon of een gewone Toon.",
                         "Nothing needs to be set on the other Toon: it works at once with a freetoon or a standard Toon."));
    ui_form_group_end(&g1);
    ui_form_t g2 = ui_form_group_begin(&f, 1, tr("INLOGGEN OP DE ANDERE TOON", "LOGIN ON THE OTHER TOON"));
    ta_master_user = ui_form_field(&g2, 1, tr("Gebruiker", "User"), 0);
    lv_textarea_set_text(ta_master_user, settings.master_web_user);
    ta_master_pass = ui_form_field(&g2, 1, tr("Wachtwoord", "Password"), 0);
    lv_textarea_set_password_mode(ta_master_pass, true);
    lv_textarea_set_text(ta_master_pass, settings.master_web_pass);
    ui_form_note(&g2, tr("Alleen als de andere Toon een login heeft (Webtoegang). Anders leeg laten.",
                         "Only when the other Toon has a login (Web access). Otherwise leave empty."));
    ui_form_group_end(&g2);
    ui_form_cols(&f, 1);
    ui_form_url(&f, 1, tr("Geen tweede Toon? Bedien de Toon dan via een browser, bv. op een Android-tablet, telefoon of pc:",
                          "No second Toon? Then control the Toon from a browser, e.g. on an Android tablet, phone or PC:"),
                tr("http://<ip-van-de-andere-toon>:10081", "http://<ip-of-the-other-toon>:10081"));
    ui_form_newline(&f);
    int yrow = f.y;
    ui_form_btn_t bt[1] = { { tr("Toepassen & herstarten", "Apply & restart"), 280, on_client_apply, NULL, UI_FORM_BTN_RESTART } };
    lv_obj_t * out[1];
    ui_form_buttons(&f, bt, 1, out);
    btn_client_apply = out[0];
    /* The switch is only stored by this button: it must stay usable while the switch is off,
     * or client mode could never be switched off. */
    ui_page_gate_exempt(sw_client, btn_client_apply);
    ui_form_end(&f);

    /* the result of the check of the other Toon: at the left of the button, in the free part of its row */
    lbl_client_status = lv_label_create(p);
    lv_obj_set_style_text_font(lbl_client_status, SF(16), 0);
    lv_obj_set_width(lbl_client_status, SX(W - 310));
    lv_label_set_long_mode(lbl_client_status, LV_LABEL_LONG_WRAP);
    lv_label_set_text(lbl_client_status, "");
    lv_obj_align(lbl_client_status, LV_ALIGN_TOP_LEFT, SX(4), SY(yrow + 4));
    client_check_state = 0;
    modal_tick_fn = client_check_tick;
    modal_timer = lv_timer_create(modal_timer_cb, 300, NULL);
}

#ifdef SIM
/* sim test hooks: the fields and the stored string of the Client mode window */
lv_obj_t * settings_clients_sim_obj(int which) {
    switch (which) { case 0: return ta_master; case 1: return ta_master_port; case 2: return ta_master_user;
                     case 3: return ta_master_pass; case 4: return btn_client_apply; case 5: return sw_client; }
    return NULL;
}
/* sim test hooks: the Ketel via andere Toon window */
lv_obj_t * settings_boiler_sim_obj(int which) {
    switch (which) { case 0: return ta_br_host; case 1: return ta_br_on; case 2: return ta_br_off; case 3: return ta_br_sender;
                     case 4: return br_modes; case 5: return sw_br; case 6: return br_btn_save; case 7: return lbl_br_msg;
                     case 8: return lbl_br_status; case 9: return br_ask; }
    return NULL;
}
void settings_boiler_sim_save(void) { on_br_save(NULL); }
int settings_boiler_sim_ask_close(void) { return br_ask_close(); }
#endif
