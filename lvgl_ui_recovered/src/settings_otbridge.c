/*
 * settings_otbridge.c - Settings window "Aansluitingen": the meter adapters (Z-Wave, up to MA_MAX_DEV): a row per adapter with a dot,
 * its name, "Originele Toon-meteradapter" (+ the model when FreeToon's own driver knows it), what it measures, and Ingangen /
 * the red bin. Those and "Meteradapter toevoegen" open the flows of screen_meteradapters.c, which comes back here when it is done.
 * How the Toon talks to the boiler (Toon-keteladapter or an OTGW box) moved to the window "Ketel" (settings_ketel.c).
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
#include "ui_form.h"
#include "ma_admin.h"
#include "ketellog.h"


/* ---- the Meteradapter tab ---- */

static lv_obj_t * c_mlist, * c_mempty, * c_reset_btn;
static int c_mseq = -2;
static char c_muuid[MA_MAX_DEV][48];
static int c_mlist_w;

static const char * c_usage_name(const char * t) {
    if (!strcmp(t, "elec"))  return tr("stroom", "electricity");
    if (!strcmp(t, "gas"))   return tr("gas", "gas");
    if (!strcmp(t, "solar")) return tr("zon", "solar");
    if (!strcmp(t, "heat"))  return tr("warmte", "heat");
    if (!strcmp(t, "water")) return tr("water", "water");
    return t;
}
static const char * c_measure_name(int m) {
    if (m < 0) return "";
    return m == 1 ? tr("slimme meter", "smart meter") : m == 2 ? tr("laser", "laser") : tr("analoog", "analog");
}

/* The window lives on the top layer: a pushed screen would open UNDER it (invisible until the window
 * closes). Hide the window while the flow runs, show it again (and the fresh list) when it ends. */
static lv_obj_t * c_hidden_win;
static void flow_done(void) {
    if (c_hidden_win && lv_obj_is_valid(c_hidden_win)) lv_obj_clear_flag(c_hidden_win, LV_OBJ_FLAG_HIDDEN);
    c_hidden_win = NULL;
    c_mseq = -2;
}
static void c_flow(int kind, const char * uuid) {
    c_hidden_win = cur_modal;
    if (c_hidden_win) lv_obj_add_flag(c_hidden_win, LV_OBJ_FLAG_HIDDEN);
    screen_meteradapters_flow(kind, uuid, flow_done);
}
static void on_c_meters(lv_event_t * e) { c_flow(MA_FLOW_METERS, lv_event_get_user_data(e)); }
static void on_c_remove(lv_event_t * e) { c_flow(MA_FLOW_REMOVE, lv_event_get_user_data(e)); }
static void on_c_add(lv_event_t * e)    { (void)e; c_flow(MA_FLOW_ADD, NULL); }
static void on_c_reset(lv_event_t * e)  { (void)e; c_flow(MA_FLOW_RESET, NULL); }

