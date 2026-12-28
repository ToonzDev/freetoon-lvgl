/*
 * settings_devices.c - Settings windows for devices and their sources: Adapters, Domoticz,
 * Homey, Philips Hue, and the tiles that open other screens (Marketplace, Crypto,
 * Temperatuurlog, Programma, Z-Wave, Bluetooth, WiFi), plus the "restart the UI" confirm. Moved out of
 * screen_settings.c (#104); the shared window helpers are in settings_internal.h.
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
/* Marketplace tile-tap: push the marketplace browser screen onto the
 * navigation stack. The browser does its own HTTP fetch in a background
 * thread, so this returns immediately. */
void open_marketplace(lv_event_t * e) {
    (void)e;
    ui_push(screen_marketplace_create());
}

/* Crypto tile-tap: live-search picker for the crypto integration's coins. */
void open_crypto_picker(lv_event_t * e) {
    (void)e;
    ui_push_owned(screen_crypto_picker_create());
}

void open_templogger(lv_event_t * e) {
    (void)e;
    ui_push_owned(screen_chart_24h_create(tile_slots_integration_by_id("temperaturelogger")));
}

/* Programma tile-tap: push the weekly thermostat schedule screen directly. */
void open_program_screen(lv_event_t * e) {
    (void)e;
    ui_push(screen_schedule_create());
}

/* The thermostat screen (the one the home tile opens): Settings > Thermostaat > Thermostaat. */
void open_thermostat_screen(lv_event_t * e) {
    (void)e;
    ui_push(screen_thermostat_create());
}

/* Z-Wave tile-tap: push the built-in Z-Wave controller management screen. */
void open_zwave(lv_event_t * e) {
    (void)e;
    ui_push(screen_zwave_create());
}

/* Restart the freetoon UI from within the UI, or fully reboot the Toon device.
 * UI restart: ui_request_restart() (restart marker + _exit(0)) → ui_launcher.sh
 * respawns toonui (re-reading toonui.cfg).
 * Toon reboot: ui_request_reboot(), sync + /sbin/reboot. Confirm-gated to avoid
 * an accidental tap. */
static lv_obj_t * g_restart_modal = NULL;
static lv_obj_t * g_restart_lbl = NULL;
static lv_obj_t * g_restart_btn_cancel = NULL;
static lv_obj_t * g_restart_btn_ui = NULL;
static lv_obj_t * g_restart_btn_reboot = NULL;

static void restart_dismiss(void) {
    if (g_restart_modal) {
        lv_obj_del(g_restart_modal);
        g_restart_modal = NULL;
        g_restart_lbl = NULL;
        g_restart_btn_cancel = NULL;
        g_restart_btn_ui = NULL;
        g_restart_btn_reboot = NULL;
    }
}
static void on_restart_no(lv_event_t * e)  { (void)e; restart_dismiss(); }
/* Deleted with its window (the X): forget it. */
static void on_restart_modal_delete(lv_event_t * e) {
    if (lv_event_get_target(e) != g_restart_modal) return;
    g_restart_modal = g_restart_lbl = g_restart_btn_cancel = g_restart_btn_ui = g_restart_btn_reboot = NULL;
}

static void on_restart_ui(lv_event_t * e) {
    (void)e;
    if (g_restart_btn_cancel) lv_obj_add_flag(g_restart_btn_cancel, LV_OBJ_FLAG_HIDDEN);
    if (g_restart_btn_ui)     lv_obj_add_flag(g_restart_btn_ui, LV_OBJ_FLAG_HIDDEN);
    if (g_restart_btn_reboot) lv_obj_add_flag(g_restart_btn_reboot, LV_OBJ_FLAG_HIDDEN);
    if (g_restart_lbl) {
        lv_label_set_text(g_restart_lbl, tr("freetoon-UI wordt herstart...\n\nEven geduld.",
                                            "Restarting freetoon UI...\nPlease wait."));
        lv_obj_set_style_text_color(g_restart_lbl, lv_color_hex(0xffcc66), 0);
    }
    lv_refr_now(NULL);
    settings_save();
    fprintf(stderr, "[settings] user requested UI restart — exiting\n");
    ui_request_restart();
}

static void on_restart_reboot(lv_event_t * e) {
    (void)e;
    if (g_restart_btn_cancel) lv_obj_add_flag(g_restart_btn_cancel, LV_OBJ_FLAG_HIDDEN);
    if (g_restart_btn_ui)     lv_obj_add_flag(g_restart_btn_ui, LV_OBJ_FLAG_HIDDEN);
    if (g_restart_btn_reboot) lv_obj_add_flag(g_restart_btn_reboot, LV_OBJ_FLAG_HIDDEN);
    if (g_restart_lbl) {
        lv_label_set_text(g_restart_lbl, tr("Toon wordt herstart...\n\nHet apparaat start opnieuw op.",
                                            "Rebooting Toon...\nThe device is restarting."));
        lv_obj_set_style_text_color(g_restart_lbl, lv_color_hex(0xffcc66), 0);
    }
    lv_refr_now(NULL);
    settings_save();
    fprintf(stderr, "[settings] user requested device reboot — rebooting\n");
    ui_request_reboot();
}

