/*
 * settings_calendar.c - Settings window "Agenda" (on/off, HA calendar entity, iCal feeds,
 * colour per calendar). Moved out of screen_settings.c (#104); the shared window helpers are
 * in settings_internal.h.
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
/* ---- Calendar (agenda): enable + HA entity + multi-iCal URLs + open-agenda. ---- */
static lv_obj_t * sw_cal = NULL;
static lv_obj_t * ta_cal_ha = NULL;
static lv_obj_t * ta_cal_ics = NULL;
static lv_obj_t * cal_feeds_list = NULL;
static lv_obj_t * lbl_cal_status = NULL;
static lv_obj_t * sw_cal_notify = NULL;
static lv_obj_t * ta_cal_lead = NULL;

static void cal_feeds_rebuild(void);

static void on_cal_enabled_change(lv_event_t * e) {
    settings.calendar_enabled = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    /* starts the calendar thread when switched on after boot, or re-fetches;
     * saved when the window closes (modal_close) */
    if (settings.calendar_enabled) calendar_refresh_async();
}
static void on_cal_colors_change(lv_event_t * e) {
    settings.calendar_colors = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
    cal_feeds_rebuild();                  /* the colours next to the links come and go */
}
static void on_cal_notify_change(lv_event_t * e) {
    settings.calendar_notify_enabled = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
}
static void on_cal_open_click(lv_event_t * e) { (void)e; screen_calendar_show(); }

static void on_cal_save_click(lv_event_t * e) {
    (void)e;
    if (ta_cal_ha) { const char * v = lv_textarea_get_text(ta_cal_ha);
        snprintf(settings.calendar_ha_entity, sizeof settings.calendar_ha_entity, "%s", v ? v : ""); }
    if (ta_cal_lead) { const char * v = lv_textarea_get_text(ta_cal_lead);
        int m = v ? atoi(v) : 15; if (m < 1) m = 1; if (m > 1440) m = 1440;
        settings.calendar_notify_lead_min = m; }
    settings_save();
    calendar_refresh_async();          /* off-thread fetch so the UI stays responsive */
}

static void on_cal_feed_remove(lv_event_t * e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    char tmp[sizeof settings.calendar_ics_url], out[sizeof settings.calendar_ics_url] = "";
    snprintf(tmp, sizeof tmp, "%s", settings.calendar_ics_url);
    int i = 0; char * save = NULL;
    for (char * u = strtok_r(tmp, "\n\t\r", &save); u; u = strtok_r(NULL, "\n\t\r", &save)) {
        while (*u == ' ' || *u == '\t') u++;
        if (!*u) continue;
        if (i++ == idx) continue;
        if (out[0]) strncat(out, "\n", sizeof out - strlen(out) - 1);
        strncat(out, u, sizeof out - strlen(out) - 1);
    }
    snprintf(settings.calendar_ics_url, sizeof settings.calendar_ics_url, "%s", out);
    settings_save();
    calendar_refresh_async();
    cal_feeds_rebuild();
}

/* ---- colour per calendar, picked on the Toon ------------------------------
 * A tap on a link's row (or on the HA calendar's swatch) opens this dialog:
 * Automatisch or one of the palette colours; saved at once (as /agenda). */
static lv_obj_t * calcol_dlg = NULL;
static lv_obj_t * calcol_ha_sw = NULL;      /* the HA calendar's swatch in the window */
static int        calcol_feed = 0;

static void calcol_close(void) {
    if (calcol_dlg) { lv_obj_del_async(calcol_dlg); calcol_dlg = NULL; }
}
static void on_calcol_deleted(lv_event_t * e) {
    if (lv_event_get_target(e) == calcol_dlg) calcol_dlg = NULL;
}
static void on_calcol_cancel(lv_event_t * e) { (void)e; calcol_close(); }
static void on_calcol_pick(lv_event_t * e) {
    int pal = (int)(intptr_t)lv_event_get_user_data(e);   /* -1 = Automatisch */
    calendar_set_feed_color(calcol_feed, pal);
    settings_save();
    calcol_close();
    cal_feeds_rebuild();
    if (calcol_ha_sw) lv_obj_set_style_bg_color(calcol_ha_sw, lv_color_hex(calendar_feed_color(0)), 0);
}

