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
#include "ui_form.h"
#include "ui_style.h"
#include "ui_thumbs.h"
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
 * own UI. On the original software a second button "Naar FreeToon op
 * ReToon" shows an information screen (beta; what it brings on this Toon),
 * then the confirm dialog; that checks the history can go along
 * (hist_ready_for_retoon), places FreeToon's boot script and starts ReToon's
 * installer (platform_start_retoon), and shows its progress. */
#define UI_CHOICE_PATH "/mnt/data/ui_choice"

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
/* The X of the window closes it with the popup in it: forget the popup and stop its timers. */
static void on_confirm_uimode_delete(lv_event_t * e) {
    if (lv_event_get_target(e) != confirm_uimode) return;
    confirm_uimode = NULL;
    uimode_confirm_dismiss();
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

/* Stock -> ReToon: the installer's progress (/tmp/retoon.status) until
 * ReToon's retoon.sh restarts the Toon. An error, or no word at all for a minute,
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
            uimode_body(tr("Geen antwoord van het installatieprogramma van ReToon. Probeer het "
                           "later opnieuw (log: /var/volatile/tmp/toonui_retoon.log).",
                           "No answer from ReToon's installer. Try again later "
                           "(log: /var/volatile/tmp/toonui_retoon.log)."), 0xff8866, 1);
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
        char msg[800];   /* hist_ready_for_retoon can name the series that failed */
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
    /* a client stays a client on ReToon (platform_retoon_startup reads this file) */
    if (settings.client_mode) {
#ifdef SIM
        fprintf(stderr, "[uimode] sim: would create %s\n", PLATFORM_RETOON_CLIENT_FLAG);
#else
        FILE * cf = fopen(PLATFORM_RETOON_CLIENT_FLAG, "w");
        if (cf) fclose(cf);
        fprintf(stderr, "[uimode] client of %s: %s written, stays a client on ReToon\n",
                settings.master_host, PLATFORM_RETOON_CLIENT_FLAG);
#endif
    }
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
        uimode_body(tr("Het installatieprogramma van ReToon kon niet gestart worden.",
                       "Could not start ReToon's installer."), 0xff8866, 1);
        return;
    }
    if (lbl_uimode_title) lv_label_set_text(lbl_uimode_title, tr("ReToon installeren", "Installing ReToon"));
    uimode_body(tr("Bezig met installeren van ReToon...\nDe Toon herstart vanzelf. Haal de stroom er niet af.",
                   "Installing ReToon...\nThe Toon restarts by itself. Do not unplug it."), 0xffcc66, 0);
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
#ifdef SIM
    {   /* sim `closetest` taps at random: never edit inittab or kill processes, only count it as a restart */
        extern int sim_no_restart, sim_restarts;
        if (sim_no_restart) { sim_restarts++; uimode_confirm_dismiss(); return; }
    }
#endif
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
    lv_obj_add_event_cb(confirm_uimode, on_confirm_uimode_delete, LV_EVENT_DELETE, NULL);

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
                        : kind == UIM_TO_RETOON ? tr("ReToon installeren?", "Install ReToon?")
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
        tr("FreeToon haalt het installatieprogramma van ReToon op en installeert de "
           "nieuwste ReToon (de eerste keer duurt dat enkele minuten). Daarna herstart de "
           "Toon en start FreeToon op ReToon. Haal in die tijd de stroom er niet af.",
           "FreeToon fetches ReToon's installer and installs the newest ReToon (the first "
           "time this takes a few minutes). Then the Toon restarts and FreeToon starts on "
           "ReToon. Do not unplug the Toon meanwhile."));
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
    lv_label_set_text(b_yes_l, qt ? tr("Naar qt-gui", "Switch to qt-gui")
                             : kind == UIM_TO_RETOON ? tr("Installeren", "Install") : tr("Naar ReToon", "To ReToon"));
    lv_obj_set_style_text_font(b_yes_l, SF(22), 0);
    lv_obj_center(b_yes_l);
    ui_page_raise_header(cur_modal);    /* the X of the window still closes it (STYLEGUIDE "The X always closes") */
}

/* ---- "Naar FreeToon op ReToon": the information screen first ----
 * What ReToon is, that it is a beta, what it brings on this Toon and what
 * not. "Verder" leads to the confirm dialog (UIM_TO_RETOON), which does the
 * history check and starts the installer. A client Toon stays a client:
 * the confirm step writes PLATFORM_RETOON_CLIENT_FLAG first (without it
 * ReToon's start would make it its own thermostat). */
