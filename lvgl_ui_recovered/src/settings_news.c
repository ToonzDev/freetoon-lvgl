/*
 * settings_news.c - Settings window "Nieuwslezer" (RSS feeds for the ticker and headlines).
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

static lv_obj_t * sw_news         = NULL;
static lv_obj_t * ta_news_url     = NULL;
static lv_obj_t * lbl_news_status = NULL;
static lv_obj_t * lbl_news_speed  = NULL;
static lv_obj_t * sl_news_speed   = NULL;
static lv_obj_t * news_feeds_list = NULL;   /* multi-feed list */

static void news_feeds_rebuild(void);   /* defined below */
static void on_news_apply(lv_event_t * e) {
    (void)e;
    if (sw_news) settings.news_enabled = lv_obj_has_state(sw_news, LV_STATE_CHECKED) ? 1 : 0;
    if (ta_news_url) {
        const char * raw = lv_textarea_get_text(ta_news_url);
        if (raw && raw[0]) {
            while (*raw == ' ' || *raw == '\t' || *raw == '\r' || *raw == '\n') raw++;
            char u[300];
            size_t len = strlen(raw);
            while (len > 0 && (raw[len - 1] == ' ' || raw[len - 1] == '\t' || raw[len - 1] == '\r' || raw[len - 1] == '\n'))
                len--;
            if (len >= sizeof(u)) len = sizeof(u) - 1;
            memcpy(u, raw, len);
            u[len] = 0;
            if (u[0]) {
                if (settings.news_rss_url[0])
                    strncat(settings.news_rss_url, "\n",
                            sizeof settings.news_rss_url - strlen(settings.news_rss_url) - 1);
                strncat(settings.news_rss_url, u,
                        sizeof settings.news_rss_url - strlen(settings.news_rss_url) - 1);
                lv_textarea_set_text(ta_news_url, "");
                news_feeds_rebuild();
            }
        }
    }
    settings_save();
    news_wake_fetch();
    if (lbl_news_status)
        lv_label_set_text(lbl_news_status, tr("Instellingen opgeslagen - feeds worden ververst", "Settings saved - refreshing feeds"));
}
static void on_news_test(lv_event_t * e) {
    (void)e;
    if (!lbl_news_status) return;
    const char * raw = ta_news_url ? lv_textarea_get_text(ta_news_url) : NULL;
    char target_url[300] = "";
    if (raw && raw[0]) {
        while (*raw == ' ' || *raw == '\t' || *raw == '\r' || *raw == '\n') raw++;
        size_t len = strlen(raw);
        while (len > 0 && (raw[len - 1] == ' ' || raw[len - 1] == '\t' || raw[len - 1] == '\r' || raw[len - 1] == '\n'))
            len--;
        if (len >= sizeof(target_url)) len = sizeof(target_url) - 1;
        memcpy(target_url, raw, len);
        target_url[len] = 0;
    } else if (settings.news_rss_url[0]) {
        /* If input box is empty, test the first active feed from configured list */
        char tmp[sizeof settings.news_rss_url];
        snprintf(tmp, sizeof tmp, "%s", settings.news_rss_url);
        char * sv = NULL;
        for (char * l = strtok_r(tmp, "\n", &sv); l; l = strtok_r(NULL, "\n", &sv)) {
            while (*l == ' ' || *l == '\t' || *l == '\r') l++;
            if (!*l || *l == '#') continue;
            snprintf(target_url, sizeof target_url, "%s", l);
            break;
        }
    }
    if (!target_url[0]) {
        lv_label_set_text(lbl_news_status, tr("Voer eerst een RSS-feed URL in", "Enter an RSS feed URL first"));
        return;
    }
    lv_label_set_text(lbl_news_status, tr("Testen...", "Testing..."));
    char msg[160];
    news_test_feed(target_url, msg, sizeof msg);
    lv_label_set_text(lbl_news_status, msg);
}
static void on_news_open_click(lv_event_t * e) {
    modal_close(e);
    screen_home_open_news();
}
static void on_news_enabled_change(lv_event_t * e) {
    settings.news_enabled = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
    if (settings.news_enabled) news_wake_fetch();
}
static void on_news_feed_remove(lv_event_t * e);   /* fwd */
static void on_news_feed_toggle(lv_event_t * e);   /* fwd */
/* A line with only spaces / CR (a blank line from a CRLF textarea in the
 * web settings): it gets no row, so it must not count as a feed index. */
