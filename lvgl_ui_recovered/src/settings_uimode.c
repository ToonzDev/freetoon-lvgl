/*
 * settings_uimode.c - Settings window "UI-modus": switch to the stock UI (qt-gui), to ReToon
 * and back, the boot picker and the qt-gui debug log. Moved out of screen_settings.c (#104);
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
/* ====================== UI mode modal =======================
 * Lets the user flip between freetoon-lvgl and the stock Eneco qt-gui,
 * and toggle the 10-second boot picker. Switching to qt-gui requires a
 * confirmation tap because it triggers an exit-and-respawn — the user
 * sees their UI vanish immediately.
 *
 * The mode is persisted in /mnt/data/ui_choice (consumed by
 * ui_launcher.sh on the next boot); the picker toggle lives in
 * toonui.cfg via settings.boot_picker_enabled.
 *
 * ReToon (platform.h): there is no qt-gui and no boot picker; the one
 * button is "Terug naar ReToon", which hands the screen back to ReToon's
 * own UI. Stock software with the ReToon app installed: a second button
 * "Naar ReToon" starts ReToon through that app (first checking that the
 * history can go along, hist_ready_for_retoon) and shows its progress. */
#define UI_CHOICE_PATH "/mnt/data/ui_choice"

static lv_obj_t * lbl_uimode_current;
static lv_obj_t * sw_uimode_picker;
static lv_obj_t * confirm_uimode = NULL;
static lv_obj_t * b_uimode_no = NULL;
static lv_obj_t * b_uimode_yes = NULL;
static lv_obj_t * lbl_uimode_body = NULL;
static lv_obj_t * sw_uimode_dbg = NULL;
static lv_obj_t * lbl_uimode_dbg = NULL;
static lv_obj_t * lbl_uimode_no = NULL;
static lv_obj_t * lbl_uimode_title = NULL;
/* What the confirm dialog does */
static int g_uimode_kind = UIM_QTGUI;
static lv_timer_t * g_retoon_timer = NULL;
static int g_retoon_wait = 0;            /* status polls without an answer */

static int read_ui_choice(void) {
    FILE * f = fopen(UI_CHOICE_PATH, "r");
    if (!f) return 0;   /* default: freetoon */
    char buf[32] = {0};
    if (fgets(buf, sizeof(buf), f)) {
        char * nl = strchr(buf, '\n'); if (nl) *nl = 0;
    }
    fclose(f);
    if (strcmp(buf, "qt-gui") == 0 || strcmp(buf, "qtgui") == 0 || strcmp(buf, "stock") == 0)
        return 1;
    return 0;
}

static void write_ui_choice(int qtgui) {
    FILE * f = fopen(UI_CHOICE_PATH, "w");
    if (!f) return;
    fprintf(f, "%s\n", qtgui ? "qt-gui" : "freetoon");
    fclose(f);
}

static void on_uimode_picker(lv_event_t * e) {
    settings.boot_picker_enabled =
        lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
}

static lv_timer_t * g_retoon_ready_timer;   /* "Naar ReToon" waiting for the statistics */
static int g_retoon_ready_tries;
static void uimode_confirm_dismiss(void) {
    if (g_retoon_timer) { lv_timer_del(g_retoon_timer); g_retoon_timer = NULL; }
    if (g_retoon_ready_timer) { lv_timer_del(g_retoon_ready_timer); g_retoon_ready_timer = NULL; }
    g_retoon_ready_tries = 0;
    if (confirm_uimode) { lv_obj_del_async(confirm_uimode); confirm_uimode = NULL; }
    b_uimode_no = NULL;
    b_uimode_yes = NULL;
    lbl_uimode_body = NULL;
    sw_uimode_dbg = NULL;
    lbl_uimode_dbg = NULL;
    lbl_uimode_no = NULL;
    lbl_uimode_title = NULL;
}

/* qt-gui debug logging: a marker file on the data partition (so it survives
 * freetoon updates) whose contents are the log path ui_launcher.sh redirects
 * stock-UI output to. Present = on, absent = off. Set from the switch in the
 * "Switch to qt-gui" dialog and applied when the user confirms. */