static lv_obj_t * g_rtinfo = NULL;

static void rtinfo_close(void) {
    /* the settings window may have gone (and the screen with it) */
    if (g_rtinfo && lv_obj_is_valid(g_rtinfo)) lv_obj_del_async(g_rtinfo);
    g_rtinfo = NULL;
}
static void on_rtinfo_cancel(lv_event_t * e) { (void)e; rtinfo_close(); }
static void on_rtinfo_next(lv_event_t * e) {
    (void)e;
    rtinfo_close();
    uimode_dialog_open(UIM_TO_RETOON);
}

static const char * rtinfo_text(void) {
#ifdef TOON1
    return tr(
        "Dit is een betafunctie, getest op een beperkt aantal Toons.\n\n"
        "Wat er gebeurt: FreeToon installeert ReToon, de nieuwe kernel en UI voor de Toon van "
        "TheHogNL (ToonSoftwareCollective), naast de originele Eneco-software, en herstart. "
        "Daarna draait FreeToon op ReToon, zonder Eneco-programma's: ReToon regelt de "
        "ketel, FreeToon de statistieken en Z-Wave. Je instellingen en geschiedenis worden "
        "naar FreeToon overgezet.\n\n"
        "Op een Toon 1: er is geen speaker en geen Bluetooth. Het enige voordeel is een "
        "kleine snelheidswinst: FreeToon gebruikt ongeveer 15% minder processortijd dan op "
        "de originele software. ReToon schrijft zijn eigen kernel in het flashgeheugen; de "
        "originele kernel wordt eerst apart bewaard. Er is ongeveer 15 MB vrije ruimte nodig.\n\n"
        "Goed om te weten:\n"
        "- Na de installatie staat de verwarming in ReToon uit. FreeToon laat dat zien, met "
        "een knop om hem aan te zetten. Controleer daarna of de ketel echt verwarmt.\n"
        "- ReToon heeft een eigen thermostaatregeling, die zelf leert hoe snel je huis "
        "opwarmt. De eerste dagen kan je huis daardoor wat te vroeg of te laat op "
        "temperatuur zijn.\n"
        "- Statistieken: op ReToon houdt FreeToon ze zelf bij. Ga je terug naar de originele "
        "software, dan zet FreeToon de periode op ReToon ook in de statistieken van Eneco, "
        "zodat ook de Eneco-interface (qt-gui) alles toont.\n"
        "- De eerste keer duurt het enkele minuten en is internet nodig. Haal in die tijd de "
        "stroom er niet af.\n\n"
        "Terug naar de originele software met FreeToon: herstart de Toon (zolang 'Always "
        "start ReToon' in de webinterface van ReToon uit staat; dat is standaard zo).",
        "This is a beta function, tested on a limited number of Toons.\n\n"
        "What happens: FreeToon installs ReToon, the new kernel and UI for the Toon by TheHogNL "
        "(ToonSoftwareCollective), next to the original Eneco software, and restarts. "
        "FreeToon then runs on ReToon, without Eneco programs: ReToon drives the boiler, "
        "FreeToon keeps the statistics and Z-Wave. Your settings and history are copied over "
        "into FreeToon.\n\n"
        "On a Toon 1: there is no speaker and no Bluetooth. The only benefit is a small "
        "performance gain: FreeToon uses about 15% less CPU time than on the original "
        "software. ReToon writes its own kernel to the flash memory; the original kernel "
        "is kept aside first. About 15 MB of free space is needed.\n\n"
        "Good to know:\n"
        "- After the installation the heating is off in ReToon. FreeToon shows this, with a "
        "button to switch it on. Then check that the boiler really heats.\n"
        "- ReToon has its own thermostat control, which learns by itself how fast your "
        "home heats up. In the first days your home may therefore reach its temperature "
        "a little early or late.\n"
        "- Statistics: on ReToon FreeToon keeps them itself. If you go back to the original "
        "software, FreeToon also puts the ReToon period into the Eneco statistics, so the "
        "Eneco interface (qt-gui) shows everything too.\n"
        "- The first time takes a few minutes and needs the internet. Do not unplug the Toon "
        "meanwhile.\n\n"
        "Back to the original software with FreeToon: restart the Toon (as long as 'Always "
        "start ReToon' is off in ReToon's web interface, which it is by default).");
#else
    return tr(
        "Dit is een betafunctie, getest op een beperkt aantal Toons.\n\n"
        "Wat er gebeurt: FreeToon installeert ReToon, de nieuwe kernel en UI voor de Toon van "
        "TheHogNL (ToonSoftwareCollective), naast de originele Eneco-software, en herstart. "
        "Daarna draait FreeToon op ReToon, zonder Eneco-programma's: ReToon regelt de "
        "ketel, FreeToon de statistieken en Z-Wave. Je instellingen en geschiedenis worden "
        "naar FreeToon overgezet.\n\n"
        "Op een Toon 2 is dit veilig te gebruiken: de originele software blijft onaangeroerd "
        "op zijn eigen partitie staan. Alleen op ReToon kan FreeToon de kleine speaker van de "
        "Toon 2 gebruiken (meldingsgeluiden) en Bluetooth-sensoren koppelen.\n\n"
        "Goed om te weten:\n"
        "- Na de installatie staat de verwarming in ReToon uit. FreeToon laat dat zien, met "
        "een knop om hem aan te zetten. Controleer daarna of de ketel echt verwarmt.\n"
        "- ReToon heeft een eigen thermostaatregeling, die zelf leert hoe snel je huis "
        "opwarmt. De eerste dagen kan je huis daardoor wat te vroeg of te laat op "
        "temperatuur zijn.\n"
        "- Statistieken: op ReToon houdt FreeToon ze zelf bij. Ga je terug naar de originele "
        "software, dan zet FreeToon de periode op ReToon ook in de statistieken van Eneco, "
        "zodat ook de Eneco-interface (qt-gui) alles toont.\n"
        "- De eerste keer duurt het enkele minuten en is internet nodig. Haal in die tijd de "
        "stroom er niet af.\n\n"
        "Terug naar de originele software met FreeToon: herstart de Toon (zolang 'Always "
        "start ReToon' in de webinterface van ReToon uit staat; dat is standaard zo).",
        "This is a beta function, tested on a limited number of Toons.\n\n"
        "What happens: FreeToon installs ReToon, the new kernel and UI for the Toon by TheHogNL "
        "(ToonSoftwareCollective), next to the original Eneco software, and restarts. "
        "FreeToon then runs on ReToon, without Eneco programs: ReToon drives the boiler, "
        "FreeToon keeps the statistics and Z-Wave. Your settings and history are copied over "
        "into FreeToon.\n\n"
        "On a Toon 2 this is safe to use: the original software stays untouched on its own "
        "partition. Only on ReToon can FreeToon use the Toon 2's small speaker "
        "(notification sounds) and connect Bluetooth sensors.\n\n"
        "Good to know:\n"
        "- After the installation the heating is off in ReToon. FreeToon shows this, with a "
        "button to switch it on. Then check that the boiler really heats.\n"
        "- ReToon has its own thermostat control, which learns by itself how fast your "
        "home heats up. In the first days your home may therefore reach its temperature "
        "a little early or late.\n"
        "- Statistics: on ReToon FreeToon keeps them itself. If you go back to the original "
        "software, FreeToon also puts the ReToon period into the Eneco statistics, so the "
        "Eneco interface (qt-gui) shows everything too.\n"
        "- The first time takes a few minutes and needs the internet. Do not unplug the Toon "
        "meanwhile.\n\n"
        "Back to the original software with FreeToon: restart the Toon (as long as 'Always "
        "start ReToon' is off in ReToon's web interface, which it is by default).");
#endif
}