void open_restart_confirm(lv_event_t * e) {
    (void)e;
    /* Parent to the TOP LAYER, not scr_root: scr_root is vertically
     * scrollable, so a modal placed there at (0,0) renders at the top of the
     * scrolled content — off-screen when the user has scrolled down to (e.g.)
     * the news section, which looked like "Apply did nothing". The top layer
     * is viewport-fixed and always covers the screen. */
    /* From a window (Clientmodus "Toepassen & herstarten"): on that window, under its header, so the X of the
     * window still closes it (STYLEGUIDE "The X always closes"). */
    g_restart_modal = lv_obj_create(cur_modal ? cur_modal : lv_layer_top());
    lv_obj_add_event_cb(g_restart_modal, on_restart_modal_delete, LV_EVENT_DELETE, NULL);
    lv_obj_set_size(g_restart_modal, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(g_restart_modal, 0, 0);
    lv_obj_set_style_bg_color(g_restart_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_restart_modal, LV_OPA_70, 0);
    lv_obj_set_style_border_width(g_restart_modal, 0, 0);
    lv_obj_clear_flag(g_restart_modal, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * card = lv_obj_create(g_restart_modal);
    lv_obj_set_size(card, SX(640), SY(320));
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x16243a), 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    g_restart_lbl = lv_label_create(card);
    lv_obj_set_style_text_color(g_restart_lbl, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_text_font(g_restart_lbl, SF(20), 0);
    lv_obj_set_width(g_restart_lbl, SX(600));
    lv_label_set_long_mode(g_restart_lbl, LV_LABEL_LONG_WRAP);
    lv_label_set_text(g_restart_lbl, tr(
        "Herstarten\n\n"
        "• freetoon-UI herstarten: herlaadt instellingen uit toonui.cfg en start de interface opnieuw.\n"
        "• Toon herstarten: herstart het Toon-apparaat volledig (reboot).",
        "Restart\n\n"
        "• Restart freetoon UI: reloads settings from toonui.cfg and restarts the interface.\n"
        "• Reboot Toon: fully reboots the Toon device."
    ));
    lv_obj_align(g_restart_lbl, LV_ALIGN_TOP_LEFT, SX(16), SY(16));

    /* Button 1: Cancel (left) */
    g_restart_btn_cancel = lv_btn_create(card);
    lv_obj_set_size(g_restart_btn_cancel, SX(180), SY(52));
    lv_obj_align(g_restart_btn_cancel, LV_ALIGN_BOTTOM_LEFT, SX(16), SY(-16));
    lv_obj_set_style_bg_color(g_restart_btn_cancel, lv_color_hex(0x3a4658), 0);
    lv_obj_add_event_cb(g_restart_btn_cancel, on_restart_no, LV_EVENT_CLICKED, NULL);
    lv_obj_t * nl = lv_label_create(g_restart_btn_cancel);
    lv_label_set_text(nl, tr("Annuleren", "Cancel"));
    lv_obj_set_style_text_font(nl, SF(18), 0);
    lv_obj_center(nl);

    /* Button 2: Restart UI (middle) */
    g_restart_btn_ui = lv_btn_create(card);
    lv_obj_set_size(g_restart_btn_ui, SX(185), SY(52));
    lv_obj_align(g_restart_btn_ui, LV_ALIGN_BOTTOM_MID, 0, SY(-16));
    lv_obj_set_style_bg_color(g_restart_btn_ui, lv_color_hex(0x2e6e3a), 0);
    lv_obj_add_event_cb(g_restart_btn_ui, on_restart_ui, LV_EVENT_CLICKED, NULL);
    lv_obj_t * yl = lv_label_create(g_restart_btn_ui);
    lv_label_set_text(yl, tr("UI herstarten", "Restart UI"));
    lv_obj_set_style_text_font(yl, SF(18), 0);
    lv_obj_center(yl);

    /* Button 3: Reboot Toon device (right) */
    g_restart_btn_reboot = lv_btn_create(card);
    lv_obj_set_size(g_restart_btn_reboot, SX(185), SY(52));
    lv_obj_align(g_restart_btn_reboot, LV_ALIGN_BOTTOM_RIGHT, SX(-16), SY(-16));
    lv_obj_set_style_bg_color(g_restart_btn_reboot, lv_color_hex(0x9e382b), 0);
    lv_obj_add_event_cb(g_restart_btn_reboot, on_restart_reboot, LV_EVENT_CLICKED, NULL);
    lv_obj_t * rl = lv_label_create(g_restart_btn_reboot);
    lv_label_set_text(rl, tr("Toon herstarten", "Reboot Toon"));
    lv_obj_set_style_text_font(rl, SF(18), 0);
    lv_obj_center(rl);

    lv_obj_set_ext_click_area(g_restart_btn_cancel, (DISP_VER < 600) ? 8 : 4);
    lv_obj_set_ext_click_area(g_restart_btn_ui, (DISP_VER < 600) ? 8 : 4);
    lv_obj_set_ext_click_area(g_restart_btn_reboot, (DISP_VER < 600) ? 8 : 4);
    if (cur_modal) ui_page_raise_header(cur_modal);
}

/* The former Adapters screen: the meter adapters are in Stroom en gas now (settings_meters.c). */
void open_adapters(lv_event_t * e) {
    open_meters_modal(e);
}

/* On-device Domoticz config — host/user/enable can now be set on the Toon
 * itself (previously PWA-only). "View lights/blinds" opens the device list. */
static lv_obj_t * ta_domoticz_host = NULL;
static lv_obj_t * ta_domoticz_port = NULL;
static lv_obj_t * ta_domoticz_user = NULL;
static lv_obj_t * ta_domoticz_pass = NULL;
static lv_obj_t * lbl_domoticz_result = NULL;

static void on_domoticz_enabled_change(lv_event_t * e) {
    settings.enable_domoticz =
        lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
    if (settings.enable_domoticz) domoticz_start();   /* once; it reads flag + host live */
}
/* Hidden devices off: they also leave the Verlichting tile ("not shown" means
 * not pinned either; a pinned one would else stay as "Dev #<idx>"). Their
 * places become empty; the older T1/T2 picks go back to none. */
static int dz_idx_hidden(int idx) {
    for (int i = 0; i < domoticz_state.count && i < DOMOTICZ_MAX_DEV; i++)
        if (domoticz_state.dev[i].idx == idx) return domoticz_state.dev[i].hidden;
    return 0;
}
static void dz_unpin_hidden(void) {
    char * refs[8] = { settings.tile_light1, settings.tile_light2, settings.tile_light3,
                       settings.tile_light4, settings.tile_light5, settings.tile_light6,
                       settings.tile_light7, settings.tile_light8 };
    for (int i = 0; i < 8; i++)
        if (!strncmp(refs[i], "dz:", 3) && dz_idx_hidden(atoi(refs[i] + 3))) {
            fprintf(stderr, "[domoticz] hidden device %s unpinned from the Verlichting tile\n", refs[i]);
            refs[i][0] = 0;
        }
    if (settings.domoticz_tile_idx1 > 0 && dz_idx_hidden(settings.domoticz_tile_idx1)) settings.domoticz_tile_idx1 = -1;
    if (settings.domoticz_tile_idx2 > 0 && dz_idx_hidden(settings.domoticz_tile_idx2)) settings.domoticz_tile_idx2 = -1;
}

static void on_domoticz_hidden_change(lv_event_t * e) {
    settings.domoticz_show_hidden =
        lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    if (!settings.domoticz_show_hidden) dz_unpin_hidden();   /* while the list still has them */
    settings_save();
    domoticz_refresh_soon();                          /* the list follows within ~5 s */
}
static void on_domoticz_view_click(lv_event_t * e) {
    (void)e;
    ui_push(screen_domoticz_create());
}
/* The connection test (domoticz_probe: up to five HTTP calls of 8 s each when
 * the host does not answer) runs on a worker thread; on the LVGL thread it froze
 * the screen meanwhile. The modal timer (dz_tick) shows the result. busy and
 * again belong to the UI thread; the worker only sets rc and then done. One
 * test at a time: domoticz_probe uses a static buffer. */
static int g_dz_test_busy  = 0;
static int g_dz_test_again = 0;   /* Save pressed again during a test: re-test when it ends */
static volatile int g_dz_test_done = 0;
static int g_dz_test_rc = 0;
static void dz_show_result(int rc);
static void * dz_test_thread(void * arg) {
    (void)arg;
    g_dz_test_rc = domoticz_probe();
    __atomic_store_n(&g_dz_test_done, 1, __ATOMIC_RELEASE);
    return NULL;
}
static void dz_test_start(void) {
    g_dz_test_busy = 1;
    pthread_t t;
    if (pthread_create(&t, NULL, dz_test_thread, NULL) == 0) pthread_detach(t);
    else dz_test_thread(NULL);   /* no thread (e.g. the web build): test inline, as before */
}
static void dz_tick(void) {
    if (!__atomic_load_n(&g_dz_test_done, __ATOMIC_ACQUIRE)) return;
    g_dz_test_done = 0;
    g_dz_test_busy = 0;
    if (g_dz_test_again) { g_dz_test_again = 0; dz_test_start(); return; }
    dz_show_result(g_dz_test_rc);
}
static void on_domoticz_apply_click(lv_event_t * e) {
    (void)e;
    const char * h = lv_textarea_get_text(ta_domoticz_host);
    const char * u = lv_textarea_get_text(ta_domoticz_user);
    const char * pt = lv_textarea_get_text(ta_domoticz_port);
    if (h && h[0] && pt && pt[0]) snprintf(settings.domoticz_host, sizeof(settings.domoticz_host), "%s:%s", h, pt);   /* stored as ip:port */
    else snprintf(settings.domoticz_host, sizeof(settings.domoticz_host), "%s", h ? h : "");
    snprintf(settings.domoticz_user, sizeof(settings.domoticz_user), "%s", u ? u : "");
    /* password: empty field = keep the stored one; no user = no password */
    const char * pw = ta_domoticz_pass ? lv_textarea_get_text(ta_domoticz_pass) : NULL;
    if (!settings.domoticz_user[0]) settings.domoticz_pass[0] = 0;
    else if (pw && pw[0]) snprintf(settings.domoticz_pass, sizeof(settings.domoticz_pass), "%s", pw);
    if (ta_domoticz_pass) {
        lv_textarea_set_text(ta_domoticz_pass, "");
        lv_textarea_set_placeholder_text(ta_domoticz_pass, settings.domoticz_pass[0]
            ? tr("ingesteld - leeg laten om te houden", "set - leave empty to keep") : "");
    }
    if (settings.domoticz_host[0]) settings.enable_domoticz = 1;
    settings_save();
    extern void domoticz_reset_session(void);
    domoticz_reset_session();      /* log in again, as this user */
    extern int domoticz_start(void);
    domoticz_start();    /* (re)connect with the new host */
    if (!lbl_domoticz_result) return;
    if (!settings.domoticz_host[0]) { lv_label_set_text(lbl_domoticz_result, tr("Vul eerst het IP-adres in.", "Enter the IP address first.")); return; }

    /* Real connection test via domoticz_probe(): it runs the exact auth ladder
     * the live client uses — DMZSID session login (modern / "Login Page" mode)
     * with an HTTP Basic fallback ("Basic Authentication" mode) — so the result
     * reflects what the tile will actually do, instead of a Basic-only GET that
     * falsely fails against a session-mode Domoticz. */
    lv_label_set_text(lbl_domoticz_result, tr("Bezig met testen...", "Testing..."));
    if (g_dz_test_busy) { g_dz_test_again = 1; return; }   /* re-test with these settings when it ends */
    dz_test_start();
}

static void dz_show_result(int rc) {
    if (!lbl_domoticz_result) return;
    if (rc >= 1) {
        lv_label_set_text_fmt(lbl_domoticz_result, tr("Verbonden - %d apparaten", "Connected - %d devices"), rc);
    } else if (rc == 0) {
        lv_label_set_text(lbl_domoticz_result, tr("Verbonden - geen licht/blind-apparaten gevonden.", "Connected - no light/blind devices found."));
    } else if (rc == DZ_PROBE_AUTH) {
        lv_label_set_text(lbl_domoticz_result, tr("Fout: inloggen vereist (gebruiker/wachtwoord).", "Error: login required (user/password)."));
    } else {
        lv_label_set_text(lbl_domoticz_result, tr("Fout: geen verbinding - controleer host/poort.", "Error: no connection - check host/port."));
    }
    lv_obj_scroll_to_view(lbl_domoticz_result, LV_ANIM_ON);
}

void open_domoticz(lv_event_t * e) {
    (void)e;
    /* A test that ended after its window closed: drop its result. One still
     * running shows its result here when it ends. */
    if (g_dz_test_done) { g_dz_test_done = 0; g_dz_test_busy = 0; }
    g_dz_test_again = 0;
    g_modal_wide = 1;                    /* the form uses the whole width (STYLEGUIDE section 9) */
    lv_obj_t * p = modal_open("Domoticz", 540);
    const int W = modal_form_w();
    int y = 70;

    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);          /* one row more than fits on a Toon 1 */
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);

    modal_add_enable(tr("Inschakelen", "Enable"), settings.enable_domoticz, on_domoticz_enabled_change, NULL);

    /* Blocks (STYLEGUIDE section 9): Verbinding (IP and port, two fields) next to Inloggen; the hidden-devices
     * option half width; the helper button at the left, the "do it" button green at the right. */
    ui_form_t f = ui_form_begin(p, 4, y, W);
    ui_form_cols(&f, 2);
    ui_form_t gc = ui_form_group_begin(&f, 1, tr("VERBINDING", "CONNECTION"));
    ui_form_ipport(&gc, 1, tr("IP-adres", "IP address"), tr("Poort", "Port"), &ta_domoticz_host, &ta_domoticz_port);
    ta_make_numeric(ta_domoticz_host);
    ta_make_numeric(ta_domoticz_port);
    {
        char hp[64], pt[16];
        ui_form_hostport_split(settings.domoticz_host, hp, sizeof hp, pt, sizeof pt);
        lv_textarea_set_text(ta_domoticz_host, hp);
        lv_textarea_set_text(ta_domoticz_port, pt);
    }
    ui_form_group_end(&gc);
    ui_form_t gl = ui_form_group_begin(&f, 1, tr("INLOGGEN (OPTIONEEL)", "LOGIN (OPTIONAL)"));
    ta_domoticz_user = ui_form_field(&gl, 1, tr("Gebruiker", "User"), 0);
    lv_textarea_set_text(ta_domoticz_user, settings.domoticz_user);
    ta_domoticz_pass = ui_form_field(&gl, 1, tr("Wachtwoord", "Password"), 0);
    lv_textarea_set_password_mode(ta_domoticz_pass, true);
    lv_textarea_set_text(ta_domoticz_pass, "");
    lv_textarea_set_placeholder_text(ta_domoticz_pass, settings.domoticz_pass[0]
        ? tr("ingesteld - leeg laten om te houden", "set - leave empty to keep") : "");
    ui_form_group_end(&gl);
    ui_form_switch(&f, 1, tr("Verborgen apparaten tonen", "Show hidden devices"),
                   settings.domoticz_show_hidden, on_domoticz_hidden_change, NULL);
    /* Domoticz hides a device whose name starts with '$'; this shows them too (domoticz.c, displayhidden=1) */
    ui_form_note(&f, tr("Apparaten waarvan de naam in Domoticz met een $ begint (daar verborgen).",
                        "Devices whose name starts with a $ in Domoticz (hidden there)."));
    ui_form_cols(&f, 1);
    ui_form_btn_t bt[2] = {
        { tr("Licht/zonwering", "View lights/blinds"), 240, on_domoticz_view_click, NULL, 0 },
        { tr("Opslaan + verbinden", "Save + connect"), 240, on_domoticz_apply_click, NULL, 0 },
    };
    ui_form_buttons(&f, bt, 2, NULL);
    y = ui_form_end(&f) - UI_FORM_GAP + 10;

    lbl_domoticz_result = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_domoticz_result, lv_color_hex(0xa8c4dc), 0);
    lv_obj_set_style_text_font(lbl_domoticz_result, SF(18), 0);
    lv_obj_set_width(lbl_domoticz_result, SX(W - 6));
    lv_label_set_long_mode(lbl_domoticz_result, LV_LABEL_LONG_WRAP);
    lv_obj_align(lbl_domoticz_result, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_label_set_text(lbl_domoticz_result, tr(
        "Stel de Domoticz-host in en kies Opslaan + verbinden.\n"
        "Tip: maak in Domoticz een gebruiker die alleen de apparaten deelt die je op de Toon wilt "
        "(Setup > Users > Set Devices) en vul die hier in. Ziet de Toon toch alle apparaten? "
        "Haal dan zijn adres weg bij Setup > Settings > Local Networks.",
        "Set the Domoticz host, then Save + connect.\n"
        "Tip: create a Domoticz user that only shares the devices you want on the Toon "
        "(Setup > Users > Set Devices) and enter it here. Does the Toon still see every device? "
        "Then remove its address under Setup > Settings > Local Networks."));
    modal_tick_fn = dz_tick;
    modal_timer = lv_timer_create(modal_timer_cb, 300, NULL);
}

