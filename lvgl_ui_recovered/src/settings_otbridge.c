/*
 * settings_otbridge.c - Settings window "OT Bridge" (the OpenTherm bridge / OTGW modes).
 * Moved out of screen_settings.c (#104); the shared window helpers are in settings_internal.h.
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
/* ============================ OT Bridge modal ============================ *
 *
 * Lets the user toggle between the two heating-control topologies:
 *
 *   Keteladapter (wired)   — happ_thermstat speaks Quby directly to the
 *                            keteladapter on /dev/ttymxc0; keteladapter is
 *                            wired into OTGW T-side; OTGW relays in GW=1.
 *                            Currently the ONLY proven-working topology.
 *
 *   OTGW (wireless)        — quby_bridge bind-mounts a PTY over /dev/ttymxc0,
 *                            intercepts happ_thermstat's Quby frames, and
 *                            forwards OT writes to OTGW via HTTP. Removes
 *                            the need for OT wires keteladapter↔OTGW.
 *                            Boot-handshake mismatch on Subscribe/Enable
 *                            opcodes — not yet usable.
 *
 * Apply rewrites /etc/inittab + kicks quby_bridge / happ_thermstat.
 * Reads/writes settings via the existing settings.[ch] machinery.
 *
 * Test + Check buttons call OTGW HTTP from a detached thread so LVGL
 * stays responsive while curl runs. */

#include <sys/wait.h>

/* Modal widget pointers (re-used per modal open). */
static lv_obj_t * ta_otgw_host;
static lv_obj_t * ta_otgw_user;
static lv_obj_t * ta_otgw_pass;
static lv_obj_t * lbl_otmode;
static lv_obj_t * lbl_test_result;
static lv_obj_t * lbl_check_result;
static lv_obj_t * lbl_ket_result;
static lv_obj_t * lbl_apply_warning;

/* Latest async-test results (set by background thread, read by ui timer). */
static char       g_test_result_buf[200]  = "";
static char       g_check_result_buf[200] = "";
static char       g_ket_result_buf[512]   = "";  /* fits the longest FAIL msg + detail */
static volatile int g_test_pending  = 0;
static volatile int g_check_pending = 0;
static volatile int g_ket_pending   = 0;

/* Spawn an HTTP request via popen+curl. Returns 0 when curl ran and gave a
 * body (any HTTP status: curl runs without -f) with the body in `out`, -1
 * otherwise. Mirrors homeassistant.c's helper to avoid a libcurl
 * link dep. */
static int otgw_http_call(const char * method, const char * path,
                          const char * body, char * out, size_t outsz) {
    char host[80], cmd[1400], auth[320] = "";
    snprintf(host, sizeof(host), "%s", settings.otgw_host);
    if (!host[0]) return -1;   /* no OTGW host configured */
    /* host, user and password come from settings (on-device or PWA) and are
     * spliced into a shell command: validate the host, quote the rest. */
    if (!sh_is_hostport(host)) return -1;
    if (strchr(path, '\'') || strchr(method, '\'')) return -1;
    if (settings.otgw_user[0]) {
        char up[200], qup[300];
        snprintf(up, sizeof(up), "%s:%s", settings.otgw_user, settings.otgw_pass);
        if (!sh_quote(qup, sizeof qup, up)) return -1;
        snprintf(auth, sizeof(auth), "-u %s ", qup);
    }
    if (body) {
        char qbody[700];
        if (!sh_quote(qbody, sizeof qbody, body)) return -1;
        snprintf(cmd, sizeof(cmd),
            "/usr/bin/curl -s --max-time 5 --connect-timeout 3 %s"
            "-X %s -H 'Content-Type: application/json' "
            "--data %s 'http://%s%s' 2>&1",
            auth, method, qbody, host, path);
    } else {
        snprintf(cmd, sizeof(cmd),
            "/usr/bin/curl -s --max-time 5 --connect-timeout 3 %s"
            "-X %s 'http://%s%s' 2>&1",
            auth, method, host, path);
    }
    FILE * f = popen(cmd, "r");
    if (!f) { snprintf(out, outsz, "popen failed"); return -1; }
    size_t n = fread(out, 1, outsz - 1, f);
    out[n] = 0;
    int rc = pclose(f);
    return (rc == 0 && n > 0) ? 0 : -1;
}

