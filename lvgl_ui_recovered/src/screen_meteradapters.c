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
    F_CFG_LOADING, F_CFG_EDIT, F_CFG_SAVING, F_CFG_RESULT, F_CFG_PULSE, F_CFG_PSAVING,
    F_CFG_OWN,         /* own Z-Wave driver, adapter model not known: read-only (see flow_set) */
    F_CFG_CHECK        /* saved: what comes in per input (check_show) */
};
static int  g_flow = F_NONE;
static int  g_admin_seq;
static int  g_verify_force;      /* F_REM_VERIFY after a force remove (vs exclusion) */
static time_t g_busy_since;
static char g_uuid[48];          /* adapter being removed / configured */
static char g_name[48];
static lv_obj_t * ov, * ov_card, * ov_title, * ov_body, * ov_status, * ov_btn[3], * ov_btn_lbl[3], * ov_rows;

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

static void on_bm(lv_event_t * e) {
    int r = (int)(intptr_t)lv_event_get_user_data(e);
    uint16_t b = lv_btnmatrix_get_selected_btn(lv_event_get_target(e));
    if (b != LV_BTNMATRIX_BTN_NONE) g_sel[r] = g_optmap[r][b];
}

static void build_editor(void) {
    lv_obj_clean(ov_rows);
    ma_sens_t * d = conf_dev(g_uuid);
    int y = 0;
    for (int r = 0; r < NRES; r++) {
        g_bm[r] = NULL;
        g_sel[r] = 0;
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
        if (nb < 2) continue;            /* nothing to choose for this meter */
        g_btnmap[r][nb] = "";

        lv_obj_t * l = lv_label_create(ov_rows);
        lv_obj_set_style_text_font(l, SF(18), 0);
        lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
        lv_label_set_text(l, tr(RES[r].nl, RES[r].en));
        lv_obj_set_pos(l, 0, y + SY(12));

        lv_obj_t * bm = lv_btnmatrix_create(ov_rows);
        lv_btnmatrix_set_map(bm, g_btnmap[r]);
        lv_btnmatrix_set_btn_ctrl_all(bm, LV_BTNMATRIX_CTRL_CHECKABLE);
        lv_btnmatrix_set_one_checked(bm, true);
        lv_btnmatrix_set_btn_ctrl(bm, checked, LV_BTNMATRIX_CTRL_CHECKED);
        lv_obj_set_size(bm, SX(165) * nb, SY(48));
        lv_obj_set_pos(bm, SX(170), y);
        lv_obj_set_style_text_font(bm, SF(16), 0);
        lv_obj_set_style_pad_all(bm, 4, 0);
        lv_obj_set_style_pad_column(bm, 6, 0);
        lv_obj_set_style_bg_opa(bm, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(bm, 0, LV_PART_MAIN);
        lv_obj_set_style_bg_color(bm, lv_color_hex(THEME_BTN_BG), LV_PART_ITEMS);
        lv_obj_set_style_text_color(bm, lv_color_hex(THEME_TEXT_HI), LV_PART_ITEMS);
        lv_obj_set_style_bg_color(bm, lv_color_hex(0x2a7ad8), LV_PART_ITEMS | LV_STATE_CHECKED);
        lv_obj_set_style_text_color(bm, lv_color_hex(0xffffff), LV_PART_ITEMS | LV_STATE_CHECKED);
        lv_obj_add_event_cb(bm, on_bm, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)r);
        g_bm[r] = bm;
        y += SY(58);
    }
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

/* Pulse step: one row per analog meter the adapter now reads. */
static int  g_prow_n;
static int  g_prow_res[NPRES];             /* index into PRES */
static int  g_prow_unit[NPRES];            /* selected unit index */
static lv_obj_t * g_prow_ta[NPRES];
static const char * g_prow_map[NPRES][5];
static lv_obj_t * g_kb;
static int  g_mc_seq0, g_mc_sent;

static int conf_has_sensor(const char * uuid, const char * sensor) {
    for (int i = 0; i < g_conf.n; i++) {
        if (strcmp(g_conf.dev[i].uuid, uuid)) continue;
        for (int s = 0; s < g_conf.dev[i].n; s++) if (!strcmp(g_conf.dev[i].sensor[s], sensor)) return 1;
    }
    return 0;
}
static int pulse_rows_wanted(void) {
    int n = 0;
    for (int r = 0; r < NPRES; r++) if (conf_has_sensor(g_uuid, PRES[r].sensor)) n++;
    return n;
}

static void on_ta(lv_event_t * e) {
    lv_event_code_t c = lv_event_get_code(e);
    lv_obj_t * ta = lv_event_get_target(e);
    if (c == LV_EVENT_FOCUSED || c == LV_EVENT_CLICKED) {
        lv_keyboard_set_textarea(g_kb, ta);
        lv_obj_clear_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
    }
}
static void on_kb(lv_event_t * e) {
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_READY || c == LV_EVENT_CANCEL) {
        lv_obj_add_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
        lv_keyboard_set_textarea(g_kb, NULL);
    }
}
static void on_punit(lv_event_t * e) {
    int r = (int)(intptr_t)lv_event_get_user_data(e);
    uint16_t b = lv_btnmatrix_get_selected_btn(lv_event_get_target(e));
    if (b == LV_BTNMATRIX_BTN_NONE || b == g_prow_unit[r]) return;
    /* convert what is typed to the new unit, so the meter value stays the
     * same (1000 imp/kWh <-> 1 Wh/imp) */
    const pres_t * p = &PRES[g_prow_res[r]];
    char t[16]; snprintf(t, sizeof t, "%s", lv_textarea_get_text(g_prow_ta[r]));
    for (char * c = t; *c; c++) if (*c == ',') *c = '.';
    double v = atof(t);
    const punit_t * from = &p->u[g_prow_unit[r]], * to = &p->u[b];
    g_prow_unit[r] = b;
    if (v > 0 && from->meter_type == to->meter_type) {
        char vb[24];
        snprintf(vb, sizeof vb, "%.6g", punit_from_divider(to, punit_to_divider(from, v)));
        lv_textarea_set_text(g_prow_ta[r], vb);
    }
}

