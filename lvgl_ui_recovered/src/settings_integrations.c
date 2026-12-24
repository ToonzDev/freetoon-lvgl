/*
 * settings_integrations.c - Settings window "Integraties" (P1 / water / ventilation / HA
 * sources) with its sub-windows: Home Assistant entities, ventilation via Homey, energy
 * statistics and "Energiegeschiedenis herstellen". Moved out of screen_settings.c (#104); the
 * shared window helpers are in settings_internal.h.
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
#include "p1esphome.h"
#include "ma_admin.h"         /* ma_get_info */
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
#include "energy_loggers.h"
#include <math.h>
#include "ui_form.h"
#include "hostparse.h"
/* The Integraties window itself is in settings_integ.c. */
void settings_integ_on_ha(lv_event_t * e);   /* settings_integ.c: Home Assistant on / off */

/* ---- the Energiebronnen window of #140 (opened from Integraties > Energie, "Bron per waarde..."). It is to be
 * replaced by the window "Stroom en gas" (docs/ui-polish/SETTINGS-PLAN.md). ---- */
static lv_obj_t * lbl_energy_src = NULL;    /* no button label any more: Integraties shows the source itself */
static lv_obj_t * dd_energy_src = NULL;     /* in the Energiebronnen window */
static void src_tick(void);
static void on_int_energy_src(lv_event_t * e) {
    settings.energy_source = (int)lv_dropdown_get_selected(lv_event_get_target(e));
    if (settings.energy_source == ENERGY_SRC_HOMEWIZARD) settings.enable_p1_elec = 1;
    settings_save();
    if (settings.energy_source == ENERGY_SRC_HOMEWIZARD) homewizard_ensure_started();   /* live */
    if (settings.energy_source == ENERGY_SRC_ESPHOME) p1esphome_start();                 /* reads its host every round */
    if (settings.energy_source == ENERGY_SRC_HA && settings.enable_ha) ha_start();       /* reconnect: reads the sensors at once */
    src_tick();
}

/* ============== Ventilation via Homey (vent_homey.c) ============== */
/* A plain fan (off / low / high) on two relays Homey knows, e.g. a Shelly
 * Plus 2PM in switch mode. Pick the two relay devices and which relays make
 * "Laag" and "Hoog"; the ventilation tile then drives them. */
#define VH_MAX 256
typedef struct { char id[HY_ID_LEN]; char cap[24]; char label[HY_NAME_LEN + 24]; } vh_opt_t;
static vh_opt_t vh_opt[VH_MAX];
static int  vh_n;
static int vh_cmp(const void * a, const void * b) {
    return strncasecmp(((const vh_opt_t *)a)->label, ((const vh_opt_t *)b)->label, sizeof ((const vh_opt_t *)a)->label);
}
static void vh_save(void) { settings_save(); }
static void on_vh_enable(lv_event_t * e) {
    settings.vent_homey = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    vh_save();
}
/* The two relays are chosen from the switchable devices Homey knows. A drop-down is no good on a Toon, so each relay is a
 * field with a "Kiezen" button; that opens a list on its own screen (vh_pick), the same way the Home Assistant entities are
 * chosen. Every switchable on/off capability of every Homey device is one entry, sorted by name; a multi-channel device
 * (onoff.1 / onoff.2) gives one entry per channel. */
static void vh_build_list(void) {
    vh_n = 0;
    homey_lock();
    for (int i = 0; i < homey_state.ndev && vh_n < VH_MAX; i++) {
        const hy_dev_t * d = &homey_state.dev[i];
        if (homey_read_only(d) || d->kind == HY_K_COVER) continue;
        int chans = 0;
        for (int c = 0; c < d->ncap; c++)
            if (!strncmp(d->cap[c].id, "onoff", 5) && (!d->cap[c].id[5] || d->cap[c].id[5] == '.') && d->cap[c].setable) chans++;
        for (int c = 0; c < d->ncap && vh_n < VH_MAX; c++) {
            const hy_cap_t * k = &d->cap[c];
            if (strncmp(k->id, "onoff", 5) || (k->id[5] && k->id[5] != '.') || !k->setable) continue;
            vh_opt_t * v = &vh_opt[vh_n++];
            char nm[HY_NAME_LEN];
            snprintf(nm, sizeof nm, "%s", d->name);
            hy_fold_text(nm);
            for (char * ch = nm; *ch; ch++) if (*ch == '\n') *ch = ' ';
            snprintf(v->id, sizeof v->id, "%s", d->id);
            snprintf(v->cap, sizeof v->cap, "%s", k->id);
            if (chans > 1) snprintf(v->label, sizeof v->label, "%s (%s)", nm, k->id);
            else snprintf(v->label, sizeof v->label, "%s", nm);
        }
    }
    homey_unlock();
    if (vh_n > 1) qsort(vh_opt, (size_t)vh_n, sizeof vh_opt[0], vh_cmp);
}
/* 0 = (geen); else the 1-based entry of vh_opt that relay `which` points at. */
static int vh_selected(int which) {
    const char * id = which ? settings.vent_hy_r2 : settings.vent_hy_r1;
    const char * cap = (which ? settings.vent_hy_c2 : settings.vent_hy_c1)[0] ? (which ? settings.vent_hy_c2 : settings.vent_hy_c1) : "onoff";
    for (int i = 0; i < vh_n; i++) if (!strcmp(vh_opt[i].id, id) && !strcmp(vh_opt[i].cap, cap)) return i + 1;
    return 0;
}
static const char * vh_label(int sel) { return sel > 0 && sel <= vh_n ? vh_opt[sel - 1].label : tr("(geen)", "(none)"); }