#define QTLOG_PATH   "/mnt/data/qtlog"
#define QTLOG_TARGET "/var/log/qt"
static int  g_qtgui_debug = 0;   /* dialog switch state */
static int qtlog_enabled(void) { FILE * f = fopen(QTLOG_PATH, "r"); if (f) { fclose(f); return 1; } return 0; }
static void qtlog_apply(int on) {
    if (on) { FILE * f = fopen(QTLOG_PATH, "w"); if (f) { fprintf(f, "%s\n", QTLOG_TARGET); fclose(f); } }
    else    { remove(QTLOG_PATH); }
}
static void on_qtgui_debug_toggle(lv_event_t * e) {
    g_qtgui_debug = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
}

/* The dialog's body as a message in colour; with show_close the left
 * button comes back as "Sluiten" (after an error the dialog stays). */
static void uimode_body(const char * text, uint32_t color, int show_close) {
    if (!lbl_uimode_body || !lv_obj_is_valid(lbl_uimode_body)) return;
    lv_label_set_text(lbl_uimode_body, text);
    lv_obj_set_style_text_color(lbl_uimode_body, lv_color_hex(color), 0);
    if (show_close && b_uimode_no) {
        lv_obj_clear_flag(b_uimode_no, LV_OBJ_FLAG_HIDDEN);
        if (lbl_uimode_no) lv_label_set_text(lbl_uimode_no, tr("Sluiten", "Close"));
    }
}

/* Stock -> ReToon: the ReToon app's progress (/tmp/retoon.status) until its
 * retoon.sh restarts the Toon. An error, or no word at all for a minute,
 * brings the Close button back. */
#define RETOON_POLL_MS    2000
#define RETOON_SILENT_MAX 30             /* polls: 60 s */
static void retoon_status_cb(lv_timer_t * t) {
    (void)t;
    if (!lbl_uimode_body || !lv_obj_is_valid(lbl_uimode_body)) {   /* the dialog went away */
        if (g_retoon_timer) { lv_timer_del(g_retoon_timer); g_retoon_timer = NULL; }
        return;
    }
    char state[32], text[200], line[300];
    int step, steps;
    if (!platform_retoon_status(state, sizeof state, &step, &steps, text, sizeof text)) {
        if (++g_retoon_wait == RETOON_SILENT_MAX) {
            uimode_body(tr("Geen antwoord van de ReToon-app. Probeer het later opnieuw, "
                           "of start ReToon vanuit de ReToon-app in de originele software.",
                           "No answer from the ReToon app. Try again later, or start "
                           "ReToon from the ReToon app in the original software."), 0xff8866, 1);
            lv_timer_del(g_retoon_timer);
            g_retoon_timer = NULL;
        }
        return;
    }
    g_retoon_wait = 0;
    if (steps > 0) snprintf(line, sizeof line, tr("Stap %d van %d: %s", "Step %d of %d: %s"), step, steps, text);
    else snprintf(line, sizeof line, "%s", text[0] ? text : state);
    if (!strcmp(state, "error")) {
        uimode_body(line, 0xff8866, 1);
        lv_timer_del(g_retoon_timer);
        g_retoon_timer = NULL;
    } else {
        uimode_body(line, 0xffcc66, 0);
    }
}

/* "Naar ReToon" while the statistics are still being prepared: the dialog
 * shows the progress and tries again by itself (user report 2026-12-10: a
 * "probeer het opnieuw" meant closing the dialog and tapping again). */
#define RETOON_READY_RETRY_MS 5000
#define RETOON_READY_MAX      180            /* retries: 15 minutes */
static lv_timer_t * g_retoon_ready_timer = NULL;
static int g_retoon_ready_tries = 0;
static void uimode_yes_to_retoon(void);
static void retoon_ready_retry_cb(lv_timer_t * t) {
    (void)t;
    if (!lbl_uimode_body || !lv_obj_is_valid(lbl_uimode_body)) {   /* the dialog went away */
        if (g_retoon_ready_timer) { lv_timer_del(g_retoon_ready_timer); g_retoon_ready_timer = NULL; }
        return;
    }
    uimode_yes_to_retoon();
}