static void build_pulse_editor(void) {
    lv_obj_clean(ov_rows);
    g_prow_n = 0;
    ma_info_t inf; ma_get_info(&inf);
    const ma_dev_t * dev = NULL;
    for (int i = 0; i < inf.n; i++) if (!strcmp(inf.dev[i].uuid, g_uuid)) dev = &inf.dev[i];
    int y = 0;
    for (int r = 0; r < NPRES; r++) {
        if (!conf_has_sensor(g_uuid, PRES[r].sensor)) continue;
        const pres_t * p = &PRES[r];
        int k = g_prow_n++;
        g_prow_res[k] = r;
        /* current value from the driver, else the stock default of unit 0 */
        int ui = 0;
        double val = p->u[0].def;
        if (dev) for (int u = 0; u < dev->n_usage; u++) {
            const ma_usage_t * us = &dev->usage[u];
            if (strcmp(us->type, p->res) || !(us->divider > 0)) continue;
            for (int j = 0; j < p->nu; j++)
                if (p->u[j].id == us->divider_type &&
                    (p->u[j].meter_type < 0 || us->meter_type < 0 || p->u[j].meter_type == us->meter_type)) ui = j;
            val = punit_from_divider(&p->u[ui], us->divider);
        }
        g_prow_unit[k] = ui;

        lv_obj_t * l = lv_label_create(ov_rows);
        lv_obj_set_style_text_font(l, SF(18), 0);
        lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
        lv_label_set_text(l, tr(p->nl, p->en));
        lv_obj_set_pos(l, 0, y + SY(12));

        lv_obj_t * ta = lv_textarea_create(ov_rows);
        lv_textarea_set_one_line(ta, true);
        lv_textarea_set_accepted_chars(ta, "0123456789.,");
        lv_textarea_set_max_length(ta, 8);
        char vb[24]; snprintf(vb, sizeof vb, "%.6g", val);
        lv_textarea_set_text(ta, vb);
        lv_obj_set_size(ta, SX(150), SY(48));
        lv_obj_set_pos(ta, SX(170), y);
        lv_obj_set_style_text_font(ta, SF(18), 0);
        lv_obj_add_event_cb(ta, on_ta, LV_EVENT_FOCUSED, NULL);
        lv_obj_add_event_cb(ta, on_ta, LV_EVENT_CLICKED, NULL);
        g_prow_ta[k] = ta;

        for (int j = 0; j < p->nu; j++) g_prow_map[k][j] = p->u[j].name;
        g_prow_map[k][p->nu] = "";
        lv_obj_t * bm = lv_btnmatrix_create(ov_rows);
        lv_btnmatrix_set_map(bm, g_prow_map[k]);
        lv_btnmatrix_set_btn_ctrl_all(bm, LV_BTNMATRIX_CTRL_CHECKABLE);
        lv_btnmatrix_set_one_checked(bm, true);
        lv_btnmatrix_set_btn_ctrl(bm, ui, LV_BTNMATRIX_CTRL_CHECKED);
        lv_obj_set_size(bm, SX(140) * p->nu, SY(48));
        lv_obj_set_pos(bm, SX(335), y);
        lv_obj_set_style_text_font(bm, SF(16), 0);
        lv_obj_set_style_pad_all(bm, 4, 0);
        lv_obj_set_style_pad_column(bm, 6, 0);
        lv_obj_set_style_bg_opa(bm, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(bm, 0, LV_PART_MAIN);
        lv_obj_set_style_bg_color(bm, lv_color_hex(THEME_BTN_BG), LV_PART_ITEMS);
        lv_obj_set_style_text_color(bm, lv_color_hex(THEME_TEXT_HI), LV_PART_ITEMS);
        lv_obj_set_style_bg_color(bm, lv_color_hex(0x2a7ad8), LV_PART_ITEMS | LV_STATE_CHECKED);
        lv_obj_set_style_text_color(bm, lv_color_hex(0xffffff), LV_PART_ITEMS | LV_STATE_CHECKED);
        lv_obj_add_event_cb(bm, on_punit, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)k);
        y += SY(58);
    }
}

/* Validate all rows, then send one SetMeterConfiguration per meter.
 * Returns NULL when sent, else a message. */
