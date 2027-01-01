/* tile_wifiqr.c - see tile_wifiqr.h. */
#include "tile_wifiqr.h"
#include "settings.h"
#include "display.h"        /* SX/SY/SF, DISP_HOR/DISP_VER */
#include "i18n.h"
#include "screens.h"        /* screen_settings_open_wifiqr_modal */
#include "homey_parse.h"    /* hy_fold_text: names -> what the UI fonts draw */
#include "pin_modal.h"      /* pin_gate */
#include "wifi.h"           /* wifi_ap_t */
#include "ui_page.h"        /* the share window */
#include "ui_form.h"        /* UI_FORM_BTN_SEC */
#include "ui_style.h"
#include "platform.h"       /* platform_is_retoon */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ------------------------------------------------ the Toon's own network */
#define NETCON_XML "/qmf/config/config_hcb_netcon.xml"

static void xml_unescape(char * s) {
    static const struct { const char * e; char c; } ent[] = {
        { "&amp;", '&' }, { "&lt;", '<' }, { "&gt;", '>' }, { "&quot;", '"' }, { "&apos;", '\'' } };
    char * w = s;
    for (char * r = s; *r; ) {
        int hit = 0;
        if (*r == '&')
            for (size_t i = 0; i < sizeof ent / sizeof ent[0]; i++) {
                size_t l = strlen(ent[i].e);
                if (!strncmp(r, ent[i].e, l)) { *w++ = ent[i].c; r += l; hit = 1; break; }
            }
        if (!hit) *w++ = *r++;
    }
    *w = 0;
}
/* <tag>value</tag> inside [from, to); 1 = found (may be empty). */
static int xml_val(const char * from, const char * to, const char * tag, char * out, size_t n) {
    char o[40], c[40];
    snprintf(o, sizeof o, "<%s>", tag);
    snprintf(c, sizeof c, "</%s>", tag);
    const char * a = strstr(from, o);
    if (!a || a >= to) { out[0] = 0; return 0; }
    a += strlen(o);
    const char * b = strstr(a, c);
    if (!b || b > to) { out[0] = 0; return 0; }
    size_t l = (size_t)(b - a);
    if (l >= n) l = n - 1;
    memcpy(out, a, l);
    out[l] = 0;
    xml_unescape(out);
    return 1;
}
/* The interface block that holds a WiFi network name. Read at most every
 * 30 s (the refresh runs twice a second). *sec as settings.wifiqr_sec:
 * 0 = WPA, 1 = WEP, 2 = open (no password). */
static int toon_network(char * ssid, size_t sn, char * key, size_t kn, int * sec) {
    static time_t last;
    static char c_ssid[64], c_key[96];
    static int c_sec, c_ok;
    time_t now = time(NULL);
    if (now - last >= 30 || now < last || getenv("WIFIQR_NETCON")) {   /* a test file is read every time */
        last = now;
        c_ok = 0;
        const char * path = getenv("WIFIQR_NETCON");          /* sim / tests */
        FILE * f = fopen(path && *path ? path : NETCON_XML, "r");
        if (f) {
            static char buf[16384];
            size_t n = fread(buf, 1, sizeof buf - 1, f);
            buf[n] = 0;
            fclose(f);
            for (const char * p = buf; (p = strstr(p, "<interfaceSettings>")) != NULL; p++) {
                const char * end = strstr(p, "</interfaceSettings>");
                if (!end) end = buf + n;
                char auth[32];
                if (xml_val(p, end, "wifi_essid", c_ssid, sizeof c_ssid) && c_ssid[0]) {
                    xml_val(p, end, "wifi_key", c_key, sizeof c_key);
                    xml_val(p, end, "wifi_auth", auth, sizeof auth);
                    c_sec = strstr(auth, "WEP") ? 1 : (!c_key[0] || !strcmp(auth, "OPEN") || !strcmp(auth, "NONE")) ? 2 : 0;
                    c_ok = 1;
                    break;
                }
            }
        }
    }
    if (!c_ok) return 0;
    snprintf(ssid, sn, "%s", c_ssid);
    snprintf(key, kn, "%s", c_key);
    *sec = c_sec;
    return 1;
}

