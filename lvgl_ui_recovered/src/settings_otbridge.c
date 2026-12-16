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
static lv_obj_t * btn_off  = NULL;
static lv_obj_t * btn_wireless = NULL;
static lv_obj_t * lbl_off  = NULL;
static lv_obj_t * lbl_wireless = NULL;
static int s_old_proxy_running = 0;   /* inittab still has the removed proxy row */

static const char * mode_label(const char * m) {
    /* Hyphens (not em-dashes): Montserrat at this size lacks the em-dash
     * glyph and would render it as a missing-glyph square. */
    if (strcmp(m, "wireless") == 0) return tr("Via OTGW (experimenteel) - alleen met een OpenTherm Gateway, niet voor een draadloze ketelmodule",
                                              "Via OTGW (experimental) - only with an OpenTherm Gateway, not for a wireless boiler module");
    return                             tr("Direct - keteladapter is de OT-master (origineel qt-gui-gedrag, geen bridge-script)", "Direct - keteladapter is the OT master (original qt-gui behaviour, no bridge script)");
}

static void paint_mode_buttons(void) {
    const struct { lv_obj_t * b; lv_obj_t * lbl; const char * mode; } items[] = {
        { btn_off,      lbl_off,      "off" },
        { btn_wireless, lbl_wireless, "wireless" },
    };
    for (unsigned i = 0; i < sizeof items / sizeof items[0]; i++) {
        if (!items[i].b) continue;
        int active = strcmp(settings.ot_bridge_mode, items[i].mode) == 0;
        /* Force opacity so theme defaults don't fight us. */
        lv_obj_set_style_bg_opa(items[i].b, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(items[i].b,
            lv_color_hex(active ? 0x3a6090 : 0x1a2a44), 0);
        /* Label text color lives on the LABEL, not the button — lv_btn
         * doesn't propagate text styles to its children. */
        if (items[i].lbl) {
            lv_obj_set_style_text_color(items[i].lbl,
                lv_color_hex(active ? 0xffffff : 0x88aabb), 0);
        }
        /* Belt-and-braces: mark dirty so LVGL repaints at next refresh. */
        lv_obj_invalidate(items[i].b);
    }
}

static void set_mode_and_repaint(const char * m) {
    snprintf(settings.ot_bridge_mode, sizeof(settings.ot_bridge_mode), "%s", m);
    lv_label_set_text(lbl_otmode, mode_label(m));
    paint_mode_buttons();
    lv_label_set_text(lbl_apply_warning,
        tr("Tik op Toepassen om inittab te schrijven + bridge/thermstat te herstarten.\n"
           "Verwarming is ~10-15s uit tijdens het omschakelen.",
           "Tap Apply to write inittab + restart bridge/thermstat.\n"
           "Heat will be off for ~10-15s during the switch."));
    /* OTGW host/user/pass only meaningful for wireless (talks to the OTGW).
     * Direct doesn't need them. */
    int needs_otgw = strcmp(m, "off") != 0;
    if (needs_otgw) {
        lv_obj_clear_state(ta_otgw_host, LV_STATE_DISABLED);
        lv_obj_clear_state(ta_otgw_user, LV_STATE_DISABLED);
        lv_obj_clear_state(ta_otgw_pass, LV_STATE_DISABLED);
    } else {
        lv_obj_add_state(ta_otgw_host, LV_STATE_DISABLED);
        lv_obj_add_state(ta_otgw_user, LV_STATE_DISABLED);
        lv_obj_add_state(ta_otgw_pass, LV_STATE_DISABLED);
    }
}

static void on_mode_off_click(lv_event_t * e)      { (void)e; set_mode_and_repaint("off"); }
static void on_mode_wireless_click(lv_event_t * e) { (void)e; set_mode_and_repaint("wireless"); }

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

    lv_obj_t * p = modal_open("OT Bridge", 600);
    int y = 70;

    /* Mode picker — Direct / Via OTGW. */
    lv_obj_t * mode_lbl = lv_label_create(p);
    lv_obj_set_style_text_color(mode_lbl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(mode_lbl, SF(22), 0);
    lv_label_set_text(mode_lbl, tr("Modus:", "Mode:"));
    lv_obj_align(mode_lbl, LV_ALIGN_TOP_LEFT, SX(4), y + 12);

    const struct { lv_obj_t ** btn_slot; lv_obj_t ** lbl_slot;
                   const char * caption;
                   lv_event_cb_t cb; int x; } picks[] = {
        { &btn_off,      &lbl_off,      tr("Direct", "Direct"),     on_mode_off_click,      120 },
        { &btn_wireless, &lbl_wireless, tr("Via OTGW", "Via OTGW"), on_mode_wireless_click, 270 },
    };
    for (unsigned i = 0; i < sizeof picks / sizeof picks[0]; i++) {
        lv_obj_t * b = lv_btn_create(p);
        lv_obj_set_size(b, SX(140), SY(50));
        lv_obj_align(b, LV_ALIGN_TOP_LEFT, SX(picks[i].x), SY(y));
        lv_obj_set_style_radius(b, 12, 0);
        lv_obj_add_event_cb(b, picks[i].cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t * l = lv_label_create(b);
        lv_label_set_text(l, picks[i].caption);
        lv_obj_set_style_text_font(l, SF(22), 0);
        lv_obj_center(l);
        *picks[i].btn_slot = b;
        *picks[i].lbl_slot = l;
    }
    y += 60;

    /* Mode description (one-liner that flips with the selection). */
    lbl_otmode = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_otmode, lv_color_hex(0xa8c4dc), 0);
    lv_obj_set_style_text_font(lbl_otmode, SF(18), 0);
    lv_obj_set_width(lbl_otmode, SX(560));
    lv_label_set_long_mode(lbl_otmode, LV_LABEL_LONG_WRAP);
    lv_label_set_text(lbl_otmode, mode_label(settings.ot_bridge_mode));
    lv_obj_align(lbl_otmode, LV_ALIGN_TOP_LEFT, SX(4), y);
    paint_mode_buttons();
    y += 64;   /* room for a two-line description (50 left it touching the host row) */

    /* OTGW host */
    lv_obj_t * lbl_host = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_host, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl_host, SF(22), 0);
    lv_label_set_text(lbl_host, tr("OTGW-host:", "OTGW host:"));
    lv_obj_align(lbl_host, LV_ALIGN_TOP_LEFT, SX(4), y);
    ta_otgw_host = lv_textarea_create(p); ta_make_numeric(ta_otgw_host);
    lv_obj_set_size(ta_otgw_host, SX(380), SY(44));
    lv_obj_align(ta_otgw_host, LV_ALIGN_TOP_LEFT, SX(260), y - 4);
    lv_textarea_set_one_line(ta_otgw_host, true);
    lv_textarea_set_text(ta_otgw_host, settings.otgw_host);
    y += 60;

    /* OTGW user/pass */
    lv_obj_t * lbl_user = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_user, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl_user, SF(22), 0);
    lv_label_set_text(lbl_user, tr("Gebruiker (opt):", "User (opt):"));
    lv_obj_align(lbl_user, LV_ALIGN_TOP_LEFT, SX(4), y);
    ta_otgw_user = lv_textarea_create(p);
    lv_obj_set_size(ta_otgw_user, SX(380), SY(44));
    lv_obj_align(ta_otgw_user, LV_ALIGN_TOP_LEFT, SX(260), y - 4);
    lv_textarea_set_one_line(ta_otgw_user, true);
    lv_textarea_set_text(ta_otgw_user, settings.otgw_user);
    y += 60;

    lv_obj_t * lbl_pass = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_pass, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl_pass, SF(22), 0);
    lv_label_set_text(lbl_pass, tr("Wachtwoord (opt):", "Password (opt):"));
    lv_obj_align(lbl_pass, LV_ALIGN_TOP_LEFT, SX(4), y);
    ta_otgw_pass = lv_textarea_create(p);
    lv_obj_set_size(ta_otgw_pass, SX(380), SY(44));
    lv_obj_align(ta_otgw_pass, LV_ALIGN_TOP_LEFT, SX(260), y - 4);
    lv_textarea_set_one_line(ta_otgw_pass, true);
    lv_textarea_set_password_mode(ta_otgw_pass, true);
    lv_textarea_set_text(ta_otgw_pass, settings.otgw_pass);
    y += 60;

    /* Enable/disable host/user/pass per current mode */
    int wireless = strcmp(settings.ot_bridge_mode, "wireless") == 0;   /* was "otgw": never matched */
    if (!wireless) {
        lv_obj_add_state(ta_otgw_host, LV_STATE_DISABLED);
        lv_obj_add_state(ta_otgw_user, LV_STATE_DISABLED);
        lv_obj_add_state(ta_otgw_pass, LV_STATE_DISABLED);
    }

    /* Buttons row — two OTGW-side buttons and the keteladapter test */
    lv_obj_t * b_test = lv_btn_create(p);
    lv_obj_set_size(b_test, SX(200), SY(50));
    lv_obj_align(b_test, LV_ALIGN_TOP_LEFT, SX(4), y);
    lv_obj_set_style_bg_color(b_test, lv_color_hex(0x2a4060), 0);
    lv_obj_add_event_cb(b_test, on_test_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * b_test_lbl = lv_label_create(b_test);
    lv_label_set_text(b_test_lbl, tr("Test OTGW", "Test OTGW"));
    lv_obj_center(b_test_lbl);

    lv_obj_t * b_check = lv_btn_create(p);
    lv_obj_set_size(b_check, SX(220), SY(50));
    lv_obj_align(b_check, LV_ALIGN_TOP_LEFT, SX(218), y);
    lv_obj_set_style_bg_color(b_check, lv_color_hex(0x2a4060), 0);
    lv_obj_add_event_cb(b_check, on_check_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * b_check_lbl = lv_label_create(b_check);
    lv_label_set_text(b_check_lbl, tr("GW-modus checken", "Check GW mode"));
    lv_obj_center(b_check_lbl);

    lv_obj_t * b_ket = lv_btn_create(p);
    lv_obj_set_size(b_ket, SX(220), SY(50));
    lv_obj_align(b_ket, LV_ALIGN_TOP_LEFT, SX(452), y);
    lv_obj_set_style_bg_color(b_ket, lv_color_hex(0x2a4060), 0);
    lv_obj_add_event_cb(b_ket, on_ket_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * b_ket_lbl = lv_label_create(b_ket);
    lv_label_set_text(b_ket_lbl, tr("Test keteladapter", "Test keteladapter"));
    lv_obj_center(b_ket_lbl);
    y += 65;

    /* Second button row — just Apply */
    lv_obj_t * b_apply = lv_btn_create(p);
    lv_obj_set_size(b_apply, SX(200), SY(50));
    lv_obj_align(b_apply, LV_ALIGN_TOP_LEFT, SX(4), y);
    lv_obj_set_style_bg_color(b_apply, lv_color_hex(0x884422), 0);
    lv_obj_add_event_cb(b_apply, on_apply_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * b_apply_lbl = lv_label_create(b_apply);
    lv_label_set_text(b_apply_lbl, tr("Modus toepassen", "Apply mode"));
    lv_obj_center(b_apply_lbl);
    y += 60;

    /* Result labels stacked below the button rows */
    lbl_test_result = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_test_result, lv_color_hex(0xa8c4dc), 0);
    lv_obj_set_style_text_font(lbl_test_result, SF(18), 0);
    lv_label_set_long_mode(lbl_test_result, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(lbl_test_result, SX(770));
    lv_obj_align(lbl_test_result, LV_ALIGN_TOP_LEFT, SX(4), y);
    lv_label_set_text(lbl_test_result, tr("OTGW-test: (niet uitgevoerd)", "OTGW test: (not run)"));
    y += 35;

    lbl_check_result = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_check_result, lv_color_hex(0xa8c4dc), 0);
    lv_obj_set_style_text_font(lbl_check_result, SF(18), 0);
    lv_obj_set_width(lbl_check_result, SX(770));
    lv_label_set_long_mode(lbl_check_result, LV_LABEL_LONG_WRAP);
    lv_obj_align(lbl_check_result, LV_ALIGN_TOP_LEFT, SX(4), y);
    lv_label_set_text(lbl_check_result, tr("GW-moduscheck: (niet uitgevoerd)", "GW mode check: (not run)"));
    y += 35;

    lbl_ket_result = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_ket_result, lv_color_hex(0xa8c4dc), 0);
    lv_obj_set_style_text_font(lbl_ket_result, SF(18), 0);
    lv_obj_set_width(lbl_ket_result, SX(770));
    lv_label_set_long_mode(lbl_ket_result, LV_LABEL_LONG_WRAP);
    lv_obj_align(lbl_ket_result, LV_ALIGN_TOP_LEFT, SX(4), y);
    lv_label_set_text(lbl_ket_result, tr("Keteladapter-test: (niet uitgevoerd)", "Keteladapter test: (not run)"));
    y += 45;

    lbl_apply_warning = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_apply_warning, lv_color_hex(0xcc8866), 0);
    lv_obj_set_style_text_font(lbl_apply_warning, SF(18), 0);
    lv_label_set_long_mode(lbl_apply_warning, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(lbl_apply_warning, SX(770));
    lv_obj_align(lbl_apply_warning, LV_ALIGN_TOP_LEFT, SX(4), y);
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
