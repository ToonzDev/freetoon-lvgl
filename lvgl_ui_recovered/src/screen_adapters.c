/*
 * Adapters screen — Settings -> Adapters.
 *
 * Status + diagnostics for the Toon's two hardware adapters:
 *
 *   Meteradapter  — the built-in smart-meter reader. It is a Z-Wave node
 *                   (HAE_METER); happ_pwrusage aggregates it and publishes the
 *                   live power on the ElectricityFlowMeter BoxTalk service
 *                   (see meteradapter.c). "Found" = an HAE_METER node is in the
 *                   Z-Wave device list (zwave.h: zwave_request_list);
 *                   "Online" = flow notifies are fresh (meter_state.connected).
 *                   A "Pair via Z-Wave" button starts Z-Wave inclusion — gated
 *                   behind an explicit confirm so we never auto-fire a mutating
 *                   Z-Wave action (a probe once wiped the controller).
 *
 *   Keteladapter  — the boiler adapter. WIRED (OpenTherm over /dev/ttymxc0),
 *                   not Z-Wave, so there is nothing to pair. "Online" =
 *                   happ_thermstat reports otCommError==0 (toon_state).
 */
#include "screens.h"
#include "display.h"
#include "i18n.h"
#include "settings.h"
#include "theme.h"
#include "boxtalk.h"
#include "zwave.h"
#include "meteradapter.h"
#include "ketellog.h"
#include "platform.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define COL_BG       THEME_BG
#define COL_CARD     THEME_CARD_BG
#define COL_TEXT_HI  THEME_TEXT_HI
#define COL_TEXT_DIM THEME_TEXT_DIM
#define COL_OK       (settings.home_light_mode ? 0x16a34a : 0x2e6e3a)
#define COL_WARN     (settings.home_light_mode ? 0xdc2626 : 0x6e3a3a)
#define COL_OFF      THEME_OFF
#define COL_GREEN    (settings.home_light_mode ? 0x16a34a : 0x36c46b)
#define COL_RED      (settings.home_light_mode ? 0xdc2626 : 0xd4574f)
#define COL_AMBER    (settings.home_light_mode ? 0xd97706 : 0xd9a23a)

static lv_obj_t * scr_root      = NULL;
static lv_obj_t * lbl_met_state = NULL;
static lv_obj_t * lbl_met_sub   = NULL;
static lv_obj_t * lbl_ket_state = NULL;
static lv_obj_t * lbl_ket_sub   = NULL;
static lv_obj_t * btn_ketlog    = NULL;   /* boiler serial capture (#64) */
static lv_obj_t * lbl_ketlog    = NULL;
static lv_timer_t * refresh_timer = NULL;

static int  g_met_found  = 0;     /* HAE_METER node present in Z-Wave list */
static int  g_met_scanned = 0;    /* a Z-Wave device list has come in */
static int  g_query_ticks = 0;

/* probe_happ_pwrusage is provided by meteradapter.c (declared in meteradapter.h) */

/* ===================================================================== */
/* Meter Z-Wave "found" detection                                        */
/* ===================================================================== */
/* The Z-Wave device list (zwave.h) has every node; the meter shows up as an
 * HAE_METER* type. */
static void scan_met_found(void) {
    static zwave_node_t nodes[ZWAVE_NODE_MAX];
    int n = 0;
    if (!zwave_poll_list(nodes, ZWAVE_NODE_MAX, &n)) return;
    const zwave_node_t * m = NULL;
    for (int i = 0; i < n && !m; i++)
        if (strstr(nodes[i].type, "HAE_METER")) m = &nodes[i];
    g_met_found = (m != NULL);
    g_met_scanned = 1;
    if (m) {
        time_t now = time(NULL);
        fprintf(stderr, "[adapters] Z-Wave meter node found: '%s' (online=%d, last_flow=%ld s ago, power=%.1f W)\n",
                m->type, meter_state.connected,
                meter_state.last_flow_s ? (long)(now - meter_state.last_flow_s) : -1L,
                (double)meter_state.power_w);
    } else {
        fprintf(stderr, "[adapters] Z-Wave scan: no HAE_METER in the device list (%d nodes)\n", n);
    }
}