static const char * pulse_apply(void) {
    static char err[160];
    double div[NPRES];
    for (int k = 0; k < g_prow_n; k++) {
        const pres_t * p = &PRES[g_prow_res[k]];
        const punit_t * u = &p->u[g_prow_unit[k]];
        char t[16]; snprintf(t, sizeof t, "%s", lv_textarea_get_text(g_prow_ta[k]));
        for (char * c = t; *c; c++) if (*c == ',') *c = '.';
        double v = atof(t);
        div[k] = v > 0 ? punit_to_divider(u, v) : 0;
        if (!(div[k] >= 30 && div[k] <= u->max)) {
            snprintf(err, sizeof err, tr("%s: waarde buiten bereik (%.6g - %.6g %s).",
                                         "%s: value out of range (%.6g - %.6g %s)."),
                     tr(p->nl, p->en),
                     punit_from_divider(u, u->divisor ? u->max : 30), punit_from_divider(u, u->divisor ? 30 : u->max), u->name);
            return err;
        }
    }
    int seq, ok; ma_get_meter_result(&seq, &ok); g_mc_seq0 = seq;
    g_mc_sent = 0;
    for (int k = 0; k < g_prow_n; k++) {
        const pres_t * p = &PRES[g_prow_res[k]];
        const punit_t * u = &p->u[g_prow_unit[k]];
        if (ma_set_meter_config(g_uuid, p->res, u->meter_type, div[k], u->id) == 0) g_mc_sent++;
    }
    return g_mc_sent ? NULL : tr("Versturen mislukt.", "Sending failed.");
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
        lv_label_set_text(ml, m[0] ? m : tr("Geen ingangen ingesteld - tik op Ingangen.", "No inputs set - tap Inputs."));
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
    lv_obj_update_layout(ov_body);                  /* its width is set, not laid out yet */
    ui_text_steps(ov_body, (int)lv_obj_get_width(ov_body) * DESIGN_HOR / DISP_HOR, body, 18, THEME_TEXT_HI);
    lv_label_set_text(ov_status, status ? status : "");
    lv_obj_set_style_text_color(ov_status, lv_color_hex(scol), 0);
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
    for (int i = 0; i < 3; i++) lv_obj_set_width(ov_btn[i], i == 0 && big ? SX(260) : bw);
    lv_obj_align(ov_btn[0], LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_align(ov_btn[1], LV_ALIGN_BOTTOM_RIGHT, big ? -SX(280) : -(bw + SX(14)), 0);
    lv_obj_align(ov_btn[2], LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_align(ov_status, LV_ALIGN_BOTTOM_LEFT, 0, big ? SY(-62) : SY(-64));
}

/* ---- after saving: what comes in per input (mockups r88 I4-I6) ----
 * A row per input (Stroom, Gas, Zon, Water; Warmte when set) with a dot and what the Toon gets from it: "binnen: nu
 * 380 W", "wacht op de eerste stand ...", "niet ingesteld". Sluiten at the bottom right (a popup without a choice).
 * Once power and gas both come in while Stroom en gas uses another meter for them, it asks once whether the adapter
 * may take over ("Toon-adapter voor alles gebruiken?"). */
int  settings_meters_adapter_offer(const char ** other);
void settings_meters_use_for_all(int meter, lv_obj_t * popup_parent);
enum { CK_ELEC, CK_GAS, CK_SOLAR, CK_WATER, CK_HEAT, CK_N };
static lv_obj_t * g_ck_dot[CK_N], * g_ck_val[CK_N];
static int g_ck_set[CK_N], g_ck_asked;
static void check_tick(void);
static const char * ck_how(const char * sensor) {
    if (!strncmp(sensor, "p1", 2)) return tr("slimme meter", "smart meter");
    if (!strncmp(sensor, "laser", 5)) return tr("laser", "laser");
    return tr("analoog", "analog");
}
static void check_show(void) {
    g_flow = F_CFG_CHECK;
    g_ck_asked = 0;
    ov_text(tr("Ingangen instellen", "Set up inputs"), NULL, NULL, 0);
    if (g_name[0]) {                                    /* the adapter under the title */
        char t[96]; snprintf(t, sizeof t, "%s - %s", tr("Ingangen instellen", "Set up inputs"), g_name);
        lv_label_set_text(ov_title, t);
    }
    lv_obj_add_flag(ov_body, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clean(ov_rows);
    lv_obj_clear_flag(ov_rows, LV_OBJ_FLAG_HIDDEN);
    lv_obj_align(ov_rows, LV_ALIGN_TOP_LEFT, 0, SY(50));
    ma_sens_t * d = conf_dev(g_uuid);
    static const char * const nl[CK_N] = { "Stroom", "Gas", "Zon", "Water", "Warmte" };
    static const char * const en[CK_N] = { "Electricity", "Gas", "Solar", "Water", "Heat" };
    static const char * const key[CK_N] = { "Elec", "Gas", "Solar", "Water", "Heat" };
    static char names[CK_N][64];
    for (int i = 0; i < CK_N; i++) {
        g_ck_set[i] = 0;
        names[i][0] = 0;
        for (int s = 0; d && s < d->n; s++)
            if (strstr(d->sensor[s], key[i])) {
                g_ck_set[i] = 1;
                snprintf(names[i], sizeof names[i], "%s (%s)", tr(nl[i], en[i]), ck_how(d->sensor[s]));
            }
        if (!names[i][0]) snprintf(names[i], sizeof names[i], "%s", tr(nl[i], en[i]));
    }
    lv_obj_t * box = lv_obj_create(ov_rows);
    lv_obj_remove_style_all(box);
    int rows = g_ck_set[CK_HEAT] ? CK_N : CK_N - 1;
    lv_obj_set_size(box, lv_pct(100), SY(44 + rows * 38 + 8));
    lv_obj_set_style_bg_color(box, lv_color_hex(THEME_ROW_BG), 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(box, 12, 0);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t * h = lv_label_create(box);
    lv_obj_set_style_text_font(h, SF(14), 0);
    lv_obj_set_style_text_color(h, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_label_set_text(h, tr("OPGESLAGEN: WAT KOMT ER BINNEN?", "SAVED: WHAT COMES IN?"));
    lv_obj_align(h, LV_ALIGN_TOP_LEFT, SX(14), SY(12));
    for (int i = 0; i < CK_N; i++) {
        g_ck_dot[i] = g_ck_val[i] = NULL;
        if (i == CK_HEAT && !g_ck_set[i]) continue;
        int y = 44 + i * 38;
        lv_obj_t * dot = lv_obj_create(box);
        lv_obj_remove_style_all(dot);
        lv_obj_set_size(dot, SX(12), SX(12));
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(dot, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_align(dot, LV_ALIGN_TOP_LEFT, SX(16), SY(y + 8));
        lv_obj_t * n = lv_label_create(box);
        lv_obj_set_style_text_font(n, SF(18), 0);
        lv_obj_set_style_text_color(n, lv_color_hex(THEME_TEXT_HI), 0);
        lv_label_set_text(n, names[i]);
        lv_obj_align(n, LV_ALIGN_TOP_LEFT, SX(40), SY(y));
        lv_obj_t * v = lv_label_create(box);
        lv_obj_set_style_text_font(v, SF(16), 0);
        lv_label_set_text(v, "");
        lv_obj_align(v, LV_ALIGN_TOP_RIGHT, -SX(16), SY(y + 2));
        g_ck_dot[i] = dot; g_ck_val[i] = v;
    }
    lv_label_set_text(ov_status, tr("De Toon kijkt elke paar seconden. Een meterstand kan een paar minuten duren.",
                                    "The Toon looks every few seconds. A meter reading can take a few minutes."));
    lv_obj_set_style_text_color(ov_status, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(ov_status, SF(14), 0);
    ov_buttons(tr("Sluiten", "Close"), NULL, NULL);
    lv_obj_set_style_bg_color(ov_btn[0], lv_color_hex(0x2a4060), 0);   /* no choice: the helper colour */
    check_tick();
}
static void ck_set(int i, int in, const char * text) {
    if (!g_ck_val[i]) return;
    uint32_t col = in ? UI_OK : THEME_TEXT_DIM;
    if (strcmp(lv_label_get_text(g_ck_val[i]), text)) lv_label_set_text(g_ck_val[i], text);
    lv_obj_set_style_text_color(g_ck_val[i], lv_color_hex(col), 0);
    lv_obj_set_style_bg_color(g_ck_dot[i], lv_color_hex(in ? UI_OK : g_ck_set[i] ? 0xb0b8c8 : THEME_TEXT_DIM), 0);
}
static void on_ck_adapter(lv_event_t * e) { (void)e; settings_meters_use_for_all(0, scr_root); }
static void check_tick(void) {
    char b[64];
    int in_e = meter_state.connected;
    int in_g = meter_state.reading_gas_l > 0 || meter_state.gas_m3 > 0;
    const char * wait = tr("wacht op de eerste stand ...", "waiting for the first reading ...");
    const char * unset = tr("niet ingesteld", "not set");
    if (!g_ck_set[CK_ELEC]) ck_set(CK_ELEC, 0, unset);
    else if (in_e) { snprintf(b, sizeof b, tr("binnen: nu %d W", "in: now %d W"), (int)meteradapter_power_w()); ck_set(CK_ELEC, 1, b); }
    else ck_set(CK_ELEC, 0, wait);
    if (!g_ck_set[CK_GAS]) ck_set(CK_GAS, 0, unset);
    else if (in_g) {
        double m3 = meter_state.reading_gas_l > 0 ? meter_state.reading_gas_l / 1000.0 : meter_state.gas_m3;
        snprintf(b, sizeof b, tr("binnen: %.2f m\xc2\xb3", "in: %.2f m\xc2\xb3"), m3);
        if (settings.language != LANG_EN) for (char * c = b; *c; c++) if (*c == '.') *c = ',';
        ck_set(CK_GAS, 1, b);
    } else ck_set(CK_GAS, 0, wait);
    ck_set(CK_SOLAR, g_ck_set[CK_SOLAR] && meteradapter_have_solar(), !g_ck_set[CK_SOLAR] ? unset : meteradapter_have_solar() ? tr("binnen", "in") : wait);
    int wa = water_source() == WATER_SRC_ADAPTER;
    ck_set(CK_WATER, g_ck_set[CK_WATER] && wa, !g_ck_set[CK_WATER] ? unset : wa ? tr("binnen", "in") : wait);
    ck_set(CK_HEAT, 0, g_ck_set[CK_HEAT] ? tr("ingesteld", "set") : unset);
    const char * other = NULL;
    if (!g_ck_asked && g_ck_set[CK_ELEC] && g_ck_set[CK_GAS] && in_e && in_g && settings_meters_adapter_offer(&other)) {
        g_ck_asked = 1;
        char t[160], keep[64];
        snprintf(t, sizeof t, tr("Stroom en gas komen nu van %s.\nDe Toon-adapter leest ze nu ook.",
                                 "Power and gas now come from %s.\nThe Toon adapter reads them now too."), other);
        snprintf(keep, sizeof keep, tr("Blijf bij %s", "Stay with %s"), other);
        ui_form_dialog(scr_root, tr("Toon-adapter voor alles gebruiken?", "Use the Toon adapter for everything?"), t,
                       keep, tr("Toon-adapter voor alles", "Toon adapter for all"), 0, on_ck_adapter, NULL);
    }
}

static int g_launched;           /* opened for one flow from Aansluitingen: back there when it ends */
static void (*g_done)(void);  /* the caller, when a launched flow ends */
static void call_done(void) { void (*d)(void) = g_done; g_done = NULL; if (d) d(); }
static void pop_async(void * u) { (void)u; ui_pop(); call_done(); }

static void flow_set(int f) {
    if (f == F_NONE && g_launched && g_flow != F_NONE) {
        g_launched = 0;
        lv_async_call(pop_async, NULL);   /* not from inside the button's own event */
    }
    g_flow = f;
    if (ov_status) lv_obj_set_style_text_font(ov_status, SF(18), 0);   /* the check list makes it smaller */
    if (g_kb) { lv_obj_add_flag(g_kb, LV_OBJ_FLAG_HIDDEN); lv_keyboard_set_textarea(g_kb, NULL); }
    /* the pulse step has a two-line explanation above its rows */
    if (ov_rows) lv_obj_align(ov_rows, LV_ALIGN_TOP_LEFT, 0, f == F_CFG_PULSE ? SY(120) : SY(84));
    if (f == F_NONE) { lv_obj_add_flag(ov, LV_OBJ_FLAG_HIDDEN); return; }
    lv_obj_clear_flag(ov, LV_OBJ_FLAG_HIDDEN);
    ui_page_raise_header(scr_root);       /* the X over the popup: close_hook stops a running flow (the X always closes) */
    ov_size(f == F_CFG_LOADING || f == F_CFG_EDIT || f == F_CFG_SAVING || f == F_CFG_PULSE || f == F_CFG_PSAVING);
    /* the "do it" button is red where it removes (Verwijderen, Geforceerd), else green; the middle one
     * ("Niet bij de hand", "Geforceerd") is then the secondary blue */
    int rem = ((f == F_REM_INTRO || f == F_REM_RESULT) && g_uuid[0]) || f == F_FORCE_CONFIRM;   /* overnemen (no uuid): green */
    lv_obj_set_style_bg_color(ov_btn[0], lv_color_hex(rem ? UI_BAD_BG : UI_OK_BG), 0);
    lv_obj_set_style_bg_color(ov_btn[1], lv_color_hex(rem ? 0x2a4060 : UI_BAD_BG), 0);
    /* opened for one flow from Aansluitingen: the page behind is not the one the user came from, keep it dark */
    lv_obj_set_style_bg_opa(ov, g_launched ? LV_OPA_90 : LV_OPA_70, 0);
    lv_obj_add_flag(ov_rows, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(ov_body, LV_OBJ_FLAG_HIDDEN);
    const char * T_ADD = tr("Meteradapter toevoegen", "Add meter adapter");
    const char * T_REM = tr("Meteradapter verwijderen", "Remove meter adapter");
    const char * T_CFG = tr("Ingangen instellen", "Set up inputs");
    char buf[256];
    switch (f) {
    case F_ADD_INTRO:
        ov_text(T_ADD, tr("1. Steek de meteradapter in het stopcontact, binnen een paar meter van de Toon.\n"
                          "2. Tik op Toevoegen.\n"
                          "3. Druk daarna een paar keer kort op de knop van de meteradapter.",
                          "1. Plug the meter adapter in, within a few metres of the Toon.\n"
                          "2. Tap Add.\n"
                          "3. Then briefly press the button on the meter adapter a few times."), NULL, 0);
        ov_buttons(tr("Toevoegen", "Add"), NULL, tr("Terug", "Back"));
        break;
    case F_ADD_BUSY:
        ov_text(T_ADD, tr("Druk nu een paar keer kort op de knop van de meteradapter.",
                          "Now briefly press the button on the meter adapter a few times."),
                tr("Koppelen... (max. 2 minuten)", "Linking... (up to 2 minutes)"), UI_AMBER);
        ov_buttons(NULL, NULL, tr("Stoppen", "Stop"));
        break;
    case F_ADD_RESULT: {
        int ok = !strcmp(g_res.status, "added") && ma_is_meter_type(g_res.dev_type);
        if (ok)
            ov_text(T_ADD, tr("De meteradapter is gekoppeld. Stel nu in welke meters hij uitleest.",
                              "The meter adapter is linked. Now choose which meters it reads."),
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
            else
                snprintf(buf, sizeof buf, tr("Koppelen is niet gelukt (%s). Was de adapter eerder aan een andere "
                                             "Toon gekoppeld? Gebruik dan eerst \"Adapter overnemen\" en probeer opnieuw.",
                                             "Linking failed (%s). Was the adapter linked to another Toon before? "
                                             "Use \"Take over adapter\" first, then try again."), g_res.status);
            ov_text(T_ADD, buf, tr("Niet gelukt", "Failed"), UI_BAD);
        }
        if (ok) {
            snprintf(g_uuid, sizeof g_uuid, "%s", g_res.uuid);
            g_name[0] = 0;
            ov_buttons(tr("Ingangen instellen", "Set up inputs"), NULL, tr("Later", "Later"));
        } else
            ov_buttons(tr("Opnieuw", "Try again"), NULL, tr("Sluiten", "Close"));
        break;
    }
    case F_REM_INTRO:
        if (!g_uuid[0]) {   /* reset: release an adapter paired to another (old) Toon */
            ov_text(tr("Meteradapter overnemen", "Take over a meter adapter"),
                    tr("Gebruik dit voor een meteradapter die nog aan een andere (oude) Toon gekoppeld is.\n"
                       "1. Steek de meteradapter in binnen 2 meter van deze Toon.\n"
                       "2. Tik op Overnemen.\n3. Druk daarna kort op de knop van de meteradapter.\n"
                       "Daarna kun je hem gewoon toevoegen.",
                       "Use this for a meter adapter that is still linked to another (old) Toon.\n"
                       "1. Plug the meter adapter in within 2 metres of this Toon.\n"
                       "2. Tap Take over.\n3. Then briefly press the button on the meter adapter.\n"
                       "After that you can add it as usual."), NULL, 0);
            ov_buttons(tr("Overnemen", "Take over"), NULL, tr("Terug", "Back"));
            break;
        }
        snprintf(buf, sizeof buf, tr("%s verwijderen:\n"
                                     "1. Haal de meteradapter uit het stopcontact en steek hem in binnen 2 meter van de Toon.\n"
                                     "2. Tik op Verwijderen.\n3. Druk daarna kort op de knop van de meteradapter.",
                                     "Removing %s:\n"
                                     "1. Unplug the meter adapter and plug it in within 2 metres of the Toon.\n"
                                     "2. Tap Remove.\n3. Then briefly press the button on the meter adapter."),
                 g_name[0] ? g_name : tr("de meteradapter", "the meter adapter"));
        ov_text(T_REM, buf, tr("Adapter defect of niet meer bij de hand? Tik op \"Niet bij de hand\".",
                               "Adapter broken or no longer at hand? Tap \"Not at hand\"."), THEME_TEXT_DIM);
        ov_buttons(tr("Verwijderen", "Remove"), tr("Niet bij de hand", "Not at hand"), tr("Terug", "Back"));
        break;
    case F_REM_VERIFY:
        g_busy_since = time(NULL);
        ov_text(T_REM, NULL, tr("Controleren of de adapter weg is...", "Checking the adapter is gone..."), UI_AMBER);
        ov_buttons(NULL, NULL, NULL);
        break;
    case F_REM_BUSY:
        ov_text(T_REM, tr("Druk nu kort op de knop van de meteradapter.", "Now briefly press the button on the meter adapter."),
                tr("Verwijderen... (max. 30 seconden)", "Removing... (up to 30 seconds)"), UI_AMBER);
        ov_buttons(NULL, NULL, tr("Stoppen", "Stop"));
        break;
    case F_REM_RESULT:
        if (!strcmp(g_res.status, "deleted")) {
            /* The controller also answers "deleted" when no adapter button was
             * pressed (nothing / another node excluded): only believe it once
             * the adapter has really left the list. */
            if (g_uuid[0]) { g_verify_force = 0; flow_set(F_REM_VERIFY); break; }
            if (!g_uuid[0])
                ov_text(tr("Meteradapter overnemen", "Take over a meter adapter"),
                        tr("De meteradapter is losgekoppeld van de oude Toon. Je kunt hem nu toevoegen.",
                           "The meter adapter is released from the old Toon. You can add it now."),
                        tr("Overgenomen", "Taken over"), UI_OK);
            else
                ov_text(T_REM, tr("De meteradapter is verwijderd.", "The meter adapter has been removed."),
                        tr("Verwijderd", "Removed"), UI_OK);
            ov_buttons(NULL, NULL, tr("Sluiten", "Close"));
        } else {
            snprintf(buf, sizeof buf, tr("Verwijderen is niet gelukt (%s). Probeer opnieuw, of verwijder de adapter "
                                         "geforceerd als hij defect of weg is.",
                                         "Removing failed (%s). Try again, or force-remove the adapter if it is "
                                         "broken or gone."), g_res.status);
            ov_text(T_REM, buf, tr("Niet gelukt", "Failed"), UI_BAD);
            ov_buttons(tr("Opnieuw", "Try again"), g_uuid[0] ? tr("Geforceerd", "Force") : NULL, tr("Sluiten", "Close"));
        }
        break;
    case F_FORCE_CONFIRM:
        ov_text(T_REM, tr("Geforceerd verwijderen haalt de adapter alleen uit de Toon. De adapter zelf blijft "
                          "gekoppeld en moet later gereset worden voordat hij opnieuw gekoppeld kan worden. Doorgaan?",
                          "Force-removing only removes the adapter from the Toon. The adapter itself stays paired "
                          "and must be reset before it can be linked again. Continue?"), NULL, 0);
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
    case F_CFG_LOADING:
        g_conf_seq0 = -1; g_caps_seq0 = -1;
        { ma_sensconf_t sc; ma_get_sensor_config(&sc); g_conf_seq0 = sc.seq;
          ma_caps_t cp; ma_get_caps(&cp); g_caps_seq0 = cp.seq; }
        ma_request_caps(g_uuid);           /* first: the own driver takes the adapter from it */
        ma_request_sensor_config();
        g_busy_since = time(NULL);
        ov_text(T_CFG, NULL, tr("Gegevens ophalen...", "Fetching settings..."), UI_AMBER);
        ov_buttons(NULL, NULL, tr("Terug", "Back"));
        break;
    case F_CFG_EDIT:
        snprintf(buf, sizeof buf, tr("Welke meters leest %s uit?", "Which meters does %s read?"),
                 g_name[0] ? g_name : tr("deze meteradapter", "this meter adapter"));
        ov_text(T_CFG, buf, NULL, 0);
        lv_obj_clear_flag(ov_rows, LV_OBJ_FLAG_HIDDEN);
        build_editor();
        ov_buttons(tr("Opslaan", "Save"), NULL, tr("Terug", "Back"));
        break;
    case F_CFG_SAVING:
    case F_CFG_PSAVING:
        ov_text(T_CFG, NULL, tr("Opslaan...", "Saving..."), UI_AMBER);
        ov_buttons(NULL, NULL, NULL);
        break;
    case F_CFG_PULSE:
        ov_text(T_CFG, tr("Hoeveel pulsen geeft de meter? Dit staat op de meter of de pulssensor "
                          "(bijv. 1000 imp/kWh, of bij een draaischijfmeter C = 600 omw/kWh).",
                          "How many pulses does the meter give? It is printed on the meter or the "
                          "pulse sensor (e.g. 1000 imp/kWh, or C = 600 rev/kWh on a disc meter)."), NULL, 0);
        lv_obj_clear_flag(ov_rows, LV_OBJ_FLAG_HIDDEN);
        build_pulse_editor();
        ov_buttons(tr("Opslaan", "Save"), NULL, tr("Overslaan", "Skip"));
        break;
    default: break;
    }
}

static void on_ov_btn(lv_event_t * e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    switch (g_flow) {
    case F_ADD_INTRO:
        if (i == 0 && ma_include_start() == 0) { g_busy_since = time(NULL); flow_set(F_ADD_BUSY); }
        else if (i == 2) flow_set(F_NONE);
        break;
    case F_ADD_BUSY:
        if (i == 2) { ma_include_stop(); flow_set(F_NONE); }
        break;
    case F_ADD_RESULT:
        if (i == 0) flow_set(!strcmp(g_res.status, "added") && ma_is_meter_type(g_res.dev_type) ? F_CFG_LOADING : F_ADD_INTRO);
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
        if (i == 0) flow_set(F_REM_INTRO);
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
    case F_CFG_EDIT:
        if (i == 0) {
            const char * err = editor_apply();
            if (err) { lv_label_set_text(ov_status, err); lv_obj_set_style_text_color(ov_status, lv_color_hex(UI_BAD), 0); break; }
            int seq, ok; ma_get_set_result(&seq, &ok); g_set_seq0 = seq;
            g_busy_since = time(NULL);
            flow_set(F_CFG_SAVING);
            if (ma_set_sensor_config(&g_conf) != 0) {
                ov_text(tr("Ingangen instellen", "Set up inputs"), NULL, tr("Versturen mislukt", "Sending failed"), UI_BAD);
                g_flow = F_CFG_RESULT; ov_buttons(NULL, NULL, tr("Sluiten", "Close"));
            }
        } else flow_set(F_NONE);
        break;
    case F_CFG_PULSE:
        if (g_kb) { lv_obj_add_flag(g_kb, LV_OBJ_FLAG_HIDDEN); lv_keyboard_set_textarea(g_kb, NULL); }
        if (i == 0) {
            const char * err = pulse_apply();
            if (err) { lv_label_set_text(ov_status, err); lv_obj_set_style_text_color(ov_status, lv_color_hex(UI_BAD), 0); break; }
            g_busy_since = time(NULL);
            flow_set(F_CFG_PSAVING);
        } else flow_set(F_NONE);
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
        const char * T_REM = tr("Meteradapter verwijderen", "Remove meter adapter");
        if (!present) {
            ov_text(T_REM, tr("De meteradapter is verwijderd.", "The meter adapter has been removed."),
                    tr("Verwijderd", "Removed"), UI_OK);
            g_flow = F_CFG_RESULT; ov_buttons(NULL, NULL, tr("Sluiten", "Close"));
        } else if (time(NULL) - g_busy_since > (g_verify_force && zwave_own_driver() ? 75 : 20)) {
            /* own driver: the removal takes up to ~40 s, the status comes
             * every 10 s (meteradapter_own.c) */
            if (g_verify_force) {
                ov_text(T_REM, tr("De verwijderopdracht is verstuurd, maar de adapter staat nog in de lijst.",
                                  "The remove command was sent, but the adapter is still listed."),
                        tr("Niet gelukt", "Failed"), UI_BAD);
                g_flow = F_CFG_RESULT; ov_buttons(NULL, NULL, tr("Sluiten", "Close"));
            } else {
                ov_text(T_REM, tr("De adapter staat nog in de lijst: er is niets verwijderd. Was hij binnen bereik en "
                                  "heb je op de knop gedrukt? Is hij defect of weg, verwijder hem dan geforceerd.",
                                  "The adapter is still listed: nothing was removed. Was it in range and did you "
                                  "press its button? If it is broken or gone, force-remove it."),
                        tr("Niet gelukt", "Failed"), UI_BAD);
                g_flow = F_REM_RESULT;      /* Try again / Force / Close */
                ov_buttons(tr("Opnieuw", "Try again"), tr("Geforceerd", "Force"), tr("Sluiten", "Close"));
            }
        }
    }

    if (g_flow == F_CFG_CHECK) check_tick();
    if (g_flow == F_CFG_LOADING) {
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
            ov_text(tr("Ingangen instellen", "Set up inputs"), NULL,
                    tr("Geen antwoord van de meteradapter-driver.", "No answer from the meter adapter driver."), UI_BAD);
            g_flow = F_CFG_RESULT; ov_buttons(NULL, NULL, tr("Sluiten", "Close"));
        }
    } else if (g_flow == F_CFG_SAVING) {
        int seq, ok; ma_get_set_result(&seq, &ok);
        /* the own driver writes and reads back each parameter: seconds */
        if (seq != g_set_seq0 || time(NULL) - g_busy_since > (zwave_own_driver() ? 50 : 10)) {
            int done = seq != g_set_seq0 && ok;
            if (done && pulse_rows_wanted()) { flow_set(F_CFG_PULSE); return; }   /* analog: pulses next */
            if (done) { check_show(); return; }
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
            if (all) { check_show(); return; }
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
void screen_meteradapters_sim_back(void) { flow_set(F_NONE); }
/* Headless sim: BoxTalk can't send, so jump straight to the pulse step for
 * adapter `uuid` with the (mocked) sensor configuration. */
void screen_meteradapters_sim_pulse(const char * uuid) {
    snprintf(g_uuid, sizeof g_uuid, "%s", uuid);
    snprintf(g_name, sizeof g_name, "Meetmodule 1");
    ma_get_sensor_config(&g_conf);
    flow_set(F_CFG_PULSE);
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

/* Aansluitingen > Meteradapter: open this screen for one flow (MA_FLOW_*) on adapter `uuid`; when the flow
 * ends the screen goes back by itself. */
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
    g_launched = 1;
    flow_set(kind == MA_FLOW_ADD ? F_ADD_INTRO : kind == MA_FLOW_METERS ? F_CFG_LOADING :
             F_REM_INTRO);                         /* MA_FLOW_REMOVE, and MA_FLOW_RESET with no uuid */
}
static void on_reset(lv_event_t * e) { (void)e; g_uuid[0] = 0; g_name[0] = 0; flow_set(F_REM_INTRO); }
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
    ov_rows = lv_obj_create(card);
    lv_obj_remove_style_all(ov_rows);
    lv_obj_set_size(ov_rows, DISP_HOR - SX(130), SY(292));   /* up to 5 meter rows (water: own driver, v4) */
    lv_obj_align(ov_rows, LV_ALIGN_TOP_LEFT, 0, SY(84));
    lv_obj_clear_flag(ov_rows, LV_OBJ_FLAG_SCROLLABLE);
    ov_status = lv_label_create(card);
    lv_obj_set_style_text_font(ov_status, SF(18), 0);
    lv_obj_set_width(ov_status, DISP_HOR - SX(130));
    lv_label_set_long_mode(ov_status, LV_LABEL_LONG_WRAP);
    lv_obj_align(ov_status, LV_ALIGN_BOTTOM_LEFT, 0, SY(-62));
    for (int i = 0; i < 3; i++) {
        ov_btn[i] = mk_btn(card, "", i == 2 ? 0x2a4060 : (i == 1 ? UI_BAD_BG : UI_OK_BG),
                           on_ov_btn, (void *)(intptr_t)i, &ov_btn_lbl[i]);
        lv_obj_set_width(ov_btn[i], SX(i == 0 ? 260 : 200));
    }
    lv_obj_align(ov_btn[0], LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_align(ov_btn[1], LV_ALIGN_BOTTOM_RIGHT, -SX(280), 0);
    lv_obj_align(ov_btn[2], LV_ALIGN_BOTTOM_LEFT, 0, 0);
    /* number pad for the pulse step (shown while a value field is active) */
    g_kb = lv_keyboard_create(ov);
    lv_keyboard_set_mode(g_kb, LV_KEYBOARD_MODE_NUMBER);
    lv_obj_set_size(g_kb, DISP_HOR, DISP_VER / 2);
    lv_obj_align(g_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_add_event_cb(g_kb, on_kb, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(g_kb, on_kb, LV_EVENT_CANCEL, NULL);
    lv_obj_add_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(ov, LV_OBJ_FLAG_HIDDEN);

    g_info_seq = -1;
    tmr = lv_timer_create(tick, 500, NULL);
    tick(NULL);
    return scr_root;
}