/* Athom Homey Pro config (BACKLOG #28): host + API key + connection test.
 * The test (a full device fetch, up to ~20 s) runs on a worker thread; the
 * modal timer picks up the result and otherwise shows the live poller
 * status. */
void ft_lan_ip(char * out, size_t n);
static lv_obj_t * ta_homey_host = NULL;
static lv_obj_t * ta_homey_port = NULL;   /* the address is stored as one string (ip or ip:port); the screen shows two fields */
static lv_obj_t * ta_homey_key  = NULL;
static lv_obj_t * lbl_homey_result = NULL;
static lv_obj_t * lbl_homey_status = NULL;
static lv_obj_t * sw_homey = NULL;
/* What the fields showed when the modal opened. Save writes only fields
 * edited here, so a change made meanwhile via http://<toon>:10081/homey is
 * not overwritten by the values this modal still shows. */
static char homey_shown_host[sizeof settings.homey_host];
static char homey_shown_key[160];
static volatile int g_homey_test_busy = 0;
static volatile int g_homey_test_done = 0;
static volatile int g_homey_test_rc   = 0;
/* An error from the last test stays only while it is still true: it is
 * replaced once the poller connects, or when the address or key is changed
 * via the web page. */
static int g_homey_result_err = 0;
/* The address as stored: the IP field and the port field joined; and the other way round. */
static void homey_host_text(char * out, size_t n) {
    hp_join(ta_homey_host ? lv_textarea_get_text(ta_homey_host) : "",
            ta_homey_port ? lv_textarea_get_text(ta_homey_port) : "", out, n);
}
static void homey_host_set(const char * str) {
    char h[sizeof settings.homey_host], pt[16];
    hp_split(str, h, sizeof h, pt, sizeof pt);
    if (ta_homey_host) lv_textarea_set_text(ta_homey_host, h);
    if (ta_homey_port) lv_textarea_set_text(ta_homey_port, pt);
}
static const char * homey_hint(void) {
    return tr("Vul adres en API-sleutel in en kies Opslaan + testen.",
              "Enter the address and API key, then Save + test.");
}