/* ===================================================================== */
/* Status text                                                           */
/* ===================================================================== */
static void update_meter_labels(void) {
    /* Power readings alone do not prove an adapter: happ_pwrusage keeps
     * publishing (0 W) after the adapter is removed. Once the Z-Wave list
     * is in, "Online" needs the HAE_METER node in it as well. */
    int online = meter_state.connected && (g_met_found || !g_met_scanned);
    uint32_t col = online ? COL_GREEN : (g_met_found ? COL_AMBER : COL_RED);
    lv_obj_set_style_text_color(lbl_met_state, lv_color_hex(col), 0);

    if (online)
        lv_label_set_text_fmt(lbl_met_state, tr("Online  -  %.0f W", "Online  -  %.0f W"), (double)meter_state.power_w);
    else if (g_met_found)
        lv_label_set_text(lbl_met_state, tr("Gevonden - geen live data", "Found - no live data"));
    else
        lv_label_set_text(lbl_met_state, tr("Niet gevonden", "Not found"));

    if (online)
        lv_label_set_text(lbl_met_sub, tr("Z-Wave slimme meter - publiceert op ElectricityFlowMeter.", "Z-Wave smart meter - publishing on ElectricityFlowMeter."));
    else if (g_met_found)
        lv_label_set_text(lbl_met_sub, tr("Meter is gekoppeld maar meet geen verbruik. Controleer P1-kabel of pulssensor.", "Meter is paired but not measuring. Check P1 cable or pulse sensor."));
    else
        lv_label_set_text(lbl_met_sub, tr("Geen meetadapter gekoppeld. Tik op \"Beheren\" om er een toe te voegen.", "No meter adapter paired. Tap \"Manage\" to add one."));
}

static void update_ket_labels(void) {
    int online = (toon_state.ot_comm_error == 0);
    lv_obj_set_style_text_color(lbl_ket_state, lv_color_hex(online ? COL_GREEN : COL_RED), 0);
    if (online)
        lv_label_set_text_fmt(lbl_ket_state, tr("Online  -  ketel %.0f C, mod %.0f%%", "Online  -  boiler %.0f C, mod %.0f%%"),
            (double)toon_state.boiler_out_temp, (double)toon_state.modulation_level);
    else
        lv_label_set_text(lbl_ket_state, tr("Offline - OpenTherm communicatiefout", "Offline - OpenTherm comm error"));

    /* Boiler serial capture (#64): its status replaces the subtitle while it
     * runs or has a log, so the user sees it is recording and where the log is. */
    ketellog_status_t kl;
    ketellog_get_status(&kl);
    if (btn_ketlog) {
        if (kl.available) lv_obj_clear_flag(btn_ketlog, LV_OBJ_FLAG_HIDDEN);
        else              lv_obj_add_flag(btn_ketlog, LV_OBJ_FLAG_HIDDEN);
        if (lbl_ketlog)
            lv_label_set_text(lbl_ketlog, kl.active || kl.starting ? tr("Ketel-log stop", "Stop boiler log")
                                                                   : tr("Ketel-log", "Boiler log"));
    }
    if (kl.available && kl.starting) {
        lv_label_set_text(lbl_ket_sub, tr("Ketel-log starten (happ_thermstat herstart, max. 1 minuut)...",
                                          "Starting boiler log (happ_thermstat restarts, up to 1 minute)..."));
    } else if (kl.available && kl.active) {
        lv_label_set_text_fmt(lbl_ket_sub,
            tr("Ketel-log loopt nog %ld min (%ld kB), ook na wisselen naar de Eneco-software. "
               "Ophalen: http://<ip-van-de-toon>/freetoon-ketellog.txt",
               "Boiler log running, %ld min left (%ld kB), also after switching to the stock UI. "
               "Fetch: http://<toon-ip>/freetoon-ketellog.txt"),
            kl.minutes_left, kl.log_bytes / 1024);
    } else if (kl.available && kl.result[0] && strncmp(kl.result, "OK", 2) != 0
               && strcmp(kl.result, "stopped") != 0) {
        lv_label_set_text_fmt(lbl_ket_sub, tr("Ketel-log: %s", "Boiler log: %s"), kl.result);
    } else if (kl.available && kl.log_bytes > 0) {
        lv_label_set_text_fmt(lbl_ket_sub,
            tr("Ketel-log klaar (%ld kB): http://<ip-van-de-toon>/freetoon-ketellog.txt",
               "Boiler log ready (%ld kB): http://<toon-ip>/freetoon-ketellog.txt"),
            kl.log_bytes / 1024);
    } else if (platform_is_retoon()) {
        lv_label_set_text(lbl_ket_sub,
            tr("Bedrade OpenTherm-adapter, geregeld door ReToon (toon-boilerd) - koppelen niet nodig.",
               "Wired OpenTherm adapter, driven by ReToon (toon-boilerd) - no pairing needed."));
    } else {
        lv_label_set_text(lbl_ket_sub,
            tr("Bedrade OpenTherm-adapter (/dev/ttymxc0) - koppelen niet nodig.",
               "Wired OpenTherm adapter (/dev/ttymxc0) - no pairing needed."));
    }
}

