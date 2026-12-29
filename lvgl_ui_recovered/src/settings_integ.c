/*
 * settings_integ.c - Settings window "Integraties" (23 Dec 2026, docs/ui-polish/STYLEGUIDE.md): two tabs. Where
 * power and gas come from has its own window, Stroom en gas (settings_meters.c); Water and Zon have theirs too, under
 * AANSLUITINGEN (settings_zonwater.c, 29 Dec 2026).
 *   Stekkers  the HomeWizard Energy Sockets as a list (4 at most), Hernoem and a bin per row
 *   Overig    Itho, ventilation via Homey, Home Assistant on / off, the camera button
 * The status line in a card (a dot and a text) is refreshed every second by the window's own timer. A change that
 * only works after a restart (Itho, Home Assistant on / off) shows "Herstart nodig" with an orange button under
 * the tabs. Every change is saved at once; there is no Save button.
 */
#include "screens.h"
#include "settings.h"
#include "settings_internal.h"
#include "ui_form.h"
#include "ui_page.h"
#include "ui_style.h"
#include "theme.h"
#include "display.h"
#include "i18n.h"
#include "energy.h"
#include "homewizard.h"
#include "p1esphome.h"
#include "homeassistant.h"
#include "meteradapter.h"
#include "solar_app.h"
#include "video.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <time.h>
#include <pthread.h>

void open_ha_entities_tab(int tab);          /* settings_integrations.c */

static ui_tabs_t g_it;
static int g_it_W;
static lv_obj_t * g_it_win = NULL;           /* the window (for popups) */
static lv_timer_t * g_it_timer = NULL;
static int g_it_restart = 0;                 /* a change that needs a restart: kept while the UI runs */
static lv_obj_t * g_it_rs_btn = NULL, * g_it_rs_msg = NULL;

enum { TAB_SOCKETS, TAB_OTHER, TAB_N };
static lv_obj_t * g_prompt_ta = NULL;

static void forget(lv_event_t * e) { lv_obj_t ** p = (lv_obj_t **)lv_event_get_user_data(e); if (p) *p = NULL; }
static void forget_on_delete(lv_obj_t * o, lv_obj_t ** p) { if (o) lv_obj_add_event_cb(o, forget, LV_EVENT_DELETE, p); }

