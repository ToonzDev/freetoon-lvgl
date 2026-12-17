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
static lv_obj_t * ta_pwa_user = NULL;
static lv_obj_t * ta_pwa_pass = NULL;
static lv_obj_t * ta_pin_code = NULL;

static void on_pwa_enabled_change(lv_event_t * e) {
    settings.pwa_login_enabled =
        lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
}
static void on_stock_api_change(lv_event_t * e) {
    settings.stock_api = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
}
static void on_pwa_apply_click(lv_event_t * e) {
    (void)e;
    const char * u = lv_textarea_get_text(ta_pwa_user);
    const char * p = lv_textarea_get_text(ta_pwa_pass);
    /* Empty user → fall back to "admin" rather than locking the user out
     * (a blank username field would otherwise make login impossible). */
    snprintf(settings.pwa_login_user, sizeof settings.pwa_login_user,
             "%s", (u && *u) ? u : "admin");
    /* Password may legitimately be empty — that flips the PWA into the
     * /set-password forced-onboarding state, which is the right behaviour
     * after the user clears the field. */
    int changed = strcmp(settings.pwa_login_pass, p ? p : "") != 0;
    snprintf(settings.pwa_login_pass, sizeof settings.pwa_login_pass,
             "%s", p ? p : "");
    settings_save();
    if (changed) pwa_sessions_clear();   /* browsers sign in with the new one */
}
/* One-tap "I forgot the web password" recovery — clear pwa_login_pass and
 * persist, so the next browser visit hits /set-password and the user can
 * mint a new one. Also clears the textarea so they don't see stale dots
 * from the password-mode field. Username is left alone (you reset the
 * password you forgot, not the username).
 *
 * In WASM build the user is sitting in a logged-in browser session — the
 * cleared password only matters at the auth gate on the next visit, so
 * nothing visibly changes without further action. Kick the session by
 * navigating to /logout so the user immediately sees the set-password
 * form: visible confirmation that the reset took effect. */
