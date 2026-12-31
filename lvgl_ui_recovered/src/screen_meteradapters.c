/*
 * Meetadapters — add, configure and remove meter adapters (Settings ->
 * Adapters -> Beheren). Port of the stock qt-gui eMetersSettings flows; the
 * protocol lives in ma_admin.c.
 *
 *   overview  : one card per adapter from hdrv_p1 usageDevicesInfo (name,
 *               driver status, measured meters) + "Meetadapter toevoegen".
 *   add       : Z-Wave inclusion (120 s window, user presses the adapter
 *               button), result checked against the stock meter-type list,
 *               then straight on to "meters".
 *   meters    : pick per resource which input the adapter reads (P1 /
 *               analog / laser), limited to what GetMeasureCapabilities
 *               offers; saved with SetSensorConfiguration for all adapters.
 *   pulses    : for analog elec / gas / solar, the pulse rate (imp/kWh,
 *               Wh/imp, rev/kWh, rev/m3, L/pulse — stock units) with
 *               SetMeterConfiguration; the overview shows what the driver has.
 *   remove    : Z-Wave exclusion (user presses the adapter button); on
 *               failure "Geforceerd verwijderen" (RemoveDevice) after a
 *               confirm.
 *
 * With FreeToon's own Z-Wave driver (no hdrv_p1) the same flows run on the
 * driver's /ma_config (ma_admin.c): the capabilities come from the
 * adapter's model (v2 / v3 / v4), so only what that model can read is
 * offered (water on a v4 only, laser where the adapter has the digital
 * port parameter). While the model is not known the meters stay read-only
 * (F_CFG_OWN).
 */
#include "screens.h"
#include "display.h"
#include "i18n.h"
#include "settings.h"
#include "theme.h"
#include "ui_page.h"
#include "ma_admin.h"
#include "zwave.h"
#include "ui_form.h"   /* ui_text_steps: the blue numbered steps */
#include "meteradapter.h"
#include "energy.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>


static lv_obj_t * scr_root, * lst, * lbl_empty;
static lv_timer_t * tmr;
static int  g_info_seq = -1;

/* ------------------------------------------------------------ overlay */
enum {
    F_NONE, F_ADD_INTRO, F_ADD_BUSY, F_ADD_RESULT,
    F_REM_INTRO, F_REM_BUSY, F_REM_RESULT, F_FORCE_CONFIRM, F_REM_VERIFY,
    F_CFG_LOADING, F_CFG_EDIT, F_CFG_SAVING, F_CFG_RESULT, F_CFG_PSAVING,
    F_CFG_OWN          /* own Z-Wave driver, adapter model not known: read-only (see flow_set) */
};
static int  g_flow = F_NONE;
static int  g_admin_seq;
static int  g_verify_force;      /* F_REM_VERIFY after a force remove (vs exclusion) */
static time_t g_busy_since;
static char g_uuid[48];          /* adapter being removed / configured */
static char g_name[48];
static lv_obj_t * ov, * ov_card, * ov_title, * ov_body, * ov_status, * ov_dot, * ov_btn[3], * ov_btn_lbl[3];

static void flow_set(int f);

/* ------------------------------------------------- meter (sensor) model */
/* Resources we let the user choose; anything else already configured
 * (e.g. water on hdrv_p1, see res_managed) is preserved untouched on save. */
typedef struct { const char * nl, * en; const char * sensor[4]; const char * opt_nl[4], * opt_en[4]; int n; } res_t;
static const res_t RES[] = {
    { "Elektriciteit", "Electricity", { NULL, "p1Elec", "analogElec", "laserElec" },
      { "Geen", "Slimme meter", "Analoog", "Laser" }, { "None", "Smart meter", "Analog", "Laser" }, 4 },
    { "Gas", "Gas", { NULL, "p1Gas", "analogGas" },
      { "Geen", "Slimme meter", "Analoog" }, { "None", "Smart meter", "Analog" }, 3 },
    { "Warmte", "Heat", { NULL, "analogHeat" },
      { "Geen", "Analoog" }, { "None", "Analog" }, 2 },
    { "Zon", "Solar", { NULL, "analogSolar" },
      { "Geen", "Analoog" }, { "None", "Analog" }, 2 },
    /* own driver only (a v4 adapter): on stock hdrv_p1 water stays as it
     * is, preserved on save like any sensor not managed here */
    { "Water", "Water", { NULL, "analogWater" },
      { "Geen", "Analoog" }, { "None", "Analog" }, 2 },
};
#define NRES (int)(sizeof RES / sizeof RES[0])
#define RES_WATER 4

static int res_managed(int r) { return r != RES_WATER || zwave_own_driver(); }

static ma_sensconf_t g_conf;      /* full config of all adapters (edited copy) */
static ma_caps_t     g_caps;
static int  g_conf_seq0, g_caps_seq0, g_set_seq0;
static int  g_sel[NRES];          /* chosen option index per resource */
static int  g_optmap[NRES][4];    /* button index -> option index */
static const char * g_btnmap[NRES][6];
static lv_obj_t * g_bm[NRES];

static int is_known_sensor(const char * s) {
    for (int r = 0; r < NRES; r++)
        for (int o = 1; o < RES[r].n; o++)
            if (res_managed(r) && !strcmp(s, RES[r].sensor[o])) return 1;
    return 0;
}

static int cap_ok(const char * s) {
    /* no capability list: offer everything (hdrv_p1); the own driver's list
     * is the model's, never empty here (F_CFG_OWN otherwise) */
    if (g_caps.n == 0) return !zwave_own_driver();
    for (int i = 0; i < g_caps.n; i++) if (!strcmp(g_caps.cap[i], s)) return 1;
    return 0;
}

static ma_sens_t * conf_dev(const char * uuid) {
    for (int i = 0; i < g_conf.n; i++) if (!strcmp(g_conf.dev[i].uuid, uuid)) return &g_conf.dev[i];
    if (g_conf.n >= MA_MAX_DEV) return NULL;
    ma_sens_t * d = &g_conf.dev[g_conf.n++];
    memset(d, 0, sizeof *d);
    snprintf(d->uuid, sizeof d->uuid, "%s", uuid);
    return d;
}

/* Returns NULL when valid, else a message. */
static const char * editor_apply(void) {
    const char * s[NRES];
    for (int r = 0; r < NRES; r++) s[r] = RES[r].sensor[g_sel[r]];
    /* analog input 1 = elec or solar, analog input 2 = gas, heat or (v4) water */
    if (s[0] && s[3] && !strcmp(s[0], "analogElec"))
        return tr("Analoog elektriciteit en zon gebruiken dezelfde ingang - kies er een.",
                  "Analog electricity and solar share one input - pick one.");
    if (s[1] && s[2] && !strcmp(s[1], "analogGas"))
        return tr("Analoog gas en warmte gebruiken dezelfde ingang - kies er een.",
                  "Analog gas and heat share one input - pick one.");
    if (s[RES_WATER] && ((s[1] && !strcmp(s[1], "analogGas")) || s[2]))
        return tr("Analoog gas, warmte en water gebruiken dezelfde ingang - kies er een.",
                  "Analog gas, heat and water share one input - pick one.");
    /* own driver: the laser and the smart meter's P1 cable use the same port */
    if (zwave_own_driver() && s[0] && !strcmp(s[0], "laserElec") && s[1] && !strcmp(s[1], "p1Gas"))
        return tr("De laser en de slimme meter (gas) gebruiken dezelfde aansluiting - kies er een.",
                  "The laser and the smart meter (gas) use the same port - pick one.");
    int any = 0;
    for (int r = 0; r < NRES; r++) if (s[r]) any = 1;
    if (!any)
        return tr("Kies minstens een meter.", "Pick at least one meter.");
    ma_sens_t * d = conf_dev(g_uuid);
    if (!d) return tr("Te veel meteradapters.", "Too many meter adapters.");
    ma_sens_t keep = *d;                 /* preserve sensors we don't manage */
    d->n = 0;
    for (int i = 0; i < keep.n && d->n < MA_MAX_SENS; i++)
        if (!is_known_sensor(keep.sensor[i]))
            snprintf(d->sensor[d->n++], sizeof d->sensor[0], "%s", keep.sensor[i]);
    for (int r = 0; r < NRES && d->n < MA_MAX_SENS; r++)
        if (s[r]) snprintf(d->sensor[d->n++], sizeof d->sensor[0], "%s", s[r]);
    return NULL;
}

/* --------------------------------------------- pulses (analog meters) */
/* Stock eMetersSettings Constants.js cValueUnits. The driver stores one
 * number ("divider", pulses per kWh / m3); a unit converts what the user
 * types: divisor ? divisor/value : multi ? value*multi : value. meter_type
 * goes along for elec (0 pulse, 1 disk) and gas; solar sends none, like the
 * stock solar wizard. Driver range: 30 .. max. */
typedef struct { int id, meter_type; const char * name; double divisor, multi, def; int max; } punit_t;
static const punit_t U_ELEC[]  = { { 0, 0, "imp/kWh", 0, 0, 1000, 10000 }, { 4, 0, "Wh/imp", 1000, 0, 1000, 10000 },
                                   { 5, 1, "omw/kWh", 0, 0, 300, 1000 } };
static const punit_t U_GAS[]   = { { 10, 0, "omw/m³", 0, 0, 100, 10000 }, { 11, 0, "L/puls", 0, 10, 100, 10000 } };
static const punit_t U_SOLAR[] = { { 0, -1, "imp/kWh", 0, 0, 10000, 10000 }, { 4, -1, "Wh/imp", 1000, 0, 10000, 10000 } };
typedef struct { const char * res, * sensor, * nl, * en; const punit_t * u; int nu; } pres_t;
static const pres_t PRES[] = {
    { "elec",  "analogElec",  "Elektriciteit", "Electricity", U_ELEC,  3 },
    { "gas",   "analogGas",   "Gas",           "Gas",         U_GAS,   2 },
    { "solar", "analogSolar", "Zon",           "Solar",       U_SOLAR, 2 },
};
#define NPRES (int)(sizeof PRES / sizeof PRES[0])

static double punit_to_divider(const punit_t * u, double v) {
    return u->divisor ? u->divisor / v : u->multi ? v * u->multi : v;
}
static double punit_from_divider(const punit_t * u, double d) {
    return u->divisor ? u->divisor / d : u->multi ? d / u->multi : d;
}
/* Unit of a resource by the driver's dividerType; NULL if unknown. */
static const punit_t * punit_by_id(const pres_t * r, int id) {
    for (int i = 0; i < r->nu; i++) if (r->u[i].id == id) return &r->u[i];
    return NULL;
}
static const pres_t * pres_by_type(const char * type) {
    for (int i = 0; i < NPRES; i++) if (!strcmp(PRES[i].res, type)) return &PRES[i];
    return NULL;
}
/* "1000 imp/kWh" for the overview; "" when the driver gave nothing usable. */
static void pulse_text(const ma_usage_t * us, char * out, size_t sz) {
    out[0] = 0;
    const pres_t * r = pres_by_type(us->type);
    if (!r || us->measure != 0 || !(us->divider > 0)) return;
    const punit_t * u = punit_by_id(r, us->divider_type);
    if (!u) u = &r->u[0];
    snprintf(out, sz, "%.6g %s", punit_from_divider(u, us->divider), u->name);
}