static lv_obj_t * vh_field[2];            /* the two read-only fields in the window */
static int vh_pick_which = 0, vh_pick_sel = 0;
static lv_obj_t * vh_pick_rows[VH_MAX + 1];
static lv_obj_t * vh_pick_list = NULL;

static void vh_pick_paint(void) {
    for (int i = 0; i <= vh_n; i++) {
        if (!vh_pick_rows[i]) continue;
        lv_obj_set_style_bg_color(vh_pick_rows[i], lv_color_hex(i == vh_pick_sel ? THEME_ACCENT_BLUE : THEME_ROW_BG), 0);
    }
}
static void on_vh_pick_row(lv_event_t * e) {
    vh_pick_sel = (int)(intptr_t)lv_event_get_user_data(e);
    vh_pick_paint();
}
static void on_vh_pick_ok(lv_event_t * e) {
    (void)e;
    int which = vh_pick_which, sel = vh_pick_sel;
    char * dst = which ? settings.vent_hy_r2 : settings.vent_hy_r1;
    size_t n = which ? sizeof settings.vent_hy_r2 : sizeof settings.vent_hy_r1;
    char * cdst = which ? settings.vent_hy_c2 : settings.vent_hy_c1;
    size_t cn = which ? sizeof settings.vent_hy_c2 : sizeof settings.vent_hy_c1;
    int ok = sel > 0 && sel <= vh_n;
    snprintf(dst, n, "%s", ok ? vh_opt[sel - 1].id : "");
    snprintf(cdst, cn, "%s", ok && strcmp(vh_opt[sel - 1].cap, "onoff") ? vh_opt[sel - 1].cap : "");
    vh_save();
    if (vh_field[which]) lv_textarea_set_text(vh_field[which], vh_label(sel));
    modal_close(NULL);                                 /* the list; the window stays */
}
static void on_vh_pick_cancel(lv_event_t * e) { (void)e; modal_close(NULL); }
static void on_vh_pick_delete(lv_event_t * e) { (void)e; vh_pick_list = NULL; memset(vh_pick_rows, 0, sizeof vh_pick_rows); }