static int feed_line_blank(const char * u) {
    while (*u == ' ' || *u == '\r') u++;
    return !*u;
}
/* Rebuild the feed list from settings.news_rss_url (one URL per line). Each row:
   an eye icon (open = shown, closed = hidden) — tapping the row toggles the feed
   on/off (a '#'-prefixed line is hidden by the fetcher); plus a trash button on
   the right to delete the feed entirely. */
static void news_feeds_rebuild(void) {
    if (!news_feeds_list) return;
    lv_obj_clean(news_feeds_list);
    char tmp[sizeof settings.news_rss_url];
    snprintf(tmp, sizeof tmp, "%s", settings.news_rss_url);
    int i = 0; char * save = NULL;
    /* i must count lines the same way as on_news_feed_toggle / _remove do,
     * as it is their index */
    for (char * u = strtok_r(tmp, "\n", &save); u && i < 12; u = strtok_r(NULL, "\n", &save)) {
        if (feed_line_blank(u)) continue;
        while (*u == ' ' || *u == '\r') u++;
        int disabled = (*u == '#');
        const char * shown = u + (disabled ? 1 : 0);
        while (*shown == ' ') shown++;
        lv_obj_t * b = lv_list_add_btn(news_feeds_list,
            disabled ? LV_SYMBOL_EYE_CLOSE : LV_SYMBOL_EYE_OPEN, shown);
        lv_obj_set_style_text_font(b, SF(14), 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(THEME_CARD_BG), 0);
        lv_obj_set_style_border_color(b, lv_color_hex(THEME_BORDER), 0);
        lv_obj_set_style_text_color(b, lv_color_hex(disabled ? THEME_TEXT_MUTED : THEME_TEXT_HI), 0);
        lv_obj_set_style_pad_right(b, SX(56), 0);          /* room for trash */
        lv_obj_add_event_cb(b, on_news_feed_toggle, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        /* trash button overlaid on the right edge (own click → remove) */
        lv_obj_t * tr = lv_btn_create(b);
        lv_obj_add_flag(tr, LV_OBJ_FLAG_IGNORE_LAYOUT);
        lv_obj_set_size(tr, SX(46), SY(34));
        lv_obj_align(tr, LV_ALIGN_RIGHT_MID, 0, 0);
        lv_obj_set_style_bg_color(tr, lv_color_hex(0x5a2a2a), 0);
        lv_obj_set_style_radius(tr, 8, 0);
        lv_obj_add_event_cb(tr, on_news_feed_remove, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t * tl = lv_label_create(tr);
        lv_label_set_text(tl, LV_SYMBOL_TRASH);
        lv_obj_center(tl);
        i++;
    }
    if (i == 0) lv_list_add_text(news_feeds_list, tr("(nog geen feeds - voeg er een toe)", "(no feeds yet - add one)"));
}
/* Toggle the idx-th feed's '#'-disabled prefix. */
static void on_news_feed_toggle(lv_event_t * e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    char tmp[sizeof settings.news_rss_url], out[sizeof settings.news_rss_url] = "";
    snprintf(tmp, sizeof tmp, "%s", settings.news_rss_url);
    int i = 0; char * save = NULL;
    for (char * u = strtok_r(tmp, "\n", &save); u; u = strtok_r(NULL, "\n", &save)) {
        char line[300];
        if (!feed_line_blank(u) && i++ == idx) {
            char * s = u; while (*s == ' ') s++;
            if (*s == '#') { s++; while (*s == ' ') s++;
                             snprintf(line, sizeof line, "%s", s); }   /* enable */
            else             snprintf(line, sizeof line, "#%s", u);    /* disable */
        } else snprintf(line, sizeof line, "%s", u);
        if (out[0]) strncat(out, "\n", sizeof out - strlen(out) - 1);
        strncat(out, line, sizeof out - strlen(out) - 1);
    }
    snprintf(settings.news_rss_url, sizeof settings.news_rss_url, "%s", out);
    settings_save();
    news_wake_fetch();
    news_feeds_rebuild();
}
static void on_news_feed_remove(lv_event_t * e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    char tmp[sizeof settings.news_rss_url], out[sizeof settings.news_rss_url] = "";
    snprintf(tmp, sizeof tmp, "%s", settings.news_rss_url);
    int i = 0; char * save = NULL;
    for (char * u = strtok_r(tmp, "\n", &save); u; u = strtok_r(NULL, "\n", &save)) {
        if (!feed_line_blank(u) && i++ == idx) continue;
        if (out[0]) strncat(out, "\n", sizeof out - strlen(out) - 1);
        strncat(out, u, sizeof out - strlen(out) - 1);
    }
    snprintf(settings.news_rss_url, sizeof settings.news_rss_url, "%s", out);
    settings_save();
    news_wake_fetch();
    news_feeds_rebuild();
}
static void on_news_add_click(lv_event_t * e) {
    (void)e;
    const char * raw = ta_news_url ? lv_textarea_get_text(ta_news_url) : NULL;
    if (!raw || !raw[0]) return;
    while (*raw == ' ' || *raw == '\t' || *raw == '\r' || *raw == '\n') raw++;
    char u[300];
    size_t len = strlen(raw);
    while (len > 0 && (raw[len - 1] == ' ' || raw[len - 1] == '\t' || raw[len - 1] == '\r' || raw[len - 1] == '\n'))
        len--;
    if (len >= sizeof(u)) len = sizeof(u) - 1;
    memcpy(u, raw, len);
    u[len] = 0;
    if (!u[0]) return;
    if (strncmp(u, "http://", 7) != 0 && strncmp(u, "https://", 8) != 0) {
        if (lbl_news_status)
            lv_label_set_text(lbl_news_status, tr("Ongeldige URL (moet beginnen met http:// of https://)", "Invalid URL (must start with http:// or https://)"));
        return;
    }
    if (settings.news_rss_url[0])
        strncat(settings.news_rss_url, "\n", sizeof settings.news_rss_url - strlen(settings.news_rss_url) - 1);
    strncat(settings.news_rss_url, u, sizeof settings.news_rss_url - strlen(settings.news_rss_url) - 1);
    settings_save();
    news_wake_fetch();
    if (ta_news_url) lv_textarea_set_text(ta_news_url, "");
    news_feeds_rebuild();
    if (lbl_news_status)
        lv_label_set_text(lbl_news_status, tr("Feed toegevoegd! Bezig met ophalen...", "Feed added! Fetching..."));
}
static void on_news_speed_change(lv_event_t * e) {
    int v = lv_slider_get_value(lv_event_get_target(e));
    settings.news_scroll_speed = v;
    if (lbl_news_speed) lv_label_set_text_fmt(lbl_news_speed, "%d", v);
    screen_home_set_ticker_speed(v);   /* live */
}


void open_news_modal(lv_event_t * e) {
    (void)e;
    lv_obj_t * p = modal_open(tr("Nieuwslezer", "Newsreader"), 760);
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);
    int y = 70;

    lv_obj_t * r = panel_row(p, y, tr("Nieuwsticker op startscherm", "News ticker on home screen"), NULL);
    sw_news = row_switch(r, settings.news_enabled, on_news_enabled_change);
    y += 90;

    /* Open the reader directly — so the news is reachable even with the ticker
       turned off (the ticker tap is otherwise the only entry point). */
    lv_obj_t * onb = lv_btn_create(p);
    lv_obj_set_size(onb, SX(220), SY(46));
    lv_obj_align(onb, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_obj_set_style_bg_color(onb, lv_color_hex(THEME_BTN_ACCENT), 0);
    lv_obj_add_event_cb(onb, on_news_open_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * onl = lv_label_create(onb); lv_label_set_text(onl, tr("Nieuws openen", "Open news")); lv_obj_center(onl);
    lv_obj_set_style_text_color(onl, lv_color_hex(THEME_TEXT_HI), 0);
    y += 64;

    /* RSS feeds — a list (tap a row to show / hide the feed, its trash button
     * removes it) + an Add box below it. */
    lv_obj_t * lbl = lv_label_create(p);
    lv_obj_set_style_text_color(lbl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl, SF(22), 0);
    lv_label_set_text(lbl, tr("RSS-feeds (tik om te tonen / verbergen):", "RSS feeds (tap to show / hide):"));
    lv_obj_align(lbl, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    y += 36;
    news_feeds_list = lv_list_create(p);
    lv_obj_set_size(news_feeds_list, SX(740), SY(150));
    lv_obj_align(news_feeds_list, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_obj_set_style_bg_color(news_feeds_list, lv_color_hex(settings.home_light_mode ? THEME_ROW_BG : THEME_BG), 0);
    lv_obj_set_style_border_color(news_feeds_list, lv_color_hex(THEME_BORDER), 0);
    news_feeds_rebuild();
    y += 158;

    ta_news_url = lv_textarea_create(p);
    lv_obj_set_size(ta_news_url, SX(470), SY(44));
    lv_obj_align(ta_news_url, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_textarea_set_one_line(ta_news_url, true);
    lv_textarea_set_placeholder_text(ta_news_url, tr("https://... RSS-feed", "https://... RSS feed"));
    lv_obj_t * addb = lv_btn_create(p);
    lv_obj_set_size(addb, SX(120), SY(44));
    lv_obj_align(addb, LV_ALIGN_TOP_LEFT, SX(484), SY(y));
    lv_obj_set_style_bg_color(addb, lv_color_hex(0x2e6e3a), 0);
    lv_obj_add_event_cb(addb, on_news_add_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t * al = lv_label_create(addb); lv_label_set_text(al, tr("Toevoegen", "Add")); lv_obj_center(al);
    lv_obj_t * tbtn = lv_btn_create(p);
    lv_obj_set_size(tbtn, SX(120), SY(44));
    lv_obj_align(tbtn, LV_ALIGN_TOP_LEFT, SX(614), SY(y));
    lv_obj_set_style_bg_color(tbtn, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_add_event_cb(tbtn, on_news_test, LV_EVENT_CLICKED, NULL);
    lv_obj_t * tl = lv_label_create(tbtn); lv_label_set_text(tl, tr("Test", "Test")); lv_obj_center(tl);
    lv_obj_set_style_text_color(tl, lv_color_hex(THEME_TEXT_HI), 0);
    y += 64;

    int spd = settings.news_scroll_speed >= 30 ? settings.news_scroll_speed : 30;
    lv_obj_t * rs = panel_row(p, y, tr("Tickersnelheid (px/s)", "Ticker speed (px/s)"), &lbl_news_speed);
    lv_label_set_text_fmt(lbl_news_speed, "%d", spd);
    sl_news_speed = row_slider(rs, 30, 150, spd, on_news_speed_change);
    y += 86;

    lbl_news_status = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_news_status, lv_color_hex(settings.home_light_mode ? THEME_ACCENT_BLUE : theme_mix(THEME_ACCENT_BLUE, 0xffffff, 110)), 0);
    lv_obj_set_style_text_font(lbl_news_status, SF(18), 0);
    lv_obj_set_width(lbl_news_status, SX(800));
    lv_label_set_long_mode(lbl_news_status, LV_LABEL_LONG_WRAP);
    lv_label_set_text(lbl_news_status, "");
    lv_obj_align(lbl_news_status, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    y += 30;

    lv_obj_t * hint = lv_label_create(p);
    lv_obj_set_style_text_color(hint, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(hint, SF(18), 0);
    lv_obj_set_width(hint, SX(800));
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    lv_label_set_text(hint,
        tr("Koppen scrollen boven de verwachting; tik erop voor een QR-code die "
           "het artikel op je telefoon opent. Elke RSS/Atom-feed werkt "
           "(standaard: NOS Nieuws).",
           "Headlines scroll above the forecast; tap them to get a QR code that "
           "opens the article on your phone. Any RSS/Atom feed works "
           "(default: NOS Nieuws)."));
    lv_obj_align(hint, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    y += 70;

    lv_obj_t * btn = lv_btn_create(p);
    lv_obj_set_size(btn, SX(240), SY(50));
    lv_obj_align(btn, LV_ALIGN_TOP_LEFT, SX(4), SY(y));
    lv_obj_set_style_bg_color(btn, lv_color_hex(THEME_BTN_ACCENT), 0);
    lv_obj_add_event_cb(btn, on_news_apply, LV_EVENT_CLICKED, NULL);
    lv_obj_t * bl = lv_label_create(btn);
    lv_label_set_text(bl, tr("Toepassen & herstarten", "Apply & restart"));
    lv_obj_set_style_text_color(bl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_center(bl);
    y += 60;
}