static void ov_text(const char * title, const char * body, const char * status, uint32_t scol);
static void ov_buttons(const char * b0, const char * b1, const char * b2);

/* ------------------------------------------------- the window "Ingangen instellen" (mockups r89 - r94) ----
 * One window under the page header (not a popup over it): a row per input (Stroom, Gas, Zon, Water, Warmte) with
 * the name and, under it, what the Toon gets from it now (a dot and "380 W"), the choice buttons, and for an
 * analog meter the pulses as text with a pencil. Opslaan sends the choices and the pulses and the window stays: the
 * values come in on the rows. A row that differs from what is saved says "na opslaan" in orange; Opslaan is off
 * while nothing changed or the choice clashes (STYLEGUIDE 9.2 rule 4). The pencil opens the number pad (cfg_pe). */
int  settings_meters_adapter_offer(const char ** other);
void settings_meters_use_for_all(int meter, lv_obj_t * popup_parent);
void settings_meters_adapter_removed(void);

static ui_page_t g_pg;
static lv_obj_t * cfg, * cfg_card, * cfg_status, * cfg_save, * cfg_back, * cfg_pe, * cfg_load;
static int g_load_failed;
static lv_obj_t * g_cr_dot[NRES], * g_cr_live[NRES], * g_cr_pul[NRES], * g_cr_pen[NRES];
static lv_obj_t * g_cr_cell[NRES];     /* the tap area of the pulses and the pencil: the whole cell */
static int    g_saved_sel[NRES], g_saved_pu[NRES], g_pu[NRES];
static double g_saved_pv[NRES], g_pv[NRES];
static int    g_cfg_saved_once, g_ck_asked;
static int  g_mc_seq0, g_mc_sent;
static const int CFG_ORDER[NRES] = { 0, 1, 3, 4, 2 };      /* Stroom, Gas, Zon, Water, Warmte */
static const int CFG_PRES[NRES]  = { 0, 1, -1, 2, -1 };    /* the pulse meter (PRES) of a resource, -1 = none */

/* The pulse meter of resource r while its chosen option is the analog one, else -1. */
static int pres_of(int r) {
    int k = CFG_PRES[r];
    return (k >= 0 && RES[r].sensor[g_sel[r]] && !strcmp(RES[r].sensor[g_sel[r]], PRES[k].sensor)) ? k : -1;
}
/* What the driver has for resource r (unit and value), else the stock default of unit 0. */
static void pulse_load(int r) {
    int k = CFG_PRES[r];
    if (k < 0) return;
    const pres_t * p = &PRES[k];
    int ui = 0;
    double val = p->u[0].def;
    ma_info_t inf; ma_get_info(&inf);
    for (int i = 0; i < inf.n; i++) {
        if (strcmp(inf.dev[i].uuid, g_uuid)) continue;
        const ma_dev_t * dev = &inf.dev[i];
        for (int u = 0; u < dev->n_usage; u++) {
            const ma_usage_t * us = &dev->usage[u];
            if (strcmp(us->type, p->res) || !(us->divider > 0)) continue;
            for (int j = 0; j < p->nu; j++)
                if (p->u[j].id == us->divider_type &&
                    (p->u[j].meter_type < 0 || us->meter_type < 0 || p->u[j].meter_type == us->meter_type)) ui = j;
            val = punit_from_divider(&p->u[ui], us->divider);
        }
    }
    g_pv[r] = val; g_pu[r] = ui;
}
static void comma(char * s) { if (settings.language != LANG_EN) for (; *s; s++) if (*s == '.') *s = ','; }
static void pulse_str(int r, char * b, size_t n) {
    int k = CFG_PRES[r];
    snprintf(b, n, "%.6g %s", g_pv[r], k >= 0 ? PRES[k].u[g_pu[r]].name : "");
    comma(b);
}
static int pulse_dirty(int r) { return pres_of(r) >= 0 && (g_pv[r] != g_saved_pv[r] || g_pu[r] != g_saved_pu[r]); }
static int row_dirty(int r) { return g_sel[r] != g_saved_sel[r] || pulse_dirty(r); }

/* What the Toon gets now from the input as saved: text and colour; *in = 1 when it comes in. */
static void live_text(int r, char * b, size_t n, uint32_t * col, int * in) {
    const char * wait = tr("wacht op stand", "waiting");
    int set = g_saved_sel[r] != 0;
    *in = 0; *col = THEME_TEXT_DIM;
    snprintf(b, n, "%s", tr("niet ingesteld", "not set"));
    if (!set) return;
    snprintf(b, n, "%s", wait);
    if (r == 0 && meter_state.connected) { snprintf(b, n, "%d W", (int)meteradapter_power_w()); *in = 1; }
    else if (r == 1 && (meter_state.reading_gas_l > 0 || meter_state.gas_m3 > 0)) {
        double m3 = meter_state.reading_gas_l > 0 ? meter_state.reading_gas_l / 1000.0 : meter_state.gas_m3;
        snprintf(b, n, "%.2f m\xc2\xb3", m3); comma(b); *in = 1;
    } else if (r == 3 && meteradapter_have_solar()) { snprintf(b, n, "%s", tr("binnen", "in")); *in = 1; }
    else if (r == 4 && water_source() == WATER_SRC_ADAPTER) { snprintf(b, n, "%s", tr("binnen", "in")); *in = 1; }
    else if (r == 2) snprintf(b, n, "%s", tr("ingesteld", "set"));
    if (*in) *col = UI_OK;
}