static void on_pwa_reset_click(lv_event_t * e) {
    (void)e;
    settings.pwa_login_pass[0] = 0;
    if (ta_pwa_pass) lv_textarea_set_text(ta_pwa_pass, "");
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
    lv_obj_t * p = modal_open(tr("Webtoegang", "Web Access"), 540);
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);
    int y = 70;

    /* Headline: the web UI is on :10081 — NOT :10080 (that's the stock Toon API
     * and shows a blank page). Spell out this Toon's address so nobody guesses. */
    char _ip[40]; ft_lan_ip(_ip, sizeof _ip);
    char _url[72];
    if (_ip[0]) snprintf(_url, sizeof _url, "http://%s:10081", _ip);
    else        snprintf(_url, sizeof _url, "http://<toon-ip>:10081");
    lv_obj_t * lcap = lv_label_create(p);
    lv_obj_set_style_text_color(lcap, lv_color_hex(0x99aabb), 0);
    lv_obj_set_style_text_font(lcap, SF(14), 0);
    lv_label_set_text(lcap, tr("Openen in een browser op (telefoon/tablet/pc):",
                               "Open in a browser at (phone/tablet/PC):"));
    lv_obj_align(lcap, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_obj_t * lurl = lv_label_create(p);
    lv_obj_set_style_text_color(lurl, lv_color_hex(0x66ccff), 0);
    lv_obj_set_style_text_font(lurl, SF(22), 0);
    lv_label_set_text(lurl, _url);
    lv_obj_align(lurl, LV_ALIGN_TOP_LEFT, SX(4), SY(y + 26));
    y += 90;

    lv_obj_t * r_en = panel_row(p, y, tr("Login vereist (browser)", "Login required (browser)"), NULL);
    row_switch(r_en, settings.pwa_login_enabled, on_pwa_enabled_change);
    y += 82;

    lv_obj_t * lu = lv_label_create(p);
    lv_obj_set_style_text_color(lu, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lu, SF(22), 0);
    lv_label_set_text(lu, tr("Gebruikersnaam:", "Username:"));
    lv_obj_align(lu, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    ta_pwa_user = lv_textarea_create(p);
    lv_obj_set_size(ta_pwa_user, SX(420), SY(44));
    lv_obj_align(ta_pwa_user, LV_ALIGN_TOP_LEFT, SX(260), SY(y - 4));
    lv_textarea_set_one_line(ta_pwa_user, true);
    lv_textarea_set_text(ta_pwa_user, settings.pwa_login_user);
    y += 60;

    lv_obj_t * lp = lv_label_create(p);
    lv_obj_set_style_text_color(lp, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lp, SF(22), 0);
    lv_label_set_text(lp, tr("Wachtwoord:", "Password:"));
    lv_obj_align(lp, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    ta_pwa_pass = lv_textarea_create(p);
    lv_obj_set_size(ta_pwa_pass, SX(420), SY(44));
    lv_obj_align(ta_pwa_pass, LV_ALIGN_TOP_LEFT, SX(260), SY(y - 4));
    lv_textarea_set_one_line(ta_pwa_pass, true);
    lv_textarea_set_password_mode(ta_pwa_pass, true);
    lv_textarea_set_text(ta_pwa_pass, settings.pwa_login_pass);
    y += 64;

    lv_obj_t * b_apply = lv_btn_create(p);
    lv_obj_set_size(b_apply, SX(220), SY(50));
    lv_obj_align(b_apply, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_obj_set_style_bg_color(b_apply, lv_color_hex(0xc06030), 0);
    lv_obj_add_event_cb(b_apply, on_pwa_apply_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * la = lv_label_create(b_apply);
    lv_label_set_text(la, tr("Opslaan", "Save")); lv_obj_center(la);

    /* "Forgot password" / reset button — alongside Save. Clearing
     * the field + Save does the same thing, but a dedicated button is
     * faster to find when the password is genuinely lost. */
    lv_obj_t * b_reset = lv_btn_create(p);
    lv_obj_set_size(b_reset, SX(200), SY(50));
    lv_obj_align(b_reset, LV_ALIGN_TOP_LEFT, SX(244), SY(y));
    lv_obj_set_style_bg_color(b_reset, lv_color_hex(0x444444), 0);
    lv_obj_add_event_cb(b_reset, on_pwa_reset_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * lr = lv_label_create(b_reset);
    lv_label_set_text(lr, tr("Wachtwoord resetten", "Reset password")); lv_obj_center(lr);

    /* Note label — explains the empty-password fallback so users aren't
     * surprised when clearing the field doesn't fully disable login. */
    lv_obj_t * note = lv_label_create(p);
    lv_obj_set_style_text_color(note, lv_color_hex(0x99aabb), 0);
    lv_obj_set_style_text_font(note, SF(14), 0);
    lv_label_set_text(note,
        tr("Leeg wachtwoord = volgende browserbezoek vraagt er een in te stellen.\n"
           "Wachtwoord resetten = hetzelfde, in 1 tik (als je het vergeten bent).\n"
           "Zet de schakelaar uit om login volledig uit te schakelen.",
           "Empty password = next browser visit prompts to set one.\n"
           "Reset password = same, in one tap (when you forgot it).\n"
           "Turn the toggle off to disable login entirely."));
    lv_obj_align(note, LV_ALIGN_TOP_LEFT, SX(4), SY(y + 60));
    y += 140;

    /* #138: the original software's HTTP calls on :10081, for Domoticz e.d. */
    lv_obj_t * r_api = panel_row(p, y, tr("Toon-API voor Domoticz e.d.", "Toon API for Domoticz etc."), NULL);
    row_switch(r_api, settings.stock_api, on_stock_api_change);
    y += 82;
    lv_obj_t * napi = lv_label_create(p);
    lv_obj_set_style_text_color(napi, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(napi, SF(14), 0);
    lv_obj_set_width(napi, SX(700));
    lv_label_set_long_mode(napi, LV_LABEL_LONG_WRAP);
    lv_label_set_text(napi,
        tr("Beantwoordt de oproepen van de originele software (thermostaat, meters, grafieken) "
           "op poort 10081, zonder login, alleen vanaf het eigen netwerk. Zet in de "
           "Domoticz Toon-plugin poort 10081. Nodig op ReToon; op de originele software "
           "werkt poort 80 ook.",
           "Answers the original software's calls (thermostat, meters, graphs) on port "
           "10081, without login, from the local network only. Set port 10081 in the "
           "Domoticz Toon plugin. Needed on ReToon; on the original software port 80 "
           "works as well."));
    lv_obj_align(napi, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    y += 90;
}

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
    lv_obj_t * p = modal_open(tr("Pincode", "PIN code"), 480);
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);
    int y = 70;

    modal_add_enable(tr("Pincode vereist voor wijzigingen", "PIN required for changes"), settings.pin_enabled, on_pin_enabled_change, NULL);

    lv_obj_t * lp = lv_label_create(p);
    lv_obj_set_style_text_color(lp, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lp, SF(22), 0);
    lv_label_set_text(lp, tr("Pincode (4-6 cijfers):", "PIN (4-6 digits):"));
    lv_obj_align(lp, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    ta_pin_code = lv_textarea_create(p); ta_make_numeric(ta_pin_code);
    lv_obj_set_size(ta_pin_code, SX(260), SY(44));
    lv_obj_align(ta_pin_code, LV_ALIGN_TOP_LEFT, SX(260), SY(y - 4));
    lv_textarea_set_one_line(ta_pin_code, true);
    lv_textarea_set_password_mode(ta_pin_code, true);
    lv_textarea_set_max_length(ta_pin_code, sizeof settings.pin_code - 1);
    lv_textarea_set_text(ta_pin_code, settings.pin_code);
    y += 64;

    lv_obj_t * b_apply = lv_btn_create(p);
    lv_obj_set_size(b_apply, SX(220), SY(50));
    lv_obj_align(b_apply, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_obj_set_style_bg_color(b_apply, lv_color_hex(0xc06030), 0);
    lv_obj_add_event_cb(b_apply, on_pin_apply_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * la = lv_label_create(b_apply);
    lv_label_set_text(la, tr("Opslaan", "Save")); lv_obj_center(la);

    lv_obj_t * note = lv_label_create(p);
    lv_obj_set_style_text_color(note, lv_color_hex(0x99aabb), 0);
    lv_obj_set_style_text_font(note, SF(14), 0);
    lv_label_set_text(note,
        tr("Indien aan, beschermt de pincode: Instellingen openen,\n"
           "thermostaatvoorkeuren (Comfort/Thuis/Slapen/Weg),\n"
           "+/- streefwaarde-aanpassingen en schema/handmatig-schakelaar.\n"
           "Lege pincode = beveiliging blijft open, ook al staat hij aan.",
           "When enabled, the PIN gates: opening Settings,\n"
           "thermostat presets (Comfort/Home/Sleep/Away),\n"
           "+/- setpoint nudges, and schedule/manual toggle.\n"
           "Empty PIN = gate stays open even if toggle is on."));
    lv_obj_align(note, LV_ALIGN_TOP_LEFT, SX(4), SY(y + 60));
}