static void * homey_test_thread(void * arg) {
    (void)arg;
    g_homey_test_rc = homey_probe();
    g_homey_test_done = 1;
    g_homey_test_busy = 0;
    return NULL;
}

static void homey_show_result(int rc) {
    if (!lbl_homey_result) return;
    g_homey_result_err = rc < 0;
    if (rc >= 0)
        lv_label_set_text_fmt(lbl_homey_result, tr("Verbonden - %d apparaten.", "Connected - %d devices."), rc);
    else if (rc == -HOMEY_ST_AUTH)
        lv_label_set_text(lbl_homey_result, tr("Fout: API-sleutel geweigerd (verkeerde sleutel of te weinig rechten).",
                                               "Error: API key rejected (wrong key or missing permissions)."));
    else if (rc == -HOMEY_ST_BADDATA)
        lv_label_set_text(lbl_homey_result, tr("Fout: onverwacht antwoord - is dit het adres van een Homey Pro?",
                                               "Error: unexpected answer - is this the address of a Homey Pro?"));
    else
        lv_label_set_text(lbl_homey_result, tr("Fout: geen verbinding - controleer het adres.",
                                               "Error: no connection - check the address."));
}

static void homey_tick(void) {
    /* Follow a change made via the web page, unless that field was edited here. */
    char shown_now[sizeof settings.homey_host];
    homey_host_text(shown_now, sizeof shown_now);
    if (ta_homey_host && strcmp(settings.homey_host, homey_shown_host) != 0 &&
        !strcmp(shown_now, homey_shown_host)) {
        snprintf(homey_shown_host, sizeof homey_shown_host, "%s", settings.homey_host);
        homey_host_set(homey_shown_host);
        if (lbl_homey_result && !g_homey_test_busy) { lv_label_set_text(lbl_homey_result, homey_hint()); g_homey_result_err = 0; }
    }
    if (ta_homey_key) {
        char cur[160];
        homey_get_key(cur, sizeof cur);
        if (strcmp(cur, homey_shown_key) != 0 &&
            !strcmp(lv_textarea_get_text(ta_homey_key), homey_shown_key)) {
            snprintf(homey_shown_key, sizeof homey_shown_key, "%s", cur);
            lv_textarea_set_text(ta_homey_key, cur);
            if (lbl_homey_result && !g_homey_test_busy) { lv_label_set_text(lbl_homey_result, homey_hint()); g_homey_result_err = 0; }
        }
    }
    if (g_homey_test_done) {
        g_homey_test_done = 0;
        homey_show_result(g_homey_test_rc);
    }
    if (!lbl_homey_status) return;
    if (!settings.enable_homey || !settings.homey_host[0]) {
        lv_label_set_text(lbl_homey_status, tr("Status: uit", "Status: off"));
        return;
    }
    int st = homey_state.status;
    long ago = homey_state.last_ok ? (long)time(NULL) - homey_state.last_ok : -1;
    if (st == HOMEY_ST_OK && g_homey_result_err && !g_homey_test_busy && lbl_homey_result) {
        lv_label_set_text(lbl_homey_result, tr("Verbonden.", "Connected."));
        g_homey_result_err = 0;
    }
    homey_lock();
    int nd = homey_state.ndev, nf = homey_state.nflow;
    homey_unlock();
    if (st == HOMEY_ST_OK)
        lv_label_set_text_fmt(lbl_homey_status, tr("Status: verbonden - %d apparaten, %d flows (%lds geleden bijgewerkt)",
                                                  "Status: connected - %d devices, %d flows (updated %lds ago)"),
                              nd, nf, ago < 0 ? 0 : ago);
    else if (st == HOMEY_ST_AUTH)
        lv_label_set_text(lbl_homey_status, tr("Status: API-sleutel geweigerd", "Status: API key rejected"));
    else if (st == HOMEY_ST_NOCONN)
        lv_label_set_text(lbl_homey_status, tr("Status: geen verbinding", "Status: no connection"));
    else if (st == HOMEY_ST_BADDATA)
        lv_label_set_text(lbl_homey_status, tr("Status: onverwacht antwoord", "Status: unexpected answer"));
    else
        lv_label_set_text(lbl_homey_status, tr("Status: verbinden...", "Status: connecting..."));
}