static void vh_pick_open(int which) {
    vh_pick_which = which;
    vh_pick_sel = vh_selected(vh_pick_which);
    g_modal_wide = 1;
    lv_obj_t * p = modal_open(vh_pick_which ? tr("Kies relais 2", "Choose relay 2") : tr("Kies relais 1", "Choose relay 1"), 480);
    lv_obj_add_event_cb(p, on_vh_pick_delete, LV_EVENT_DELETE, NULL);
    ui_form_t f = ui_form_begin(p, 4, 70, modal_form_w());
    int x, w;
    const int ROWH = 44, VIS = 6;
    lv_obj_t * par = ui_form_custom(&f, 1, VIS * (ROWH + 4), &x, &w);
    vh_pick_list = lv_obj_create(par);
    lv_obj_remove_style_all(vh_pick_list);
    lv_obj_set_size(vh_pick_list, SX(w), SY(VIS * (ROWH + 4) - 4));
    lv_obj_align(vh_pick_list, LV_ALIGN_TOP_LEFT, SX(x), SY(f.y));
    lv_obj_set_flex_flow(vh_pick_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(vh_pick_list, SY(4), 0);
    lv_obj_set_scroll_dir(vh_pick_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(vh_pick_list, LV_SCROLLBAR_MODE_AUTO);
    memset(vh_pick_rows, 0, sizeof vh_pick_rows);
    for (int i = 0; i <= vh_n; i++) {
        lv_obj_t * b = lv_btn_create(vh_pick_list);
        vh_pick_rows[i] = b;
        lv_obj_set_size(b, lv_pct(100), SY(ROWH));
        lv_obj_set_style_radius(b, 8, 0);
        lv_obj_add_event_cb(b, on_vh_pick_row, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t * l = lv_label_create(b);
        lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_style_text_font(l, SF(16), 0);
        lv_label_set_text(l, vh_label(i));
        lv_obj_align(l, LV_ALIGN_LEFT_MID, SX(4), 0);
    }
    vh_pick_paint();
    ui_form_btn_t bt[2] = { { tr("Annuleren", "Cancel"), 170, on_vh_pick_cancel, NULL, 0 },
                            { tr("Kiezen", "Choose"), 170, on_vh_pick_ok, NULL, 0 } };
    ui_form_buttons(&f, bt, 2, NULL);
    ui_form_end(&f);
}
static void open_vh_pick(lv_event_t * e) { vh_pick_open((int)(intptr_t)lv_event_get_user_data(e)); }
#ifdef SIM
void open_vh_pick_sim(void) { vh_pick_open(0); }
#endif
static void on_vh_stand(lv_event_t * e) {
    int which = (int)(intptr_t)lv_event_get_user_data(e);
    int mask = ui_form_modes_get(lv_event_get_target(e)) + 1;   /* 1 = relay 1, 2 = relay 2, 3 = both */
    if (which) settings.vent_hy_high = mask; else settings.vent_hy_low = mask;
    vh_save();
}
static void on_vh_homey(lv_event_t * e) { extern void open_homey(lv_event_t *); open_homey(e); }

void open_vent_homey_modal(lv_event_t * e) {
    (void)e;
    g_modal_wide = 1;                                   /* the form uses the whole width (STYLEGUIDE section 9) */
    lv_obj_t * p = modal_open(tr("Ventilatie via Homey", "Ventilation via Homey"), 480);
    modal_add_enable(tr("Inschakelen", "Enable"), settings.vent_homey, on_vh_enable, NULL);
    modal_set_subtitle(tr("Ventilatie schakelen met twee Homey-relais", "Switch ventilation with two Homey relays"));
    vh_build_list();
    ui_form_t f = ui_form_begin(p, 4, 70, modal_form_w());
    if (!settings.enable_homey || vh_n == 0) {          /* nothing to choose from yet */
        ui_form_t g = ui_form_group_begin(&f, 1, tr("HOMEY IS NOG NIET GEKOPPELD", "HOMEY IS NOT LINKED YET"));
        ui_form_note(&g, tr("Hier verschijnen de schakelaars die Homey kent. Koppel eerst Homey.",
                            "The switches Homey knows appear here. Link Homey first."));
        ui_form_btn_t bt[1] = { { tr("Homey koppelen", "Link Homey"), 240, on_vh_homey, NULL, 0 } };
        ui_form_buttons(&g, bt, 1, NULL);
        ui_form_group_end(&g);
        ui_form_end(&f);
        return;
    }
    ui_form_t g1 = ui_form_group_begin(&f, 1, tr("RELAIS", "RELAYS"));
    ui_form_cols(&g1, 2);
    for (int k = 0; k < 2; k++) {
        vh_field[k] = ui_form_field_btn(&g1, 1, k ? tr("Relais 2", "Relay 2") : tr("Relais 1", "Relay 1"), tr("Kiezen", "Choose"),
                                        open_vh_pick, (void *)(intptr_t)k, NULL);
        lv_textarea_set_one_line(vh_field[k], true);
        lv_obj_clear_flag(vh_field[k], LV_OBJ_FLAG_CLICKABLE);       /* shown, chosen with the button */
        lv_textarea_set_text(vh_field[k], vh_label(vh_selected(k)));
    }
    ui_form_group_end(&g1);
    static const char * const stand[3] = { "Relais 1", "Relais 2", "Beide" };
    static const char * const stand_en[3] = { "Relay 1", "Relay 2", "Both" };
    const char * const * sn = settings.language == LANG_EN ? stand_en : stand;
    ui_form_t g2 = ui_form_group_begin(&f, 1, tr("STANDEN", "POSITIONS"));
    ui_form_cols(&g2, 2);
    ui_form_choice(&g2, 1, tr("Stand Laag", "Position Low"), sn, 3, ((settings.vent_hy_low & 3) ? (settings.vent_hy_low & 3) : 1) - 1,
                   on_vh_stand, (void *)(intptr_t)0);
    ui_form_choice(&g2, 1, tr("Stand Hoog", "Position High"), sn, 3, ((settings.vent_hy_high & 3) ? (settings.vent_hy_high & 3) : 2) - 1,
                   on_vh_stand, (void *)(intptr_t)1);
    ui_form_group_end(&g2);
    ui_form_cols(&f, 1);
    ui_form_note(&f, tr("Uit = beide relais uit. De tegel toont Laag, Hoog, Uit of Timer. FreeToon zet altijd eerst het ene relais uit en dan het andere aan.",
                        "Off = both relays off. The tile shows Low, High, Off or Timer. FreeToon always switches one relay off before the other on."));
    ui_form_end(&f);
}

void open_ha_entities_modal(lv_event_t * e);

void open_energy_stats(lv_event_t * e) {
    (void)e;
    modal_close(NULL);
    ui_push(screen_stats_create());
}

/* ============== Energy sources ==============
 * The main source on top (energy_source), and which source gives the power, the electricity
 * counters and the gas: the main one, or their own. Per value only sources that are set up are listed (and the chosen one,
 * so a setup that was removed later stays visible). Applies live. */
static struct {
    lv_obj_t * dd, * src, * now;
    int opt[6], n;                       /* the setting's value of each option */
} g_srcv[3];
static lv_obj_t * g_src_solar, * g_src_water, * g_src_note;

static int * src_setting(int val) {
    return val == ENERGY_VAL_POWER ? &settings.src_power :
           val == ENERGY_VAL_ELEC  ? &settings.src_elec : &settings.src_gas;
}
static const char * src_name(int src) {
    switch (src) {
        case ENERGY_SRC_HOMEWIZARD: return "HomeWizard P1";
        case ENERGY_SRC_ESPHOME:    return "ESPHome P1";
        case ENERGY_SRC_HA:         return "Home Assistant";
        default:                    return tr("Meteradapter", "Meter adapter");
    }
}
/* Is there no working meter adapter? From the driver's own list, not from
 * meter_state.connected: that one is also set by the HomeWizard's readings
 * (appliance recognition). Before the first answer: not known, so 0. */
static int adapter_missing(void) {
    ma_info_t in;
    ma_get_info(&in);
    for (int i = 0; i < in.n; i++) if (in.dev[i].dev_status == 2) return 0;
    return in.seq > 0;
}
/* Is this source set up for this value? */
static int src_usable(int val, int src) {
    switch (src) {
        case ENERGY_SRC_HOMEWIZARD: return settings.enable_p1_elec && settings.p1_elec_host[0];
        case ENERGY_SRC_ESPHOME:    return settings.p1esp_host[0] != 0;
        case ENERGY_SRC_HA:
            if (!settings.enable_ha) return 0;
            return val == ENERGY_VAL_POWER ? settings.ha_power_entity[0] != 0 :
                   val == ENERGY_VAL_GAS   ? settings.ha_gas_entity[0] != 0 :
                   settings.ha_elec_t1_entity[0] && settings.ha_elec_t2_entity[0];
        default: return 1;
    }
}

static void src_set(lv_obj_t * l, const char * t) {
    if (l && strcmp(lv_label_get_text(l), t)) lv_label_set_text(l, t);
}
/* The source a value really comes from. Automatic with Home Assistant: a value without a sensor
 * stays with the adapter. */
static int src_in_use(int v) {
    int src = ENERGY_SOURCE_OF(v);
    if (!ENERGY_FIXED(v) && src == ENERGY_SRC_HA && !src_usable(v, src)) src = ENERGY_SRC_ADAPTER;
    return src;
}
static void energy_src_label(void) {
    int more = 0;
    for (int v = 0; v < 3 && !settings.client_mode; v++) more |= src_in_use(v) != settings.energy_source;
    src_set(lbl_energy_src, more ? tr("Meerdere bronnen", "Several sources") : src_name(settings.energy_source));
}
/* The line below: everything from one source, or which values differ. */
static void src_note(void) {
    const char * const name[3] = { tr("stroom nu", "power now"), tr("stroommeter", "electricity meter"), "gas" };
    char d[160] = "", b[320];
    size_t o = 0;
    for (int v = 0; v < 3; v++) {
        int src = src_in_use(v);
        if (src != settings.energy_source)
            o += (size_t)snprintf(d + o, sizeof d - o, "%s%s (%s)", o ? ", " : "", name[v], src_name(src));
    }
    if (settings.client_mode)
        snprintf(b, sizeof b, "%s", tr("Deze Toon is een client: hij toont de waarden van zijn master.",
                                       "This Toon is a client: it shows its master's values."));
    else
        snprintf(b, sizeof b, "%s %s. %s", o ? tr("Anders dan de Energiebron:", "Other than the main source:")
                                               : tr("Alles komt van", "Everything comes from"),
                 o ? d : src_name(settings.energy_source),
                 tr("Na een wissel begint 'vandaag' opnieuw.", "After a change 'today' starts again."));
    src_set(g_src_note, b);
}
static void src_tick(void) {
    char t[3][32], b[32];
    for (int v = 0; v < 3; v++) snprintf(t[v], sizeof t[v], "--");
    if (energy_connected()) snprintf(t[ENERGY_VAL_POWER], sizeof t[0], "%.0f W", (double)energy_power_w());
    energy_readings_t r;
    if (energy_readings(&r) && (!isnan(r.elec_normal_wh) || !isnan(r.elec_low_wh)))
        snprintf(t[ENERGY_VAL_ELEC], sizeof t[0], "%.1f kWh",
                 ((isnan(r.elec_normal_wh) ? 0 : r.elec_normal_wh) + (isnan(r.elec_low_wh) ? 0 : r.elec_low_wh)) / 1000.0);
    float g = energy_gas_m3();
    if (g > 0) snprintf(t[ENERGY_VAL_GAS], sizeof t[0], "%.1f m³", (double)g);
    for (int v = 0; v < 3; v++) {
        src_set(g_srcv[v].src, src_name(src_in_use(v)));
        src_set(g_srcv[v].now, t[v]);
    }
    if (energy_have_solar()) snprintf(b, sizeof b, "%.0f W", (double)energy_solar_w());
    else snprintf(b, sizeof b, "--");
    src_set(g_src_solar, b);
    src_set(g_src_water, water_available() ? water_source_name() : "--");
    src_note();
    energy_src_label();
}

static void on_src_pick(lv_event_t * e) {
    int v = (int)(intptr_t)lv_event_get_user_data(e);
    int i = lv_dropdown_get_selected(lv_event_get_target(e));
    if (i < 0 || i >= g_srcv[v].n || *src_setting(v) == g_srcv[v].opt[i]) return;
    *src_setting(v) = g_srcv[v].opt[i];
    settings_save();
    int src = ENERGY_SOURCE_OF(v);
    if (src == ENERGY_SRC_HOMEWIZARD) homewizard_ensure_started();
    if (src == ENERGY_SRC_HA && settings.enable_ha) ha_start();     /* reconnect: reads the sensor at once */
    src_tick();
}

/* An info row in a narrow block: a short label, the room is for the value. */
static lv_obj_t * src_info(ui_form_t * g, const char * label) {
    lv_obj_t * v = ui_form_info(g, 1, label, "--");
    lv_obj_t * l = lv_obj_get_user_data(lv_obj_get_parent(v));
    if (l) lv_obj_set_width(l, SX(80));
    return v;
}

static void on_src_modal_delete(lv_event_t * e) {
    (void)e;
    memset(g_srcv, 0, sizeof g_srcv);
    g_src_solar = g_src_water = g_src_note = dd_energy_src = NULL;
}

void open_sources_modal(lv_event_t * e) {
    (void)e;
    g_modal_wide = 1;
    lv_obj_t * p = modal_open(tr("Energiebronnen", "Energy sources"), 600);
    ui_form_t f = ui_form_begin(p, 4, 70, modal_form_w());
    char all[128];                                     /* in the order of energy_source */
    snprintf(all, sizeof all, "%s\nHomeWizard P1\nZuidwijk / ESPHome P1\nHome Assistant",
             adapter_missing() ? "Toon meteradapter (offline)" : "Toon meteradapter");
    dd_energy_src = ui_form_dropdown(&f, 1, tr("Energiebron (stroom en gas)", "Main source (electricity and gas)"),
                                     all, settings.energy_source);
    lv_obj_add_event_cb(dd_energy_src, on_int_energy_src, LV_EVENT_VALUE_CHANGED, NULL);
    /* Power, counters and gas can each have another source. Not on a client: it shows its master's. */
    if (!settings.client_mode) {
        ui_form_cols(&f, 3);
        const char * const head[3] = { tr("STROOM NU", "POWER NOW"), tr("STROOMMETER", "ELECTRICITY METER"), "GAS" };
        for (int v = 0; v < 3; v++) {
            char opts[160]; size_t o = 0;
            int cur = *src_setting(v), sel = 0;
            g_srcv[v].n = 0;
            for (int k = 0; k <= 4; k++) {                 /* 0 = automatic, else 1 + the source */
                if (k && k != cur && !src_usable(v, k - 1)) continue;
                o += (size_t)snprintf(opts + o, sizeof opts - o, "%s%s", o ? "\n" : "",
                                      !k ? tr("Als Energiebron", "As main source") :
                                      k - 1 == ENERGY_SRC_ADAPTER && adapter_missing() ?
                                          "Adapter (offline)" : src_name(k - 1));
                if (k == cur) sel = g_srcv[v].n;
                g_srcv[v].opt[g_srcv[v].n++] = k;
            }
            ui_form_t g = ui_form_group_begin(&f, 1, head[v]);
            g_srcv[v].dd = ui_form_dropdown(&g, 1, tr("Keuze", "Choice"), opts, sel);
            lv_obj_add_event_cb(g_srcv[v].dd, on_src_pick, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)v);
            g_srcv[v].src = src_info(&g, tr("Bron", "Source"));
            g_srcv[v].now = src_info(&g, tr("Nu", "Now"));
            ui_form_group_end(&g);
        }
        ui_form_cols(&f, 2);
        g_src_solar = ui_form_info(&f, 1, tr("Zon (alle bronnen samen)", "Solar (all sources added)"), "--");
        g_src_water = ui_form_info(&f, 1, tr("Water (kiest zelf)", "Water (picks itself)"), "--");
    }
    ui_form_cols(&f, 1);
    g_src_note = ui_form_note(&f, " ");
    ui_form_end(&f);
    lv_obj_add_event_cb(p, on_src_modal_delete, LV_EVENT_DELETE, NULL);
    src_tick();
    modal_tick_fn = src_tick;
    modal_timer = lv_timer_create(modal_timer_cb, 1000, NULL);
}

/* ============== HA entity configuration modal ============== */
static lv_obj_t * ta_ha_host            = NULL;   /* the address as stored (ip, ip:port, https://...) is shown as protocol + IP + port */
static lv_obj_t * ta_ha_port            = NULL;
static lv_obj_t * ha_proto_modes        = NULL;
static lv_obj_t * ha_save_btn           = NULL;
static ui_tabs_t  g_ha_tabs;
static lv_obj_t * ta_ha_token           = NULL;
static lv_obj_t * ta_curtain_entity     = NULL;
static lv_obj_t * ta_curtain_bat_a      = NULL;
static lv_obj_t * ta_curtain_bat_b      = NULL;
static lv_obj_t * ta_blinds_entity      = NULL;
static lv_obj_t * ta_blinds_bat_a       = NULL;
static lv_obj_t * ta_blinds_bat_b       = NULL;
static lv_obj_t * ta_doorbell_entity    = NULL;
static lv_obj_t * ta_doorbell_camera    = NULL;
static lv_obj_t * ta_doorbell_seconds   = NULL;
static lv_obj_t * ta_doorbell_stream    = NULL;
static lv_obj_t * ta_doorbell_start     = NULL;   /* Camera tile: HA entity to start the stream */
static lv_obj_t * ta_life360_a_entity   = NULL;
static lv_obj_t * ta_life360_a_name     = NULL;
static lv_obj_t * ta_life360_b_entity   = NULL;
static lv_obj_t * ta_life360_b_name     = NULL;
static lv_obj_t * ta_life360_c_entity   = NULL;
static lv_obj_t * ta_life360_c_name     = NULL;
static lv_obj_t * ta_calendar_ha_entity = NULL;
static lv_obj_t * ta_ha_power_entity    = NULL;
static lv_obj_t * ta_ha_gas_entity      = NULL;
static lv_obj_t * ta_ha_elec_t1_entity  = NULL;
static lv_obj_t * ta_ha_elec_t2_entity  = NULL;
static lv_obj_t * ta_ha_solar_entity    = NULL;
static lv_obj_t * ta_ha_solar_total     = NULL;

/* Browse-button context — heap-allocated, freed when the button is deleted. */
struct ha_browse_ctx {
    lv_obj_t * ta;
    char       domain[32];
};

static void on_browse_delete(lv_event_t * e) {
    void * ctx = lv_event_get_user_data(e);
    if (ctx) free(ctx);
}

static void on_ha_browse(lv_event_t * e) {
    struct ha_browse_ctx * ctx = lv_event_get_user_data(e);
    if (!ctx) return;
    kb_hide();
    screen_ha_picker_open(ctx->domain, ctx->ta);
    /* Note: do NOT free(ctx) here — the browse button can be clicked
     * multiple times while the modal is open. ctx is freed when the button
     * is deleted via on_browse_delete. */
}

/* An entity field with the pick button at its right: tapping it opens the HA entity picker filtered
 * to `domain` ("sensor", "device_tracker,person", ...). */
static struct ha_browse_ctx * ha_ctx_new(const char * domain) {
    struct ha_browse_ctx * ctx = malloc(sizeof(*ctx));
    if (ctx) { ctx->ta = NULL; snprintf(ctx->domain, sizeof(ctx->domain), "%s", domain); }
    return ctx;
}
static lv_obj_t * ha_entity_field(ui_form_t * f, int span, const char * label, const char * domain,
                                  const char * value, const char * placeholder) {
    struct ha_browse_ctx * ctx = ha_ctx_new(domain);
    lv_obj_t * btn = NULL;
    lv_obj_t * ta = ui_form_field_btn(f, span, label, LV_SYMBOL_LIST, on_ha_browse, ctx, &btn);
    if (ctx) { ctx->ta = ta; lv_obj_add_event_cb(btn, on_browse_delete, LV_EVENT_DELETE, ctx); }
    if (placeholder) lv_textarea_set_placeholder_text(ta, placeholder);
    if (value && value[0]) lv_textarea_set_text(ta, value);
    return ta;
}
/* A tracker row: the entity (with the pick button) and a short name field next to it. */
static void ha_tracker_row(ui_form_t * f, const char * label, const char * entity, const char * ent_ph,
                           const char * name, const char * name_ph, lv_obj_t ** ta_e, lv_obj_t ** ta_n) {
    struct ha_browse_ctx * ctx = ha_ctx_new("device_tracker,person");
    lv_obj_t * btn = NULL;
    ui_form_ipport_btn(f, 1, label, tr("Naam", "Name"), LV_SYMBOL_LIST, on_ha_browse, ctx, ta_e, ta_n, &btn);
    if (ctx) { ctx->ta = *ta_e; lv_obj_add_event_cb(btn, on_browse_delete, LV_EVENT_DELETE, ctx); }
    lv_textarea_set_placeholder_text(*ta_e, ent_ph);
    if (entity && entity[0]) lv_textarea_set_text(*ta_e, entity);
    lv_textarea_set_placeholder_text(*ta_n, name_ph);
    if (name && name[0]) lv_textarea_set_text(*ta_n, name);
}

static void on_ha_entities_save(lv_event_t * e) {
    (void)e;
    if (ta_ha_host) {
        /* protocol + IP + port back into the one stored string (hostparse.c) */
        char joined[sizeof settings.ha_host];
        ha_addr_join(ui_form_modes_get(ha_proto_modes) == 1, lv_textarea_get_text(ta_ha_host),
                     ta_ha_port ? lv_textarea_get_text(ta_ha_port) : "", joined, sizeof joined);
        snprintf(settings.ha_host, sizeof settings.ha_host, "%s", joined);
    }
    if (ta_ha_token) {
        const char * tk = lv_textarea_get_text(ta_ha_token);
        if (tk && tk[0]) ha_set_token(tk);   /* write /mnt/data/ha.cfg */
    }
    #define SAVE_TA(ta, field) do { \
        if (ta) { const char * v = lv_textarea_get_text(ta); \
                  snprintf(field, sizeof field, "%s", v ? v : ""); } \
    } while(0)
    SAVE_TA(ta_curtain_entity,     settings.curtain_entity);
    SAVE_TA(ta_curtain_bat_a,      settings.curtain_bat_a);
    SAVE_TA(ta_curtain_bat_b,      settings.curtain_bat_b);
    SAVE_TA(ta_blinds_entity,      settings.blinds_entity);
    SAVE_TA(ta_blinds_bat_a,       settings.blinds_bat_a);
    SAVE_TA(ta_blinds_bat_b,       settings.blinds_bat_b);
    SAVE_TA(ta_doorbell_entity,    settings.doorbell_entity);
    SAVE_TA(ta_doorbell_camera,    settings.doorbell_camera);
    SAVE_TA(ta_doorbell_stream,    settings.doorbell_stream_url);
    SAVE_TA(ta_doorbell_start,     settings.doorbell_start);
    SAVE_TA(ta_life360_a_entity,   settings.life360_a_entity);
    SAVE_TA(ta_life360_a_name,     settings.life360_a_name);
    SAVE_TA(ta_life360_b_entity,   settings.life360_b_entity);
    SAVE_TA(ta_life360_b_name,     settings.life360_b_name);
    SAVE_TA(ta_life360_c_entity,   settings.life360_c_entity);
    SAVE_TA(ta_life360_c_name,     settings.life360_c_name);
    SAVE_TA(ta_calendar_ha_entity, settings.calendar_ha_entity);
    SAVE_TA(ta_ha_power_entity,    settings.ha_power_entity);
    SAVE_TA(ta_ha_gas_entity,      settings.ha_gas_entity);
    SAVE_TA(ta_ha_elec_t1_entity,  settings.ha_elec_t1_entity);
    SAVE_TA(ta_ha_elec_t2_entity,  settings.ha_elec_t2_entity);
    SAVE_TA(ta_ha_solar_entity,    settings.ha_solar_entity);
    SAVE_TA(ta_ha_solar_total,     settings.ha_solar_total_entity);
    if (ta_doorbell_seconds) {
        const char * v = lv_textarea_get_text(ta_doorbell_seconds);
        int iv = v ? atoi(v) : 30;
        if (iv < 3) iv = 3;
        if (iv > 300) iv = 300;
        settings.doorbell_seconds = iv;
    }
    #undef SAVE_TA
    /* After the fields above: ha_start() decides on the doorbell worker from
     * the entity/camera just saved. It reconnects a running client instead
     * of starting a second one. */
    ha_start();
    if (settings.enable_ha && settings.ha_host[0] && !settings.client_mode)
        ha_mqtt_start();                  /* once; as main.c does at boot */
    modal_close(e);                       /* persists settings, closes sub-modal, restores parent */
}

/* Push the dynamic device manager (add/remove/pin lights, covers, switches,
 * scripts, scenes). The HA-entities modal stays open underneath, so the user
 * returns to it when they pop back. */
static void on_manage_devices(lv_event_t * e) {
    (void)e;
    ui_push(screen_ha_devices_create());
}

#define HA_PAGE_H 330   /* design px of a tab page: the tallest tab (Deurbel, Trackers: three fields in a block) */
void open_ha_entities_modal(lv_event_t * e) {
    (void)e;
    g_modal_wide = 1;                    /* the form uses the whole width (STYLEGUIDE section 9) */
    lv_obj_t * p = modal_open("Home Assistant", 980);
    const int W = modal_form_w();
    lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(p, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_AUTO);

    /* Enable switch in the header: makes this a self-contained HA config (like the Domoticz
       tile), so the dedicated Settings tile is all you need. */
    modal_add_enable(tr("Inschakelen", "Enable"), settings.enable_ha, settings_integ_on_ha, NULL);

    /* One page per kind of setting (STYLEGUIDE section 9, tabs); every tab fits without scrolling on a Toon 1. */
    static const char * names[6];
    names[0] = tr("Verbinding", "Server");     /* "Connection" is too wide for a sixth of the Toon 1 screen */ names[1] = tr("Apparaten", "Devices"); names[2] = tr("Energie", "Energy");
    names[3] = tr("Deurbel", "Doorbell");      names[4] = "Trackers";                 names[5] = tr("Agenda", "Calendar");
    ui_tabs_create(&g_ha_tabs, p, 4, 70, W, HA_PAGE_H, names, 6);

    /* --- tab 0: Verbinding --- */
    {
        ui_form_t f = ui_form_begin(g_ha_tabs.page[0], 0, 0, W);
        ui_form_cols(&f, 2);
        ui_form_t g1 = ui_form_group_begin(&f, 1, "HOME ASSISTANT");
        ui_form_ipport(&g1, 1, tr("IP-adres of naam", "IP address or name"), tr("Poort", "Port"), &ta_ha_host, &ta_ha_port);
        ta_make_numeric(ta_ha_port);
        int https = 0;
        {
            char hp[sizeof settings.ha_host], pt[16];
            ha_addr_split(settings.ha_host, &https, hp, sizeof hp, pt, sizeof pt);
            lv_textarea_set_text(ta_ha_host, hp);
            lv_textarea_set_text(ta_ha_port, pt);
            lv_textarea_set_placeholder_text(ta_ha_host, "192.168.1.10");
        }
        static const char * proto[2] = { "http", "https" };
        ha_proto_modes = ui_form_modes(&g1, tr("Protocol", "Protocol"), proto, 2, https, NULL, NULL);
        ui_form_group_end(&g1);
        ui_form_t g2 = ui_form_group_begin(&f, 1, tr("TOEGANG", "ACCESS"));
        /* HA auth is a token (no user/pass); create one in HA at Profile -> Security -> Long-Lived Access Tokens.
         * Long to type on the panel: easier to paste via the web UI on :10081, but settable here too. */
        ta_ha_token = ui_form_field(&g2, 1, "Long-Lived Access Token", 0);
        lv_textarea_set_password_mode(ta_ha_token, true);
        { char tok[256]; ha_get_token(tok, sizeof tok); if (tok[0]) lv_textarea_set_text(ta_ha_token, tok); }
        ui_form_note(&g2, tr("Maken in HA: Profiel > Beveiliging > Tokens.", "Make it in HA: Profile > Security > Tokens."));
        ui_form_group_end(&g2);
        ui_form_end(&f);
    }
    /* --- tab 1: Apparaten --- */
    {
        ui_form_t f = ui_form_begin(g_ha_tabs.page[1], 0, 0, W);
        ui_form_t g = ui_form_group_begin(&f, 1, tr("APPARATEN", "DEVICES"));
        ui_form_note(&g, tr("Lampen, zonwering, schakelaars, scripts en scenes - te zien achter de Apparaten-knop op start.",
                            "Lights, covers, switches, scripts and scenes - shown behind the home Devices button."));
        ui_form_btn_t bt[1] = { { tr("Apparaten beheren...", "Manage devices..."), 280, on_manage_devices, NULL, 0 } };
        ui_form_buttons_left(&g, bt, 1, NULL);
        ui_form_group_end(&g);
        ui_form_end(&f);
    }
    /* --- tab 2: Energie --- */
    {
        ui_form_t f = ui_form_begin(g_ha_tabs.page[2], 0, 0, W);
        ui_form_note(&f, tr("Stroom/gas worden alleen gebruikt als Home Assistant daarvoor de bron is (Integraties). Zon werkt altijd.",
                            "Power/gas are only used when Home Assistant is the source for them (Integrations). Solar always applies."));
        ui_form_cols(&f, 3);
        ui_form_t g1 = ui_form_group_begin(&f, 1, tr("STROOM EN GAS", "POWER AND GAS"));
        ta_ha_power_entity = ha_entity_field(&g1, 1, tr("Stroom nu (W)", "Power now (W)"), "sensor", settings.ha_power_entity, "sensor.power_consumption");
        ta_ha_gas_entity   = ha_entity_field(&g1, 1, tr("Gasmeter (m³)", "Gas meter (m³)"), "sensor", settings.ha_gas_entity, "sensor.gas_consumption");
        ui_form_group_end(&g1);
        ui_form_t g3 = ui_form_group_begin(&f, 1, tr("STROOMMETER", "ELECTRICITY METER"));
        ta_ha_elec_t2_entity = ha_entity_field(&g3, 1, tr("Normaal (kWh)", "Normal (kWh)"), "sensor", settings.ha_elec_t2_entity, "sensor.energy_tariff_2");
        ta_ha_elec_t1_entity = ha_entity_field(&g3, 1, tr("Dal (kWh)", "Low (kWh)"), "sensor", settings.ha_elec_t1_entity, "sensor.energy_tariff_1");
        ui_form_note(&g3, tr("Beide nodig voor historie", "Both needed for history"));
        ui_form_group_end(&g3);
        ui_form_t g2 = ui_form_group_begin(&f, 1, tr("ZON", "SOLAR"));
        ta_ha_solar_entity = ha_entity_field(&g2, 1, tr("Zonnepanelen (W)", "Solar production (W)"), "sensor", settings.ha_solar_entity, "sensor.solar_power");
        ta_ha_solar_total  = ha_entity_field(&g2, 1, tr("Zon totaal (kWh)", "Solar total (kWh)"), "sensor", settings.ha_solar_total_entity, "sensor.solar_energy_total");
        ui_form_group_end(&g2);
        ui_form_end(&f);
    }
    /* --- tab 3: Deurbel --- */
    {
        ui_form_t f = ui_form_begin(g_ha_tabs.page[3], 0, 0, W);
        ui_form_cols(&f, 2);
        ui_form_t g1 = ui_form_group_begin(&f, 1, tr("DEURBEL", "DOORBELL"));
        ta_doorbell_entity = ha_entity_field(&g1, 1, tr("Trigger-entiteit", "Trigger entity"), "binary_sensor", settings.doorbell_entity, "binary_sensor.deurbel");
        ta_doorbell_camera = ha_entity_field(&g1, 1, tr("Camera-entiteit", "Camera entity"), "camera", settings.doorbell_camera, "camera.voordeur");
        ui_form_note(&g1, tr("Wat de deurbel laat afgaan en welke camera je ziet.", "What rings the doorbell and which camera you see."));
        ui_form_group_end(&g1);
        ui_form_t g2 = ui_form_group_begin(&f, 1, tr("CAMERA", "CAMERA"));
        ta_doorbell_stream = ui_form_field(&g2, 1, tr("Camera-URL (MJPEG of JPEG)", "Camera URL (MJPEG or JPEG)"), 0);
        lv_textarea_set_placeholder_text(ta_doorbell_stream, tr("http://.../stream.mjpeg of .../current.cgi", "http://.../stream.mjpeg or .../current.cgi"));
        lv_textarea_set_text(ta_doorbell_stream, settings.doorbell_stream_url);
        /* Camera tile: the HA automation / script / button that starts the stream before the overlay
         * opens (a Eufy camera streams on request) */
        ta_doorbell_start = ha_entity_field(&g2, 1, tr("Start bij openen", "Start on open"), "automation", settings.doorbell_start, "automation.doorbell_start_p2p_stream");
        ta_doorbell_seconds = ui_form_field(&g2, 1, tr("Seconden (3-300)", "Seconds (3-300)"), 220);
        { char sec_str[8]; snprintf(sec_str, sizeof sec_str, "%d", settings.doorbell_seconds); lv_textarea_set_text(ta_doorbell_seconds, sec_str); }
        ta_make_numeric(ta_doorbell_seconds);
        ui_form_group_end(&g2);
        ui_form_end(&f);
    }
    /* --- tab 4: Trackers --- */
    {
        ui_form_t f = ui_form_begin(g_ha_tabs.page[4], 0, 0, W);
        ui_form_t g = ui_form_group_begin(&f, 1, "TRACKERS");
        ha_tracker_row(&g, tr("Tracker A (entiteit)", "Tracker A (entity)"), settings.life360_a_entity, "device_tracker.auto",
                       settings.life360_a_name, tr("Auto", "Car"), &ta_life360_a_entity, &ta_life360_a_name);
        ha_tracker_row(&g, tr("Tracker B (entiteit)", "Tracker B (entity)"), settings.life360_b_entity, "device_tracker.google_pixel_6a",
                       settings.life360_b_name, tr("Telefoon", "Phone"), &ta_life360_b_entity, &ta_life360_b_name);
        ha_tracker_row(&g, tr("Tracker C (entiteit)", "Tracker C (entity)"), settings.life360_c_entity, "device_tracker.life360_member",
                       settings.life360_c_name, tr("Persoon", "Person"), &ta_life360_c_entity, &ta_life360_c_name);
        ui_form_group_end(&g);
        ui_form_end(&f);
    }
    /* --- tab 5: Agenda --- */
    {
        ui_form_t f = ui_form_begin(g_ha_tabs.page[5], 0, 0, W);
        ui_form_cols(&f, 2);
        ui_form_t g = ui_form_group_begin(&f, 1, tr("AGENDA", "CALENDAR"));
        ta_calendar_ha_entity = ha_entity_field(&g, 1, tr("HA-agenda-entiteit", "HA calendar entity"), "calendar", settings.calendar_ha_entity, "calendar.gezin");
        ui_form_group_end(&g);
        ui_form_end(&f);
    }

    /* Save: below the tabs, for every tab at once */
    ui_form_t fb = ui_form_begin(p, 4, 70 + UI_TABS_OVER + HA_PAGE_H + 8, W);
    ui_form_btn_t sb[1] = { { tr("Opslaan & sluiten", "Save & close"), 240, on_ha_entities_save, NULL, 0 } };
    lv_obj_t * out[1];
    ui_form_buttons(&fb, sb, 1, out);
    ha_save_btn = out[0];
    ui_form_end(&fb);
}

/* The Home Assistant window on one of its tabs (Integraties > Zon: "Instellen..." opens Energie). */
void open_ha_entities_tab(int tab) { open_ha_entities_modal(NULL); ui_tabs_select(&g_ha_tabs, tab); }

#ifdef SIM
/* sim test hook of the Energiebronnen window; which: 0 the dropdown, 1 the source, 2 the value of `val`,
 * 3 the main source, 4 the line below, 5 the button's text in Integraties */
lv_obj_t * settings_integrations_sim_src_obj(int val, int which) {
    if (which >= 3) return which == 3 ? dd_energy_src : which == 4 ? g_src_note : lbl_energy_src;
    return which == 0 ? g_srcv[val].dd : which == 1 ? g_srcv[val].src : g_srcv[val].now;
}
/* sim test hooks: the fields of the Home Assistant window; which: 0 IP, 1 port, 2 protocol modes, 3 token,
 * 4 save button, 10 + i the page of tab i */
lv_obj_t * settings_integrations_sim_ha_obj(int which) {
    switch (which) { case 0: return ta_ha_host; case 1: return ta_ha_port; case 2: return ha_proto_modes;
                     case 3: return ta_ha_token; case 4: return ha_save_btn; }
    if (which >= 10 && which < 10 + g_ha_tabs.n) return g_ha_tabs.page[which - 10];
    return NULL;
}
#endif