/* ===================================================================== */
/* Buttons                                                               */
/* ===================================================================== */
static void on_met_test(lv_event_t * e) {
    (void)e;
    fprintf(stderr, "[adapters] on_met_test: query Z-Wave devices + probe happ_pwrusage\n");
    zwave_request_list();   /* refresh found-state; flow drives online */
    probe_happ_pwrusage();
    g_query_ticks = 2;
    lv_label_set_text(lbl_met_sub, tr("Z-Wave + live verbruik opvragen...", "Querying Z-Wave + live flow..."));
}

static void on_ket_test(lv_event_t * e) {
    (void)e;
    boxtalk_request_boiler_refresh();
    lv_label_set_text(lbl_ket_sub, tr("Ketel opnieuw opvragen (happ_thermstat)...", "Re-querying boiler (happ_thermstat)..."));
}

/* Boiler serial capture (#64): start 60 min, or stop a running one. */
static void on_ketlog(lv_event_t * e) {
    (void)e;
    ketellog_status_t kl;
    ketellog_get_status(&kl);
    if (kl.active || kl.starting) ketellog_stop();
    else                          ketellog_start(60);
    update_ket_labels();
}

/* --- manage: add / configure / remove meter adapters (screen_meteradapters.c) */
static void on_manage_clicked(lv_event_t * e) {
    (void)e;
    ui_push(screen_meteradapters_create());
}

/* ===================================================================== */
/* Refresh loop                                                          */
/* ===================================================================== */
static void refresh_cb(lv_timer_t * t) {
    (void)t;
    scan_met_found();

    /* Refresh the Z-Wave device list periodically (read-only) so "found"
     * stays current without continuous polling of the value. */
    if (g_query_ticks <= 0) {
        zwave_request_list();
        if (g_met_found && !meter_state.connected) {
            probe_happ_pwrusage();
        }
        g_query_ticks = 5;
    } else {
        g_query_ticks--;
    }

    update_meter_labels();
    update_ket_labels();
}

/* ===================================================================== */
/* Screen build                                                          */
/* ===================================================================== */
static void back_async(void * u) { (void)u; ui_pop(); }
static void on_back(lv_event_t * e) {
    (void)e;
    lv_async_call(back_async, NULL);
}

static void on_scr_event(lv_event_t * e) {
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_SCREEN_LOADED) {
        if (refresh_timer) lv_timer_resume(refresh_timer);
        g_query_ticks = 0;
    } else if (c == LV_EVENT_SCREEN_UNLOADED) {
        if (refresh_timer) lv_timer_pause(refresh_timer);
    }
}

