/*
 * settings_ketel.c - Settings window "Ketel": everything about how the Toon works with the boiler, in three tabs.
 *
 *   Verbinding  how the Toon is connected to the boiler (Toon-keteladapter or an OTGW box, the former "OT Bridge"),
 *               with the checks and Toepassen. This file.
 *   Regeling    OpenTherm or Aan/Uit and the maximum water temperature. settings_heating.c
 *   Comfort     pre-heating and the correction of the measured temperature. settings_heating.c
 *
 * Replaces the window "Verwarming" and the tab "Keteladapter" of "Aansluitingen" (the meter adapters are in Stroom en gas, settings_meters.c).
 * The shared window helpers are in settings_internal.h.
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
#include "ma_admin.h"
#include "ketellog.h"
#include "otgw_api.h"      /* the OTGW check */

/* What the OTGW check found: all good, no answer, name or password wrong, the serial port is off. */
enum { CR_OK, CR_NONE, CR_LOGIN, CR_PORT };

/* Text fields of the Keteladapter tab. */
static lv_obj_t * ta_otgw_host;
static lv_obj_t * ta_otgw_user;
static lv_obj_t * ta_otgw_pass;

/* An HTTP request to the OTGW via popen+curl. Returns the HTTP status, 0 when there was no answer. Host, user and
 * password are spliced into a shell command: the host is validated, the rest quoted. */
static int otgw_http_call(const char * host_in, const char * user, const char * pass,
                          const char * method, const char * path, const char * body) {
    char host[80], cmd[1400], auth[320] = "";
    snprintf(host, sizeof(host), "%s", host_in);
    if (!host[0]) return 0;    /* no OTGW host configured */
    if (!sh_is_hostport(host)) return 0;
    if (strchr(path, '\'') || strchr(method, '\'')) return 0;
    if (user[0]) {
        char up[200], qup[300];
        snprintf(up, sizeof(up), "%s:%s", user, pass);
        if (!sh_quote(qup, sizeof qup, up)) return 0;
        snprintf(auth, sizeof(auth), "-u %s ", qup);
    }
    if (body && body[0]) {
        char qbody[700];
        if (!sh_quote(qbody, sizeof qbody, body)) return 0;
        snprintf(cmd, sizeof(cmd),
            "/usr/bin/curl -s -o /dev/null -w '%%{http_code}' --max-time 5 --connect-timeout 3 %s"
            "-X %s -H 'Content-Type: application/json' "
            "--data %s 'http://%s%s' 2>/dev/null",
            auth, method, qbody, host, path);
    } else {
        snprintf(cmd, sizeof(cmd),
            "/usr/bin/curl -s -o /dev/null -w '%%{http_code}' --max-time 5 --connect-timeout 3 %s"
            "-X %s %s'http://%s%s' 2>/dev/null",
            auth, method, strcmp(method, "POST") ? "" : "--data '' ", host, path);
    }
    FILE * f = popen(cmd, "r");
    if (!f) return 0;
    char out[16];
    size_t n = fread(out, 1, sizeof out - 1, f);
    out[n] = 0;
    pclose(f);
    return atoi(out);          /* curl writes "000" when nobody answered */
}

/* The check itself: the request for the newest firmware first, an older one when that says 404 / 410. Then the serial
 * port: without it quby_bridge cannot send the heat demand and the boiler stays off. */
static int otgw_check(const char * host, const char * user, const char * pass) {
    const char * method, * path, * body;
    int r = OTGW_PROBE_FAIL;
    for (int i = 0; otgw_probe_request(i, &method, &path, &body); i++) {
        r = otgw_probe_result(otgw_http_call(host, user, pass, method, path, body));
        if (r != OTGW_PROBE_NEXT) break;
    }
    if (r == OTGW_PROBE_LOGIN) return CR_LOGIN;
    if (r != OTGW_PROBE_OK) return CR_NONE;
    return otgw_serial_open(host) ? CR_OK : CR_PORT;
}