static void on_homey_enabled_change(lv_event_t * e) {
    settings.enable_homey = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
    if (settings.enable_homey && settings.homey_host[0]) homey_start();   /* once; reads the flag live */
    homey_tick();
}

static void on_homey_apply_click(lv_event_t * e) {
    (void)e;
    if (!lbl_homey_result) return;
    char h[sizeof settings.homey_host];
    homey_host_text(h, sizeof h);
    if (strcmp(h, homey_shown_host) != 0) {
        snprintf(settings.homey_host, sizeof settings.homey_host, "%s", h);
        snprintf(homey_shown_host, sizeof homey_shown_host, "%s", h);
    }
    const char * k = lv_textarea_get_text(ta_homey_key);
    if (k && k[0] && strcmp(k, homey_shown_key) != 0) {
        snprintf(homey_shown_key, sizeof homey_shown_key, "%s", k);
        if (homey_set_key(k) != 0) {
            lv_label_set_text(lbl_homey_result, tr("Fout: dit is geen geldige API-sleutel (alleen letters, cijfers en : . _ -).",
                                                   "Error: not a valid API key (letters, digits and : . _ - only)."));
            return;
        }
    }
    if (settings.homey_host[0]) {
        settings.enable_homey = 1;
        if (sw_homey) ui_page_switch_set(sw_homey, 1);
    }
    settings_save();
    if (!settings.homey_host[0]) {
        lv_label_set_text(lbl_homey_result, tr("Vul eerst het adres van de Homey in (ip of ip:poort).",
                                               "Enter the Homey address first (ip or ip:port)."));
        return;
    }
    { char cur[160]; homey_get_key(cur, sizeof cur);
      if (!cur[0]) {
          lv_label_set_text(lbl_homey_result, tr("Vul eerst de API-sleutel in.", "Enter the API key first."));
          return;
      } }
    homey_start();   /* starts the poller, or wakes it to use the new host/key */
    lv_label_set_text(lbl_homey_result, tr("Bezig met testen...", "Testing..."));
    g_homey_result_err = 0;
    if (g_homey_test_busy) return;   /* the running test re-tests if host/key changed */
    g_homey_test_busy = 1;
    pthread_t t;
    if (pthread_create(&t, NULL, homey_test_thread, NULL) == 0) pthread_detach(t);
    else { g_homey_test_busy = 0; lv_label_set_text(lbl_homey_result, tr("Test kon niet starten.", "Could not start the test.")); }
}