static void cfg_refresh(void) {
    if (!cfg) return;
    int dirty = 0;
    for (int r = 0; r < NRES; r++) {
        if (!g_bm[r]) continue;
        int d = row_dirty(r), a = pres_of(r) >= 0;
        dirty |= d;
        char b[64]; uint32_t col; int in;
        live_text(r, b, sizeof b, &col, &in);
        if (d) { snprintf(b, sizeof b, "%s", tr("na opslaan", "after saving")); col = UI_AMBER; }
        lv_label_set_text(g_cr_live[r], b);
        lv_obj_set_style_text_color(g_cr_live[r], lv_color_hex(col), 0);
        lv_obj_set_style_bg_color(g_cr_dot[r], lv_color_hex(col), 0);
        if (a) {
            char p[48]; pulse_str(r, p, sizeof p);
            lv_label_set_text(g_cr_pul[r], p);
            lv_obj_clear_flag(g_cr_pul[r], LV_OBJ_FLAG_HIDDEN); lv_obj_clear_flag(g_cr_pen[r], LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(g_cr_cell[r], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(g_cr_pul[r], LV_OBJ_FLAG_HIDDEN); lv_obj_add_flag(g_cr_pen[r], LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(g_cr_cell[r], LV_OBJ_FLAG_HIDDEN);
        }
        uint32_t pc = d ? UI_AMBER : THEME_TEXT_HI;
        lv_obj_set_style_text_color(g_cr_pul[r], lv_color_hex(pc), 0);
        lv_obj_set_style_bg_color(g_cr_pen[r], lv_color_hex(d ? UI_AMBER_BG : UI_FORM_BTN_SEC), 0);
    }
    const char * err = dirty ? editor_apply() : NULL;
    if (err) {
        lv_label_set_text(cfg_status, err);
        lv_obj_set_style_text_color(cfg_status, lv_color_hex(UI_BAD), 0);
    } else if (g_cfg_saved_once && !dirty) {
        lv_label_set_text(cfg_status, tr("Opgeslagen. Een meterstand kan een paar minuten duren.",
                                         "Saved. A meter reading can take a few minutes."));
        lv_obj_set_style_text_color(cfg_status, lv_color_hex(UI_OK), 0);
    } else {
        lv_label_set_text(cfg_status, dirty ? tr("Tik op Opslaan om de wijzigingen door te geven.", "Tap Save to send the changes.")
                                            : tr("De Toon kijkt elke paar seconden. Een meterstand kan een paar minuten duren.",
                                                 "The Toon looks every few seconds. A meter reading can take a few minutes."));
        lv_obj_set_style_text_color(cfg_status, lv_color_hex(THEME_TEXT_DIM), 0);
    }
    ui_form_enable(cfg_save, dirty && !err);
}

static void on_bm(lv_event_t * e) {
    int r = (int)(intptr_t)lv_event_get_user_data(e);
    uint16_t b = lv_btnmatrix_get_selected_btn(lv_event_get_target(e));
    if (b == LV_BTNMATRIX_BTN_NONE) return;
    int was = pres_of(r);
    g_sel[r] = g_optmap[r][b];
    if (pres_of(r) >= 0 && was < 0) pulse_load(r);        /* newly analog: what the driver has, else the default */
    cfg_refresh();
}

/* ---- the number pad for the pulses ---- */
static int g_pe_r, g_pe_unit;
static lv_obj_t * pe_ta, * pe_unit, * pe_err, * pe_kp, * pe_ok;
static const char * g_pe_umap[5];
static const char * PE_KEYS[] = { "1", "2", "3", "\n", "4", "5", "6", "\n", "7", "8", "9", "\n", "0", ".", LV_SYMBOL_BACKSPACE, "" };
static void on_pe_key(lv_event_t * e) {
    lv_obj_t * t = lv_event_get_target(e);
    uint16_t b = lv_btnmatrix_get_selected_btn(t);
    if (b == LV_BTNMATRIX_BTN_NONE) return;
    const char * s = lv_btnmatrix_get_btn_text(t, b);
    if (!strcmp(s, LV_SYMBOL_BACKSPACE)) lv_textarea_del_char(pe_ta); else lv_textarea_add_text(pe_ta, s);
    lv_label_set_text(pe_err, "");
}
static double pe_value(void) {
    char t[16]; snprintf(t, sizeof t, "%s", lv_textarea_get_text(pe_ta));
    for (char * c = t; *c; c++) if (*c == ',') *c = '.';
    return atof(t);
}
static void on_pe_unit(lv_event_t * e) {
    uint16_t b = lv_btnmatrix_get_selected_btn(lv_event_get_target(e));
    if (b == LV_BTNMATRIX_BTN_NONE || (int)b == g_pe_unit) return;
    const pres_t * p = &PRES[CFG_PRES[g_pe_r]];
    const punit_t * from = &p->u[g_pe_unit], * to = &p->u[b];
    double v = pe_value();
    g_pe_unit = b;
    if (v > 0 && from->meter_type == to->meter_type) {        /* keep the meter value: 1000 imp/kWh <-> 1 Wh/imp */
        char vb[24]; snprintf(vb, sizeof vb, "%.6g", punit_from_divider(to, punit_to_divider(from, v)));
        lv_textarea_set_text(pe_ta, vb);
    }
    lv_label_set_text(pe_err, "");
}
/* The driver's range: 30 .. max of the unit. NULL when v is fine, else a message. */
static const char * pulse_range_err(int r, double v, int unit) {
    static char err[160];
    const pres_t * p = &PRES[CFG_PRES[r]];
    const punit_t * u = &p->u[unit];
    double div = v > 0 ? punit_to_divider(u, v) : 0;
    if (div >= 30 && div <= u->max) return NULL;
    snprintf(err, sizeof err, tr("%s: waarde buiten bereik (%.6g - %.6g %s).", "%s: value out of range (%.6g - %.6g %s)."),
             tr(p->nl, p->en), punit_from_divider(u, u->divisor ? u->max : 30), punit_from_divider(u, u->divisor ? 30 : u->max), u->name);
    return err;
}
static void on_pe_done(lv_event_t * e) {
    (void)e;
    double v = pe_value();
    const char * err = pulse_range_err(g_pe_r, v, g_pe_unit);
    if (err) { lv_label_set_text(pe_err, err); return; }
    g_pv[g_pe_r] = v; g_pu[g_pe_r] = g_pe_unit;
    lv_obj_add_flag(cfg_pe, LV_OBJ_FLAG_HIDDEN);
    cfg_refresh();
}
static void on_pen(lv_event_t * e) {
    int r = (int)(intptr_t)lv_event_get_user_data(e);
    int k = CFG_PRES[r];
    if (k < 0 || !cfg_pe) return;
    const pres_t * p = &PRES[k];
    g_pe_r = r; g_pe_unit = g_pu[r];
    lv_obj_clean(cfg_pe);
    lv_obj_t * t = lv_label_create(cfg_pe);
    char tt[96]; snprintf(tt, sizeof tt, tr("%s: pulsen van de meter", "%s: pulses of the meter"), tr(RES[r].nl, RES[r].en));
    lv_label_set_text(t, tt);
    lv_obj_set_style_text_font(t, SF(18), 0);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_pos(t, SX(24), SY(20));
    pe_ta = lv_textarea_create(cfg_pe);
    lv_textarea_set_one_line(pe_ta, true);
    lv_textarea_set_accepted_chars(pe_ta, "0123456789.,");
    lv_textarea_set_max_length(pe_ta, 8);
    char vb[24]; snprintf(vb, sizeof vb, "%.6g", g_pv[r]);
    lv_textarea_set_text(pe_ta, vb);
    lv_obj_clear_flag(pe_ta, LV_OBJ_FLAG_CLICKABLE);              /* the pad below types, not the system keyboard */
    lv_obj_set_size(pe_ta, SX(372), SY(72));
    lv_obj_set_pos(pe_ta, SX(24), SY(56));
    lv_obj_set_style_text_font(pe_ta, SF(30), 0);
    lv_obj_set_style_text_align(pe_ta, LV_TEXT_ALIGN_CENTER, 0);
    for (int j = 0; j < p->nu; j++) g_pe_umap[j] = p->u[j].name;
    g_pe_umap[p->nu] = "";
    pe_unit = lv_btnmatrix_create(cfg_pe);
    lv_btnmatrix_set_map(pe_unit, g_pe_umap);
    lv_btnmatrix_set_btn_ctrl_all(pe_unit, LV_BTNMATRIX_CTRL_CHECKABLE);
    lv_btnmatrix_set_one_checked(pe_unit, true);
    lv_btnmatrix_set_btn_ctrl(pe_unit, g_pu[r], LV_BTNMATRIX_CTRL_CHECKED);
    lv_obj_set_size(pe_unit, SX(p->nu * 118 + (p->nu - 1) * 9 + 8), SY(60));
    lv_obj_set_pos(pe_unit, SX(20), SY(140));
    lv_obj_set_style_text_font(pe_unit, SF(16), 0);
    lv_obj_set_style_pad_all(pe_unit, 4, 0);
    lv_obj_set_style_pad_column(pe_unit, 9, 0);
    lv_obj_set_style_bg_opa(pe_unit, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(pe_unit, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(pe_unit, lv_color_hex(UI_FORM_BTN_SEC), LV_PART_ITEMS);
    lv_obj_set_style_text_color(pe_unit, lv_color_hex(theme_text_on(UI_FORM_BTN_SEC)), LV_PART_ITEMS);
    lv_obj_set_style_bg_color(pe_unit, lv_color_hex(0x2a7ad8), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_text_color(pe_unit, lv_color_hex(0xffffff), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_add_event_cb(pe_unit, on_pe_unit, LV_EVENT_VALUE_CHANGED, NULL);
    pe_err = lv_label_create(cfg_pe);
    lv_label_set_text(pe_err, "");
    lv_obj_set_width(pe_err, SX(380));
    lv_label_set_long_mode(pe_err, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(pe_err, SF(14), 0);
    lv_obj_set_style_text_color(pe_err, lv_color_hex(UI_BAD), 0);
    lv_obj_set_pos(pe_err, SX(24), SY(216));
    lv_obj_t * kp = pe_kp = lv_btnmatrix_create(cfg_pe);
    lv_btnmatrix_set_map(kp, PE_KEYS);
    lv_obj_set_size(kp, SX(420), SY(288));
    lv_obj_set_pos(kp, SX(430), SY(20));
    lv_obj_set_style_text_font(kp, SF(22), 0);
    lv_obj_set_style_pad_all(kp, 0, 0);
    lv_obj_set_style_pad_gap(kp, 8, 0);
    lv_obj_set_style_bg_opa(kp, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(kp, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(kp, lv_color_hex(UI_FORM_BTN_SEC), LV_PART_ITEMS);
    lv_obj_set_style_text_color(kp, lv_color_hex(theme_text_on(UI_FORM_BTN_SEC)), LV_PART_ITEMS);
    lv_obj_add_event_cb(kp, on_pe_key, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_t * ok = pe_ok = ui_form_button(cfg_pe, tr("Klaar", "Done"), 200, UI_FORM_BTN_DO, on_pe_done, NULL);
    lv_obj_align(ok, LV_ALIGN_BOTTOM_RIGHT, -SX(16), -SY(12));
    lv_obj_clear_flag(cfg_pe, LV_OBJ_FLAG_HIDDEN);
}

/* Validate (the choice, then every pulse row), then send the choices; the pulses follow when they are confirmed. */
static void on_cfg_save(lv_event_t * e) {
    (void)e;
    const char * err = editor_apply();
    for (int r = 0; r < NRES && !err; r++)
        if (pres_of(r) >= 0) err = pulse_range_err(r, g_pv[r], g_pu[r]);
    if (err) { lv_label_set_text(cfg_status, err); lv_obj_set_style_text_color(cfg_status, lv_color_hex(UI_BAD), 0); return; }
    int seq, ok; ma_get_set_result(&seq, &ok); g_set_seq0 = seq;
    g_busy_since = time(NULL);
    flow_set(F_CFG_SAVING);
    if (ma_set_sensor_config(&g_conf) != 0) {
        ov_text(tr("Ingangen instellen", "Set up inputs"), NULL, tr("Versturen mislukt", "Sending failed"), UI_BAD);
        g_flow = F_CFG_RESULT; ov_buttons(NULL, NULL, tr("Sluiten", "Close"));
    }
}
static void on_cfg_back(lv_event_t * e) { (void)e; flow_set(F_NONE); }

/* The choices are saved: send the pulses of every analog row that changed. Returns how many were sent. */
static int send_pulses(void) {
    int seq, ok; ma_get_meter_result(&seq, &ok); g_mc_seq0 = seq;
    g_mc_sent = 0;
    for (int r = 0; r < NRES; r++) {
        int k = pres_of(r);
        if (k < 0 || !row_dirty(r)) continue;
        const pres_t * p = &PRES[k];
        const punit_t * u = &p->u[g_pu[r]];
        if (ma_set_meter_config(g_uuid, p->res, u->meter_type, punit_to_divider(u, g_pv[r]), u->id) == 0) g_mc_sent++;
    }
    return g_mc_sent;
}

static void cfg_show(int rebuild);
static void finish_save(void) {
    for (int r = 0; r < NRES; r++) { g_saved_sel[r] = g_sel[r]; g_saved_pv[r] = pres_of(r) >= 0 ? g_pv[r] : 0; g_saved_pu[r] = pres_of(r) >= 0 ? g_pu[r] : 0; }
    g_cfg_saved_once = 1; g_ck_asked = 0;
    ma_subscribe();                                  /* a fresh usageDevicesInfo with the new values */
    cfg_show(0);
}

static void cfg_hide(void) {
    if (cfg) { lv_obj_add_flag(cfg, LV_OBJ_FLAG_HIDDEN); }
    if (cfg_pe) lv_obj_add_flag(cfg_pe, LV_OBJ_FLAG_HIDDEN);
    ui_page_set_title(&g_pg, tr("Meteradapters", "Meter adapters"));
    ui_page_set_subtitle(&g_pg, NULL);
}

static void cfg_heads(void) {
    lv_obj_t * h;
    h = lv_label_create(cfg_card); lv_label_set_text(h, tr("INGANG", "INPUT"));
    lv_obj_set_style_text_font(h, SF(14), 0); lv_obj_set_style_text_color(h, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_pos(h, SX(18), SY(14));
    h = lv_label_create(cfg_card); lv_label_set_text(h, tr("KIES", "CHOOSE"));
    lv_obj_set_style_text_font(h, SF(14), 0); lv_obj_set_style_text_color(h, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_pos(h, SX(190), SY(14));
    h = lv_label_create(cfg_card); lv_label_set_text(h, tr("PULSEN", "PULSES"));
    lv_obj_set_style_text_font(h, SF(14), 0); lv_obj_set_style_text_color(h, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_pos(h, SX(786), SY(14));
}

static void cfg_build(void) {
    lv_obj_clean(cfg_card);
    ma_sens_t * d = conf_dev(g_uuid);
    g_cfg_saved_once = 0; g_ck_asked = 0;
    cfg_heads();
    int y = 44;
    for (int r = 0; r < NRES; r++) { g_bm[r] = NULL; g_cr_dot[r] = g_cr_live[r] = g_cr_pul[r] = g_cr_pen[r] = g_cr_cell[r] = NULL; g_sel[r] = 0; }
    for (int ii = 0; ii < NRES; ii++) {
        int r = CFG_ORDER[ii];
        if (!res_managed(r)) continue;
        if (d) for (int s = 0; s < d->n; s++)
            for (int o = 1; o < RES[r].n; o++)
                if (!strcmp(d->sensor[s], RES[r].sensor[o])) g_sel[r] = o;
        int nb = 0, checked = 0;
        for (int o = 0; o < RES[r].n; o++) {
            if (o > 0 && !cap_ok(RES[r].sensor[o]) && g_sel[r] != o) continue;
            if (o == g_sel[r]) checked = nb;
            g_optmap[r][nb] = o;
            g_btnmap[r][nb++] = tr(RES[r].opt_nl[o], RES[r].opt_en[o]);
        }
        if (nb < 2) continue;                        /* nothing to choose for this meter */
        g_btnmap[r][nb] = "";
        g_saved_sel[r] = g_sel[r];
        g_pv[r] = 0; g_pu[r] = 0;
        if (pres_of(r) >= 0) pulse_load(r);
        g_saved_pv[r] = pres_of(r) >= 0 ? g_pv[r] : 0;
        g_saved_pu[r] = pres_of(r) >= 0 ? g_pu[r] : 0;

        lv_obj_t * l = lv_label_create(cfg_card);
        lv_obj_set_style_text_font(l, SF(20), 0);
        lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
        lv_label_set_text(l, r == 0 ? tr("Stroom", "Power") : tr(RES[r].nl, RES[r].en));
        lv_obj_set_pos(l, SX(18), SY(y + 2));
        g_cr_dot[r] = lv_obj_create(cfg_card);
        lv_obj_remove_style_all(g_cr_dot[r]);
        lv_obj_set_size(g_cr_dot[r], SX(10), SX(10));
        lv_obj_set_style_radius(g_cr_dot[r], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(g_cr_dot[r], LV_OPA_COVER, 0);
        lv_obj_set_pos(g_cr_dot[r], SX(18), SY(y + 35));
        g_cr_live[r] = lv_label_create(cfg_card);
        lv_obj_set_style_text_font(g_cr_live[r], SF(14), 0);
        lv_label_set_text(g_cr_live[r], "");
        lv_label_set_long_mode(g_cr_live[r], LV_LABEL_LONG_DOT);
        lv_obj_set_width(g_cr_live[r], SX(146));
        lv_obj_set_pos(g_cr_live[r], SX(36), SY(y + 29));

        lv_obj_t * bm = lv_btnmatrix_create(cfg_card);
        lv_btnmatrix_set_map(bm, g_btnmap[r]);
        lv_btnmatrix_set_btn_ctrl_all(bm, LV_BTNMATRIX_CTRL_CHECKABLE);
        lv_btnmatrix_set_one_checked(bm, true);
        lv_btnmatrix_set_btn_ctrl(bm, checked, LV_BTNMATRIX_CTRL_CHECKED);
        lv_obj_set_size(bm, SX(nb * 140 + (nb - 1) * 6 + 8), SY(60));
        lv_obj_set_pos(bm, SX(186), SY(y - 4));
        lv_obj_set_style_text_font(bm, SF(14), 0);
        lv_obj_set_style_pad_all(bm, 4, 0);
        lv_obj_set_style_pad_column(bm, 6, 0);
        lv_obj_set_style_bg_opa(bm, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(bm, 0, LV_PART_MAIN);
        lv_obj_set_style_bg_color(bm, lv_color_hex(UI_FORM_BTN_SEC), LV_PART_ITEMS);
        lv_obj_set_style_text_color(bm, lv_color_hex(theme_text_on(UI_FORM_BTN_SEC)), LV_PART_ITEMS);
        lv_obj_set_style_bg_color(bm, lv_color_hex(0x2a7ad8), LV_PART_ITEMS | LV_STATE_CHECKED);
        lv_obj_set_style_text_color(bm, lv_color_hex(0xffffff), LV_PART_ITEMS | LV_STATE_CHECKED);
        lv_obj_add_event_cb(bm, on_bm, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)r);
        g_bm[r] = bm;

        /* A Toon 1 draws the pencil 40 px big at the edge of the screen: easy to miss (#158). A tap on the number or
         * next to the pencil opens the pad too. */
        lv_obj_t * cell = g_cr_cell[r] = lv_obj_create(cfg_card);
        lv_obj_remove_style_all(cell);
        lv_obj_set_size(cell, SX(992 - 780), SY(64));
        lv_obj_set_pos(cell, SX(780), SY(y - 6));
        lv_obj_clear_flag(cell, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(cell, on_pen, LV_EVENT_CLICKED, (void *)(intptr_t)r);

        g_cr_pul[r] = lv_label_create(cfg_card);
        lv_obj_set_style_text_font(g_cr_pul[r], SF(12), 0);
        lv_label_set_text(g_cr_pul[r], "");
        lv_label_set_long_mode(g_cr_pul[r], LV_LABEL_LONG_DOT);   /* never runs under the pencil */
        lv_obj_set_width(g_cr_pul[r], SX(138));
        lv_obj_set_pos(g_cr_pul[r], SX(786), SY(y + 18));
        g_cr_pen[r] = ui_form_button(cfg_card, LV_SYMBOL_EDIT, 52, 0, on_pen, (void *)(intptr_t)r);
        lv_obj_set_style_text_font(lv_obj_get_child(g_cr_pen[r], 0), SF(18), 0);
        lv_obj_set_pos(g_cr_pen[r], SX(932), SY(y));
        y += 64;
    }
    lv_obj_set_height(cfg_card, SY(y + 8));
    lv_obj_set_pos(cfg_status, SX(18), SY(6 + y + 8 + 14));
}

/* The window opens at once; while the adapter has not answered it shows "Gegevens ophalen..." at the bottom left, in
 * orange, next to Terug (no popup first). tick() fills the rows when the answer is there. */
static void cfg_loading(void) {
    g_flow = F_CFG_LOADING; g_load_failed = 0;
    lv_obj_add_flag(ov, LV_OBJ_FLAG_HIDDEN);
    for (int r = 0; r < NRES; r++) { g_bm[r] = NULL; g_cr_dot[r] = g_cr_live[r] = g_cr_pul[r] = g_cr_pen[r] = g_cr_cell[r] = NULL; }
    lv_obj_clean(cfg_card);
    cfg_heads();
    lv_obj_set_height(cfg_card, SY(44 + 2 * 64 + 8));
    lv_obj_add_flag(cfg_status, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(cfg_save, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(cfg_load, tr("Gegevens ophalen...", "Fetching settings..."));
    lv_obj_set_style_text_color(cfg_load, lv_color_hex(UI_AMBER), 0);
    lv_obj_clear_flag(cfg_load, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(cfg, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(cfg_pe, LV_OBJ_FLAG_HIDDEN);
    ui_page_set_title(&g_pg, tr("Ingangen instellen", "Set up inputs"));
    ui_page_set_subtitle(&g_pg, g_name[0] ? g_name : NULL);
}

static void cfg_show(int rebuild) {
    g_flow = F_CFG_EDIT;
    lv_obj_add_flag(ov, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(cfg_load, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(cfg_status, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(cfg_save, LV_OBJ_FLAG_HIDDEN);
    if (rebuild) cfg_build();
    lv_obj_clear_flag(cfg, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(cfg_pe, LV_OBJ_FLAG_HIDDEN);
    ui_page_set_title(&g_pg, tr("Ingangen instellen", "Set up inputs"));
    ui_page_set_subtitle(&g_pg, g_name[0] ? g_name : NULL);
    cfg_refresh();
}

static void on_ck_adapter(lv_event_t * e) { (void)e; settings_meters_use_for_all(0, scr_root); }
/* Every half second while the window is up: the values on the rows, and, once saved and both power and gas come
 * in while Stroom en gas uses another meter for them, the question whether the adapter may take over. */
static void cfg_tick(void) {
    cfg_refresh();
    int in_e = meter_state.connected;
    int in_g = meter_state.reading_gas_l > 0 || meter_state.gas_m3 > 0;
    const char * other = NULL;
    if (g_cfg_saved_once && !g_ck_asked && g_saved_sel[0] && g_saved_sel[1] && in_e && in_g && settings_meters_adapter_offer(&other)) {
        g_ck_asked = 1;
        char t[160], keep[64];
        snprintf(t, sizeof t, tr("Stroom en gas komen nu van %s.\nDe Toon-adapter leest ze nu ook.",
                                 "Power and gas now come from %s.\nThe Toon adapter reads them now too."), other);
        snprintf(keep, sizeof keep, tr("Blijf bij %s", "Stay with %s"), other);
        ui_form_dialog(scr_root, tr("Toon-adapter voor alles gebruiken?", "Use the Toon adapter for everything?"), t,
                       keep, tr("Toon-adapter voor alles", "Toon adapter for all"), 0, on_ck_adapter, NULL);
    }
}

/* ------------------------------------------------------------- overview */
static const char * usage_name(const char * t) {
    if (!strcmp(t, "elec"))  return tr("Elektriciteit", "Electricity");
    if (!strcmp(t, "gas"))   return tr("Gas", "Gas");
    if (!strcmp(t, "solar")) return tr("Zon", "Solar");
    if (!strcmp(t, "heat"))  return tr("Warmte", "Heat");
    if (!strcmp(t, "water")) return tr("Water", "Water");
    return t;
}
static const char * measure_name(int m) {
    if (m < 0) return "";        /* own driver: not known */
    return m == 1 ? tr("slimme meter", "smart meter") : m == 2 ? tr("laser", "laser") : tr("analoog", "analog");
}

static void on_card_btn(lv_event_t * e) {
    const char * u = lv_event_get_user_data(e);
    int is_remove = lv_obj_get_index(lv_event_get_target(e)) & 1;  /* see build_list */
    ma_info_t inf; ma_get_info(&inf);
    snprintf(g_uuid, sizeof g_uuid, "%s", u);
    g_name[0] = 0;
    for (int i = 0; i < inf.n; i++)
        if (!strcmp(inf.dev[i].uuid, u)) snprintf(g_name, sizeof g_name, "%s", inf.dev[i].ident);
    flow_set(is_remove ? F_REM_INTRO : F_CFG_LOADING);
}

static lv_obj_t * mk_btn(lv_obj_t * par, const char * txt, uint32_t col, lv_event_cb_t cb, void * ud, lv_obj_t ** lbl) {
    lv_obj_t * b = lv_btn_create(par);
    lv_obj_set_size(b, SX(200), SY(48));
    lv_obj_set_style_bg_color(b, lv_color_hex(col), 0);
    lv_obj_set_style_radius(b, 10, 0);
    lv_obj_set_ext_click_area(b, 6);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    lv_obj_t * l = lv_label_create(b);
    lv_obj_set_style_text_color(l, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_text_font(l, SF(18), 0);
    lv_label_set_text(l, txt);
    lv_obj_center(l);
    if (lbl) *lbl = l;
    return b;
}

static char g_card_uuid[MA_MAX_DEV][48];

static void build_list(const ma_info_t * inf) {
    lv_obj_clean(lst);
    if (inf->seq == 0) {
        lv_label_set_text(lbl_empty, zwave_own_driver()
                          ? tr("Wachten op de Z-Wave-driver van FreeToon...", "Waiting for FreeToon's Z-Wave driver...")
                          : tr("Wachten op gegevens van de meteradapter-driver (hdrv_p1)...",
                               "Waiting for the meter adapter driver (hdrv_p1)..."));
        lv_obj_clear_flag(lbl_empty, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    if (inf->n == 0) {
        lv_label_set_text(lbl_empty, tr("Geen meteradapter gekoppeld.", "No meter adapter paired."));
        lv_obj_clear_flag(lbl_empty, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_add_flag(lbl_empty, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < inf->n; i++) {
        const ma_dev_t * d = &inf->dev[i];
        snprintf(g_card_uuid[i], sizeof g_card_uuid[i], "%s", d->uuid);
        lv_obj_t * c = lv_obj_create(lst);
        lv_obj_set_size(c, lv_pct(100), SY(140));
        lv_obj_set_style_bg_color(c, lv_color_hex(THEME_CARD_BG), 0);
        lv_obj_set_style_border_width(c, settings.home_light_mode ? 1 : 0, 0);
        lv_obj_set_style_border_color(c, lv_color_hex(THEME_BORDER), 0);
        lv_obj_set_style_radius(c, 14, 0);
        lv_obj_set_style_pad_all(c, 14, 0);
        lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);

        /* children 0/1 are the buttons: on_card_btn uses index parity */
        lv_obj_t * bm = mk_btn(c, tr("Ingangen", "Inputs"), 0x2a4060, on_card_btn, g_card_uuid[i], NULL);
        lv_obj_align(bm, LV_ALIGN_TOP_RIGHT, 0, 0);
        lv_obj_t * br = mk_btn(c, tr("Verwijderen", "Remove"), UI_BAD_BG, on_card_btn, g_card_uuid[i], NULL);
        lv_obj_align(br, LV_ALIGN_BOTTOM_RIGHT, 0, 0);

        lv_obj_t * t = lv_label_create(c);
        lv_obj_set_style_text_font(t, SF(22), 0);
        lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
        lv_label_set_text(t, d->ident[0] ? d->ident : tr("Meteradapter", "Meter adapter"));
        lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);

        lv_obj_t * s = lv_label_create(c);
        lv_obj_set_style_text_font(s, SF(18), 0);
        lv_obj_set_style_text_color(s, lv_color_hex(d->dev_status == 2 ? UI_OK : d->dev_status == 1 ? UI_BAD : UI_AMBER), 0);
        lv_label_set_text(s, d->status_str[0] ? d->status_str :
                          d->dev_status == 2 ? tr("Verbonden", "Connected") :
                          d->dev_status == 1 ? tr("Niet verbonden", "Not connected") : tr("Niet geconfigureerd", "Not configured"));
        lv_obj_align(s, LV_ALIGN_TOP_LEFT, 0, SY(36));

        char m[256] = "";
        size_t o = 0;
        for (int u = 0; u < d->n_usage && o < sizeof m; u++) {
            char pt[32];
            pulse_text(&d->usage[u], pt, sizeof pt);
            const char * mn = measure_name(d->usage[u].measure);
            o += snprintf(m + o, sizeof m - o, "%s%s%s%s%s%s", u ? "   " : "",
                          usage_name(d->usage[u].type), mn[0] ? ": " : "", mn,
                          pt[0] ? ", " : "", pt);
        }
        lv_obj_t * ml = lv_label_create(c);
        lv_obj_set_style_text_font(ml, SF(16), 0);
        lv_obj_set_style_text_color(ml, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_width(ml, DISP_HOR - SX(320));
        lv_label_set_long_mode(ml, LV_LABEL_LONG_WRAP);
        lv_label_set_text(ml, m[0] ? m : tr("Geen ingangen ingesteld. Kies Ingangen.", "No inputs set. Choose Inputs."));
        lv_obj_align(ml, LV_ALIGN_TOP_LEFT, 0, SY(70));
    }
}

/* ------------------------------------------------------------- flows */
static void ov_buttons(const char * b0, const char * b1, const char * b2) {
    const char * t[3] = { b0, b1, b2 };
    for (int i = 0; i < 3; i++) {
        if (t[i]) { lv_label_set_text(ov_btn_lbl[i], t[i]); lv_obj_clear_flag(ov_btn[i], LV_OBJ_FLAG_HIDDEN); }
        else lv_obj_add_flag(ov_btn[i], LV_OBJ_FLAG_HIDDEN);
    }
}
static void ov_text(const char * title, const char * body, const char * status, uint32_t scol) {
    lv_label_set_text(ov_title, title);
    /* STYLEGUIDE 9.5 "Status in a popup": a coloured dot and one line under the title, the text under it. A grey
     * line (THEME_TEXT_DIM) is a hint, not a status: it stays at the bottom, without a dot. */
    int st = status && status[0] && scol != THEME_TEXT_DIM;
    lv_obj_set_pos(ov_body, 0, SY(st ? 88 : 50));
    lv_obj_update_layout(ov_body);                  /* its width is set, not laid out yet */
    ui_text_steps(ov_body, (int)lv_obj_get_width(ov_body) * DESIGN_HOR / DISP_HOR, body, 18, THEME_TEXT_HI);
    lv_label_set_text(ov_status, status ? status : "");
    lv_obj_set_style_text_color(ov_status, lv_color_hex(scol), 0);
    if (st) {
        lv_obj_align(ov_status, LV_ALIGN_TOP_LEFT, SX(24), SY(48));
        lv_obj_set_style_bg_color(ov_dot, lv_color_hex(scol), 0);
        lv_obj_clear_flag(ov_dot, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_align(ov_status, LV_ALIGN_BOTTOM_LEFT, 0, SY(-64));
        lv_obj_add_flag(ov_dot, LV_OBJ_FLAG_HIDDEN);
    }
}

/* The title of the remove popups. With more than one adapter it says which one goes. */
static const char * rem_title(void) {
    static char b[80];
    ma_info_t inf; ma_get_info(&inf);
    if (inf.n < 2 || !g_name[0]) return tr("Toon-meteradapter verwijderen", "Remove Toon meter adapter");
    snprintf(b, sizeof b, tr("%s verwijderen", "Remove %s"), g_name);
    return b;
}

static ma_admin_t g_res;   /* last admin result shown */

/* The popup: near full screen for the meter choice and the pulse step (rows, a keypad), the size of the
 * Z-Wave popups for the steps that are only text and buttons (add, remove, reset, results). */
static void ov_size(int big) {
    if (!ov_card) return;
    const int w = big ? DISP_HOR - SX(80) : SX(720), h = big ? DISP_VER - SY(60) : SY(380);
    const int bw = big ? SX(200) : SX(190);
    lv_obj_set_size(ov_card, w, h);
    lv_obj_center(ov_card);
    lv_obj_set_size(ov_body, w - 36, big ? SY(220) : SY(200));
    lv_obj_set_width(ov_status, w - 36);
    lv_obj_set_style_text_font(ov_title, SF(big ? 24 : 22), 0);
    const int w0 = SX(260);                          /* the right button holds the longest texts ("Ingangen instellen", "Geforceerd verwijderen") */
    for (int i = 0; i < 3; i++) lv_obj_set_width(ov_btn[i], i == 0 ? w0 : bw);
    lv_obj_align(ov_btn[0], LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_align(ov_btn[1], LV_ALIGN_BOTTOM_RIGHT, -(w0 + SX(14)), 0);
    lv_obj_align(ov_btn[2], LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_align(ov_status, LV_ALIGN_BOTTOM_LEFT, 0, big ? SY(-62) : SY(-64));
}

static int g_launched;           /* opened for one flow from Stroom en gas: back there when it ends */
static void (*g_done)(void);  /* the caller, when a launched flow ends */
static void call_done(void) { void (*d)(void) = g_done; g_done = NULL; if (d) d(); }
static void pop_async(void * u) { (void)u; ui_pop(); call_done(); }

static void flow_set(int f) {
    if (f == F_NONE && g_launched && g_flow != F_NONE) {
        g_launched = 0;
        lv_async_call(pop_async, NULL);   /* not from inside the button's own event */
    }
    g_flow = f;
    /* the window "Ingangen instellen" stays under the "Opslaan..." popup; every other flow takes it away */
    if (f != F_CFG_EDIT && f != F_CFG_SAVING && f != F_CFG_PSAVING && f != F_CFG_LOADING) cfg_hide();
    if (f == F_CFG_EDIT) { cfg_show(1); return; }
    if (f == F_CFG_LOADING) {
        g_conf_seq0 = -1; g_caps_seq0 = -1;
        { ma_sensconf_t sc; ma_get_sensor_config(&sc); g_conf_seq0 = sc.seq;
          ma_caps_t cp; ma_get_caps(&cp); g_caps_seq0 = cp.seq; }
        ma_request_caps(g_uuid);           /* first: the own driver takes the adapter from it */
        ma_request_sensor_config();
        g_busy_since = time(NULL);
        cfg_loading();
        return;
    }
    if (f == F_NONE) { lv_obj_add_flag(ov, LV_OBJ_FLAG_HIDDEN); return; }
    lv_obj_clear_flag(ov, LV_OBJ_FLAG_HIDDEN);
    ui_page_raise_header(scr_root);       /* the X over the popup: close_hook stops a running flow (the X always closes) */
    ov_size(0);
    /* the "do it" button is red where it removes (Verwijderen, Geforceerd), else green; the middle one
     * ("Niet bij de hand", "Geforceerd") is then the secondary blue */
    int rem = ((f == F_REM_INTRO || f == F_REM_RESULT) && g_uuid[0]) || f == F_FORCE_CONFIRM;   /* overnemen (no uuid): green */
    lv_obj_set_style_bg_color(ov_btn[0], lv_color_hex(rem ? UI_BAD_BG : UI_OK_BG), 0);
    lv_obj_set_style_bg_color(ov_btn[1], lv_color_hex(0x2a4060), 0);
    /* opened for one flow from Stroom en gas: the page behind is not the one the user came from, keep it dark */
    lv_obj_set_style_bg_opa(ov, g_launched ? LV_OPA_90 : LV_OPA_70, 0);
    lv_obj_clear_flag(ov_body, LV_OBJ_FLAG_HIDDEN);
    /* "Toon-meteradapter" in every text (STYLEGUIDE section 10); "Kies" for a button on the screen (Tik is not used) */
    const char * T_ADD = tr("Toon-meteradapter toevoegen", "Add Toon meter adapter");
    const char * T_ADDOVN = tr("Toon-meteradapter toevoegen of overnemen", "Add or take over Toon meter adapter");
    const char * T_OVN = tr("Toon-meteradapter overnemen", "Take over Toon meter adapter");
    const char * T_REM = !g_uuid[0] && (f == F_REM_BUSY || f == F_REM_RESULT) ? T_OVN
                       : rem_title();
    const char * T_CFG = tr("Ingangen instellen", "Set up inputs");
    char buf[256];
    switch (f) {
    case F_ADD_INTRO:
        ov_text(T_ADDOVN, tr("Toevoegen: de Toon-meteradapter is nieuw. Of hij is al van deze Toon.\n"
                             "Overnemen: de Toon-meteradapter hoort nog bij een andere (oude) Toon. Neem hem eerst over, voeg hem daarna toe.\n"
                             "1. Steek de Toon-meteradapter in, binnen 2 meter van de Toon.\n"
                             "2. Kies Toevoegen of Overnemen.\n"
                             "3. Druk daarna kort op de knop van de Toon-meteradapter.",
                             "Add: the Toon meter adapter is new. Or it already belongs to this Toon.\n"
                             "Take over: the Toon meter adapter still belongs to another (old) Toon. Take it over first, then add it.\n"
                             "1. Plug the Toon meter adapter in, within 2 metres of the Toon.\n"
                             "2. Choose Add or Take over.\n"
                             "3. Then briefly press the button on the Toon meter adapter."), NULL, 0);
        ov_buttons(tr("Toevoegen", "Add"), tr("Overnemen", "Take over"), tr("Terug", "Back"));
        break;
    case F_ADD_BUSY:
        ov_text(T_ADD, tr("Druk nu een paar keer kort op de knop van de Toon-meteradapter.",
                          "Now briefly press the button on the Toon meter adapter a few times."),
                tr("Koppelen... (max. 2 minuten)", "Linking... (up to 2 minutes)"), UI_AMBER);
        ov_buttons(NULL, NULL, tr("Stoppen", "Stop"));
        break;
    case F_ADD_RESULT: {
        int ok = !strcmp(g_res.status, "added") && ma_is_meter_type(g_res.dev_type);
        int hint_ovn = 0;
        if (ok)
            ov_text(T_ADD, tr("De Toon-meteradapter is gekoppeld.\nStel nu in welke meters hij uitleest.",
                              "The Toon meter adapter is linked.\nNow choose which meters it reads."),
                    tr("Gekoppeld", "Linked"), UI_OK);
        else {
            if (!strcmp(g_res.status, "added"))
                snprintf(buf, sizeof buf, tr("Er is een apparaat gekoppeld, maar het is geen meteradapter (%s). "
                                             "Verwijder het eventueel via Instellingen > Z-Wave.",
                                             "A device was linked, but it is not a meter adapter (%s). "
                                             "Remove it via Settings > Z-Wave if needed."), g_res.dev_type);
            else if (g_res.ssa_declined)
                snprintf(buf, sizeof buf, "%s", tr("Dit apparaat vraagt om een S2-pincode; dat wordt niet ondersteund.",
                                                   "This device asks for an S2 PIN code; that is not supported."));
            else {
                hint_ovn = 1;
                snprintf(buf, sizeof buf, tr("Koppelen is niet gelukt (%s).\nHoort de Toon-meteradapter nog bij een andere "
                                             "Toon? Kies dan Overnemen.",
                                             "Linking failed (%s).\nDoes the Toon meter adapter still belong to another "
                                             "Toon? Then choose Take over."), g_res.status);
            }
            ov_text(T_ADD, buf, tr("Niet gelukt", "Failed"), UI_BAD);
        }
        if (ok) {
            snprintf(g_uuid, sizeof g_uuid, "%s", g_res.uuid);
            g_name[0] = 0;
            ov_buttons(tr("Ingangen instellen", "Set up inputs"), NULL, tr("Later", "Later"));
        } else
            ov_buttons(tr("Opnieuw", "Try again"), hint_ovn ? tr("Overnemen", "Take over") : NULL, tr("Sluiten", "Close"));
        break;
    }
    case F_REM_INTRO:
        snprintf(buf, sizeof buf, "%s", tr("1. Steek de Toon-meteradapter in, binnen 2 meter van de Toon.\n"
                                           "2. Kies Verwijderen.\n3. Druk daarna kort op de knop van de Toon-meteradapter.",
                                           "1. Plug the Toon meter adapter in, within 2 metres of the Toon.\n"
                                           "2. Choose Remove.\n3. Then briefly press the button on the Toon meter adapter."));
        ov_text(T_REM, buf, tr("Toon-meteradapter defect of niet meer bij de hand? Kies \"Niet bij de hand\".",
                               "Toon meter adapter broken or no longer at hand? Choose \"Not at hand\"."), THEME_TEXT_DIM);
        ov_buttons(tr("Verwijderen", "Remove"), tr("Niet bij de hand", "Not at hand"), tr("Terug", "Back"));
        break;
    case F_REM_VERIFY:
        g_busy_since = time(NULL);
        ov_text(T_REM, NULL, tr("Controleren of de Toon-meteradapter weg is...", "Checking the Toon meter adapter is gone..."), UI_AMBER);
        ov_buttons(NULL, NULL, NULL);
        break;
    case F_REM_BUSY:
        ov_text(T_REM, tr("Druk nu kort op de knop van de Toon-meteradapter.", "Now briefly press the button on the Toon meter adapter."),
                g_uuid[0] ? tr("Verwijderen... (max. 30 seconden)", "Removing... (up to 30 seconds)")
                          : tr("Overnemen... (max. 30 seconden)", "Taking over... (up to 30 seconds)"), UI_AMBER);
        ov_buttons(NULL, NULL, tr("Stoppen", "Stop"));
        break;
    case F_REM_RESULT:
        if (!strcmp(g_res.status, "deleted")) {
            /* The controller also answers "deleted" when no adapter button was
             * pressed (nothing / another node excluded): only believe it once
             * the adapter has really left the list. */
            if (g_uuid[0]) { g_verify_force = 0; flow_set(F_REM_VERIFY); break; }
            if (!g_uuid[0]) {
                ov_text(T_OVN, tr("De Toon-meteradapter is losgekoppeld van de oude Toon.\n"
                                  "Kies Toevoegen om hem aan deze Toon te koppelen.",
                                  "The Toon meter adapter is released from the old Toon.\n"
                                  "Choose Add to link it to this Toon."),
                        tr("Losgekoppeld", "Released"), UI_OK);
                ov_buttons(tr("Toevoegen", "Add"), NULL, tr("Sluiten", "Close"));
            } else {
                ov_text(T_REM, tr("De Toon-meteradapter is verwijderd.", "The Toon meter adapter has been removed."),
                        tr("Verwijderd", "Removed"), UI_OK);
                ov_buttons(NULL, NULL, tr("Sluiten", "Close"));
            }
        } else if (!g_uuid[0]) {
            snprintf(buf, sizeof buf, tr("Overnemen is niet gelukt (%s).\nStaat de Toon-meteradapter binnen 2 meter van de Toon?",
                                         "Taking over failed (%s).\nIs the Toon meter adapter within 2 metres of the Toon?"),
                     g_res.status);
            ov_text(T_REM, buf, tr("Niet gelukt", "Failed"), UI_BAD);
            ov_buttons(tr("Opnieuw", "Try again"), NULL, tr("Sluiten", "Close"));
        } else {
            snprintf(buf, sizeof buf, tr("Verwijderen is niet gelukt (%s).\nProbeer opnieuw. Of verwijder de Toon-meteradapter "
                                         "geforceerd, als hij defect of niet meer bij de hand is.",
                                         "Removing failed (%s).\nTry again. Or force-remove the Toon meter adapter, "
                                         "if it is broken or no longer at hand."), g_res.status);
            ov_text(T_REM, buf, tr("Niet gelukt", "Failed"), UI_BAD);
            ov_buttons(tr("Opnieuw", "Try again"), tr("Geforceerd", "Force"), tr("Sluiten", "Close"));
        }
        break;
    case F_FORCE_CONFIRM:
        ov_text(tr("Geforceerd verwijderen?", "Force remove?"),
                tr("De Toon-meteradapter gaat alleen uit deze Toon. Hij zelf blijft gekoppeld.\n"
                   "Wil je hem later weer koppelen, kies dan eerst Overnemen.",
                   "The Toon meter adapter only leaves this Toon. It stays paired itself.\n"
                   "To link it again later, choose Take over first."), NULL, 0);
        ov_buttons(tr("Geforceerd verwijderen", "Force remove"), NULL, tr("Terug", "Back"));
        break;
    case F_CFG_OWN:
        /* own driver, the adapter's model not known (it did not answer the
         * Manufacturer Specific Get): its settings stay as they are */
        ov_text(T_CFG, tr("FreeToon leest de meteradapter hier zelf uit, zonder de originele Toon-software. Het type van "
                          "deze meteradapter is niet bekend, dus welke meters hij uitleest (slimme meter, analoge "
                          "meter of laser) en de pulsinstellingen blijven zoals ze in de adapter staan.\n\n"
                          "Probeer het later nog eens, of stel de meters in met de originele Toon-software.",
                          "FreeToon reads the meter adapter itself here, without the Eneco software. The type of "
                          "this meter adapter is not known, so which meters it reads (smart meter, analog meter or "
                          "laser) and the pulse settings stay as they are set in the adapter.\n\n"
                          "Try again later, or set the meters with the original Toon software."), NULL, 0);
        ov_buttons(NULL, NULL, tr("Sluiten", "Close"));
        break;
    case F_CFG_SAVING:
    case F_CFG_PSAVING:
        ov_text(T_CFG, NULL, tr("Opslaan...", "Saving..."), UI_AMBER);
        ov_buttons(NULL, NULL, NULL);
        break;
    default: break;
    }
}

static void on_ov_btn(lv_event_t * e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    switch (g_flow) {
    case F_ADD_INTRO:                        /* Toevoegen / Overnemen / Terug */
        if (i == 0 && ma_include_start() == 0) { g_busy_since = time(NULL); flow_set(F_ADD_BUSY); }
        else if (i == 1) { g_uuid[0] = 0; g_name[0] = 0; if (ma_exclude_start() == 0) { g_busy_since = time(NULL); flow_set(F_REM_BUSY); } }
        else if (i == 2) flow_set(F_NONE);
        break;
    case F_ADD_BUSY:
        if (i == 2) { ma_include_stop(); flow_set(F_NONE); }
        break;
    case F_ADD_RESULT:
        if (i == 0 && !(!strcmp(g_res.status, "added") && ma_is_meter_type(g_res.dev_type))) {   /* Opnieuw */
            if (ma_include_start() == 0) { g_busy_since = time(NULL); flow_set(F_ADD_BUSY); }
        } else if (i == 0) flow_set(F_CFG_LOADING);
        else if (i == 1) { g_uuid[0] = 0; g_name[0] = 0; if (ma_exclude_start() == 0) { g_busy_since = time(NULL); flow_set(F_REM_BUSY); } }
        else flow_set(F_NONE);
        break;
    case F_REM_INTRO:
        if (i == 0 && ma_exclude_start() == 0) { g_busy_since = time(NULL); flow_set(F_REM_BUSY); }
        else if (i == 1) flow_set(F_FORCE_CONFIRM);
        else if (i == 2) flow_set(F_NONE);
        break;
    case F_REM_BUSY:
        if (i == 2) { ma_exclude_stop(); flow_set(F_NONE); }
        break;
    case F_REM_RESULT:
        if (i == 0 && !g_uuid[0]) {      /* overnemen: Toevoegen after it worked, Opnieuw after it failed */
            int done = !strcmp(g_res.status, "deleted");
            if ((done ? ma_include_start() : ma_exclude_start()) == 0) { g_busy_since = time(NULL); flow_set(done ? F_ADD_BUSY : F_REM_BUSY); }
        } else if (i == 0) flow_set(F_REM_INTRO);
        else if (i == 1) flow_set(F_FORCE_CONFIRM);
        else flow_set(F_NONE);
        break;
    case F_FORCE_CONFIRM:
        if (i == 0) {
            ma_force_remove(g_uuid);
            g_verify_force = 1;
            flow_set(F_REM_VERIFY);
        } else flow_set(F_NONE);
        break;
    case F_CFG_RESULT:                       /* a failed save: back to the window, else the flow ends */
        if (cfg && !lv_obj_has_flag(cfg, LV_OBJ_FLAG_HIDDEN)) cfg_show(0); else flow_set(F_NONE);
        break;
    default:
        flow_set(F_NONE);
        break;
    }
}

/* Poll async results. */
static void tick(lv_timer_t * t) {
    (void)t;
    ma_info_t inf; ma_get_info(&inf);
    if (inf.seq != g_info_seq) { g_info_seq = inf.seq; build_list(&inf); }

    ma_admin_t a; ma_get_admin(&a);
    if ((g_flow == F_ADD_BUSY || g_flow == F_REM_BUSY) && a.seq != g_admin_seq && !a.busy) {
        g_admin_seq = a.seq; g_res = a;
        flow_set(g_flow == F_ADD_BUSY ? F_ADD_RESULT : F_REM_RESULT);
    } else if ((g_flow == F_ADD_BUSY && time(NULL) - g_busy_since > 150) ||
               (g_flow == F_REM_BUSY && time(NULL) - g_busy_since > 45)) {
        ma_admin_timeout();
    }
    if (g_flow != F_ADD_BUSY && g_flow != F_REM_BUSY) g_admin_seq = a.seq;

    if (g_flow == F_REM_VERIFY) {
        static time_t last_req;
        if (time(NULL) - last_req >= 5) { last_req = time(NULL); ma_subscribe(); }  /* fresh full set */
        int present = 0;
        for (int i = 0; i < inf.n; i++) if (!strcmp(inf.dev[i].uuid, g_uuid)) present = 1;
        const char * T_REM = rem_title();
        if (!present) {
            if (inf.n == 0) settings_meters_adapter_removed();       /* power and gas go to another meter, if there is one */
            ov_text(T_REM, tr("De Toon-meteradapter is verwijderd.", "The Toon meter adapter has been removed."),
                    tr("Verwijderd", "Removed"), UI_OK);
            g_flow = F_CFG_RESULT; ov_buttons(NULL, NULL, tr("Sluiten", "Close"));
        } else if (time(NULL) - g_busy_since > (g_verify_force && zwave_own_driver() ? 75 : 20)) {
            /* own driver: the removal takes up to ~40 s, the status comes
             * every 10 s (meteradapter_own.c) */
            if (g_verify_force) {
                ov_text(T_REM, tr("De verwijderopdracht is verstuurd, maar de Toon-meteradapter staat nog in de lijst.",
                                  "The remove command was sent, but the Toon meter adapter is still listed."),
                        tr("Niet gelukt", "Failed"), UI_BAD);
                g_flow = F_CFG_RESULT; ov_buttons(NULL, NULL, tr("Sluiten", "Close"));
            } else {
                ov_text(T_REM, tr("De Toon-meteradapter staat nog in de lijst: er is niets verwijderd. Was hij binnen bereik en "
                                  "heb je op de knop gedrukt? Is hij defect of weg, verwijder hem dan geforceerd.",
                                  "The Toon meter adapter is still listed: nothing was removed. Was it in range and did you "
                                  "press its button? If it is broken or gone, force-remove it."),
                        tr("Niet gelukt", "Failed"), UI_BAD);
                g_flow = F_REM_RESULT;      /* Try again / Force / Close */
                ov_buttons(tr("Opnieuw", "Try again"), tr("Geforceerd", "Force"), tr("Sluiten", "Close"));
            }
        }
    }

    if (g_flow == F_CFG_EDIT) cfg_tick();
    if (g_flow == F_CFG_LOADING && !g_load_failed) {
        ma_sensconf_t sc; ma_get_sensor_config(&sc);
        ma_get_caps(&g_caps);
        int have_conf = sc.seq != g_conf_seq0, have_caps = g_caps.seq != g_caps_seq0;
        int own = zwave_own_driver();
        if (own && have_caps && g_caps.n == 0) {
            flow_set(F_CFG_OWN);                 /* the adapter's model is not known */
        } else if (have_conf && (have_caps || (!own && time(NULL) - g_busy_since > 4))) {
            if (!have_caps) g_caps.n = 0;
            g_conf = sc;
            flow_set(F_CFG_EDIT);
        } else if (time(NULL) - g_busy_since > (own ? 25 : 10)) {   /* own: it may read the adapter first */
            g_load_failed = 1;
            lv_label_set_text(cfg_load, tr("Geen antwoord van de meteradapter-driver.", "No answer from the meter adapter driver."));
            lv_obj_set_style_text_color(cfg_load, lv_color_hex(UI_BAD), 0);
        }
    } else if (g_flow == F_CFG_SAVING) {
        int seq, ok; ma_get_set_result(&seq, &ok);
        /* the own driver writes and reads back each parameter: seconds */
        if (seq != g_set_seq0 || time(NULL) - g_busy_since > (zwave_own_driver() ? 50 : 10)) {
            int done = seq != g_set_seq0 && ok;
            if (done) {                                  /* the choices are in: now the pulses of the analog rows */
                if (send_pulses()) { g_busy_since = time(NULL); flow_set(F_CFG_PSAVING); }
                else finish_save();
                return;
            }
            ov_text(tr("Ingangen instellen", "Set up inputs"),
                    done ? tr("Opgeslagen. Het kan een paar minuten duren voor het verbruik binnenkomt.",
                              "Saved. It can take a few minutes before usage comes in.") : NULL,
                    done ? tr("Opgeslagen", "Saved") : tr("Opslaan is niet gelukt", "Saving failed"),
                    done ? UI_OK : UI_BAD);
            g_flow = F_CFG_RESULT; ov_buttons(NULL, NULL, tr("Sluiten", "Close"));
        }
    } else if (g_flow == F_CFG_PSAVING) {
        /* one reply per meter; not every driver version may answer, so a
         * timeout reports "sent" and the overview shows what the driver took */
        int seq, ok; ma_get_meter_result(&seq, &ok);
        int got = seq - g_mc_seq0;
        if (got >= g_mc_sent || time(NULL) - g_busy_since > (zwave_own_driver() ? 50 : 10)) {
            int all = got >= g_mc_sent && ok;
            ma_subscribe();                          /* fresh usageDevicesInfo with the new values */
            if (all) { finish_save(); return; }
            ov_text(tr("Ingangen instellen", "Set up inputs"),
                    all ? tr("Opgeslagen. Het kan een paar minuten duren voor het verbruik binnenkomt.",
                             "Saved. It can take a few minutes before usage comes in.")
                        : tr("Verstuurd, maar de meteradapter-driver bevestigde niet. Controleer de waarde in het overzicht.",
                             "Sent, but the meter adapter driver did not confirm. Check the value in the overview."),
                    all ? tr("Opgeslagen", "Saved") : tr("Niet bevestigd", "Not confirmed"),
                    all ? UI_OK : UI_AMBER);
            g_flow = F_CFG_RESULT; ov_buttons(NULL, NULL, tr("Sluiten", "Close"));
        }
    }
}

#ifdef SIM
/* The sim test: the flow on show (F_*, 0 = none) and a tap on "Terug" (ends it). */
int  screen_meteradapters_sim_flow(void) { return g_flow; }
/* ingangtest: the parts of the window "Ingangen instellen" (what: 0 choice buttons of resource r, 1 live text, 2 pulse
 * text, 3 pencil, 4 Opslaan, 5 Terug, 6 status line, 7 number pad page, 8 its number, 9 the window, 10 its units,
 * 11 its message, 12 its keys, 13 Klaar). Resource r: 0 Stroom, 1 Gas, 2 Warmte, 3 Zon, 4 Water. */
lv_obj_t * screen_meteradapters_sim_obj(int what, int r) {
    if (r < 0 || r >= NRES) r = 0;
    switch (what) {
    case 0: return g_bm[r];     case 1: return g_cr_live[r]; case 2: return g_cr_pul[r]; case 3: return g_cr_pen[r];
    case 4: return cfg_save;    case 5: return cfg_back;     case 6: return cfg_status;   case 7: return cfg_pe;
    case 8: return pe_ta;       case 9: return cfg;          case 10: return pe_unit;     case 11: return pe_err;
    case 12: return pe_kp;      case 13: return pe_ok;
    case 14: return ov;         case 15: return cfg_load;
    case 16: return ov_btn[0];  case 17: return ov_btn[1];  case 18: return ov_btn[2];
    }
    return NULL;
}
/* the text of popup button i (19 right, 20 middle, 21 left) */
const char * screen_meteradapters_sim_text(int i) { return i >= 19 && i <= 21 ? lv_label_get_text(ov_btn_lbl[i - 19]) : ""; }
void screen_meteradapters_sim_back(void) { flow_set(F_NONE); }
/* Headless sim: BoxTalk can't send, so jump straight to the pulse step for
 * adapter `uuid` with the (mocked) sensor configuration. */
void screen_meteradapters_sim_pulse(const char * uuid) {
    snprintf(g_uuid, sizeof g_uuid, "%s", uuid);
    snprintf(g_name, sizeof g_name, "Meetmodule 1");
    ma_get_sensor_config(&g_conf);
    flow_set(F_CFG_EDIT);
}
#endif

/* ------------------------------------------------------------- screen */
/* The X: stop a running include/exclude window first, then the page closes as usual. */
static void done_async(void * u) { (void)u; call_done(); }
static int close_hook(void * u) {
    (void)u;
    if (g_flow == F_ADD_BUSY) ma_include_stop();
    if (g_flow == F_REM_BUSY) ma_exclude_stop();
    g_launched = 0;                  /* the X closes the page itself: no second pop */
    flow_set(F_NONE);
    lv_async_call(done_async, NULL); /* after the page is gone */
    return 0;
}
static void on_add(lv_event_t * e) { (void)e; flow_set(F_ADD_INTRO); }

/* Stroom en gas: open this screen for one flow (MA_FLOW_*) on adapter `uuid`; when the flow ends the screen goes back by
 * itself. MA_FLOW_LIST shows the page itself, a card per adapter (a Toon can have more than one): it stays until its X. */
void screen_meteradapters_flow(int kind, const char * uuid, void (*done)(void)) {
    g_done = done;
    ui_push(screen_meteradapters_create());
    g_uuid[0] = 0; g_name[0] = 0;
    if (uuid) {
        ma_info_t inf; ma_get_info(&inf);
        snprintf(g_uuid, sizeof g_uuid, "%s", uuid);
        for (int i = 0; i < inf.n; i++)
            if (!strcmp(inf.dev[i].uuid, uuid)) snprintf(g_name, sizeof g_name, "%s", inf.dev[i].ident);
    }
    if (kind == MA_FLOW_LIST) { g_launched = 0; flow_set(F_NONE); return; }
    g_launched = 1;
    flow_set(kind == MA_FLOW_ADD || kind == MA_FLOW_RESET ? F_ADD_INTRO : kind == MA_FLOW_METERS ? F_CFG_LOADING :
             F_REM_INTRO);                         /* MA_FLOW_REMOVE; add and take over are one popup */
}
static void on_reset(lv_event_t * e) { (void)e; g_uuid[0] = 0; g_name[0] = 0; flow_set(F_ADD_INTRO); }
static void on_scr_event(lv_event_t * e) {
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_SCREEN_LOADED) { g_info_seq = -1; if (tmr) lv_timer_resume(tmr); }
    else if (c == LV_EVENT_SCREEN_UNLOADED && tmr) lv_timer_pause(tmr);
}

static int scr_light_mode = -1;

lv_obj_t * screen_meteradapters_create(void) {
    if (scr_root && scr_light_mode == THEME_KEY) return scr_root;
    if (scr_root) { lv_obj_del(scr_root); scr_root = NULL; }
    if (tmr) { lv_timer_del(tmr); tmr = NULL; }
    scr_light_mode = THEME_KEY;
    g_flow = F_NONE;

    ui_page_t pg = ui_page_create(tr("Meteradapters", "Meter adapters"), 0);
    scr_root = pg.root;
    g_pg = pg;
    ui_page_set_on_close(&pg, close_hook, NULL);
    lv_obj_add_event_cb(scr_root, on_scr_event, LV_EVENT_SCREEN_LOADED, NULL);
    lv_obj_add_event_cb(scr_root, on_scr_event, LV_EVENT_SCREEN_UNLOADED, NULL);

    lst = lv_obj_create(scr_root);
    lv_obj_remove_style_all(lst);
    lv_obj_set_size(lst, DISP_HOR - SX(44), DISP_VER - SY(170));
    lv_obj_set_pos(lst, SX(22), SY(80));
    lv_obj_set_flex_flow(lst, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(lst, SY(12), 0);

    lbl_empty = lv_label_create(scr_root);
    lv_obj_set_style_text_font(lbl_empty, SF(20), 0);
    lv_obj_set_style_text_color(lbl_empty, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_align(lbl_empty, LV_ALIGN_TOP_LEFT, SX(24), SY(100));
    lv_label_set_text(lbl_empty, "");

    lv_obj_t * add = mk_btn(scr_root, tr("Meteradapter toevoegen", "Add meter adapter"), UI_OK_BG, on_add, NULL, NULL);
    lv_obj_set_width(add, SX(320));
    lv_obj_align(add, LV_ALIGN_BOTTOM_LEFT, SX(22), SY(-18));
    lv_obj_t * rst = mk_btn(scr_root, tr("Adapter overnemen", "Take over adapter"), 0x2a4060, on_reset, NULL, NULL);
    lv_obj_set_width(rst, SX(260));
    lv_obj_align(rst, LV_ALIGN_BOTTOM_LEFT, SX(362), SY(-18));

    /* the window "Ingangen instellen": under the header, over the list, under the popups */
    cfg = lv_obj_create(scr_root);
    lv_obj_remove_style_all(cfg);
    lv_obj_set_size(cfg, DISP_HOR, DISP_VER - SY(70));
    lv_obj_set_pos(cfg, 0, SY(70));
    lv_obj_set_style_bg_color(cfg, lv_color_hex(THEME_BG), 0);
    lv_obj_set_style_bg_opa(cfg, LV_OPA_COVER, 0);
    lv_obj_clear_flag(cfg, LV_OBJ_FLAG_SCROLLABLE);
    cfg_card = lv_obj_create(cfg);
    lv_obj_set_size(cfg_card, SX(992), SY(380));
    lv_obj_set_pos(cfg_card, SX(16), SY(6));
    lv_obj_set_style_bg_color(cfg_card, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_width(cfg_card, settings.home_light_mode ? 1 : 0, 0);
    lv_obj_set_style_border_color(cfg_card, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_radius(cfg_card, 14, 0);
    lv_obj_set_style_pad_all(cfg_card, 0, 0);
    lv_obj_clear_flag(cfg_card, LV_OBJ_FLAG_SCROLLABLE);
    cfg_status = lv_label_create(cfg);
    lv_obj_set_width(cfg_status, SX(960));
    lv_label_set_long_mode(cfg_status, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(cfg_status, SF(14), 0);
    cfg_back = ui_form_button(cfg, tr("Terug", "Back"), 200, 0, on_cfg_back, NULL);
    lv_obj_align(cfg_back, LV_ALIGN_BOTTOM_LEFT, SX(16), -SY(12));
    cfg_load = lv_label_create(cfg);
    lv_obj_set_style_text_font(cfg_load, SF(16), 0);
    lv_label_set_text(cfg_load, "");
    lv_obj_align(cfg_load, LV_ALIGN_BOTTOM_LEFT, SX(16 + 200 + 20), -SY(12 + 16));
    lv_obj_add_flag(cfg_load, LV_OBJ_FLAG_HIDDEN);
    cfg_save = ui_form_button(cfg, tr("Opslaan", "Save"), 200, UI_FORM_BTN_DO, on_cfg_save, NULL);
    lv_obj_align(cfg_save, LV_ALIGN_BOTTOM_RIGHT, -SX(16), -SY(12));
    cfg_pe = lv_obj_create(cfg);                         /* the number pad of the pulses */
    lv_obj_remove_style_all(cfg_pe);
    lv_obj_set_size(cfg_pe, DISP_HOR, DISP_VER - SY(70));
    lv_obj_set_style_bg_color(cfg_pe, lv_color_hex(THEME_BG), 0);
    lv_obj_set_style_bg_opa(cfg_pe, LV_OPA_COVER, 0);
    lv_obj_clear_flag(cfg_pe, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(cfg_pe, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(cfg, LV_OBJ_FLAG_HIDDEN);

    /* overlay for the flows */
    ov = lv_obj_create(scr_root);
    lv_obj_set_size(ov, DISP_HOR, DISP_VER);
    lv_obj_set_pos(ov, 0, 0);
    lv_obj_set_style_bg_color(ov, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(ov, LV_OPA_70, 0);
    lv_obj_set_style_border_width(ov, 0, 0);
    lv_obj_set_style_radius(ov, 0, 0);
    lv_obj_clear_flag(ov, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t * card = lv_obj_create(ov);
    ov_card = card;
    lv_obj_set_size(card, DISP_HOR - SX(80), DISP_VER - SY(60));
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_set_style_pad_all(card, 18, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    ov_title = lv_label_create(card);
    lv_obj_set_style_text_font(ov_title, SF(24), 0);
    lv_obj_set_style_text_color(ov_title, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_align(ov_title, LV_ALIGN_TOP_LEFT, 0, 0);
    ov_body = lv_obj_create(card);                  /* the text: lines, "1. ..." with a blue number (ui_text_steps) */
    lv_obj_remove_style_all(ov_body);
    lv_obj_set_size(ov_body, DISP_HOR - SX(130), SY(220));
    lv_obj_clear_flag(ov_body, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(ov_body, LV_ALIGN_TOP_LEFT, 0, SY(50));
    ov_status = lv_label_create(card);
    lv_obj_set_style_text_font(ov_status, SF(18), 0);
    lv_obj_set_width(ov_status, DISP_HOR - SX(130));
    lv_label_set_long_mode(ov_status, LV_LABEL_LONG_WRAP);
    lv_obj_align(ov_status, LV_ALIGN_BOTTOM_LEFT, 0, SY(-62));
    ov_dot = lv_obj_create(card);                   /* the dot before the status line (ov_text) */
    lv_obj_remove_style_all(ov_dot);
    lv_obj_set_size(ov_dot, 12, 12);
    lv_obj_set_style_radius(ov_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(ov_dot, LV_OPA_COVER, 0);
    lv_obj_clear_flag(ov_dot, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_align(ov_dot, LV_ALIGN_TOP_LEFT, 0, SY(54));
    lv_obj_add_flag(ov_dot, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < 3; i++) {
        ov_btn[i] = mk_btn(card, "", i == 2 ? 0x2a4060 : (i == 1 ? UI_BAD_BG : UI_OK_BG),
                           on_ov_btn, (void *)(intptr_t)i, &ov_btn_lbl[i]);
        lv_obj_set_width(ov_btn[i], SX(i == 0 ? 260 : 200));
    }
    lv_obj_align(ov_btn[0], LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_align(ov_btn[1], LV_ALIGN_BOTTOM_RIGHT, -SX(280), 0);
    lv_obj_align(ov_btn[2], LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_add_flag(ov, LV_OBJ_FLAG_HIDDEN);

    g_info_seq = -1;
    tmr = lv_timer_create(tick, 500, NULL);
    tick(NULL);
#ifdef SIM
    /* SIM_MA_STATE=<name>: show one state of the add / take over / remove popup (screenshots) */
    const char * ms = getenv("SIM_MA_STATE");
    if (ms) {
        memset(&g_res, 0, sizeof g_res);
        snprintf(g_uuid, sizeof g_uuid, "%s", !strncmp(ms, "ovn", 3) || !strncmp(ms, "add", 3) ? "" : "sim-ma-1");
        snprintf(g_res.status, sizeof g_res.status, "%s", strstr(ms, "ok") ? (!strncmp(ms, "add", 3) ? "added" : "deleted") : "timeout");
        snprintf(g_res.dev_type, sizeof g_res.dev_type, "HAE_METER_v3");
        snprintf(g_res.uuid, sizeof g_res.uuid, "sim-ma-1");
        int f = !strcmp(ms, "add") ? F_ADD_INTRO : !strcmp(ms, "addbusy") ? F_ADD_BUSY : !strncmp(ms, "add", 3) ? F_ADD_RESULT :
                !strcmp(ms, "ovnbusy") || !strcmp(ms, "rembusy") ? F_REM_BUSY : !strcmp(ms, "rem") ? F_REM_INTRO :
                !strcmp(ms, "force") ? F_FORCE_CONFIRM : F_REM_RESULT;
        if (!strcmp(ms, "remok")) f = F_REM_RESULT;
        flow_set(f);
        if (f == F_REM_RESULT && !g_uuid[0] && strstr(ms, "ok") == NULL) g_res.status[0] = 't';
    }
#endif
    return scr_root;
}
