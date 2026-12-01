/*
 * WiFi screen — Settings -> WiFi.
 *
 * Native BoxTalk path via boxtalk.c to hcb_netcon (the Toon's network
 * manager, serviceId NetworkInformation, destuuid qb-...:hcb_netcon):
 *   GetWirelessNetworkInformation  -> current link (SSID/signal/IP)
 *   GetWirelessNetworks            -> scan results (briefly re-inits wlan0)
 *   SetWirelessNetworkInformation  -> connect (SSID + EncryptionKey)
 * Responses land in netcon_response_buf; we poll netcon_response_ready in the
 * refresh timer and parse on the UI thread. Internet-reachability is a
 * genuinely external check (http_fetch to 1.1.1.1) run on a worker thread.
 *
 * WPS: hcb_netcon does NOT expose WPS, and driving wpa_supplicant directly
 * behind hcb_netcon's back would fight its connection management — so WPS is
 * shown as unsupported rather than implemented unsafely.
 */
#include "screens.h"
#include "tile_wifiqr.h"   /* QR-code button */
#include "display.h"
#include "i18n.h"
#include "boxtalk.h"
#include "platform.h"
#include "http.h"
#include "settings.h"
#include "theme.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COL_BG       THEME_BG
#define COL_CARD     THEME_CARD_BG
#define COL_TEXT_HI  THEME_TEXT_HI
#define COL_TEXT_DIM THEME_TEXT_DIM
#define COL_OK       (settings.home_light_mode ? 0x16a34a : 0x2e6e3a)
#define COL_WARN     (settings.home_light_mode ? 0xdc2626 : 0x6e3a3a)
#define COL_OFF      THEME_OFF
#define COL_ACCENT   THEME_BTN_ACCENT

#define MAX_AP 32

typedef struct {
    char ssid[48];
    int  quality;     /* 0..100 */
    int  signal_dbm;
    int  secured;     /* 0 = open, 1 = encrypted */
} ap_t;

static lv_obj_t * scr_root   = NULL;
static lv_obj_t * lbl_status = NULL;   /* connected SSID + signal + internet */
static lv_obj_t * lbl_hint   = NULL;
static lv_obj_t * list_box   = NULL;
static lv_obj_t * btn_scan_lbl = NULL;
static lv_timer_t * refresh_timer = NULL;

static ap_t g_ap[MAX_AP];
static int  g_ap_count = 0;
static char g_cur_ssid[48] = "";
static int  g_cur_quality = -1;
static char g_cur_ip[24] = "";
static volatile int g_internet = -1;   /* -1 unknown, 0 no, 1 yes */
static int  g_scanning = 0;
static int  g_status_ticks = 0;
static int  g_status_known = 0;   /* 0 until the first real status response lands;
                                     keeps "querying..." up instead of flashing a
                                     false "not connected" before the query returns */

/* ===================================================================== */
/* XML helper                                                            */
/* ===================================================================== */
static int xml_elem(const char * src, const char * end, const char * key,
                    char * out, size_t outsz) {
    char open[40]; snprintf(open, sizeof open, "<%s>", key);
    const char * p = strstr(src, open);
    if (!p || p >= end) { if (out && outsz) out[0] = 0; return 0; }
    p += strlen(open);
    char close[40]; snprintf(close, sizeof close, "</%s>", key);
    const char * q = strstr(p, close);
    if (!q || q > end) { if (out && outsz) out[0] = 0; return 0; }
    size_t n = (size_t)(q - p);
    if (n + 1 > outsz) n = outsz - 1;
    if (out) { memcpy(out, p, n); out[n] = 0; }
    return 1;
}

/* "78/100" -> 78 ; "-61 dBm" -> -61 */
static int parse_lead_int(const char * s) {
    while (*s == ' ' || *s == '\t') s++;
    return atoi(s);
}