void open_homey(lv_event_t * e) {
    (void)e;
    g_homey_test_done = 0;   /* a test still running from a closed modal: drop its result */
    g_modal_wide = 1;                    /* the form uses the whole width (STYLEGUIDE section 9) */
    lv_obj_t * p = modal_open("Homey", 600);
    const int W = modal_form_w();
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);

    sw_homey = modal_add_enable(tr("Inschakelen", "Enable"), settings.enable_homey, on_homey_enabled_change, NULL);

    /* STYLEGUIDE section 9: blocks. The address (IP and port, two fields) next to the steps to make the API key. */
    ui_form_t f = ui_form_begin(p, 4, 70, W);
    ui_form_cols(&f, 2);
    ui_form_t g1 = ui_form_group_begin(&f, 1, "HOMEY");
    ui_form_ipport(&g1, 1, tr("IP-adres", "IP address"), tr("Poort", "Port"), &ta_homey_host, &ta_homey_port);
    ta_make_numeric(ta_homey_host);
    ta_make_numeric(ta_homey_port);
    snprintf(homey_shown_host, sizeof homey_shown_host, "%s", settings.homey_host);
    homey_host_set(settings.homey_host);
    /* the answer of the test and the live status of the poller, under the address (the block has the room):
     * created with their longest text so the block is high enough for three and two lines */
    g_homey_result_err = 0;
    lbl_homey_result = ui_form_note(&g1, tr("Fout: API-sleutel geweigerd (verkeerde sleutel of te weinig rechten).",
                                            "Error: API key rejected (wrong key or missing permissions)."));
    lv_label_set_text(lbl_homey_result, homey_hint());
    lbl_homey_status = ui_form_note(&g1, tr("Status: verbonden - 42 apparaten, 8 flows (3s geleden bijgewerkt)",
                                            "Status: connected - 42 devices, 8 flows (updated 3s ago)"));
    lv_label_set_text(lbl_homey_status, "");
    ui_form_group_end(&g1);
    ui_form_t g2 = ui_form_group_begin(&f, 1, tr("API-SLEUTEL MAKEN", "MAKE THE API KEY"));
    ta_homey_key = ui_form_field(&g2, 1, tr("Sleutel", "Key"), 0);
    lv_textarea_set_password_mode(ta_homey_key, true);
    lv_textarea_set_max_length(ta_homey_key, 159);
    lv_obj_set_scrollbar_mode(ta_homey_key, LV_SCROLLBAR_MODE_OFF);   /* ~110 masked chars overflow */
    lv_textarea_set_placeholder_text(ta_homey_key, "API key");
    homey_get_key(homey_shown_key, sizeof homey_shown_key);
    if (homey_shown_key[0]) lv_textarea_set_text(ta_homey_key, homey_shown_key);
    const char * steps[3] = {
        tr("Open de Homey web-app (my.homey.app).", "Open the Homey web app (my.homey.app)."),
        tr("Ga naar Instellingen > API-sleutels en maak een sleutel.", "Go to Settings > API keys and make a key."),
        tr("Geef de sleutel deze rechten: apparaten bekijken + bedienen, zones bekijken, flows bekijken + starten.",
           "Give the key these permissions: view + control devices, view zones, view + start flows."),
    };
    ui_form_steps(&g2, 1, steps, 3);
    {
        char ip[40], url[72];
        ft_lan_ip(ip, sizeof ip);
        snprintf(url, sizeof url, "http://%s:10081/homey", ip[0] ? ip : "<toon-ip>");
        ui_form_url(&g2, 1, tr("Plakken gaat makkelijker in een browser:", "Pasting is easier in a browser:"), url);
    }
    ui_form_group_end(&g2);
    ui_form_cols(&f, 1);
    ui_form_btn_t bt[1] = { { tr("Opslaan + testen", "Save + test"), 240, on_homey_apply_click, NULL, 0 } };
    ui_form_buttons(&f, bt, 1, NULL);
    ui_form_end(&f);

    homey_tick();
    modal_tick_fn = homey_tick;
    modal_timer = lv_timer_create(modal_timer_cb, 1000, NULL);
}

#ifdef SIM
/* sim test hooks: the fields of the Homey window */
lv_obj_t * settings_devices_sim_obj(int which) {
    switch (which) { case 0: return ta_homey_host; case 1: return ta_homey_port; case 2: return ta_homey_key;
                     case 3: return lbl_homey_result; case 4: return lbl_homey_status; }
    return NULL;
}
void settings_devices_sim_homey_host(char * out, size_t n) { homey_host_text(out, n); }
#endif

