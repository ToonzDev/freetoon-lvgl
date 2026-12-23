/*
 * settings_wifiguest.c - Settings window "Gastnetwerk instellen": the guest network the WiFi QR code can hold
 * (tile_wifiqr.c). The Toon does not join it; the QR code is for the visitors' phones.
 *
 *   Netwerk [______________] [Kiezen]               a pick from a scan gives the security: nobody has to know it
 *   Wachtwoord [___________]  Toon wachtwoord
 *   Beveiliging [WPA / WPA2 / WPA3] [WEP] [Geen (open)]   lit by the scan; a hidden network is chosen by hand
 *   Verborgen netwerk
 *   [Test met verbinden]                                   [Opslaan en tonen]
 *
 * "Test met verbinden" joins the guest network for real and goes back to the Toon's own network (wifi.h).
 * The own network's name and password come from hcb_netcon's config (wifiqr_own_ap()); without them (ReToon) the
 * button is off, because a Toon that cannot find its way back must not leave. The way back runs on a timer of its
 * own, so closing the window during the test does not leave the Toon on the guest network. Measured on a Toon 1 (22 Dec
 * 2026): a failed connect and the way back took 6 s once the key was given again.
 */
#include "screens.h"
#include "settings.h"
#include "display.h"
#include "theme.h"
#include "i18n.h"
#include "ui_form.h"
#include "ui_style.h"
#include "settings_internal.h"
#include "tile_wifiqr.h"
#include "wifi.h"
#include "homey_parse.h"   /* hy_fold_text */
#include <stdio.h>
#include <string.h>
#include <time.h>

enum { SEC_WPA = 0, SEC_WEP = 1, SEC_OPEN = 2 };

/* The network being set up: what the form holds. */
static struct {
    char ssid[64], pass[64];
    int sec, hidden;
    int known;              /* 1 = the security comes from a scan (wifi_ap_t.auth) */
    char auth[24], enc[24], bssid[18];
} g;

static lv_obj_t * ta_ssid, * ta_pass, * ch_sec, * sw_hidden, * lbl_note, * btn_test, * btn_save, * sw_show;
static lv_obj_t * g_win;    /* the window, to know it is still there */

static void forget(lv_event_t * e) {
    lv_obj_t ** slot = (lv_obj_t **)lv_event_get_user_data(e);
    if (slot) *slot = NULL;
}
static void forget_on_delete(lv_obj_t * o, lv_obj_t ** slot) { if (o) lv_obj_add_event_cb(o, forget, LV_EVENT_DELETE, slot); }

/* The scan says "OPEN", "WEP", "WPA2-PSK" ...; the QR code says WPA, WEP or nothing. */
static int sec_from_auth(const char * auth) {
    if (!auth || !auth[0]) return SEC_WPA;
    if (!strcmp(auth, "OPEN") || !strcmp(auth, "NONE")) return SEC_OPEN;
    if (strstr(auth, "WEP")) return SEC_WEP;
    return SEC_WPA;
}
static const char * auth_from_sec(int sec) { return sec == SEC_OPEN ? "OPEN" : sec == SEC_WEP ? "WEP" : "WPA2-PSK"; }

static void note_set(const char * text, uint32_t col) {
    if (!lbl_note) return;
    lv_label_set_text(lbl_note, text);
    lv_obj_set_style_text_color(lbl_note, lv_color_hex(col), 0);
}