static void uimode_yes_to_retoon(void) {
    /* The history has to be in FreeToon's own store before the Eneco
     * programs (hcb_rrd) are left behind; hist_ready_for_retoon() says why
     * not yet. */
    const char * why = hist_ready_for_retoon();
    if (why) {
        char msg[480];
        if (b_uimode_yes) lv_obj_add_flag(b_uimode_yes, LV_OBJ_FLAG_HIDDEN);
        if (hist_ready_transient() && g_retoon_ready_tries < RETOON_READY_MAX) {
            /* waiting helps: show it, keep "Annuleren", try again by itself */
            snprintf(msg, sizeof msg, "%s\n%s", why,
                     tr("FreeToon gaat vanzelf verder zodra dat klaar is.",
                        "FreeToon carries on by itself as soon as that is done."));
            uimode_body(msg, 0xffcc66, 0);
            if (g_retoon_ready_tries++ == 0)
                fprintf(stderr, "[uimode] ReToon waits for the statistics: %s\n", why);
            if (!g_retoon_ready_timer)
                g_retoon_ready_timer = lv_timer_create(retoon_ready_retry_cb, RETOON_READY_RETRY_MS, NULL);
            return;
        }
        if (g_retoon_ready_timer) { lv_timer_del(g_retoon_ready_timer); g_retoon_ready_timer = NULL; }
        g_retoon_ready_tries = 0;
        snprintf(msg, sizeof msg, "%s\n%s", tr("ReToon kan nog niet gestart worden:", "ReToon cannot be started yet:"), why);
        uimode_body(msg, 0xff8866, 1);
        fprintf(stderr, "[uimode] ReToon not started: %s\n", why);
        return;
    }
    if (g_retoon_ready_timer) { lv_timer_del(g_retoon_ready_timer); g_retoon_ready_timer = NULL; }
    if (g_retoon_ready_tries) fprintf(stderr, "[uimode] statistics ready after %d check(s): ReToon starts\n", g_retoon_ready_tries);
    g_retoon_ready_tries = 0;
    if (b_uimode_yes) lv_obj_add_flag(b_uimode_yes, LV_OBJ_FLAG_HIDDEN);
    if (b_uimode_no)  lv_obj_add_flag(b_uimode_no, LV_OBJ_FLAG_HIDDEN);
    settings_save();
    int src = platform_start_retoon();
    if (src == -3 || src == -4) {
        /* FreeToon's boot script for ReToon (or its Z-Wave driver) is not in
         * place: ReToon would come up with its own screen instead of FreeToon */
        uimode_body(src == -4
            ? tr("ReToon is niet gestart: de Z-Wave-driver van FreeToon ontbreekt.\n"
                 "Werk FreeToon eerst bij (Instellingen > Update) en probeer het opnieuw.",
                 "ReToon was not started: FreeToon's Z-Wave driver is missing.\n"
                 "Update FreeToon first (Settings > Update) and try again.")
            : tr("ReToon is niet gestart: het opstartscript van FreeToon voor ReToon kon niet "
                 "worden geplaatst.\nWerk FreeToon eerst bij (Instellingen > Update) en probeer het opnieuw.",
                 "ReToon was not started: FreeToon's start-up script for ReToon could not be "
                 "put in place.\nUpdate FreeToon first (Settings > Update) and try again."),
            0xff8866, 1);
        return;
    }
    if (src != 0) {
        uimode_body(tr("De ReToon-app kon niet gestart worden.", "Could not start the ReToon app."), 0xff8866, 1);
        return;
    }
    if (lbl_uimode_title) lv_label_set_text(lbl_uimode_title, tr("ReToon starten", "Starting ReToon"));
    uimode_body(tr("ReToon wordt gestart...\nDe Toon herstart vanzelf.",
                   "Starting ReToon...\nThe Toon restarts by itself."), 0xffcc66, 0);
    g_retoon_wait = 0;
    if (!g_retoon_timer) g_retoon_timer = lv_timer_create(retoon_status_cb, RETOON_POLL_MS, NULL);
}

