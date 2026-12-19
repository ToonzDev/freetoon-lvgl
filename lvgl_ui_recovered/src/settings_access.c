/*
 * settings_access.c - Settings windows "Webtoegang" (login for the web page on :10081) and
 * "Pincode" (PIN on the Toon itself), and ft_lan_ip() (the Toon's LAN address, shared through
 * settings_internal.h). Moved out of screen_settings.c (#104).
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

/* ===================================================================== */
/* ===================================================================== */
/* Web access modal: PWA login toggle + username + password + Apply       */
/* PIN modal: on-device PIN toggle + 4-6 digit code + Apply               */
/*                                                                        */
/* Both follow the MQTT/Domoticz pattern — toggle commits to settings     */
/* immediately on state change (saved to disk when the modal closes,      */
/* modal_close()); textarea values commit only on the Apply button        */
/* (modal-close-without-apply discards them). Apply also calls            */
/* settings_save() itself, so the change is on disk at once.             */
/* ===================================================================== */
#include "ui_form.h"
#ifdef SIM
#define SA_STATIC          /* the sim test reaches these through settings_access_sim_obj() */
#else
#define SA_STATIC static
#endif
SA_STATIC lv_obj_t * ta_pwa_user = NULL;
SA_STATIC lv_obj_t * ta_pwa_pass = NULL;
SA_STATIC lv_obj_t * sw_pwa_login = NULL;     /* "Inloggen vereist" */
SA_STATIC lv_obj_t * sw_pwa_later = NULL;     /* "Kies wachtwoord bij volgende bezoek" */
SA_STATIC lv_obj_t * btn_pwa_reset = NULL;
SA_STATIC lv_obj_t * btn_pwa_save = NULL;
SA_STATIC lv_obj_t * lbl_pwa_note = NULL;
SA_STATIC lv_obj_t * sw_stock_api = NULL;     /* "Toon-API voor Domoticz e.d." (#138) */
static lv_obj_t * ta_pin_code = NULL;

/* The state of the Inloggen block follows from two switches:
 *   login off             -> user, password choice and password are dimmed; the note says the page is open
 *   login on, "later" on  -> the password field is dimmed (empty password = the browser asks for one at
 *                            the next visit); Wachtwoord resetten is dimmed too: nothing to reset
 *   login on, "later" off -> everything usable */
static int pwa_sw_on(lv_obj_t * sw) { return sw && lv_obj_has_state(sw, LV_STATE_CHECKED); }
static void pwa_refresh(void) {
    int login = pwa_sw_on(sw_pwa_login);
    int later = pwa_sw_on(sw_pwa_later);
    if (ta_pwa_user) ui_form_enable(ta_pwa_user, login);
    if (sw_pwa_later) ui_form_enable(lv_obj_get_parent(sw_pwa_later), login);
    if (ta_pwa_pass) ui_form_enable(ta_pwa_pass, login && !later);
    if (btn_pwa_reset) ui_form_enable(btn_pwa_reset, login && !later);
    if (lbl_pwa_note) {
        const char * t = "";
        if (!login) t = tr("Inloggen staat uit: iedereen op je netwerk kan de webpagina openen, zonder wachtwoord.",
                           "Login is off: anyone on your network can open the web page, without a password.");
        else if (later) t = tr("Je kiest het wachtwoord bij je volgende bezoek aan de webpagina.",
                               "You choose the password at your next visit to the web page.");
        lv_label_set_text(lbl_pwa_note, t);
    }
}
static void on_pwa_enabled_change(lv_event_t * e) {
    settings.pwa_login_enabled =
        lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    pwa_refresh();
}
static void on_pwa_later_change(lv_event_t * e) {
    (void)e;
    if (pwa_sw_on(sw_pwa_later) && ta_pwa_pass) lv_textarea_set_text(ta_pwa_pass, "");   /* no password: the field is empty */
    pwa_refresh();
}
static void on_stock_api_change(lv_event_t * e) {
    settings.stock_api = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
}
static void on_pwa_apply_click(lv_event_t * e) {
    (void)e;
    const char * u = lv_textarea_get_text(ta_pwa_user);
    /* "Choose at the next visit" = an empty password; otherwise what is in the field. */
    const char * p = pwa_sw_on(sw_pwa_later) ? "" : lv_textarea_get_text(ta_pwa_pass);
    /* Empty user -> fall back to "admin" rather than locking the user out
     * (a blank username field would otherwise make login impossible). */
    snprintf(settings.pwa_login_user, sizeof settings.pwa_login_user,
             "%s", (u && *u) ? u : "admin");
    /* An empty password flips the PWA into the /set-password forced-onboarding state. */
    int changed = strcmp(settings.pwa_login_pass, p ? p : "") != 0;
    snprintf(settings.pwa_login_pass, sizeof settings.pwa_login_pass,
             "%s", p ? p : "");
    settings_save();
    if (changed) pwa_sessions_clear();   /* browsers sign in with the new one */
}
/* "I forgot the web password": clear pwa_login_pass and persist, so the next browser visit hits
 * /set-password and the user can mint a new one. The switch "choose the password at the next visit"
 * goes on, the field is emptied and this button is dimmed (there is nothing left to reset). Username
 * is left alone (you reset the password you forgot, not the username).
 *
 * In WASM build the user is sitting in a logged-in browser session: the cleared password only matters
 * at the auth gate on the next visit. Kick the session by navigating to /logout so the user
 * immediately sees the set-password form: visible confirmation that the reset took effect. */