/* ============================ Ketel, tab Verbinding ============================ *
 *
 *   Toon-keteladapter  happ_thermstat speaks to the keteladapter on /dev/ttymxc0, no bridge (ot_bridge_mode "off",
 *                      the stock set-up)
 *   OTGW-kastje        quby_bridge answers for the keteladapter and sends OpenTherm to an OpenTherm Gateway over HTTP
 *                      ("wireless", experimental)
 * The check runs by itself: on opening, after a mode tap, and 1.5 s after the last key in the OTGW fields. Toepassen (orange: it
 * restarts the thermostat) is only on when something changed, and for the OTGW-kastje only when that box answers.
 *
 * Apply runs /mnt/data/ot_mode_switch.sh off|wireless (rewrites /etc/inittab, restarts quby_bridge and happ_thermstat).
 * The checks run on detached threads; the window's timer shows the results. */

/* ---- the checks (worker threads) ---- */

/* OTGW: a harmless read command (PR=A, the firmware version; otgw_probe_request) and the serial port. The thread
 * gets its own copy of the address and login as typed, so a check can run before Toepassen. */
static char  c_q_host[80], c_q_user[64], c_q_pass[64];
static volatile int g_otgw_pending, g_otgw_rc;
static volatile int g_otgw_busy;

static void * otgw_thread(void * arg) {
    (void)arg;
    int rc;
#ifdef SIM
    /* no OTGW in the simulator: SIM_OTGW=ok answers, "login" and "port" fail in that way, "http" asks the address in
     * the field for real (scripts/fake_otgw.py), anything else gets no answer */
    const char * so = getenv("SIM_OTGW");
    rc = !so ? CR_NONE : !strcmp(so, "ok") ? CR_OK : !strcmp(so, "login") ? CR_LOGIN : !strcmp(so, "port") ? CR_PORT : CR_NONE;
    if (so && !strcmp(so, "http")) rc = otgw_check(c_q_host, c_q_user, c_q_pass);
#else
    rc = otgw_check(c_q_host, c_q_user, c_q_pass);
#endif
    g_otgw_rc = rc;
    g_otgw_pending = 1;
    g_otgw_busy = 0;
    return NULL;
}

/* Toon-keteladapter: ask happ_thermstat what the boiler side reports. Values that only fill while the
 * keteladapter talks OpenTherm: burnerInfo (-1 = no slave status ever), otCommError (a fault), and the
 * room temperature as a sanity check of the answer itself. */
static volatile int g_ket_pending, g_ket_busy;
static volatile int g_ket_http, g_ket_burner, g_ket_err;
static volatile int g_ket_room_x100;

static void * ket_thread(void * arg) {
    (void)arg;
    int http = 0, burner = -99, err = -99, room = -9900;
#ifdef SIM
    http = 1; burner = 0; err = toon_state.ot_comm_error; room = (int)(toon_state.indoor_temp * 100);
#else
    char buf[2048];
    FILE * f = popen("/usr/bin/curl -s --max-time 4 --connect-timeout 2 "
                     "'http://localhost:10080/happ_thermstat?action=getThermostatInfo' 2>&1", "r");
    if (f) {
        size_t n = fread(buf, 1, sizeof(buf) - 1, f);
        buf[n] = 0;
        int rc = pclose(f);
        if (rc == 0 && n > 0) {
            const char * p;
            http = 1;
            if ((p = strstr(buf, "\"currentTemp\":\""))) room = atoi(p + 15);
            if ((p = strstr(buf, "\"burnerInfo\":\""))) burner = atoi(p + 14);
            if ((p = strstr(buf, "\"otCommError\":\""))) err = atoi(p + 15);
        }
    }
#endif
    g_ket_http = http; g_ket_burner = burner; g_ket_err = err; g_ket_room_x100 = room;
    g_ket_pending = 1;
    g_ket_busy = 0;
    return NULL;
}

/* ---- the window's state ---- */