/* The Toon's own network the way hcb_netcon stores it, to join it again after a test connection (the guest
 * network test, settings_wifiguest.c). Not read from the 30 s cache: it is wanted at the moment of the test.
 * 0 = not known (on ReToon there is no such file: toon-wifi keeps the key). */
int wifiqr_own_ap(wifi_ap_t * ap, char * key, size_t kn) {
    if (!ap || !key || !kn) return 0;
    memset(ap, 0, sizeof *ap);
    key[0] = 0;
    if (platform_is_retoon()) return 0;
    const char * path = getenv("WIFIQR_NETCON");              /* sim / tests */
    FILE * f = fopen(path && *path ? path : NETCON_XML, "r");
    if (!f) return 0;
    static char buf[16384];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    buf[n] = 0;
    fclose(f);
    int ok = 0;
    for (const char * p = buf; (p = strstr(p, "<interfaceSettings>")) != NULL; p++) {
        const char * end = strstr(p, "</interfaceSettings>");
        if (!end) end = buf + n;
        if (!xml_val(p, end, "wifi_essid", ap->ssid, sizeof ap->ssid) || !ap->ssid[0]) continue;
        xml_val(p, end, "wifi_key", key, kn);
        xml_val(p, end, "wifi_auth", ap->auth, sizeof ap->auth);
        xml_val(p, end, "wifi_enc", ap->enc, sizeof ap->enc);
        xml_val(p, end, "wifi_bssid", ap->bssid, sizeof ap->bssid);
        for (char * c = ap->bssid; *c; c++) if (*c >= 'A' && *c <= 'F') *c = (char)(*c - 'A' + 'a');
        ap->secured = key[0] && strcmp(ap->auth, "OPEN") != 0;
        ok = 1;
        break;
    }
    return ok;
}

/* Escape \ ; , : " for the WIFI: format. */
static void qr_esc(const char * in, char * out, size_t n) {
    size_t o = 0;
    for (; *in && o + 2 < n; in++) {
        if (strchr("\\;,:\"", *in)) out[o++] = '\\';
        out[o++] = *in;
    }
    out[o] = 0;
}

/* The payload for one of the two networks: mode 0 = the Toon's own, 1 = the guest network. qr may be NULL
 * (qn 0) when only the name is wanted. */
static int wq_payload(int mode, char * qr, size_t qn, char * ssid, size_t sn, char * pass, size_t pn) {
    char s[96] = "", k[96] = "";
    int sec = 0, hidden = 0;
    if (mode == 1) {
        snprintf(s, sizeof s, "%s", settings.wifiqr_ssid);
        snprintf(k, sizeof k, "%s", settings.wifiqr_pass);
        sec = settings.wifiqr_sec;
        hidden = settings.wifiqr_hidden;
    } else if (!toon_network(s, sizeof s, k, sizeof k, &sec)) {
        s[0] = 0;
    }
    if (ssid) snprintf(ssid, sn, "%s", s);
    if (pass) snprintf(pass, pn, "%s", sec == 2 ? "" : k);
    if (!s[0]) { if (qr && qn) qr[0] = 0; return 0; }
    if (!qr || !qn) return 1;
    char es[200], ek[200];
    qr_esc(s, es, sizeof es);
    qr_esc(k, ek, sizeof ek);
    if (sec == 2) snprintf(qr, qn, "WIFI:S:%s;T:nopass;%s;", es, hidden ? "H:true;" : "");
    else snprintf(qr, qn, "WIFI:S:%s;T:%s;P:%s;%s;", es, sec == 1 ? "WEP" : "WPA", ek, hidden ? "H:true;" : "");
    return 1;
}

int wifiqr_payload(char * qr, size_t qn, char * ssid, size_t sn, char * pass, size_t pn) {
    return wq_payload(settings.wifiqr_mode == 1 ? 1 : 0, qr, qn, ssid, sn, pass, pn);
}