static void dlg_button(lv_obj_t * dlg, lv_align_t al, int w, uint32_t bg, const char * text, lv_event_cb_t cb) {
    lv_obj_t * b = lv_btn_create(dlg);
    lv_obj_set_size(b, SX(w), SY(64));
    lv_obj_align(b, al, 0, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, SF(22), 0);
    lv_obj_center(l);
}

void uimode_retoon_info_open(void) {
    rtinfo_close();
    g_rtinfo = lv_obj_create(cur_modal);
    lv_obj_remove_style_all(g_rtinfo);
    lv_obj_set_size(g_rtinfo, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(g_rtinfo, 0, 0);
    lv_obj_set_style_bg_color(g_rtinfo, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_rtinfo, LV_OPA_70, 0);
    lv_obj_clear_flag(g_rtinfo, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_rtinfo, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t * dlg = lv_obj_create(g_rtinfo);
    lv_obj_set_size(dlg, SX(940), SY(560));
    lv_obj_center(dlg);
    lv_obj_set_style_bg_color(dlg, lv_color_hex(0x1c2230), 0);
    lv_obj_set_style_border_color(dlg, lv_color_hex(0x4a7aaa), 0);
    lv_obj_set_style_border_width(dlg, 2, 0);
    lv_obj_set_style_radius(dlg, 16, 0);
    lv_obj_set_style_pad_all(dlg, 20, 0);
    lv_obj_clear_flag(dlg, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * t = lv_label_create(dlg);
    lv_obj_set_style_text_font(t, SF(28), 0);
    lv_obj_set_style_text_color(t, lv_color_hex(0xffcc66), 0);
    lv_label_set_text(t, tr("FreeToon op ReToon (beta)", "FreeToon on ReToon (beta)"));
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);

    /* the text scrolls between the title and the buttons */
    lv_obj_t * box = lv_obj_create(dlg);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, SX(900), SY(560) - 40 - SY(44) - SY(64) - SY(16));
    lv_obj_align(box, LV_ALIGN_TOP_LEFT, 0, SY(44));
    lv_obj_set_scroll_dir(box, LV_DIR_VER);
    /* a clear scrollbar, always shown: the text is longer than the box */
    lv_obj_set_scrollbar_mode(box, LV_SCROLLBAR_MODE_ON);
    lv_obj_set_style_width(box, 8, LV_PART_SCROLLBAR);
    lv_obj_set_style_radius(box, 4, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_color(box, lv_color_hex(0x8fb4dd), LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, LV_PART_SCROLLBAR);
    lv_obj_set_style_pad_right(box, 2, LV_PART_SCROLLBAR);
    lv_obj_t * body = lv_label_create(box);
    lv_obj_set_style_text_font(body, SF(18), 0);
    lv_obj_set_style_text_color(body, lv_color_hex(0xddddee), 0);
    lv_label_set_long_mode(body, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(body, SX(880));
    lv_label_set_text(body, rtinfo_text());

    dlg_button(dlg, LV_ALIGN_BOTTOM_LEFT, 220, 0x44556a, tr("Annuleren", "Cancel"), on_rtinfo_cancel);
    dlg_button(dlg, LV_ALIGN_BOTTOM_RIGHT, 300, 0x2a6a9a, tr("Verder", "Continue"), on_rtinfo_next);
}

/* ---- Stijl en besturingssysteem ----
 * Three screens to choose from: Tegel-stijl and Oude Toon-stijl (both FreeToon: the home screen with tiles, or with the light
 * cards of the old Toon) and the original Eneco screen (qt-gui; on ReToon: the ReToon screen). The operating system under the
 * screen is a separate choice: Eneco (original) or ReToon (beta). The style choice used to live in the Scherm window. */

/* The home screen style: tiles (freetoon) or the old Toon look; both are freetoon. */
void ui_style_apply_settings(int stock) {
    if (stock) {
        if (settings.home_theme != 1) settings.ui_theme_before_stock = settings.ui_theme;   /* put back on the way back */
        settings.home_theme = 1;
        settings.ui_theme = UI_THEME_LIGHT;          /* the old look is light */
        settings.home_light_mode = 1;
    } else {
        settings.home_theme = 0;
        if (settings.ui_theme_before_stock >= 0) {
            settings.ui_theme = settings.ui_theme_before_stock;
            settings.home_light_mode = (settings.ui_theme == UI_THEME_LIGHT);
        }
        settings.ui_theme_before_stock = -1;
    }
}
static void style_switch(int stock) {
    ui_style_apply_settings(stock);
    settings_save();
    screen_settings_close_modals();
    scr_light_mode = -1;
    ui_apply_home_theme();                           /* swap the home screens ... */
    ui_refresh_theme();                              /* ... in the colours of the theme now set */
    ui_go_home();                                    /* and show it at once */
}
static void on_style_yes(lv_event_t * e) {
    style_switch((int)(intptr_t)lv_event_get_user_data(e));
}
static void on_style_go(lv_event_t * e) {
    int stock = (int)(intptr_t)lv_event_get_user_data(e);
    if (stock)
        ui_form_dialog(cur_modal,
            tr("Ga naar Oude Toon-stijl?", "Go to the old Toon style?"),
            tr("Het hoofdscherm krijgt lichte kaarten, zoals de oude Toon. Dit is nog steeds freetoon.\n\n"
               "Je gaat meteen naar het nieuwe hoofdscherm. Het kleurthema is Licht zolang je de oude stijl gebruikt.",
               "The home screen gets light cards, like the old Toon. This is still freetoon.\n\n"
               "You go to the new home screen at once. The colour theme is Light while you use the old style."),
            tr("Blijf bij Tegel-stijl", "Stay with Tile style"), tr("Ga naar Oude Toon-stijl", "Go to old Toon style"),
            0, on_style_yes, (void *)(intptr_t)1);
    else
        ui_form_dialog(cur_modal,
            tr("Ga naar Tegel-stijl?", "Go to the tile style?"),
            tr("Het hoofdscherm wordt weer het freetoon-hoofdscherm met tegels. Dit is nog steeds freetoon.\n\n"
               "Je gaat meteen naar dat scherm. Je eigen kleurthema komt terug.",
               "The home screen becomes the freetoon tile home screen again. This is still freetoon.\n\n"
               "You go to that screen at once. Your own colour theme comes back."),
            tr("Blijf bij Oude Toon-stijl", "Stay with old Toon style"), tr("Ga naar Tegel-stijl", "Go to tile style"),
            0, on_style_yes, (void *)(intptr_t)0);
}
static void on_uimode_to_qtgui(lv_event_t * e)     { (void)e; uimode_dialog_open(UIM_QTGUI); }
static void on_uimode_back_retoon(lv_event_t * e)  { (void)e; uimode_dialog_open(UIM_BACK_TO_RETOON); }
static void on_uimode_reboot_yes(lv_event_t * e)   { (void)e; ui_request_reboot(); }

/* One screen to choose from: a card with a small screenshot, the name, and "in gebruik" or a button. */
static void view_card(ui_form_t * f, const lv_img_dsc_t * img, const char * title, int active, lv_event_cb_t cb, void * ud) {
    const int H = 250;     /* picture 165 design px high (shared with the boot picker, bootpick.c) */
    int x, w;
    lv_obj_t * par = ui_form_custom(f, 1, H, &x, &w);
    lv_obj_t * c = lv_obj_create(par);
    lv_obj_remove_style_all(c);
    lv_obj_set_size(c, SX(w), SY(H));
    lv_obj_align(c, LV_ALIGN_TOP_LEFT, SX(x), SY(f->y));
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(c, lv_color_hex(THEME_ROW_BG), 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c, 10, 0);
    if (active) {
        lv_obj_set_style_border_color(c, lv_color_hex(THEME_ACCENT_BLUE), 0);
        lv_obj_set_style_border_width(c, 3, 0);
    }
    lv_obj_t * im = lv_img_create(c);
    lv_img_set_src(im, img);
    lv_obj_align(im, LV_ALIGN_TOP_MID, 0, SY(10));
    lv_obj_t * t = lv_label_create(c);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(t, SF(16), 0);
    lv_label_set_text(t, title);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, SX(14), SY(10 + 165 + 8));
    if (active) {
        lv_obj_t * tag = lv_label_create(c);
        lv_obj_set_style_text_color(tag, lv_color_hex(UI_OK), 0);
        lv_obj_set_style_text_font(tag, SF(14), 0);
        lv_label_set_text(tag, tr("in gebruik", "in use"));
        lv_obj_align(tag, LV_ALIGN_TOP_RIGHT, SX(-14), SY(10 + 165 + 10));
    } else {
        lv_obj_t * b = lv_btn_create(c);
        lv_obj_set_size(b, SX(w - 24), SY(30));
        lv_obj_align(b, LV_ALIGN_TOP_LEFT, SX(12), SY(10 + 165 + 8 + 26));
        lv_obj_set_style_bg_color(b, lv_color_hex(UI_FORM_BTN_SEC), 0);
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
        lv_obj_t * l = lv_label_create(b);
        lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
        lv_label_set_text(l, tr("Kies dit scherm", "Choose this screen"));
        lv_obj_center(l);
    }
}

/* The operating system: what is running now stands lit; a tap on the other one starts its way over. */
static lv_obj_t * os_strip = NULL;
static void on_uimode_os(lv_event_t * e) {
    int sel = ui_form_modes_get(lv_event_get_target(e));
    int rt = platform_is_retoon();
    ui_form_modes_set(lv_event_get_target(e), rt ? 1 : 0);          /* it changes when the Toon has restarted, not now */
    if (sel == (rt ? 1 : 0)) return;
    if (!rt) uimode_retoon_info_open();
    else ui_form_dialog(cur_modal, tr("Terug naar Eneco?", "Back to Eneco?"),
                        tr("Terug naar Eneco (origineel) herstart de Toon met het Eneco besturingssysteem. "
                           "Kies vervolgens in de Bootkiezer de scherm-stijl.",
                           "Back to Eneco (original) restarts the Toon with the Eneco operating system. "
                           "Then choose the screen style in the boot picker."),
                        tr("Annuleren", "Cancel"), tr("Herstart de Toon", "Restart the Toon"), UI_FORM_BTN_RESTART,
                        on_uimode_reboot_yes, NULL);
}

static lv_obj_t * boot_mini_obj = NULL;      /* the picture of the boot picker: grey while the switch is off */
static void on_uimode_picker_sw(lv_event_t * e) {
    on_uimode_picker(e);
    settings_save();
    if (boot_mini_obj) ui_form_enable(boot_mini_obj, settings.boot_picker_enabled);
}

/* "Bij het opstarten tonen": the switch and what it does at the left, a small picture of the boot picker at the right. */
static void boot_text(ui_form_t * g) {
    int x, w;
    lv_obj_t * par = ui_form_custom(g, 1, 92, &x, &w);
    lv_obj_t * l = lv_label_create(par);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, SF(16), 0);
    lv_label_set_text(l, tr("Bij het opstarten tonen", "Show at start-up"));
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, SX(x), SY(g->y + 4));
    sw_uimode_picker = lv_switch_create(par);
    lv_obj_set_size(sw_uimode_picker, SX(64), SY(30));
    lv_obj_align(sw_uimode_picker, LV_ALIGN_TOP_LEFT, SX(x + w - 64), SY(g->y));
    if (settings.boot_picker_enabled) lv_obj_add_state(sw_uimode_picker, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw_uimode_picker, on_uimode_picker_sw, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_t * d = lv_label_create(par);
    lv_obj_set_style_text_color(d, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(d, SF(14), 0);
    lv_obj_set_width(d, SX(w));
    lv_label_set_long_mode(d, LV_LABEL_LONG_WRAP);
    lv_label_set_text(d, tr("Zet je de Toon aan, dan zie je 10 seconden een keuzescherm met deze opties. "
                            "Raak je niets aan, dan start de huidige scherm-stijl.",
                            "When you switch the Toon on, you see a choice screen with these options for 10 seconds. "
                            "If you touch nothing, the current screen style starts."));
    lv_obj_align(d, LV_ALIGN_TOP_LEFT, SX(x), SY(g->y + 34));
}
static void on_boot_mini_delete(lv_event_t * e) { (void)e; boot_mini_obj = NULL; }
static void boot_mini(ui_form_t * g) {
    int x, w;
    lv_obj_t * par = ui_form_custom(g, 1, 92, &x, &w);
    lv_obj_t * m = lv_obj_create(par);
    lv_obj_remove_style_all(m);
    lv_obj_set_size(m, SX(w), SY(84));
    lv_obj_align(m, LV_ALIGN_TOP_LEFT, SX(x), SY(g->y));
    boot_mini_obj = m;
    lv_obj_add_event_cb(m, on_boot_mini_delete, LV_EVENT_DELETE, NULL);
    lv_obj_clear_flag(m, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(m, lv_color_hex(0x0a1e34), 0);
    lv_obj_set_style_bg_opa(m, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(m, 8, 0);
    lv_obj_t * top = lv_label_create(m);
    lv_obj_set_style_text_color(top, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(top, SF(12), 0);
    lv_label_set_text(top, tr("Start over 10 s", "Starts in 10 s"));
    lv_obj_align(top, LV_ALIGN_TOP_MID, 0, SY(6));
    const char * names[3] = { tr("Tegel-stijl", "Tile style"), tr("Oude stijl", "Old style"), tr("Origineel", "Original") };
    const int bw = (w - 24) / 3;
    for (int i = 0; i < 3; i++) {
        lv_obj_t * b = lv_obj_create(m);
        lv_obj_remove_style_all(b);
        lv_obj_set_size(b, SX(bw), SY(34));
        lv_obj_align(b, LV_ALIGN_TOP_LEFT, SX(8 + i * (bw + 4)), SY(24));
        lv_obj_set_style_bg_color(b, lv_color_hex(i == 0 ? THEME_ACCENT_BLUE : UI_FORM_BTN_SEC), 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(b, 6, 0);
        lv_obj_clear_flag(b, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_t * t = lv_label_create(b);
        lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_style_text_font(t, SF(12), 0);
        lv_label_set_text(t, names[i]);
        lv_obj_center(t);
    }
    lv_obj_t * bot = lv_label_create(m);
    lv_obj_set_style_text_color(bot, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(bot, SF(12), 0);
    lv_label_set_text(bot, tr("Niets aanraken = huidige stijl", "Touch nothing = current style"));
    lv_obj_align(bot, LV_ALIGN_TOP_MID, 0, SY(64));
    ui_form_enable(m, settings.boot_picker_enabled);       /* switched off: the picture is grey */
}

void open_uimode_modal(lv_event_t * e) {
    (void)e;
    int rt  = platform_is_retoon();
    int app = !rt && platform_retoon_install_available();   /* the original software */
    g_modal_wide = 1;                                       /* the form uses the whole width (STYLEGUIDE section 9) */
    lv_obj_t * p = modal_open(tr("Stijl en besturingssysteem", "Style and operating system"), 480);
    modal_set_subtitle(tr("Welke scherm-stijl en besturingssysteem je Toon gebruikt", "Which screen style and operating system your Toon uses"));
    ui_form_t f = ui_form_begin(p, 4, 70, modal_form_w());
    ui_form_cols(&f, 3);
    int stock = settings.home_theme == 1;
    view_card(&f, &ui_thumb_tegel, tr("Tegel-stijl", "Tile style"), !stock, on_style_go, (void *)(intptr_t)0);
    view_card(&f, &ui_thumb_oud, tr("Oude Toon-stijl", "Old Toon style"), stock, on_style_go, (void *)(intptr_t)1);
    if (rt) view_card(&f, &ui_thumb_retoon, tr("ReToon-scherm", "ReToon screen"), 0, on_uimode_back_retoon, NULL);
    else    view_card(&f, &ui_thumb_orig, tr("Originele Toon", "Original Toon"), 0, on_uimode_to_qtgui, NULL);
    ui_form_cols(&f, 1);

    if (rt || app) {
        ui_form_t g = ui_form_group_begin(&f, 1, tr("BESTURINGSSYSTEEM", "OPERATING SYSTEM"));
        static const char * const os_nl[2] = { "Eneco (origineel)", "ReToon (beta)" };
        static const char * const os_en[2] = { "Eneco (original)", "ReToon (beta)" };
        os_strip = ui_form_choice(&g, 1, tr("Besturingssysteem op deze Toon", "Operating system on this Toon"),
                                  settings.language == LANG_EN ? os_en : os_nl, 2, rt ? 1 : 0, on_uimode_os, NULL);
        if (rt) ui_form_note(&g, tr("Terug naar Eneco (origineel) herstart de Toon met het Eneco besturingssysteem. "
                                    "Kies vervolgens in de Bootkiezer de scherm-stijl.",
                                    "Back to Eneco (original) restarts the Toon with the Eneco operating system. "
                                    "Then choose the screen style in the boot picker."));
        if (rt) ui_form_space(&g, 16);                      /* room under the note */
        ui_form_group_end(&g);
    }
    if (!rt) {          /* the boot picker is part of the stock ui_launcher.sh */
        ui_form_t g = ui_form_group_begin(&f, 1, tr("BOOTKIEZER", "BOOT PICKER"));
        ui_form_cols(&g, 2);
        boot_text(&g);
        boot_mini(&g);
        ui_form_group_end(&g);
    }
    ui_form_end(&f);
}

#ifdef SIM
/* The sim test (sim.c, `formstest`) reaches the boot picker switch (0) and the picture of it (1). */
lv_obj_t * settings_uimode_sim_obj(int which) { return which == 0 ? sw_uimode_picker : boot_mini_obj; }
#endif