/* ===================================================================== */
/* Response parsing                                                      */
/* ===================================================================== */
static void parse_status(const char * buf) {
    const char * end = buf + strlen(buf);
    char tmp[64];
    if (xml_elem(buf, end, "SSID", g_cur_ssid, sizeof g_cur_ssid) ||
        xml_elem(buf, end, "ESSID", g_cur_ssid, sizeof g_cur_ssid)) {}
    if (xml_elem(buf, end, "Link_Quality", tmp, sizeof tmp))
        g_cur_quality = parse_lead_int(tmp);
    xml_elem(buf, end, "ipAddress", g_cur_ip, sizeof g_cur_ip);
}

static void parse_scan(const char * buf) {
    g_ap_count = 0;
    const char * end = buf + strlen(buf);
    const char * scan = buf;
    while (g_ap_count < MAX_AP) {
        const char * a0 = strstr(scan, "<WirelessNetwork>");
        if (!a0 || a0 >= end) break;
        const char * a1 = strstr(a0, "</WirelessNetwork>");
        if (!a1) break;
        a0 += strlen("<WirelessNetwork>");

        ap_t * a = &g_ap[g_ap_count];
        memset(a, 0, sizeof *a);
        char tmp[64];
        if (!xml_elem(a0, a1, "ESSID", a->ssid, sizeof a->ssid) || !a->ssid[0]) {
            scan = a1 + strlen("</WirelessNetwork>");
            continue;
        }
        if (xml_elem(a0, a1, "Quality", tmp, sizeof tmp)) a->quality = parse_lead_int(tmp);
        if (xml_elem(a0, a1, "Signal", tmp, sizeof tmp))  a->signal_dbm = parse_lead_int(tmp);
        if (xml_elem(a0, a1, "Auth", tmp, sizeof tmp))
            a->secured = (strcmp(tmp, "OPEN") != 0 && tmp[0]);
        else
            a->secured = 1;
        g_ap_count++;
        scan = a1 + strlen("</WirelessNetwork>");
    }
}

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
    pthread_t t;
    if (pthread_create(&t, NULL, internet_thread, NULL) == 0) pthread_detach(t);
}

/* ===================================================================== */
/* Connect modal                                                         */
/* ===================================================================== */
static char       g_conn_ssid[48];
static lv_obj_t * g_conn_ta = NULL;
static lv_obj_t * g_conn_modal = NULL;

static void conn_close(void) {
    if (g_conn_modal) { lv_obj_del(g_conn_modal); g_conn_modal = NULL; }
    g_conn_ta = NULL;
}
static void on_conn_cancel(lv_event_t * e) { (void)e; conn_close(); }
static void on_conn_go(lv_event_t * e) {
    (void)e;
    char key[96] = "";
    if (g_conn_ta) {
        const char * src = lv_textarea_get_text(g_conn_ta);
        size_t o = 0;
        for (const char * p = src; *p && o + 1 < sizeof key; p++) {
            unsigned char c = (unsigned char)*p;
            if (c == '<' || c == '>' || c == '&' || c == '"' || c == '\'' || c < 0x20) continue;
            key[o++] = (char)c;
        }
        key[o] = 0;
    }
    boxtalk_wifi_connect(g_conn_ssid, key);
    lv_label_set_text_fmt(lbl_hint, tr("Verbinden met %s ...", "Connecting to %s ..."), g_conn_ssid);
    g_status_ticks = 0;
    conn_close();
}