/* ------------------------------------------------------------- the tile */
static lv_obj_t * g_tile, * g_qr_box, * g_qr, * g_name, * g_hint;
static char g_last[300] = "\x01";      /* forces the first update */

void wq_tile_forget(void) {
    g_tile = g_qr_box = g_qr = g_name = g_hint = NULL;
    snprintf(g_last, sizeof g_last, "\x01");
}

static void on_tap(lv_event_t * e) { (void)e; wq_show_big(); }
static void open_settings_action(void * ctx) { (void)ctx; screen_settings_open_wifiqr_modal(); }
static void on_hold(lv_event_t * e) {
    (void)e;
    pin_gate(open_settings_action, NULL);   /* the settings show the network: PIN when set */
}

void wq_tile_build(lv_obj_t * tile, lv_obj_t * title) {
    g_tile = tile;
    if (title) lv_label_set_text(title, "WiFi");
    lv_obj_update_layout(tile);
    int w = lv_obj_get_content_width(tile), h = lv_obj_get_content_height(tile);
    /* make_tile puts the title at y 14 in SF(18) (set lazily, so not read back) */
    int tl = 14 + lv_font_get_line_height(SF(18)) + 4;
    int nl = lv_font_get_line_height(SF(14)) + 4;
    int sz = h - tl - nl - 8;                        /* QR incl. its white border */
    if (sz > w - 8) sz = w - 8;
    if (sz < 60) sz = 60;
    g_qr_box = lv_obj_create(tile);
    lv_obj_remove_style_all(g_qr_box);
    lv_obj_set_size(g_qr_box, sz, sz);
    lv_obj_set_style_bg_color(g_qr_box, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_bg_opa(g_qr_box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(g_qr_box, 6, 0);
    lv_obj_align(g_qr_box, LV_ALIGN_TOP_MID, 0, tl);
    lv_obj_clear_flag(g_qr_box, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    int q = sz - 12;                                  /* 6 px quiet zone each side */
    g_qr = lv_qrcode_create(g_qr_box, q, lv_color_hex(0x000000), lv_color_hex(0xffffff));
    lv_obj_center(g_qr);
    lv_obj_clear_flag(g_qr, LV_OBJ_FLAG_CLICKABLE);
    g_name = lv_label_create(tile);
    lv_obj_set_style_text_font(g_name, SF(14), 0);
    lv_obj_set_style_text_color(g_name, lv_color_hex(0xc4dcee), 0);
    lv_label_set_long_mode(g_name, LV_LABEL_LONG_DOT);
    lv_obj_set_width(g_name, w);
    lv_obj_set_style_text_align(g_name, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(g_name, LV_ALIGN_BOTTOM_MID, 0, 0);
    g_hint = lv_label_create(tile);
    lv_obj_set_style_text_font(g_hint, SF(14), 0);
    lv_obj_set_style_text_color(g_hint, lv_color_hex(0xc4dcee), 0);
    lv_label_set_long_mode(g_hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(g_hint, w);
    lv_obj_set_style_text_align(g_hint, LV_TEXT_ALIGN_CENTER, 0);
    int small = h < 110 || w < 130;
    lv_label_set_text(g_hint, small ? tr("Geen WiFi bekend. Lang drukken om in te stellen.", "No WiFi known. Long press to set one.")
                                    : tr("Geen WiFi-netwerk bekend.\nLang indrukken om in te stellen.",
                                         "No WiFi network known.\nLong press to set one."));
    /* under the title; a tile too low for both has the hint alone (the title is not needed to read it) */
    lv_obj_update_layout(g_hint);
    if (tl + (int)lv_obj_get_height(g_hint) > h) {
        if (title) lv_obj_add_flag(title, LV_OBJ_FLAG_HIDDEN);
        lv_obj_align(g_hint, LV_ALIGN_TOP_MID, 0, 0);
    } else {
        lv_obj_align(g_hint, LV_ALIGN_TOP_MID, 0, tl);
    }
    lv_obj_add_flag(g_hint, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(tile, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(tile, on_tap, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_event_cb(tile, on_hold, LV_EVENT_LONG_PRESSED, NULL);
    wq_tile_update();
}

void wq_tile_update(void) {
    if (!g_qr) return;
    char qr[300], ssid[96];
    int ok = wifiqr_payload(qr, sizeof qr, ssid, sizeof ssid, NULL, 0);
    if (!ok) qr[0] = 0;
    if (!strcmp(qr, g_last)) return;
    snprintf(g_last, sizeof g_last, "%s", qr);
    if (ok) {
        lv_qrcode_update(g_qr, qr, (uint32_t)strlen(qr));
        hy_fold_text(ssid);
        lv_label_set_text(g_name, ssid);
        lv_obj_clear_flag(g_qr_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(g_name, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(g_hint, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(g_qr_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(g_name, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(g_hint, LV_OBJ_FLAG_HIDDEN);
    }
}

/* A preview of the tile for the "Tegel toevoegen" window (tile_preview.c); leaves the home tile's widgets alone. */
void wq_tile_preview(lv_obj_t * t, lv_obj_t * title) {
    lv_obj_t * s_tile = g_tile, * s_box = g_qr_box, * s_qr = g_qr, * s_name = g_name, * s_hint = g_hint;
    char s_last[sizeof g_last];
    memcpy(s_last, g_last, sizeof s_last);
    snprintf(g_last, sizeof g_last, "\x01");            /* the update below must run */
    wq_tile_build(t, title);
    g_tile = s_tile; g_qr_box = s_box; g_qr = s_qr; g_name = s_name; g_hint = s_hint;
    memcpy(g_last, s_last, sizeof g_last);
}

/* ------------------------------------------ an Integratie tile ("local:wifiqr") */
/* Slot tiles (home Integratie tiles, pages 2 and 3) bound to "local:wifiqr"
 * get a QR box over their value labels. */
#define WQ_SLOTS 56        /* every Integratie tile (tile_slots.h: 52) and a few */
static struct { lv_obj_t * tile, * box, * qr, * mn, * sb; int sb_was_hidden; char last[300]; } g_sl[WQ_SLOTS];

static void on_slot_box_delete(lv_event_t * e) {
    lv_obj_t * b = lv_event_get_target(e);
    for (int i = 0; i < WQ_SLOTS; i++) if (g_sl[i].box == b) memset(&g_sl[i], 0, sizeof g_sl[i]);
}

void wq_slot_render(lv_obj_t * title, lv_obj_t * mn, lv_obj_t * sb) {
    lv_obj_t * tile = mn ? lv_obj_get_parent(mn) : NULL;
    if (!tile) return;
    int k = -1, fr = -1;
    for (int i = 0; i < WQ_SLOTS; i++) {
        if (g_sl[i].tile == tile && g_sl[i].box) { k = i; break; }
        if (!g_sl[i].box && fr < 0) fr = i;
    }
    if (k < 0) {
        if (fr < 0) return;
        k = fr;
        lv_obj_update_layout(tile);
        int w = lv_obj_get_content_width(tile), h = lv_obj_get_content_height(tile);
        int top = 14 + lv_font_get_line_height(SF(18)) + 4;   /* make_tile's title */
        int sz = h - top - 2;
        if (sz > w - 4) sz = w - 4;
        if (sz < 56) { sz = h - 4; top = 2; }                /* a low tile: QR over the title */
        if (sz < 40) sz = 40;
        g_sl[k].tile = tile;
        g_sl[k].mn = mn;
        g_sl[k].sb = sb;
        g_sl[k].sb_was_hidden = sb ? lv_obj_has_flag(sb, LV_OBJ_FLAG_HIDDEN) : 1;
        g_sl[k].last[0] = 1; g_sl[k].last[1] = 0;
        lv_obj_t * b = lv_obj_create(tile);
        lv_obj_remove_style_all(b);
        lv_obj_set_size(b, sz, sz);
        lv_obj_set_style_bg_color(b, lv_color_hex(0xffffff), 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(b, 6, 0);
        lv_obj_align(b, LV_ALIGN_TOP_MID, 0, top);
        lv_obj_clear_flag(b, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(b, on_slot_box_delete, LV_EVENT_DELETE, NULL);
        g_sl[k].box = b;
        g_sl[k].qr = lv_qrcode_create(b, sz - 10, lv_color_hex(0x000000), lv_color_hex(0xffffff));
        lv_obj_center(g_sl[k].qr);
        lv_obj_clear_flag(g_sl[k].qr, LV_OBJ_FLAG_CLICKABLE);
    }
    char qr[300], ssid[96];
    int ok = wifiqr_payload(qr, sizeof qr, ssid, sizeof ssid, NULL, 0);
    if (title) lv_label_set_text(title, "WiFi");
    if (sb) lv_obj_add_flag(sb, LV_OBJ_FLAG_HIDDEN);
    if (!ok) qr[0] = 0;
    if (!strcmp(qr, g_sl[k].last)) return;
    snprintf(g_sl[k].last, sizeof g_sl[k].last, "%s", qr);
    if (ok) {
        lv_qrcode_update(g_sl[k].qr, qr, (uint32_t)strlen(qr));
        lv_obj_clear_flag(g_sl[k].box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(mn, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(g_sl[k].box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(mn, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(mn, tr("Geen WiFi-netwerk", "No WiFi network"));
    }
}

void wq_slot_clear(lv_obj_t * mn) {
    lv_obj_t * tile = mn ? lv_obj_get_parent(mn) : NULL;
    if (!tile) return;
    for (int i = 0; i < WQ_SLOTS; i++) {
        if (g_sl[i].tile != tile || !g_sl[i].box) continue;
        lv_obj_clear_flag(g_sl[i].mn, LV_OBJ_FLAG_HIDDEN);
        if (g_sl[i].sb && !g_sl[i].sb_was_hidden) lv_obj_clear_flag(g_sl[i].sb, LV_OBJ_FLAG_HIDDEN);
        lv_obj_del(g_sl[i].box);                   /* the DELETE event clears the entry */
        return;
    }
}

/* ------------------------------------------------------ the share window */
/* "WiFi delen": the QR code full screen for visitors. A choice at the top: this network (the Toon's own) or
 * the guest network (settings_wifiguest.c). The choice is settings.wifiqr_mode, so the home tile follows it.
 * No password on the screen: the QR code is there so visitors need not see it. */
static lv_obj_t * g_big;
static lv_timer_t * g_big_timer;
static lv_obj_t * g_body;

void wq_close_big(void) {
    if (g_big_timer) { lv_timer_del(g_big_timer); g_big_timer = NULL; }
    if (g_big) { lv_obj_t * o = g_big; g_big = NULL; g_body = NULL; lv_obj_del_async(o); }
}
static void on_big_delete(lv_event_t * e) {
    (void)e;
    if (g_big_timer) { lv_timer_del(g_big_timer); g_big_timer = NULL; }
    g_big = NULL; g_body = NULL;
}
static void on_big_timeout(lv_timer_t * t) {
    (void)t;
    g_big_timer = NULL;        /* a repeat-count-1 timer deletes itself after this */
    wq_close_big();
}
static void share_build(void);
static void on_share_close(lv_event_t * e) { (void)e; wq_close_big(); }
static void on_share_setup(lv_event_t * e) {
    (void)e;
    wq_close_big();
    screen_settings_open_wifiqr_modal();
}
static void share_build_async(void * u) { (void)u; share_build(); }
static void share_pick(int mode) {
    if (mode == 1 && !settings.wifiqr_ssid[0]) { on_share_setup(NULL); return; }   /* no guest network yet: set one up */
    settings.wifiqr_mode = mode;
    settings_save();
    lv_async_call(share_build_async, NULL);        /* not now: the tapped button would be deleted inside its own event */
}
static void on_share_seg(lv_event_t * e) { share_pick((int)(intptr_t)lv_event_get_user_data(e)); }

static void share_build(void) {
    if (!g_body) return;
    lv_obj_clean(g_body);
    char qr[300], ssid[96], own[96] = "", guest[96] = "";
    int own_ok = wq_payload(0, NULL, 0, own, sizeof own, NULL, 0);
    int guest_ok = wq_payload(1, NULL, 0, guest, sizeof guest, NULL, 0);
    hy_fold_text(own); hy_fold_text(guest);
    int mode = settings.wifiqr_mode == 1 && guest_ok ? 1 : 0;   /* guest chosen but not set up: the own network */
    int ok = wq_payload(mode, qr, sizeof qr, ssid, sizeof ssid, NULL, 0);
    hy_fold_text(ssid);

    /* the choice: this network or the guest network */
    char t0[128], t1[128];
    if (own_ok) snprintf(t0, sizeof t0, tr("Dit netwerk (%s)", "This network (%s)"), own);
    else        snprintf(t0, sizeof t0, "%s", tr("Dit netwerk", "This network"));
    if (guest_ok) snprintf(t1, sizeof t1, tr("Gastnetwerk (%s)", "Guest network (%s)"), guest);
    else          snprintf(t1, sizeof t1, "%s", tr("Gastnetwerk (niet ingesteld)", "Guest network (not set)"));
    int bw = (980 - 8) / 2;
    lv_obj_t * s0 = ui_form_button(g_body, t0, bw, mode == 0 ? THEME_ACCENT_BLUE : UI_FORM_BTN_SEC, on_share_seg, (void *)(intptr_t)0);
    lv_obj_t * s1 = ui_form_button(g_body, t1, bw, mode == 1 ? THEME_ACCENT_BLUE : UI_FORM_BTN_SEC, on_share_seg, (void *)(intptr_t)1);
    lv_obj_set_pos(s0, SX(22), SY(80));
    lv_obj_set_pos(s1, SX(22 + bw + 8), SY(80));

    int sz = DISP_VER - SY(80 + UI_FORM_BTN_H + 24 + 88);            /* QR box: below the choice, above the buttons */
    int qy = SY(80 + UI_FORM_BTN_H + 18);
    if (ok) {
        lv_obj_t * box = lv_obj_create(g_body);
        lv_obj_remove_style_all(box);
        lv_obj_set_size(box, sz, sz);
        lv_obj_set_style_bg_color(box, lv_color_hex(0xffffff), 0);
        lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(box, 10, 0);
        lv_obj_set_pos(box, SX(40), qy);
        lv_obj_clear_flag(box, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_t * q = lv_qrcode_create(box, sz - SY(24), lv_color_hex(0x000000), lv_color_hex(0xffffff));
        lv_qrcode_update(q, qr, (uint32_t)strlen(qr));
        lv_obj_center(q);
        lv_obj_clear_flag(q, LV_OBJ_FLAG_CLICKABLE);
    }
    int tx = SX(40) + (ok ? sz + SX(32) : 0), tw = LV_HOR_RES - tx - SX(24);
    lv_obj_t * h = lv_label_create(g_body);
    lv_obj_set_style_text_font(h, SF(28), 0);
    lv_obj_set_style_text_color(h, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_width(h, tw);
    lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
    lv_label_set_text(h, ok ? tr("Scan met je telefoon", "Scan with your phone")
                            : tr("Geen WiFi-netwerk bekend", "No WiFi network known"));
    lv_obj_set_pos(h, tx, qy + SY(4));
    lv_obj_update_layout(h);
    int y = qy + SY(4) + lv_obj_get_height(h) + SY(18);
    if (ok) {
        lv_obj_t * c = lv_label_create(g_body);
        lv_obj_set_style_text_font(c, SF(14), 0);
        lv_obj_set_style_text_color(c, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_label_set_text(c, tr("Netwerk", "Network"));
        lv_obj_set_pos(c, tx, y);
        y += lv_font_get_line_height(SF(14)) + SY(2);
        lv_obj_t * n = lv_label_create(g_body);
        lv_obj_set_style_text_font(n, SF(28), 0);
        lv_obj_set_style_text_color(n, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_width(n, tw);
        lv_label_set_long_mode(n, LV_LABEL_LONG_WRAP);
        lv_label_set_text(n, ssid);
        lv_obj_set_pos(n, tx, y);
        lv_obj_update_layout(n);
        y += lv_obj_get_height(n) + SY(18);
    }
    const char * note = !ok ? tr("De Toon weet nog niet met welk netwerk hij verbonden is. Verbind eerst met een netwerk, of stel een gastnetwerk in.",
                                 "The Toon does not know yet which network it is on. Connect to a network first, or set up a guest network.")
                      : mode == 1 ? tr("Gastnetwerk: je gasten komen niet op het netwerk van de Toon. Het wachtwoord staat niet op het scherm.",
                                       "Guest network: your guests do not join the Toon's network. The password is not on the screen.")
                                  : tr("Het wachtwoord staat niet op het scherm.", "The password is not on the screen.");
    lv_obj_t * nl = lv_label_create(g_body);
    lv_obj_set_style_text_font(nl, SF(16), 0);
    lv_obj_set_style_text_color(nl, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_width(nl, tw);
    lv_label_set_long_mode(nl, LV_LABEL_LONG_WRAP);
    lv_label_set_text(nl, note);
    lv_obj_set_pos(nl, tx, y);

    /* the buttons: neutral "Sluiten" at the right, "Gastnetwerk instellen" left of it */
    lv_obj_t * bc = ui_form_button(g_body, tr("Sluiten", "Close"), 190, THEME_BTN_BG, on_share_close, NULL);
    lv_obj_align(bc, LV_ALIGN_BOTTOM_RIGHT, -SX(22), -SY(18));
    lv_obj_t * bs = ui_form_button(g_body, tr("Gastnetwerk instellen", "Set up guest network"), 300, UI_FORM_BTN_SEC, on_share_setup, NULL);
    lv_obj_align(bs, LV_ALIGN_BOTTOM_RIGHT, -SX(22 + 190 + 8), -SY(18));
}

void wq_show_big(void) {
    wq_close_big();
    ui_page_t pg = ui_page_create(tr("WiFi delen", "Share WiFi"), UI_PAGE_OVERLAY);
    g_big = pg.root;
    lv_obj_add_event_cb(g_big, on_big_delete, LV_EVENT_DELETE, NULL);
    lv_obj_del(pg.content);                               /* it lay over the body and took every tap */
    g_body = lv_obj_create(g_big);
    lv_obj_remove_style_all(g_body);
    lv_obj_set_size(g_body, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(g_body, 0, 0);
    lv_obj_clear_flag(g_body, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_move_foreground(pg.header);                    /* the header stays on top, so the X works */
    share_build();
    g_big_timer = lv_timer_create(on_big_timeout, 120000, NULL);   /* guests have scanned by then */
    lv_timer_set_repeat_count(g_big_timer, 1);
}

#ifdef SIM
/* The sim test (sim.c, `formstest`) taps the choice of the share window. */
int wq_sim_open(void) { return g_big != NULL; }
void wq_sim_seg(int mode) { share_pick(mode); }
/* 1 when the share window shows a QR code (a white box), not "Geen WiFi-netwerk bekend". */
int wq_sim_shows_qr(void) {
    if (!g_body) return 0;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(g_body); i++) {
        lv_obj_t * c = lv_obj_get_child(g_body, (int32_t)i);
        for (uint32_t k = 0; k < lv_obj_get_child_cnt(c); k++)
            if (lv_obj_check_type(lv_obj_get_child(c, (int32_t)k), &lv_qrcode_class)) return 1;
    }
    return 0;
}
/* The object a real finger would hit at the middle of the choice button `mode` (sim test: nothing lies over it). */
int wq_sim_hit_ok(int mode) {
    if (!g_body) return 0;
    lv_obj_t * b = lv_obj_get_child(g_body, mode);
    if (!b) return 0;
    lv_area_t a;
    lv_obj_get_coords(b, &a);
    lv_point_t pt = { (lv_coord_t)((a.x1 + a.x2) / 2), (lv_coord_t)((a.y1 + a.y2) / 2) };
    lv_obj_t * hit = lv_indev_search_obj(lv_layer_top(), &pt);
    while (hit && hit != b) hit = lv_obj_get_parent(hit);
    return hit == b;
}
#endif