void calcol_open(int feed) {
    if (calcol_dlg || !cur_modal) return;
    calcol_feed = feed;
    int cur = -1;                              /* the current choice: a palette colour of its own? */
    {
        char key[8];
        snprintf(key, sizeof key, "%d=", feed);
        const char * s = strstr(settings.calendar_feed_style, key);
        if (s && (s == settings.calendar_feed_style || s[-1] == ';') && isxdigit((unsigned char)s[strlen(key)]))
            cur = calendar_feed_color_index(feed);
    }
    calcol_dlg = lv_obj_create(cur_modal);
    lv_obj_remove_style_all(calcol_dlg);
    lv_obj_set_size(calcol_dlg, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(calcol_dlg, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(calcol_dlg, LV_OPA_60, 0);
    lv_obj_add_flag(calcol_dlg, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(calcol_dlg, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(calcol_dlg, on_calcol_cancel, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(calcol_dlg, on_calcol_deleted, LV_EVENT_DELETE, NULL);

    lv_obj_t * p = lv_obj_create(calcol_dlg);
    lv_obj_set_size(p, SX(620), SY(320));
    lv_obj_center(p);
    lv_obj_set_style_bg_color(p, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(p, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_radius(p, 16, 0);
    lv_obj_set_style_pad_all(p, SX(22), 0);
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);

    char nm[32];
    calendar_feed_name(feed, nm, sizeof nm);
    lv_obj_t * t = lv_label_create(p);
    lv_obj_set_width(t, LV_PCT(100));
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    if (nm[0]) lv_label_set_text_fmt(t, tr("Kleur voor %s", "Colour for %s"), nm);
    else       lv_label_set_text(t, tr("Kleur voor deze agenda", "Colour for this calendar"));
    lv_obj_set_style_text_font(t, SF(24), 0);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);

    /* the colours in rows of 8 (calm, then bright), Automatisch and
     * Annuleren below */
    lv_coord_t inner = SX(620) - 2 * SX(22), gap = SX(10);
    lv_coord_t sw = (inner - 7 * gap) / 8, sh = SY(56);
    for (int c = 0; c < CAL_PALETTE_N; c++) {
        lv_obj_t * b = lv_btn_create(p);
        lv_obj_set_size(b, sw, sh);
        lv_obj_align(b, LV_ALIGN_TOP_LEFT, (c % 8) * (sw + gap), SY(52) + (c / 8) * (sh + gap));
        lv_obj_set_style_radius(b, 10, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(cal_palette[c]), 0);
        /* the current one outlined (white; black around the white swatch) */
        lv_obj_set_style_border_color(b, lv_color_hex(cal_palette[c] == 0xffffff ? 0x000000 : 0xffffff), 0);
        lv_obj_set_style_border_width(b, c == cur ? 3 : 0, 0);
        lv_obj_set_ext_click_area(b, 4);
        lv_obj_add_event_cb(b, on_calcol_pick, LV_EVENT_CLICKED, (void *)(intptr_t)c);
    }
    lv_coord_t bw = (inner - gap) / 2, bh = SY(54);
    lv_obj_t * a = lv_btn_create(p);
    lv_obj_set_size(a, bw, bh);
    lv_obj_align(a, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_bg_color(a, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_style_border_color(a, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_border_width(a, cur < 0 ? 2 : 0, 0);
    lv_obj_add_event_cb(a, on_calcol_pick, LV_EVENT_CLICKED, (void *)(intptr_t)-1);
    lv_obj_t * al = lv_label_create(a);
    lv_label_set_text(al, tr("Automatisch", "Automatic"));
    lv_obj_set_style_text_font(al, SF(20), 0);
    lv_obj_set_style_text_color(al, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_center(al);
    lv_obj_t * cn = lv_btn_create(p);
    lv_obj_set_size(cn, bw, bh);
    lv_obj_align(cn, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_set_style_bg_color(cn, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_add_event_cb(cn, on_calcol_cancel, LV_EVENT_CLICKED, NULL);
    lv_obj_t * cl = lv_label_create(cn);
    lv_label_set_text(cl, tr("Annuleren", "Cancel"));
    lv_obj_set_style_text_font(cl, SF(20), 0);
    lv_obj_set_style_text_color(cl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_center(cl);
}
static void on_cal_feed_color(lv_event_t * e) {
    if (!settings.calendar_colors) return;
    calcol_open((int)(intptr_t)lv_event_get_user_data(e));
}

static void cal_feeds_rebuild(void) {
    if (!cal_feeds_list) return;
    lv_obj_clean(cal_feeds_list);
    char tmp[sizeof settings.calendar_ics_url];
    snprintf(tmp, sizeof tmp, "%s", settings.calendar_ics_url);
    int i = 0; char * save = NULL;
    for (char * u = strtok_r(tmp, "\n\t\r", &save); u; u = strtok_r(NULL, "\n\t\r", &save)) {
        while (*u == ' ' || *u == '\t') u++;
        if (!*u) continue;

        lv_obj_t * btn = lv_list_add_btn(cal_feeds_list, NULL, u);
        lv_obj_set_style_text_font(btn, SF(15), 0);
        lv_obj_set_style_text_color(btn, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_style_bg_color(btn, lv_color_hex(THEME_CARD_BG), 0);
        lv_obj_set_style_pad_left(btn, SX(12), 0);
        lv_obj_set_style_pad_right(btn, SX(56), 0);
        if (settings.calendar_colors) {
            /* this calendar's colour, as its bar in the agenda (feed i+1) */
            lv_obj_set_style_border_side(btn, LV_BORDER_SIDE_LEFT, 0);
            lv_obj_set_style_border_width(btn, SX(6), 0);
            lv_obj_set_style_border_color(btn, lv_color_hex(calendar_feed_color(i + 1)), 0);
            /* a tap on the row: choose its colour */
            lv_obj_add_event_cb(btn, on_cal_feed_color, LV_EVENT_CLICKED, (void *)(intptr_t)(i + 1));
        }

        /* Delete button on the right */
        lv_obj_t * tr_btn = lv_btn_create(btn);
        lv_obj_add_flag(tr_btn, LV_OBJ_FLAG_IGNORE_LAYOUT);
        lv_obj_set_size(tr_btn, SX(46), SY(34));
        lv_obj_align(tr_btn, LV_ALIGN_RIGHT_MID, 0, 0);
        lv_obj_set_style_bg_color(tr_btn, lv_color_hex(0x882222), 0);
        lv_obj_set_style_radius(tr_btn, 8, 0);
        lv_obj_add_event_cb(tr_btn, on_cal_feed_remove, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t * tl = lv_label_create(tr_btn);
        lv_obj_set_style_text_color(tl, lv_color_hex(0xffffff), 0);
        lv_label_set_text(tl, LV_SYMBOL_TRASH);
        lv_obj_center(tl);

        /* Ensure child label text color */
        uint32_t cnt = lv_obj_get_child_cnt(btn);
        for (uint32_t c = 0; c < cnt; c++) {
            lv_obj_t * ch = lv_obj_get_child(btn, c);
            if (ch != tr_btn) {
                lv_obj_set_style_text_color(ch, lv_color_hex(THEME_TEXT_HI), 0);
                lv_obj_set_style_text_font(ch, SF(15), 0);
            }
        }
        i++;
    }
    if (i == 0) {
        lv_obj_t * txt = lv_list_add_text(cal_feeds_list, tr("(geen kalenders - voeg er een toe)", "(no calendars - add one)"));
        lv_obj_set_style_text_color(txt, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(txt, SF(15), 0);
        lv_obj_set_style_bg_opa(txt, LV_OPA_TRANSP, 0);
    }
}

static void on_cal_add_click(lv_event_t * e) {
    (void)e;
    const char * raw = ta_cal_ics ? lv_textarea_get_text(ta_cal_ics) : NULL;
    if (!raw || !raw[0]) {
        if (lbl_cal_status)
            lv_label_set_text(lbl_cal_status, tr("Voer eerst een .ics URL in", "Enter an .ics URL first"));
        return;
    }
    while (*raw == ' ' || *raw == '\t' || *raw == '\r' || *raw == '\n') raw++;
    char u[300];
    size_t len = strlen(raw);
    while (len > 0 && (raw[len - 1] == ' ' || raw[len - 1] == '\t' || raw[len - 1] == '\r' || raw[len - 1] == '\n'))
        len--;
    if (len >= sizeof(u)) len = sizeof(u) - 1;
    memcpy(u, raw, len);
    u[len] = 0;
    if (!u[0]) {
        if (lbl_cal_status)
            lv_label_set_text(lbl_cal_status, tr("Voer eerst een .ics URL in", "Enter an .ics URL first"));
        return;
    }
    if (strncmp(u, "webcal://", 9) == 0) {
        char conv[320];
        snprintf(conv, sizeof(conv), "https://%s", u + 9);
        str_copy(u, sizeof u, conv);
    } else if (strncmp(u, "http://", 7) != 0 && strncmp(u, "https://", 8) != 0) {
        if (strchr(u, '.') && !strchr(u, ' ')) {
            char conv[320];
            snprintf(conv, sizeof(conv), "https://%s", u);
            str_copy(u, sizeof u, conv);
        } else {
            if (lbl_cal_status)
                lv_label_set_text(lbl_cal_status, tr("Ongeldige URL (moet http://, https:// of webcal:// zijn)", "Invalid URL (must start with http://, https:// or webcal://)"));
            return;
        }
    }
    if (strstr(settings.calendar_ics_url, u)) {
        if (lbl_cal_status)
            lv_label_set_text(lbl_cal_status, tr("Kalender staat al in de lijst", "Calendar already in list"));
        return;
    }
    if (settings.calendar_ics_url[0])
        strncat(settings.calendar_ics_url, "\n", sizeof settings.calendar_ics_url - strlen(settings.calendar_ics_url) - 1);
    strncat(settings.calendar_ics_url, u, sizeof settings.calendar_ics_url - strlen(settings.calendar_ics_url) - 1);
    settings.calendar_enabled = 1;
    if (sw_cal && !lv_obj_has_state(sw_cal, LV_STATE_CHECKED))
        lv_obj_add_state(sw_cal, LV_STATE_CHECKED);
    settings_save();
    calendar_refresh_async();
    if (ta_cal_ics) lv_textarea_set_text(ta_cal_ics, "");
    cal_feeds_rebuild();
    if (lbl_cal_status)
        lv_label_set_text(lbl_cal_status, tr("Kalender toegevoegd! Bezig met laden...", "Calendar added! Fetching..."));
}

static void on_cal_ta_ready(lv_event_t * e) {
    (void)e;
    kb_hide();
    on_cal_add_click(NULL);
}

/* Import the links of the ToonStore calendar app: its settings file holds a
 * "Calendar_URL": [ "...", ... ] array. webcal:// becomes https://; links
 * already in the list are skipped. */
static void on_cal_import_click(lv_event_t * e) {
    (void)e;
    FILE * cf = fopen("/mnt/data/tsc/calendar.userSettings.json", "r");
    if (!cf) {
        if (lbl_cal_status) lv_label_set_text(lbl_cal_status, tr("Geen Toon-instellingen gevonden", "No Toon settings found"));
        return;
    }
    char cbuf[8192];
    size_t n = fread(cbuf, 1, sizeof(cbuf) - 1, cf);
    fclose(cf);
    cbuf[n] = 0;
    int added = 0;
    const char * cu = strstr(cbuf, "\"Calendar_URL\"");
    if (cu) {
        const char * p = strchr(cu, '[');
        if (p) {
            p++;
            while (*p && *p != ']') {
                while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',') p++;
                if (*p == '"') {
                    p++;
                    const char * q = strchr(p, '"');
                    if (!q) break;
                    size_t ulen = (size_t)(q - p);
                    char u[300];
                    if (ulen >= sizeof(u)) ulen = sizeof(u) - 1;
                    memcpy(u, p, ulen);
                    u[ulen] = 0;
                    if (strncmp(u, "webcal://", 9) == 0) {
                        char conv[300];
                        snprintf(conv, sizeof conv, "https://%s", u + 9);
                        memcpy(u, conv, sizeof u);
                    }
                    if (strncmp(u, "http://", 7) == 0 || strncmp(u, "https://", 8) == 0) {
                        if (!strstr(settings.calendar_ics_url, u)) {
                            if (settings.calendar_ics_url[0])
                                strncat(settings.calendar_ics_url, "\n", sizeof(settings.calendar_ics_url) - strlen(settings.calendar_ics_url) - 1);
                            strncat(settings.calendar_ics_url, u, sizeof(settings.calendar_ics_url) - strlen(settings.calendar_ics_url) - 1);
                            added++;
                        }
                    }
                    p = q + 1;
                } else {
                    p++;
                }
            }
        }
    }
    if (added > 0) {
        settings_save();
        calendar_refresh_async();
        cal_feeds_rebuild();
        if (lbl_cal_status) lv_label_set_text_fmt(lbl_cal_status, tr("%d kalenders geïmporteerd!", "%d calendars imported!"), added);
    } else {
        if (lbl_cal_status) lv_label_set_text(lbl_cal_status, tr("Alle kalenders al aanwezig", "All calendars already present"));
    }
}

void open_calendar_modal(lv_event_t * e) {
    (void)e;
    lv_obj_t * p = modal_open(tr("Agenda", "Calendar"), 640);
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);
    int y = 70;

    lv_obj_t * r = panel_row(p, y, tr("Agenda inschakelen", "Enable calendar"), NULL);
    sw_cal = row_switch(r, settings.calendar_enabled, on_cal_enabled_change);
    y += 86;

    /* a coloured bar per calendar (with two or more calendars); the names
     * and colours are set on the web page :10081/agenda */
    r = panel_row(p, y, tr("Gekleurd balkje per agenda", "Coloured bar per calendar"), NULL);
    row_switch(r, settings.calendar_colors, on_cal_colors_change);
    y += 86;

    lv_obj_t * l1 = lv_label_create(p);
    lv_obj_set_style_text_color(l1, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l1, SF(18), 0);
    lv_label_set_text(l1, tr("Home Assistant agenda-entiteit (optioneel):", "Home Assistant calendar entity (optional):"));
    lv_obj_align(l1, LV_ALIGN_TOP_LEFT, SX(4), SY(y)); y += 26;
    ta_cal_ha = lv_textarea_create(p);
    lv_obj_set_size(ta_cal_ha, SX(470), SY(44));
    lv_obj_align(ta_cal_ha, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_textarea_set_one_line(ta_cal_ha, true);
    lv_textarea_set_placeholder_text(ta_cal_ha, "calendar.gezin");
    lv_textarea_set_text(ta_cal_ha, settings.calendar_ha_entity);
    calcol_ha_sw = NULL;
    calcol_dlg = NULL;
    if (settings.calendar_colors && settings.calendar_ha_entity[0]) {
        /* the HA calendar's colour, as its bar in the agenda (feed 0); a tap
         * chooses it */
        lv_obj_t * sw = lv_obj_create(p);
        lv_obj_remove_style_all(sw);
        lv_obj_set_size(sw, SX(14), SY(44));
        lv_obj_align(sw, LV_ALIGN_TOP_LEFT, SX(482), SY(y));
        lv_obj_set_style_radius(sw, 4, 0);
        lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(sw, lv_color_hex(calendar_feed_color(0)), 0);
        lv_obj_clear_flag(sw, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(sw, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(sw, SX(14));
        lv_obj_add_event_cb(sw, on_cal_feed_color, LV_EVENT_CLICKED, (void *)(intptr_t)0);
        calcol_ha_sw = sw;
    }
    y += 56;

    /* Multi-calendar ICS feeds list */
    lv_obj_t * l2 = lv_label_create(p);
    lv_obj_set_style_text_color(l2, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l2, SF(18), 0);
    lv_label_set_text(l2, tr("iCal (.ics) kalenders:", "iCal (.ics) calendars:"));
    lv_obj_align(l2, LV_ALIGN_TOP_LEFT, SX(4), SY(y)); y += 26;

    cal_feeds_list = lv_list_create(p);
    lv_obj_set_size(cal_feeds_list, SX(740), SY(130));
    lv_obj_align(cal_feeds_list, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_obj_set_style_bg_color(cal_feeds_list, lv_color_hex(THEME_ROW_BG), 0);
    lv_obj_set_style_border_color(cal_feeds_list, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(cal_feeds_list, 1, 0);
    lv_obj_set_style_radius(cal_feeds_list, 10, 0);
    cal_feeds_rebuild();
    y += 140;

    ta_cal_ics = lv_textarea_create(p);
    lv_obj_set_size(ta_cal_ics, SX(450), SY(44));
    lv_obj_align(ta_cal_ics, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_textarea_set_one_line(ta_cal_ics, true);
    lv_textarea_set_placeholder_text(ta_cal_ics, "https://... .ics");
    lv_obj_add_event_cb(ta_cal_ics, on_cal_ta_ready, LV_EVENT_READY, NULL);

    lv_obj_t * addb = lv_btn_create(p);
    lv_obj_set_size(addb, SX(120), SY(44));
    lv_obj_align(addb, LV_ALIGN_TOP_LEFT, SX(464), SY(y));
    lv_obj_set_style_bg_color(addb, lv_color_hex(0x2e6e3a), 0);
    lv_obj_set_ext_click_area(addb, (DISP_VER < 600) ? 10 : 4);
    lv_obj_add_event_cb(addb, on_cal_add_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * al = lv_label_create(addb); lv_label_set_text(al, tr("Toevoegen", "Add")); lv_obj_center(al);

    lv_obj_t * impb = lv_btn_create(p);
    lv_obj_set_size(impb, SX(150), SY(44));
    lv_obj_align(impb, LV_ALIGN_TOP_LEFT, SX(594), SY(y));
    lv_obj_set_style_bg_color(impb, lv_color_hex(0x224466), 0);
    lv_obj_set_ext_click_area(impb, (DISP_VER < 600) ? 10 : 4);
    lv_obj_add_event_cb(impb, on_cal_import_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * il = lv_label_create(impb); lv_label_set_text(il, tr("Toon import", "Toon import")); lv_obj_center(il);
    y += 52;

    lbl_cal_status = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_cal_status, lv_color_hex(0x9fc4e6), 0);
    lv_obj_set_style_text_font(lbl_cal_status, SF(16), 0);
    lv_obj_set_width(lbl_cal_status, SX(740));
    lv_label_set_long_mode(lbl_cal_status, LV_LABEL_LONG_WRAP);
    {   /* until a link is added here: where pasting is easier */
        char ip[40];
        ft_lan_ip(ip, sizeof ip);
        lv_label_set_text_fmt(lbl_cal_status, tr("Lange link? Plakken gaat makkelijker in een browser: http://%s:10081/agenda",
                                                 "Long link? Easier to paste in a browser: http://%s:10081/agenda"),
                              ip[0] ? ip : "<toon-ip>");
    }
    lv_obj_align(lbl_cal_status, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    y += 52;   /* room for two lines (the address tip wraps) */

    /* Notifications */
    lv_obj_t * rn = panel_row(p, y, tr("Meldingen", "Notifications"), NULL);
    sw_cal_notify = row_switch(rn, settings.calendar_notify_enabled, on_cal_notify_change);
    y += 86;

    lv_obj_t * l3 = lv_label_create(p);
    lv_obj_set_style_text_color(l3, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l3, SF(18), 0);
    lv_label_set_text(l3, tr("Minuten van tevoren:", "Minutes before:"));
    lv_obj_align(l3, LV_ALIGN_TOP_LEFT, SX(4), SY(y + 8));
    ta_cal_lead = lv_textarea_create(p);
    lv_obj_set_size(ta_cal_lead, SX(120), SY(44));
    lv_obj_align(ta_cal_lead, LV_ALIGN_TOP_LEFT, SX(300), SY(y));
    lv_textarea_set_one_line(ta_cal_lead, true);
    lv_textarea_set_accepted_chars(ta_cal_lead, "0123456789");
    lv_textarea_set_max_length(ta_cal_lead, 4);
    char leadbuf[8]; snprintf(leadbuf, sizeof leadbuf, "%d", settings.calendar_notify_lead_min);
    lv_textarea_set_text(ta_cal_lead, leadbuf);
    y += 60;

    lv_obj_t * saveb = lv_btn_create(p);
    lv_obj_set_size(saveb, SX(150), SY(46));
    lv_obj_align(saveb, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_obj_set_style_bg_color(saveb, lv_color_hex(0x2e6e3a), 0);
    lv_obj_add_event_cb(saveb, on_cal_save_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * sl = lv_label_create(saveb); lv_label_set_text(sl, tr("Opslaan", "Save")); lv_obj_center(sl);

    lv_obj_t * openb = lv_btn_create(p);
    lv_obj_set_size(openb, SX(180), SY(46));
    lv_obj_align(openb, LV_ALIGN_TOP_LEFT, SX(170), SY(y));
    lv_obj_set_style_bg_color(openb, lv_color_hex(0x2a4060), 0);
    lv_obj_add_event_cb(openb, on_cal_open_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * ol = lv_label_create(openb); lv_label_set_text(ol, tr("Agenda openen", "Open calendar")); lv_obj_center(ol);
}