static void on_pwa_reset_click(lv_event_t * e) {
    (void)e;
    settings.pwa_login_pass[0] = 0;
    if (ta_pwa_pass) lv_textarea_set_text(ta_pwa_pass, "");
    if (sw_pwa_later) lv_obj_add_state(sw_pwa_later, LV_STATE_CHECKED);
    pwa_refresh();
    settings_save();
    pwa_sessions_clear();
#ifdef WASM_BUILD
    /* Defer the navigation a tick so the POST in settings_save() has time
     * to actually flush over the wire before the page reloads and tears
     * down the fetch. 250 ms is well above the round-trip on a LAN. */
    extern void wasm_redirect_after(const char * url, int ms);
    wasm_redirect_after("/logout", 250);
#endif
}
/* Primary LAN IPv4 of this Toon — so the Web Access modal can spell out the
 * real browser URL instead of letting users guess.
 *
 * Deliberately avoids getifaddrs()/freeifaddrs()/inet_ntop(): those are
 * versioned GLIBC_2.4 symbols (getifaddrs is even a WEAK one) that the Toon 1's
 * ancient firmware glibc does NOT export — referencing them aborts the whole
 * binary at load time with a "version GLIBC_2.4 not defined" relocation error
 * (this regressed Toon 1 in v0.9.47, see commit baf9837). Instead use the
 * UDP-connect + getsockname() trick: connecting a datagram socket sends no
 * packets but makes the kernel pick the default-route source address (the
 * wlan0/eth0 IP we want), which we read back and format with inet_ntoa()
 * (GLIBC_2.0 — present everywhere). */
void ft_lan_ip(char * out, size_t n) {
    out[0] = 0;
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return;
    struct sockaddr_in dst;
    memset(&dst, 0, sizeof dst);
    dst.sin_family = AF_INET;
    dst.sin_port   = htons(53);
    /* Any off-link address works; no traffic is generated by a UDP connect.
     * 8.8.8.8 just forces selection of the default-route interface. */
    dst.sin_addr.s_addr = inet_addr("8.8.8.8");
    struct sockaddr_in src;
    socklen_t slen = sizeof src;
    if (connect(s, (struct sockaddr *)&dst, sizeof dst) == 0 &&
        getsockname(s, (struct sockaddr *)&src, &slen) == 0 &&
        src.sin_addr.s_addr != 0) {
        snprintf(out, n, "%s", inet_ntoa(src.sin_addr));
    }
    close(s);
}