static void * test_thread(void * arg) {
    (void)arg;
    char buf[256];
    int rc = otgw_http_call("POST", "/api/v0/otgw/command",
                            "{\"command\":\"PR=A\"}", buf, sizeof(buf));
    /* Newlines to spaces; the result line shows the first 140 chars */
    for (char * p = buf; *p; p++) if (*p == '\n' || *p == '\r') *p = ' ';
    if (rc == 0)
        snprintf(g_test_result_buf, sizeof(g_test_result_buf),
                 "OK: %.140s", buf);
    else
        snprintf(g_test_result_buf, sizeof(g_test_result_buf),
                 tr("FOUT: %.140s", "FAIL: %.140s"), buf);
    g_test_pending = 1;
    return NULL;
}

static void * check_thread(void * arg) {
    (void)arg;
    char buf[2048];
    int rc = otgw_http_call("GET", "/api/v0/settings", NULL, buf, sizeof(buf));
    if (rc != 0) {
        snprintf(g_check_result_buf, sizeof(g_check_result_buf),
                 "%s", tr("FOUT: settings-endpoint onbereikbaar", "FAIL: settings endpoint unreachable"));
        g_check_pending = 1; return NULL;
    }
    /* Look for `"otgwcommands","value":"..."` substring */
    const char * needle = "\"otgwcommands\",\"value\":\"";
    const char * p = strstr(buf, needle);
    char gw_value[64] = "";
    if (p) {
        p += strlen(needle);
        const char * e = strchr(p, '"');
        if (e && e - p < (int)sizeof(gw_value) - 1) {
            size_t L = e - p;
            memcpy(gw_value, p, L); gw_value[L] = 0;
        }
    }
    if (!gw_value[0]) {
        snprintf(g_check_result_buf, sizeof(g_check_result_buf),
                 "%s", tr("LET OP: instelling otgwcommands niet gevonden in antwoord",
                            "WARN: otgwcommands setting not found in response"));
    } else if (strstr(gw_value, "GW=1")) {
        snprintf(g_check_result_buf, sizeof(g_check_result_buf),
                 tr("OK: %s (gateway/relay - juist voor bedrade modus)",
                    "OK: %s (gateway/relay - correct for wired mode)"), gw_value);
    } else if (strstr(gw_value, "GW=2")) {
        snprintf(g_check_result_buf, sizeof(g_check_result_buf),
                 tr("INFO: %s (modus zonder thermostaat - nodig voor draadloze modus)",
                    "INFO: %s (no-thermostat mode - needed for wireless mode)"), gw_value);
    } else if (strstr(gw_value, "GW=0")) {
        snprintf(g_check_result_buf, sizeof(g_check_result_buf),
                 tr("LET OP: %s (alleen meekijken - stuurt de ketel niet aan)",
                    "WARN: %s (monitor-only - won't drive boiler)"), gw_value);
    } else {
        snprintf(g_check_result_buf, sizeof(g_check_result_buf),
                 "INFO: otgwcommands=\"%s\"", gw_value);
    }
    g_check_pending = 1;
    return NULL;
}

static void on_test_click(lv_event_t * e) {
    (void)e;
    lv_label_set_text(lbl_test_result, tr("Testen...", "Testing..."));
    pthread_t t;
    if (pthread_create(&t, NULL, test_thread, NULL) == 0) pthread_detach(t);
}

/* Keteladapter (wired path) test. Verifies the
 * happ_thermstat ↔ /dev/ttymxc0 ↔ keteladapter chain by:
 *   - GET localhost:10080/happ_thermstat?action=getThermostatInfo
 *   - Checking the freshness/sanity of values that only populate when the
 *     adapter is actively talking OT:
 *       * currentTemp in (5..40)°C        → ambient sensor read OK
 *       * currentInternalBoilerSetpoint   → derived from stooklijn + OT slave-info;
 *                                           0 or absurd = no OT data flowing
 *       * burnerInfo != -1                → -1 means "no slave-status ever received"
 *       * otCommError                     → patched to 0; if non-zero anyway → real problem
 *
 * If the read fails, happ_thermstat is dead or /dev/ttymxc0 is locked
 * elsewhere (e.g. quby_bridge bind-mount in wireless mode while it's
 * mid-handshake).
 *
 * This is the wired-mode counterpart of the OTGW Test button; together
 * they cover both topologies. */