static void open_connect_modal(ap_t * a) {
    snprintf(g_conn_ssid, sizeof g_conn_ssid, "%s", a->ssid);

    g_conn_modal = lv_obj_create(scr_root);
    lv_obj_set_size(g_conn_modal, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(g_conn_modal, 0, 0);
    lv_obj_set_style_bg_color(g_conn_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_conn_modal, LV_OPA_70, 0);
    lv_obj_set_style_border_width(g_conn_modal, 0, 0);
    lv_obj_clear_flag(g_conn_modal, LV_OBJ_FLAG_SCROLLABLE);

    /* Secured: near-fullscreen card so the keyboard gets usable key sizes
     * (esp. on the 800x480 Toon 1). Title, password field, keyboard and
     * buttons are stacked from measured heights so nothing overlaps. */
    const int pad = 12;
    int card_w = a->secured ? LV_HOR_RES - 16 : SX(660);
    int card_h = a->secured ? LV_VER_RES - 16 : SY(340);

    lv_obj_t * card = lv_obj_create(g_conn_modal);
    lv_obj_set_size(card, card_w, card_h);
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(COL_CARD), 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_set_style_pad_all(card, pad, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * t = lv_label_create(card);
    lv_obj_set_style_text_color(t, lv_color_hex(COL_TEXT_HI), 0);
    lv_obj_set_style_text_font(t, SF(22), 0);
    lv_label_set_text_fmt(t, tr("Verbind met %s", "Connect to %s"), a->ssid);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);

    if (a->secured) {
        const int gap = 8;
        int content_w = card_w - 2 * pad;
        int content_h = card_h - 2 * pad;

        g_conn_ta = lv_textarea_create(card);
        lv_textarea_set_one_line(g_conn_ta, true);
        lv_textarea_set_password_mode(g_conn_ta, true);
        lv_textarea_set_placeholder_text(g_conn_ta, tr("wachtwoord", "password"));
        lv_obj_set_style_text_font(g_conn_ta, SF(20), 0);
        lv_obj_set_width(g_conn_ta, content_w);
        lv_obj_update_layout(card);
        int ta_y = lv_obj_get_height(t) + gap;
        lv_obj_align(g_conn_ta, LV_ALIGN_TOP_LEFT, 0, ta_y);
        lv_obj_update_layout(card);

        int kb_y = ta_y + lv_obj_get_height(g_conn_ta) + gap;
        int kb_h = content_h - kb_y - SY(44) - gap;
        lv_obj_t * kb = lv_keyboard_create(card);
        lv_obj_set_style_text_font(kb, SF(20), 0);
        lv_obj_set_size(kb, content_w, kb_h);
        lv_obj_align(kb, LV_ALIGN_TOP_LEFT, 0, kb_y);
        lv_keyboard_set_textarea(kb, g_conn_ta);
    } else {
        lv_obj_t * o = lv_label_create(card);
        lv_obj_set_style_text_color(o, lv_color_hex(COL_TEXT_DIM), 0);
        lv_obj_set_style_text_font(o, SF(18), 0);
        lv_label_set_text(o, tr("Open netwerk - geen wachtwoord nodig.", "Open network - no password needed."));
        lv_obj_align(o, LV_ALIGN_CENTER, 0, 0);
    }

    lv_obj_t * go = lv_btn_create(card);
    lv_obj_set_size(go, SX(150), SY(44));
    lv_obj_align(go, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_set_style_bg_color(go, lv_color_hex(COL_OK), 0);
    lv_obj_add_event_cb(go, on_conn_go, LV_EVENT_CLICKED, NULL);
    lv_obj_t * gl = lv_label_create(go); lv_label_set_text(gl, tr("Verbind", "Connect"));
    lv_obj_center(gl);

    lv_obj_t * cancel = lv_btn_create(card);
    lv_obj_set_size(cancel, SX(130), SY(44));
    lv_obj_align(cancel, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_bg_color(cancel, lv_color_hex(COL_OFF), 0);
    lv_obj_add_event_cb(cancel, on_conn_cancel, LV_EVENT_CLICKED, NULL);
    lv_obj_t * cl = lv_label_create(cancel); lv_label_set_text(cl, tr("Annuleer", "Cancel"));
    lv_obj_center(cl);
}

/* Headless sim: no wifi scan results, so open the connect modal directly. */
void screen_wifi_sim_connect(const char * ssid) {
    static ap_t a;
    snprintf(a.ssid, sizeof a.ssid, "%s", ssid);
    a.secured = 1;
    open_connect_modal(&a);
}

static void on_ap_clicked(lv_event_t * e) {
    open_connect_modal((ap_t *)lv_event_get_user_data(e));
}

/* ===================================================================== */
/* Scan button                                                           */
/* ===================================================================== */
static void on_scan(lv_event_t * e) {
    (void)e;
    g_scanning = 1;
    boxtalk_wifi_scan();
    lv_label_set_text(lbl_hint, tr("Scannen... (wifi valt even kort weg)", "Scanning... (wifi may blip for a moment)"));
}

/* ===================================================================== */
/* Disconnect (with confirm — it drops the Toon off the network)         */
/* ===================================================================== */
static lv_obj_t * g_disc_modal = NULL;
static void disc_close(void) {
    if (g_disc_modal) { lv_obj_del(g_disc_modal); g_disc_modal = NULL; }
}
static void on_disc_cancel(lv_event_t * e) { (void)e; disc_close(); }
static void on_disc_confirm(lv_event_t * e) {
    (void)e;
    if (platform_is_retoon()) {             /* ReToon's toon-wifi has no disconnect */
        if (lbl_hint) lv_label_set_text(lbl_hint,
            tr("Loskoppelen kan niet op ReToon. Kies een ander netwerk via Scan.",
               "Disconnecting is not possible on ReToon. Choose another network via Scan."));
        disc_close();
        return;
    }
    boxtalk_wifi_disconnect();
    if (lbl_hint) lv_label_set_text(lbl_hint,
        tr("Verbinding verbroken. Tik op Scan om opnieuw te verbinden.", "Disconnected. Tap Scan to reconnect."));
    g_cur_ssid[0] = 0; g_internet = -1; g_status_ticks = 0;
    g_status_known = 1;   /* deliberate disconnect: "not connected" is correct now */
    disc_close();
}
static void on_disconnect(lv_event_t * e) {
    (void)e;
    g_disc_modal = lv_obj_create(scr_root);
    lv_obj_set_size(g_disc_modal, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(g_disc_modal, 0, 0);
    lv_obj_set_style_bg_color(g_disc_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_disc_modal, LV_OPA_70, 0);
    lv_obj_set_style_border_width(g_disc_modal, 0, 0);
    lv_obj_clear_flag(g_disc_modal, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * card = lv_obj_create(g_disc_modal);
    lv_obj_set_size(card, SX(640), SY(240));
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(COL_CARD), 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * t = lv_label_create(card);
    lv_obj_set_style_text_color(t, lv_color_hex(COL_TEXT_HI), 0);
    lv_obj_set_style_text_font(t, SF(22), 0);
    lv_obj_set_width(t, SX(600));
    lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
    lv_label_set_text_fmt(t, tr("Verbinding met %s verbreken?\nDe Toon verlaat het netwerk tot hij opnieuw verbindt.",
                                "Disconnect from %s?\nThe Toon will leave the network until it reconnects."),
                          g_cur_ssid[0] ? g_cur_ssid : "WiFi");
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, SX(12), SY(12));

    lv_obj_t * yes = lv_btn_create(card);
    lv_obj_set_size(yes, SX(170), SY(48));
    lv_obj_align(yes, LV_ALIGN_BOTTOM_RIGHT, SX(-8), SY(-4));
    lv_obj_set_style_bg_color(yes, lv_color_hex(COL_WARN), 0);
    lv_obj_add_event_cb(yes, on_disc_confirm, LV_EVENT_CLICKED, NULL);
    lv_obj_t * yl = lv_label_create(yes); lv_label_set_text(yl, tr("Verbreek", "Disconnect"));
    lv_obj_center(yl);

    lv_obj_t * no = lv_btn_create(card);
    lv_obj_set_size(no, SX(130), SY(48));
    lv_obj_align(no, LV_ALIGN_BOTTOM_LEFT, SX(8), SY(-4));
    lv_obj_set_style_bg_color(no, lv_color_hex(COL_OFF), 0);
    lv_obj_add_event_cb(no, on_disc_cancel, LV_EVENT_CLICKED, NULL);
    lv_obj_t * nl = lv_label_create(no); lv_label_set_text(nl, tr("Annuleer", "Cancel"));
    lv_obj_center(nl);
}

/* ===================================================================== */
/* List rendering                                                        */
/* ===================================================================== */
static const char * bars_for(int quality) {
    if (quality >= 75) return LV_SYMBOL_WIFI "  ";
    if (quality >= 50) return LV_SYMBOL_WIFI " ";
    if (quality >= 25) return LV_SYMBOL_WIFI;
    return LV_SYMBOL_WIFI;
}

static void build_rows(void) {
    lv_obj_clean(list_box);
    if (g_ap_count == 0) {
        lv_obj_t * empty = lv_label_create(list_box);
        lv_obj_set_style_text_color(empty, lv_color_hex(COL_TEXT_DIM), 0);
        lv_obj_set_style_text_font(empty, SF(18), 0);
        lv_label_set_text(empty, tr("Tik op Scan om netwerken in de buurt te tonen.", "Tap Scan to list nearby networks."));
        return;
    }
    for (int i = 0; i < g_ap_count; i++) {
        ap_t * a = &g_ap[i];
        lv_obj_t * row = lv_btn_create(list_box);
        lv_obj_set_size(row, SX(940), SY(64));
        lv_obj_set_style_bg_color(row, lv_color_hex(COL_CARD), 0);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x24385c), LV_STATE_PRESSED);
        lv_obj_set_style_border_color(row, lv_color_hex(THEME_BORDER), 0);
        lv_obj_set_style_border_width(row, settings.home_light_mode ? 1 : 0, 0);
        lv_obj_set_style_radius(row, 12, 0);
        lv_obj_set_style_pad_all(row, 10, 0);
        lv_obj_add_event_cb(row, on_ap_clicked, LV_EVENT_CLICKED, a);

        int connected = (strcmp(a->ssid, g_cur_ssid) == 0);

        lv_obj_t * nm = lv_label_create(row);
        lv_obj_set_style_text_font(nm, SF(22), 0);
        lv_obj_set_style_text_color(nm, lv_color_hex(connected ? COL_OK : COL_TEXT_HI), 0);
        lv_label_set_text_fmt(nm, "%s%s", a->ssid, connected ? tr("  (verbonden)", "  (connected)") : "");
        lv_obj_align(nm, LV_ALIGN_LEFT_MID, SX(4), 0);

        lv_obj_t * meta = lv_label_create(row);
        lv_obj_set_style_text_font(meta, SF(18), 0);
        lv_obj_set_style_text_color(meta, lv_color_hex(COL_TEXT_DIM), 0);
        lv_label_set_text_fmt(meta, "%s %d%%  %s", bars_for(a->quality), a->quality,
                              a->secured ? LV_SYMBOL_KEYBOARD : "");
        lv_obj_align(meta, LV_ALIGN_RIGHT_MID, SX(-8), 0);
    }
}

static void refresh_cb(lv_timer_t * t) {
    (void)t;
    if (!scr_root || lv_scr_act() != scr_root) return;
    if (netcon_response_ready) {
        if (strstr(netcon_response_buf, "GetWirelessNetworksResponse")) {
            parse_scan(netcon_response_buf);
            g_scanning = 0;
            build_rows();
            lv_label_set_text_fmt(lbl_hint, tr("%d netwerk%s gevonden.", "%d network%s found."),
                                  g_ap_count, g_ap_count == 1 ? "" : tr("en", "s"));   /* "netwerken" */
        } else if (strstr(netcon_response_buf, "GetWirelessNetworkInformationResponse")) {
            parse_status(netcon_response_buf);
            g_status_known = 1;   /* we now have a real answer to render */
        }
        netcon_response_ready = 0;
    }

    /* Periodic status refresh (~5 s) + internet recheck. */
    if (g_status_ticks <= 0) {
        boxtalk_wifi_get_status();
        kick_internet_check();
        g_status_ticks = 5;
    } else {
        g_status_ticks--;
    }

    if (lbl_status) {
        const char * net = g_internet == 1 ? tr("internet OK", "internet OK")
                         : g_internet == 0 ? tr("geen internet", "no internet") : tr("controleren...", "checking...");
        if (g_cur_ssid[0])
            lv_label_set_text_fmt(lbl_status, "%s   %d%%   %s   %s",
                g_cur_ssid, g_cur_quality < 0 ? 0 : g_cur_quality,
                g_cur_ip[0] ? g_cur_ip : "-", net);
        else if (g_cur_ip[0])
            lv_label_set_text_fmt(lbl_status, "WiFi   %d%%   %s   %s",
                g_cur_quality < 0 ? 0 : g_cur_quality, g_cur_ip, net);
        else if (g_status_known)
            /* Only declare "not connected" once a real status query has come
             * back empty — never in the gap between screen-load and the first
             * response, which would flash a false "not connected". */
            lv_label_set_text(lbl_status, tr("niet verbonden", "not connected"));
        else
            lv_label_set_text(lbl_status, tr("opvragen...", "querying..."));
    }
    if (btn_scan_lbl) lv_label_set_text(btn_scan_lbl, g_scanning ? tr("Scannen...", "Scanning...") : tr("Scan", "Scan"));
}

/* ===================================================================== */
/* Screen build                                                          */
/* ===================================================================== */
/* the network the WiFi QR code holds (Instellingen is behind the PIN already) */
static void on_qr(lv_event_t * e) { (void)e; screen_settings_open_wifiqr_modal(); }

static void back_async(void * u) { (void)u; ui_pop(); }
static void on_back(lv_event_t * e) { (void)e; lv_async_call(back_async, NULL); }

static void on_scr_event(lv_event_t * e) {
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_SCREEN_LOADED) {
        if (refresh_timer) lv_timer_resume(refresh_timer);
        g_status_ticks = 0;
        g_status_known = 0;   /* show "querying..." until the fresh query returns */
    } else if (c == LV_EVENT_SCREEN_UNLOADED) {
        if (refresh_timer) lv_timer_pause(refresh_timer);
    }
}

static int scr_light_mode = -1;

lv_obj_t * screen_wifi_create(void) {
    if (scr_root && scr_light_mode == settings.home_light_mode) return scr_root;
    if (scr_root) { lv_obj_del(scr_root); scr_root = NULL; }
    /* Rebuild (light-mode/theme toggle): the old timer must go too, or one
     * more paused timer leaks per toggle. */
    if (refresh_timer) { lv_timer_del(refresh_timer); refresh_timer = NULL; }
    scr_light_mode = settings.home_light_mode;

    scr_root = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_root, lv_color_hex(COL_BG), 0);
    lv_obj_clear_flag(scr_root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(scr_root, on_scr_event, LV_EVENT_SCREEN_LOADED,   NULL);
    lv_obj_add_event_cb(scr_root, on_scr_event, LV_EVENT_SCREEN_UNLOADED, NULL);

    int x_w = (DISP_VER < 600) ? 60 : 70;
    int x_h = (DISP_VER < 600) ? 46 : 50;
    lv_obj_t * back = lv_btn_create(scr_root);
    lv_obj_set_size(back, x_w, x_h);
    lv_obj_align(back, LV_ALIGN_TOP_LEFT, SX(12), SY(12));
    lv_obj_set_style_bg_color(back, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_style_radius(back, 12, 0);
    lv_obj_set_ext_click_area(back, 25);
    lv_obj_add_event_cb(back, on_back, LV_EVENT_CLICKED, NULL);
    lv_obj_t * bl = lv_label_create(back);
    lv_label_set_text(bl, LV_SYMBOL_CLOSE);
    lv_obj_set_style_text_color(bl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(bl, SF(22), 0);
    lv_obj_center(bl);

    lv_obj_t * title = lv_label_create(scr_root);
    lv_obj_set_style_text_color(title, lv_color_hex(COL_TEXT_HI), 0);
    lv_obj_set_style_text_font(title, SF(28), 0);
    lv_label_set_text(title, "WiFi");
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, SX(96), SY(20));

    lbl_status = lv_label_create(scr_root);
    lv_obj_set_style_text_color(lbl_status, lv_color_hex(COL_TEXT_DIM), 0);
    lv_obj_set_style_text_font(lbl_status, SF(18), 0);
    lv_label_set_text(lbl_status, tr("opvragen...", "querying..."));
    /* own line under the buttons: next to the title a long "SSID  82%  IP
     * internet OK" ran under the Gast-QR / Verbreek buttons */
    lv_obj_set_width(lbl_status, SX(980));
    lv_label_set_long_mode(lbl_status, LV_LABEL_LONG_DOT);
    lv_obj_align(lbl_status, LV_ALIGN_TOP_LEFT, SX(22), SY(76));

    /* Scan button (top-right) */
    lv_obj_t * scan = lv_btn_create(scr_root);
    lv_obj_set_size(scan, SX(150), SY(52));
    lv_obj_align(scan, LV_ALIGN_TOP_RIGHT, SX(-16), SY(14));
    lv_obj_set_style_bg_color(scan, lv_color_hex(COL_ACCENT), 0);
    lv_obj_set_style_radius(scan, 10, 0);
    lv_obj_set_ext_click_area(scan, 12);
    lv_obj_add_event_cb(scan, on_scan, LV_EVENT_CLICKED, NULL);
    btn_scan_lbl = lv_label_create(scan);
    lv_obj_set_style_text_color(btn_scan_lbl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(btn_scan_lbl, SF(22), 0);
    lv_label_set_text(btn_scan_lbl, tr("Scan", "Scan"));
    lv_obj_center(btn_scan_lbl);

    /* Disconnect button (left of Scan) */
    lv_obj_t * disc = lv_btn_create(scr_root);
    lv_obj_set_size(disc, SX(170), SY(52));
    lv_obj_align(disc, LV_ALIGN_TOP_RIGHT, SX(-176), SY(14));
    lv_obj_set_style_bg_color(disc, lv_color_hex(COL_WARN), 0);
    lv_obj_set_style_radius(disc, 10, 0);
    lv_obj_set_ext_click_area(disc, 8);
    lv_obj_add_event_cb(disc, on_disconnect, LV_EVENT_CLICKED, NULL);
    lv_obj_t * dl = lv_label_create(disc);
    lv_obj_set_style_text_color(dl, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_text_font(dl, SF(22), 0);
    lv_label_set_text(dl, tr("Verbreek", "Disconnect"));
    lv_obj_center(dl);
    if (platform_is_retoon()) lv_obj_add_flag(disc, LV_OBJ_FLAG_HIDDEN);   /* toon-wifi has no disconnect */

    /* QR code of the (guest) network for visitors (tile_wifiqr.c) */
    lv_obj_t * qrb = lv_btn_create(scr_root);
    lv_obj_set_size(qrb, SX(130), SY(52));
    lv_obj_align(qrb, LV_ALIGN_TOP_RIGHT, platform_is_retoon() ? SX(-176) : SX(-356), SY(14));
    lv_obj_set_style_bg_color(qrb, lv_color_hex(0x2f8f6f), 0);
    lv_obj_set_style_radius(qrb, 10, 0);
    lv_obj_set_ext_click_area(qrb, 8);
    lv_obj_add_event_cb(qrb, on_qr, LV_EVENT_CLICKED, NULL);
    lv_obj_t * ql = lv_label_create(qrb);
    lv_obj_set_style_text_color(ql, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_text_font(ql, SF(22), 0);
    lv_label_set_text(ql, tr("Gast-QR", "Guest QR"));
    lv_obj_center(ql);

    lbl_hint = lv_label_create(scr_root);
    lv_obj_set_style_text_color(lbl_hint, lv_color_hex(COL_TEXT_DIM), 0);
    lv_obj_set_style_text_font(lbl_hint, SF(14), 0);
    lv_obj_set_width(lbl_hint, SX(980));
    lv_label_set_long_mode(lbl_hint, LV_LABEL_LONG_WRAP);
    lv_label_set_text(lbl_hint, tr("Tik op Scan om netwerken in de buurt te tonen.  WPS wordt niet ondersteund door de netwerkbeheerder van de Toon.", "Tap Scan to list nearby networks.  WPS is not supported by the Toon's network manager."));
    lv_obj_align(lbl_hint, LV_ALIGN_TOP_LEFT, SX(22), SY(104));

    list_box = lv_obj_create(scr_root);
    lv_obj_set_size(list_box, SX(980), SY(446));
    lv_obj_align(list_box, LV_ALIGN_TOP_LEFT, SX(22), SY(134));
    lv_obj_set_style_bg_opa(list_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(list_box, 0, 0);
    lv_obj_set_style_pad_all(list_box, 4, 0);
    lv_obj_set_style_pad_row(list_box, 8, 0);
    lv_obj_set_flex_flow(list_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(list_box, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list_box, LV_SCROLLBAR_MODE_AUTO);
    build_rows();

    refresh_timer = lv_timer_create(refresh_cb, 1000, NULL);
    return scr_root;
}