void open_web_modal(lv_event_t * e) {
    (void)e;
    g_modal_wide = 1;                    /* the form uses the whole width (STYLEGUIDE section 9) */
    lv_obj_t * p = modal_open(tr("Webtoegang", "Web Access"), 540);
    const int W = modal_form_w();
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);

    /* The web UI is on :10081, NOT :10080 (that is the stock Toon API and shows a blank page): spell out
     * this Toon's address, as text and as a QR code. */
    char ip[40]; ft_lan_ip(ip, sizeof ip);
    char url[72];
    if (ip[0]) snprintf(url, sizeof url, "http://%s:10081", ip);
    else       snprintf(url, sizeof url, "http://<toon-ip>:10081");

    ui_form_t f = ui_form_begin(p, 4, 70, W);
    /* the one option of the screen, half width, above both blocks so their tops line up */
    sw_pwa_login = ui_form_toggle(&f, 1, tr("Inloggen vereist", "Login required"), settings.pwa_login_enabled,
                                  on_pwa_enabled_change, NULL, W / 2 - 6);
    ui_form_cols(&f, 2);
    ui_form_t gl = ui_form_group_begin(&f, 1, tr("OPENEN IN EEN BROWSER", "OPEN IN A BROWSER"));
    ui_form_url_qr(&gl, 1, UI_FORM_LABEL_H,       /* the QR code starts level with the first field next to it */
                   tr("Scan de code met de camera van je telefoon of tablet.", "Scan the code with the camera of your phone or tablet."),
                   tr("Of typ het adres in een browser:", "Or type the address in a browser:"), url);
    ui_form_group_end(&gl);
    ui_form_t gr = ui_form_group_begin(&f, 1, tr("INLOGGEN", "LOGIN"));
    ta_pwa_user = ui_form_field(&gr, 1, tr("Gebruikersnaam", "Username"), 0);
    lv_textarea_set_text(ta_pwa_user, settings.pwa_login_user);
    ui_form_space(&gr, 8);                         /* a little air between the field and the switch under it */
    sw_pwa_later = ui_form_toggle(&gr, 1, tr("Kies wachtwoord bij volgende bezoek", "Choose a password at the next visit"),
                                  settings.pwa_login_pass[0] == 0, on_pwa_later_change, NULL, 0);
    ta_pwa_pass = ui_form_field(&gr, 1, tr("Wachtwoord", "Password"), 0);
    lv_textarea_set_password_mode(ta_pwa_pass, true);
    lv_textarea_set_text(ta_pwa_pass, settings.pwa_login_pass);
    lbl_pwa_note = ui_form_note(&gr, tr("Inloggen staat uit: iedereen op je netwerk kan de webpagina openen, zonder wachtwoord.",
                                        "Login is off: anyone on your network can open the web page, without a password."));
    ui_form_group_end(&gr);
    ui_form_cols(&f, 1);
    ui_form_btn_t bt[2] = {
        { tr("Wachtwoord resetten", "Reset password"), 240, on_pwa_reset_click, NULL, UI_BAD_BG },
        { tr("Opslaan", "Save"), 200, on_pwa_apply_click, NULL, 0 },
    };
    lv_obj_t * out[2];
    ui_form_buttons(&f, bt, 2, out);
    btn_pwa_reset = out[0];
    btn_pwa_save = out[1];
    /* The original software's HTTP calls on :10081 (#138): a separate thing from the web page login, so its own
     * block under the buttons; the window scrolls on a Toon 1 to reach it. */
    ui_form_t ga = ui_form_group_begin(&f, 1, tr("TOON-API VOOR DOMOTICZ E.D.", "TOON API FOR DOMOTICZ ETC."));
    sw_stock_api = ui_form_toggle(&ga, 1, tr("Toon-API aan", "Toon API on"), settings.stock_api, on_stock_api_change, NULL,
                                  W / 2 - 20);       /* a single option: half width */
    ui_form_note(&ga, tr("Beantwoordt de oproepen van de originele software (thermostaat, meters, grafieken) "
                         "op poort 10081, zonder login, alleen vanaf het eigen netwerk. Zet in de "
                         "Domoticz Toon-plugin poort 10081. Nodig op ReToon; op de originele software "
                         "werkt poort 80 ook.",
                         "Answers the original software's calls (thermostat, meters, graphs) on port "
                         "10081, without login, from the local network only. Set port 10081 in the "
                         "Domoticz Toon plugin. Needed on ReToon; on the original software port 80 "
                         "works as well."));
    ui_form_group_end(&ga);
    ui_form_end(&f);
    pwa_refresh();
}

#ifdef SIM
/* The sim test (sim.c, `formstest`) reaches the controls of the Web access window. */
lv_obj_t * settings_access_sim_obj(int which) {
    switch (which) {
    case 0: return sw_pwa_login;  case 1: return sw_pwa_later;  case 2: return ta_pwa_user;
    case 3: return ta_pwa_pass;   case 4: return btn_pwa_reset; case 5: return btn_pwa_save;
    case 6: return lbl_pwa_note;  case 7: return ta_pin_code;   case 8: return sw_stock_api;
    }
    return NULL;
}
void settings_access_sim_click(int which) {     /* a tap on the switch / button, as on the screen */
    lv_obj_t * o = settings_access_sim_obj(which);
    if (!o || (lv_obj_has_state(o, LV_STATE_DISABLED) || ui_form_is_off(o))) return;
    if (which == 0 || which == 1 || which == 8) {
        if (lv_obj_has_state(o, LV_STATE_CHECKED)) lv_obj_clear_state(o, LV_STATE_CHECKED);
        else lv_obj_add_state(o, LV_STATE_CHECKED);
        lv_event_send(o, LV_EVENT_VALUE_CHANGED, NULL);
    } else lv_event_send(o, LV_EVENT_CLICKED, NULL);
}
#endif