static void * ket_thread(void * arg) {
    (void)arg;
    char buf[2048];
    FILE * f = popen(
        "/usr/bin/curl -s --max-time 4 --connect-timeout 2 "
        "'http://localhost:10080/happ_thermstat?action=getThermostatInfo' 2>&1",
        "r");
    if (!f) {
        snprintf(g_ket_result_buf, sizeof(g_ket_result_buf),
                 "%s", tr("FOUT: kan curl niet starten", "FAIL: cannot exec curl"));
        g_ket_pending = 1; return NULL;
    }
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    buf[n] = 0;
    int rc = pclose(f);
    if (rc != 0 || n == 0) {
        snprintf(g_ket_result_buf, sizeof(g_ket_result_buf),
                 tr("FOUT: happ_thermstat HTTP onbereikbaar (rc=%d)",
                    "FAIL: happ_thermstat HTTP unreachable (rc=%d)"), rc);
        g_ket_pending = 1; return NULL;
    }
    /* Pull the key fields out of the flat JSON. */
    int    burner_info = -99;
    int    ot_err      = -99;
    int    boil_sp     = -99;
    double room_c      = -99.0;
    const char * p;
    if ((p = strstr(buf, "\"currentTemp\":\""))) room_c = atoi(p + 15) / 100.0;
    if ((p = strstr(buf, "\"burnerInfo\":\""))) burner_info = atoi(p + 14);
    if ((p = strstr(buf, "\"otCommError\":\""))) ot_err = atoi(p + 15);
    if ((p = strstr(buf, "\"currentInternalBoilerSetpoint\":\"")))
        boil_sp = atoi(p + 33);

    /* Mode-aware analysis: in Direct mode (keteladapter is real OT
     * master) expect REAL OT data; in wireless mode the keteladapter
     * isn't in the loop so don't fail on absent burnerInfo. */
    int wired = strcmp(settings.ot_bridge_mode, "wireless") != 0;
    int ok = 1;
    char detail[200];
    snprintf(detail, sizeof(detail),
             "room=%.2fC burner=%d boilerSP=%d otErr=%d",
             room_c, burner_info, boil_sp, ot_err);
    if (room_c < 5.0 || room_c > 40.0) {
        ok = 0;
        snprintf(g_ket_result_buf, sizeof(g_ket_result_buf),
                 tr("FOUT: kamersensor meet %.2fC (buiten bereik 5-40). %s",
                    "FAIL: ambient sensor reads %.2fC (out of 5-40 range). %s"),
                 room_c, detail);
    } else if (wired && burner_info == -1) {
        ok = 0;
        snprintf(g_ket_result_buf, sizeof(g_ket_result_buf),
                 tr("FOUT: burnerInfo=-1 (geen OT slave-status ontvangen). "
                    "Controleer de polariteit van de OT-draden keteladapter<->OTGW. %s",
                    "FAIL: burnerInfo=-1 (no OT slave-status received). "
                    "Check OT wires keteladapter<->OTGW polarity. %s"), detail);
    } else if (ot_err > 0) {
        ok = 0;
        snprintf(g_ket_result_buf, sizeof(g_ket_result_buf),
                 tr("FOUT: otCommError=%d (actieve OT-storing). %s",
                    "FAIL: otCommError=%d (active OT fault). %s"),
                 ot_err, detail);
    }
    if (ok) {
        snprintf(g_ket_result_buf, sizeof(g_ket_result_buf),
                 tr("OK: keteladapter reageert. %s", "OK: keteladapter responding. %s"), detail);
    }
    g_ket_pending = 1;
    return NULL;
}

static void on_ket_click(lv_event_t * e) {
    (void)e;
    lv_label_set_text(lbl_ket_result, tr("Keteladapter testen...", "Testing keteladapter..."));
    pthread_t t;
    if (pthread_create(&t, NULL, ket_thread, NULL) == 0) pthread_detach(t);
}

static void on_check_click(lv_event_t * e) {
    (void)e;
    lv_label_set_text(lbl_check_result, tr("OTGW opvragen...", "Querying OTGW..."));
    pthread_t t;
    if (pthread_create(&t, NULL, check_thread, NULL) == 0) pthread_detach(t);
}

/* Two mode-pick buttons (Direct / Via OTGW); pointers cached so the click
 * handler can update their "checked" highlight state. The actual destructive
 * mode-swap runs on Apply, not on tap — taps just record the *intended* mode +
 * repaint. We also cache each button's label child because lv_btn doesn't
 * propagate style changes to its label (the label needs its own style update).
 * The former Proxy mode was removed: it broke OpenTherm for some boiler
 * modules and the boiler flow/return temps come from the patched
 * happ_thermstat. */
static lv_obj_t * ot_modes = NULL;
static lv_obj_t * ot_card_host = NULL, * ot_card_login = NULL;
static lv_obj_t * ot_btn_test = NULL, * ot_btn_check = NULL;
static int s_old_proxy_running = 0;   /* inittab still has the removed proxy row */

