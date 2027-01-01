/*
 * WiFi screen — Settings -> WiFi.
 *
 * Through wifi.h (backlog #121 step A): the current link, a scan, connect
 * and disconnect; implemented on Eneco's hcb_netcon (wifi_eneco.c), or on
 * ReToon on its toon-wifi tool (retoon_wifi.c, which has no disconnect).
 * wifi_poll() in the refresh timer hands back what arrived. Internet
 * reachability is a genuinely external check (http_fetch) on a worker thread.
 *
 *   +- Huis-5G -----------------------------------------------------------+
 *   | 82 %   192.168.1.24   internet OK            [WiFi delen] [Verbreek] |   the network the Toon is on
 *   +---------------------------------------------------------------------+
 *   ANDERE NETWERKEN                                           [Zoek opnieuw]
 *   Huis-2.4G                                 slot  64 %            [Verbind]
 *   ...
 *
 * The list holds the other networks, each with its own Verbind button. Searching makes hcb_netcon re-init the
 * radio, so the Toon searches by itself only when it is not connected (nothing to lose); when it is connected
 * "Zoek opnieuw" does it. Popups have no "Annuleer": the left button says what stays (STYLEGUIDE, buttons rule 8).
 *
 * WPS: hcb_netcon does NOT expose WPS, and driving wpa_supplicant directly
 * behind hcb_netcon's back would fight its connection management — so WPS is
 * not offered.
 */
#include "screens.h"
#include "tile_wifiqr.h"   /* the share window */
#include "display.h"
#include "i18n.h"
#include "wifi.h"
#include "platform.h"
#include "http.h"
#include "settings.h"
#include "theme.h"
#include "ui_page.h"
#include "ui_form.h"
#include "ui_style.h"
#include "homey_parse.h"   /* hy_fold_text */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


#define MAX_AP WIFI_MAX_AP

typedef wifi_ap_t ap_t;

static lv_obj_t * scr_root   = NULL;
static lv_obj_t * body       = NULL;   /* everything below the header; rebuilt when the state changes */
static lv_obj_t * list_box   = NULL;
static lv_timer_t * refresh_timer = NULL;
static lv_obj_t * g_first_btn = NULL;  /* the Verbind button of the first row (sim tests) */

static ap_t g_ap[MAX_AP];
static int  g_ap_count = 0;
static char g_cur_ssid[48] = "";
static int  g_cur_quality = -1;
static char g_cur_ip[24] = "";
static char g_cur_bssid[18] = "";   /* the router it is connected to ("" = unknown) */
static volatile int g_internet = -1;   /* -1 unknown, 0 no, 1 yes */
static int  g_scanning = 0;      /* seconds since the scan was asked, 0 = none */
static int  g_scanned = 0;       /* a scan was asked since this screen opened */
static int  g_status_ticks = 0;
static int  g_status_known = 0;   /* 0 until the first real status response lands;
                                     keeps "querying..." up instead of flashing a
                                     false "not connected" before the query returns */
static char g_sig[200] = "";      /* what the body was built from */
static int  g_sim_link = 0;       /* the sim gave the link: keep it when the screen loads, and do not check the internet */

/* ===================================================================== */
/* Internet reachability (genuinely external — worker thread)            */
/* ===================================================================== */
static void * internet_thread(void * arg) {
    (void)arg;
    char tmp[64];
    /* Captive-portal style check: returns "success" (200, small body, no
     * redirect) when the internet is reachable. */
    int rc = http_fetch("http://detectportal.firefox.com/success.txt", tmp, sizeof tmp);
    g_internet = (rc == 0 && strstr(tmp, "success")) ? 1 : 0;
    return NULL;
}
static void kick_internet_check(void) {
    if (g_sim_link) return;                       /* the sim says what the link is: no real check */
    pthread_t t;
    if (pthread_create(&t, NULL, internet_thread, NULL) == 0) pthread_detach(t);
}