static void on_pin_enabled_change(lv_event_t * e) {
    settings.pin_enabled =
        lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
}
static void on_pin_apply_click(lv_event_t * e) {
    (void)e;
    const char * v = lv_textarea_get_text(ta_pin_code);
    /* Empty code = effectively off (matches pin_is_armed()'s check) — no
     * point treating that as an error. Otherwise enforce digits-only +
     * 4-6 chars to keep the modal numpad consistent. */
    if (v && *v) {
        size_t L = strlen(v);
        int bad = 0;
        for (size_t i = 0; i < L; i++) if (v[i] < '0' || v[i] > '9') { bad = 1; break; }
        if (bad || L < 4 || L > 6) {
            /* Just ignore — UI shouldn't allow this anyway via ta_make_numeric */
            return;
        }
    }
    snprintf(settings.pin_code, sizeof settings.pin_code, "%s", v ? v : "");
    settings_save();
}
void open_pin_settings_modal(lv_event_t * e) {
    (void)e;
    g_modal_wide = 1;                    /* the form uses the whole width (STYLEGUIDE section 9) */
    lv_obj_t * p = modal_open(tr("Pincode", "PIN code"), 480);
    const int W = modal_form_w();
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);

    modal_add_enable(tr("Pincode vereist voor wijzigingen", "PIN required for changes"), settings.pin_enabled, on_pin_enabled_change, NULL);

    ui_form_t f = ui_form_begin(p, 4, 70, W);
    ui_form_cols(&f, 2);
    ui_form_t gc = ui_form_group_begin(&f, 1, tr("CODE", "CODE"));
    ta_pin_code = ui_form_field(&gc, 1, tr("Pincode (4-6 cijfers)", "PIN (4-6 digits)"), 0);
    ta_make_numeric(ta_pin_code);
    lv_textarea_set_password_mode(ta_pin_code, true);
    lv_textarea_set_max_length(ta_pin_code, sizeof settings.pin_code - 1);
    lv_textarea_set_text(ta_pin_code, settings.pin_code);
    ui_form_note(&gc, tr("Leeg = alles blijft open, ook als de schakelaar aan staat.",
                         "Empty = everything stays open, even when the switch is on."));
    ui_form_group_end(&gc);
    ui_form_t gb = ui_form_group_begin(&f, 1, tr("BESCHERMT", "PROTECTS"));
    ui_form_note(&gb, tr("\xE2\x80\xA2 Instellingen openen", "\xE2\x80\xA2 Opening Settings"));
    ui_form_note(&gb, tr("\xE2\x80\xA2 Voorkeuren Comfort / Thuis / Slapen / Weg", "\xE2\x80\xA2 Presets Comfort / Home / Sleep / Away"));
    ui_form_note(&gb, tr("\xE2\x80\xA2 + en - van de streefwaarde", "\xE2\x80\xA2 + and - of the setpoint"));
    ui_form_note(&gb, tr("\xE2\x80\xA2 Schakelen programma / handmatig", "\xE2\x80\xA2 Switching schedule / manual"));
    ui_form_group_end(&gb);
    ui_form_cols(&f, 1);
    ui_form_t gf = ui_form_group_begin(&f, 1, tr("PINCODE VERGETEN?", "FORGOT THE PIN?"));
    ui_form_note(&gf, tr("Na 3 foute pogingen sluit het pincodevenster alleen; de Toon wordt niet geblokkeerd. "
                         "Er is geen reset op de Toon zelf. Log in op de Toon, zet in /mnt/data/toonui.cfg de regel pin_enabled=0 "
                         "(of haal de regel pin_code= weg) en herstart de Toon.",
                         "After 3 wrong tries the PIN window just closes; the Toon is not locked. "
                         "There is no reset on the Toon itself. Log in on the Toon, set pin_enabled=0 in /mnt/data/toonui.cfg "
                         "(or remove the pin_code= line) and restart the Toon."));
    ui_form_group_end(&gf);
    ui_form_btn_t bt[1] = { { tr("Opslaan", "Save"), 200, on_pin_apply_click, NULL, 0 } };
    ui_form_buttons(&f, bt, 1, NULL);
    ui_form_end(&f);
}