static const char * mode_label(const char * m) {
    /* Hyphens (not em-dashes): Montserrat at this size lacks the em-dash
     * glyph and would render it as a missing-glyph square. */
    if (strcmp(m, "wireless") == 0) return tr("Via OTGW (experimenteel) - alleen met een OpenTherm Gateway, niet voor een draadloze ketelmodule",
                                              "Via OTGW (experimental) - only with an OpenTherm Gateway, not for a wireless boiler module");
    return                             tr("Direct - keteladapter is de OT-master (origineel qt-gui-gedrag, geen bridge-script)", "Direct - keteladapter is the OT master (original qt-gui behaviour, no bridge script)");
}

static void set_mode_and_repaint(const char * m) {
    if (m != settings.ot_bridge_mode) snprintf(settings.ot_bridge_mode, sizeof(settings.ot_bridge_mode), "%s", m);
    lv_label_set_text(lbl_otmode, mode_label(m));
    ui_form_modes_set(ot_modes, strcmp(m, "off") != 0 ? 1 : 0);
    /* Apply warning only after the user changed the mode, not when the window opens. */
    /* OTGW host/user/pass and its two tests only mean something for Via OTGW; "Test keteladapter" works in both. */
    int needs_otgw = strcmp(m, "off") != 0;
    ui_form_enable(ot_card_host, needs_otgw);
    ui_form_enable(ot_card_login, needs_otgw);
    ui_form_enable(ot_btn_test, needs_otgw);
    ui_form_enable(ot_btn_check, needs_otgw);
}

static void on_mode_change(lv_event_t * e) {
    (void)e;
    set_mode_and_repaint(ui_form_modes_get(ot_modes) == 1 ? "wireless" : "off");
    lv_label_set_text(lbl_apply_warning,
        tr("Tik op Toepassen om inittab te schrijven + bridge/thermstat te herstarten.\n"
           "Verwarming is ~10-15s uit tijdens het omschakelen.",
           "Tap Apply to write inittab + restart bridge/thermstat.\n"
           "Heat will be off for ~10-15s during the switch."));
}

static void on_apply_click(lv_event_t * e) {
    (void)e;
    /* ReToon: the boiler port belongs to its toon-boilerd; quby_bridge /
     * ot_mode_switch.sh would take /dev/ttymxc0 away from it. (The tile is
     * hidden there; this guards any other way in.) */
    if (platform_is_retoon()) {
        lv_label_set_text(lbl_apply_warning,
            tr("Op ReToon regelt ReToon de ketel. Deze instelling geldt alleen op de "
               "originele Toon-software.",
               "On ReToon, ReToon drives the boiler. This setting only applies to the "
               "original Toon software."));
        return;
    }
    /* Persist text-area edits into settings before applying. */
    const char * h = lv_textarea_get_text(ta_otgw_host);
    const char * u = lv_textarea_get_text(ta_otgw_user);
    const char * p = lv_textarea_get_text(ta_otgw_pass);
    snprintf(settings.otgw_host, sizeof(settings.otgw_host), "%s", h ? h : "");
    snprintf(settings.otgw_user, sizeof(settings.otgw_user), "%s", u ? u : "");
    snprintf(settings.otgw_pass, sizeof(settings.otgw_pass), "%s", p ? p : "");

    /* ot_bridge_mode can also be set from the PWA: only the two modes the
     * script knows are ever passed to the shell. */
    const char * mode = settings.ot_bridge_mode;
    if (strcmp(mode, "wireless")) mode = "off";
    /* Via OTGW without an OTGW: the bridge would answer for the keteladapter
     * and the boiler would never get a heat demand. Refuse before saving;
     * nothing is written or switched. */
    if (!strcmp(mode, "wireless") && !settings.otgw_host[0]) {
        lv_label_set_text(lbl_apply_warning,
            tr("Vul eerst het OTGW-adres in. Zonder OpenTherm Gateway krijgt de ketel "
               "in deze modus geen warmtevraag - kies dan Direct.",
               "Enter the OTGW address first. Without an OpenTherm Gateway the boiler "
               "gets no heat demand in this mode - choose Direct instead."));
        return;
    }
    settings_save();
    if (!settings.client_mode) otgw_start();   /* boiler telemetry without a restart */

    /* Apply mode switch via shell. We shell out because rewriting inittab
     * + pkill + umount is messy to do via syscalls. The script lives at
     * /mnt/data/ot_mode_switch.sh, accepts off|wireless and reads the OTGW
     * host from toonui.cfg (saved just above). */
    s_old_proxy_running = 0;
    char cmd[256];
    snprintf(cmd, sizeof(cmd),
        "/mnt/data/ot_mode_switch.sh %s >> /var/volatile/tmp/ot_mode_switch.log 2>&1 &", mode);
    system(cmd);
    lv_label_set_text(lbl_apply_warning,
        tr("Toegepast - bridge/thermstat herstart. "
           "Heropen dit venster over ~15s om te controleren.",
           "Applied - bridge/thermstat restarting. "
           "Re-open this modal in ~15s to verify."));
}