static lv_obj_t * mk_btn(lv_obj_t * parent, const char * txt, uint32_t col,
                         lv_event_cb_t cb, lv_obj_t ** out_lbl) {
    lv_obj_t * b = lv_btn_create(parent);
    lv_obj_set_size(b, SX(220), SY(50));
    lv_obj_set_style_bg_color(b, lv_color_hex(col), 0);
    lv_obj_set_style_radius(b, 10, 0);
    lv_obj_set_ext_click_area(b, 8);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * l = lv_label_create(b);
    lv_obj_set_style_text_color(l, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_text_font(l, SF(20), 0);
    lv_label_set_text(l, txt);
    lv_obj_center(l);
    if (out_lbl) *out_lbl = l;
    return b;
}

/* Build one adapter card. Returns the card; fills *out_state / *out_sub with
 * the status + subtitle labels for the refresh loop to update. */
static lv_obj_t * mk_card(int y, const char * title, const char * kind,
                          lv_obj_t ** out_state, lv_obj_t ** out_sub) {
    lv_obj_t * card = lv_obj_create(scr_root);
    lv_obj_set_size(card, DISP_HOR - 44, SY(210));
    lv_obj_align(card, LV_ALIGN_TOP_LEFT, 22, y);
    lv_obj_set_style_bg_color(card, lv_color_hex(COL_CARD), 0);
    lv_obj_set_style_border_color(card, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(card, settings.home_light_mode ? 1 : 0, 0);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_set_style_pad_all(card, 16, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t * tt = lv_label_create(card);
    lv_obj_set_style_text_color(tt, lv_color_hex(COL_TEXT_HI), 0);
    lv_obj_set_style_text_font(tt, SF(22), 0);
    lv_label_set_text(tt, title);
    lv_obj_align(tt, LV_ALIGN_TOP_LEFT, 0, 0);

    lv_obj_t * kd = lv_label_create(card);
    lv_obj_set_style_text_color(kd, lv_color_hex(COL_TEXT_DIM), 0);
    lv_obj_set_style_text_font(kd, SF(14), 0);
    lv_label_set_text(kd, kind);
    lv_obj_align(kd, LV_ALIGN_TOP_LEFT, 2, SY(34));

    lv_obj_t * st = lv_label_create(card);
    lv_obj_set_style_text_font(st, SF(22), 0);
    lv_obj_set_style_text_color(st, lv_color_hex(COL_TEXT_DIM), 0);
    lv_label_set_text(st, "...");
    lv_obj_align(st, LV_ALIGN_TOP_LEFT, 0, SY(64));
    *out_state = st;

    lv_obj_t * sub = lv_label_create(card);
    lv_obj_set_style_text_font(sub, SF(14), 0);
    lv_obj_set_style_text_color(sub, lv_color_hex(COL_TEXT_DIM), 0);
    /* Stay left of the button column (buttons SX(220) wide, right-aligned at
     * y 0 and SY(64)): card width - 2x16 padding - button - gap. */
    lv_obj_set_width(sub, (DISP_HOR - 44) - 32 - SX(220) - SX(16));
    lv_label_set_long_mode(sub, LV_LABEL_LONG_WRAP);
    lv_label_set_text(sub, "");
    lv_obj_align(sub, LV_ALIGN_TOP_LEFT, 0, SY(104));
    *out_sub = sub;

    return card;
}

static int scr_light_mode = -1;

lv_obj_t * screen_adapters_create(void) {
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

    lv_obj_t * x = lv_btn_create(scr_root);
    int x_w = (DISP_HOR < 1000) ? 68 : 74;
    int x_h = (DISP_VER < 600) ? 46 : 50;
    lv_obj_set_size(x, x_w, x_h);
    lv_obj_align(x, LV_ALIGN_TOP_RIGHT, SX(-16), SY(12));
    lv_obj_set_style_bg_color(x, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_style_radius(x, 12, 0);
    lv_obj_set_ext_click_area(x, 25);
    lv_obj_add_event_cb(x, on_back, LV_EVENT_CLICKED, NULL);
    lv_obj_t * xl = lv_label_create(x);
    lv_label_set_text(xl, LV_SYMBOL_CLOSE);
    lv_obj_set_style_text_font(xl, SF(22), 0);
    lv_obj_set_style_text_color(xl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_center(xl);

    lv_obj_t * title = lv_label_create(scr_root);
    lv_obj_set_style_text_color(title, lv_color_hex(COL_TEXT_HI), 0);
    lv_obj_set_style_text_font(title, SF(28), 0);
    lv_label_set_text(title, tr("Adapters", "Adapters"));
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, SX(24), SY(20));

    /* Meteradapter card + buttons. */
    lv_obj_t * mcard = mk_card(SY(86), tr("Meteradapter", "Meteradapter"), tr("Slimme meter - Z-Wave", "Smart meter - Z-Wave"),
                               &lbl_met_state, &lbl_met_sub);
    mk_btn(mcard, tr("Test", "Test"), 0x2a4060, on_met_test, NULL);
    lv_obj_t * met_test = lv_obj_get_child(mcard, lv_obj_get_child_cnt(mcard) - 1);
    lv_obj_align(met_test, LV_ALIGN_TOP_RIGHT, 0, 0);
    mk_btn(mcard, tr("Beheren", "Manage"), COL_OK, on_manage_clicked, NULL);
    lv_obj_t * met_pair = lv_obj_get_child(mcard, lv_obj_get_child_cnt(mcard) - 1);
    lv_obj_align(met_pair, LV_ALIGN_TOP_RIGHT, 0, SY(64));

    /* Keteladapter card + button. */
    lv_obj_t * kcard = mk_card(SY(312), tr("Keteladapter", "Keteladapter"), tr("Ketel - bedraad (OpenTherm)", "Boiler - wired (OpenTherm)"),
                               &lbl_ket_state, &lbl_ket_sub);
    mk_btn(kcard, tr("Test", "Test"), 0x2a4060, on_ket_test, NULL);
    lv_obj_t * ket_test = lv_obj_get_child(kcard, lv_obj_get_child_cnt(kcard) - 1);
    lv_obj_align(ket_test, LV_ALIGN_TOP_RIGHT, 0, 0);
    /* ReToon pushes the boiler state itself: nothing to ask happ_thermstat */
    if (platform_is_retoon()) lv_obj_add_flag(ket_test, LV_OBJ_FLAG_HIDDEN);
    btn_ketlog = mk_btn(kcard, tr("Ketel-log", "Boiler log"), 0x2a4060, on_ketlog, &lbl_ketlog);
    lv_obj_align(btn_ketlog, LV_ALIGN_TOP_RIGHT, 0, SY(64));

    update_meter_labels();
    update_ket_labels();

    refresh_timer = lv_timer_create(refresh_cb, 1000, NULL);
    return scr_root;
}