/* Yes-tap. To ReToon / back to ReToon: see the branches. To qt-gui: flip
 * /mnt/data/ui_choice to qt-gui, take quby_bridge out, save settings, then
 * exit. ui_launcher.sh respawns toonui --bootpick, normally a warm restart
 * (no picker, only the "UI herstart" splash) and returns the qt-gui choice;
 * the launcher then exec's /qmf/sbin/qt-gui. */
void on_uimode_confirm_yes(lv_event_t * e) {
    (void)e;
    if (g_uimode_kind == UIM_TO_RETOON) { uimode_yes_to_retoon(); return; }
    if (g_uimode_kind == UIM_BACK_TO_RETOON) {
        /* No inittab, quby_bridge or qt-gui on ReToon: the boot script sees
         * the marker when toonui exits and starts ReToon's own UI. */
        if (b_uimode_no)  lv_obj_add_flag(b_uimode_no, LV_OBJ_FLAG_HIDDEN);
        if (b_uimode_yes) lv_obj_add_flag(b_uimode_yes, LV_OBJ_FLAG_HIDDEN);
        uimode_body(tr("Bezig met teruggaan naar ReToon...\nEven geduld.",
                       "Going back to ReToon...\nPlease wait."), 0xffcc66, 0);
        lv_refr_now(NULL);
        settings_save();
        uimode_confirm_dismiss();
#ifdef SIM
        fprintf(stderr, "[uimode] sim: would hand the screen back to ReToon now\n");
#else
        platform_exit_to_retoon();
#endif
        return;
    }
    if (b_uimode_no)    lv_obj_add_flag(b_uimode_no, LV_OBJ_FLAG_HIDDEN);
    if (b_uimode_yes)   lv_obj_add_flag(b_uimode_yes, LV_OBJ_FLAG_HIDDEN);
    if (sw_uimode_dbg)  lv_obj_add_flag(sw_uimode_dbg, LV_OBJ_FLAG_HIDDEN);
    if (lbl_uimode_dbg) lv_obj_add_flag(lbl_uimode_dbg, LV_OBJ_FLAG_HIDDEN);
    if (lbl_uimode_body) {
        lv_label_set_text(lbl_uimode_body, tr("Bezig met overschakelen naar qt-gui...\nEven geduld.",
                                              "Switching to qt-gui...\nPlease wait."));
        lv_obj_set_style_text_color(lbl_uimode_body, lv_color_hex(0xffcc66), 0);
    }
    lv_refr_now(NULL);

    qtlog_apply(g_qtgui_debug);          /* enable/disable stock-UI logging for this boot */
    write_ui_choice(1);

    /* Disable quby_bridge in /etc/inittab and kill/unmount so stock qt-gui
     * has exclusive ownership of the hardware keteladapter and UART /dev/ttymxc0 */
    if (access("/mnt/data/ot_mode_switch.sh", X_OK) == 0) {
        system("/mnt/data/ot_mode_switch.sh off >> /var/volatile/tmp/ot_mode_switch.log 2>&1");
    } else if (access("/mnt/data/inittab_edit.sh", X_OK) == 0) {
        system("/mnt/data/inittab_edit.sh drop qbri 2>/dev/null");
        /* killall, not pkill (missing on Toon 1). After dropping the PTY
         * mount, restart happ_thermstat so it reopens the real UART
         * instead of staying on the dead PTY (no heating until reboot). */
        system("killall -9 quby_bridge 2>/dev/null; "
               "if grep -q ' /dev/ttymxc0 ' /proc/mounts 2>/dev/null; then "
               "sleep 1; umount -l /dev/ttymxc0 2>/dev/null; sleep 1; "
               "killall -9 happ_thermstat 2>/dev/null; fi; true");
    } else {
        system("cp -p /etc/inittab /etc/inittab.bak 2>/dev/null; "
               "grep -v '^qbri:' /etc/inittab > /etc/inittab.new 2>/dev/null || true; "
               "if [ -s /etc/inittab.new ] && [ $(wc -l < /etc/inittab.new 2>/dev/null || echo 0) -ge 15 ]; then "
               "  sync; mv -f /etc/inittab.new /etc/inittab && sync && (kill -HUP 1 2>/dev/null || telinit q 2>/dev/null || true); "
               "else rm -f /etc/inittab.new 2>/dev/null; fi");
        /* killall, not pkill (missing on Toon 1). After dropping the PTY
         * mount, restart happ_thermstat so it reopens the real UART
         * instead of staying on the dead PTY (no heating until reboot). */
        system("killall -9 quby_bridge 2>/dev/null; "
               "if grep -q ' /dev/ttymxc0 ' /proc/mounts 2>/dev/null; then "
               "sleep 1; umount -l /dev/ttymxc0 2>/dev/null; sleep 1; "
               "killall -9 happ_thermstat 2>/dev/null; fi; true");
    }
    snprintf(settings.ot_bridge_mode, sizeof(settings.ot_bridge_mode), "off");

    settings_save();
    uimode_confirm_dismiss();
    /* Give the LVGL frame a beat to flush the dismissal animation, then
     * bail. Init respawns us via the launcher within ~1 s. */
    fprintf(stderr, "[uimode] switching to qt-gui (quby_bridge disabled in inittab) — exiting\n");
    fflush(NULL);
    _exit(0);
}