static lv_obj_t * c_btn(lv_obj_t * par, const char * txt, int w, uint32_t col, lv_event_cb_t cb, void * ud) {
    lv_obj_t * b = lv_btn_create(par);
    lv_obj_set_size(b, SX(w), SY(44));
    lv_obj_set_style_bg_color(b, lv_color_hex(col), 0);
    lv_obj_set_style_radius(b, 10, 0);
    lv_obj_set_ext_click_area(b, 4);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    lv_obj_t * l = lv_label_create(b);
    lv_obj_set_style_text_color(l, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_text_font(l, SF(16), 0);
    lv_label_set_text(l, txt);
    lv_obj_center(l);
    return b;
}

#define C_MROW_H 84
#define C_USE_H  66      /* the line "In gebruik bij Stroom en gas" with its button */
static void build_meter_rows(const ma_info_t * inf) {
    if (!c_mlist) return;
    lv_obj_clean(c_mlist);
    if (inf->seq == 0 || inf->n == 0) {
        ui_label_set_text(c_mempty, inf->seq == 0
            ? tr("Wachten op gegevens van de meteradapter...", "Waiting for meter adapter data...")
            : tr("Geen meteradapter gekoppeld. Tik op Meteradapter toevoegen.", "No meter adapter paired. Tap Add meter adapter."));
        lv_obj_clear_flag(c_mempty, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_add_flag(c_mempty, LV_OBJ_FLAG_HIDDEN);
    const int W = c_mlist_w;
    for (int i = 0; i < inf->n && i < MA_MAX_DEV; i++) {
        const ma_dev_t * d = &inf->dev[i];
        snprintf(c_muuid[i], sizeof c_muuid[i], "%s", d->uuid);
        lv_obj_t * c = lv_obj_create(c_mlist);
        lv_obj_set_size(c, SX(W), SY(C_MROW_H));
        lv_obj_align(c, LV_ALIGN_TOP_LEFT, 0, SY(i * (C_MROW_H + UI_FORM_GAP)));
        lv_obj_set_style_bg_color(c, lv_color_hex(THEME_ROW_BG), 0);
        lv_obj_set_style_border_width(c, 0, 0);
        lv_obj_set_style_radius(c, 12, 0);
        lv_obj_set_style_pad_all(c, 0, 0);
        lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
        uint32_t col = d->dev_status == 2 ? UI_OK : UI_AMBER;
        lv_obj_t * dot = lv_obj_create(c);
        lv_obj_remove_style_all(dot);
        lv_obj_set_size(dot, SX(12), SX(12));
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(dot, lv_color_hex(col), 0);
        lv_obj_align(dot, LV_ALIGN_TOP_LEFT, SX(UI_FORM_PAD), SY(17) - SX(6));
        const int tx = UI_FORM_PAD + 22, bw = 150 + 12 + 50 + UI_FORM_PAD;
        char name[64];
        if (d->ident[0]) snprintf(name, sizeof name, "%s", d->ident);
        else snprintf(name, sizeof name, tr("Meteradapter %d", "Meter adapter %d"), i + 1);
        lv_obj_t * t = lv_label_create(c);
        lv_obj_set_style_text_font(t, SF(18), 0);
        lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
        lv_label_set_text(t, name);
        lv_obj_align(t, LV_ALIGN_TOP_LEFT, SX(tx), SY(6));
        lv_obj_t * s = lv_label_create(c);
        lv_obj_set_style_text_font(s, SF(14), 0);
        lv_obj_set_style_text_color(s, lv_color_hex(col), 0);
        lv_label_set_text(s, d->status_str[0] ? d->status_str :
                          d->dev_status == 2 ? tr("Verbonden", "Connected") :
                          d->dev_status == 1 ? tr("Niet verbonden", "Not connected") : tr("Niet ingesteld", "Not set up"));
        lv_obj_align_to(s, t, LV_ALIGN_OUT_RIGHT_MID, SX(12), 0);
        char sub[64];
        if (d->model[0]) snprintf(sub, sizeof sub, tr("Originele Toon-meteradapter (model %s)", "Original Toon meter adapter (model %s)"), d->model);
        else snprintf(sub, sizeof sub, "%s", tr("Originele Toon-meteradapter", "Original Toon meter adapter"));
        lv_obj_t * sl = lv_label_create(c);
        lv_obj_set_style_text_font(sl, SF(14), 0);
        lv_obj_set_style_text_color(sl, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_label_set_text(sl, sub);
        lv_obj_align(sl, LV_ALIGN_TOP_LEFT, SX(tx), SY(32));
        char m[200];
        /* grouped by how it is read: "Meet: stroom en gas (slimme meter), zonnepanelen (analoog)" */
        size_t o = (size_t)snprintf(m, sizeof m, "%s", tr("Meet: ", "Measures: "));
        int done[MA_MAX_USAGE] = { 0 }, groups = 0;
        for (int u = 0; u < d->n_usage && o < sizeof m; u++) {
            if (done[u]) continue;
            int ms = d->usage[u].measure, cnt = 0, total = 0;
            for (int v = u; v < d->n_usage; v++) if (d->usage[v].measure == ms) total++;
            o += (size_t)snprintf(m + o, sizeof m - o, "%s", groups++ ? ", " : "");
            for (int v = u; v < d->n_usage && o < sizeof m; v++) {
                if (d->usage[v].measure != ms) continue;
                done[v] = 1;
                cnt++;
                o += (size_t)snprintf(m + o, sizeof m - o, "%s%s",
                                      cnt == 1 ? "" : cnt == total ? tr(" en ", " and ") : ", ", c_usage_name(d->usage[v].type));
            }
            const char * mn = c_measure_name(ms);
            if (mn[0] && o < sizeof m) o += (size_t)snprintf(m + o, sizeof m - o, " (%s)", mn);
        }
        if (!d->n_usage) snprintf(m, sizeof m, "%s", tr("Nog geen ingangen ingesteld: tik op Ingangen.", "No inputs set yet: tap Inputs."));
        lv_obj_t * ml = lv_label_create(c);
        lv_obj_set_style_text_font(ml, SF(16), 0);
        lv_obj_set_style_text_color(ml, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_size(ml, SX(W - tx - bw - 12), SY(22));      /* one line, cut with "..." when long */
        lv_label_set_long_mode(ml, LV_LABEL_LONG_DOT);
        lv_label_set_text(ml, m);
        lv_obj_align(ml, LV_ALIGN_TOP_LEFT, SX(tx), SY(56));
        lv_obj_t * br = c_btn(c, LV_SYMBOL_TRASH, 50, UI_BAD_BG, on_c_remove, c_muuid[i]);   /* the red bin, as in the lists */
        lv_obj_align(br, LV_ALIGN_RIGHT_MID, -SX(UI_FORM_PAD), 0);
        lv_obj_t * bm = c_btn(c, tr("Ingangen", "Inputs"), 150, UI_FORM_BTN_SEC, on_c_meters, c_muuid[i]);   /* opens "Ingangen instellen" */
        lv_obj_align(bm, LV_ALIGN_RIGHT_MID, -SX(UI_FORM_PAD + 50 + 12), 0);
    }
    /* What Stroom en gas uses the adapter for, and the way there (only with room under the cards). */
    int n = inf->n < MA_MAX_DEV ? inf->n : MA_MAX_DEV;
    if (n < MA_MAX_DEV) {
        lv_obj_t * u = lv_obj_create(c_mlist);
        lv_obj_set_size(u, SX(W), SY(C_USE_H));
        lv_obj_align(u, LV_ALIGN_TOP_LEFT, 0, SY(n * (C_MROW_H + UI_FORM_GAP)));
        lv_obj_set_style_bg_color(u, lv_color_hex(THEME_ROW_BG), 0);
        lv_obj_set_style_border_width(u, 0, 0);
        lv_obj_set_style_radius(u, 12, 0);
        lv_obj_set_style_pad_all(u, 0, 0);
        lv_obj_clear_flag(u, LV_OBJ_FLAG_SCROLLABLE);
        char t[96];
        settings_meters_adapter_use(t, sizeof t);
        lv_obj_t * l = lv_label_create(u);
        lv_obj_set_style_text_font(l, SF(16), 0);
        lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
        lv_label_set_text(l, t);
        lv_obj_align(l, LV_ALIGN_TOP_LEFT, SX(UI_FORM_PAD), SY(10));
        lv_obj_t * l2 = lv_label_create(u);
        lv_obj_set_style_text_font(l2, SF(14), 0);
        lv_obj_set_style_text_color(l2, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_label_set_text(l2, tr("Welke meter de Toon gebruikt, kies je daar.", "Which meter the Toon uses, you choose there."));
        lv_obj_align(l2, LV_ALIGN_TOP_LEFT, SX(UI_FORM_PAD), SY(36));
        lv_obj_t * b = ui_form_button(u, tr("Stroom en gas...", "Power and gas..."), 240, UI_FORM_BTN_SEC, open_meters_modal, NULL);
        lv_obj_align(b, LV_ALIGN_RIGHT_MID, -SX(10), 0);
    }
}

static void build_meter_tab(lv_obj_t * page, int W) {
    ui_form_t f = ui_form_begin(page, 0, 0, W);
    int x, w;
    lv_obj_t * par = ui_form_custom(&f, 1, MA_MAX_DEV * (C_MROW_H + UI_FORM_GAP) - UI_FORM_GAP, &x, &w);
    c_mlist = lv_obj_create(par);
    lv_obj_remove_style_all(c_mlist);
    lv_obj_set_size(c_mlist, SX(w), SY(MA_MAX_DEV * (C_MROW_H + UI_FORM_GAP)));
    lv_obj_align(c_mlist, LV_ALIGN_TOP_LEFT, SX(x), SY(f.y));
    lv_obj_clear_flag(c_mlist, LV_OBJ_FLAG_SCROLLABLE);
    c_mlist_w = w;
    c_mempty = lv_label_create(par);
    lv_obj_set_style_text_font(c_mempty, SF(16), 0);
    lv_obj_set_style_text_color(c_mempty, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_width(c_mempty, SX(w));
    lv_label_set_long_mode(c_mempty, LV_LABEL_LONG_WRAP);
    lv_label_set_text(c_mempty, "");
    lv_obj_align(c_mempty, LV_ALIGN_TOP_LEFT, SX(x), SY(f.y + 8));
    ui_form_btn_t b[2] = {
        { tr("Adapter overnemen", "Take over adapter"), 220, on_c_reset, NULL, 0 },
        { tr("Meteradapter toevoegen", "Add meter adapter"), 280, on_c_add, NULL, 0 },
    };
    lv_obj_t * mb[2];
    ui_form_buttons(&f, b, 2, mb);
    c_reset_btn = mb[0];
    ui_form_end(&f);
    c_mseq = -2;
}

/* ---- the window ---- */

static void connections_tick(void) {
    ma_info_t inf;
    ma_get_info(&inf);
    if (inf.seq != c_mseq) { c_mseq = inf.seq; build_meter_rows(&inf); }
}

void open_connections_modal(lv_event_t * e) {
    (void)e;
    g_modal_wide = 1;
    lv_obj_t * p = modal_open(tr("Aansluitingen", "Connections"), 600);
    const int W = modal_form_w();
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_OFF);
    modal_set_subtitle(tr("Meteradapters", "Meter adapters"));
    lv_obj_t * pg = lv_obj_create(p);
    lv_obj_remove_style_all(pg);
    lv_obj_set_size(pg, SX(W), SY(DESIGN_VER - 70 - 16));
    lv_obj_align(pg, LV_ALIGN_TOP_LEFT, SX(4), SY(70));
    lv_obj_clear_flag(pg, LV_OBJ_FLAG_SCROLLABLE);
    build_meter_tab(pg, W);
    connections_tick();
    modal_tick_fn = connections_tick;
    modal_timer = lv_timer_create(modal_timer_cb, 500, NULL);
}

#ifdef SIM
/* The sim test reaches the controls: 9 meter list, 10 empty text, 11 Adapter overnemen */
lv_obj_t * settings_conn_sim_obj(int which) {
    switch (which) {
    case 9: return c_mlist;       case 10: return c_mempty;     case 11: return c_reset_btn;
    }
    return NULL;
}
#endif