/* What arrived as the current link. */
static void apply_link(const wifi_link_t * link) {
    snprintf(g_cur_ssid, sizeof g_cur_ssid, "%s", link->ssid);
    if (link->quality >= 0) g_cur_quality = link->quality;
    snprintf(g_cur_ip, sizeof g_cur_ip, "%s", link->ip);
    snprintf(g_cur_bssid, sizeof g_cur_bssid, "%s", link->bssid);
    g_status_known = 1;   /* we now have a real answer to render */
}

/* ===================================================================== */
/* Settings tile: the link in one word                                   */
/* ===================================================================== */
/* The WiFi tile of the Settings grid shows how the link is: verbonden / zwak / geen internet / niet verbonden. The
 * grid calls wifi_tile_refresh() every few seconds; the WiFi screen polls for itself, so then it does nothing. */
void wifi_tile_refresh(void) {
    if (scr_root && lv_scr_act() == scr_root) return;
    static time_t last;
    time_t now = time(NULL);
    wifi_link_t l;
    memset(&l, 0, sizeof l);
    if (wifi_poll(&l, NULL, 0, NULL) == WIFI_EV_STATUS) apply_link(&l);
    if (now - last >= 15 || now < last) {
        last = now;
        wifi_request_status();
        kick_internet_check();
    }
}
/* The state for the tile (UI_STATE_*) with its word and a caption; -1 = not known yet (no marker). */
int wifi_current_link(char * ssid, size_t sn, int * quality) {
    if (sn) snprintf(ssid, sn, "%s", g_cur_ssid);
    if (quality) *quality = g_cur_quality;
    return g_status_known;
}

int wifi_tile_summary(char * caption, size_t cn, char * word, size_t wn) {
    if (!g_status_known) return -1;
    if (!g_cur_ssid[0] && !g_cur_ip[0]) {
        snprintf(word, wn, "%s", tr("uit", "off"));
        snprintf(caption, cn, "%s", tr("tik om te verbinden", "tap to connect"));
        return 3;
    }
    snprintf(caption, cn, "%s, %d %%", g_cur_ssid[0] ? g_cur_ssid : "WiFi", g_cur_quality < 0 ? 0 : g_cur_quality);
    hy_fold_text(caption);
    if (g_cur_quality >= 0 && g_cur_quality < 25) { snprintf(word, wn, "%s", tr("zwak", "weak")); return 2; }
    if (g_internet == 0)                          { snprintf(word, wn, "%s", tr("offline", "offline")); return 2; }
    snprintf(word, wn, "%s", tr("ok", "ok"));
    return 1;
}

/* ===================================================================== */
/* Connect                                                               */
/* ===================================================================== */
static ap_t       g_conn_ap;        /* the network being connected to, from the scan */
static int        g_conn_secs = 0;  /* seconds since a connect was sent, 0 = none */
static lv_obj_t * g_conn_ta = NULL;
static lv_obj_t * g_conn_modal = NULL;
static void rebuild(void);