/* Philips Hue config & pairing modal */
static lv_obj_t * ta_hue_host = NULL;
static lv_obj_t * ta_hue_port = NULL;
static lv_obj_t * btn_hue_test = NULL;
static lv_obj_t * lbl_hue_token = NULL;
static lv_obj_t * lbl_hue_result = NULL;

/* The bridge address is stored as one string (ip or ip:port); the screen shows two fields. */
static void hue_host_from_fields(void) {
    if (!ta_hue_host) return;
    hp_join(lv_textarea_get_text(ta_hue_host), ta_hue_port ? lv_textarea_get_text(ta_hue_port) : "",
            settings.hue_host, sizeof settings.hue_host);
}
static void hue_result_color(uint32_t c) { if (lbl_hue_result) lv_obj_set_style_text_color(lbl_hue_result, lv_color_hex(c), 0); }

static void on_hue_enabled_change(lv_event_t * e) {
    settings.hue_enabled = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
    if (settings.hue_enabled) {
        extern int hue_start(void);
        hue_start();
    } else {
        extern void hue_stop(void);
        hue_stop();
    }
}

static void on_hue_view_click(lv_event_t * e) {
    (void)e;
    ui_push_owned(screen_hue_create());
}

/* Test and Pair talk to the bridge (4-5 s socket timeouts, longer when the
 * name does not resolve) on a worker thread; on the LVGL thread they froze the
 * screen meanwhile. One job at a time; the modal timer (hue_tick) shows the
 * result. busy belongs to the UI thread; the worker fills the result fields and
 * then sets done. */
enum { HUE_JOB_TEST, HUE_JOB_PAIR };
static int g_hue_job_busy = 0;
static volatile int g_hue_job_done = 0;
static int  g_hue_job_kind, g_hue_job_rc;
static char g_hue_job_host[sizeof settings.hue_host];
static char g_hue_job_user[sizeof settings.hue_user];
static char g_hue_job_token[64], g_hue_job_err[128];

static void * hue_job_thread(void * arg) {
    (void)arg;
    if (g_hue_job_kind == HUE_JOB_TEST) {
        g_hue_job_rc = hue_probe(g_hue_job_host, g_hue_job_user);
    } else {
        g_hue_job_token[0] = 0;
        g_hue_job_err[0] = 0;
        g_hue_job_rc = hue_pair(g_hue_job_host, g_hue_job_token, sizeof g_hue_job_token,
                                g_hue_job_err, sizeof g_hue_job_err);
    }
    __atomic_store_n(&g_hue_job_done, 1, __ATOMIC_RELEASE);
    return NULL;
}
static void hue_job_start(int kind) {
    hue_result_color(THEME_TEXT_DIM);
    g_hue_job_kind = kind;
    snprintf(g_hue_job_host, sizeof g_hue_job_host, "%s", settings.hue_host);
    snprintf(g_hue_job_user, sizeof g_hue_job_user, "%s", settings.hue_user);
    g_hue_job_busy = 1;
    pthread_t t;
    if (pthread_create(&t, NULL, hue_job_thread, NULL) == 0) pthread_detach(t);
    else hue_job_thread(NULL);   /* no thread (e.g. the web build): run inline, as before */
}

static void hue_show_test(int rc) {
    if (!lbl_hue_result) return;
    hue_result_color(rc >= 0 ? UI_OK : UI_BAD);
    if (rc >= 0) {
        lv_label_set_text_fmt(lbl_hue_result, tr("Verbonden - %d lampen gevonden", "Connected - %d lights found"), rc);
        extern int hue_start(void);
        hue_start();
    } else if (rc == -1) {
        lv_label_set_text(lbl_hue_result, tr("Fout: ongeldige token. Koppel opnieuw.", "Error: invalid token. Pair again."));
    } else {
        lv_label_set_text(lbl_hue_result, tr("Fout: bridge niet bereikbaar op dit IP.", "Error: bridge unreachable at this IP."));
    }
    lv_obj_scroll_to_view(lbl_hue_result, LV_ANIM_ON);
}

static void hue_show_pair(int rc, const char * token, const char * err) {
    hue_result_color(rc == 0 && token[0] ? UI_OK : rc == 1 ? UI_AMBER : UI_BAD);
    if (rc == 0 && token[0] && btn_hue_test) ui_form_enable(btn_hue_test, 1);   /* paired: Test is of use now */
    if (rc == 0 && token[0]) {
        /* the bridge whose token this is (the field may have been edited meanwhile) */
        snprintf(settings.hue_host, sizeof(settings.hue_host), "%s", g_hue_job_host);
        snprintf(settings.hue_user, sizeof(settings.hue_user), "%s", token);
        settings.hue_enabled = 1;
        settings_save();
        if (lbl_hue_token) {
            char trunc_u[20];
            snprintf(trunc_u, sizeof(trunc_u), "%.12s...", token);
            lv_label_set_text_fmt(lbl_hue_token, tr("Gekoppelde token: %s", "Paired token: %s"), trunc_u);
        }
        if (lbl_hue_result) lv_label_set_text(lbl_hue_result, tr("Succesvol gekoppeld met Hue Bridge!", "Successfully paired with Hue Bridge!"));
        extern int hue_start(void);
        hue_start();
    } else if (rc == 1) {
        if (lbl_hue_result) lv_label_set_text(lbl_hue_result, tr("Druk binnen 30 sec op de Hue bridge-knop en klik nogmaals!", "Press Hue bridge button within 30s and click again!"));
    } else {
        if (lbl_hue_result) lv_label_set_text_fmt(lbl_hue_result, tr("Koppelen mislukt: %s", "Pairing failed: %s"), err[0] ? err : tr("geen verbinding", "no connection"));
    }
    if (lbl_hue_result) lv_obj_scroll_to_view(lbl_hue_result, LV_ANIM_ON);
}