/* What the note under the security says, and whether the password field is of use. */
static void form_refresh(void) {
    if (ch_sec) ui_form_modes_set(ch_sec, g.sec);
    if (ta_pass) ui_form_enable(ta_pass, g.sec != SEC_OPEN);
    if (sw_show) ui_form_enable(lv_obj_get_parent(sw_show), g.sec != SEC_OPEN);
    if (!lbl_note) return;
    if (g.sec == SEC_OPEN && g.ssid[0])
        note_set(tr("Open netwerk: een wachtwoord is niet nodig.", "Open network: no password needed."), THEME_TEXT_DIM);
    else if (g.known)
        note_set(tr("Beveiliging herkend uit de lijst met netwerken.", "Security recognised from the list of networks."), THEME_TEXT_DIM);
    else if (g.hidden)
        note_set(tr("Een verborgen netwerk is niet te herkennen. Kies de beveiliging zelf.",
                    "A hidden network cannot be recognised. Choose the security yourself."), UI_AMBER);
    else
        note_set(tr("De beveiliging wordt herkend zodra je een netwerk kiest uit de lijst.",
                    "The security is recognised as soon as you pick a network from the list."), THEME_TEXT_DIM);
}

static void capture(void) {          /* the form into g */
    if (ta_ssid) snprintf(g.ssid, sizeof g.ssid, "%.63s", lv_textarea_get_text(ta_ssid));
    if (ta_pass) snprintf(g.pass, sizeof g.pass, "%.63s", lv_textarea_get_text(ta_pass));
    if (ch_sec)  g.sec = ui_form_modes_get(ch_sec);
    if (sw_hidden) g.hidden = lv_obj_has_state(sw_hidden, LV_STATE_CHECKED) ? 1 : 0;
}