static void on_uimode_confirm_no(lv_event_t * e) {
    (void)e;
    uimode_confirm_dismiss();
}

void uimode_dialog_open(int kind) {
    g_uimode_kind = kind;
    int qt = kind == UIM_QTGUI;      /* only qt-gui has the logging switch */
    /* Layered modal — same shape as the boiler-type confirm dialog so the
     * UX matches. Red border + warning tone since flipping out of
     * freetoon mid-session is disruptive. */
    confirm_uimode = lv_obj_create(cur_modal);
    lv_obj_remove_style_all(confirm_uimode);
    lv_obj_set_size(confirm_uimode, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(confirm_uimode, 0, 0);
    lv_obj_set_style_bg_color(confirm_uimode, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(confirm_uimode, LV_OPA_70, 0);
    lv_obj_clear_flag(confirm_uimode, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(confirm_uimode, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t * dlg = lv_obj_create(confirm_uimode);
    lv_obj_set_size(dlg, SX(760), SY(380));
    lv_obj_center(dlg);
    lv_obj_set_style_bg_color(dlg, lv_color_hex(0x2a1c1c), 0);
    lv_obj_set_style_border_color(dlg, lv_color_hex(0xcc5544), 0);
    lv_obj_set_style_border_width(dlg, 2, 0);
    lv_obj_set_style_radius(dlg, 16, 0);
    lv_obj_set_style_pad_all(dlg, 24, 0);
    lv_obj_clear_flag(dlg, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(dlg, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t * dt = lbl_uimode_title = lv_label_create(dlg);
    lv_obj_set_style_text_font(dt, SF(28), 0);
    lv_obj_set_style_text_color(dt, lv_color_hex(0xffcc66), 0);
    lv_label_set_text(dt, kind == UIM_BACK_TO_RETOON ? tr("Terug naar ReToon?", "Back to ReToon?")
                        : kind == UIM_TO_RETOON ? tr("Overschakelen naar ReToon?", "Switch to ReToon?")
                        : tr("Overschakelen naar standaard qt-gui?", "Switch to stock qt-gui?"));
    lv_obj_align(dt, LV_ALIGN_TOP_LEFT, 0, 0);

    lbl_uimode_body = lv_label_create(dlg);
    lv_obj_set_style_text_font(lbl_uimode_body, SF(18), 0);
    lv_obj_set_style_text_color(lbl_uimode_body, lv_color_hex(0xddddee), 0);
    lv_label_set_long_mode(lbl_uimode_body, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(lbl_uimode_body, SX(712));
    if (kind == UIM_BACK_TO_RETOON) lv_label_set_text(lbl_uimode_body,
        tr("FreeToon sluit af en het scherm van ReToon neemt het over. ReToon "
           "blijft de ketel regelen. Terug naar FreeToon: herstart de Toon.",
           "FreeToon exits and ReToon's own screen takes over. ReToon keeps "
           "driving the boiler. Back to FreeToon: restart the Toon."));
    else if (kind == UIM_TO_RETOON) lv_label_set_text(lbl_uimode_body,
        tr("FreeToon vraagt de ReToon-app om ReToon te starten. De app controleert "
           "ReToon of installeert de nieuwste versie (de eerste keer duurt dat enkele "
           "minuten) en herstart daarna de Toon. Terug naar de originele software: "
           "herstart de Toon, tenzij 'Altijd ReToon starten' aan staat in ReToon.",
           "FreeToon asks the ReToon app to start ReToon. The app checks ReToon or "
           "installs the newest version (the first time this takes a few minutes) and "
           "then restarts the Toon. Back to the original software: restart the Toon, "
           "unless 'Always start ReToon' is switched on in ReToon."));
    else lv_label_set_text(lbl_uimode_body,
        tr("De freetoon-UI sluit af en de originele Eneco-UI neemt het "
           "daarna over. Onze hulpbruggen (p1bridge, "
           "quby_bridge) gaan inactief zodat de standaard meteradapter / "
           "keteladapter de leiding houden. Om terug te komen, tik op de "
           "freetoon-knop in de bootkiezer (of houd rechtsboven 10 s "
           "ingedrukt tijdens het opstarten van qt-gui).",
           "The freetoon UI will exit and the original Eneco UI takes "
           "over afterwards. Our companion bridges (p1bridge, "
           "quby_bridge) go idle so stock meteradapter / keteladapter "
           "remain in charge. To come back, tap the freetoon button in "
           "the boot picker (or hold the touch top-right for 10 s during "
           "the qt-gui boot)."));
    lv_obj_align(lbl_uimode_body, LV_ALIGN_TOP_LEFT, 0, SY(56));

    /* Developer aid: capture stock qt-gui output to /var/log/qt for this boot.
     * Persists via /mnt/data/qtlog (read by ui_launcher.sh), so it isn't wiped
     * by a freetoon update. Off by default. */
    g_qtgui_debug = qtlog_enabled();
    lbl_uimode_dbg = lv_label_create(dlg);
    lv_obj_set_style_text_font(lbl_uimode_dbg, SF(18), 0);
    lv_obj_set_style_text_color(lbl_uimode_dbg, lv_color_hex(0xffcc66), 0);
    lv_label_set_text(lbl_uimode_dbg, tr("qt-gui debug-logging (/var/log/qt)",
                                         "qt-gui debug logging (/var/log/qt)"));
    lv_obj_align(lbl_uimode_dbg, LV_ALIGN_BOTTOM_LEFT, 0, SY(-84));
    sw_uimode_dbg = lv_switch_create(dlg);
    lv_obj_set_size(sw_uimode_dbg, SX(84), SY(42));
    lv_obj_align(sw_uimode_dbg, LV_ALIGN_BOTTOM_RIGHT, 0, SY(-80));
    if (g_qtgui_debug) lv_obj_add_state(sw_uimode_dbg, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw_uimode_dbg, on_qtgui_debug_toggle, LV_EVENT_VALUE_CHANGED, NULL);
    if (!qt) {                      /* qt-gui logging means nothing for ReToon */
        lv_obj_add_flag(lbl_uimode_dbg, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(sw_uimode_dbg, LV_OBJ_FLAG_HIDDEN);
    }

    b_uimode_no = lv_btn_create(dlg);
    lv_obj_set_size(b_uimode_no, SX(220), SY(64));
    lv_obj_align(b_uimode_no, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_bg_color(b_uimode_no, lv_color_hex(0x44556a), 0);
    lv_obj_set_style_radius(b_uimode_no, 12, 0);
    lv_obj_add_event_cb(b_uimode_no, on_uimode_confirm_no, LV_EVENT_CLICKED, NULL);
    lbl_uimode_no = lv_label_create(b_uimode_no);
    lv_label_set_text(lbl_uimode_no, tr("Annuleren", "Cancel"));
    lv_obj_set_style_text_font(lbl_uimode_no, SF(22), 0);
    lv_obj_center(lbl_uimode_no);

    b_uimode_yes = lv_btn_create(dlg);
    lv_obj_set_size(b_uimode_yes, SX(300), SY(64));
    lv_obj_align(b_uimode_yes, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_set_style_bg_color(b_uimode_yes, lv_color_hex(qt ? 0xcc5544 : 0x2a6a9a), 0);
    lv_obj_set_style_radius(b_uimode_yes, 12, 0);
    lv_obj_add_event_cb(b_uimode_yes, on_uimode_confirm_yes, LV_EVENT_CLICKED, NULL);
    lv_obj_t * b_yes_l = lv_label_create(b_uimode_yes);
    lv_label_set_text(b_yes_l, qt ? tr("Naar qt-gui", "Switch to qt-gui") : tr("Naar ReToon", "To ReToon"));
    lv_obj_set_style_text_font(b_yes_l, SF(22), 0);
    lv_obj_center(b_yes_l);
}

static void on_uimode_to_qtgui(lv_event_t * e)     { (void)e; uimode_dialog_open(UIM_QTGUI); }
static void on_uimode_to_retoon(lv_event_t * e)    { (void)e; uimode_dialog_open(UIM_TO_RETOON); }
static void on_uimode_back_retoon(lv_event_t * e)  { (void)e; uimode_dialog_open(UIM_BACK_TO_RETOON); }

/* A full-width action button in the UI-mode panel, at design y. */
static void uimode_button(lv_obj_t * p, int y, const char * text, uint32_t bg, lv_event_cb_t cb) {
    lv_obj_t * b = lv_btn_create(p);
    lv_obj_set_size(b, SX(800), SY(64));
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, SF(22), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(0xffffff), 0);
    lv_obj_center(l);
}

void open_uimode_modal(lv_event_t * e) {
    (void)e;
    int rt  = platform_is_retoon();
    int app = !rt && platform_retoon_app_available();   /* stock + the ReToon app */
    lv_obj_t * p = modal_open(tr("UI-modus", "UI mode"), rt ? 356 : app ? 524 : 440);
    int y = 70;

    lv_obj_t * r;

    r = panel_row(p, y, tr("Huidige UI", "Current UI"), &lbl_uimode_current);
    lv_label_set_text(lbl_uimode_current,
        rt ? tr("FreeToon op ReToon", "FreeToon on ReToon")
           : read_ui_choice() ? tr("standaard qt-gui", "stock qt-gui") : "freetoon-lvgl");
    y += 84;

    if (!rt) {          /* the boot picker is part of the stock ui_launcher.sh */
        r = panel_row(p, y, tr("Bootkiezer (10 s bij opstarten)", "Boot picker (10 s at boot)"), NULL);
        sw_uimode_picker = row_switch(r, settings.boot_picker_enabled, on_uimode_picker);
        y += 84;
    }

    /* The switch buttons. They live below the rows because tapping one
     * fires a disruptive action (each asks first) — keep them visually
     * distinct from the benign panel rows. */
    if (rt) {
        uimode_button(p, y, tr("Terug naar ReToon...", "Back to ReToon..."), 0x2a4a6a, on_uimode_back_retoon);
    } else {
        uimode_button(p, y, tr("Naar standaard qt-gui...", "Switch to stock qt-gui..."), 0x6a3a2a, on_uimode_to_qtgui);
        y += 84;
        if (app) uimode_button(p, y, tr("Naar ReToon...", "Switch to ReToon..."), 0x2a4a6a, on_uimode_to_retoon);
    }
}