/* Per-tick: pick up async test/check results and update the modal labels. */
static void otbridge_tick(void) {
    if (g_test_pending) {
        lv_label_set_text(lbl_test_result, g_test_result_buf);
        g_test_pending = 0;
    }
    if (g_check_pending) {
        lv_label_set_text(lbl_check_result, g_check_result_buf);
        g_check_pending = 0;
    }
    if (g_ket_pending) {
        lv_label_set_text(lbl_ket_result, g_ket_result_buf);
        g_ket_pending = 0;
    }
}

void open_otbridge_modal(lv_event_t * e) {
    (void)e;
    /* Sync settings.ot_bridge_mode to whatever is *actually* running before
     * we paint, so the highlighted button reflects reality (not whatever
     * was last saved to cfg). Reads /etc/inittab for the qbri line; if
     * absent we're in `off`, otherwise the `-m <mode>` arg wins. The removed
     * proxy mode shows as Direct, with a note that Apply turns it off. */
    {
        FILE * f = fopen("/etc/inittab", "r");
        const char * detected = "off";
        char line[256];
        s_old_proxy_running = 0;
        if (f) {
            while (fgets(line, sizeof(line), f)) {
                if (strncmp(line, "qbri:", 5) != 0) continue;
                if (strstr(line, "-m active"))      detected = "wireless";
                else if (strstr(line, "-m proxy"))  s_old_proxy_running = 1;
                break;
            }
            fclose(f);
        }
        snprintf(settings.ot_bridge_mode, sizeof(settings.ot_bridge_mode),
                 "%s", detected);
    }

    g_modal_wide = 1;                    /* the form uses the whole width (STYLEGUIDE section 9) */
    lv_obj_t * p = modal_open("OT Bridge", 600);
    const int W = modal_form_w();
    int y = 70;

    /* Blocks (STYLEGUIDE section 9): the mode as a label with buttons at the right; OTGW connection and login
     * (only for Via OTGW, dimmed in Direct); a half-width Tests block; Toepassen (restarts: orange) bottom right. */
    ui_form_t f = ui_form_begin(p, 4, y, W);
    static const char * mnames[2];
    mnames[0] = tr("Direct", "Direct"); mnames[1] = tr("Via OTGW", "Via OTGW");
    ot_modes = ui_form_modes(&f, tr("Modus", "Mode"), mnames, 2, strcmp(settings.ot_bridge_mode, "wireless") == 0, on_mode_change, NULL);
    lbl_otmode = ui_form_note(&f, mode_label(settings.ot_bridge_mode));
    ui_form_space(&f, 20);   /* room for a two-line description */
    ui_form_cols(&f, 2);
    ui_form_t gh = ui_form_group_begin(&f, 1, tr("OTGW-VERBINDING", "OTGW CONNECTION"));
    ta_otgw_host = ui_form_field(&gh, 1, tr("OTGW-host", "OTGW host"), 0);
    ta_make_numeric(ta_otgw_host);
    lv_textarea_set_text(ta_otgw_host, settings.otgw_host);
    ui_form_group_end(&gh);
    ot_card_host = gh.card;
    ui_form_t gl = ui_form_group_begin(&f, 1, tr("INLOGGEN (OPTIONEEL)", "LOGIN (OPTIONAL)"));
    ta_otgw_user = ui_form_field(&gl, 1, tr("Gebruiker", "User"), 0);
    lv_textarea_set_text(ta_otgw_user, settings.otgw_user);
    ta_otgw_pass = ui_form_field(&gl, 1, tr("Wachtwoord", "Password"), 0);
    lv_textarea_set_password_mode(ta_otgw_pass, true);
    lv_textarea_set_text(ta_otgw_pass, settings.otgw_pass);
    ui_form_group_end(&gl);
    ot_card_login = gl.card;
    ui_form_t gt = ui_form_group_begin(&f, 2, tr("TESTS", "TESTS"));   /* full width: all three tests in one row */
    ui_form_btn_t t1[3] = {
        { tr("Test OTGW", "Test OTGW"), 140, on_test_click, NULL, 0 },
        { tr("GW-modus checken", "Check GW mode"), 230, on_check_click, NULL, 0 },
        { tr("Test keteladapter", "Test keteladapter"), 200, on_ket_click, NULL, 0 },
    };
    lv_obj_t * tb[3];
    ui_form_buttons_left(&gt, t1, 3, tb);
    ot_btn_test = tb[0]; ot_btn_check = tb[1];
    ui_form_group_end(&gt);
    ui_form_cols(&f, 1);
    ui_form_btn_t ap[1] = { { tr("Toepassen", "Apply"), 200, on_apply_click, NULL, UI_FORM_BTN_RESTART } };
    ui_form_buttons(&f, ap, 1, NULL);
    y = ui_form_end(&f) - UI_FORM_GAP + 10;
    set_mode_and_repaint(settings.ot_bridge_mode);

    /* Result labels stacked below the button rows */
    lbl_test_result = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_test_result, lv_color_hex(0xa8c4dc), 0);
    lv_obj_set_style_text_font(lbl_test_result, SF(18), 0);
    lv_label_set_long_mode(lbl_test_result, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(lbl_test_result, SX(W - 6));
    lv_obj_align(lbl_test_result, LV_ALIGN_TOP_LEFT, SX(4), SY(y));   /* design y, as the blocks above */
    lv_label_set_text(lbl_test_result, tr("OTGW-test: (niet uitgevoerd)", "OTGW test: (not run)"));
    y += 35;

    lbl_check_result = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_check_result, lv_color_hex(0xa8c4dc), 0);
    lv_obj_set_style_text_font(lbl_check_result, SF(18), 0);
    lv_obj_set_width(lbl_check_result, SX(W - 6));
    lv_label_set_long_mode(lbl_check_result, LV_LABEL_LONG_WRAP);
    lv_obj_align(lbl_check_result, LV_ALIGN_TOP_LEFT, SX(4), SY(y));   /* design y, as the blocks above */
    lv_label_set_text(lbl_check_result, tr("GW-moduscheck: (niet uitgevoerd)", "GW mode check: (not run)"));
    y += 35;

    lbl_ket_result = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_ket_result, lv_color_hex(0xa8c4dc), 0);
    lv_obj_set_style_text_font(lbl_ket_result, SF(18), 0);
    lv_obj_set_width(lbl_ket_result, SX(W - 6));
    lv_label_set_long_mode(lbl_ket_result, LV_LABEL_LONG_WRAP);
    lv_obj_align(lbl_ket_result, LV_ALIGN_TOP_LEFT, SX(4), SY(y));   /* design y, as the blocks above */
    lv_label_set_text(lbl_ket_result, tr("Keteladapter-test: (niet uitgevoerd)", "Keteladapter test: (not run)"));
    y += 45;

    lbl_apply_warning = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_apply_warning, lv_color_hex(0xcc8866), 0);
    lv_obj_set_style_text_font(lbl_apply_warning, SF(18), 0);
    lv_label_set_long_mode(lbl_apply_warning, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(lbl_apply_warning, SX(W - 6));
    lv_obj_align(lbl_apply_warning, LV_ALIGN_TOP_LEFT, SX(4), SY(y));   /* design y, as the blocks above */
    if (s_old_proxy_running)
        lv_label_set_text(lbl_apply_warning,
            tr("De oude Proxy-bridge (vervallen) draait nog. Tik op Toepassen om naar "
               "Direct te gaan. Verwarming pauzeert ~10s.",
               "The old Proxy bridge (removed) is still running. Tap Apply to switch to "
               "Direct. Heat will pause for ~10s."));
    else
        lv_label_set_text(lbl_apply_warning,
            tr("Toepassen herschrijft /etc/inittab en herstart quby_bridge + happ_thermstat. "
               "Verwarming pauzeert ~10s tijdens het omschakelen.",
               "Apply rewrites /etc/inittab and restarts quby_bridge + happ_thermstat. "
               "Heat will pause for ~10s during the switch."));

    /* Reset async-result flags so this modal-open starts clean. */
    g_test_pending = 0;
    g_check_pending = 0;
    g_ket_pending = 0;

    modal_tick_fn = otbridge_tick;
    modal_timer = lv_timer_create(modal_timer_cb, 500, NULL);
}