enum { CK_NONE, CK_BUSY, CK_OK, CK_BAD };
static lv_obj_t * c_choice, * c_note;
static lv_obj_t * c_toon_card, * c_toon_checks, * c_ketlog_btn;
static lv_obj_t * c_otgw_card, * c_login_card, * c_otgw_checks;
static lv_obj_t * c_check_btn, * c_apply_btn, * c_msg;
static int  c_sel, c_run;            /* chosen and running: 0 Toon-keteladapter, 1 OTGW-kastje */
static int  c_old_proxy;             /* inittab still has the removed proxy row */
static char c_saved_host[80], c_saved_user[64], c_saved_pass[64];
static int  c_otgw, c_ket;           /* CK_* */
static int  c_debounce;              /* ticks (500 ms) until the OTGW check after a key */
static int  c_after_apply;           /* ticks until the check after Toepassen */
static int  c_applied;               /* the message says "Toegepast" until the next change */

static const char * ta_text(lv_obj_t * ta) {
    const char * t = ta ? lv_textarea_get_text(ta) : NULL;
    return t ? t : "";
}

static int c_changed(void) {
    if (c_old_proxy && c_sel == 0) return 1;            /* Toepassen turns the old bridge off */
    if (c_sel != c_run) return 1;
    return c_sel == 1 && (strcmp(ta_text(ta_otgw_host), c_saved_host) || strcmp(ta_text(ta_otgw_user), c_saved_user) ||
                          strcmp(ta_text(ta_otgw_pass), c_saved_pass));
}

static void start_otgw_check(void) {
    if (g_otgw_busy) return;
    snprintf(c_q_host, sizeof c_q_host, "%s", ta_text(ta_otgw_host));
    snprintf(c_q_user, sizeof c_q_user, "%s", ta_text(ta_otgw_user));
    snprintf(c_q_pass, sizeof c_q_pass, "%s", ta_text(ta_otgw_pass));
    if (!c_q_host[0]) { c_otgw = CK_NONE; return; }
    c_otgw = CK_BUSY;
    g_otgw_busy = 1;
    pthread_t t;
    if (pthread_create(&t, NULL, otgw_thread, NULL) == 0) pthread_detach(t);
    else { g_otgw_busy = 0; g_otgw_rc = CR_NONE; c_otgw = CK_BAD; }
}

static void start_ket_check(void) {
    if (g_ket_busy) return;
    c_ket = CK_BUSY;
    g_ket_busy = 1;
    if (!platform_is_retoon()) boxtalk_request_boiler_refresh();
    pthread_t t;
    if (pthread_create(&t, NULL, ket_thread, NULL) == 0) pthread_detach(t);
    else { g_ket_busy = 0; c_ket = CK_BAD; }
}

/* The lines of the Toon-keteladapter block from the last answer of happ_thermstat (on ReToon: the link
 * state ReToon reports), the boiler log in line 3. */