static void hue_tick(void) {
    if (!__atomic_load_n(&g_hue_job_done, __ATOMIC_ACQUIRE)) return;
    g_hue_job_done = 0;
    g_hue_job_busy = 0;
    if (g_hue_job_kind == HUE_JOB_TEST) hue_show_test(g_hue_job_rc);
    else hue_show_pair(g_hue_job_rc, g_hue_job_token, g_hue_job_err);
}

static void on_hue_test_click(lv_event_t * e) {
    (void)e;
    if (g_hue_job_busy) return;   /* the label already says what is running */
    hue_host_from_fields();
    settings_save();

    if (!lbl_hue_result) return;
    if (!settings.hue_host[0]) {
        lv_label_set_text(lbl_hue_result, tr("Vul eerst het IP-adres in.", "Enter IP address first."));
        return;
    }
    if (!settings.hue_user[0]) {
        lv_label_set_text(lbl_hue_result, tr("Nog niet gekoppeld. Druk op Koppelen.", "Not paired yet. Press Pair."));
        return;
    }

    lv_label_set_text(lbl_hue_result, tr("Bezig met testen...", "Testing..."));
    hue_job_start(HUE_JOB_TEST);
}

static void on_hue_pair_click(lv_event_t * e) {
    (void)e;
    if (g_hue_job_busy) return;   /* the label already says what is running */
    hue_host_from_fields();

    if (!settings.hue_host[0]) {
        if (lbl_hue_result) lv_label_set_text(lbl_hue_result, tr("Vul eerst het IP-adres in.", "Enter IP address first."));
        return;
    }

    if (lbl_hue_result) lv_label_set_text(lbl_hue_result, tr("Bezig met koppelen...", "Pairing..."));
    hue_job_start(HUE_JOB_PAIR);
}

void open_hue(lv_event_t * e) {
    (void)e;
    g_modal_wide = 1;                    /* the form uses the whole width (STYLEGUIDE section 9) */
    lv_obj_t * p = modal_open("Philips Hue", 560);
    const int W = modal_form_w();
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);

    modal_add_enable(tr("Inschakelen", "Enable"), settings.hue_enabled, on_hue_enabled_change, NULL);

    /* Blocks (STYLEGUIDE section 9): Bridge (IP and port) next to Koppeling (pairing status, the answer of
     * a test, how to pair). Helper buttons at the left, the "do it" button (Koppelen) green at the right;
     * Test verbinding is dimmed while there is no pairing to test. */
    ui_form_t f = ui_form_begin(p, 4, 70, W);
    ui_form_cols(&f, 2);
    ui_form_t g1 = ui_form_group_begin(&f, 1, tr("BRIDGE", "BRIDGE"));
    ui_form_ipport(&g1, 1, tr("IP-adres", "IP address"), tr("Poort", "Port"), &ta_hue_host, &ta_hue_port);
    ta_make_numeric(ta_hue_host);
    ta_make_numeric(ta_hue_port);
    {
        char hp[64], pt[16];
        hp_split(settings.hue_host, hp, sizeof hp, pt, sizeof pt);
        lv_textarea_set_text(ta_hue_host, hp);
        lv_textarea_set_text(ta_hue_port, pt);
        lv_textarea_set_placeholder_text(ta_hue_host, "192.168.1.50");
        lv_textarea_set_placeholder_text(ta_hue_port, "80");
    }
    ui_form_group_end(&g1);
    ui_form_t g2 = ui_form_group_begin(&f, 1, tr("KOPPELING", "PAIRING"));
    lbl_hue_token = ui_form_note(&g2, tr("Nog niet gekoppeld (geen API-token).", "Not paired yet (no API token)."));
    if (settings.hue_user[0]) {
        char trunc_u[20];
        snprintf(trunc_u, sizeof(trunc_u), "%.12s...", settings.hue_user);
        lv_label_set_text_fmt(lbl_hue_token, tr("Gekoppelde token: %s", "Paired token: %s"), trunc_u);
    }
    /* the hint first, then the answer of a test or of pairing under it (room for two lines) */
    ui_form_note(&g2, tr("Druk eerst op de knop op de bridge, daarna binnen 30 seconden op Koppelen.",
                         "First press the button on the bridge, then Pair within 30 seconds."));
    lbl_hue_result = ui_form_note(&g2, tr("Koppelen mislukt: geen verbinding met de bridge op dit adres.", "Pairing failed: no connection to the bridge at this address."));
    lv_label_set_text(lbl_hue_result, g_hue_job_busy ? tr("Bezig...", "Busy...") : "");
    ui_form_group_end(&g2);
    ui_form_cols(&f, 1);
    ui_form_btn_t bt[3] = {
        { tr("Bekijk lampen", "View lights"), 200, on_hue_view_click, NULL, 0 },
        { tr("Test verbinding", "Test connection"), 200, on_hue_test_click, NULL, 0 },
        { tr("Koppelen", "Pair"), 200, on_hue_pair_click, NULL, 0 },
    };
    lv_obj_t * out[3];
    ui_form_buttons(&f, bt, 3, out);
    btn_hue_test = out[1];
    if (!settings.hue_user[0]) ui_form_enable(btn_hue_test, 0);
    ui_form_end(&f);
    modal_tick_fn = hue_tick;
    modal_timer = lv_timer_create(modal_timer_cb, 300, NULL);
    hue_tick();   /* a job that ended while the window was closed: show it (and keep a pairing token) */
}

#ifdef SIM
/* sim test hooks: the fields and buttons of the Hue window */
lv_obj_t * settings_devices_sim_hue_obj(int which) {
    switch (which) { case 0: return ta_hue_host; case 1: return ta_hue_port; case 2: return btn_hue_test;
                     case 3: return lbl_hue_result; case 4: return lbl_hue_token; }
    return NULL;
}
void settings_devices_sim_hue_save(void) { hue_host_from_fields(); }
#endif

void open_ble(lv_event_t * e) {
    (void)e;
    ui_push_owned(screen_ble_create());
}

/* WiFi tile-tap: push the WiFi scan/connect/status screen. */
void open_wifi(lv_event_t * e) {
    (void)e;
    ui_push(screen_wifi_create());
}