/* ---- the restart line at the bottom of the tab Overig (the switches that need it are there) ---- */
static void restart_show(void) {
    int show = g_it_restart && g_it.sel == TAB_OTHER;
    if (g_it_rs_btn) { if (show) lv_obj_clear_flag(g_it_rs_btn, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(g_it_rs_btn, LV_OBJ_FLAG_HIDDEN); }
    if (g_it_rs_msg) { const char * t = show ? tr("Herstart nodig om toe te passen.", "Restart needed to apply.") : "";
                       if (strcmp(lv_label_get_text(g_it_rs_msg), t)) lv_label_set_text(g_it_rs_msg, t); }
}
static void on_tab_click(lv_event_t * e) { (void)e; restart_show(); }
void integ_note_restart(void) { g_it_restart = 1; restart_show(); }

/* ---- an address field that commits when it loses focus or its window closes ---- */
typedef struct { char * dst; size_t sz; int kind; } it_field_t;   /* kind: 0 IP, 1 host, 2 Itho */
enum { F_ITHO, F_N };
static it_field_t s_fields[F_N];
static void on_field(lv_event_t * e) {
    lv_event_code_t c = lv_event_get_code(e);
    if (c != LV_EVENT_DEFOCUSED && c != LV_EVENT_DELETE && c != LV_EVENT_READY) return;
    int which = (int)(intptr_t)lv_event_get_user_data(e);
    it_field_t * F = &s_fields[which];
    const char * v = lv_textarea_get_text(lv_event_get_target(e));
    if (!F->dst || !v) return;
    char h[64]; size_t o = 0;
    while (*v == ' ') v++;
    if (!strncasecmp(v, "http://", 7)) v += 7;
    for (; *v && *v != '/' && o + 1 < sizeof h && o + 1 < F->sz; v++) {
        unsigned char ch = (unsigned char)*v;
        if (F->kind == 0 ? (isdigit(ch) || ch == '.') : (isalnum(ch) || ch == '.' || ch == '-' || ch == ':')) h[o++] = (char)ch;
    }
    h[o] = 0;
    if (strcmp(h, F->dst) == 0) return;
    snprintf(F->dst, F->sz, "%s", h);
    settings_save();
    if (which == F_ITHO && c != LV_EVENT_DELETE) integ_note_restart();
}
static lv_obj_t * addr_field(ui_form_t * f, int span, const char * label, int which, char * dst, size_t sz, int kind, const char * ph) {
    s_fields[which] = (it_field_t){ dst, sz, kind };
    lv_obj_t * ta = ui_form_field(f, span, label, 0);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_max_length(ta, (uint32_t)(sz - 1));
    if (kind == 0) { lv_textarea_set_accepted_chars(ta, "0123456789."); ta_make_numeric(ta); }
    lv_textarea_set_placeholder_text(ta, ph);
    lv_textarea_set_text(ta, dst);
    lv_obj_add_event_cb(ta, on_field, LV_EVENT_ALL, (void *)(intptr_t)which);
    return ta;
}

static void rebuild_async(void * u);
static void rebuild_later(int tab) { lv_async_call(rebuild_async, (void *)(intptr_t)tab); }


/* ==================== the add window (socket) ====================
 * "Toevoegen" first asks the device (GET /api, on a thread); without an answer the window stays open with an
 * orange line under the fields. */
enum { ADD_SOCKET };
static int s_add_kind, s_add_slot;
static lv_obj_t * s_add_name = NULL, * s_add_ip = NULL, * s_add_msg = NULL;
static lv_timer_t * s_add_tmr = NULL;
static volatile int s_probe_state = 0;        /* 0 idle, 1 busy, 2 answer, 3 no answer */
static volatile unsigned s_probe_gen = 0;
static char s_probe_ip[24];
static void * probe_thread(void * arg) {
    unsigned gen = (unsigned)(uintptr_t)arg;
    char ip[24]; snprintf(ip, sizeof ip, "%s", s_probe_ip);
    int ok = homewizard_probe(ip);
    if (gen == s_probe_gen) s_probe_state = ok ? 2 : 3;
    return NULL;
}
static void add_done(void) {
    char ip[24], nm[24] = "";
    snprintf(ip, sizeof ip, "%s", s_probe_ip);
    if (s_add_name) snprintf(nm, sizeof nm, "%s", lv_textarea_get_text(s_add_name));
    snprintf(settings.hw_socket_host[s_add_slot], sizeof settings.hw_socket_host[0], "%s", ip);
    snprintf(settings.hw_socket_name[s_add_slot], sizeof settings.hw_socket_name[0], "%s", nm[0] ? nm : ip);
    settings_save();
    homewizard_ensure_started();
    modal_close(NULL);                                   /* the add window; Integraties stays */
    rebuild_later(TAB_SOCKETS);
}
static void add_tick(lv_timer_t * t) {
    (void)t;
    if (s_probe_state == 2) { s_probe_state = 0; add_done(); return; }
    if (s_probe_state == 3 && s_add_msg) {
        char b[96];
        snprintf(b, sizeof b, tr("Geen antwoord van %s.", "No answer from %s."), s_probe_ip);
        lv_label_set_text(s_add_msg, b);
        s_probe_state = 0;
    }
}
static void add_gone(lv_event_t * e) {
    (void)e;
    if (s_add_tmr) { lv_timer_del(s_add_tmr); s_add_tmr = NULL; }
    s_probe_gen++; s_probe_state = 0;
    s_add_name = s_add_ip = s_add_msg = NULL;
}
static void on_add_go(lv_event_t * e) {
    (void)e;
    if (!s_add_ip || s_probe_state == 1) return;
    const char * v = lv_textarea_get_text(s_add_ip);
    char ip[24]; size_t o = 0;
    for (; *v && o + 1 < sizeof ip; v++) if (isdigit((unsigned char)*v) || *v == '.') ip[o++] = *v;
    ip[o] = 0;
    if (!ip[0]) { lv_label_set_text(s_add_msg, tr("Vul het IP-adres in.", "Enter the IP address.")); return; }
    snprintf(s_probe_ip, sizeof s_probe_ip, "%s", ip);
    lv_label_set_text(s_add_msg, tr("Controleren...", "Checking..."));
    s_probe_state = 1;
    pthread_t th;
    if (pthread_create(&th, NULL, probe_thread, (void *)(uintptr_t)++s_probe_gen) != 0) { s_probe_state = 3; return; }
    pthread_detach(th);
}
static void open_add_window(int kind, int slot) {
    s_add_kind = kind; s_add_slot = slot;
    g_modal_wide = 1;
    lv_obj_t * p = modal_open(tr("Stekker toevoegen", "Add a socket"), 480);
    lv_obj_add_event_cb(p, add_gone, LV_EVENT_DELETE, NULL);
    ui_form_t f = ui_form_begin(p, 4, 70, modal_form_w());
    ui_form_t g = ui_form_group_begin(&f, 1, tr("STEKKER", "SOCKET"));
    ui_form_cols(&g, 2);
    s_add_name = ui_form_field(&g, 1, tr("Naam", "Name"), 0);
    lv_textarea_set_placeholder_text(s_add_name, tr("Wasmachine", "Washing machine"));
    lv_textarea_set_max_length(s_add_name, sizeof settings.hw_socket_name[0] - 1);
    s_add_ip = ui_form_field(&g, 1, tr("IP-adres", "IP address"), 0);
    lv_textarea_set_accepted_chars(s_add_ip, "0123456789.");
    ta_make_numeric(s_add_ip);
    lv_textarea_set_placeholder_text(s_add_ip, "192.168.1.53");
    ui_form_group_end(&g);
    ui_form_cols(&f, 1);
    ui_form_btn_t b[1] = { { tr("Toevoegen", "Add"), 200, on_add_go, NULL, 0 } };
    s_add_msg = ui_form_buttons_msg(&f, b, 1, NULL);
    ui_form_end(&f);
    s_probe_state = 0;
    s_add_tmr = lv_timer_create(add_tick, 200, NULL);
}

/* ==================== tab Stekkers ==================== */
static int first_free_socket(void) { for (int i = 0; i < HW_SOCKET_MAX; i++) if (!settings.hw_socket_host[i][0]) return i; return -1; }
static const char * sock_name(int i) { return settings.hw_socket_name[i][0] ? settings.hw_socket_name[i] : settings.hw_socket_host[i]; }
static void on_sock_add(lv_event_t * e) { (void)e; int i = first_free_socket(); if (i >= 0) open_add_window(ADD_SOCKET, i); }
static int s_ren_slot, s_del_slot;
static void on_sock_rename_save(lv_event_t * e) {
    (void)e;
    if (!g_prompt_ta) return;
    char t[24]; snprintf(t, sizeof t, "%s", lv_textarea_get_text(g_prompt_ta));
    char * a = t; while (*a == ' ') a++;
    size_t n = strlen(a); while (n && a[n - 1] == ' ') a[--n] = 0;
    if (!a[0]) return;                                     /* an empty name: keep the old one */
    snprintf(settings.hw_socket_name[s_ren_slot], sizeof settings.hw_socket_name[0], "%s", a);
    settings_save();
    rebuild_later(TAB_SOCKETS);
}
/* Rename the socket: the same question as the Z-Wave screen ("Behoud <naam>" / "Bewaar nieuwe naam"). Hernoem only
 * changes the name; a socket with another address is removed and added again. */
static void on_sock_rename(lv_event_t * e) {
    s_ren_slot = (int)(intptr_t)lv_event_get_user_data(e);
    if (!g_it_win || s_ren_slot < 0 || s_ren_slot >= HW_SOCKET_MAX) return;
    char t[64], keep[64];
    snprintf(t, sizeof t, tr("%s hernoemen", "Rename %s"), sock_name(s_ren_slot));
    snprintf(keep, sizeof keep, tr("Behoud %s", "Keep %s"), sock_name(s_ren_slot));
    ui_form_prompt(g_it_win, t, NULL, sock_name(s_ren_slot), keep, tr("Bewaar nieuwe naam", "Save new name"), on_sock_rename_save, NULL, &g_prompt_ta);
    if (g_prompt_ta) { lv_textarea_set_max_length(g_prompt_ta, sizeof settings.hw_socket_name[0] - 1); forget_on_delete(g_prompt_ta, &g_prompt_ta); }
}
static void on_sock_del_yes(lv_event_t * e) {
    (void)e;
    int i = s_del_slot;                                    /* the slot is emptied, the others keep their number (tiles use it) */
    if (i < 0 || i >= HW_SOCKET_MAX) return;
    settings.hw_socket_host[i][0] = 0;
    settings.hw_socket_name[i][0] = 0;
    settings_save();
    rebuild_later(TAB_SOCKETS);
}
static void on_sock_del(lv_event_t * e) {
    s_del_slot = (int)(intptr_t)lv_event_get_user_data(e);
    if (!g_it_win || s_del_slot < 0 || s_del_slot >= HW_SOCKET_MAX) return;
    char t[64], b[160], keep[64];
    snprintf(t, sizeof t, "%s", tr("Stekker verwijderen?", "Remove the socket?"));
    snprintf(b, sizeof b, tr("\"%s\" verdwijnt van deze Toon. De stekker zelf blijft werken.", "\"%s\" disappears from this Toon. The socket itself keeps working."), sock_name(s_del_slot));
    snprintf(keep, sizeof keep, tr("Behoud %s", "Keep %s"), sock_name(s_del_slot));
    ui_form_dialog(g_it_win, t, b, keep, tr("Verwijderen", "Remove"), UI_BAD_BG, on_sock_del_yes, NULL);
}
static void build_sockets(lv_obj_t * page) {
    ui_form_t f = ui_form_begin(page, 0, 0, g_it_W);
    int n = homewizard_socket_count();
    char h[64];
    snprintf(h, sizeof h, tr("HOMEWIZARD STEKKERS (%d VAN %d)", "HOMEWIZARD SOCKETS (%d OF %d)"), n, HW_SOCKET_MAX);
    ui_form_t g = ui_form_group_begin(&f, 1, h);
    lv_obj_t * l = ui_form_list(&g, 1, HW_SOCKET_MAX, tr("Nog geen stekker.", "No socket yet."),
                                tr("Hernoem", "Rename"), on_sock_rename, on_sock_del);
    for (int i = 0; i < HW_SOCKET_MAX; i++) {
        if (!settings.hw_socket_host[i][0]) continue;
        char t[64]; snprintf(t, sizeof t, "%s\t%s", sock_name(i), settings.hw_socket_host[i]);
        ui_form_list_add(l, UI_FORM_LIST_NOBAR, t, NULL, i);
    }
    for (int i = n; i < HW_SOCKET_MAX; i++)        /* every place shown; the first free one has the add button */
        ui_form_list_add_slot(l, i == n ? tr("Een HomeWizard Energy Socket", "A HomeWizard Energy Socket") : NULL,
                              i == n ? tr("Stekker toevoegen", "Add a socket") : NULL, on_sock_add, NULL);
    ui_form_group_end(&g);
    ui_form_note(&f, tr("Zet 'Lokale API' aan in de HomeWizard Energy-app en geef elke stekker een vast IP-adres in je router. "
                        "Stekkers staan op het Apparaten-scherm.",
                        "Switch on 'Local API' in the HomeWizard Energy app and give every socket a fixed IP address in your router. "
                        "Sockets are on the Devices screen."));
    ui_form_end(&f);
}

/* ==================== tab Overig ==================== */
static void on_vent(lv_event_t * e) {
    settings.enable_vent = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
    integ_note_restart();                        /* the Itho poller only starts at boot (main.c) */
}
/* also the header switch of the Home Assistant window */
void settings_integ_on_ha(lv_event_t * e) {
    settings.enable_ha = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
    integ_note_restart();
}
static void on_video(lv_event_t * e) {
    settings.video_enabled = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
    video_set_enabled(settings.video_enabled);   /* Toon 1: warm pipeline on / off now */
    ui_refresh_home();                           /* the button comes or goes now, not after a restart */
}
static void on_vent_homey(lv_event_t * e) { open_vent_homey_modal(e); }
static void on_ha_open(lv_event_t * e) { open_ha_entities_modal(e); }
static void build_other(lv_obj_t * page) {
    ui_form_t f = ui_form_begin(page, 0, 0, g_it_W);
    ui_form_cols(&f, 2);
    ui_form_t a = ui_form_group_begin(&f, 1, tr("ITHO-VENTILATIE", "ITHO VENTILATION"));
    ui_form_toggle(&a, 1, tr("Inschakelen", "Enable"), settings.enable_vent, on_vent, NULL, 0);
    addr_field(&a, 1, tr("IP-adres van de Itho WiFi-module", "IP address of the Itho WiFi module"), F_ITHO, settings.vent_host, sizeof settings.vent_host, 1, "192.168.1.30");
    ui_form_group_end(&a);
    ui_form_t b = ui_form_group_begin(&f, 1, tr("VENTILATIE VIA HOMEY", "VENTILATION VIA HOMEY"));
    ui_form_note(&b, tr("Een ventilator op twee Homey-relais, bijvoorbeeld een Shelly.", "A fan on two Homey relays, for example a Shelly."));
    ui_form_btn_t vb[1] = { { tr("Instellen...", "Set up..."), 240, on_vent_homey, NULL, UI_FORM_BTN_SEC } };
    ui_form_buttons_left(&b, vb, 1, NULL);
    ui_form_group_end(&b);
    ui_form_t c = ui_form_group_begin(&f, 1, "HOME ASSISTANT");
    ui_form_toggle(&c, 1, tr("Inschakelen", "Enable"), settings.enable_ha, settings_integ_on_ha, NULL, 0);
    ui_form_btn_t hb[1] = { { tr("HA-entiteiten instellen...", "Set up HA entities..."), 300, on_ha_open, NULL, UI_FORM_BTN_SEC } };
    ui_form_buttons_left(&c, hb, 1, NULL);
    ui_form_group_end(&c);
#ifdef TOON1
    ui_form_t d = ui_form_group_begin(&f, 1, tr("CAMERA (TOON 1)", "CAMERA (TOON 1)"));
#else
    ui_form_t d = ui_form_group_begin(&f, 1, tr("CAMERA (ALLEEN TOON 1)", "CAMERA (TOON 1 ONLY)"));
#endif
    ui_form_toggle(&d, 1, tr("Camera-knop op het startscherm", "Camera button on the home screen"), settings.video_enabled, on_video, NULL, 0);
    ui_form_note(&d, tr("Een tik toont het beeld van de deurbelcamera. Stel die in bij Home Assistant > Deurbel; zonder camera komt er geen knop.", "A tap shows the picture of the doorbell camera. Set it up under Home Assistant > Doorbell; without a camera there is no button."));
    ui_form_group_end(&d);
#ifndef TOON1
    ui_form_enable(d.card, 0);                    /* the video decoder is in a Toon 1 only */
#endif
    ui_form_end(&f);
}

/* ==================== the window ==================== */
static void (* const k_build[TAB_N])(lv_obj_t *) = { build_sockets, build_other };
static void rebuild_tab(int i) {
    if (i < 0 || i >= TAB_N || !g_it.page[i] || !lv_obj_is_valid(g_it.page[i])) return;
    lv_obj_clean(g_it.page[i]);
    k_build[i](g_it.page[i]);
    modal_attach_kb(g_it.page[i]);                /* the new fields get the keyboard */
}
static void rebuild_async(void * u) { if (g_it_win) rebuild_tab((int)(intptr_t)u); }
static void it_tick(lv_timer_t * t) {
    (void)t;
    if (!g_it_win) return;
}
static void it_gone(lv_event_t * e) {
    (void)e;
    if (g_it_timer) { lv_timer_del(g_it_timer); g_it_timer = NULL; }
    g_it_win = NULL; g_it_rs_btn = g_it_rs_msg = NULL;
    for (int i = 0; i < UI_TABS_MAX; i++) g_it.page[i] = NULL;
}
#define IT_PAGE_H (DESIGN_VER - 70 - UI_TABS_OVER - 14)   /* design px of a tab page, to 12 px above the bottom; Overig keeps its lower part free for the restart line */
void open_integrations_modal(lv_event_t * e) {
    (void)e;
#ifdef SIM
    if (getenv("SIM_INT_DATA")) {                 /* screenshots: meters, sockets and a source to show */
        snprintf(settings.p1_elec_host, sizeof settings.p1_elec_host, "192.168.1.40");
        static const char * const sn[3] = { "Wasmachine", "Droger", "Tv-hoek" };
        for (int i = 0; i < 3; i++) {
            snprintf(settings.hw_socket_name[i], sizeof settings.hw_socket_name[i], "%s", sn[i]);
            snprintf(settings.hw_socket_host[i], sizeof settings.hw_socket_host[i], "192.168.1.5%d", i);
        }
        settings.enable_ha = 1;
        snprintf(settings.ha_solar_entity, sizeof settings.ha_solar_entity, "sensor.solar_power");
    }
#endif
    g_modal_wide = 1;                             /* the form uses the whole width (STYLEGUIDE section 9) */
    lv_obj_t * p = modal_open(tr("Integraties", "Integrations"), 480);
    g_it_win = cur_modal;
    g_it_W = modal_form_w();
    lv_obj_add_event_cb(p, it_gone, LV_EVENT_DELETE, NULL);
    static const char * names[TAB_N];
    names[TAB_SOCKETS] = tr("Stekkers", "Sockets"); names[TAB_OTHER] = tr("Overig", "Other");
    ui_tabs_create(&g_it, p, 4, 70, g_it_W, IT_PAGE_H, names, TAB_N);
    for (int i = 0; i < TAB_N; i++) k_build[i](g_it.page[i]);
    for (int i = 0; i < TAB_N; i++) lv_obj_add_event_cb(lv_obj_get_child(g_it.bar, i), on_tab_click, LV_EVENT_CLICKED, NULL);
    ui_form_t fb = ui_form_begin(p, 4, DESIGN_VER - 12 - UI_FORM_BTN_H, g_it_W);   /* over the free lower part of Overig */
    ui_form_btn_t rb[1] = { { tr("Herstart Toon", "Restart Toon"), 240, open_restart_after_change, NULL, UI_FORM_BTN_RESTART } };
    lv_obj_t * rbtn[1];
    g_it_rs_msg = ui_form_buttons_msg(&fb, rb, 1, rbtn);
    g_it_rs_btn = rbtn[0];
    ui_form_end(&fb);
    lv_obj_set_style_text_align(g_it_rs_msg, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_style_text_font(g_it_rs_msg, SF(16), 0);
    restart_show();
    g_it_timer = lv_timer_create(it_tick, 1000, NULL);
    it_tick(NULL);
#ifdef SIM
    const char * st = getenv("SIM_INT_TAB");      /* screenshots: the tab, and a question on it */
    if (st) ui_tabs_select(&g_it, atoi(st));
    it_tick(NULL);
    restart_show();
    const char * dl = getenv("SIM_INT_DLG");
    if (dl) {
        lv_event_t fake; memset(&fake, 0, sizeof fake);
        if (!strcmp(dl, "rename"))   { fake.user_data = (void *)(intptr_t)0; on_sock_rename(&fake); }
        if (!strcmp(dl, "sockdel"))  { fake.user_data = (void *)(intptr_t)0; on_sock_del(&fake); }
        if (!strcmp(dl, "sockadd"))  open_add_window(ADD_SOCKET, 1);
        if (!strcmp(dl, "restart"))  integ_note_restart();
    }
#endif
}
#ifdef SIM
void settings_integ_sim_tab(int i) { ui_tabs_select(&g_it, i); it_tick(NULL); restart_show(); }
int settings_integ_sim_count(int tab) { return (tab >= 0 && tab < TAB_N && g_it.page[tab]) ? (int)lv_obj_get_child_cnt(g_it.page[tab]) : -1; }
int settings_integ_sim_rename(int slot, const char * name) {
    lv_event_t fake; memset(&fake, 0, sizeof fake);
    fake.user_data = (void *)(intptr_t)slot;
    g_prompt_ta = NULL;
    on_sock_rename(&fake);
    if (!g_prompt_ta) return 0;
    int ok = !strcmp(lv_textarea_get_text(g_prompt_ta), sock_name(slot));
    lv_textarea_set_text(g_prompt_ta, name);
    on_sock_rename_save(NULL);
    lv_obj_t * card = lv_obj_get_parent(g_prompt_ta);
    lv_obj_t * bd = lv_obj_get_parent(card);
    lv_obj_add_flag(bd, LV_OBJ_FLAG_HIDDEN);
    lv_obj_del_async(bd);
    return ok;
}
void settings_integ_sim_remove_socket(int slot) { s_del_slot = slot; on_sock_del_yes(NULL); }
lv_obj_t * settings_integ_sim_page(int i) { return (i >= 0 && i < TAB_N) ? g_it.page[i] : NULL; }
#endif