static void paint_toon_checks(void) {
    lv_obj_t * k = c_toon_checks;
    if (!k) return;
    if (platform_is_retoon()) {
        int ok = toon_state.ot_comm_error == 0;
        ui_form_check_set(k, 0, ok ? UI_CHECK_OK : UI_CHECK_BAD,
                          ok ? tr("Toon-keteladapter antwoordt", "Toon boiler adapter answers")
                             : tr("Storing in de verbinding met de ketel", "Fault in the link to the boiler"));
        ui_form_check_set(k, 1, UI_CHECK_HIDE, NULL);
        ui_form_check_set(k, 2, UI_CHECK_HIDE, NULL);
    } else if (c_ket == CK_BUSY || c_ket == CK_NONE) {
        ui_form_check_set(k, 0, UI_CHECK_WAIT, tr("Controleren...", "Checking..."));
        ui_form_check_set(k, 1, UI_CHECK_HIDE, NULL);
        ui_form_check_set(k, 2, UI_CHECK_HIDE, NULL);
    } else if (!g_ket_http) {
        ui_form_check_set(k, 0, UI_CHECK_BAD, tr("Geen antwoord van de thermostaat-software", "No answer from the thermostat software"));
        ui_form_check_set(k, 1, UI_CHECK_HIDE, NULL);
        ui_form_check_set(k, 2, UI_CHECK_HIDE, NULL);
    } else {
        int seen = g_ket_burner != -1 && g_ket_burner != -99;
        ui_form_check_set(k, 0, seen ? UI_CHECK_OK : UI_CHECK_BAD,
                          seen ? tr("Toon-keteladapter antwoordt", "Toon boiler adapter answers")
                               : tr("Geen antwoord van de Toon-keteladapter", "No answer from the Toon boiler adapter"));
        ui_form_check_set(k, 1, seen ? UI_CHECK_OK : UI_CHECK_WARN,
                          seen ? tr("Ketel meldt zijn status", "The boiler reports its state")
                               : tr("Ketel meldt nog geen status", "The boiler reports no state yet"));
        int err = g_ket_err > 0;
        ui_form_check_set(k, 2, err ? UI_CHECK_BAD : UI_CHECK_OK,
                          err ? tr("Storing in de verbinding met de ketel", "Fault in the link to the boiler")
                              : tr("Geen storing", "No fault"));
    }
    /* the boiler log (#64): only where the tap is installed */
    ketellog_status_t kl;
    ketellog_get_status(&kl);
    if (c_ketlog_btn) {
        if (kl.available) lv_obj_clear_flag(c_ketlog_btn, LV_OBJ_FLAG_HIDDEN);
        else              lv_obj_add_flag(c_ketlog_btn, LV_OBJ_FLAG_HIDDEN);
        if (lv_obj_get_child_cnt(c_ketlog_btn) > 0)
            ui_label_set_text(lv_obj_get_child(c_ketlog_btn, 0),
                              kl.active || kl.starting ? tr("Ketel-log stop", "Stop boiler log") : tr("Ketel-log", "Boiler log"));
    }
    char b[160];
    if (kl.available && kl.starting)
        ui_form_check_set(k, 3, UI_CHECK_WAIT, tr("Ketel-log starten (max. 1 minuut)...", "Starting boiler log (up to 1 minute)..."));
    else if (kl.available && kl.active) {
        snprintf(b, sizeof b, tr("Ketel-log loopt nog %ld min (%ld kB)", "Boiler log running, %ld min left (%ld kB)"),
                 kl.minutes_left, kl.log_bytes / 1024);
        ui_form_check_set(k, 3, UI_CHECK_OK, b);
    } else if (kl.available && kl.log_bytes > 0) {
        snprintf(b, sizeof b, tr("Ketel-log klaar: http://<ip-van-de-toon>/freetoon-ketellog.txt",
                                 "Boiler log ready: http://<toon-ip>/freetoon-ketellog.txt"));
        ui_form_check_set(k, 3, UI_CHECK_OK, b);
    } else ui_form_check_set(k, 3, UI_CHECK_HIDE, NULL);
}

static void paint_otgw_checks(void) {
    lv_obj_t * k = c_otgw_checks;
    if (!k) return;
    if (!ta_text(ta_otgw_host)[0])  ui_form_check_set(k, 0, UI_CHECK_WARN, tr("Vul het adres van het kastje in", "Enter the address of the box"));
    else if (c_otgw == CK_BUSY)     ui_form_check_set(k, 0, UI_CHECK_WAIT, tr("Controleren...", "Checking..."));
    else if (c_otgw == CK_OK || (c_otgw == CK_BAD && g_otgw_rc == CR_PORT))
                                    ui_form_check_set(k, 0, UI_CHECK_OK,   tr("OTGW-kastje antwoordt", "The OTGW box answers"));
    else if (c_otgw == CK_BAD && g_otgw_rc == CR_LOGIN)
                                    ui_form_check_set(k, 0, UI_CHECK_BAD,  tr("Gebruiker of wachtwoord klopt niet", "Wrong user or password"));
    else if (c_otgw == CK_BAD)      ui_form_check_set(k, 0, UI_CHECK_BAD,  tr("Geen antwoord van het kastje", "No answer from the box"));
    else                            ui_form_check_set(k, 0, UI_CHECK_WARN, tr("Nog niet gecontroleerd", "Not checked yet"));
    if (!ta_text(ta_otgw_host)[0] || (c_otgw != CK_OK && !(c_otgw == CK_BAD && g_otgw_rc == CR_PORT)))
                                    ui_form_check_set(k, 1, UI_CHECK_HIDE, NULL);
    else if (c_otgw == CK_OK)       ui_form_check_set(k, 1, UI_CHECK_OK,   tr("Neemt opdrachten voor de ketel aan", "Takes commands for the boiler"));
    else                            ui_form_check_set(k, 1, UI_CHECK_BAD,  tr("Poort 25238 staat uit", "Port 25238 is off"));
}