static void conn_close(void) {
    if (g_conn_modal) { lv_obj_del(g_conn_modal); g_conn_modal = NULL; }
    g_conn_ta = NULL;
}
static void conn_send(const char * key) {
    /* the password as typed: wifi_eneco.c escapes it for hcb_netcon (this
     * used to drop < > & " ' here, silently making such a password wrong) */
    wifi_connect(&g_conn_ap, key);
    g_conn_secs = 1;
    g_status_ticks = 0;
    g_sig[0] = 0;
    rebuild();
}
static void on_conn_stay(lv_event_t * e) { (void)e; conn_close(); }
static void on_conn_go(lv_event_t * e) {
    (void)e;
    char key[96] = "";
    if (g_conn_ta) snprintf(key, sizeof key, "%s", lv_textarea_get_text(g_conn_ta));
    conn_close();
    conn_send(key);
}
static void on_conn_open_yes(lv_event_t * e) { (void)e; conn_send(""); }       /* an open network: no key */
static void on_show_pw(lv_event_t * e) {
    if (g_conn_ta) lv_textarea_set_password_mode(g_conn_ta, !lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
}

/* The left button of a popup says what stays as it is: no "Annuleer". */
static void stay_text(char * out, size_t n) {
    if (g_cur_ssid[0]) snprintf(out, n, tr("Behoud %s", "Keep %s"), g_cur_ssid);
    else               snprintf(out, n, "%s", tr("Kies een ander netwerk", "Pick another network"));
    hy_fold_text(out);
}

static void open_connect_modal(ap_t * a) {
    g_conn_ap = *a;
    char stay[110], go[110], nm[64];
    snprintf(nm, sizeof nm, "%.47s", a->ssid);
    hy_fold_text(nm);
    stay_text(stay, sizeof stay);
    snprintf(go, sizeof go, tr("Verbind met %s", "Connect to %s"), nm);

    if (!a->secured) {
        /* an open network: nothing to type, but anybody can use it, so the popup says so */
        char title[110], text[200];
        snprintf(title, sizeof title, tr("%s is een open netwerk", "%s is an open network"), nm);
        if (g_cur_ssid[0]) snprintf(text, sizeof text, tr("Iedereen in de buurt kan dit netwerk gebruiken. De Toon verlaat %s.",
                                                          "Anyone nearby can use this network. The Toon leaves %s."), g_cur_ssid);
        else               snprintf(text, sizeof text, "%s", tr("Iedereen in de buurt kan dit netwerk gebruiken.", "Anyone nearby can use this network."));
        hy_fold_text(text);
        g_conn_modal = ui_form_dialog(scr_root, title, text, stay, go, 0, on_conn_open_yes, NULL);
        g_conn_modal = NULL;                          /* the dialog closes itself with its buttons */
        return;
    }

    g_conn_modal = lv_obj_create(scr_root);
    lv_obj_set_size(g_conn_modal, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(g_conn_modal, 0, 0);
    lv_obj_set_style_bg_color(g_conn_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_conn_modal, LV_OPA_70, 0);
    lv_obj_set_style_border_width(g_conn_modal, 0, 0);
    lv_obj_set_style_pad_all(g_conn_modal, 0, 0);       /* the card is placed from the screen edges */
    lv_obj_clear_flag(g_conn_modal, LV_OBJ_FLAG_SCROLLABLE);
    ui_page_raise_header(scr_root);                  /* the X still closes the screen */

    /* Near-fullscreen card so the keyboard gets usable key sizes (esp. on the 800x480 Toon 1). Title, password
     * field, keyboard and buttons are stacked from measured heights so nothing overlaps. */
    const int pad = 12;
    int card_w = LV_HOR_RES - 16;
    int card_h = LV_VER_RES - SY(70) - 8;              /* below the page header: its title and X stay visible */

    lv_obj_t * card = lv_obj_create(g_conn_modal);
    lv_obj_set_size(card, card_w, card_h);
    lv_obj_align(card, LV_ALIGN_BOTTOM_MID, 0, -8);
    lv_obj_set_style_bg_color(card, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_set_style_pad_all(card, pad, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * t = lv_label_create(card);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(t, SF(22), 0);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_width(t, card_w - 2 * pad);
    lv_label_set_text(t, nm);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);

    const int gap = 8;
    int content_w = card_w - 2 * pad;
    int content_h = card_h - 2 * pad;
    g_conn_ta = lv_textarea_create(card);
    lv_textarea_set_one_line(g_conn_ta, true);
    lv_textarea_set_password_mode(g_conn_ta, true);
    lv_textarea_set_placeholder_text(g_conn_ta, tr("wachtwoord", "password"));
    lv_obj_set_style_text_font(g_conn_ta, SF(20), 0);
    lv_obj_set_width(g_conn_ta, content_w - SX(190));
    lv_obj_update_layout(card);
    int ta_y = lv_obj_get_height(t) + gap;
    lv_obj_align(g_conn_ta, LV_ALIGN_TOP_LEFT, 0, ta_y);
    lv_obj_update_layout(card);
    int ta_h = lv_obj_get_height(g_conn_ta);

    lv_obj_t * sw = lv_switch_create(card);                /* "Toon wachtwoord" */
    lv_obj_set_size(sw, SX(56), SY(30));
    lv_obj_align(sw, LV_ALIGN_TOP_RIGHT, 0, ta_y + (ta_h - SY(30)) / 2);
    lv_obj_add_event_cb(sw, on_show_pw, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_t * sl = lv_label_create(card);
    lv_obj_set_style_text_color(sl, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(sl, SF(14), 0);
    lv_label_set_text(sl, tr("Toon", "Show"));
    lv_obj_align_to(sl, sw, LV_ALIGN_OUT_LEFT_MID, -SX(8), 0);

    int kb_y = ta_y + ta_h + gap;
    int kb_h = content_h - kb_y - SY(UI_FORM_BTN_H) - gap;
    lv_obj_t * kb = lv_keyboard_create(card);
    lv_obj_set_style_text_font(kb, SF(20), 0);
    lv_obj_set_size(kb, content_w, kb_h);
    lv_obj_align(kb, LV_ALIGN_TOP_LEFT, 0, kb_y);
    lv_keyboard_set_textarea(kb, g_conn_ta);

    lv_obj_t * bs = ui_form_button(card, stay, 300, UI_FORM_BTN_SEC, on_conn_stay, NULL);
    lv_obj_align(bs, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_t * bg = ui_form_button(card, go, 300, UI_OK_BG, on_conn_go, NULL);
    lv_obj_align(bg, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
}

/* Headless sim: no wifi scan results, so open the connect modal directly. */
void screen_wifi_sim_connect(const char * ssid) {
    static ap_t a;
    snprintf(a.ssid, sizeof a.ssid, "%s", ssid);
    a.secured = 1;
    open_connect_modal(&a);
}

/* Headless sim: a list of scan results (SIM_DATA=full|long|extreme), so the list rows can be
 * checked. long_names: 36-character names, longer than a real SSID can be (32), as the worst
 * case for a row. Call before screen_wifi_create(). */
void screen_wifi_sim_aps(int long_names) {
    static const struct { const char * ssid; int q, dbm, sec; } A[] = {
        { "Thuisnetwerk", 92, -48, 1 }, { "Buren-5G", 71, -62, 1 }, { "FRITZ!Box 7590 KL", 55, -70, 1 },
        { "Ziggo-Gast", 38, -78, 0 }, { "KPN-2G-Kamer", 22, -88, 1 },
    };
    g_ap_count = (int)(sizeof A / sizeof A[0]);
    for (int i = 0; i < g_ap_count; i++) {
        ap_t * a = &g_ap[i];
        memset(a, 0, sizeof *a);
        if (long_names) snprintf(a->ssid, sizeof a->ssid, "Familie van der Heijden-Smits 5GHz %d", i);   /* 36 chars */
        else            snprintf(a->ssid, sizeof a->ssid, "%s", A[i].ssid);
        a->quality = A[i].q; a->signal_dbm = A[i].dbm; a->secured = A[i].sec;
        snprintf(a->auth, sizeof a->auth, "%s", A[i].sec ? "WPA2-PSK" : "OPEN");
        snprintf(a->bssid, sizeof a->bssid, "aa:bb:cc:dd:ee:%02x", i);
    }
    g_scanned = 1;
}

/* Headless sim: the link the Toon is on (ssid "" = not connected), as hcb_netcon would have answered. internet:
 * -1 not known, 0 no, 1 yes. */
void screen_wifi_sim_link(const char * ssid, int quality, const char * ip, int internet) {
    wifi_link_t l;
    memset(&l, 0, sizeof l);
    snprintf(l.ssid, sizeof l.ssid, "%s", ssid);
    snprintf(l.ip, sizeof l.ip, "%s", ip);
    l.quality = quality;
    apply_link(&l);
    g_internet = internet;
    g_sim_link = 1;
}
lv_obj_t * screen_wifi_sim_first_button(void) { return g_first_btn; }

static void on_ap_clicked(lv_event_t * e) {
    open_connect_modal((ap_t *)lv_event_get_user_data(e));
}

/* ===================================================================== */
/* Scan                                                                  */
/* ===================================================================== */
static void on_scan(lv_event_t * e) {
    (void)e;
    if (g_scanning) return;
    g_scanning = 1;
    g_scanned = 1;
    wifi_request_scan();
    g_sig[0] = 0;
    rebuild();
}

/* ===================================================================== */
/* Disconnect (with confirm — it drops the Toon off the network)         */
/* ===================================================================== */
static void on_disc_confirm(lv_event_t * e) {
    (void)e;
    wifi_disconnect();
    g_cur_ssid[0] = 0; g_cur_ip[0] = 0; g_internet = -1; g_status_ticks = 0;
    g_status_known = 1;   /* deliberate disconnect: "not connected" is correct now */
    g_scanned = 0;        /* not connected: the Toon searches again by itself */
    g_sig[0] = 0;
    rebuild();
}
static void on_disconnect(lv_event_t * e) {
    (void)e;
    char title[110], stay[110], nm[64];
    snprintf(nm, sizeof nm, "%s", g_cur_ssid[0] ? g_cur_ssid : "WiFi");
    hy_fold_text(nm);
    snprintf(title, sizeof title, tr("Verbinding met %s verbreken?", "Disconnect from %s?"), nm);
    snprintf(stay, sizeof stay, tr("Behoud %s", "Keep %s"), nm);
    ui_form_dialog(scr_root, title, tr("De Toon blijft werken, maar zonder internet. Ook je telefoon en computer kunnen de Toon dan niet meer bereiken.",
                                       "The Toon keeps working, but without internet. Your phone and computer cannot reach the Toon either."),
                   stay, tr("Verbreek de verbinding", "Disconnect"), UI_BAD_BG, on_disc_confirm, NULL);
}
static void on_share(lv_event_t * e) { (void)e; wq_show_big(); }

/* ===================================================================== */
/* The body                                                              */
/* ===================================================================== */
static lv_obj_t * mk_label(lv_obj_t * parent, const char * text, int font, uint32_t col) {
    lv_obj_t * l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, SF(font), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    lv_label_set_text(l, text);
    return l;
}
static int is_connected_ap(const ap_t * a) {
    /* the same name on two routers: only the one it is connected to */
    return g_cur_ssid[0] && !strcmp(a->ssid, g_cur_ssid) && (!g_cur_bssid[0] || !a->bssid[0] || !strcmp(a->bssid, g_cur_bssid));
}

static void build_rows(void) {
    g_first_btn = NULL;
    lv_obj_clean(list_box);
    int shown = 0;
    for (int i = 0; i < g_ap_count; i++) {
        ap_t * a = &g_ap[i];
        if (is_connected_ap(a)) continue;                /* it is in the block above */
        lv_obj_t * row = lv_obj_create(list_box);
        lv_obj_set_size(row, LV_PCT(100), SY(64));
        lv_obj_set_style_bg_color(row, lv_color_hex(THEME_CARD_BG), 0);
        lv_obj_set_style_border_color(row, lv_color_hex(THEME_BORDER), 0);
        lv_obj_set_style_border_width(row, settings.home_light_mode ? 1 : 0, 0);
        lv_obj_set_style_radius(row, 12, 0);
        lv_obj_set_style_pad_all(row, 0, 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        char nm[64];
        snprintf(nm, sizeof nm, "%s", a->ssid);
        hy_fold_text(nm);
        lv_obj_t * n = mk_label(row, nm, 20, THEME_TEXT_HI);
        lv_label_set_long_mode(n, LV_LABEL_LONG_DOT);
        lv_obj_set_width(n, SX(470));
        lv_obj_align(n, LV_ALIGN_LEFT_MID, SX(16), 0);

        lv_obj_t * b = ui_form_button(row, tr("Verbind", "Connect"), 140, THEME_ACCENT_BLUE, on_ap_clicked, a);
        lv_obj_align(b, LV_ALIGN_RIGHT_MID, -SX(10), 0);
        if (!g_first_btn) g_first_btn = b;

        char meta[48];
        snprintf(meta, sizeof meta, "%s%d %%", a->secured ? LV_SYMBOL_KEYBOARD "  " : "", a->quality);
        lv_obj_t * m = mk_label(row, meta, 16, THEME_TEXT_DIM);
        lv_obj_align(m, LV_ALIGN_RIGHT_MID, -SX(10 + 140 + 16), 0);
        shown++;
    }
    if (!shown) {
        const char * t = g_scanning ? tr("Zoekt netwerken ...", "Searching for networks ...")
                       : g_scanned  ? tr("Geen andere netwerken gevonden.", "No other networks found.")
                                    : tr("Kies Zoek opnieuw om netwerken in de buurt te tonen.", "Tap Search again to list the networks nearby.");
        lv_obj_t * l = mk_label(list_box, t, 16, THEME_TEXT_DIM);
        lv_obj_set_style_pad_top(l, SY(6), 0);
    }
}

static void rebuild(void) {
    if (!scr_root || !body) return;
    lv_obj_clean(body);
    g_first_btn = NULL;
    int connected = g_cur_ssid[0] || g_cur_ip[0];
    int bh = connected ? 84 : 72;

    /* the block: the network the Toon is on */
    lv_obj_t * blk = lv_obj_create(body);
    lv_obj_remove_style_all(blk);
    lv_obj_set_size(blk, SX(980), SY(bh));
    lv_obj_set_pos(blk, SX(22), SY(8));
    lv_obj_set_style_bg_color(blk, lv_color_hex(THEME_ROW_BG), 0);
    lv_obj_set_style_bg_opa(blk, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(blk, 12, 0);
    lv_obj_clear_flag(blk, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    char nm[64];
    if (connected) snprintf(nm, sizeof nm, "%s", g_cur_ssid[0] ? g_cur_ssid : "WiFi");
    else           snprintf(nm, sizeof nm, "%s", g_status_known ? tr("Niet verbonden", "Not connected") : tr("WiFi", "WiFi"));
    hy_fold_text(nm);
    lv_obj_t * t = mk_label(blk, nm, 22, THEME_TEXT_HI);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_width(t, SX(540));
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, SX(16), SY(connected ? 10 : 8));

    char line[160];
    uint32_t col = THEME_TEXT_DIM;
    if (g_conn_secs > 0) {
        snprintf(line, sizeof line, tr("Verbinden met %s ... (%d s)", "Connecting to %s ... (%d s)"), g_conn_ap.ssid, g_conn_secs);
        col = UI_AMBER;
    } else if (connected) {
        int q = g_cur_quality < 0 ? 0 : g_cur_quality;
        const char * net = g_internet == 1 ? tr("internet OK", "internet OK")
                         : g_internet == 0 ? tr("geen internet", "no internet") : tr("controleren ...", "checking ...");
        snprintf(line, sizeof line, "%d %%   %s   %s", q, g_cur_ip[0] ? g_cur_ip : "-", net);
        col = g_internet == 0 || q < 25 ? UI_AMBER : g_internet == 1 ? UI_OK : THEME_TEXT_DIM;
    } else if (!g_status_known) {
        snprintf(line, sizeof line, "%s", tr("opvragen ...", "querying ..."));
    } else if (g_scanning) {
        snprintf(line, sizeof line, "%s", tr("Zoekt netwerken ...", "Searching for networks ..."));
    } else {
        snprintf(line, sizeof line, "%s", tr("Kies een netwerk.", "Pick a network."));
        col = UI_AMBER;
    }
    hy_fold_text(line);
    lv_obj_t * s = mk_label(blk, line, 16, col);
    lv_label_set_long_mode(s, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s, SX(540));
    lv_obj_align(s, LV_ALIGN_TOP_LEFT, SX(16), SY(connected ? 48 : 40));

    if (connected) {                                   /* Verbreek at the far right, WiFi delen left of it */
        int x = 12;
        if (!platform_is_retoon()) {                   /* toon-wifi has no disconnect */
            lv_obj_t * b = ui_form_button(blk, tr("Verbreek", "Disconnect"), 150, UI_BAD_BG, on_disconnect, NULL);
            lv_obj_align(b, LV_ALIGN_RIGHT_MID, -SX(x), 0);
            x += 150 + 8;
        }
        lv_obj_t * sh = ui_form_button(blk, tr("WiFi delen", "Share WiFi"), 170, UI_FORM_BTN_SEC, on_share, NULL);
        lv_obj_align(sh, LV_ALIGN_RIGHT_MID, -SX(x), 0);
    } else {
        lv_obj_t * sh = ui_form_button(blk, tr("WiFi delen", "Share WiFi"), 170, UI_FORM_BTN_SEC, on_share, NULL);
        lv_obj_align(sh, LV_ALIGN_RIGHT_MID, -SX(12), 0);
    }

    /* the heading of the list and the search button */
    int hy = 8 + bh + 12;
    lv_obj_t * h = mk_label(body, connected ? tr("ANDERE NETWERKEN", "OTHER NETWORKS") : tr("NETWERKEN IN DE BUURT", "NETWORKS NEARBY"),
                            12, THEME_TEXT_DIM);
    lv_obj_set_pos(h, SX(26), SY(hy + 18));
    lv_obj_t * sb = ui_form_button(body, g_scanning ? tr("Zoekt ...", "Searching ...") : tr("Zoek opnieuw", "Search again"), 190,
                                   UI_FORM_BTN_SEC, on_scan, NULL);
    lv_obj_set_pos(sb, SX(22 + 980 - 190), SY(hy));

    /* the list: the other networks, each with Verbind */
    int ly = hy + UI_FORM_BTN_H + 8;
    int foot = connected ? 34 : 0;
    list_box = lv_obj_create(body);
    lv_obj_set_size(list_box, SX(980), SY(600 - 70 - ly - foot - 6));
    lv_obj_set_pos(list_box, SX(22), SY(ly));
    lv_obj_set_style_bg_opa(list_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(list_box, 0, 0);
    lv_obj_set_style_pad_all(list_box, 0, 0);
    lv_obj_set_style_pad_row(list_box, 8, 0);
    lv_obj_set_flex_flow(list_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(list_box, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list_box, LV_SCROLLBAR_MODE_AUTO);
    build_rows();

    if (connected) {                                   /* why the Toon does not search by itself */
        lv_obj_t * f = mk_label(body, tr("Zoeken laat de WiFi even wegvallen. Daarom zoekt de Toon niet zelf zolang hij verbonden is.",
                                         "Searching makes the WiFi drop for a moment. That is why the Toon does not search by itself while it is connected."),
                                12, THEME_TEXT_DIM);
        lv_obj_set_width(f, SX(980));
        lv_label_set_long_mode(f, LV_LABEL_LONG_WRAP);
        lv_obj_set_pos(f, SX(26), SY(600 - 70 - foot + 2));
    }
    snprintf(g_sig, sizeof g_sig, "%d|%s|%s|%d|%s|%d|%d|%d|%d", g_status_known, g_cur_ssid, g_cur_bssid, g_cur_quality, g_cur_ip,
             (int)g_internet, g_scanning > 0, g_ap_count, g_conn_secs > 0 ? g_conn_secs : 0);
}

static void refresh_cb(lv_timer_t * t) {
    (void)t;
    if (!scr_root || lv_scr_act() != scr_root) return;
    wifi_link_t link;
    int nap = 0;
    int ev = wifi_poll(&link, g_ap, MAX_AP, &nap);
    if (ev != WIFI_EV_NONE) {
        if (ev == WIFI_EV_SCAN) {
            g_ap_count = nap;
            for (int i = 0; i < g_ap_count; i++)        /* strongest first */
                for (int j = i + 1; j < g_ap_count; j++)
                    if (g_ap[j].quality > g_ap[i].quality) { ap_t x = g_ap[i]; g_ap[i] = g_ap[j]; g_ap[j] = x; }
            g_scanning = 0;
        } else {
            apply_link(&link);
            /* a connect that arrived: replace "Verbinden met ..." */
            if (g_conn_secs > 0 && link.ssid[0] && !strcmp(link.ssid, g_conn_ap.ssid)) g_conn_secs = 0;
        }
    }
    /* no connection after the stock software's 78 s: say so (in the block, in orange) */
    if (g_conn_secs > 0 && ++g_conn_secs > 78) g_conn_secs = 0;

    /* Periodic status refresh (~5 s) + internet recheck; not while a scan
     * runs (hcb_netcon is busy re-initialising the radio), but at most for
     * 20 s, in case the scan answer never comes. */
    if (g_scanning && ++g_scanning > 20) g_scanning = 0;
    if (g_scanning) {
        /* wait for the scan */
    } else if (g_status_ticks <= 0) {
        wifi_request_status();
        kick_internet_check();
        g_status_ticks = 5;
    } else {
        g_status_ticks--;
    }

    /* Not connected, and no search yet: the Toon searches by itself (nothing to lose). A connected Toon waits for the button. */
    if (g_status_known && !g_cur_ssid[0] && !g_cur_ip[0] && !g_scanned && !g_scanning && g_conn_secs == 0) {
        g_scanning = 1; g_scanned = 1;
        wifi_request_scan();
    }

    char sig[sizeof g_sig];
    snprintf(sig, sizeof sig, "%d|%s|%s|%d|%s|%d|%d|%d|%d", g_status_known, g_cur_ssid, g_cur_bssid, g_cur_quality, g_cur_ip,
             (int)g_internet, g_scanning > 0, g_ap_count, g_conn_secs > 0 ? g_conn_secs : 0);
    if (strcmp(sig, g_sig)) rebuild();
}

/* ===================================================================== */
/* Screen build                                                          */
/* ===================================================================== */
static void on_scr_event(lv_event_t * e) {
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_SCREEN_LOADED) {
        if (refresh_timer) lv_timer_resume(refresh_timer);
        g_status_ticks = 0;
        g_scanning = 0;
        g_scanned = g_ap_count > 0 && (g_cur_ssid[0] || g_cur_ip[0]);   /* a list of an earlier visit is good enough while connected */
        if (!g_sim_link) g_status_known = 0;   /* show "querying..." until the fresh query returns */
        g_sig[0] = 0;
        rebuild();
    } else if (c == LV_EVENT_SCREEN_UNLOADED) {
        if (refresh_timer) lv_timer_pause(refresh_timer);
    }
}

static int scr_light_mode = -1;

lv_obj_t * screen_wifi_create(void) {
    if (scr_root && scr_light_mode == THEME_KEY) return scr_root;
    if (scr_root) { lv_obj_del(scr_root); scr_root = NULL; body = list_box = g_first_btn = NULL; }
    /* Rebuild (light-mode/theme toggle): the old timer must go too, or one
     * more paused timer leaks per toggle. */
    if (refresh_timer) { lv_timer_del(refresh_timer); refresh_timer = NULL; }
    scr_light_mode = THEME_KEY;

    /* ui_page: title left, X right (ui_pop). No header buttons: the network and what to do with it are in the block. */
    ui_page_t pg = ui_page_create("WiFi", 0);
    scr_root = pg.root;
    lv_obj_add_event_cb(scr_root, on_scr_event, LV_EVENT_SCREEN_LOADED,   NULL);
    lv_obj_add_event_cb(scr_root, on_scr_event, LV_EVENT_SCREEN_UNLOADED, NULL);

    body = lv_obj_create(scr_root);
    lv_obj_remove_style_all(body);
    lv_obj_set_size(body, LV_HOR_RES, LV_VER_RES - SY(70));
    lv_obj_set_pos(body, 0, SY(70));
    lv_obj_clear_flag(body, LV_OBJ_FLAG_SCROLLABLE);
    g_sig[0] = 0;
    g_scanned = g_ap_count > 0 ? 1 : 0;                /* the sim brings a list before the screen opens */
    rebuild();

    refresh_timer = lv_timer_create(refresh_cb, 1000, NULL);
    return scr_root;
}