static int g_filling;                                 /* the name is being filled in by a pick: not typed by hand */
static void on_ssid_edit(lv_event_t * e) {            /* typed by hand: the security is not known any more */
    (void)e;
    if (g_filling) return;
    capture();
    g.known = 0;
    form_refresh();
}
static void on_sec(lv_event_t * e) { (void)e; capture(); g.known = 0; form_refresh(); }
static void on_hidden(lv_event_t * e) {
    (void)e;
    capture();
    if (g.hidden) g.known = 0;
    form_refresh();
}
static void on_show(lv_event_t * e) {
    if (ta_pass) lv_textarea_set_password_mode(ta_pass, !lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
}

/* ---- the test: join the guest network, then go back ---- */
enum { T_NONE = 0, T_TO_GUEST, T_BACK };
static struct {
    int state;
    time_t t0;                 /* start of the state */
    int ok;                    /* the guest network was joined */
    char ip[24]; int quality;
    wifi_ap_t guest, own;
    char gkey[96], okey[96];
    int back_sent;
    lv_timer_t * timer;
    lv_obj_t * dlg;
} T;

#ifdef SIM
static wifi_link_t sim_link;            /* the sim has no hcb_netcon: a test puts the link here */
static int sim_link_new;
#endif
static int link_poll(wifi_link_t * l) {
#ifdef SIM
    if (sim_link_new) { *l = sim_link; sim_link_new = 0; return WIFI_EV_STATUS; }
    return WIFI_EV_NONE;
#else
    return wifi_poll(l, NULL, 0, NULL);
#endif
}

static void test_button_text(void) {
    if (!btn_test) return;
    lv_obj_t * l = lv_obj_get_child(btn_test, 0);
    if (!l) return;
    char t[96];
    if (T.state == T_TO_GUEST) snprintf(t, sizeof t, tr("Terug naar %s nu", "Back to %s now"), T.own.ssid);
    else if (T.state == T_BACK) snprintf(t, sizeof t, "%s", tr("Terugverbinden ...", "Reconnecting ..."));
    else snprintf(t, sizeof t, "%s", tr("Test met verbinden", "Test by connecting"));
    lv_label_set_text(l, t);
}

static void on_result_yes(lv_event_t * e);
static void test_result_dialog(void) {
    if (!g_win) return;
    char body[260];
    if (T.ok) {
        snprintf(body, sizeof body, tr("Verbinden met %s werkt (adres %s, signaal %d %%). De Toon is terug op %s.",
                                       "Connecting to %s works (address %s, signal %d %%). The Toon is back on %s."),
                 T.guest.ssid, T.ip, T.quality < 0 ? 0 : T.quality, T.own.ssid);
        T.dlg = ui_form_dialog(cur_modal, tr("Gelukt", "It worked"), body, tr("Terug naar het formulier", "Back to the form"),
                               tr("Opslaan en tonen", "Save and show"), 0, on_result_yes, NULL);
    } else {
        snprintf(body, sizeof body, tr("Het wachtwoord klopt niet, of %s is te ver weg. De Toon is terug op %s.",
                                       "The password is wrong, or %s is too far away. The Toon is back on %s."),
                 T.guest.ssid, T.own.ssid);
        T.dlg = ui_form_dialog(cur_modal, tr("Niet gelukt", "It did not work"), body, tr("Pas het wachtwoord aan", "Change the password"),
                               tr("Toch opslaan", "Save anyway"), UI_FORM_BTN_SEC, on_result_yes, NULL);
    }
    forget_on_delete(T.dlg, &T.dlg);
}

static void test_tick(lv_timer_t * t) {
    (void)t;
    time_t now = time(NULL);
    long dt = (long)(now - T.t0);
    wifi_link_t l;
    memset(&l, 0, sizeof l);
    int ev = link_poll(&l);
    if (dt % 2 == 0) wifi_request_status();
    int on_guest = ev == WIFI_EV_STATUS && l.ssid[0] && !strcmp(l.ssid, T.guest.ssid) && l.ip[0];
    int on_own   = ev == WIFI_EV_STATUS && l.ssid[0] && !strcmp(l.ssid, T.own.ssid) && l.ip[0];
    if (T.state == T_TO_GUEST) {
        if (on_guest) { T.ok = 1; snprintf(T.ip, sizeof T.ip, "%s", l.ip); T.quality = l.quality; }
        if (T.ok || dt > 45) { T.state = T_BACK; T.t0 = now; T.back_sent = 0; test_button_text(); }
    }
    if (T.state == T_BACK) {
        long db = (long)(now - T.t0);
        if (!T.back_sent || db % 30 == 29) {            /* go back; and again when it takes long */
            wifi_connect(&T.own, T.okey);
            T.back_sent = 1;
        }
        if (on_own) {
            T.state = T_NONE;
            lv_timer_del(T.timer); T.timer = NULL;
            memset(T.okey, 0, sizeof T.okey); memset(T.gkey, 0, sizeof T.gkey);
            test_button_text();
            if (btn_save) ui_form_enable(btn_save, 1);
            note_set("", THEME_TEXT_DIM);
            form_refresh();
            test_result_dialog();
        } else if (db > 150) {                            /* does not come back: say so, do not hide it */
            T.state = T_NONE;
            lv_timer_del(T.timer); T.timer = NULL;
            test_button_text();
            if (btn_save) ui_form_enable(btn_save, 1);
            note_set(tr("De Toon is niet terug op zijn eigen netwerk. Kies het netwerk opnieuw bij Instellingen > WiFi, of start de Toon opnieuw.",
                        "The Toon is not back on its own network. Pick it again in Settings > WiFi, or restart the Toon."), UI_AMBER);
        } else if (lbl_note) {
            char b[160];
            snprintf(b, sizeof b, tr("Terugverbinden met %s ... (%ld s)", "Reconnecting to %s ... (%ld s)"), T.own.ssid, db);
            note_set(b, UI_AMBER);
        }
    } else if (T.state == T_TO_GUEST && lbl_note) {
        char b[160];
        snprintf(b, sizeof b, tr("Verbinden met %s ... (%ld s)", "Connecting to %s ... (%ld s)"), T.guest.ssid, dt);
        note_set(b, UI_AMBER);
    }
}

static void test_start(lv_event_t * e) {
    (void)e;
    capture();
    memset(&T.guest, 0, sizeof T.guest);
    snprintf(T.guest.ssid, sizeof T.guest.ssid, "%.47s", g.ssid);   /* an SSID is at most 32 bytes; wifi_ap_t holds 48 */
    snprintf(T.guest.auth, sizeof T.guest.auth, "%s", g.known && g.auth[0] ? g.auth : auth_from_sec(g.sec));
    snprintf(T.guest.enc, sizeof T.guest.enc, "%s", g.known && g.enc[0] ? g.enc : "autodetect");
    if (g.known) snprintf(T.guest.bssid, sizeof T.guest.bssid, "%s", g.bssid);
    T.guest.secured = g.sec != SEC_OPEN;
    snprintf(T.gkey, sizeof T.gkey, "%s", g.sec == SEC_OPEN ? "" : g.pass);
    T.ok = 0; T.ip[0] = 0; T.quality = -1;
    T.state = T_TO_GUEST;
    T.t0 = time(NULL);
    wifi_connect(&T.guest, T.gkey);
    if (!T.timer) T.timer = lv_timer_create(test_tick, 1000, NULL);
    if (btn_save) ui_form_enable(btn_save, 0);
    test_button_text();
}

static void test_abort(void) {            /* "Terug naar ... nu": the guest network is not waited for any more */
    if (T.state != T_TO_GUEST) return;
    T.state = T_BACK; T.t0 = time(NULL); T.back_sent = 0;
    test_button_text();
}

static void on_test(lv_event_t * e) {
    if (T.state == T_TO_GUEST) { test_abort(); return; }
    if (T.state == T_BACK) return;
    capture();
    if (!g.ssid[0] || (g.sec != SEC_OPEN && !g.pass[0])) {
        note_set(tr("Vul de naam en het wachtwoord in om te testen.", "Enter the name and the password to test."), UI_AMBER);
        return;
    }
    if (!wifiqr_own_ap(&T.own, T.okey, sizeof T.okey) || !T.own.ssid[0]) {
        note_set(tr("Testen kan niet: deze Toon kent het wachtwoord van zijn eigen netwerk niet, dus hij kan er niet naar terug.",
                    "Testing is not possible: this Toon does not know the password of its own network, so it cannot go back to it."), UI_AMBER);
        return;
    }
    char body[300];
    snprintf(body, sizeof body, tr("De Toon verlaat %s voor ongeveer 20 seconden, verbindt met %s en gaat daarna terug. "
                                   "Tijdens de test is de Toon niet bereikbaar.",
                                   "The Toon leaves %s for about 20 seconds, connects to %s and then goes back. "
                                   "The Toon cannot be reached during the test."), T.own.ssid, g.ssid);
    char no[96], yes[96];
    snprintf(no, sizeof no, tr("Behoud %s", "Keep %s"), T.own.ssid);
    snprintf(yes, sizeof yes, tr("Test: verbind met %s", "Test: connect to %s"), g.ssid);
    hy_fold_text(body); hy_fold_text(no); hy_fold_text(yes);
    ui_form_dialog(cur_modal, tr("Test met verbinden", "Test by connecting"), body, no, yes, 0, test_start, NULL);
}

/* ---- save ---- */
static void do_save(void) {
    capture();
    snprintf(settings.wifiqr_ssid, sizeof settings.wifiqr_ssid, "%.63s", g.ssid);
    snprintf(settings.wifiqr_pass, sizeof settings.wifiqr_pass, "%.63s", g.sec == SEC_OPEN ? "" : g.pass);
    settings.wifiqr_sec = g.sec;
    settings.wifiqr_hidden = g.hidden;
    settings.wifiqr_mode = 1;                          /* "Opslaan en tonen": the QR code holds the guest network now */
    settings_save();
}
static void on_result_yes(lv_event_t * e) {
    (void)e;
    do_save();
    modal_close(NULL);
    wq_show_big();
}
static void on_save(lv_event_t * e) {
    (void)e;
    capture();
    if (!g.ssid[0] || (g.sec != SEC_OPEN && !g.pass[0])) {
        note_set(tr("Vul de naam en het wachtwoord in.", "Enter the name and the password."), UI_AMBER);
        return;
    }
    do_save();
    modal_close(NULL);
    wq_show_big();
}

/* ---- "Kies uit netwerken": a list window ---- */
#define PK_MAX WIFI_MAX_AP
static wifi_ap_t pk_ap[PK_MAX];
static int pk_n, pk_secs, pk_hidden_id;
static lv_obj_t * pk_list, * pk_status;
static char pk_own[48];

static void on_pk_row(lv_event_t * e);
/* One row as on the WiFi screen: name and security at the left, the signal and a standard button at the right. */
static void pk_row(const char * name, const char * sub, const char * meta, const char * btn, int id) {
    lv_obj_t * row = lv_obj_create(pk_list);
    lv_obj_set_size(row, LV_PCT(100), SY(64));
    lv_obj_set_style_bg_color(row, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_radius(row, 12, 0);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t * b = ui_form_button(row, btn, 200, THEME_ACCENT_BLUE, on_pk_row, (void *)(intptr_t)id);
    lv_obj_align(b, LV_ALIGN_RIGHT_MID, -SX(10), 0);
    lv_obj_t * n = lv_label_create(row);
    lv_obj_set_style_text_font(n, SF(20), 0);
    lv_obj_set_style_text_color(n, lv_color_hex(THEME_TEXT_HI), 0);
    lv_label_set_long_mode(n, LV_LABEL_LONG_DOT);
    lv_obj_set_width(n, SX(560));
    lv_label_set_text(n, name);
    lv_obj_align(n, LV_ALIGN_TOP_LEFT, SX(16), sub[0] ? SY(8) : SY(20));
    if (sub[0]) {
        lv_obj_t * s = lv_label_create(row);
        lv_obj_set_style_text_font(s, SF(14), 0);
        lv_obj_set_style_text_color(s, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_label_set_text(s, sub);
        lv_obj_align(s, LV_ALIGN_TOP_LEFT, SX(16), SY(36));
    }
    if (meta[0]) {
        lv_obj_t * m = lv_label_create(row);
        lv_obj_set_style_text_font(m, SF(16), 0);
        lv_obj_set_style_text_color(m, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_label_set_text(m, meta);
        lv_obj_align(m, LV_ALIGN_RIGHT_MID, -SX(10 + 200 + 16), 0);
    }
}
static void pk_fill(void) {
    lv_obj_clean(pk_list);
    for (int i = 0; i < pk_n; i++) {
        char nm[64], meta[24];
        snprintf(nm, sizeof nm, "%.47s", pk_ap[i].ssid);
        hy_fold_text(nm);
        int s = sec_from_auth(pk_ap[i].auth);
        snprintf(meta, sizeof meta, "%d %%", pk_ap[i].quality);
        pk_row(nm, s == SEC_OPEN ? tr("open netwerk", "open network") : s == SEC_WEP ? "WEP" : "WPA / WPA2 / WPA3",
               meta, tr("Kies", "Pick"), i);
    }
    pk_row(tr("Mijn netwerk is verborgen", "My network is hidden"), "", "", tr("Zelf invullen", "Enter it myself"), pk_hidden_id);
}
static void pk_tick(void) {
    if (!pk_list) return;
    wifi_ap_t aps[PK_MAX];
    int n = 0;
#ifdef SIM
    static const struct { const char * s, * a; int q; } SIMAP[] = {
        { "Huis-Gast", "WPA2-PSK", 58 }, { "Gasten-Open", "OPEN", 55 }, { "Buren-Ziggo", "WPA2-PSK", 31 }, { "Oud-WEP", "WEP", 25 } };
    int ev = WIFI_EV_SCAN;
    n = (int)(sizeof SIMAP / sizeof SIMAP[0]);
    for (int i = 0; i < n; i++) {
        memset(&aps[i], 0, sizeof aps[i]);
        snprintf(aps[i].ssid, sizeof aps[i].ssid, "%s", SIMAP[i].s);
        snprintf(aps[i].auth, sizeof aps[i].auth, "%s", SIMAP[i].a);
        aps[i].quality = SIMAP[i].q; aps[i].secured = strcmp(SIMAP[i].a, "OPEN") != 0;
    }
#else
    int ev = wifi_poll(NULL, aps, PK_MAX, &n);
#endif
    if (ev == WIFI_EV_SCAN) {
        pk_n = 0;
        for (int k = 0; k < n && pk_n < PK_MAX; k++) {
            if (!aps[k].ssid[0] || !strcmp(aps[k].ssid, pk_own)) continue;       /* the Toon's own network is not a guest network */
            int dup = -1;
            for (int m = 0; m < pk_n; m++) if (!strcmp(pk_ap[m].ssid, aps[k].ssid)) dup = m;     /* one name on two routers: the strongest */
            if (dup >= 0) { if (aps[k].quality > pk_ap[dup].quality) pk_ap[dup] = aps[k]; }
            else pk_ap[pk_n++] = aps[k];
        }
        for (int i = 0; i < pk_n; i++)                        /* strongest first */
            for (int j = i + 1; j < pk_n; j++)
                if (pk_ap[j].quality > pk_ap[i].quality) { wifi_ap_t x = pk_ap[i]; pk_ap[i] = pk_ap[j]; pk_ap[j] = x; }
        pk_hidden_id = pk_n;
        pk_fill();
        pk_secs = -1;
        if (pk_status) lv_label_set_text(pk_status, tr("Kies het gastnetwerk. De beveiliging nemen we over uit de lijst.",
                                                       "Pick the guest network. The security is taken from the list."));
        return;
    }
    if (pk_secs >= 0 && ++pk_secs > 25 && pk_status)
        lv_label_set_text(pk_status, tr("Geen antwoord van de netwerkbeheerder van de Toon. Typ de naam zelf in.",
                                        "No answer from the Toon's network manager. Type the name yourself."));
}
static void apply_pick(int id) {
    if (id == pk_hidden_id) {                              /* hidden: the form says so and asks for the security */
        g.hidden = 1; g.known = 0;
        if (sw_hidden) lv_obj_add_state(sw_hidden, LV_STATE_CHECKED);
    } else if (id >= 0 && id < pk_n) {
        snprintf(g.ssid, sizeof g.ssid, "%s", pk_ap[id].ssid);
        snprintf(g.auth, sizeof g.auth, "%s", pk_ap[id].auth);
        snprintf(g.enc, sizeof g.enc, "%s", pk_ap[id].enc);
        snprintf(g.bssid, sizeof g.bssid, "%s", pk_ap[id].bssid);
        g.sec = sec_from_auth(pk_ap[id].auth);
        g.known = 1; g.hidden = 0;
        if (sw_hidden) lv_obj_clear_state(sw_hidden, LV_STATE_CHECKED);
    }
    pk_list = pk_status = NULL;
    modal_close(NULL);                                    /* back to the form underneath */
    if (ta_ssid && id != pk_hidden_id) {
        char nm[sizeof g.ssid];
        snprintf(nm, sizeof nm, "%s", g.ssid);           /* set_text types it letter by letter: not from g.ssid itself */
        g_filling = 1;
        lv_textarea_set_text(ta_ssid, nm);
        g_filling = 0;
    }
    form_refresh();
}
static void on_pk_row(lv_event_t * e) { apply_pick((int)(intptr_t)lv_event_get_user_data(e)); }
static void on_pick_open(lv_event_t * e) {
    (void)e;
    capture();
    wifiqr_own_ap(&T.own, T.okey, sizeof T.okey);
    snprintf(pk_own, sizeof pk_own, "%s", T.own.ssid);
    memset(T.okey, 0, sizeof T.okey);
    g_modal_wide = 1;
    lv_obj_t * p = modal_open(tr("Kies een netwerk", "Pick a network"), 560);
    const int W = modal_form_w();
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    modal_set_subtitle(tr("Zoeken laat de WiFi van de Toon even wegvallen.", "Searching makes the Toon's WiFi drop for a moment."));
    pk_status = lv_label_create(p);
    lv_obj_set_style_text_font(pk_status, SF(16), 0);
    lv_obj_set_style_text_color(pk_status, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_width(pk_status, SX(W));
    lv_label_set_long_mode(pk_status, LV_LABEL_LONG_WRAP);
    lv_label_set_text(pk_status, tr("Zoeken naar netwerken ...", "Searching for networks ..."));
    lv_obj_align(pk_status, LV_ALIGN_TOP_LEFT, SX(4), SY(74));
    pk_list = lv_obj_create(p);                          /* the rows, each with its own button; only the list scrolls */
    lv_obj_remove_style_all(pk_list);
    lv_obj_set_size(pk_list, SX(W), SY(DESIGN_VER - 104 - 16));
    lv_obj_align(pk_list, LV_ALIGN_TOP_LEFT, SX(4), SY(104));
    lv_obj_set_style_pad_row(pk_list, SY(8), 0);
    lv_obj_set_flex_flow(pk_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_add_flag(pk_list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(pk_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(pk_list, LV_SCROLLBAR_MODE_AUTO);
    forget_on_delete(pk_list, &pk_list);
    forget_on_delete(pk_status, &pk_status);
    pk_n = 0; pk_secs = 0; pk_hidden_id = 0;
    pk_fill();                                            /* "Zelf invullen" is there at once, before the scan answers */
    wifi_poll(NULL, NULL, 0, NULL);                       /* drop an answer still waiting */
    wifi_request_scan();
    modal_tick_fn = pk_tick;
    modal_timer = lv_timer_create(modal_timer_cb, 1000, NULL);
}

/* ---- the window ---- */
void screen_settings_open_wifiqr_modal(void) {
    memset(&g, 0, sizeof g);
    snprintf(g.ssid, sizeof g.ssid, "%s", settings.wifiqr_ssid);
    snprintf(g.pass, sizeof g.pass, "%s", settings.wifiqr_pass);
    g.sec = settings.wifiqr_sec >= 0 && settings.wifiqr_sec <= 2 ? settings.wifiqr_sec : SEC_WPA;
    g.hidden = settings.wifiqr_hidden;
    g_modal_wide = 1;
    lv_obj_t * p = modal_open(tr("Gastnetwerk instellen", "Set up guest network"), 560);
    g_win = p;
    forget_on_delete(p, &g_win);
    const int W = modal_form_w();
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);
    modal_set_subtitle(tr("Voor de QR-code van je gasten. De Toon blijft op zijn eigen netwerk.",
                          "For your guests' QR code. The Toon stays on its own network."));

    ui_form_t f = ui_form_begin(p, 4, 70, W);
    ta_ssid = ui_form_field_btn(&f, 1, tr("Netwerk (naam)", "Network (name)"), tr("Kiezen", "Pick"),
                                on_pick_open, NULL, NULL);
    lv_textarea_set_max_length(ta_ssid, 63);
    lv_textarea_set_text(ta_ssid, g.ssid);
    lv_obj_add_event_cb(ta_ssid, on_ssid_edit, LV_EVENT_VALUE_CHANGED, NULL);
    ta_pass = ui_form_field(&f, 1, tr("Wachtwoord", "Password"), 0);
    lv_textarea_set_max_length(ta_pass, 63);
    lv_textarea_set_password_mode(ta_pass, true);
    lv_textarea_set_text(ta_pass, g.pass);
    sw_show = ui_form_toggle(&f, 1, tr("Toon wachtwoord", "Show password"), 0, on_show, NULL, 360);
    static const char * names[3];
    names[0] = tr("WPA / WPA2 / WPA3", "WPA / WPA2 / WPA3"); names[1] = "WEP"; names[2] = tr("Geen (open)", "None (open)");
    ch_sec = ui_form_choice(&f, 1, tr("Beveiliging", "Security"), names, 3, g.sec, on_sec, NULL);
    sw_hidden = ui_form_toggle_sub(&f, 1, tr("Verborgen netwerk", "Hidden network"),
                                   tr("Alleen aan als het netwerk zijn naam niet laat zien.", "Only on when the network does not show its name."),
                                   g.hidden, on_hidden, NULL);
    lbl_note = ui_form_note(&f, "");
    ui_form_btn_t bt[2] = {
        { tr("Test met verbinden", "Test by connecting"), 250, on_test, NULL, 0 },
        { tr("Opslaan en tonen", "Save and show"), 250, on_save, NULL, 0 },
    };
    lv_obj_t * out[2];
    ui_form_buttons(&f, bt, 2, out);
    btn_test = out[0]; btn_save = out[1];
    ui_form_end(&f);
    forget_on_delete(ta_ssid, &ta_ssid); forget_on_delete(ta_pass, &ta_pass); forget_on_delete(ch_sec, &ch_sec);
    forget_on_delete(sw_hidden, &sw_hidden); forget_on_delete(lbl_note, &lbl_note); forget_on_delete(btn_test, &btn_test);
    forget_on_delete(btn_save, &btn_save); forget_on_delete(sw_show, &sw_show);
    g.known = 0;
    form_refresh();
    test_button_text();
}

#ifdef SIM
/* The sim test (sim.c, `formstest`) reaches the controls of the guest window and feeds the link a test sees. */
lv_obj_t * settings_wifiguest_sim_obj(int which) {
    switch (which) {
    case 0: return ta_ssid;  case 1: return ta_pass;  case 2: return ch_sec;  case 3: return sw_hidden;
    case 4: return lbl_note; case 5: return btn_test; case 6: return btn_save; case 7: return g_win;
    }
    return NULL;
}
void settings_wifiguest_sim_click(int which) {
    lv_obj_t * o = settings_wifiguest_sim_obj(which);
    if (o) lv_event_send(o, LV_EVENT_CLICKED, NULL);
}
void settings_wifiguest_sim_pick(int row) {            /* a tap on a row of the list window (-1 = the hidden-network row) */
    if (!pk_list) return;
    pk_tick();                                        /* the sim list arrives at once */
    apply_pick(row < 0 ? pk_hidden_id : row);
}
void settings_wifiguest_sim_open_pick(void) { on_pick_open(NULL); pk_tick(); }
void settings_wifiguest_sim_fill(const char * pass) { if (ta_pass) lv_textarea_set_text(ta_pass, pass); }
void settings_wifiguest_sim_confirm_test(void) { test_start(NULL); }       /* the "Test: verbind met ..." button of the dialog */
int settings_wifiguest_sim_has_dialog(void) { return T.dlg != NULL; }
int settings_wifiguest_sim_state(void) { return T.state; }
int settings_wifiguest_sim_ok(void) { return T.ok; }
void settings_wifiguest_sim_set_link(const char * ssid, const char * ip, int q) {
    memset(&sim_link, 0, sizeof sim_link);
    snprintf(sim_link.ssid, sizeof sim_link.ssid, "%s", ssid);
    snprintf(sim_link.ip, sizeof sim_link.ip, "%s", ip);
    sim_link.quality = q;
    sim_link_new = 1;
}
void settings_wifiguest_sim_tick(void) { if (T.timer) test_tick(T.timer); }
void settings_wifiguest_sim_age(int secs) { T.t0 -= secs; }
#endif