/* Blocks, button text, Toepassen and the message from the state. */
static void paint_ketel(void) {
    int otgw = c_sel == 1;
    if (c_toon_card)  { if (otgw) lv_obj_add_flag(c_toon_card, LV_OBJ_FLAG_HIDDEN);  else lv_obj_clear_flag(c_toon_card, LV_OBJ_FLAG_HIDDEN); }
    if (c_otgw_card)  { if (otgw) lv_obj_clear_flag(c_otgw_card, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(c_otgw_card, LV_OBJ_FLAG_HIDDEN); }
    if (c_login_card) { if (otgw) lv_obj_clear_flag(c_login_card, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(c_login_card, LV_OBJ_FLAG_HIDDEN); }
    if (c_note)
        ui_label_set_text(c_note, platform_is_retoon()
            ? tr("Op ReToon regelt ReToon de ketel, via de Toon-keteladapter: het kastje bij de ketel.",
                 "On ReToon, ReToon drives the boiler through the Toon boiler adapter: the box at the boiler.")
            : otgw
            ? tr("Via een OTGW-kastje (OpenTherm Gateway) in plaats van de Toon-keteladapter. Experimenteel: "
                 "de ketel aansturen werkt misschien nog niet goed.",
                 "Through an OTGW box (OpenTherm Gateway) instead of the Toon boiler adapter. Experimental: "
                 "driving the boiler may not work well yet.")
            : tr("Via de Toon-keteladapter: het kastje bij de ketel. Zo werkt een gewone Toon. Hier hoef je niets in te stellen.",
                 "Through the Toon boiler adapter: the box at the boiler. That is how a normal Toon works. "
                 "There is nothing to set here."));
    if (c_check_btn && lv_obj_get_child_cnt(c_check_btn) > 0)
        ui_label_set_text(lv_obj_get_child(c_check_btn, 0),
                          otgw ? tr("Controleer OTGW-verbinding", "Check OTGW connection")
                               : tr("Controleer ketelverbinding", "Check boiler connection"));
    paint_toon_checks();
    paint_otgw_checks();

    int changed = c_changed();
    int can = changed && (!otgw || c_otgw == CK_OK) && !platform_is_retoon();
    if (c_apply_btn) ui_form_enable(c_apply_btn, can);
    if (!c_msg) return;
    const char * m = "";
    uint32_t col = THEME_TEXT_DIM;
    if (changed) c_applied = 0;
    if (c_applied)
        m = tr("Toegepast. De thermostaat start opnieuw; daarna wordt opnieuw gecontroleerd.",
               "Applied. The thermostat restarts; then it is checked again.");
    else if (can && c_old_proxy && c_sel == 0)
        m = tr("De oude Proxy-bridge draait nog. Toepassen zet hem uit; de thermostaat start kort opnieuw op.",
               "The old Proxy bridge still runs. Apply turns it off; the thermostat restarts briefly.");
    else if (can)
        m = tr("De thermostaat start kort opnieuw op.", "The thermostat restarts briefly.");
    else if (otgw && c_otgw == CK_BAD && (changed || g_otgw_rc == CR_PORT || g_otgw_rc == CR_LOGIN)) {   /* these two also when it already runs */
        m = g_otgw_rc == CR_PORT
            ? tr("Zet poort 25238 aan in de instellingen van het kastje. Anders gaat de ketel niet branden.",
                 "Turn on port 25238 in the settings of the box. Otherwise the boiler does not heat.")
            : g_otgw_rc == CR_LOGIN
            ? tr("Vul de gebruiker (admin) en het wachtwoord van het kastje in.", "Fill in the user (admin) and password of the box.")
            : tr("Klopt het adres? Staat het kastje aan? Toepassen kan pas als het kastje antwoordt.",
                 "Is the address right? Is the box on? Apply works once the box answers.");
        col = UI_AMBER;
    } else if (changed && otgw && !platform_is_retoon())
        m = tr("Toepassen kan pas als het OTGW-kastje antwoordt.", "Apply works once the OTGW box answers.");
    lv_obj_set_style_text_color(c_msg, lv_color_hex(col), 0);
    ui_label_set_text(c_msg, m);
}

static void on_c_mode(lv_event_t * e) {
    (void)e;
    c_sel = ui_form_modes_get(c_choice) == 1 ? 1 : 0;
    if (c_sel == 1 && c_otgw == CK_NONE) start_otgw_check();
    if (c_sel == 0 && c_ket == CK_NONE) start_ket_check();
    paint_ketel();
}

static void on_c_field(lv_event_t * e) {
    (void)e;
    if (c_otgw != CK_BUSY) c_otgw = CK_NONE;    /* the old answer was for another address */
    c_debounce = 3;                              /* 1.5 s after the last key */
    paint_ketel();
}

static void on_c_check(lv_event_t * e) {
    (void)e;
    if (c_sel == 1) start_otgw_check(); else start_ket_check();
    paint_ketel();
}

static void on_c_ketlog(lv_event_t * e) {
    (void)e;
    ketellog_status_t kl;
    ketellog_get_status(&kl);
    if (kl.active || kl.starting) ketellog_stop();
    else                          ketellog_start(60);
    paint_toon_checks();
}

static void on_c_apply(lv_event_t * e) {
    (void)e;
    if (platform_is_retoon()) return;      /* the boiler port belongs to ReToon's toon-boilerd */
    if (c_sel == 1 && (c_otgw != CK_OK || !ta_text(ta_otgw_host)[0])) { paint_ketel(); return; }
    snprintf(settings.otgw_host, sizeof(settings.otgw_host), "%s", ta_text(ta_otgw_host));
    snprintf(settings.otgw_user, sizeof(settings.otgw_user), "%s", ta_text(ta_otgw_user));
    snprintf(settings.otgw_pass, sizeof(settings.otgw_pass), "%s", ta_text(ta_otgw_pass));
    const char * mode = c_sel == 1 ? "wireless" : "off";   /* only the two modes the script knows */
    snprintf(settings.ot_bridge_mode, sizeof(settings.ot_bridge_mode), "%s", mode);
    settings_save();
    if (!settings.client_mode) otgw_start();   /* boiler telemetry without a restart */
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "/mnt/data/ot_mode_switch.sh %s >> /var/volatile/tmp/ot_mode_switch.log 2>&1 &", mode);
#ifndef SIM
    if (system(cmd) != 0) fprintf(stderr, "[otbridge] could not start: %s\n", cmd);
#else
    fprintf(stderr, "[otbridge] sim, not run: %s\n", cmd);
#endif
    c_run = c_sel;
    c_old_proxy = 0;
    snprintf(c_saved_host, sizeof c_saved_host, "%s", settings.otgw_host);
    snprintf(c_saved_user, sizeof c_saved_user, "%s", settings.otgw_user);
    snprintf(c_saved_pass, sizeof c_saved_pass, "%s", settings.otgw_pass);
    c_applied = 1;
    c_after_apply = 30;                    /* check again in 15 s, when happ_thermstat is back */
    paint_ketel();
}

/* ---- the Keteladapter tab ---- */

static void build_ketel_tab(lv_obj_t * page, int W) {
    ui_form_t f = ui_form_begin(page, 0, 0, W);
    static const char * names[2];
    names[0] = tr("Toon-keteladapter", "Toon boiler adapter");
    names[1] = tr("OTGW-kastje (experimenteel)", "OTGW box (experimental)");
    c_choice = NULL;
    if (!platform_is_retoon())
        c_choice = ui_form_choice(&f, 1, tr("Hoe is de Toon met de ketel verbonden?", "How is the Toon connected to the boiler?"),
                                  names, 2, c_sel, on_c_mode, NULL);
    /* the longest of the texts first, so the row keeps room for each */
    c_note = ui_form_note(&f, tr("Via een OTGW-kastje (OpenTherm Gateway) in plaats van de Toon-keteladapter. Experimenteel: "
                                 "de ketel aansturen werkt misschien nog niet goed.",
                                 "Through an OTGW box (OpenTherm Gateway) instead of the Toon boiler adapter. Experimental: "
                                 "driving the boiler may not work well yet."));
    int y0 = ui_form_end(&f);

    /* Toon-keteladapter: what the check found, the boiler log button in the heading */
    ui_form_t a = ui_form_begin(page, 0, y0, W);
    ui_form_t g = ui_form_group_begin_btn(&a, 1, tr("TOON-KETELADAPTER", "TOON BOILER ADAPTER"), tr("Ketel-log", "Boiler log"),
                                          on_c_ketlog, NULL, &c_ketlog_btn);
    c_toon_checks = ui_form_checks(&g, 1, 4);
    ui_form_group_end(&g);
    c_toon_card = g.card;
    int ya = ui_form_end(&a);

    /* OTGW-kastje: address + its check at the left, the login at the right (only shown for this mode) */
    ui_form_t b = ui_form_begin(page, 0, y0, W);
    ui_form_cols(&b, 2);
    ui_form_t gh = ui_form_group_begin(&b, 1, tr("OTGW-VERBINDING", "OTGW CONNECTION"));
    ta_otgw_host = ui_form_field(&gh, 1, tr("OTGW-host", "OTGW host"), 0);
    ta_make_numeric(ta_otgw_host);
    lv_textarea_set_text(ta_otgw_host, settings.otgw_host);
    c_otgw_checks = ui_form_checks(&gh, 1, 2);
    ui_form_group_end(&gh);
    c_otgw_card = gh.card;
    ui_form_t gl = ui_form_group_begin(&b, 1, tr("INLOGGEN (OPTIONEEL)", "LOGIN (OPTIONAL)"));
    ta_otgw_user = ui_form_field(&gl, 1, tr("Gebruiker", "User"), 0);
    lv_textarea_set_text(ta_otgw_user, settings.otgw_user);
    ta_otgw_pass = ui_form_field(&gl, 1, tr("Wachtwoord", "Password"), 0);
    lv_textarea_set_password_mode(ta_otgw_pass, true);
    lv_textarea_set_text(ta_otgw_pass, settings.otgw_pass);
    ui_form_group_end(&gl);
    c_login_card = gl.card;
    int yb = ui_form_end(&b);
    lv_obj_add_event_cb(ta_otgw_host, on_c_field, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(ta_otgw_user, on_c_field, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(ta_otgw_pass, on_c_field, LV_EVENT_VALUE_CHANGED, NULL);

    /* the check button at the left, Toepassen (orange: it restarts the thermostat) at the right */
    ui_form_t r = ui_form_begin(page, 0, (ya > yb ? ya : yb), W);
    ui_form_btn_t bt[2] = {
        { tr("Controleer ketelverbinding", "Check boiler connection"), 300, on_c_check, NULL, 0 },
        { tr("Toepassen", "Apply"), 200, on_c_apply, NULL, UI_FORM_BTN_RESTART },
    };
    lv_obj_t * out[2];
    c_msg = ui_form_buttons_msg(&r, bt, 2, out);
    c_check_btn = out[0]; c_apply_btn = out[1];
    ui_form_end(&r);
    if (platform_is_retoon()) lv_obj_add_flag(c_apply_btn, LV_OBJ_FLAG_HIDDEN);
}

/* ---- the window ---- */

static ui_tabs_t g_k_tabs;

static void ketel_tick(void) {
    if (g_otgw_pending) { g_otgw_pending = 0; c_otgw = g_otgw_rc == CR_OK ? CK_OK : CK_BAD; paint_ketel(); }
    if (g_ket_pending)  { g_ket_pending = 0; c_ket = CK_OK; paint_ketel(); }
    if (c_debounce > 0 && --c_debounce == 0 && c_sel == 1) { start_otgw_check(); paint_ketel(); }
    if (c_after_apply > 0 && --c_after_apply == 0) {
        if (c_sel == 1) start_otgw_check(); else start_ket_check();
        paint_ketel();
    }
    static int ticks;
    if (++ticks % 2 == 0) paint_toon_checks();          /* the boiler log state, once a second */
    ketel_heating_tick();
}

/* Which mode really runs: the qbri row in /etc/inittab ("-m active" = OTGW); the removed proxy shows as
 * the Toon-keteladapter, with Toepassen on to turn it off. */
static void detect_running(void) {
    FILE * f = fopen("/etc/inittab", "r");
    char line[256];
    c_run = 0; c_old_proxy = 0;
    if (f) {
        while (fgets(line, sizeof(line), f)) {
            if (strncmp(line, "qbri:", 5) != 0) continue;
            if (strstr(line, "-m active"))     c_run = 1;
            else if (strstr(line, "-m proxy")) c_old_proxy = 1;
            break;
        }
        fclose(f);
    }
#ifdef SIM
    c_run = !strcmp(settings.ot_bridge_mode, "wireless");   /* no inittab here: the saved mode */
#endif
    snprintf(settings.ot_bridge_mode, sizeof(settings.ot_bridge_mode), "%s", c_run ? "wireless" : "off");
}

/* 1 while the Toon talks to the boiler through an OTGW box: then the boiler is always driven with OpenTherm (Regeling). */
int settings_ketel_otgw_running(void) {
    return !platform_is_retoon() && !strcmp(settings.ot_bridge_mode, "wireless");
}

void open_ketel_modal_tab(int tab) {
    if (platform_is_retoon()) c_run = 0; else detect_running();
    c_sel = c_run;
    snprintf(c_saved_host, sizeof c_saved_host, "%s", settings.otgw_host);
    snprintf(c_saved_user, sizeof c_saved_user, "%s", settings.otgw_user);
    snprintf(c_saved_pass, sizeof c_saved_pass, "%s", settings.otgw_pass);
    c_otgw = c_ket = CK_NONE;
    c_debounce = c_after_apply = c_applied = 0;
    g_otgw_pending = g_ket_pending = 0;

    g_modal_wide = 1;
    lv_obj_t * p = modal_open(tr("Ketel", "Boiler"), 600);
    modal_set_subtitle(tr("Ketel en verwarming van deze Toon", "Boiler and heating of this Toon"));
    const int W = modal_form_w();
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_OFF);
    static const char * names[3];
    names[0] = tr("Verbinding", "Connection");
    names[1] = tr("Regeling", "Control");
    names[2] = tr("Comfort", "Comfort");
    ui_tabs_create(&g_k_tabs, p, 4, 70, W, DESIGN_VER - 70 - UI_TABS_OVER - 16, names, 3);
    build_ketel_tab(g_k_tabs.page[0], W);
    ketel_regeling_build(g_k_tabs.page[1], W);
    ketel_comfort_build(g_k_tabs.page[2], W);
    ui_tabs_select(&g_k_tabs, tab >= 0 && tab < 3 ? tab : 0);

    if (c_sel == 1) start_otgw_check(); else start_ket_check();   /* the check runs by itself */
    paint_ketel();
    ketel_tick();
    modal_tick_fn = ketel_tick;
    modal_timer = lv_timer_create(modal_timer_cb, 500, NULL);
}

void open_ketel_modal(lv_event_t * e) { (void)e; open_ketel_modal_tab(0); }

#ifdef SIM
/* The sim test reaches the controls of tab Verbinding: 0 mode choice, 1 Toon checks, 2 OTGW checks, 3 OTGW host,
 * 4 check button, 5 Toepassen, 6 message, 7 Toon block, 8 OTGW block (Regeling and Comfort: settings_heat_sim_obj) */
lv_obj_t * settings_ketel_sim_obj(int which) {
    switch (which) {
    case 0: return c_choice;      case 1: return c_toon_checks; case 2: return c_otgw_checks; case 3: return ta_otgw_host;
    case 4: return c_check_btn;   case 5: return c_apply_btn;   case 6: return c_msg;         case 7: return c_toon_card;
    case 8: return c_otgw_card;
    }
    return NULL;
}
void settings_ketel_sim_tab(int i) { ui_tabs_select(&g_k_tabs, i); }
#endif
